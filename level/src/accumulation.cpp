/**
 * @copyright 2026-present Brian Cairl
 *
 * @file accumulation.cpp
 */

// C++ Standard Library
#include <algorithm>

// LVL
#include "lvl/core/logging.hpp"
#include "lvl/level/accumulation.hpp"
#include "lvl/level/merge.hpp"

namespace lvl::level
{
namespace
{

/// Whether the mask at tile <code>mask</code> comes to <code>amounts</code>
bool is_mask(const TileSet& tileset, const image::Image& atlas, TileIndex mask, const std::uint8_t* amounts)
{
  const TileRect r = tile_rect(tileset.slice, atlas.width, atlas.height, mask);
  for (int y = 0; y < r.height; ++y)
  {
    for (int x = 0; x < r.width; ++x)
    {
      if (accumulation_at(atlas.at(r.x + x, r.y + y)) != amounts[y * r.width + x])
      {
        return false;
      }
    }
  }
  return true;
}

}  // namespace

Accumulation accumulation_of(const TileSets& tilesets, const Level& level, std::size_t cell, std::string_view season)
{
  Accumulation out;
  for (std::size_t n = level.layers.size(); n-- > 0;)
  {
    const Layer& layer = level.layers[n];
    if (layer.kind != LayerKind::kTiles or !layer.visible)
    {
      continue;
    }
    const TileRef t = plane<TileGrid>(layer).values[cell];
    if (t.empty())
    {
      continue;
    }
    out.ground = true;
    if (t.tileset >= tilesets.size())
    {
      continue;
    }
    const TileSet& ts = tilesets[t.tileset];
    const TileIndex drawn = seasonal_tile(ts, t.tile, season);
    if (drawn >= ts.tiles.size() or stands(layer, ts.tiles[drawn]))
    {
      continue;
    }
    if (const TileIndex mask = ts.tiles[drawn].accumulation_mask; mask < ts.tiles.size())
    {
      out.mask = TileRef{t.tileset, mask};
      return out;
    }
    if (ts.tiles[drawn].semantic != kNoSemantic)
    {
      return out;
    }
  }
  return out;
}

void read_accumulation_mask(const TileSet& tileset, const image::Image& atlas, TileIndex tile, std::uint8_t* out)
{
  const int width = tileset.slice.tile_width;
  const int height = tileset.slice.tile_height;
  std::fill_n(out, static_cast<std::size_t>(width) * static_cast<std::size_t>(height), std::uint8_t{255});
  const TileIndex mask = (tile < tileset.tiles.size()) ? tileset.tiles[tile].accumulation_mask : kNoTileIndex;
  if (mask >= tileset.tiles.size() or mask >= slice_grid(tileset.slice, atlas.width, atlas.height).count())
  {
    return;
  }
  const TileRect r = tile_rect(tileset.slice, atlas.width, atlas.height, mask);
  for (int y = 0; y < height; ++y)
  {
    for (int x = 0; x < width; ++x)
    {
      out[y * width + x] = accumulation_at(atlas.at(r.x + x, r.y + y));
    }
  }
}

Status draw_accumulation_masks(
  const TileSet& tileset,
  const image::Image& atlas,
  const TileIndex* tiles,
  const std::uint8_t* amounts,
  std::size_t count,
  memory::Arena& arena,
  AccumulationMasks& out)
{
  const auto old_count = static_cast<std::size_t>(slice_grid(tileset.slice, atlas.width, atlas.height).count());
  const std::size_t per_tile =
    static_cast<std::size_t>(tileset.slice.tile_width) * static_cast<std::size_t>(tileset.slice.tile_height);
  if (memory::available(arena) < tileset.tiles.size() + count * (sizeof(TileIndex) + 1) + (1UL << 10U))
  {
    return Status::error("not enough memory to work out the masks");
  }
  const auto amounts_of = [&](std::size_t i) { return amounts + i * per_tile; };

  // The tiles here, and the masks that others need as they are
  auto* here = memory::allocate<std::uint8_t>(arena, tileset.tiles.size(), std::uint8_t{0});
  for (std::size_t i = 0; i < count; ++i)
  {
    if (tiles[i] < tileset.tiles.size())
    {
      here[tiles[i]] = 1;
    }
  }
  auto kept = memory::make_vector<std::uint8_t>(arena, tileset.tiles.size(), std::uint8_t{0});
  for (std::size_t t = 0; t < tileset.tiles.size(); ++t)
  {
    if (const TileIndex mask = tileset.tiles[t].accumulation_mask; here[t] == 0 and mask < kept.size())
    {
      kept[mask] = 1;
    }
  }

  out.masks = memory::allocate<TileIndex>(arena, count, kNoTileIndex);
  out.added = 0;
  // Which of the tiles here each new or redrawn mask was drawn for
  auto drawn_for = memory::make_vector<std::size_t>(arena);
  drawn_for.reserve(count);
  for (std::size_t i = 0; i < count; ++i)
  {
    const std::uint8_t* want = amounts_of(i);
    if (tiles[i] >= old_count or std::all_of(want, want + per_tile, [](std::uint8_t v) { return v == 255; }))
    {
      continue;
    }
    const auto alike = std::find_if(drawn_for.begin(), drawn_for.end(), [&](std::size_t other) {
      return std::equal(want, want + per_tile, amounts_of(other));
    });
    if (alike != drawn_for.end())
    {
      out.masks[i] = out.masks[*alike];
      continue;
    }
    for (std::size_t t = 0; t < std::min(kept.size(), old_count) and out.masks[i] == kNoTileIndex; ++t)
    {
      if (kept[t] == 1 and is_mask(tileset, atlas, static_cast<TileIndex>(t), want))
      {
        out.masks[i] = static_cast<TileIndex>(t);
      }
    }
    if (out.masks[i] != kNoTileIndex)
    {
      continue;
    }
    const TileIndex had = (tiles[i] < tileset.tiles.size()) ? tileset.tiles[tiles[i]].accumulation_mask : kNoTileIndex;
    if (had < std::min(kept.size(), old_count) and kept[had] == 0 and tileset.tiles[had].hidden)
    {
      // Taken, and not to be matched as one that others need: what is in the atlas there is on its way out
      kept[had] = 2;
      out.masks[i] = had;
    }
    else
    {
      out.masks[i] = static_cast<TileIndex>(old_count + out.added);
      ++out.added;
    }
    drawn_for.push_back(i);
  }

  if (const Status s = grow_atlas(tileset.slice, atlas, out.added, arena, out.atlas); !s.ok)
  {
    return s;
  }
  for (const std::size_t i : drawn_for)
  {
    const TileRect r = tile_rect(tileset.slice, out.atlas.width, out.atlas.height, out.masks[i]);
    for (int y = 0; y < r.height; ++y)
    {
      for (int x = 0; x < r.width; ++x)
      {
        out.atlas.at(r.x + x, r.y + y) = accumulation_pixel(amounts_of(i)[y * r.width + x]);
      }
    }
  }
  return Status::okay();
}

void apply_accumulation_masks(
  TileSet& tileset,
  const TileIndex* tiles,
  std::size_t count,
  const AccumulationMasks& masks)
{
  tileset.image_width = masks.atlas.width;
  tileset.image_height = masks.atlas.height;
  const auto first_new = tileset.tiles.size();
  // Before anything names the new tiles, since slicing drops whatever is past the end
  reslice(tileset);
  for (std::size_t n = 0; n < masks.added and first_new + n < tileset.tiles.size(); ++n)
  {
    tileset.tiles[first_new + n].hidden = true;
  }
  for (std::size_t i = 0; i < count; ++i)
  {
    if (tiles[i] < tileset.tiles.size())
    {
      tileset.tiles[tiles[i]].accumulation_mask = masks.masks[i];
    }
  }
}

}  // namespace lvl::level
