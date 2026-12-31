/**
 * @copyright 2026-present Brian Cairl
 *
 * @file history.cpp
 */

// C++ Standard Library
#include <algorithm>
#include <cstring>
#include <type_traits>

// LVL
#include "lvl/audio/history.hpp"
#include "lvl/core/logging.hpp"

namespace lvl::audio
{
namespace
{

static_assert(std::is_trivially_copyable_v<sound::Song>, "a step is the bytes of a song");

[[nodiscard]] std::size_t bytes_of(const sound::Song& song)
{
  return sizeof(sound::Song) + song.note_count * sizeof(sound::Note);
}

/// Takes away the oldest step
void forget_first(History& h)
{
  const std::size_t gone = h.steps[0].size;
  const std::size_t end = h.steps[h.count - 1].offset + h.steps[h.count - 1].size;
  std::memmove(h.block.data(), h.block.data() + gone, end - gone);
  std::move(h.steps.begin() + 1, h.steps.begin() + static_cast<std::ptrdiff_t>(h.count), h.steps.begin());
  --h.count;
  for (std::size_t i = 0; i < h.count; ++i)
  {
    h.steps[i].offset -= gone;
  }
  h.current -= (h.current > 0) ? 1 : 0;
  if (h.saved != History::kNone)
  {
    h.saved = (h.saved == 0) ? History::kNone : h.saved - 1;
  }
}

void append(History& h, const sound::Song& song, const char* label)
{
  const std::size_t size = bytes_of(song);
  LVL_ASSERT_LE(size, h.block.size()) << "the history has no room for even one step";
  const auto end = [&h] { return (h.count == 0) ? 0 : h.steps[h.count - 1].offset + h.steps[h.count - 1].size; };
  while (h.count == History::kCapacity or (h.count > 0 and end() + size > h.block.size()))
  {
    forget_first(h);
  }
  History::Step& step = h.steps[h.count];
  step.offset = end();
  step.size = size;
  step.label.assign(label);
  std::byte* const to = h.block.data() + step.offset;
  std::memcpy(to, &song, sizeof(sound::Song));
  if (song.note_count > 0)
  {
    std::memcpy(to + sizeof(sound::Song), song.notes.data(), song.note_count * sizeof(sound::Note));
  }
  h.current = h.count++;
}

void restore(const History& h, sound::Song& song)
{
  const std::byte* const from = h.block.data() + h.steps[h.current].offset;
  // Its notes stay where they are: only what is in them changes
  const std::span<sound::Note> notes = song.notes;
  std::memcpy(static_cast<void*>(&song), from, sizeof(sound::Song));
  song.notes = notes;
  if (song.note_count > 0)
  {
    std::memcpy(static_cast<void*>(notes.data()), from + sizeof(sound::Song), song.note_count * sizeof(sound::Note));
  }
}

}  // namespace

void create(History& history, memory::Arena& arena, std::size_t size)
{
  history.block = {static_cast<std::byte*>(memory::allocate_bytes(arena, size, 64)), size};
}

void reset(History& history, const sound::Song& song, bool saved)
{
  history.count = 0;
  append(history, song, "");
  history.saved = saved ? 0 : History::kNone;
}

void commit(History& history, const sound::Song& song, const char* label)
{
  // What had been undone is gone, and the file with it if that is what it has
  history.count = std::min(history.count, history.current + 1);
  if (history.saved != History::kNone and history.saved >= history.count)
  {
    history.saved = History::kNone;
  }
  append(history, song, label);
}

void mark_saved(History& history) { history.saved = history.current; }

bool undo(History& history, sound::Song& song)
{
  if (!history.can_undo())
  {
    return false;
  }
  --history.current;
  restore(history, song);
  return true;
}

bool redo(History& history, sound::Song& song)
{
  if (!history.can_redo())
  {
    return false;
  }
  ++history.current;
  restore(history, song);
  return true;
}

}  // namespace lvl::audio
