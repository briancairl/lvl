/**
 * @copyright 2026-present Brian Cairl
 *
 * @file frame_edit.cpp
 */

// C++ Standard Library
#include <algorithm>
#include <cmath>
#include <limits>

// LVL
#include "lvl/level/frame_edit.hpp"

namespace lvl::level
{
namespace
{

/// Frame <code>index</code> of <code>from</code>, the same part of the way through <code>to</code> of them
std::size_t stretched(std::size_t index, std::size_t from, std::size_t to)
{
  if (from <= 1 or to <= 1)
  {
    return 0;
  }
  // Rounded to the nearest, so that both ends land on both ends
  return (2 * index * (to - 1) + (from - 1)) / (2 * (from - 1));
}

bool same_sorting(const FrameSorting& a, const FrameSorting& b)
{
  return a.x_offset_min == b.x_offset_min and a.x_offset_max == b.x_offset_max and a.y_offset_min == b.y_offset_min and
    a.y_offset_max == b.y_offset_max;
}

/// What a group's sorting comes to: one that says nothing is read by gft as all zeros
FrameSorting effective_sorting(const FrameGroup& group) { return group.has_sorting ? group.sorting : FrameSorting{}; }

/// The new groups of a sequence as they are worked out, with speeds and offsets that index this buffer's own
struct Pieces
{
  explicit Pieces(memory::Arena& arena) :
      groups{memory::ArenaAllocator<FrameGroup>{arena}},
      speeds{memory::ArenaAllocator<float>{arena}},
      offsets{memory::ArenaAllocator<FrameOffset>{arena}}
  {}

