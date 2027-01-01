/**
 * @copyright 2026-present Brian Cairl
 *
 * @file notes.cpp
 */

// C++ Standard Library
#include <algorithm>
#include <limits>
#include <tuple>

// LVL
#include "lvl/audio/notes.hpp"

namespace lvl::audio
{

std::span<PickedNote>
read_notes(const sound::Song& song, ClipRef clip, const NotePick& pick, memory::Arena& arena, std::size_t room)
{
  const auto notes = sound::notes_of(song, clip.scene, clip.element);
  auto* const out = memory::allocate<PickedNote>(arena, notes.size() + room, PickedNote{});
  for (std::size_t i = 0; i < notes.size(); ++i)
  {
    out[i] = {notes[i], pick.test(i)};
  }
  return {out, notes.size() + room};
}

Status write_notes(sound::Song& song, ClipRef clip, std::span<PickedNote> notes, NotePick& pick, memory::Arena& scratch)
{
  // As the song itself orders them, so that they are still the same ones after it has
  std::ranges::stable_sort(notes, {}, [](const PickedNote& n) {
    return std::tie(n.note.start, n.note.pitch, n.note.length, n.note.velocity);
  });
  memory::Scope scope{scratch};
  auto* const plain = memory::allocate<sound::Note>(scratch, notes.size(), sound::Note{});
  std::ranges::transform(notes, plain, &PickedNote::note);
  const std::int32_t length = song.parts[clip.scene][clip.element].clip.length;
  LVL_RETURN_IF_ERROR(
    to_status(sound::set_notes(song, clip.scene, clip.element, std::span{plain, notes.size()}, length)));
  pick.reset();
  for (std::size_t i = 0; i < notes.size(); ++i)
  {
    pick.set(i, notes[i].picked);
  }
  return Status::okay();
}

std::int32_t snap_down(std::int32_t tick, std::int32_t step)
{
  step = std::max(1, step);
  const std::int32_t over = tick % step;
  return tick - over - ((over < 0) ? step : 0);
}

std::int32_t snap(std::int32_t tick, std::int32_t step) { return snap_down(tick + std::max(1, step) / 2, step); }

std::size_t note_at(std::span<const sound::Note> notes, std::int32_t tick, int pitch)
{
  for (std::size_t i = notes.size(); i-- > 0;)
  {
    const sound::Note& n = notes[i];
    if (n.pitch == pitch and tick >= n.start and tick < n.start + n.length)
    {
      return i;
    }
  }
  return kNoNote;
}

void pick_box(
  std::span<const sound::Note> notes,
  std::int32_t tick_a,
  std::int32_t tick_b,
  int pitch_a,
  int pitch_b,
  NotePick& pick)
{
  const auto [from, to] = std::minmax(tick_a, tick_b);
  const auto [low, high] = std::minmax(pitch_a, pitch_b);
  for (std::size_t i = 0; i < notes.size(); ++i)
  {
    const sound::Note& n = notes[i];
    if (n.pitch >= low and n.pitch <= high and n.start <= to and n.start + n.length > from)
    {
      pick.set(i);
    }
  }
}

void move_picked(std::span<PickedNote> notes, std::int32_t ticks, int semitones, std::int32_t clip_length)
{
  std::int32_t first = std::numeric_limits<std::int32_t>::max();
  std::int32_t last = 0;
  int low = 127;
  int high = 0;
  bool any = false;
  for (const PickedNote& n : notes)
  {
    if (n.picked)
    {
      any = true;
      first = std::min(first, n.note.start);
      last = std::max(last, n.note.start);
      low = std::min<int>(low, n.note.pitch);
      high = std::max<int>(high, n.note.pitch);
    }
  }
  if (!any)
  {
    return;
  }
  // One that begins past the end already, as after the clip was made shorter, may stay there
  ticks = std::clamp(ticks, -first, std::max(0, clip_length - 1 - last));
  semitones = std::clamp(semitones, -low, 127 - high);
  for (PickedNote& n : notes)
  {
    if (n.picked)
    {
      n.note.start += ticks;
      n.note.pitch = static_cast<std::uint8_t>(n.note.pitch + semitones);
    }
  }
}

void stretch_picked(std::span<PickedNote> notes, std::int32_t ticks, std::int32_t shortest)
{
  shortest = std::max(1, shortest);
  for (PickedNote& n : notes)
  {
    if (n.picked)
    {
      // One that is shorter already is not made longer by making it shorter
      n.note.length = std::clamp(n.note.length + ticks, std::min(shortest, n.note.length), sound::kMaxTicks);
    }
  }
}

void add_velocity(std::span<PickedNote> notes, int amount)
{
  for (PickedNote& n : notes)
  {
    if (n.picked)
    {
      n.note.velocity = static_cast<std::uint8_t>(std::clamp(n.note.velocity + amount, 1, 127));
    }
  }
}

void quantize_picked(std::span<PickedNote> notes, std::int32_t step, std::int32_t clip_length)
{
  for (PickedNote& n : notes)
  {
    if (n.picked)
    {
      const std::int32_t to = snap(n.note.start, step);
      // Not onto the end, where it would no longer be heard
      n.note.start = (to < clip_length or n.note.start >= clip_length) ? to : snap_down(clip_length - 1, step);
    }
  }
}

std::span<PickedNote> without_picked(std::span<PickedNote> notes)
{
  const auto gone = std::ranges::remove_if(notes, &PickedNote::picked);
  return notes.first(notes.size() - gone.size());
}

TickRange range_of_picked(std::span<const PickedNote> notes, std::int32_t step)
{
  TickRange out{std::numeric_limits<std::int32_t>::max(), 0};
  for (const PickedNote& n : notes)
  {
    if (n.picked)
    {
      out.from = std::min(out.from, n.note.start);
      out.to = std::max(out.to, n.note.start + n.note.length);
    }
  }
  if (out.to == 0)
  {
    return {};
  }
  step = std::max(1, step);
  return {snap_down(out.from, step), snap_down(out.to + step - 1, step)};
}

std::int32_t length_of_notes(std::span<const sound::Note> notes, std::int32_t step)
{
  std::int32_t end = 0;
  for (const sound::Note& n : notes)
  {
    end = std::max(end, n.start + n.length);
  }
  step = std::max(1, step);
  return std::min(snap_down(end + step - 1, step), sound::kMaxTicks);
}

}  // namespace lvl::audio
