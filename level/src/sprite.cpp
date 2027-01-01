/**
 * @copyright 2026-present Brian Cairl
 *
 * @file sprite.cpp
 */

// C++ Standard Library
#include <algorithm>
#include <cmath>
#include <numbers>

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

PixelRect dragged_rect(int from_x, int from_y, int to_x, int to_y, int atlas_width, int atlas_height)
{
  const int left = std::max(std::min(from_x, to_x), 0);
  const int top = std::max(std::min(from_y, to_y), 0);
  const int right = std::min(std::max(from_x, to_x) + 1, atlas_width);
  const int bottom = std::min(std::max(from_y, to_y) + 1, atlas_height);
  return (right > left and bottom > top) ? PixelRect{left, top, right - left, bottom - top} : PixelRect{};
}

PixelRect lattice_frame(const PixelRect& area, int rows, int cols, int atlas_width, int atlas_height)
{
  if (area.empty() or area.x < 0 or area.y < 0 or rows < 1 or cols < 1)
  {
    return PixelRect{};
  }
  const auto step = [](int size, int count, int room) {
    int nearest = size / count;
    const int over = (size % count) * 2;
    if (over > count or (over == count and nearest % 2 != 0))
    {
      ++nearest;
    }
    return std::min(std::max(nearest, 1), room / count);
  };
  const PixelRect frame{
    area.x, area.y, step(area.w, cols, atlas_width - area.x), step(area.h, rows, atlas_height - area.y)};
  return frame.empty() ? PixelRect{} : frame;
}

PixelRect frame_lattice(const FrameGroup& group)
{
  const std::size_t count = frame_count(group);
  if (count == 0 or group.rect.empty())
  {
    return PixelRect{};
  }
  PixelRect out = group.rect;
  if (group.layout == FrameLayout::kGrid)
  {
    const std::size_t cols = std::max<std::size_t>(group.cols, 1);
    const std::size_t last = group.start + count - 1;
    out.w *= static_cast<int>((last < cols) ? last + 1 : cols);
    out.h *= static_cast<int>(last / cols + 1);
  }
  return out;
}

void set_group_rect(FrameGroup& group, const PixelRect& rect)
{
  if (group.has_beneath)
  {
    const PixelRect was = frame_lattice(group);
    const PixelRect& first = group.rect;
    group.beneath_x += rect.x - first.x;
    group.beneath_y += rect.y - first.y;
    group.rect = rect;
    const PixelRect now = frame_lattice(group);
    group.has_beneath =
      now.x < was.x + was.w and was.x < now.x + now.w and now.y < was.y + was.h and was.y < now.y + now.h;
  }
  group.rect = rect;
}

