/**
 * @copyright 2026-present Brian Cairl
 *
 * @file accumulation.hpp
 *
 * How much of the snow that falls on a tile stays where on it: the masks that tiles name
 * (<code>TileInfo::accumulation_mask</code>), which of the ones stacked at a cell counts, and drawing them
 * into the atlas.
 */
#pragma once

// C++ Standard Library
#include <cstddef>
#include <cstdint>
#include <string_view>

// LVL
#include "lvl/core/image.hpp"
#include "lvl/core/memory.hpp"
#include "lvl/core/status.hpp"
#include "lvl/level/level.hpp"
#include "lvl/level/tileset.hpp"

namespace lvl::level
{

/**
 * @brief How much of the snow stays at a pixel of a mask, 0 for none and 255 for all of it
 *
 * How light it is times how opaque, so that a mask may be painted in black and white, or as the snow itself
 * with nothing around it. The game reads them the same way.
 */
[[nodiscard]] constexpr std::uint8_t accumulation_at(const image::Rgba& pixel)
{
  return static_cast<std::uint8_t>((static_cast<unsigned>(pixel.r) * pixel.a + 127U) / 255U);
}

/// The pixel a mask is written as: the snow, as opaque as there is much of it
[[nodiscard]] constexpr image::Rgba accumulation_pixel(std::uint8_t amount)
{
  return image::Rgba{255, 255, 255, amount};
}

/**
 * @brief How much of the snow stays at a pixel of something that stands on the ground, going by its mask there
 *
 * None lies on what is less than half opaque, which is what a shadow or the air around it is. The game goes
 * by the same.
 */
[[nodiscard]] constexpr std::uint8_t accumulation_on(const image::Rgba& art, const image::Rgba& mask)
{
  return (art.a < 128) ? std::uint8_t{0} : accumulation_at(mask);
}

struct Accumulation
{
  /// There is a tile here at all, for snow to lie on
  bool ground = false;
  /// The tile that masks it, or empty where all of it stays
  TileRef mask = kEmptyTile;
};

/**
 * @brief Which mask counts at a cell, given by its index, in <code>season</code>
 *
 * The topmost tile on a visible layer that says anything: one with a mask has that count, and one without
 * that is ground of some kind (it has a semantic type) covers up those under it. A tile that is neither,
 * a flower or a fence, has no say, and neither has one that the game draws standing among its objects
 * (<code>stands</code>), whose mask is for the snow on itself. This is the rule the game goes by.
 */
[[nodiscard]] Accumulation
accumulation_of(const TileSets& tilesets, const Level& level, std::size_t cell, std::string_view season = {});

/// Whether the game sorts <code>tile</code>, as drawn on <code>layer</code>, among the things standing on the map
[[nodiscard]] inline bool stands(const Layer& layer, const TileInfo& tile) { return layer.z_sorted and !tile.beneath; }

/// Writes how much stays at each pixel of <code>tile</code> to <code>out</code>, in rows; 255 all over without a mask
void read_accumulation_mask(const TileSet& tileset, const image::Image& atlas, TileIndex tile, std::uint8_t* out);

struct AccumulationMasks
{
  /// By tile given: the tile that masks it, or kNoTileIndex for one that keeps everything
  TileIndex* masks = nullptr;
  /// Tiles new to the atlas, the first at the index after the last one there was
  std::size_t added = 0;
  /// The atlas with the masks in it
  image::Image atlas;
};

/**
 * @brief Draws masks for some tiles into a copy of their atlas
 *
 * <code>amounts</code> has a byte for each pixel of each of them, tile by tile, as
 * <code>read_accumulation_mask</code> gives them. Alike masks share a tile. One is drawn over the mask that the
 * tile had where nothing else uses that, so that going back to a mask again and again does not grow the atlas,
 * and otherwise into whole rows added below, where it moves no tile that is there. Only a tile that is hidden is
 * ever drawn over, as those added here are to be: one that is not may have been painted on a map.
 *
 * Everything comes from <code>arena</code>.
 */
Status draw_accumulation_masks(
  const TileSet& tileset,
  const image::Image& atlas,
  const TileIndex* tiles,
  const std::uint8_t* amounts,
  std::size_t count,
  memory::Arena& arena,
  AccumulationMasks& out);

/// Slices <code>tileset</code> for its new atlas, points the tiles at their masks and hides those from the palette
void apply_accumulation_masks(
  TileSet& tileset,
  const TileIndex* tiles,
  std::size_t count,
  const AccumulationMasks& masks);

}  // namespace lvl::level
