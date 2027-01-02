/**
 * @copyright 2026-present Brian Cairl
 *
 * @file song_edit.cpp
 */

// C++ Standard Library
#include <algorithm>
#include <array>
#include <cmath>
#include <span>

// LVL
#include "lvl/audio/song_edit.hpp"
#include "lvl/audio/song_io.hpp"
#include "lvl/core/logging.hpp"

namespace lvl::audio
{
namespace
{

using sound::ElementType;
using sound::kNoElement;
using sound::SignalKind;
using sound::Song;

[[nodiscard]] std::size_t find_speaker(const Song& song)
{
  for (std::size_t e = 0; e < song.element_count; ++e)
  {
    if (song.elements[e].type == ElementType::kSpeaker)
    {
      return e;
    }
  }
  return kNoElement;
}

/// A name goes into the file, where it is a key and is shown on one line
Status check_name(std::string_view name)
{
  if (name.empty() or name.size() > sound::Name::kCapacity)
  {
    return Status::error("a name has from 1 to %zu letters", sound::Name::kCapacity);
  }
  return Status::okay();
}

}  // namespace

void start_song(Song& song, std::string_view name, bool one_shot)
{
  sound::clear(song);
  song.name = name;
  song.one_shot = one_shot;
  add_lane(song, ElementType::kPianoRoll, ElementType::kOscillator);
  arrange(song);
}

std::size_t add_lane(Song& song, ElementType source, ElementType instrument)
{
  const bool needs_instrument = sound::describe(source).output == SignalKind::kNotes;
  std::size_t speaker = find_speaker(song);
  const std::size_t elements = 1UL + (needs_instrument ? 1 : 0) + (speaker == kNoElement ? 1 : 0);
  const std::size_t wires = 1UL + (needs_instrument ? 1 : 0);
  if (
    song.element_count + elements > sound::kMaxElements or song.wire_count + wires > sound::kMaxWires or
    sound::describe(source).output == SignalKind::kNone)
  {
    return kNoElement;
  }
  // Below everything that is there
  float below = 0.0F;
  for (const sound::Element& e : song.all_elements())
  {
    below = std::max(below, e.y + kElementHeight + kRowGap);
  }
  const auto place = [&](std::size_t e, int column) {
    song.elements[e].x = static_cast<float>(column) * (kElementWidth + kColumnGap);
    song.elements[e].y = below;
  };
  const std::size_t first = sound::add_element(song, source);
  place(first, 0);
  std::size_t last = first;
  if (needs_instrument)
  {
    last = sound::add_element(song, instrument);
    place(last, 1);
    const sound::Status s = sound::connect(song, first, last);
    LVL_ASSERT(s.ok()) << s.message();
  }
  if (speaker == kNoElement)
  {
    speaker = sound::add_element(song, ElementType::kSpeaker);
    place(speaker, 2);
  }
  const sound::Status s = sound::connect(song, last, speaker);
  LVL_ASSERT(s.ok()) << s.message();
  return first;
}

Status rename_element(Song& song, std::size_t element, std::string_view name)
{
  LVL_RETURN_IF_ERROR(check_name(name));
  const std::size_t other = sound::find_element(song, name);
  if (other != kNoElement and other != element)
  {
    return Status::error("another element is called '%.*s'", static_cast<int>(name.size()), name.data());
  }
  song.elements[element].name = name;
  return Status::okay();
}

Status rename_scene(Song& song, std::size_t scene, std::string_view name)
{
  LVL_RETURN_IF_ERROR(check_name(name));
  const std::size_t other = sound::find_scene(song, name);
  if (other < song.scene_count and other != scene)
  {
    return Status::error("another scene is called '%.*s'", static_cast<int>(name.size()), name.data());
  }
  song.scenes[scene] = name;
  return Status::okay();
}

void arrange(Song& song)
{
  std::array<std::size_t, sound::kMaxElements> column = {};
  // A wire goes at least one to the right. They close no loop, so this is done after as many rounds as there are.
  for (std::size_t round = 0; round < song.element_count; ++round)
  {
    for (const sound::Wire& w : song.all_wires())
    {
      column[w.to] = std::max(column[w.to], column[w.from] + 1);
    }
  }
  std::size_t last = 0;
  for (std::size_t e = 0; e < song.element_count; ++e)
  {
    last = std::max(last, column[e]);
  }
  std::array<std::size_t, sound::kMaxElements + 1> rows = {};
  for (std::size_t e = 0; e < song.element_count; ++e)
  {
    sound::Element& element = song.elements[e];
    // The speakers together at the end, however short the way to one is
    const std::size_t c = (element.type == ElementType::kSpeaker) ? last : column[e];
    element.x = static_cast<float>(c) * (kElementWidth + kColumnGap);
    element.y = static_cast<float>(rows[c]++) * (kElementHeight + kRowGap);
  }
}

bool has_input(const Song& song, std::size_t element)
{
  return std::ranges::any_of(song.all_wires(), [&](const sound::Wire& w) { return w.to == element; });
}

bool is_heard(const Song& song, std::size_t element)
{
  return song.elements[element].type == ElementType::kSpeaker or
    std::ranges::any_of(
           song.all_wires(), [&](const sound::Wire& w) { return w.from == element and is_heard(song, w.to); });
}

Status make_audition(
  const Song& song,
  std::size_t scene,
  std::size_t element,
  int note,
  int velocity,
  std::int32_t length,
  Song& out)
{
  const ElementType type = song.elements[element].type;
  const sound::ElementDesc& desc = sound::describe(type);
  if (type != ElementType::kPianoRoll and desc.rows == 0)
  {
    return Status::error("'%s' plays no notes", song.elements[element].name.c_str());
  }
  LVL_RETURN_IF_ERROR(to_status(sound::copy(song, out)));
  // Its first scene is as good as another, and is where a player starts
  for (std::size_t e = 0; e < out.element_count; ++e)
  {
    sound::Part& part = out.parts[0][e];
    const std::int32_t clip_length = part.clip.length;
    part.muted = song.parts[scene][e].muted;
    part.pattern = {};
    if (out.elements[e].type == ElementType::kPianoRoll)
    {
      LVL_RETURN_IF_ERROR(to_status(sound::set_notes(out, 0, e, {}, clip_length)));
    }
    // What writes notes of its own would play them over this one
    const sound::ElementDesc& other = sound::describe(out.elements[e].type);
    part.muted = part.muted or
      (other.input == SignalKind::kNone and other.output == SignalKind::kNotes and other.rows == 0 and
       out.elements[e].type != ElementType::kPianoRoll);
    // It drones with nothing wired to it
    part.muted = part.muted or (out.elements[e].type == ElementType::kOscillator and !has_input(out, e));
  }
  // As it is set, and not silent because nothing is happening in the game
  out.modulation_count = 0;
  out.scene_rule_count = 0;
  // Nor because of where a wave or a curve begins
  out.wave_count = 0;
  out.curve_count = 0;
  out.curve_point_count = 0;
  out.one_shot = true;
  out.variants = 1;
  out.vary_pitch = 0.0F;
  out.vary_level = 0.0F;
  out.length = std::max(1, length);
  // It is the note that was asked for, muted or not
  out.parts[0][element].muted = false;
  if (type == ElementType::kPianoRoll)
  {
    const sound::Note n{
      .start = 0,
      .length = out.length,
      .pitch = static_cast<std::uint8_t>(std::clamp(note, 0, 127)),
      .velocity = static_cast<std::uint8_t>(std::clamp(velocity, 1, 127))};
    return to_status(sound::set_notes(out, 0, element, {&n, 1}, sound::kMaxTicks));
  }
  sound::set_step(out.parts[0][element].pattern, type, 0, note, true);
  // The one step, and not the same again when the pattern comes round
  if (const int p = sound::find_param(type, "length"); p >= 0)
  {
    out.elements[element].params[static_cast<std::size_t>(p)] = static_cast<float>(desc.steps);
  }
  return Status::okay();
}

sound::ParamWave usual_wave(const Song& song, std::size_t element, std::size_t param)
{
  const sound::ParamDesc& desc = sound::describe(song.elements[element].type).params[param];
  const float some = (desc.max - desc.min) * 0.15F;
  return {
    .element = static_cast<std::uint8_t>(element),
    .param = static_cast<std::uint8_t>(param),
    .amount = (desc.step == 1.0F) ? std::max(1.0F, std::round(some)) : some,
    .beats = static_cast<float>(std::max(1, song.beats_per_bar))};
}

namespace
{
[[nodiscard]] const sound::ParamCurve* find(const Song& song, const CurveRef& ref)
{
  return sound::find_curve(song, ref.scene, ref.element, ref.param, ref.second);
}

/// Puts a curve in place of the one there, for the signal that it is for if it is a second one
sound::Status replace(Song& song, const CurveRef& ref, std::span<const sound::CurvePoint> points, std::int32_t length)
{
  std::optional<sound::GameSignal> signal;
  if (const sound::ParamCurve* const was = find(song, ref); was != nullptr and ref.second)
  {
    signal = was->signal;
  }
  LVL_ASSERT_EQ(signal.has_value(), ref.second) << "a second curve has to be made by reshape_curve";
  return sound::set_curve(song, ref.scene, ref.element, ref.param, points, length, signal);
}

/// A song's own may not be given back to it
std::span<const sound::CurvePoint>
copy_points(const Song& song, const sound::ParamCurve& curve, std::span<sound::CurvePoint> to)
{
  std::ranges::copy(sound::points_of(song, curve), to.begin());
  return to.first(curve.count);
}
}  // namespace

Status add_curve_point(Song& song, CurveRef ref, sound::CurvePoint point, std::int32_t length, std::size_t& index)
{
  std::array<sound::CurvePoint, sound::kMaxCurvePoints + 1> points;
  std::size_t count = 0;
  if (const auto* const curve = find(song, ref); curve != nullptr)
  {
    std::ranges::copy(sound::points_of(song, *curve), points.begin());
    count = curve->count;
    length = curve->length;
  }
  const auto had = std::span{points}.first(count);
  const auto at = std::ranges::upper_bound(had, point.tick, {}, &sound::CurvePoint::tick) - had.begin();
  std::copy_backward(points.begin() + at, points.begin() + std::ssize(had), points.begin() + std::ssize(had) + 1);
  points[static_cast<std::size_t>(at)] = point;
  const sound::Status set = replace(song, ref, std::span{points}.first(count + 1), length);
  if (set.ok())
  {
    index = static_cast<std::size_t>(at);
  }
  return to_status(set);
}

void move_curve_point(Song& song, CurveRef ref, std::size_t index, sound::CurvePoint to)
{
  const sound::ParamCurve* const curve = find(song, ref);
  if (curve == nullptr or index >= curve->count)
  {
    return;
  }
  const auto points = std::span{song.curve_points}.subspan(curve->first, curve->count);
  const std::int32_t from = (index > 0) ? points[index - 1].tick : 0;
  // One that is past the end already may stay there
  const std::int32_t until =
    (index + 1 < points.size()) ? points[index + 1].tick : std::max({from, points[index].tick, curve->length});
  const sound::ParamDesc& desc = sound::describe(song.elements[ref.element].type).params[ref.param];
  const float most = desc.max - desc.min;
  points[index] = {std::clamp(to.tick, from, until), std::clamp(to.value, -most, most)};
}

void remove_curve_point(Song& song, CurveRef ref, std::size_t index)
{
  const sound::ParamCurve* const curve = find(song, ref);
  if (curve == nullptr or index >= curve->count)
  {
    return;
  }
  if (curve->count == 1)
  {
    remove_curve(song, ref);
    return;
  }
  std::array<sound::CurvePoint, sound::kMaxCurvePoints> points;
  const auto had = sound::points_of(song, *curve);
  const auto rest = std::ranges::copy(had.first(index), points.begin()).out;
  std::ranges::copy(had.subspan(index + 1), rest);
  // Fewer than there were, so there is room
  static_cast<void>(replace(song, ref, std::span{points}.first(had.size() - 1), curve->length));
}

void remove_curve(Song& song, CurveRef ref)
{
  const sound::ParamCurve* const second = sound::find_curve(song, ref.scene, ref.element, ref.param, true);
  if (ref.second or second == nullptr)
  {
    static_cast<void>(sound::remove_curve(song, ref.scene, ref.element, ref.param, ref.second));
    return;
  }
  std::array<sound::CurvePoint, sound::kMaxCurvePoints> buffer;
  const auto points = copy_points(song, *second, buffer);
  const std::int32_t length = second->length;
  static_cast<void>(sound::remove_curve(song, ref.scene, ref.element, ref.param));
  // There is room, as it had some already
  static_cast<void>(replace(song, ref, points, length));
}

Status reshape_curve(Song& song, CurveRef ref, std::optional<sound::GameSignal> signal)
{
  if (!signal)
  {
    static_cast<void>(sound::remove_curve(song, ref.scene, ref.element, ref.param, true));
    return Status::okay();
  }
  if (sound::set_curve_signal(song, ref.scene, ref.element, ref.param, *signal))
  {
    return Status::okay();
  }
  const sound::ParamCurve* const first = sound::find_curve(song, ref.scene, ref.element, ref.param);
  if (first == nullptr)
  {
    return Status::error("there is no curve yet to change the shape of");
  }
  std::array<sound::CurvePoint, sound::kMaxCurvePoints> buffer;
  const auto points = copy_points(song, *first, buffer);
  return to_status(sound::set_curve(song, ref.scene, ref.element, ref.param, points, first->length, signal));
}

Status set_curve_length(Song& song, CurveRef ref, std::int32_t length)
{
  std::array<sound::CurvePoint, sound::kMaxCurvePoints> buffer;
  for (const bool second : {false, true})
  {
    ref.second = second;
    const sound::ParamCurve* const curve = find(song, ref);
    if (curve == nullptr)
    {
      continue;
    }
    // Only the length can be wrong, and then it is for the first of them already
    const auto points = copy_points(song, *curve, buffer);
    LVL_RETURN_IF_ERROR(to_status(replace(song, ref, points, length)));
  }
  return Status::okay();
}

bool same_shape(const Song& a, const Song& b)
{
  if (a.element_count != b.element_count or !std::ranges::equal(a.all_wires(), b.all_wires()))
  {
    return false;
  }
  bool echoes = false;
  for (std::size_t e = 0; e < a.element_count; ++e)
  {
    if (a.elements[e].type != b.elements[e].type)
    {
      return false;
    }
    if (a.elements[e].type == ElementType::kDelay)
    {
      echoes = true;
      if (a.elements[e].params[sound::delay::kBeats] != b.elements[e].params[sound::delay::kBeats])
      {
        return false;
      }
    }
  }
  // An echo is so many beats long, and a beat is as long as the tempo says
  return !echoes or a.bpm == b.bpm;
}

}  // namespace lvl::audio
