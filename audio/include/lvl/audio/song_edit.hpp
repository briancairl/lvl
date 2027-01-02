/**
 * @copyright 2026-present Brian Cairl
 *
 * @file song_edit.hpp
 *
 * What an editor does to a song's elements, wires and curves, beyond the single steps lvl-sound has for it.
 */
#pragma once

// C++ Standard Library
#include <cstddef>
#include <cstdint>
#include <optional>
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

/// A parameter in one scene, which may have a curve there
struct CurveRef
{
  std::size_t scene = 0;
  std::size_t element = 0;
  std::size_t param = 0;
  /// The one that a signal of the game's turns the first into
  bool second = false;

  friend constexpr bool operator==(const CurveRef&, const CurveRef&) = default;
};

/// What one more wave is for a parameter: far enough either way to be heard, and as long as a bar
[[nodiscard]] sound::ParamWave usual_wave(const sound::Song& song, std::size_t element, std::size_t param);

/// Adds a point to a curve, after any others at its tick, and says which of its points that is. Where there is no curve
/// yet, it is the first of one of so many ticks.
Status
add_curve_point(sound::Song& song, CurveRef ref, sound::CurvePoint point, std::int32_t length, std::size_t& index);

/// Moves a point as far as it can go: not past those beside it, nor past the end of the curve
void move_curve_point(sound::Song& song, CurveRef ref, std::size_t index, sound::CurvePoint to);

/// Takes out a point, and the curve along with its last: see <code>remove_curve</code>
void remove_curve_point(sound::Song& song, CurveRef ref, std::size_t index);

/// Takes one curve away. If that is the first of two, the second is the only one from then on.
void remove_curve(sound::Song& song, CurveRef ref);

/// Has a signal turn a parameter's curve into a second one, which is like the first until it is changed. If there is a
/// second one, it is only for another signal from then on. With no signal, the second one is taken away.
Status reshape_curve(sound::Song& song, CurveRef ref, std::optional<sound::GameSignal> signal);

/// Changes how long a curve is, and its second with it, keeping all of their points
Status set_curve_length(sound::Song& song, CurveRef ref, std::int32_t length);

/// Whether a player of one can go on with the other: see <code>sound::open</code>
[[nodiscard]] bool same_shape(const sound::Song& a, const sound::Song& b);

}  // namespace lvl::audio
