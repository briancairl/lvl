/**
 * @copyright 2026-present Brian Cairl
 *
 * @file step_rules.hpp
 *
 * The third kind of tile adjacency rules: terrains keyed on the *difference* in height level
 * between a cell and its neighbors, which is what draws a step up and the hole it steps into.
 *
 * The other two kinds (lvl::level::WfcRules, lvl::level::AutoTileRules) ask only whether a neighbor
 * is the same as this cell. A step cannot be drawn from that: the rim of a plateau and the inside
 * of a pit have the same pattern of "not me" neighbors and must take different tiles, so the rule
 * has to know which side is higher. Each neighbor is therefore one of three states -- level with
 * this cell, below it, or above it -- and the tile follows from the whole eight-neighbor pattern.
 *
 * This mirrors how gft tiles its worlds (<code>getSlopeFromBumpCode</code> in gft's
 * <code>game/src/data/world.cpp</code>), so a level drawn here shows what the game will draw. gft
 * derives the same types from the per-cell height it reads, so what a level really owes the game is
 * the height level of each cell; the tiles are this editor showing its work.
 *
 * A terrain is a set of 18 tiles (lvl::level::StepType) covering one range of height levels, so a
 * map can step from water through sand to grass to rock and each band bring its own cliff.
 */
#pragma once

// C++ Standard Library
#include <array>
#include <cstdint>
#include <limits>
#include <string_view>

// LVL
#include "lvl/core/fixed_string.hpp"
#include "lvl/core/memory.hpp"
#include "lvl/level/grid.hpp"
#include "lvl/level/types.hpp"

