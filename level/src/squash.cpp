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
#include "squash_common.hpp"

namespace lvl::level
{
namespace
{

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

}  // namespace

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
  return replace_layers(level, read, keep, [&](Layer& target, SquashResult& result) {
    auto& out = plane<TileGrid>(target);
    pick_tiles(level, read, pick, coverage, scratch, result, [&out](std::size_t i, TileRef t) { out.values[i] = t; });
  });
}

}  // namespace lvl::level
