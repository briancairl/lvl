/**
 * @copyright 2026-present Brian Cairl
 *
 * @file song_io.hpp
 *
 * Songs and sounds as files. The format is lvl-sound's and is written by its own template, so that the game, which
 * reads the same files with the same code, cannot come to differ. There is no binary counterpart, since the game reads
 * none.
 */
#pragma once

// C++ Standard Library
#include <cstddef>
#include <string_view>

// LVL
#include "lvl/core/memory.hpp"
#include "lvl/core/status.hpp"
#include "lvl/sound/memory.hpp"
#include "lvl/sound/midi.hpp"
#include "lvl/sound/song.hpp"
#include "lvl/sound/status.hpp"

namespace lvl::audio
{

/// Notes a song may have, all of its scenes and piano rolls together
inline constexpr std::size_t kMaxSongNotes = 16384;

/// What a file is, as its name says: the game goes by the same endings
enum class SoundKind : std::uint8_t
{
  /// Something that is not played
  kNone,
  kRecording,
  kMidi,
  /// Goes on for as long as it is wanted (".song.json")
  kSong,
  /// Plays once (".sound.json")
  kSound,
};

inline constexpr std::string_view kSongSuffix = ".song.json";
inline constexpr std::string_view kSoundSuffix = ".sound.json";

[[nodiscard]] SoundKind sound_kind(std::string_view path);

/// The status of something lvl-sound did
[[nodiscard]] Status to_status(const sound::Status& status);

/// All that is left of <code>arena</code>, for lvl-sound to take memory from
[[nodiscard]] sound::Arena rest_of(memory::Arena& arena);

/// Makes an empty song with room for <code>kMaxSongNotes</code> notes in <code>arena</code>
void create_song(sound::Song& song, memory::Arena& arena);

/// Reads a song, which is empty if this fails. The file's text goes through <code>scratch</code>, which is rewound.
Status load_song(const char* path, sound::Song& song, memory::Arena& scratch);

Status save_song(const char* path, const sound::Song& song);

/// Makes a song to edit of a MIDI file, and says what of the file a song has no place for
Status import_midi(const char* path, sound::Song& song, memory::Arena& scratch, sound::MidiImport& report);

}  // namespace lvl::audio