namespace lvl::level
{

/**
 * @brief The eighteen tiles a step terrain is drawn from, in the order gft's sheets hold them
 *
 * The sheet is three tiles wide and six tall, an *outward* row and an *inward* row alternating, so
 * the values below are simply read across and down. Outward is the rim of ground that stands above
 * its neighbors -- its straight edges, its convex corners, and the flat middle; inward is where
 * that rim turns back on itself around a hole. Both are drawn on the higher cell: a cell with any
 * neighbor above it is not part of a step and takes <code>kFlat</code>.
 *
 * The names are gft's own. They describe the art rather than the geometry, and gft's top row reads
 * right-to-left, so do not read a direction out of them -- the pattern each one answers is in
 * <code>step_type_of</code>.
 */
enum class StepType : std::uint8_t
{
  kOutwardTopRight = 0,
  kOutwardTop = 1,
  kOutwardTopLeft = 2,
  kInwardBottomRight = 3,
  kInwardBottom = 4,
  kInwardBottomLeft = 5,
  kOutwardLeft = 6,
  kFlat = 7,
  kOutwardRight = 8,
  kInwardRight = 9,
  kNone = 10,
  kInwardLeft = 11,
  kOutwardBottomLeft = 12,
  kOutwardBottom = 13,
  kOutwardBottomRight = 14,
  kInwardTopRight = 15,
  kInwardTop = 16,
  kInwardTopLeft = 17,
};

inline constexpr std::size_t kStepTypeCount = 18;

/**
 * @brief The shapes a step terrain's eighteen tiles may be laid out in
 *
 * The eighteen are two nine-slices: the step-ups (outward: the rim of ground standing above its
 * neighbors) and the step-downs (inward: that rim turned back on itself around a hole). A tileset
 * may put them in any of three shapes:
 *
 * - <code>kStacked</code> is how gft's own sheets hold them: three across and six down, an
 *   outward row and an inward row alternating.
 * - <code>kSideBySide</code> is the two nine-slices next to each other, six across and three down.
 * - <code>kOverUnder</code> is one nine-slice above the other, three across and six down -- the
 *   same size as <code>kStacked</code>, so the size of a block cannot tell the two apart and the
 *   user has to say which it is.
 *
 * Which nine-slice comes first (left, or top) is <code>StepOrder</code>.
 */
enum class StepLayout : std::uint8_t
{
  kStacked,
  kSideBySide,
  kOverUnder,
};

/**
 * @brief Which of the two nine-slices a block puts first: on the left, or on top
 *
 * In <code>kStacked</code> it is which kind of row comes first, so <code>kUpsFirst</code> is gft's
 * own order.
 */
enum class StepOrder : std::uint8_t
{
  kUpsFirst,
  kDownsFirst,
};

/// A block shape and the order its two nine-slices come in: everything needed to read one
struct StepArrangement
{
  StepLayout layout = StepLayout::kStacked;
  StepOrder order = StepOrder::kUpsFirst;
};

inline constexpr int kStackedWidth = 3;
inline constexpr int kStackedHeight = 6;
inline constexpr int kSideBySideWidth = 6;
inline constexpr int kSideBySideHeight = 3;

constexpr int step_block_width(StepLayout layout)
{
  return (layout == StepLayout::kSideBySide) ? kSideBySideWidth : kStackedWidth;
}

constexpr int step_block_height(StepLayout layout)
{
  return (layout == StepLayout::kSideBySide) ? kSideBySideHeight : kStackedHeight;
}

/**
 * @brief The layout a block of this size is, or nothing if it is neither
 *
 * Three across and six down answers <code>kStacked</code>, since that is gft's order; the same size
 * may equally be <code>kOverUnder</code>, which only the user can say.
 */
constexpr bool step_layout_of(int width, int height, StepLayout& out)
{
  if (width == kStackedWidth and height == kStackedHeight)
  {
    out = StepLayout::kStacked;
    return true;
  }
  if (width == kSideBySideWidth and height == kSideBySideHeight)
  {
    out = StepLayout::kSideBySide;
    return true;
  }
  return false;
}

/**
 * @brief Which of the eighteen tiles sits at (x, y) of a block in this arrangement
 *
 * Every shape is read as three things: which nine-slice the tile is in (outward rows 0, 2, 4 of
 * <code>StepType</code>, or inward rows 1, 3, 5), and its row and column within that nine-slice.
 * Stacked in gft's order is therefore simply read across and down.
 */
constexpr std::size_t step_type_at(StepArrangement arrangement, int x, int y)
{
  int half = 0;
  int row = y;
  int column = x;
  switch (arrangement.layout)
  {
  case StepLayout::kStacked:
    half = y % 2;
    row = y / 2;
    break;
  case StepLayout::kSideBySide:
    half = x / kStackedWidth;
    column = x % kStackedWidth;
    break;
  case StepLayout::kOverUnder:
    half = y / kSideBySideHeight;
    row = y % kSideBySideHeight;
    break;
  }
  if (arrangement.order == StepOrder::kDownsFirst)
  {
    half = 1 - half;
  }
  return static_cast<std::size_t>((row * 2 + half) * kStackedWidth + column);
}

/**
 * @brief How a cell stands against its eight neighbors, two bits each
 *
 * Bit pairs run NW, N, NE, W, E, SW, S, SE -- gft's own order, which is the eight neighbors of a
 * 3x3 read across and down with the middle left out. Each pair is a <code>StepRelation</code>.
 */
using StepCode = std::uint32_t;

enum class StepRelation : std::uint8_t
{
  /// The neighbor is at this cell's level
  kLevel = 0,
  /// The neighbor is lower, so this cell is the top of a step
  kBelow = 1,
  /// The neighbor is higher, so this cell is at the foot of one
  kAbove = 2,
};

/// Neighbors of a cell, in the order <code>StepCode</code> holds them
inline constexpr std::array<Direction, 8> kStepNeighbors = {
  Direction::kNorthWest,
  Direction::kNorth,
  Direction::kNorthEast,
  Direction::kWest,
  Direction::kEast,
  Direction::kSouthWest,
  Direction::kSouth,
  Direction::kSouthEast};

/// Sets one neighbor's relation, replacing whatever it held (the pair is cleared first, so this
/// can be called twice for the same neighbor without the two values running together)
constexpr StepCode step_code_with(StepCode code, std::size_t neighbor, StepRelation relation)
{
  const StepCode cleared = code & ~(static_cast<StepCode>(0x3U) << (2U * neighbor));
  return cleared | (static_cast<StepCode>(relation) << (2U * neighbor));
}

constexpr StepRelation step_relation(StepCode code, std::size_t neighbor)
{
  return static_cast<StepRelation>((code >> (2U * neighbor)) & 0x3U);
}

/**
 * @brief The tile a cell takes, from how it stands against its eight neighbors
 *
 * This is gft's <code>getSlopeFromBumpCode</code> table. Any pattern it does not name -- including
 * every pattern with a neighbor above this cell -- is <code>kFlat</code>, so only the higher side
 * of a step is drawn and the lower side stays plain ground.
 */
StepType step_type_of(StepCode code);

/// One band of height levels and the tiles its ground and its cliffs are drawn from
struct StepTerrain
{
  Name name;
  /// Levels this terrain covers, inclusive; a cell's level picks the first terrain that holds it
  int level_lo = 0;
  int level_hi = 0;
  std::array<TileRef, kStepTypeCount> tiles = {};
};

using StepTerrainId = std::uint16_t;
inline constexpr StepTerrainId kNoStepTerrain = std::numeric_limits<StepTerrainId>::max();

struct StepRules
{
  explicit StepRules(memory::Arena& arena) : terrains{memory::ArenaAllocator<StepTerrain>{arena}} {}