  memory::Vector<FrameGroup> groups;
  memory::Vector<float> speeds;
  memory::Vector<FrameOffset> offsets;
};

/// Whether the ground cut out of the frames of <code>a</code> and of <code>b</code> is as far from them in both
bool same_ground(const FrameGroup& a, const FrameGroup& b)
{
  return a.has_beneath == b.has_beneath and
    (!a.has_beneath or
     (a.beneath_x - a.rect.x == b.beneath_x - b.rect.x and a.beneath_y - a.rect.y == b.beneath_y - b.rect.y));
}

/// Joins <code>b</code> onto <code>a</code> when the two are one lattice cut in half, or one frame repeated;
/// <code>b</code>'s speeds and offsets must follow <code>a</code>'s
bool join(FrameGroup& a, const FrameGroup& b)
{
  const bool repeated = a.layout == FrameLayout::kRepeat;
  if (
    a.layout != b.layout or a.layout == FrameLayout::kSingle or
    (!repeated and (a.start != 0 or a.stop != 0 or b.start != 0 or b.stop != 0)))
  {
    return false;
  }
  if (
    a.rect.w != b.rect.w or a.rect.h != b.rect.h or a.aabb != b.aabb or a.flip_x != b.flip_x or a.flip_y != b.flip_y or
    a.has_speed != b.has_speed or a.speed != b.speed or a.has_sorting != b.has_sorting or
    !same_sorting(effective_sorting(a), effective_sorting(b)) or !same_ground(a, b))
  {
    return false;
  }
  if (repeated)
  {
    a.offsets_count += (a.rect == b.rect) ? b.offsets_count : 0;
    return a.rect == b.rect;
  }
  // Speeds are listed from the first frame on, so a gap in the middle of them cannot be said
  if (b.speeds_count > 0 and a.speeds_count != frame_count(a))
  {
    return false;
  }
  const int right = a.rect.x + a.rect.w * a.cols;
  const int below = a.rect.y + a.rect.h * a.rows;
  constexpr int kMost = std::numeric_limits<std::uint16_t>::max();
  if (a.rows == 1 and b.rows == 1 and b.rect.y == a.rect.y and b.rect.x == right and a.cols + b.cols <= kMost)
  {
    a.cols = static_cast<std::uint16_t>(a.cols + b.cols);
  }
  else if (a.cols == b.cols and b.rect.x == a.rect.x and b.rect.y == below and a.rows + b.rows <= kMost)
  {
    a.rows = static_cast<std::uint16_t>(a.rows + b.rows);
  }
  else
  {
    return false;
  }
  a.speeds_count += b.speeds_count;
  return true;
}

/// Adds a group with the speeds and offsets it spans in <code>sheet</code>, joining what it completes
void push(Pieces& out, FrameGroup group, const SpriteSheet& sheet)
{
  const auto take = [](auto& to, const auto& from, std::uint32_t& first, std::size_t count) {
    const auto at = static_cast<std::uint32_t>(to.size());
    for (std::size_t i = 0; i < count; ++i)
    {
      to.push_back(from[first + i]);
    }
    first = at;
  };
  take(out.speeds, sheet.speeds, group.speeds_first, group.speeds_count);
  take(out.offsets, sheet.offsets, group.offsets_first, group.offsets_count);
  out.groups.push_back(group);
  // A row finished by this piece may in turn be the next row of the lattice above it
  while (out.groups.size() > 1 and join(out.groups[out.groups.size() - 2], out.groups.back()))
  {
    out.groups.pop_back();
  }
}

/// Adds frames <code>first</code> to <code>first + count</code> of a repeated frame as one, or of a grid as the
/// fewest whole grids they make
void push_run(Pieces& out, const SpriteSheet& sheet, const FrameGroup& grid, std::size_t first, std::size_t count)
{
  if (grid.layout == FrameLayout::kRepeat)
  {
    FrameGroup piece = grid;
    piece.offsets_first += static_cast<std::uint32_t>(first);
    piece.offsets_count = static_cast<std::uint32_t>(count);
    push(out, piece, sheet);
    return;
  }
  const std::size_t cols = std::max<std::size_t>(grid.cols, 1);
  while (count > 0)
  {
    const std::size_t flat = first + grid.start;
    const std::size_t column = flat % cols;
    const bool whole_rows = column == 0 and count >= cols;
    FrameGroup piece = grid;
    piece.rows = static_cast<std::uint16_t>(whole_rows ? count / cols : 1);
    piece.cols = static_cast<std::uint16_t>(whole_rows ? cols : std::min(count, cols - column));
    piece.start = 0;
    piece.stop = 0;
    piece.rect.x += grid.rect.w * static_cast<int>(column);
    piece.rect.y += grid.rect.h * static_cast<int>(flat / cols);
    piece.beneath_x += piece.rect.x - grid.rect.x;
    piece.beneath_y += piece.rect.y - grid.rect.y;
    const std::size_t taken = static_cast<std::size_t>(piece.rows) * piece.cols;
    // A list of speeds may be shorter than the frames it is for
    const std::size_t from = std::min<std::size_t>(first, grid.speeds_count);
    piece.speeds_first += static_cast<std::uint32_t>(from);
    piece.speeds_count = static_cast<std::uint32_t>(std::min<std::size_t>(taken, grid.speeds_count - from));
    push(out, piece, sheet);
    first += taken;
    count -= taken;
  }
}

/// How many of the <code>n</code> frames from <code>at</code> on are picked, of an animation <code>total</code> long
std::size_t picked_count(const FramePick& pick, std::size_t at, std::size_t n, std::size_t total)
{
  if (pick.every)
  {
    return n;
  }
  std::size_t count = 0;
  for (std::size_t i = 0; i < n; ++i)
  {
    count += pick.has(at + i, total) ? 1 : 0;
  }
  return count;
}

}  // namespace

float frame_field(const FrameGroup& group, FrameField field)
{
  // Halves are whole pixels, as they are where gft re-centres the box
  const FrameSorting sorting = effective_sorting(group);
  switch (field)
  {
  case FrameField::kBoxX:
    return static_cast<float>(group.aabb.x - group.rect.w / 2);
  case FrameField::kBoxY:
    return static_cast<float>(group.aabb.y - group.rect.h / 2);
  case FrameField::kBoxWidth:
    return static_cast<float>(group.aabb.w);
  case FrameField::kBoxHeight:
    return static_cast<float>(group.aabb.h);
  case FrameField::kReachLeft:
    return sorting.x_offset_min;
  case FrameField::kReachRight:
    return sorting.x_offset_max;
  case FrameField::kReachTop:
    return sorting.y_offset_min;
  case FrameField::kBaseline:
    return sorting.y_offset_max;
  }
  return 0.0F;
}

FrameEdit frame_edit_of(const FrameGroup& group)
{
  FrameEdit edit;
  for (std::size_t i = 0; i < kFrameFieldCount; ++i)
  {
    const auto field = static_cast<FrameField>(i);
    if (group.has_sorting or field < FrameField::kReachLeft)
    {
      edit.set(field, frame_field(group, field));
    }
  }
  edit.sorting = group.has_sorting;
  return edit;
}

bool apply_frame_edit(FrameGroup& group, const FrameEdit& edit)
{
  const FrameGroup was = group;
  const auto pixels = [&](FrameField field) {
    return static_cast<int>(std::lround(edit.values[static_cast<std::size_t>(field)]));
  };
  if (edit.has(FrameField::kBoxX))
  {
    group.aabb.x = pixels(FrameField::kBoxX) + group.rect.w / 2;
  }
  if (edit.has(FrameField::kBoxY))
  {
    group.aabb.y = pixels(FrameField::kBoxY) + group.rect.h / 2;
  }
  if (edit.has(FrameField::kBoxWidth))
  {
    group.aabb.w = std::max(pixels(FrameField::kBoxWidth), 0);
  }
  if (edit.has(FrameField::kBoxHeight))
  {
    group.aabb.h = std::max(pixels(FrameField::kBoxHeight), 0);
  }
  if (edit.sorting.has_value())
  {
    group.sorting = effective_sorting(group);
    group.has_sorting = *edit.sorting;
  }
  const auto reach = [&](FrameField field, float FrameSorting::*member) {
    if (edit.has(field))
    {
      group.sorting = effective_sorting(group);
      group.has_sorting = true;
      group.sorting.*member = edit.values[static_cast<std::size_t>(field)];
    }
  };
  reach(FrameField::kReachLeft, &FrameSorting::x_offset_min);
  reach(FrameField::kReachRight, &FrameSorting::x_offset_max);
  reach(FrameField::kReachTop, &FrameSorting::y_offset_min);
  reach(FrameField::kBaseline, &FrameSorting::y_offset_max);
  if (!group.has_sorting)
  {
    group.sorting = FrameSorting{};
  }
  return group.aabb != was.aabb or group.has_sorting != was.has_sorting or
    !same_sorting(effective_sorting(group), effective_sorting(was));
}

bool FramePick::has(std::size_t index, std::size_t count) const
{
  if (index >= count)
  {
    return false;
  }
  if (every)
  {
    return true;
  }
  const auto picked = [this](std::size_t i) { return i < frames.size() and frames.test(i); };
  if (align == FrameAlign::kNumber)
  {
    return picked(index);
  }
  if (length == 0)
  {
    return false;
  }
  if (count >= length)
  {
    return picked(stretched(index, count, length));
  }
  // Fewer frames than were picked from: each stands for several, and is picked if any of them is, so
  // that nothing picked is without a counterpart here
  for (std::size_t i = 0; i < std::min(length, frames.size()); ++i)
  {
    if (frames.test(i) and stretched(i, length, count) == index)
    {
      return true;
    }
  }
  return false;
}

FramePick repick(const FramePick& pick, std::size_t count)
{
  FramePick out = pick;
  out.length = count;
  if (pick.every or pick.align == FrameAlign::kStretch)
  {
    out.every = false;
    out.frames.reset();
    for (std::size_t i = 0; i < std::min(count, out.frames.size()); ++i)
    {
      out.frames.set(i, pick.has(i, count));
    }
  }
  return out;
}

void summarize_frames(
  const SpriteSheet& sheet,
  const SpriteSequence& sequence,
  const FramePick& pick,
  FrameSummary& summary)
{
  const std::size_t total = frame_count(sheet, sequence);
  const std::size_t last = std::min<std::size_t>(sequence.first + sequence.count, sheet.groups.size());
  std::size_t at = 0;
  for (std::size_t g = sequence.first; g < last; ++g)
  {
    const FrameGroup& group = sheet.groups[g];
    const std::size_t n = frame_count(group);
    const std::size_t picked = picked_count(pick, at, n, total);
    at += n;
    if (picked == 0)
    {
      continue;
    }
    for (std::size_t i = 0; i < kFrameFieldCount; ++i)
    {
      const float value = frame_field(group, static_cast<FrameField>(i));
      if (summary.frames == 0)
      {
        summary.values[i] = value;
      }
      else if (summary.values[i] != value)
      {
        summary.mixed.set(i);
      }
    }
    summary.frames += picked;
    summary.sorted += group.has_sorting ? picked : 0;
  }
}

Status edit_frames(
  SpriteSheet& sheet,
  std::size_t index,
  const FramePick& pick,
  const FrameEdit& edit,
  memory::Arena& scratch,
  std::size_t* changed)
{
  if (changed != nullptr)
  {
    *changed = 0;
  }
  if (index >= sheet.sequences.size())
  {
    return Status::error("there is no such sequence to edit");
  }
  const SpriteSequence sequence = sheet.sequences[index];
  const std::size_t total = frame_count(sheet, sequence);
  const std::size_t first = std::min<std::size_t>(sequence.first, sheet.groups.size());
  const std::size_t last = std::min<std::size_t>(first + sequence.count, sheet.groups.size());

  const memory::Scope scope{scratch};
  Pieces pieces{scratch};
  std::size_t count = 0;
  std::size_t at = 0;
  std::size_t old_speeds = 0;
  std::size_t old_offsets = 0;
  for (std::size_t g = first; g < last; ++g)
  {
    const FrameGroup& group = sheet.groups[g];
    const std::size_t n = frame_count(group);
    const std::size_t picked = picked_count(pick, at, n, total);
    FrameGroup edited = group;
    const bool differs = picked > 0 and apply_frame_edit(edited, edit);
    count += differs ? picked : 0;
    if (!differs or picked == n)
    {
      push(pieces, edited, sheet);
    }
    else
    {
      // A single frame is never picked in part, so this is a grid or a repeated frame
      for (std::size_t from = 0; from < n;)
      {
        const bool in = pick.has(at + from, total);
        std::size_t to = from + 1;
        while (to < n and pick.has(at + to, total) == in)
        {
          ++to;
        }
        push_run(pieces, sheet, in ? edited : group, from, to - from);
        from = to;
      }
    }
    old_speeds += group.speeds_count;
    old_offsets += group.offsets_count;
    at += n;
  }
  if (count == 0)
  {
    return Status::okay();
  }
  if (sheet.groups.size() - (last - first) + pieces.groups.size() > kMaxFrameGroups)
  {
    return Status::error(
      "'%s' would be cut into more frame groups than a sheet holds (%zu)", sequence.name.c_str(), kMaxFrameGroups);
  }

  // The tables stay packed in listing order: the sequence's part of each is swapped for the pieces,
  // and what comes after moves along
  std::size_t speeds_at = 0;
  std::size_t offsets_at = 0;
  for (std::size_t g = 0; g < first; ++g)
  {
    speeds_at += sheet.groups[g].speeds_count;
    offsets_at += sheet.groups[g].offsets_count;
  }
  const auto replace = [](auto& table, std::size_t from, std::size_t old_count, const auto& with) {
    const std::size_t shared = std::min(old_count, with.size());
    std::copy_n(with.begin(), shared, table.begin() + static_cast<std::ptrdiff_t>(from));
    const auto rest = table.begin() + static_cast<std::ptrdiff_t>(from + shared);
    if (old_count > shared)
    {
      table.erase(rest, rest + static_cast<std::ptrdiff_t>(old_count - shared));
    }
    else
    {
      table.insert(rest, with.begin() + static_cast<std::ptrdiff_t>(shared), with.end());
    }
  };
  replace(sheet.groups, first, last - first, pieces.groups);
  replace(sheet.speeds, speeds_at, old_speeds, pieces.speeds);
  replace(sheet.offsets, offsets_at, old_offsets, pieces.offsets);
  std::uint32_t next = 0;
  std::uint32_t next_offset = 0;
  for (FrameGroup& group : sheet.groups)
  {
    group.speeds_first = (group.speeds_count > 0) ? next : 0;
    next += group.speeds_count;
    group.offsets_first = (group.offsets_count > 0) ? next_offset : 0;
    next_offset += group.offsets_count;
  }
  next = 0;
  for (std::size_t s = 0; s < sheet.sequences.size(); ++s)
  {
    SpriteSequence& each = sheet.sequences[s];
    each.count = (s == index) ? static_cast<std::uint32_t>(pieces.groups.size()) : each.count;
    each.first = next;
    next += each.count;
  }
  if (changed != nullptr)
  {
    *changed = count;
  }
  return Status::okay();
}

std::string_view sequence_stem(std::string_view name)
{
  std::string_view stem = name;
  for (const std::string_view suffix : kDirectionSuffixes)
  {
    // "down_right" ends in "right" as well, so the longest suffix is the direction
    const std::size_t cut = suffix.size() + 1;
    if (
      name.size() > cut and name.substr(name.size() - suffix.size()) == suffix and name[name.size() - cut] == '_' and
      name.size() - cut < stem.size())
    {
      stem = name.substr(0, name.size() - cut);
    }
  }
  return stem;
}

}  // namespace lvl::level
