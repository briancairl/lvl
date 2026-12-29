/**
 * @copyright 2026-present Brian Cairl
 *
 * @file squash.hpp
 *
 * Squashing tile layers: several of them made into one, each cell keeping one of the tiles stacked
 * there. A cell holds one tile, so the others are lost, and which one is kept is the whole question
 * (<code>SquashPick</code>).
 */
#pragma once

// C++ Standard Library
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

// LVL
#include "lvl/core/json.hpp"
#include "lvl/core/memory.hpp"
#include "lvl/level/level.hpp"

namespace lvl::level
{

/// Which of the tiles stacked at a cell a squash keeps
enum class SquashPick : std::uint8_t
{
  /// The topmost that shows something: hidden layers and all but transparent tiles are looked through
  kTopVisible,
  /// The topmost there is, on a hidden layer or not and however little of it shows
  kTop,
  /// The one that covers the most of its cell, on the visible layers; the topmost of equals
  kMostOpaque,
  /// The lowest that shows something, on the visible layers
  kBottomVisible,
};

inline constexpr std::size_t kSquashPickCount = 4;

/// Below this mean coverage (of 255) a tile counts as leaving its cell bare
inline constexpr int kBareCoverage = 8;

/// From this mean coverage (of 255) a tile counts as hiding what is under it
inline constexpr int kSolidCoverage = 250;

/**
 * @brief Mean coverage of every tile (0 transparent, 255 opaque), by tileset and then by tile
 *
 * Handed in because it comes from the decoded atlases, which a level knows nothing of. A tile past
 * the end of its tileset's row, or whose tileset has no row, counts as bare: it draws nothing.
 */
using TileCoverage = memory::Vector<memory::Vector<std::uint8_t>>;

struct SquashResult
{
  /// Layers read; under two there is nothing to squash, and nothing was done
  std::size_t layers = 0;
  /// Cells that hold a tile afterwards
  std::size_t cells = 0;
  /// Tiles on the layers read that were not kept
  std::size_t dropped = 0;
  /// Cells whose tile does not hide what is under it and that lost another, so they may look different
  std::size_t see_through = 0;
  /// Index of the squashed layer
  std::size_t layer = 0;
};

/**
 * @brief Whether a squash reads <code>layer</code> at all
 *
 * Only tile layers, and only the ones drawn unless the pick is <code>kTop</code>. One that is not read
 * is not removed either, or hiding a layer would be a way to lose it.
 */
[[nodiscard]] bool squash_reads(const Layer& layer, SquashPick pick);

/// What <code>squash_layers</code> would do, changing nothing (<code>layer</code> is left 0)
[[nodiscard]] SquashResult plan_squash(
  const Level& level,
  const std::size_t* layers,
  std::size_t count,
  SquashPick pick,
  const TileCoverage& coverage,
  memory::Arena& scratch);

/**
 * @brief Squashes the tile layers named by <code>layers</code> into one
 *
 * They are read in the level's own order, which is the order they are drawn in, and not the order they
 * are listed in. One that <code>pick</code> does not read (see <code>squash_reads</code>) is left alone.
 *
 * A cell with any tile on the layers read keeps one: where every tile there is all but transparent,
 * the visible picks choose among those rather than emptying the cell, since such a tile may still be
 * what blocks it or says what it is.
 *
 * The result takes the **lowest** layer's place, opacity, z-sorting and animation rate, and its name
 * with " squashed" after it. The new name is what keeps a squashed <code>step 0</code> from being
 * redrawn as that level's cliffs. It is visible if any layer read was.
 *
 * The layers read are removed, or with <code>keep</code> hidden and left where they are, the result
 * then being a new layer directly above the lowest. Without <code>keep</code> no plane is allocated.
 *
 * <code>scratch</code> must not be the level's own arena, and is rewound on return.
 */
SquashResult squash_layers(
  Level& level,
  const std::size_t* layers,
  std::size_t count,
  SquashPick pick,
  const TileCoverage& coverage,
  bool keep,
  memory::Arena& scratch);

}  // namespace lvl::level

template <> struct lvl::EnumNames<lvl::level::SquashPick>
{
  static constexpr std::array<std::string_view, 4> kNames =
    {"top-most visible", "top-most", "most opaque", "bottom-most visible"};
};