  memory::Vector<StepTerrain> terrains;
};

/// Index of the terrain named <code>name</code>, or <code>kNoStepTerrain</code>
StepTerrainId find_step_terrain(const StepRules& rules, std::string_view name);

/// Appends a terrain (or returns the one already named <code>name</code>)
StepTerrainId add_step_terrain(StepRules& rules, std::string_view name);

void remove_step_terrain(StepRules& rules, StepTerrainId id);

/// The first terrain whose level range holds <code>level</code>, or <code>kNoStepTerrain</code>
StepTerrainId step_terrain_at(const StepRules& rules, int level);

/// The terrain one of whose tiles is <code>tile</code>, or <code>kNoStepTerrain</code>
StepTerrainId step_terrain_of(const StepRules& rules, TileRef tile);

/**
 * @brief Reads a terrain's eighteen tiles out of one palette selection, arranged as given
 *
 * A selection whose size is not the arrangement's block size is refused and leaves the terrain
 * alone. Returns how many tiles were taken (18, or 0).
 */
std::size_t learn_step_layout(StepTerrain& terrain, const Grid<TileRef>& layout, StepArrangement arrangement);

/**
 * @brief Reads a terrain's eighteen tiles out of one palette selection, arranged as its size says
 *
 * Three across and six down is read in gft's order, six across and three down with the step-ups on
 * the left (see <code>step_layout_of</code>). A block of any other shape is refused.
 */
std::size_t learn_step_layout(StepTerrain& terrain, const Grid<TileRef>& layout);

/// Empties the slots naming tileset <code>id</code> in place and renumbers the rest
void clear_tileset_refs(StepRules& rules, TileSetId id);

}  // namespace lvl::level

template <> struct lvl::EnumNames<lvl::level::StepType>
{
  static constexpr std::array<std::string_view, 18> kNames = {
    "outward_top_right",
    "outward_top",
    "outward_top_left",
    "inward_bottom_right",
    "inward_bottom",
    "inward_bottom_left",
    "outward_left",
    "flat",
    "outward_right",
    "inward_right",
    "none",
    "inward_left",
    "outward_bottom_left",
    "outward_bottom",
    "outward_bottom_right",
    "inward_top_right",
    "inward_top",
    "inward_top_left"};
};
