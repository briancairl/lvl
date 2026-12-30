/**
 * @copyright 2026-present Brian Cairl
 *
 * @file merge.hpp
 *
 * Squashing tile layers without changing what the map looks like. A cell holds one tile, so where
 * several show through one another no tile the tileset has will do: one is drawn for each different
 * stack there is, and appended to the atlas, where it moves no tile that is already there.
 *
 * In three steps, since the middle one is slow and must not touch the level: <code>plan_merge</code>
 * finds the stacks, <code>draw_merged</code> draws them into a copy of the atlas, and
 * <code>add_merged</code> and <code>squash_merged</code> put the result in the tileset and the level.
 */
#pragma once

// C++ Standard Library
#include <array>
#include <cstddef>
#include <cstdint>

// LVL
#include "lvl/core/image.hpp"
#include "lvl/core/memory.hpp"
#include "lvl/core/status.hpp"
#include "lvl/level/level.hpp"
#include "lvl/level/squash.hpp"
#include "lvl/level/tileset.hpp"

namespace lvl::level
{

/**
 * @brief Copies <code>source</code> into a taller atlas with whole rows of room for <code>extra</code> more tiles
 *
 * Whole rows below the last one, so every tile keeps its index and the first new one is the old count.
 * A <code>Status</code> if the slicing fixes its row count, if the rows would take the tileset past the
 * most tiles an index can name, or if <code>arena</code> cannot hold it.
 */
Status grow_atlas(
  const SliceParams& slice,
  const image::Image& source,
  std::size_t extra,
  memory::Arena& arena,
  image::Image& out);

/// What a tile says of its cell, beside what it looks like
struct TileData
{
  std::uint8_t collision = collision::kNone;
  SemanticId semantic = kNoSemantic;
  MaterialId material = kNoMaterial;
  /// The tile that masks the snow on it (<code>TileInfo::accumulation_mask</code>), or empty
  TileRef accumulation_mask = kEmptyTile;

  friend constexpr bool operator==(const TileData&, const TileData&) = default;
};

/// One tile of a stack
struct MergePart
{
  TileRef tile;
  /// Its layer's
  float opacity = 1.0F;
  /// It has a cycle and its layer runs it
  bool moves = false;
  /// Anything of it shows; one that does not is here for its data
  bool shows = true;

  friend constexpr bool operator==(const MergePart&, const MergePart&) = default;
};

/// A stack one tile has to be drawn for: <code>count</code> parts from <code>first</code>, lowest first
struct MergedStack
{
  std::uint32_t first = 0;
  std::uint32_t count = 0;
  /// What the tiles hidden under it add, where its parts say nothing
  TileData under;
};

/// In a plan's cells, the tileset of a cell that takes a merged tile; its tile is then the stack
inline constexpr TileSetId kMergedCell = kNoTileSet - 1;

/// What a merge comes to, without the plan itself
struct MergeSummary
{
  /// Layers read; under two there is nothing to squash
  std::size_t layers = 0;
  /// Cells that hold a tile
  std::size_t cells = 0;
  /// Cells that take a merged tile, and the different stacks they come to
  std::size_t merged = 0;
  std::size_t stacks = 0;
  /// Tiles that need drawing, with a tile for every frame and season; the most the atlas can grow by
  std::size_t tiles = 0;
  /// Cells that keep one tile though it is not all of what was there: their tiles are of another size, or
  /// have no atlas loaded
  std::size_t unmerged = 0;
  /// Merged cells whose tiles run cycles too unlike to go into one
  std::size_t uneven = 0;
  /// Rate the result animates at: the lowest animated layer's
  float animation_fps = 0.0F;
  /// The layers animate at more than one rate, and the result has only the one
  bool rates_differ = false;
  /// Tileset the merged tiles are added to
  TileSetId target = kNoTileSet;
};

struct MergePlan
{
  explicit MergePlan(memory::Arena& arena) :
      parts{memory::make_vector<MergePart>(arena)},
      stacks{memory::make_vector<MergedStack>(arena)},
      cells{memory::make_vector<TileRef>(arena)}
  {}