std::size_t frame_count(const FrameGroup& group)
{
  if (group.layout == FrameLayout::kSingle)
  {
    return 1;
  }
  if (group.layout == FrameLayout::kRepeat)
  {
    return group.offsets_count;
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
    else if (group.layout == FrameLayout::kRepeat and group.offsets_first + at < sheet.offsets.size())
    {
      out.offset = sheet.offsets[group.offsets_first + at];
    }
    if (group.has_beneath)
    {
      out.beneath = PixelRect{
        group.beneath_x + out.rect.x - group.rect.x,
        group.beneath_y + out.rect.y - group.rect.y,
        out.rect.w,
        out.rect.h};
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
  std::size_t speed_count,
  const FrameOffset* offsets,
  std::size_t offset_count)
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
  std::size_t needed_offsets = 0;
  for (std::size_t i = 0; i < count; ++i)
  {
    needed += groups[i].speeds_count;
    needed_offsets += groups[i].offsets_count;
  }
  if (sheet.speeds.size() + needed > kMaxFrameSpeeds or sheet.offsets.size() + needed_offsets > kMaxFrameOffsets)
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
    // The caller's speeds and offsets point at its own buffers; re-span them into the sheet's tables
    const auto take = [](auto& table, std::uint32_t& first, std::size_t n, const auto* from, std::size_t from_count) {
      const auto at = static_cast<std::uint32_t>(table.size());
      for (std::size_t j = first; j < first + n; ++j)
      {
        table.push_back((from != nullptr and j < from_count) ? from[j] : std::decay_t<decltype(*from)>{});
      }
      first = (n > 0) ? at : 0;
    };
    take(sheet.speeds, group.speeds_first, group.speeds_count, speeds, speed_count);
    take(sheet.offsets, group.offsets_first, group.offsets_count, offsets, offset_count);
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
  // The speeds and offsets the dropped groups span go with them, and the later groups' spans close up
  const auto drop = [&](auto& table, std::uint32_t FrameGroup::*span_first, std::uint32_t FrameGroup::*span_count) {
    std::size_t from = table.size();
    std::size_t to = 0;
    for (std::size_t i = first; i < last; ++i)
    {
      const FrameGroup& group = sheet.groups[i];
      if (group.*span_count > 0)
      {
        from = std::min<std::size_t>(from, group.*span_first);
        to = std::max<std::size_t>(to, group.*span_first + group.*span_count);
      }
    }
    if (to <= from)
    {
      return;
    }
    table.erase(table.begin() + static_cast<std::ptrdiff_t>(from), table.begin() + static_cast<std::ptrdiff_t>(to));
    for (std::size_t i = last; i < sheet.groups.size(); ++i)
    {
      FrameGroup& later = sheet.groups[i];
      later.*span_first -= (later.*span_count > 0) ? static_cast<std::uint32_t>(to - from) : 0;
    }
  };
  drop(sheet.speeds, &FrameGroup::speeds_first, &FrameGroup::speeds_count);
  drop(sheet.offsets, &FrameGroup::offsets_first, &FrameGroup::offsets_count);
  sheet.groups.erase(
    sheet.groups.begin() + static_cast<std::ptrdiff_t>(first),
    sheet.groups.begin() + static_cast<std::ptrdiff_t>(last));
  sheet.sequences.erase(sheet.sequences.begin() + static_cast<std::ptrdiff_t>(index));
  const auto removed = static_cast<std::uint32_t>(last - first);
  for (SpriteSequence& later : sheet.sequences)
  {
    later.first -= (later.first > first) ? removed : 0;
  }
}

bool set_frame_offsets(SpriteSheet& sheet, std::size_t group, const FrameOffset* offsets, std::size_t count)
{
  if (group >= sheet.groups.size())
  {
    return false;
  }
  FrameGroup& edited = sheet.groups[group];
  if (sheet.offsets.size() - edited.offsets_count + count > kMaxFrameOffsets)
  {
    return false;
  }
  // The tables are packed in the order the groups are listed, so a group's place in one follows from
  // those before it, and those after it move along
  const auto replace = [&](
                         auto& table,
                         std::uint32_t FrameGroup::*span_first,
                         std::uint32_t FrameGroup::*span_count,
                         const auto* with,
                         std::size_t with_count) {
    std::ptrdiff_t at = 0;
    for (std::size_t g = 0; g < group; ++g)
    {
      at += sheet.groups[g].*span_count;
    }
    table.erase(table.begin() + at, table.begin() + at + edited.*span_count);
    table.insert(table.begin() + at, with, with + with_count);
    edited.*span_count = static_cast<std::uint32_t>(with_count);
    std::uint32_t next = 0;
    for (FrameGroup& each : sheet.groups)
    {
      each.*span_first = (each.*span_count > 0) ? next : 0;
      next += each.*span_count;
    }
  };
  replace(sheet.offsets, &FrameGroup::offsets_first, &FrameGroup::offsets_count, offsets, count);
  if (count > 0)
  {
    // The speeds of the grid it was are of frames it no longer has
    replace(sheet.speeds, &FrameGroup::speeds_first, &FrameGroup::speeds_count, static_cast<const float*>(nullptr), 0);
  }
  edited.layout = (count > 0) ? FrameLayout::kRepeat : FrameLayout::kSingle;
  return true;
}

void offset_bounds(const SpriteSheet& sheet, const SpriteSequence& sequence, FrameOffset& low, FrameOffset& high)
{
  low = high = FrameOffset{};
  const std::size_t last = std::min<std::size_t>(sequence.first + sequence.count, sheet.groups.size());
  for (std::size_t g = std::min<std::size_t>(sequence.first, sheet.groups.size()); g < last; ++g)
  {
    const FrameGroup& group = sheet.groups[g];
    const std::size_t end = std::min<std::size_t>(group.offsets_first + group.offsets_count, sheet.offsets.size());
    for (std::size_t i = group.offsets_first; i < end; ++i)
    {
      const FrameOffset& offset = sheet.offsets[i];
      low = FrameOffset{std::min(low.x, offset.x), std::min(low.y, offset.y)};
      high = FrameOffset{std::max(high.x, offset.x), std::max(high.y, offset.y)};
    }
  }
}

FrameOffset motion_offset(const FrameMotion& motion, std::size_t index)
{
  const double turn = 2.0 * std::numbers::pi * static_cast<double>(index) / std::max(motion.frames, 1);
  double along_x = std::sin(turn);
  double along_y = along_x;
  switch (motion.path)
  {
  case MotionPath::kSway:
    break;
  case MotionPath::kHop:
    // Half a turn, over which the sine only goes out and back
    along_x = std::sin(turn / 2.0);
    along_y = along_x;
    break;
  case MotionPath::kCircle:
    along_y = std::cos(turn);
    break;
  }
  // Nobody can see a hundredth of a pixel, and it reads better in the file than what a sine comes to
  const double steps = motion.whole ? 1.0 : 100.0;
  // Adding zero makes a negative zero, which a file would have as "-0.0", a plain one
  const auto placed = [&](float reach, double along) {
    return static_cast<float>(std::round(static_cast<double>(reach) * along * steps) / steps) + 0.0F;
  };
  return FrameOffset{placed(motion.x, along_x), placed(motion.y, along_y)};
}

std::size_t validate_sequences(SpriteSheet& sheet)
{
  std::size_t next = 0;
  std::size_t speeds = 0;
  std::size_t offsets = 0;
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
      packed = packed and (group.offsets_count == 0 or group.offsets_first == offsets);
      packed = packed and (group.layout == FrameLayout::kRepeat) == (group.offsets_count > 0);
      offsets += group.offsets_count;
    }
    next += sequence.count;
  }
  if (packed and next == sheet.groups.size() and speeds == sheet.speeds.size() and offsets == sheet.offsets.size())
  {
    return 0;
  }
  const std::size_t dropped = sheet.sequences.size();
  sheet.sequences.clear();
  sheet.groups.clear();
  sheet.speeds.clear();
  sheet.offsets.clear();
  return dropped;
}

