/**
 * @copyright 2027-present Brian Cairl
 *
 * @file history.hpp
 *
 * Undo for a dialogue, which is as for a song (lvl/audio/history.hpp): each step is the whole of it as it was, in a
 * fixed block that forgets the oldest when it is full.
 */
#pragma once

// C++ Standard Library
#include <array>
#include <cstddef>
#include <span>

// LVL
#include "lvl/core/fixed_string.hpp"
#include "lvl/core/memory.hpp"
#include "lvl/dialogue/dialogue.hpp"

namespace lvl::dialogue
{

struct History
{
  static constexpr std::size_t kCapacity = 256;

  struct Step
  {
    /// Of the bytes the dialogue was
    std::size_t offset = 0;
    std::size_t size = 0;
    /// What was done to make it so
    FixedString<48> label;
  };

  std::span<std::byte> block;
  std::array<Step, kCapacity> steps = {};
  std::size_t count = 0;
  /// The step that the dialogue is now
  std::size_t current = 0;
  /// The step that its file has, or <code>kNone</code>
  std::size_t saved = kNone;

  [[nodiscard]] bool can_undo() const { return count > 0 and current > 0; }
  [[nodiscard]] bool can_redo() const { return current + 1 < count; }
  [[nodiscard]] bool modified() const { return count > 0 and current != saved; }
};

/// Takes <code>size</code> bytes of <code>arena</code> for it, which has to be enough for a dialogue that is full
void create(History& history, memory::Arena& arena, std::size_t size);

/// Forgets everything but <code>dialogue</code> as it is, which is as its file has it
void reset(History& history, const Dialogue& dialogue);

/// Records <code>dialogue</code> as it has just been made, and forgets what had been undone
void commit(History& history, const Dialogue& dialogue, const char* label);

/// The dialogue's file now has it as it is
void mark_saved(History& history);

/// False if there was nothing to undo or redo
bool undo(History& history, Dialogue& dialogue);
bool redo(History& history, Dialogue& dialogue);

}  // namespace lvl::dialogue
