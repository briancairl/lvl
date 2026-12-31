/**
 * @copyright 2026-present Brian Cairl
 *
 * @file output.hpp
 *
 * What the editor sounds like: the song that is being worked on, one other thing at a time beside it (a note tried
 * out, a sound, or what some slot of the level names), and recorded and MIDI files.
 *
 * Sound is rendered by the device's own thread, which must never wait for the editor nor read what it is changing. So
 * a player has a song of its own, twice: a change is copied into the one that is not being played, and the two are
 * exchanged under a lock which is held for no longer than it takes to exchange two pointers. What the lock is held
 * for longer by is the device's thread, for the length of one buffer.
 *
 * Everything here but <code>render</code> is for the editor's thread, which is also the one that opens and closes
 * players, since a soundfont's voices are taken and given back by one thread only.
 */
#pragma once

// C++ Standard Library
#include <cstddef>
#include <cstdint>
#include <span>

// LVL
#include "lvl/core/memory.hpp"
#include "lvl/core/status.hpp"
<<<<<<< HEAD
#include "lvl/sound/game_signal.hpp"
=======
>>>>>>> origin/main
#include "lvl/sound/song.hpp"
#include "lvl/sound/soundfont.hpp"

namespace lvl::audio
{

/// Everything a device and its players keep. Its insides are output.cpp's.
struct Output;

enum class OutputMode : std::uint8_t
{
  /// The machine's own, opened when there is first something to play
  kDevice,
  /// A thread that takes sound at the pace a device would, and drops it
  kSilent,
  /// Nothing plays until <code>render</code> is called for it: for tests
  kManual,
};

/// The least that <code>create</code> can do with
inline constexpr std::size_t kOutputBytes = std::size_t{2} << 20;

/// Makes one in <code>arena</code>, dividing up all that is left of it
Output* create_output(memory::Arena& arena, OutputMode mode);

/// Stops everything and gives the device back
void destroy_output(Output& out);

/// What went wrong with the device, or an empty string. Silence is all there is when something did.
[[nodiscard]] const char* device_problem(const Output& out);

/// To be called every frame: puts away what has finished, and lets the device rest when nothing has played for a while
void update_output(Output& out);

/// How loud everything is, from 0 to 1
void set_volume(Output& out, float volume);

/// The loudest that it has been since this was last asked
[[nodiscard]] float take_peak(Output& out);

/// Renders the next of everything into <code>frames</code>, which is left and right in turn. For kManual.
void render(Output& out, std::span<float> frames);

// The song being worked on

/// Plays it from <code>tick</code> of <code>scene</code>. <code>font</code> may be null, and has to outlive the player.
Status play_song(
  Output& out,
  const sound::Song& song,
  const sound::Soundfont* font,
  std::size_t scene,
  double tick,
  int variant = 0);

/// It has been changed: carries on with it as it is now. Does nothing if it is not being played.
Status change_song(Output& out, const sound::Song& song, const sound::Soundfont* font);

void stop_song(Output& out);
void seek_song(Output& out, double tick);
<<<<<<< HEAD
/// At the next bar, unless one of the song's rules has it go somewhere else
void queue_scene(Output& out, std::size_t scene);

/// Has the song go by this instead of a game, from now on and whenever one is played, and by its rules for its scenes
/// or not
void set_game(Output& out, const sound::GameSignals& signals, bool follow_rules);

=======
/// At the next bar
void queue_scene(Output& out, std::size_t scene);

>>>>>>> origin/main
struct SongPosition
{
  bool playing = false;
  /// Since it began: a clip is wherever this is in its own length
  double tick = 0.0;
  std::size_t scene = 0;
  /// Where it goes at the next bar, the same as <code>scene</code> if nowhere
  std::size_t queued = 0;
<<<<<<< HEAD
  /// Whether it was a rule of the song's that chose the scene, the last time that a bar began
  bool ruled = false;
=======
>>>>>>> origin/main
};
[[nodiscard]] SongPosition song_position(const Output& out);

// Something beside it, one at a time

/// A sound or a note tried out; a song goes on until it is stopped
Status play_beside(Output& out, const sound::Song& song, const sound::Soundfont* font, int variant = 0);

/// An .ogg, .wav, .flac or .mp3
Status play_recording(Output& out, const char* path);

Status play_midi(Output& out, const char* path, const sound::Soundfont& font);

void stop_beside(Output& out);
[[nodiscard]] bool is_playing_beside(const Output& out);

/// Stops everything that may play <code>font</code>, before it is unloaded
void release_soundfont(Output& out);

}  // namespace lvl::audio
