/**
 * @copyright 2026-present Brian Cairl
 *
 * @file sprite_ground.cpp
 */

// C++ Standard Library
#include <algorithm>

// LVL
#include "lvl/level/sprite_ground.hpp"

namespace lvl::level
{
namespace
{

/// A part of the atlas whose ground is not anywhere yet
struct Block
{
  PixelRect rect;
  std::size_t group = 0;
};

bool holds(const PixelRect& outer, const PixelRect& inner)
{
  return inner.x >= outer.x and inner.y >= outer.y and inner.x + inner.w <= outer.x + outer.w and
    inner.y + inner.h <= outer.y + outer.h;
}

/// Whether the pixel at <code>at</code> is ground to be moved
bool is_ground(const image::Image& atlas, const std::uint8_t* mask, std::size_t at)
{
  return mask[at] != 0 and atlas.pixels[at].a != 0;
}

bool has_ground(const image::Image& atlas, const std::uint8_t* mask, const PixelRect& rect)
{
  const int right = std::min(rect.x + rect.w, atlas.width);
  const int bottom = std::min(rect.y + rect.h, atlas.height);
  for (int y = std::max(rect.y, 0); y < bottom; ++y)
  {
    for (int x = std::max(rect.x, 0); x < right; ++x)
    {
      if (is_ground(atlas, mask, static_cast<std::size_t>(y) * atlas.width + x))
      {
        return true;
      }
    }
  }
  return false;
}

/// The name of the sequence that group <code>g</code> is of, to say what is wrong with it
const char* name_of(const SpriteSheet& sheet, std::size_t g)
{
  const auto found = std::find_if(sheet.sequences.begin(), sheet.sequences.end(), [g](const SpriteSequence& s) {
    return g >= s.first and g - s.first < s.count;
  });
  return (found == sheet.sequences.end()) ? "" : found->name.c_str();
}

/// The move of a group that has ground already
SpriteGroundMove move_of(const FrameGroup& group)
{
  return SpriteGroundMove{group.beneath_x - group.rect.x, group.beneath_y - group.rect.y, true};
}

/// The move that <code>rect</code> has as a part of what some group with ground is cut from, if it is part of any
SpriteGroundMove find_move(const SpriteSheet& sheet, const PixelRect& rect)
{
  const auto found = std::find_if(sheet.groups.begin(), sheet.groups.end(), [&rect](const FrameGroup& group) {
    return group.has_beneath and holds(frame_lattice(group), rect);
  });
  return (found == sheet.groups.end()) ? SpriteGroundMove{} : move_of(*found);
}

/// Copies <code>source</code> into an image of the plan's height, the rows under it empty
Status grow(const SpriteGroundPlan& plan, const image::Image& source, memory::Arena& arena, image::Image& out)
{
  const auto width = static_cast<std::size_t>(source.width);
  const std::size_t pixels = width * static_cast<std::size_t>(plan.height);
  // As big as the user's art, so running out is an error of theirs and not of ours
  if (plan.height < source.height or memory::available(arena) < pixels * sizeof(image::Rgba) + 64)
  {
    return Status::error("not enough memory for an atlas of %dx%d pixels", source.width, plan.height);
  }
  out.width = source.width;
  out.height = plan.height;
  out.pixels = memory::allocate<image::Rgba>(arena, pixels);
  std::copy_n(source.pixels, source.size(), out.pixels);
  std::fill_n(out.pixels + source.size(), pixels - source.size(), image::Rgba{0, 0, 0, 0});
  return Status::okay();
}

/// Calls <code>fn(from, to)</code>, both indices of pixels, for every pixel of ground and place it goes to
template <typename FnT>
void for_each_moved(
  const SpriteSheet& sheet,
  const SpriteGroundPlan& plan,
  const image::Image& atlas,
  const std::uint8_t* mask,
  const FnT& fn)
{
  for (std::size_t g = 0; g < std::min(plan.moves.size(), sheet.groups.size()); ++g)
  {
    const SpriteGroundMove& move = plan.moves[g];
    if (!move.cut)
    {
      continue;
    }
    const PixelRect r = frame_lattice(sheet.groups[g]);
    for (int y = r.y; y < r.y + r.h; ++y)
    {
      for (int x = r.x; x < r.x + r.w; ++x)
      {
        const std::size_t from = static_cast<std::size_t>(y) * atlas.width + x;
        if (is_ground(atlas, mask, from))
        {
          fn(from, static_cast<std::size_t>(y + move.y) * atlas.width + static_cast<std::size_t>(x + move.x));
        }
      }
    }
  }
}

}  // namespace

Status plan_sprite_ground(
  const SpriteSheet& sheet,
  const image::Image& atlas,
  const std::uint8_t* mask,
  memory::Arena& arena,
  SpriteGroundPlan& plan)
{
  const std::size_t count = sheet.groups.size();
  plan.height = atlas.height;
  plan.groups = 0;
  plan.sequences = 0;
  plan.moves.clear();
  if (memory::available(arena) < count * (sizeof(SpriteGroundMove) + sizeof(Block)) + 128)
  {
    return Status::error("not enough memory to work out where the ground goes");
  }
  plan.moves.resize(count);

  const memory::Scope scope{arena};
  auto* const blocks = memory::allocate<Block>(arena, count + 1);
  std::size_t waiting = 0;
  const PixelRect whole{0, 0, atlas.width, atlas.height};
  for (std::size_t g = 0; g < count; ++g)
  {
    const FrameGroup& group = sheet.groups[g];
    const PixelRect rect = frame_lattice(group);
    if (rect.empty() or !has_ground(atlas, mask, rect))
    {
      continue;
    }
    if (!holds(whole, rect))
    {
      return Status::error("the frames of '%s' reach out of the atlas", name_of(sheet, g));
    }
    ++plan.groups;
    SpriteGroundMove& move = plan.moves[g];
    move = group.has_beneath ? move_of(group) : find_move(sheet, rect);
    if (!move.cut)
    {
      blocks[waiting++] = Block{rect, g};
    }
    else if (!holds(whole, PixelRect{rect.x + move.x, rect.y + move.y, rect.w, rect.h}))
    {
      return Status::error("the ground that '%s' has is not on the atlas", name_of(sheet, g));
    }
  }

  // Biggest first, so that what a group shares with a bigger one is there by the time it is looked for
  std::sort(blocks, blocks + waiting, [](const Block& a, const Block& b) {
    const std::int64_t area_a = static_cast<std::int64_t>(a.rect.w) * a.rect.h;
    const std::int64_t area_b = static_cast<std::int64_t>(b.rect.w) * b.rect.h;
    return (area_a != area_b) ? area_a > area_b : a.group < b.group;
  });
  // Side by side along the bottom, and then along the bottom of those
  int x = 0;
  int y = atlas.height;
  std::size_t placed = 0;
  for (std::size_t b = 0; b < waiting; ++b)
  {
    const Block block = blocks[b];
    SpriteGroundMove& move = plan.moves[block.group];
    const Block* const same =
      std::find_if(blocks, blocks + placed, [&block](const Block& other) { return holds(other.rect, block.rect); });
    if (same != blocks + placed)
    {
      move = plan.moves[same->group];
      continue;
    }
    if (x + block.rect.w > atlas.width)
    {
      x = 0;
      y = plan.height;
    }
    move = SpriteGroundMove{x - block.rect.x, y - block.rect.y, true};
    x += block.rect.w;
    plan.height = std::max(plan.height, y + block.rect.h);
    blocks[placed++] = block;
  }

  for (const SpriteSequence& sequence : sheet.sequences)
  {
    const std::size_t last = std::min<std::size_t>(sequence.first + sequence.count, count);
    bool cut = false;
    for (std::size_t g = sequence.first; g < last; ++g)
    {
      cut = cut or plan.moves[g].cut;
    }
    plan.sequences += cut ? 1 : 0;
  }
  return Status::okay();
}

Status draw_sprite_ground(
  const SpriteSheet& sheet,
  const SpriteGroundPlan& plan,
  const image::Image& atlas,
  const std::uint8_t* mask,
  memory::Arena& arena,
  image::Image& out)
{
  if (const Status s = grow(plan, atlas, arena, out); !s.ok)
  {
    return s;
  }
  // All of it taken before any is put down, since one pixel may be in the ground of several groups
  for_each_moved(
    sheet, plan, atlas, mask, [&](std::size_t from, std::size_t) { out.pixels[from] = image::Rgba{0, 0, 0, 0}; });
  for_each_moved(
    sheet, plan, atlas, mask, [&](std::size_t from, std::size_t to) { out.pixels[to] = atlas.pixels[from]; });
  return Status::okay();
}

Status move_accumulation_mask(
  const SpriteSheet& sheet,
  const SpriteGroundPlan& plan,
  const image::Image& atlas,
  const std::uint8_t* mask,
  const image::Image& accumulation,
  memory::Arena& arena,
  image::Image& out)
{
  if (accumulation.width != atlas.width or accumulation.height != atlas.height)
  {
    return Status::error("the snow mask is not as big as the atlas it is for");
  }
  if (const Status s = grow(plan, accumulation, arena, out); !s.ok)
  {
    return s;
  }
  for_each_moved(
    sheet, plan, atlas, mask, [&](std::size_t from, std::size_t to) { out.pixels[to] = accumulation.pixels[from]; });
  return Status::okay();
}

void apply_sprite_ground(SpriteSheet& sheet, const SpriteGroundPlan& plan)
{
  for (std::size_t g = 0; g < std::min(plan.moves.size(), sheet.groups.size()); ++g)
  {
    if (const SpriteGroundMove& move = plan.moves[g]; move.cut)
    {
      FrameGroup& group = sheet.groups[g];
      group.beneath_x = group.rect.x + move.x;
      group.beneath_y = group.rect.y + move.y;
      group.has_beneath = true;
    }
  }
}

bool adopt_ground(const SpriteSheet& sheet, FrameGroup& group)
{
  const PixelRect rect = frame_lattice(group);
  const SpriteGroundMove move = rect.empty() ? SpriteGroundMove{} : find_move(sheet, rect);
  if (move.cut)
  {
    group.beneath_x = group.rect.x + move.x;
    group.beneath_y = group.rect.y + move.y;
    group.has_beneath = true;
  }
  return move.cut;
}

}  // namespace lvl::level
