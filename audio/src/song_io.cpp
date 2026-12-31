/**
 * @copyright 2026-present Brian Cairl
 *
 * @file song_io.cpp
 */

// C++ Standard Library
#include <algorithm>
#include <span>

// LVL
#include "lvl/audio/song_io.hpp"
#include "lvl/core/file.hpp"
#include "lvl/core/json.hpp"
#include "lvl/core/logging.hpp"
#include "lvl/sound/json.hpp"

namespace lvl::audio
{
namespace
{

/// JSON memory a song's document takes, as a multiple of its text when read and for each of its notes when written.
/// Both are more than it does (see song_test), as running out of it is not something that can be reported.
constexpr std::size_t kReadFactor = 16;
constexpr std::size_t kWriteBytesPerNote = 1024;
/// Its elements, scenes and patterns, all of which there is only so much room for
constexpr std::size_t kDocumentBytes = std::size_t{1} << 20;

Status check_json_room(std::size_t needed, const char* path)
{
  const std::size_t room = memory::available(json::active_arena());
  return (needed <= room)
    ? Status::okay()
    : Status::error(
        "'%s' needs %zu KiB of memory for its JSON and there are %zu; start lvl with more (--memory)",
        path,
        needed >> 10,
        room >> 10);
}

[[nodiscard]] bool ends_with(std::string_view s, std::string_view suffix)
{
  return s.size() > suffix.size() and std::equal(suffix.rbegin(), suffix.rend(), s.rbegin(), [](char a, char b) {
           return a == ((b >= 'A' and b <= 'Z') ? static_cast<char>(b - 'A' + 'a') : b);
         });
}

}  // namespace

SoundKind sound_kind(std::string_view path)
{
  if (ends_with(path, kSoundSuffix))
  {
    return SoundKind::kSound;
  }
  // The game takes any other .json for a song
  if (ends_with(path, ".json"))
  {
    return SoundKind::kSong;
  }
  if (ends_with(path, ".mid") or ends_with(path, ".midi"))
  {
    return SoundKind::kMidi;
  }
  for (const std::string_view suffix : {".ogg", ".wav", ".flac", ".mp3"})
  {
    if (ends_with(path, suffix))
    {
      return SoundKind::kRecording;
    }
  }
  return SoundKind::kNone;
}

Status to_status(const sound::Status& status)
{
  return status.ok() ? Status::okay() : Status::error("%s", status.message());
}

sound::Arena rest_of(memory::Arena& arena)
{
  const std::size_t room = memory::available(arena);
  constexpr std::size_t kAlignment = 64;
  if (room <= kAlignment)
  {
    return {};
  }
  const std::size_t size = room - kAlignment;
  return {.block = {static_cast<std::byte*>(memory::allocate_bytes(arena, size, kAlignment)), size}};
}

void create_song(sound::Song& song, memory::Arena& arena)
{
  constexpr std::size_t kBytes = kMaxSongNotes * sizeof(sound::Note) + 64;
  sound::Arena room{.block = {static_cast<std::byte*>(memory::allocate_bytes(arena, kBytes, 64)), kBytes}};
  const sound::Status s = sound::create(song, room, kMaxSongNotes);
  LVL_ASSERT(s.ok()) << s.message();
}

Status load_song(const char* path, sound::Song& song, memory::Arena& scratch)
{
  sound::clear(song);
  memory::Scope scope{scratch};
  std::size_t size = 0;
  LVL_RETURN_IF_ERROR(file::size(path, size));
  if (size + 64 > memory::available(scratch))
  {
    return Status::error("'%s' is too big to be a song (%zu KiB)", path, size >> 10);
  }
  char* data = nullptr;
  LVL_RETURN_IF_ERROR(file::read(path, scratch, data, size));
  json::Scope json_scope;
  LVL_RETURN_IF_ERROR(check_json_room(size * kReadFactor + kDocumentBytes, path));
  Json j;
  if (const Status s = json::parse({data, size}, j); !s.ok)
  {
    return Status::error("'%s': %s", path, s.message.c_str());
  }
  const sound::Status s = sound::from_json(j, song);
  return s.ok() ? Status::okay() : Status::error("'%s': %s", path, s.message());
}

Status save_song(const char* path, const sound::Song& song)
{
  json::Scope json_scope;
  LVL_RETURN_IF_ERROR(check_json_room(song.note_count * kWriteBytesPerNote + kDocumentBytes, path));
  JsonString text;
  // It is reserved ahead of the document, so that it grows without leaving its old self behind
  text.reserve(song.note_count * 64 + (kDocumentBytes / 4));
  const Json j = sound::to_json<Json>(song);
  sound::print(j, text);
  return file::write(path, text.data(), text.size());
}

Status import_midi(const char* path, sound::Song& song, memory::Arena& scratch, sound::MidiImport& report)
{
  memory::Scope scope{scratch};
  std::size_t size = 0;
  LVL_RETURN_IF_ERROR(file::size(path, size));
  if (size + 64 > memory::available(scratch))
  {
    return Status::error("'%s' is too big (%zu KiB)", path, size >> 10);
  }
  char* data = nullptr;
  LVL_RETURN_IF_ERROR(file::read(path, scratch, data, size));
  sound::Arena arena = rest_of(scratch);
  sound::MidiFile midi;
  sound::Status s = sound::read_midi(midi, std::as_bytes(std::span{data, size}), arena);
  if (s.ok())
  {
    s = sound::import_midi(song, midi, report);
  }
  return s.ok() ? Status::okay() : Status::error("'%s': %s", path, s.message());
}

}  // namespace lvl::audio
