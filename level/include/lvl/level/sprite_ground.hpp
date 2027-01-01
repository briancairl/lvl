/**
 * @copyright 2026-present Brian Cairl
 *
 * @file sprite_ground.hpp
 *
 * Cutting the flat ground out of the sprites of a sheet, as the split tool does out of tiles: the grass a tree
 * stands on, or the shadow under a rock, moved to a place of its own on the atlas for a game to draw beneath
 * the characters walking over it while the rest still stands among them.
 *
 * Frames lie anywhere on an atlas, and several sequences may be cut from the same pixels. So what is painted is
 * the atlas, and every group of frames that has any of what is painted gets its ground, whichever sequence it was
 * painted in. That ground is laid out as the group's frames are, so that one place says where all of it is
 * (<code>FrameGroup::beneath_x</code>), in new rows at the bottom of the atlas, which moves no frame there is.
 */
#pragma once

// C++ Standard Library
#include <cstddef>
#include <cstdint>

// LVL
#include "lvl/core/image.hpp"
#include "lvl/core/memory.hpp"
#include "lvl/core/status.hpp"
#include "lvl/level/sprite.hpp"

namespace lvl::level
{

/// Where the ground of one group of frames goes, from where its frames are
struct SpriteGroundMove
{
  int x = 0;
  int y = 0;
  /// Some of the group is painted; nothing about it changes otherwise
  bool cut = false;
};

/// What cutting the painted ground out of a sheet comes to
struct SpriteGroundPlan
{
  explicit SpriteGroundPlan(memory::Arena& arena) : moves{memory::ArenaAllocator<SpriteGroundMove>{arena}} {}

  /// One for each of the sheet's groups
  memory::Vector<SpriteGroundMove> moves;
  /// The height of the atlas with the ground in it, which is the one it has if there was room for all of it
  int height = 0;
  /// How many groups, and how many sequences, have some of their ground cut out
  std::size_t groups = 0;
  std::size_t sequences = 0;
};

/**
 * @brief Works out where the ground goes that is painted in <code>mask</code>, a byte per pixel of the atlas
 *
 * Only pixels there is something to see of are ground, so nothing comes of painting over empty ones. Groups cut from
 * the same pixels share their ground, and one that had some cut out before has the rest put with it.
 *
 * The plan is allocated from <code>arena</code>, which has to be the one it was made with. One with no
 * <code>groups</code> has nothing to cut. It is an error if frames with ground in them reach out of the atlas.
 */
Status plan_sprite_ground(
  const SpriteSheet& sheet,
  const image::Image& atlas,
  const std::uint8_t* mask,
  memory::Arena& arena,
  SpriteGroundPlan& plan);

/**
 * @brief Draws the atlas with the painted pixels moved to where <code>plan</code> has them, in <code>arena</code>
 *
 * Moved and not copied, or the ground would be drawn twice.
 */
Status draw_sprite_ground(
  const SpriteSheet& sheet,
  const SpriteGroundPlan& plan,
  const image::Image& atlas,
  const std::uint8_t* mask,
  memory::Arena& arena,
  image::Image& out);

/// Draws the mask for the snow on the sheet to go with that atlas: as big, and the same for the ground that was moved
Status move_accumulation_mask(
  const SpriteSheet& sheet,
  const SpriteGroundPlan& plan,
  const image::Image& atlas,
  const std::uint8_t* mask,
  const image::Image& accumulation,
  memory::Arena& arena,
  image::Image& out);

/// Has the groups of the sheet say where their ground is. The atlas is for the caller to change
void apply_sprite_ground(SpriteSheet& sheet, const SpriteGroundPlan& plan);

/**
 * @brief Gives <code>group</code> the ground that was cut out of where it is cut from, if any was
 *
 * For frames that are cut from an atlas after the ground was: a group of the sheet has to have been cut from all of
 * the same place.
 */
bool adopt_ground(const SpriteSheet& sheet, FrameGroup& group);

}  // namespace lvl::level
