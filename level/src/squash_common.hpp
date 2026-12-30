/**
 * @copyright 2026-present Brian Cairl
 *
 * @file squash_common.hpp
 *
 * What both ways of squashing tile layers share: which layers are read, and one taking their place.
 */
#pragma once

// C++ Standard Library
#include <algorithm>
#include <cstddef>

// LVL
#include "lvl/level/level.hpp"
#include "lvl/level/squash.hpp"

namespace lvl::level
{

/// Indices of the layers a squash reads, lowest first whatever order the caller listed them in
memory::Vector<std::size_t>
layers_read(const Level& level, const std::size_t* layers, std::size_t count, SquashPick pick, memory::Arena& scratch);

/// <code>name</code> with " squashed" after it, cut to make room; one that already says so is kept
Name squashed_name(const Name& name);

/**
 * @brief Puts one layer in the place of those in <code>read</code>, which has them lowest first
 *
 * <code>fill(layer, result)</code> writes its cells, and may read the others' (at the indices now in
 * <code>read</code>), the lowest of which it is unless they are kept. See <code>squash_layers</code>.
 */
template <typename Fill>
SquashResult replace_layers(Level& level, memory::Vector<std::size_t>& read, bool keep, Fill&& fill)
{
  SquashResult result{.layers = read.size()};
  if (read.size() < 2)
  {
    return result;
  }
  const std::size_t lowest = read.front();
  const Name name = squashed_name(level.layers[lowest].name);
  const bool visible =
    std::any_of(read.begin(), read.end(), [&level](std::size_t i) { return level.layers[i].visible; });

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
  fill(target, result);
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
