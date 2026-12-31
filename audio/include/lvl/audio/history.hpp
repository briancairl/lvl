/**
 * @copyright 2026-present Brian Cairl
 *
 * @file history.hpp
 *
 * Undo for a song. The level's own undo stack keeps layers; a song is small enough that each step is just the whole of
 * it as it was, in a fixed block that forgets the oldest when it is full.
 */
#pragma once

// C++ Standard Library
#include <array>
#include <cstddef>
#include <span>

// LVL
#include "lvl/core/fixed_string.hpp"
#include "lvl/core/memory.hpp"
#include "lvl/sound/song.hpp"

namespace lvl::audio
{

struct History
{
  static constexpr std::size_t kCapacity = 256;
  static constexpr std::size_t kNone = static_cast<std::size_t>(-1);

  struct Step
  {
    /// Of the bytes the song was
    std::size_t offset = 0;
    std::size_t size = 0;
    /// What was done to make it so
    FixedString<48> label;
  };

  std::span<std::byte> block;
  std::array<Step, kCapacity> steps = {};
  std::size_t count = 0;
  /// The step that the song is now
  std::size_t current = 0;
  /// The step that its file has, or <code>kNone</code>
  std::size_t saved = kNone;

  [[nodiscard]] bool can_undo() const { return count > 0 and current > 0; }
  [[nodiscard]] bool can_redo() const { return current + 1 < count; }
  [[nodiscard]] bool modified() const { return count > 0 and current != saved; }
  /// What undoing or redoing would do away with or bring back
  [[nodiscard]] const char* undo_label() const { return can_undo() ? steps[current].label.c_str() : ""; }
  [[nodiscard]] const char* redo_label() const { return can_redo() ? steps[current + 1].label.c_str() : ""; }
};

/// Takes <code>size</code> bytes of <code>arena</code> for it
void create(History& history, memory::Arena& arena, std::size_t size);

/// Forgets everything but <code>song</code> as it is. <code>saved</code> says whether its file has it so.
void reset(History& history, const sound::Song& song, bool saved);

/// Records <code>song</code> as it has just been made, and forgets what had been undone
void commit(History& history, const sound::Song& song, const char* label);

/// The song's file now has it as it is
void mark_saved(History& history);

/// False if there was nothing to undo or redo
bool undo(History& history, sound::Song& song);
bool redo(History& history, sound::Song& song);

}  // namespace lvl::audio