std::size_t
find_binding(const AnimationSet& set, std::string_view action, std::string_view direction, std::string_view season)
{
  for (std::size_t i = 0; i < set.bindings.size(); ++i)
  {
    const AnimationBinding& binding = set.bindings[i];
    if (binding.action == action and binding.direction == direction and binding.season == season)
    {
      return i;
    }
  }
  return kNoBinding;
}

std::size_t
binding_in_season(const AnimationSet& set, std::string_view action, std::string_view direction, std::string_view season)
{
  if (!season.empty())
  {
    if (const std::size_t own = find_binding(set, action, direction, season);
        own != kNoBinding and !set.bindings[own].entry.frames.empty())
    {
      return own;
    }
  }
  return find_binding(set, action, direction);
}

bool set_binding(
  AnimationSet& set,
  std::string_view action,
  std::string_view direction,
  const AnimationEntry& entry,
  std::string_view season)
{
  if (action.empty())
  {
    return false;
  }
  if (const std::size_t found = find_binding(set, action, direction, season); found != kNoBinding)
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
  binding.season.assign(season);
  binding.entry = entry;
  set.bindings.push_back(binding);
  return true;
}

void clear_binding(AnimationSet& set, std::string_view action, std::string_view direction, std::string_view season)
{
  if (const std::size_t found = find_binding(set, action, direction, season); found != kNoBinding)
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
