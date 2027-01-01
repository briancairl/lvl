/**
 * @copyright 2026-present Brian Cairl
 *
 * @file notes.hpp
 *
 * What a piano roll does to the notes of one clip, and which of them it has picked out.
 *
 * A song keeps a clip's notes in order, so changing one may move it among the others. Every edit here therefore takes
 * the notes out together with whether each is picked (<code>read_notes</code>), changes those, and puts them back
 * (<code>write_notes</code>), so that what is picked stays the same notes.
 */
#pragma once

// C++ Standard Library
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <span>

// LVL
#include "lvl/audio/song_io.hpp"
#include "lvl/core/memory.hpp"
#include "lvl/core/status.hpp"
#include "lvl/sound/song.hpp"

namespace lvl::audio
{

inline constexpr std::size_t kNoNote = static_cast<std::size_t>(-1);

/// Which notes of a clip are picked, by index
using NotePick = std::bitset<kMaxSongNotes>;

struct PickedNote
{
  sound::Note note;
  bool picked = false;
};

/// One element of one scene
struct ClipRef
{
  std::size_t scene = 0;
  std::size_t element = 0;

  friend constexpr bool operator==(const ClipRef&, const ClipRef&) = default;
};

/// The clip's notes, in <code>arena</code>, with <code>room</code> for more behind them
[[nodiscard]] std::span<PickedNote>
read_notes(const sound::Song& song, ClipRef clip, const NotePick& pick, memory::Arena& arena, std::size_t room = 0);

/**
 * @brief Makes the clip's notes these, and <code>pick</code> those of them that are picked
 *
 * Fails, changing nothing, if there is no room for them in the song. <code>notes</code> is put in order.
 */
Status
write_notes(sound::Song& song, ClipRef clip, std::span<PickedNote> notes, NotePick& pick, memory::Arena& scratch);

/// The nearest multiple of <code>step</code>, and the one at or before <code>tick</code>
[[nodiscard]] std::int32_t snap(std::int32_t tick, std::int32_t step);
[[nodiscard]] std::int32_t snap_down(std::int32_t tick, std::int32_t step);

/// The note there, the last of several as that is the one drawn on top, or <code>kNoNote</code>
[[nodiscard]] std::size_t note_at(std::span<const sound::Note> notes, std::int32_t tick, int pitch);

/// Picks every note with some of it between the two ticks and pitches, in whichever order they are. What is picked
/// already stays so.
void pick_box(
  std::span<const sound::Note> notes,
  std::int32_t tick_a,
  std::int32_t tick_b,
  int pitch_a,
  int pitch_b,
  NotePick& pick);

/// Moves what is picked, all of it together: as far as it can without one of them leaving the keyboard or the clip
void move_picked(std::span<PickedNote> notes, std::int32_t ticks, int semitones, std::int32_t clip_length);

/// Makes what is picked longer or shorter, but none shorter than <code>shortest</code>
void stretch_picked(std::span<PickedNote> notes, std::int32_t ticks, std::int32_t shortest);

void add_velocity(std::span<PickedNote> notes, int amount);

/// Moves the start of what is picked to the grid
void quantize_picked(std::span<PickedNote> notes, std::int32_t step, std::int32_t clip_length);

/// Takes out what is picked, and gives what is left
[[nodiscard]] std::span<PickedNote> without_picked(std::span<PickedNote> notes);

/// Where the picked notes begin and end, as whole steps of <code>step</code>; nothing if none are
struct TickRange
{
  std::int32_t from = 0;
  std::int32_t to = 0;
};
[[nodiscard]] TickRange range_of_picked(std::span<const PickedNote> notes, std::int32_t step);

/// How long a clip has to be for all of these to be played to their ends, in whole steps of <code>step</code>; 0 if
/// there are none
[[nodiscard]] std::int32_t length_of_notes(std::span<const sound::Note> notes, std::int32_t step);

}  // namespace lvl::audio
