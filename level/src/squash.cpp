/**
 * @copyright 2026-present Brian Cairl
 *
 * @file squash.cpp
 */

// C++ Standard Library
#include <algorithm>

// LVL
#include "lvl/core/logging.hpp"
#include "lvl/level/squash.hpp"

namespace lvl::level
{
namespace
{

/// Indices of the layers a squash reads, lowest first whatever order the caller listed them in
memory::Vector<std::size_t>
layers_read(const Level& level, const std::size_t* layers, std::size_t count, SquashPick pick, memory::Arena& scratch)
{
  auto read = memory::make_vector<std::size_t>(scratch);
  read.reserve(level.layers.size());
  for (std::size_t i = 0; i < level.layers.size(); ++i)
  {
    if (std::find(layers, layers + count, i) != layers + count and squash_reads(level.layers[i], pick))
    {
      read.push_back(i);
    }
  }
  return read;
}

int coverage_of(const TileCoverage& coverage, TileRef t)
{
  return (t.tileset < coverage.size() and t.tile < coverage[t.tileset].size()) ? coverage[t.tileset][t.tile] : 0;
}

/**
 * @brief Picks a tile for every cell of the layers in <code>read</code>, counting into <code>out</code>
 *
 * Each goes to <code>write(cell index, tile)</code>, and a cell's tiles are all read before it is
 * written, so the plane written may be one of those read.
 */
template <typename Write>
void pick_tiles(
  const Level& level,
  const memory::Vector<std::size_t>& read,
  SquashPick pick,
  const TileCoverage& coverage,
  memory::Arena& scratch,
  SquashResult& out,
  Write&& write)
{
  // Top first, so the first tile met is the topmost
  auto planes = memory::make_vector<const TileGrid*>(scratch);
  planes.reserve(read.size());
  for (std::size_t n = read.size(); n-- > 0;)
  {
    planes.push_back(&plane<TileGrid>(level.layers[read[n]]));
    LVL_ASSERT(planes.back()->extents == planes.front()->extents);
  }
  const std::size_t cells = planes.empty() ? 0 : planes.front()->values.size();
  for (std::size_t i = 0; i < cells; ++i)
  {
    TileRef best = kEmptyTile;
    int best_coverage = 0;
    std::size_t stacked = 0;
    for (const TileGrid* g : planes)
    {
      const TileRef t = g->values[i];
      if (t.empty())
      {
        continue;
      }
      const int c = coverage_of(coverage, t);
      bool take = (++stacked == 1);
      if (!take)
      {
        const bool only_bare_so_far = best_coverage < kBareCoverage;
        switch (pick)
        {
        case SquashPick::kTopVisible:
          take = only_bare_so_far and c >= kBareCoverage;
          break;
        case SquashPick::kTop:
          break;
        case SquashPick::kMostOpaque:
          take = c > best_coverage;
          break;
        case SquashPick::kBottomVisible:
          take = only_bare_so_far or c >= kBareCoverage;
          break;
        }
      }
      if (take)
      {
        best = t;
        best_coverage = c;
      }
    }
    if (stacked > 0)
    {
      ++out.cells;
      out.dropped += stacked - 1;
      out.see_through += (stacked > 1 and best_coverage < kSolidCoverage) ? 1 : 0;
    }
    write(i, best);
  }
}

/// <code>name</code> with " squashed" after it, cut to make room; one that already says so is kept
Name squashed_name(const Name& name)
{
  constexpr std::string_view kSuffix = " squashed";
  if (name.view().ends_with(kSuffix))
  {
    return name;
  }
  const std::string_view stem = name.view().substr(0, Name::kMaxLength - kSuffix.size());
  Name out{stem};
  std::copy(kSuffix.begin(), kSuffix.end(), out.data + stem.size());
  return out;
}

}  // namespace

bool squash_reads(const Layer& layer, SquashPick pick)
{
  return layer.kind == LayerKind::kTiles and (pick == SquashPick::kTop or (layer.visible and layer.opacity > 0.0F));
}

SquashResult plan_squash(
  const Level& level,
  const std::size_t* layers,
  std::size_t count,
  SquashPick pick,
  const TileCoverage& coverage,
  memory::Arena& scratch)
{
  memory::Scope scope{scratch};
  const auto read = layers_read(level, layers, count, pick, scratch);
  SquashResult result{.layers = read.size()};
  pick_tiles(level, read, pick, coverage, scratch, result, [](std::size_t, TileRef) {});
  return result;
}

SquashResult squash_layers(
  Level& level,
  const std::size_t* layers,
  std::size_t count,
  SquashPick pick,
  const TileCoverage& coverage,
  bool keep,
  memory::Arena& scratch)
{
  LVL_ASSERT(&scratch != level.arena) << "a layer added here would be rewound with the scratch";
  memory::Scope scope{scratch};
  auto read = layers_read(level, layers, count, pick, scratch);
  SquashResult result{.layers = read.size()};
  if (read.size() < 2)
  {
    return result;
  }
  const std::size_t lowest = read.front();
  const Name name = squashed_name(level.layers[lowest].name);
  bool visible = false;
  for (const std::size_t i : read)
  {
    visible = visible or level.layers[i].visible;
  }

  result.layer = lowest;
  if (keep)
  {
    result.layer = lowest + 1;
    move_layer(level, add_layer(level, LayerKind::kTiles, name), result.layer);
    // Everything above the lowest has made room for it
    std::for_each(read.begin() + 1, read.end(), [](std::size_t& i) { ++i; });
    const Layer& from = level.layers[lowest];
    Layer& to = level.layers[result.layer];
    to.opacity = from.opacity;
    to.z_sorted = from.z_sorted;
    to.animation_fps = from.animation_fps;
  }
  Layer& target = level.layers[result.layer];
  auto& out = plane<TileGrid>(target);
  pick_tiles(level, read, pick, coverage, scratch, result, [&out](std::size_t i, TileRef t) { out.values[i] = t; });

  target.name = name;
  target.visible = visible;
  if (keep)
  {
    for (const std::size_t i : read)
    {
      level.layers[i].visible = false;
    }
    return result;
  }
  // From the top, so the indices still to go stay right; all of them are above the result
  for (std::size_t n = read.size(); n-- > 1;)
  {
    remove_layer(level, read[n]);
  }
  return result;
}

}  // namespace lvl::level
