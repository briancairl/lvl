/**
 * @copyright 2026-present Brian Cairl
 *
 * @file song_edit.cpp
 */

// C++ Standard Library
#include <algorithm>
#include <array>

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
<<<<<<< HEAD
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
=======
    // It drones with nothing wired to it
    part.muted = part.muted or (out.elements[e].type == ElementType::kOscillator and !has_input(out, e));
  }
>>>>>>> origin/main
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
