/**
 * @copyright 2026-present Brian Cairl
 *
 * @file sprite.cpp
 */

// C++ Standard Library
#include <algorithm>

// LVL
#include "lvl/level/sprite.hpp"

namespace lvl::level
{

bool migrate_sprite_sheet(SpriteSheet& sheet)
{
  // A file from a later lvl: left exactly as it was read, since this build cannot know what a
  // shape it has never seen means, and stamping it with our own version would claim it had been
  // understood. The loader is what reports it.
  if (sheet.version > kSpriteSheetVersion)
  {
    return false;
  }
  // 0 -> 1 moves nothing: version 0 is the absence of the key, not a different shape. A later
  // version's step goes here, after this one.
  sheet.version = kSpriteSheetVersion;
  // Nothing moved, which is a different thing from the version having been stamped: a caller asks
  // this to learn whether the sheet in memory now differs from the file it came out of
  return false;
}

std::size_t frame_count(const FrameGroup& group)
{
  if (group.layout == FrameLayout::kSingle)
  {
    return 1;
  }
  const std::size_t lattice = static_cast<std::size_t>(group.rows) * static_cast<std::size_t>(group.cols);
  // gft's getFrameCount: stop caps the run, start skips into it. Neither may take it past the end,
  // and a lattice smaller than the skip yields nothing rather than wrapping around.
  if (group.stop > group.start)
  {
    const std::size_t capped = static_cast<std::size_t>(group.stop) - static_cast<std::size_t>(group.start) + 1UL;
    return std::min(capped, lattice);
  }
  return (lattice > group.start) ? lattice - group.start : 0;
}

std::size_t frame_count(const SpriteSheet& sheet, const SpriteSequence& sequence)
{
  std::size_t total = 0;
  const std::size_t last = std::min<std::size_t>(sequence.first + sequence.count, sheet.groups.size());
  for (std::size_t i = std::min<std::size_t>(sequence.first, sheet.groups.size()); i < last; ++i)
  {
    total += frame_count(sheet.groups[i]);
  }
  return total;
}

bool sequence_frame(const SpriteSheet& sheet, const SpriteSequence& sequence, std::size_t index, SpriteFrame& out)
{
  const std::size_t last = std::min<std::size_t>(sequence.first + sequence.count, sheet.groups.size());
  std::size_t at = index;
  for (std::size_t g = std::min<std::size_t>(sequence.first, sheet.groups.size()); g < last; ++g)
  {
    const FrameGroup& group = sheet.groups[g];
    const std::size_t n = frame_count(group);
    if (at >= n)
    {
      at -= n;
      continue;
    }
    out = SpriteFrame{};
    out.group = static_cast<std::uint32_t>(g);
    out.rect = group.rect;
    out.aabb = group.aabb;
    out.flip_x = group.flip_x;
    out.flip_y = group.flip_y;
    out.speed = group.has_speed ? group.speed : 0.0F;
    if (group.layout == FrameLayout::kGrid)
    {
      // The lattice steps right then down from rect, start frames in
      const std::size_t cols = std::max<std::size_t>(group.cols, 1);
      const std::size_t flat = at + static_cast<std::size_t>(group.start);
      out.rect.x += group.rect.w * static_cast<int>(flat % cols);
      out.rect.y += group.rect.h * static_cast<int>(flat / cols);
      // A per-frame speed overrides the group's, as gft adds it onto the frame's trajectory
      if (at < group.speeds_count and group.speeds_first + at < sheet.speeds.size())
      {
        out.speed = sheet.speeds[group.speeds_first + at];
      }
    }
    return true;
  }
  return false;
}

std::size_t find_sequence(const SpriteSheet& sheet, std::string_view name)
{
  for (std::size_t i = 0; i < sheet.sequences.size(); ++i)
  {
    if (sheet.sequences[i].name == name)
    {
      return i;
    }
  }
  return kNoSequence;
}

std::size_t set_sequence(
  SpriteSheet& sheet,
  std::string_view name,
  const FrameGroup* groups,
  std::size_t count,
  const float* speeds,
  std::size_t speed_count)
{
  if (name.empty() or count == 0 or groups == nullptr)
  {
    return kNoSequence;
  }
  // A sequence whose cut changed must not strand its old groups, so a replacement drops them first
  if (const std::size_t found = find_sequence(sheet, name); found != kNoSequence)
  {
    remove_sequence(sheet, found);
  }
  if (sheet.sequences.size() >= kMaxSpriteSequences or sheet.groups.size() + count > kMaxFrameGroups)
  {
    return kNoSequence;
  }
  std::size_t needed = 0;
  for (std::size_t i = 0; i < count; ++i)
  {
    needed += groups[i].speeds_count;
  }
  if (sheet.speeds.size() + needed > kMaxFrameSpeeds)
  {
    return kNoSequence;
  }
  SpriteSequence sequence;
  sequence.name.assign(name);
  sequence.first = static_cast<std::uint32_t>(sheet.groups.size());
  sequence.count = static_cast<std::uint32_t>(count);
  for (std::size_t i = 0; i < count; ++i)
  {
    FrameGroup group = groups[i];
    // The caller's speeds point at its own buffer; re-span them into the sheet's table
    if (group.speeds_count > 0)
    {
      const auto first = static_cast<std::uint32_t>(sheet.speeds.size());
      for (std::size_t s = 0; s < group.speeds_count; ++s)
      {
        const std::size_t at = static_cast<std::size_t>(group.speeds_first) + s;
        sheet.speeds.push_back((speeds != nullptr and at < speed_count) ? speeds[at] : 0.0F);
      }
      group.speeds_first = first;
    }
    else
    {
      group.speeds_first = 0;
    }
    sheet.groups.push_back(group);
  }
  sheet.sequences.push_back(sequence);
  return sheet.sequences.size() - 1;
}

void remove_sequence(SpriteSheet& sheet, std::size_t index)
{
  if (index >= sheet.sequences.size())
  {
    return;
  }
  const SpriteSequence sequence = sheet.sequences[index];
  const std::size_t first = std::min<std::size_t>(sequence.first, sheet.groups.size());
  const std::size_t last = std::min<std::size_t>(first + sequence.count, sheet.groups.size());
  // The speeds the dropped groups span go with them, and the later groups' spans close up
  std::size_t speeds_first = sheet.speeds.size();
  std::size_t speeds_last = 0;
  for (std::size_t i = first; i < last; ++i)
  {
    if (sheet.groups[i].speeds_count > 0)
    {
      speeds_first = std::min<std::size_t>(speeds_first, sheet.groups[i].speeds_first);
      speeds_last = std::max<std::size_t>(speeds_last, sheet.groups[i].speeds_first + sheet.groups[i].speeds_count);
    }
  }
  const std::size_t speeds_removed = (speeds_last > speeds_first) ? speeds_last - speeds_first : 0;
  if (speeds_removed > 0)
  {
    sheet.speeds.erase(
      sheet.speeds.begin() + static_cast<std::ptrdiff_t>(speeds_first),
      sheet.speeds.begin() + static_cast<std::ptrdiff_t>(speeds_last));
  }
  sheet.groups.erase(
    sheet.groups.begin() + static_cast<std::ptrdiff_t>(first),
    sheet.groups.begin() + static_cast<std::ptrdiff_t>(last));
  sheet.sequences.erase(sheet.sequences.begin() + static_cast<std::ptrdiff_t>(index));
  const auto removed = static_cast<std::uint32_t>(last - first);
  for (FrameGroup& later : sheet.groups)
  {
    if (speeds_removed > 0 and later.speeds_first >= speeds_last)
    {
      later.speeds_first -= static_cast<std::uint32_t>(speeds_removed);
    }
  }
  for (SpriteSequence& later : sheet.sequences)
  {
    later.first -= (later.first > first) ? removed : 0;
  }
}

std::size_t validate_sequences(SpriteSheet& sheet)
{
  std::size_t next = 0;
  std::size_t speeds = 0;
  bool packed = true;
  for (const SpriteSequence& sequence : sheet.sequences)
  {
    packed = packed and sequence.first == next and sequence.count > 0 and !sequence.name.empty();
    const std::size_t last = std::min<std::size_t>(sequence.first + sequence.count, sheet.groups.size());
    for (std::size_t i = std::min<std::size_t>(sequence.first, sheet.groups.size()); i < last; ++i)
    {
      const FrameGroup& group = sheet.groups[i];
      packed = packed and (group.speeds_count == 0 or group.speeds_first == speeds);
      speeds += group.speeds_count;
    }
    next += sequence.count;
  }
  if (packed and next == sheet.groups.size() and speeds == sheet.speeds.size())
  {
    return 0;
  }
  const std::size_t dropped = sheet.sequences.size();
  sheet.sequences.clear();
  sheet.groups.clear();
  sheet.speeds.clear();
  return dropped;
}

std::size_t find_binding(const AnimationSet& set, std::string_view action, std::string_view direction)
{
  for (std::size_t i = 0; i < set.bindings.size(); ++i)
  {
    if (set.bindings[i].action == action and set.bindings[i].direction == direction)
    {
      return i;
    }
  }
  return kNoBinding;
}

bool set_binding(AnimationSet& set, std::string_view action, std::string_view direction, const AnimationEntry& entry)
{
  if (action.empty())
  {
    return false;
  }
  if (const std::size_t found = find_binding(set, action, direction); found != kNoBinding)
  {
    set.bindings[found].entry = entry;
    return true;
  }
  if (set.bindings.size() >= kMaxAnimationBindings)
  {
    return false;
  }
  AnimationBinding binding;
  binding.action.assign(action);
  binding.direction.assign(direction);
  binding.entry = entry;
  set.bindings.push_back(binding);
  return true;
}

void clear_binding(AnimationSet& set, std::string_view action, std::string_view direction)
{
  if (const std::size_t found = find_binding(set, action, direction); found != kNoBinding)
  {
    set.bindings.erase(set.bindings.begin() + static_cast<std::ptrdiff_t>(found));
  }
}

bool known_binding(const AnimationSet& set, const AnimationBinding& binding)
{
  if (set.kind == AnimationKind::kStatic)
  {
    return binding.direction.empty() and name_index(kActivityNames, binding.action.view()) < kActivityNames.size();
  }
  return name_index(kActionNames, binding.action.view()) < kActionNames.size() and
    name_index(kDirectionNames, binding.direction.view()) < kDirectionNames.size();
}

}  // namespace lvl::level
