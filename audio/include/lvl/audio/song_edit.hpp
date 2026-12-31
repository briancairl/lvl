/**
 * @copyright 2026-present Brian Cairl
 *
 * @file song_edit.hpp
 *
 * What an editor does to a song's elements and wires, beyond the single steps lvl-sound has for it.
 */
#pragma once

// C++ Standard Library
#include <cstddef>
#include <cstdint>
#include <string_view>

// LVL
#include "lvl/core/status.hpp"
#include "lvl/sound/song.hpp"

namespace lvl::audio
{

/// The size of an element on the canvas, and how far apart <code>arrange</code> puts them
inline constexpr float kElementWidth = 130.0F;
inline constexpr float kElementHeight = 44.0F;
inline constexpr float kColumnGap = 50.0F;
inline constexpr float kRowGap = 20.0F;

/**
 * @brief What a new song or sound starts as: a piano roll with nothing in it, an oscillator and a speaker
 *
 * Every parameter is as lvl-sound has it to begin with.
 */
void start_song(sound::Song& song, std::string_view name, bool one_shot);

/**
 * @brief Adds something that plays, wired through to the song's speaker
 *
 * A sequencer or piano roll gets an <code>instrument</code>; one that makes its own sound (drums, or an oscillator that
 * drones) does not. A speaker is added if there is none. Gives the index of the first of them, or
 * <code>kNoElement</code>, changing nothing, if there is no room.
 */
std::size_t add_lane(sound::Song& song, sound::ElementType source, sound::ElementType instrument);

/// Fails if the name is empty, too long or another's
Status rename_element(sound::Song& song, std::size_t element, std::string_view name);

/// The same for a scene
Status rename_scene(sound::Song& song, std::size_t scene, std::string_view name);

/// Lays the elements out from left to right in the order that sound goes through them
void arrange(sound::Song& song);

/// Whether something is wired into the element
[[nodiscard]] bool has_input(const sound::Song& song, std::size_t element);

/// Whether what the element puts out gets to a speaker
[[nodiscard]] bool is_heard(const sound::Song& song, std::size_t element);

/**
 * @brief Makes <code>out</code> the song with a single note, for hearing it as it would be there
 *
 * <code>note</code> is a pitch for a piano roll, and a row for a sequencer or drums. Everything else is still, and
 * whatever drones is muted. Fails if the element plays no notes.
 */
Status make_audition(
  const sound::Song& song,
  std::size_t scene,
  std::size_t element,
  int note,
  int velocity,
  std::int32_t length,
  sound::Song& out);

/// Whether a player of one can go on with the other: see <code>sound::open</code>
[[nodiscard]] bool same_shape(const sound::Song& a, const sound::Song& b);

}  // namespace lvl::audio