  MergeSummary summary;
  memory::Vector<MergePart> parts;
  memory::Vector<MergedStack> stacks;
  /// By cell: the tile it keeps, or a stack (see <code>kMergedCell</code>)
  memory::Vector<TileRef> cells;
};

/**
 * @brief Works out what squashing <code>layers</code> without changing the map's look takes
 *
 * The layers drawn are read, as <code>SquashPick::kTopVisible</code> reads them. At each cell the tiles
 * are gone through from the top down to the first that hides everything under it. If only one of them
 * shows, and it says all that the tiles there say of the cell, the cell keeps it; otherwise it gets one drawn for the
 * stack, which cells stacked alike share. A tile alone still needs one where its layer is part-transparent, since the
 * result is drawn at full opacity, or where it stands still on its layer and the result would animate it.
 *
 * A tile's seasonal alternates and frames count: it hides what is under it only if every one does.
 *
 * All the merged tiles go into one tileset, the one most of the layers' cells use of those that can
 * take more. A stack with a tile of another size cannot be drawn there and keeps its topmost visible
 * tile, as a plain squash would (<code>unmerged</code>).
 *
 * <code>atlases</code> are the decoded atlases, by tileset. Everything is allocated from
 * <code>arena</code>, which must not be the level's.
 */
Status plan_merge(
  const TileSets& tilesets,
  const image::Image* atlases,
  std::size_t atlas_count,
  const Level& level,
  const std::size_t* layers,
  std::size_t count,
  memory::Arena& arena,
  MergePlan& out);

/// A tile <code>draw_merged</code> drew, at the index after the last one's
struct MergedTile
{
  TileInfo info;
  /// Its cycle, itself first; one frame is a still
  std::uint8_t frames = 1;
  std::array<TileIndex, kMaxAnimationFrames> cycle = {};
  /// Its seasonal alternates, in <code>MergedTiles::variants</code>
  std::uint32_t first_variant = 0;
  std::uint32_t variants = 0;
  /// The tile it takes its properties from: the topmost that shows
  TileRef properties;
};

struct MergedTiles
{
  explicit MergedTiles(memory::Arena& arena) :
      created{memory::make_vector<TileIndex>(arena)},
      added{memory::make_vector<MergedTile>(arena)},
      variants{memory::make_vector<SeasonalVariant>(arena)}
  {}

  /// By stack, the tile that draws it: a new one, or one the tileset had already
  memory::Vector<TileIndex> created;
  /// The new ones, the first at index <code>first</code>
  memory::Vector<MergedTile> added;
  memory::Vector<SeasonalVariant> variants;
  TileIndex first = 0;
  /// The atlas with the new tiles in it; empty when there are none
  image::Image atlas;
};

/**
 * @brief Draws the plan's stacks, into a copy of the target tileset's atlas grown to hold them
 *
 * Each is drawn as the map draws it: a tile's split-out ground first, then the tile, at its layer's
 * opacity, once per frame and once more for every season one of them changes in. A tile the tileset
 * already has that looks the same and says the same is used instead of a new one, so squashing again,
 * or squashing another level, does not grow the atlas twice.
 *
 * A merged tile's data is what <code>derive_collision</code>, <code>derive_semantics</code> and
 * <code>derive_materials</code> would have got from the stack: every collision mask in it, and the
 * semantic type and material of the topmost tile that has one. The mask for the snow on it is the one that
 * counted for the stack (see <code>accumulation_of</code>), drawn into the target's atlas as well if it was another
 * tileset's. Its baseline, whether it is drawn beneath the objects, and its properties are the topmost visible
 * tile's.
 */
Status draw_merged(
  const TileSets& tilesets,
  const image::Image* atlases,
  std::size_t atlas_count,
  const MergePlan& plan,
  memory::Arena& arena,
  MergedTiles& out);

/// Slices the target tileset for its grown atlas and gives the new tiles their data
void add_merged(TileSets& tilesets, TileSetId target, const MergedTiles& tiles);

/**
 * @brief Squashes the layers the plan was made from, as <code>squash_layers</code> does
 *
 * The result is drawn at full opacity, since the layers' own are in the merged tiles, and at the plan's
 * animation rate. <code>see_through</code> counts the cells the plan could not merge.
 */
SquashResult squash_merged(
  Level& level,
  const std::size_t* layers,
  std::size_t count,
  const MergePlan& plan,
  const memory::Vector<TileIndex>& created,
  bool keep,
  memory::Arena& scratch);

}  // namespace lvl::level
