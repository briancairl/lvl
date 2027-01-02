/**
 * @copyright 2027-present Brian Cairl
 *
 * @file history.cpp
 */

// C++ Standard Library
#include <algorithm>
#include <cstring>
#include <type_traits>

// LVL
#include "lvl/core/logging.hpp"
#include "lvl/dialogue/history.hpp"

namespace lvl::dialogue
{
namespace
{

static_assert(std::is_trivially_copyable_v<Dialogue> and std::is_trivially_copyable_v<Node>, "a step is its bytes");

[[nodiscard]] std::size_t bytes_of(const Dialogue& dialogue)
{
  return sizeof(Dialogue) + dialogue.node_count * sizeof(Node);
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
  if (h.saved != kNone)
  {
    h.saved = (h.saved == 0) ? kNone : h.saved - 1;
  }
}

void append(History& h, const Dialogue& dialogue, const char* label)
{
  const std::size_t size = bytes_of(dialogue);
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
  std::memcpy(to, &dialogue, sizeof(Dialogue));
  std::memcpy(to + sizeof(Dialogue), dialogue.nodes.data(), dialogue.node_count * sizeof(Node));
  h.current = h.count++;
}

void restore(const History& h, Dialogue& dialogue)
{
  const std::byte* const from = h.block.data() + h.steps[h.current].offset;
  // Its steps stay where they are: only what is in them changes
  const std::span<Node> nodes = dialogue.nodes;
  std::memcpy(static_cast<void*>(&dialogue), from, sizeof(Dialogue));
  dialogue.nodes = nodes;
  std::memcpy(static_cast<void*>(nodes.data()), from + sizeof(Dialogue), dialogue.node_count * sizeof(Node));
}

}  // namespace

void create(History& history, memory::Arena& arena, std::size_t size)
{
  LVL_ASSERT_GE(size, sizeof(Dialogue) + kMaxNodes * sizeof(Node)) << "the history has no room for even one step";
  history.block = {static_cast<std::byte*>(memory::allocate_bytes(arena, size, 64)), size};
}

void reset(History& history, const Dialogue& dialogue)
{
  history.count = 0;
  append(history, dialogue, "");
  history.saved = 0;
}

void commit(History& history, const Dialogue& dialogue, const char* label)
{
  // What had been undone is gone, and the file with it if that is what it has
  history.count = std::min(history.count, history.current + 1);
  if (history.saved != kNone and history.saved >= history.count)
  {
    history.saved = kNone;
  }
  append(history, dialogue, label);
}

void mark_saved(History& history) { history.saved = history.current; }

bool undo(History& history, Dialogue& dialogue)
{
  if (!history.can_undo())
  {
    return false;
  }
  --history.current;
  restore(history, dialogue);
  return true;
}

bool redo(History& history, Dialogue& dialogue)
{
  if (!history.can_redo())
  {
    return false;
  }
  ++history.current;
  restore(history, dialogue);
  return true;
}

}  // namespace lvl::dialogue
