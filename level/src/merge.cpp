/**
 * @copyright 2026-present Brian Cairl
 *
 * @file merge.cpp
 */

// C++ Standard Library
#include <algorithm>
#include <cstring>
#include <new>
#include <numeric>

// LVL
#include "lvl/core/logging.hpp"
#include "lvl/level/merge.hpp"
#include "squash_common.hpp"

namespace lvl::level
{
namespace
{

using image::Rgba;

constexpr std::uint32_t kNone = 0xFFFFFFFFU;

/// Most seasons one merged tile can differ in
constexpr std::size_t kMaxLooks = 16;

constexpr std::uint64_t kHashSeed = 0xCBF29CE484222325ULL;

/// FNV-1a, continued from <code>h</code>
std::uint64_t hash_bytes(std::uint64_t h, const void* data, std::size_t size)
{
  const auto* p = static_cast<const std::uint8_t*>(data);
  for (std::size_t i = 0; i < size; ++i)
  {
    h = (h ^ p[i]) * 0x100000001B3ULL;
  }
  return h;
}

template <typename T> std::uint64_t hash_value(std::uint64_t h, const T& v) { return hash_bytes(h, &v, sizeof(T)); }

/// Chained hash table of indices, all of its memory taken up front
struct IndexTable
{
  std::uint32_t* heads = nullptr;
  std::uint32_t* next = nullptr;
  std::size_t mask = 0;

  static constexpr std::size_t kBuckets = 1UL << 16U;

  static constexpr std::size_t bytes(std::size_t capacity) { return (kBuckets + capacity) * sizeof(std::uint32_t); }

  IndexTable(memory::Arena& arena, std::size_t capacity) :
      heads{memory::allocate<std::uint32_t>(arena, kBuckets, kNone)},
      next{memory::allocate<std::uint32_t>(arena, capacity, kNone)},
      mask{kBuckets - 1}
  {}

  void insert(std::uint64_t hash, std::uint32_t index)
  {
    std::uint32_t& head = heads[(hash ^ (hash >> 32U)) & mask];
    next[index] = head;
    head = index;
  }

  /// Lowest index of <code>hash</code>'s bucket that <code>match</code> accepts, or kNone. The lowest, so that
  /// one tile of several alike is chosen the same way however many have been added since
  template <typename Match> [[nodiscard]] std::uint32_t find(std::uint64_t hash, Match&& match) const
  {
    std::uint32_t best = kNone;
    for (std::uint32_t i = heads[(hash ^ (hash >> 32U)) & mask]; i != kNone; i = next[i])
    {
      if (i < best and match(i))
      {
        best = i;
      }
    }
    return best;
  }
};

/// <code>src</code> over <code>dst</code>, either of which may be part-transparent (image::blend's backdrop is opaque)
Rgba over(Rgba dst, Rgba src, float opacity)
{
  const float sa = static_cast<float>(src.a) / 255.0F * opacity;
  if (sa <= 0.0F)
  {
    return dst;
  }
  const float da = static_cast<float>(dst.a) / 255.0F * (1.0F - sa);
  const float a = sa + da;
  const auto mix = [sa, da, a](std::uint8_t s, std::uint8_t d) {
    return static_cast<std::uint8_t>((static_cast<float>(s) * sa + static_cast<float>(d) * da) / a + 0.5F);
  };
  return Rgba{mix(src.r, dst.r), mix(src.g, dst.g), mix(src.b, dst.b), static_cast<std::uint8_t>(a * 255.0F + 0.5F)};
}

/// The tilesets with the atlases they are drawn from
struct Art
{
  const TileSets& tilesets;
  const image::Image* atlases;
  std::size_t count;

  [[nodiscard]] const image::Image* atlas(TileSetId id) const
  {
    return (id < tilesets.size() and id < count and !atlases[id].empty()) ? &atlases[id] : nullptr;
  }

  /// A tile's rectangle, empty for one the atlas does not have
  [[nodiscard]] TileRect rect(TileSetId id, TileIndex tile) const
  {
    const image::Image& img = atlases[id];
    const SliceParams& slice = tilesets[id].slice;
    if (tile >= static_cast<std::size_t>(slice_grid(slice, img.width, img.height).count()))
    {
      return TileRect{};
    }
    return tile_rect(slice, img.width, img.height, tile);
  }
};

/// Whether the tiles of a tileset's cells and its atlas make it one that can take more
bool can_grow(const Art& art, TileSetId id)
{
  const image::Image* atlas = art.atlas(id);
  if (atlas == nullptr or art.tilesets[id].slice.rows != 0)
  {
    return false;
  }
  return slice_grid(art.tilesets[id].slice, atlas->width, atlas->height).count() > 0;
}

enum class Cover : std::uint8_t
{
  kUnknown,
  /// Its atlas is not loaded
  kUnloaded,
  /// Nothing of it shows, in any season or frame
  kBlank,
  kPartial,
  /// It hides everything under it, in every season and frame
  kSolid,
};

struct TileFacts
{
  Cover cover = Cover::kUnknown;
  /// Mean coverage as placed, of 255
  std::uint8_t mean = 0;
  /// It has a cycle, as placed or in some season
  bool cycles = false;
  /// As placed
  TileData data;
};

/// Whether every pixel of a tile drawn whole (its ground under it) is opaque, and whether none shows
void measure(const Art& art, TileSetId id, TileIndex drawn, bool& solid, bool& blank, std::uint8_t* mean)
{
  const image::Image& img = art.atlases[id];
  const auto& tiles = art.tilesets[id].tiles;
  const TileRect r = art.rect(id, drawn);
  const TileIndex beneath = (drawn < tiles.size()) ? tiles[drawn].beneath_tile : kNoTileIndex;
  const TileRect g = (beneath != kNoTileIndex) ? art.rect(id, beneath) : TileRect{};
  std::uint64_t sum = 0;
  for (int y = 0; y < r.height; ++y)
  {
    for (int x = 0; x < r.width; ++x)
    {
      const int a = img.at(r.x + x, r.y + y).a;
      const int b = (g.width > 0) ? img.at(g.x + x, g.y + y).a : 0;
      const int both = 255 - (255 - a) * (255 - b) / 255;
      solid = solid and both == 255;
      blank = blank and both == 0;
      sum += static_cast<std::uint64_t>(both);
    }
  }
  const auto pixels = static_cast<std::uint64_t>(r.width) * static_cast<std::uint64_t>(r.height);
  solid = solid and pixels > 0;
  if (mean != nullptr)
  {
    *mean = static_cast<std::uint8_t>(pixels > 0 ? sum / pixels : 0);
  }
}

/// A tile's data as drawn in <code>season</code>, which is how the derive passes read it
TileData data_of(const TileSets& tilesets, TileRef t, std::string_view season)
{
  if (t.tileset >= tilesets.size())
  {
    return {};
  }
  const TileSet& ts = tilesets[t.tileset];
  const TileIndex drawn = seasonal_tile(ts, t.tile, season);
  if (drawn >= ts.tiles.size())
  {
    return {};
  }
  const TileInfo& info = ts.tiles[drawn];
  const bool masked = info.accumulation_mask < ts.tiles.size();
  return TileData{
    info.collision,
    info.semantic,
    seasonal_material(ts, t.tile, season),
    masked ? TileRef{t.tileset, info.accumulation_mask} : kEmptyTile};
}

TileFacts facts_of(const Art& art, TileRef t)
{
  TileFacts out;
  out.data = data_of(art.tilesets, t, {});
  if (art.atlas(t.tileset) == nullptr)
  {
    out.cover = Cover::kUnloaded;
    out.mean = 255;
    return out;
  }
  const TileSet& ts = art.tilesets[t.tileset];
  bool solid = true;
  bool blank = true;
  const auto look = [&](TileIndex drawn, std::uint8_t* mean) {
    measure(art, t.tileset, drawn, solid, blank, mean);
    if (const TileAnimation* a = find_animation(ts, drawn); a != nullptr and a->count > 1)
    {
      out.cycles = true;
      for (std::size_t f = 1; f < a->count; ++f)
      {
        measure(art, t.tileset, a->frames[f], solid, blank, nullptr);
      }
    }
  };
  look(t.tile, &out.mean);
  for (const SeasonalVariant& v : ts.seasonal)
  {
    if (v.tile == t.tile and v.alternate != t.tile)
    {
      look(v.alternate, nullptr);
    }
  }
  out.cover = blank ? Cover::kBlank : solid ? Cover::kSolid : Cover::kPartial;
  return out;
}

/// Adds to <code>upper</code> what is <code>lower</code> than it: collision adds up, the rest is the topmost's
void add_below(TileData& upper, const TileData& lower)
{
  upper.collision = static_cast<std::uint8_t>(upper.collision | lower.collision);
  // Before the semantic type is taken over: ground that says nothing of the snow on it hides what does
  const bool says = !upper.accumulation_mask.empty() or upper.semantic != kNoSemantic;
  upper.accumulation_mask = says ? upper.accumulation_mask : lower.accumulation_mask;
  upper.semantic = (upper.semantic == kNoSemantic) ? lower.semantic : upper.semantic;
  upper.material = (upper.material == kNoMaterial) ? lower.material : upper.material;
}

/// The stack's own data in <code>season</code>, without what is under it
TileData data_of(const TileSets& tilesets, const MergePart* parts, std::size_t count, std::string_view season)
{
  TileData out;
  for (std::size_t n = count; n-- > 0;)
  {
    add_below(out, data_of(tilesets, parts[n].tile, season));
  }
  return out;
}

/// One way a stack is drawn: as placed, or in a season some tile of it changes in
struct Look
{
  /// Null for as placed
  const Name* season = nullptr;
  std::size_t frames = 1;

  [[nodiscard]] std::string_view name() const { return season == nullptr ? std::string_view{} : season->view(); }
};

struct Looks
{
  std::array<Look, kMaxLooks> looks;
  std::size_t count = 0;
  /// Some cycles were too unlike to fit one
  bool uneven = false;
};

Looks looks_of(const TileSets& tilesets, const MergePart* parts, std::size_t count)
{
  Looks out;
  out.looks[out.count++] = Look{};
  for (std::size_t p = 0; p < count; ++p)
  {
    if (parts[p].tile.tileset >= tilesets.size())
    {
      continue;
    }
    for (const SeasonalVariant& v : tilesets[parts[p].tile.tileset].seasonal)
    {
      const auto same = [&v](const Look& l) { return l.season != nullptr and *l.season == v.season; };
      if (
        v.tile == parts[p].tile.tile and out.count < kMaxLooks and
        std::none_of(out.looks.begin(), out.looks.begin() + static_cast<std::ptrdiff_t>(out.count), same))
      {
        out.looks[out.count++] = Look{.season = &v.season};
      }
    }
  }
  for (std::size_t l = 0; l < out.count; ++l)
  {
    std::size_t common = 1;
    std::size_t longest = 1;
    for (std::size_t p = 0; p < count; ++p)
    {
      if (!parts[p].moves or !parts[p].shows)
      {
        continue;
      }
      const TileSet& ts = tilesets[parts[p].tile.tileset];
      const auto* a = find_animation(ts, seasonal_tile(ts, parts[p].tile.tile, out.looks[l].name()));
      const std::size_t n = (a == nullptr) ? 1 : std::max<std::size_t>(1, a->count);
      common = std::lcm(common, n);
      longest = std::max(longest, n);
    }
    out.uneven = out.uneven or common > kMaxAnimationFrames;
    out.looks[l].frames = (common > kMaxAnimationFrames) ? longest : common;
  }
  return out;
}

/// Draws a stack at one frame into <code>px</code>, a tile's worth of pixels
void draw_stack(
  const Art& art,
  const MergePart* parts,
  std::size_t count,
  std::string_view season,
  std::size_t frame,
  int width,
  int height,
  Rgba* px)
{
  std::fill_n(px, static_cast<std::size_t>(width) * static_cast<std::size_t>(height), Rgba{0, 0, 0, 0});
  for (std::size_t p = 0; p < count; ++p)
  {
    if (!parts[p].shows)
    {
      continue;
    }
    const TileSetId id = parts[p].tile.tileset;
    const TileSet& ts = art.tilesets[id];
    TileIndex drawn = seasonal_tile(ts, parts[p].tile.tile, season);
    if (parts[p].moves)
    {
      drawn = animation_frame(ts, drawn, frame);
    }
    const auto blit = [&](TileIndex which) {
      const image::Image& img = art.atlases[id];
      const TileRect r = art.rect(id, which);
      for (int y = 0; y < std::min(height, r.height); ++y)
      {
        for (int x = 0; x < std::min(width, r.width); ++x)
        {
          Rgba& dst = px[y * width + x];
          dst = over(dst, img.at(r.x + x, r.y + y), parts[p].opacity);
        }
      }
    };
    if (drawn < ts.tiles.size() and ts.tiles[drawn].beneath_tile != kNoTileIndex)
    {
      blit(ts.tiles[drawn].beneath_tile);
    }
    blit(drawn);
  }
}

}  // namespace

Status grow_atlas(
  const SliceParams& slice,
  const image::Image& source,
  std::size_t extra,
  memory::Arena& arena,
  image::Image& out)
{
  const Extents grid = slice_grid(slice, source.width, source.height);
  if (grid.width <= 0 or grid.height <= 0)
  {
    return Status::error("the tileset has no tiles");
  }
  // With a row count fixed by hand the extra tiles would simply not be sliced
  if (slice.rows != 0)
  {
    return Status::error("the tileset's slicing fixes its row count, so no rows can be added to it");
  }
  const auto columns = static_cast<std::size_t>(grid.width);
  const std::size_t rows = (extra + columns - 1) / columns;
  // Whole rows have to fit: slicing leaves out any that would go past the last index
  if (extra > kNoTileIndex or (static_cast<std::size_t>(grid.height) + rows) * columns > kNoTileIndex)
  {
    return Status::error("the atlas has no room for %zu more tiles", extra);
  }
  image::Image grown;
  grown.width = source.width;
  grown.height = source.height + static_cast<int>(rows) * (slice.tile_height + slice.spacing_y);
  const auto kept = static_cast<std::size_t>(source.width) * static_cast<std::size_t>(source.height);
  const auto pixels = static_cast<std::size_t>(grown.width) * static_cast<std::size_t>(grown.height);
  // The atlas is sized by the user's art, so running out is a Status rather than an assert
  if (memory::available(arena) < pixels * sizeof(Rgba) + 64)
  {
    return Status::error("not enough memory for an atlas that size");
  }
  grown.pixels = memory::allocate<Rgba>(arena, pixels);
  std::copy_n(source.pixels, kept, grown.pixels);
  std::fill_n(grown.pixels + kept, pixels - kept, Rgba{0, 0, 0, 0});
  out = grown;
  return Status::okay();
}

Status plan_merge(
  const TileSets& tilesets,
  const image::Image* atlases,
  std::size_t atlas_count,
  const Level& level,
  const std::size_t* layers,
  std::size_t count,
  memory::Arena& arena,
  MergePlan& out)
{
  LVL_ASSERT(&arena != level.arena);
  const Art art{tilesets, atlases, atlas_count};
  const auto read = layers_read(level, layers, count, SquashPick::kTopVisible, arena);
  MergeSummary& sum = out.summary;
  sum = MergeSummary{.layers = read.size()};
  if (read.size() < 2)
  {
    return Status::okay();
  }
  const std::size_t cells = plane<TileGrid>(level.layers[read.front()]).values.size();
  std::size_t tile_count = 0;
  for (const TileSet& ts : tilesets)
  {
    tile_count += ts.tiles.size() + 64;
  }
  constexpr std::size_t kStacks = kNoTileIndex;
  if (
    memory::available(arena) <
    cells * sizeof(TileRef) + tile_count * sizeof(TileFacts) + IndexTable::bytes(kStacks) + (1UL << 16U))
  {
    return Status::error("not enough memory to work out the merged tiles of a level that size");
  }

  // The tileset that takes the new tiles: the most used of those that can
  auto used = memory::make_vector<std::size_t>(arena, tilesets.size(), 0);
  auto facts = memory::make_vector<memory::Vector<TileFacts>>(arena);
  facts.reserve(tilesets.size());
  for (const TileSet& ts : tilesets)
  {
    facts.push_back(memory::make_vector<TileFacts>(arena, ts.tiles.size()));
  }
  for (const std::size_t i : read)
  {
    const Layer& layer = level.layers[i];
    LVL_ASSERT_EQ(plane<TileGrid>(layer).values.size(), cells);
    for (const TileRef t : plane<TileGrid>(layer).values)
    {
      if (t.tileset < used.size())
      {
        ++used[t.tileset];
      }
    }
    if (layer.animation_fps > 0.0F)
    {
      sum.rates_differ = sum.rates_differ or (sum.animation_fps > 0.0F and sum.animation_fps != layer.animation_fps);
      sum.animation_fps = (sum.animation_fps > 0.0F) ? sum.animation_fps : layer.animation_fps;
    }
  }
  for (std::size_t id = 0; id < tilesets.size(); ++id)
  {
    const bool better = sum.target == kNoTileSet or used[id] > used[sum.target];
    if (used[id] > 0 and better and can_grow(art, static_cast<TileSetId>(id)))
    {
      sum.target = static_cast<TileSetId>(id);
    }
  }
  const auto fits = [&](TileSetId id) {
    return sum.target != kNoTileSet and art.atlas(id) != nullptr and
      tilesets[id].slice.tile_width == tilesets[sum.target].slice.tile_width and
      tilesets[id].slice.tile_height == tilesets[sum.target].slice.tile_height;
  };
  const auto fact = [&](TileRef t) {
    if (t.tileset >= facts.size() or t.tile >= facts[t.tileset].size())
    {
      return TileFacts{.cover = Cover::kBlank};
    }
    TileFacts& f = facts[t.tileset][t.tile];
    if (f.cover == Cover::kUnknown)
    {
      f = facts_of(art, t);
    }
    return f;
  };

  // Whether a stack's mask is another tileset's than the one the merged tiles go into
  const auto is_foreign_mask = [&](
                                 TileSetId target,
                                 const MergePart* parts,
                                 std::size_t part_count,
                                 const TileData& below,
                                 std::string_view season) {
    TileData data = data_of(tilesets, parts, part_count, season);
    add_below(data, below);
    return !data.accumulation_mask.empty() and data.accumulation_mask.tileset != target;
  };

  IndexTable table{arena, kStacks};
  auto stack = memory::make_vector<MergePart>(arena);
  stack.reserve(read.size());
  auto uneven = memory::make_vector<std::uint8_t>(arena);
  uneven.reserve(1024);
  out.parts.reserve(4096);
  out.stacks.reserve(1024);
  out.cells.assign(cells, kEmptyTile);

  for (std::size_t i = 0; i < cells; ++i)
  {
    // Topmost first
    stack.clear();
    TileRef topmost = kEmptyTile;
    TileRef shown = kEmptyTile;
    bool shown_is_bare = true;
    bool hidden_from_here = false;
    bool can_merge = true;
    bool must_draw = false;
    std::size_t visible = 0;
    TileData own;
    TileData under;
    for (std::size_t n = read.size(); n-- > 0;)
    {
      const Layer& layer = level.layers[read[n]];
      const TileRef t = std::get<TileGrid>(layer.data).values[i];
      if (t.empty())
      {
        continue;
      }
      topmost = topmost.empty() ? t : topmost;
      if (hidden_from_here)
      {
        add_below(under, fact(t).data);
        continue;
      }
      const TileFacts f = fact(t);
      const bool shows = f.cover != Cover::kBlank;
      if (!shows and f.data == TileData{})
      {
        continue;
      }
      add_below(own, f.data);
      const bool runs = layer.animation_fps > 0.0F;
      stack.push_back(MergePart{.tile = t, .opacity = layer.opacity, .moves = runs and f.cycles, .shows = shows});
      if (!shows)
      {
        continue;
      }
      ++visible;
      can_merge = can_merge and fits(t.tileset);
      must_draw = must_draw or layer.opacity < 1.0F or (f.cycles and !runs and sum.animation_fps > 0.0F);
      if (shown_is_bare and (shown.empty() or f.mean >= kBareCoverage))
      {
        shown = t;
        shown_is_bare = f.mean < kBareCoverage;
      }
      hidden_from_here = f.cover == Cover::kSolid and layer.opacity >= 1.0F;
    }
    if (topmost.empty())
    {
      continue;
    }
    ++sum.cells;
    // Only what the stack does not say itself, so that cells it makes no difference to share a tile
    under.collision = static_cast<std::uint8_t>(under.collision & ~own.collision);
    const bool masks = own.accumulation_mask.empty() and own.semantic == kNoSemantic;
    under.accumulation_mask = masks ? under.accumulation_mask : kEmptyTile;
    under.semantic = (own.semantic == kNoSemantic) ? under.semantic : kNoSemantic;
    under.material = (own.material == kNoMaterial) ? under.material : kNoMaterial;
    TileData total = own;
    add_below(total, under);

    // One tile will do if it is all there is to see and says all there is to say: a wall under a floor that
    // hides it, or a tile with nothing drawn on it, may still be what blocks the cell
    const TileRef kept = (visible == 0) ? topmost : shown;
    if (visible <= 1 and !must_draw and fact(kept).data == total)
    {
      out.cells[i] = kept;
      continue;
    }
    if (!can_merge or sum.target == kNoTileSet)
    {
      out.cells[i] = kept;
      ++sum.unmerged;
      continue;
    }
    std::reverse(stack.begin(), stack.end());

    std::uint64_t hash = kHashSeed;
    for (const MergePart& p : stack)
    {
      hash = hash_value(hash, p.tile.tileset);
      hash = hash_value(hash, p.tile.tile);
      hash = hash_value(hash, p.opacity);
      hash = hash_value(hash, p.moves);
    }
    hash = hash_value(hash, under.collision);
    hash = hash_value(hash, under.semantic);
    hash = hash_value(hash, under.material);
    hash = hash_value(hash, under.accumulation_mask.tileset);
    hash = hash_value(hash, under.accumulation_mask.tile);
    std::uint32_t at = table.find(hash, [&](std::uint32_t s) {
      const MergedStack& m = out.stacks[s];
      return m.under == under and m.count == stack.size() and
        std::equal(stack.begin(), stack.end(), out.parts.begin() + m.first);
    });
    if (at == kNone)
    {
      if (out.stacks.size() >= kStacks)
      {
        return Status::error("the layers are stacked in too many different ways to draw a tile for each");
      }
      if (
        memory::available(arena) <
        (out.parts.size() + stack.size()) * sizeof(MergePart) * 3 + out.stacks.size() * sizeof(MergedStack) * 3)
      {
        return Status::error("not enough memory for that many merged tiles");
      }
      at = static_cast<std::uint32_t>(out.stacks.size());
      out.stacks.push_back(MergedStack{
        .first = static_cast<std::uint32_t>(out.parts.size()),
        .count = static_cast<std::uint32_t>(stack.size()),
        .under = under});
      out.parts.insert(out.parts.end(), stack.begin(), stack.end());
      table.insert(hash, at);
      const Looks looks = looks_of(tilesets, stack.data(), stack.size());
      for (std::size_t l = 0; l < looks.count; ++l)
      {
        // And one for its mask, which may have to be drawn there too
        sum.tiles += looks.looks[l].frames;
        sum.tiles += is_foreign_mask(sum.target, stack.data(), stack.size(), under, looks.looks[l].name()) ? 1 : 0;
      }
      uneven.push_back(looks.uneven ? 1 : 0);
    }
    out.cells[i] = TileRef{kMergedCell, static_cast<TileIndex>(at)};
    ++sum.merged;
    sum.uneven += uneven[at];
  }
  sum.stacks = out.stacks.size();
  return Status::okay();
}

Status draw_merged(
  const TileSets& tilesets,
  const image::Image* atlases,
  std::size_t atlas_count,
  const MergePlan& plan,
  memory::Arena& arena,
  MergedTiles& out)
{
  out.created.assign(plan.stacks.size(), kNoTileIndex);
  if (plan.stacks.empty())
  {
    return Status::okay();
  }
  const Art art{tilesets, atlases, atlas_count};
  const TileSetId target = plan.summary.target;
  LVL_ASSERT(can_grow(art, target));
  const TileSet& ts = tilesets[target];
  const image::Image& atlas = atlases[target];
  const int width = ts.slice.tile_width;
  const int height = ts.slice.tile_height;
  const auto per_tile = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
  const std::size_t old_count = slice_grid(ts.slice, atlas.width, atlas.height).count();
  const std::size_t most = plan.summary.tiles;
  if (
    memory::available(arena) < (most + kMaxAnimationFrames + 1) * per_tile * sizeof(Rgba) +
      IndexTable::bytes(old_count + most) + most * (sizeof(MergedTile) + sizeof(SeasonalVariant)) + (1UL << 12U))
  {
    return Status::error("not enough memory to draw %zu merged tiles", most);
  }
  out.first = static_cast<TileIndex>(old_count);
  out.added.reserve(most);
  out.variants.reserve(most);
  Rgba* drawn = memory::allocate<Rgba>(arena, most * per_tile);
  Rgba* frames = memory::allocate<Rgba>(arena, kMaxAnimationFrames * per_tile);
  IndexTable table{arena, old_count + most};

  // Every tile there is, by its pixels
  const auto row_of = [&](std::uint32_t index, int y) -> const Rgba* {
    if (index >= old_count)
    {
      return drawn + (index - old_count) * per_tile + static_cast<std::size_t>(y) * static_cast<std::size_t>(width);
    }
    const TileRect r = tile_rect(ts.slice, atlas.width, atlas.height, static_cast<TileIndex>(index));
    return &atlas.at(r.x, r.y + y);
  };
  const std::size_t row_bytes = static_cast<std::size_t>(width) * sizeof(Rgba);
  for (std::uint32_t t = 0; t < old_count; ++t)
  {
    std::uint64_t h = kHashSeed;
    for (int y = 0; y < height; ++y)
    {
      h = hash_bytes(h, row_of(t, y), row_bytes);
    }
    table.insert(h, t);
  }
  const auto looks_like = [&](std::uint32_t index, const Rgba* px) {
    for (int y = 0; y < height; ++y)
    {
      if (std::memcmp(row_of(index, y), px + static_cast<std::size_t>(y) * width, row_bytes) != 0)
      {
        return false;
      }
    }
    return index >= old_count or index >= ts.tiles.size() or ts.tiles[index].beneath_tile == kNoTileIndex;
  };

  const auto same_properties = [&](TileRef a, TileRef b) {
    // A tile drawn as a frame of another has none
    const auto covers = [&](TileRef x, TileRef y) {
      return x.empty() or
        std::all_of(
               tilesets[x.tileset].properties.begin(),
               tilesets[x.tileset].properties.end(),
               [&](const TileProperty& p) {
                 if (p.tile != x.tile)
                 {
                   return true;
                 }
                 const Name* value = y.empty() ? nullptr : find_property(tilesets[y.tileset], y.tile, p.key.view());
                 return value != nullptr and *value == p.value;
               });
    };
    return covers(a, b) and covers(b, a);
  };
  const auto same_info = [](const TileInfo& a, const TileInfo& b) {
    return a.collision == b.collision and a.semantic == b.semantic and a.material == b.material and
      a.y_sort_offset == b.y_sort_offset and a.beneath == b.beneath and a.accumulation_mask == b.accumulation_mask;
  };
  const auto same_variant = [](const SeasonalVariant& a, const SeasonalVariant& b) {
    return a.season == b.season and a.alternate == b.alternate and a.material == b.material;
  };
  // Whether tile `index` says what `m` does; `variants` are m's, which are not in out.variants yet
  const auto says_the_same = [&](std::uint32_t index, const MergedTile& m, const SeasonalVariant* variants) {
    const SeasonalVariant* const end = variants + m.variants;
    const auto wanted = [&](const SeasonalVariant& v) {
      return std::any_of(variants, end, [&](const SeasonalVariant& w) { return same_variant(v, w); });
    };
    if (index >= old_count)
    {
      const MergedTile& have = out.added[index - old_count];
      return same_info(have.info, m.info) and have.frames == m.frames and
        std::equal(m.cycle.begin() + 1, m.cycle.begin() + m.frames, have.cycle.begin() + 1) and
        have.variants == m.variants and
        std::all_of(
               out.variants.begin() + have.first_variant,
               out.variants.begin() + have.first_variant + have.variants,
               wanted) and
        same_properties(have.properties, m.properties);
    }
    if (index >= ts.tiles.size() or !same_info(ts.tiles[index], m.info))
    {
      return false;
    }
    const auto tile = static_cast<TileIndex>(index);
    const TileAnimation* a = find_animation(ts, tile);
    if ((a == nullptr ? 1 : a->count) != m.frames)
    {
      return false;
    }
    if (a != nullptr and !std::equal(m.cycle.begin() + 1, m.cycle.begin() + m.frames, a->frames.begin() + 1))
    {
      return false;
    }
    std::size_t have = 0;
    for (const SeasonalVariant& v : ts.seasonal)
    {
      if (v.tile == tile)
      {
        ++have;
        if (!wanted(v))
        {
          return false;
        }
      }
    }
    return have == m.variants and same_properties(TileRef{target, tile}, m.properties);
  };
  const auto add = [&](std::uint64_t hash, const Rgba* px, const MergedTile& m) {
    const auto index = static_cast<std::uint32_t>(old_count + out.added.size());
    std::copy_n(px, per_tile, drawn + out.added.size() * per_tile);
    out.added.push_back(m);
    out.added.back().cycle[0] = static_cast<TileIndex>(index);
    table.insert(hash, index);
    return static_cast<TileIndex>(index);
  };

  // The tile of the target that is the same mask, drawn if there is none
  Rgba* masking = memory::allocate<Rgba>(arena, per_tile);
  const auto mask_in_target = [&](TileRef mask) {
    if (mask.empty() or mask.tileset == target)
    {
      return mask.empty() ? kNoTileIndex : mask.tile;
    }
    const image::Image* from = art.atlas(mask.tileset);
    const TileRect r = (from == nullptr) ? TileRect{} : art.rect(mask.tileset, mask.tile);
    if (r.width != width or r.height != height)
    {
      return kNoTileIndex;
    }
    for (int y = 0; y < height; ++y)
    {
      std::copy_n(&from->at(r.x, r.y + y), width, masking + static_cast<std::size_t>(y) * width);
    }
    const std::uint64_t h = hash_bytes(kHashSeed, masking, per_tile * sizeof(Rgba));
    const std::uint32_t at = table.find(h, [&](std::uint32_t t) { return looks_like(t, masking); });
    return (at != kNone) ? static_cast<TileIndex>(at) : add(h, masking, MergedTile{.info = {.hidden = true}});
  };

  for (std::size_t s = 0; s < plan.stacks.size(); ++s)
  {
    const MergedStack& stack = plan.stacks[s];
    const MergePart* parts = plan.parts.data() + stack.first;
    TileRef top = parts[stack.count - 1].tile;
    for (std::size_t p = 0; p < stack.count; ++p)
    {
      top = parts[p].shows ? parts[p].tile : top;
    }
    const Looks looks = looks_of(tilesets, parts, stack.count);
    std::array<SeasonalVariant, kMaxLooks> variants;
    std::uint32_t variant_count = 0;
    // As placed last, since that tile names the others
    for (std::size_t l = looks.count; l-- > 0;)
    {
      const std::string_view season = looks.looks[l].name();
      std::size_t frame_count = looks.looks[l].frames;
      for (std::size_t f = 0; f < frame_count; ++f)
      {
        draw_stack(art, parts, stack.count, season, f, width, height, frames + f * per_tile);
      }
      bool still = true;
      for (std::size_t f = 1; f < frame_count; ++f)
      {
        still = still and std::memcmp(frames, frames + f * per_tile, per_tile * sizeof(Rgba)) == 0;
      }
      frame_count = still ? 1 : frame_count;

      TileData data = data_of(tilesets, parts, stack.count, season);
      add_below(data, stack.under);
      const TileSet& top_set = tilesets[top.tileset];
      const TileInfo& top_info = top_set.tiles[seasonal_tile(top_set, top.tile, season)];
      MergedTile m{.frames = static_cast<std::uint8_t>(frame_count), .properties = top};
      m.info.collision = data.collision;
      m.info.semantic = data.semantic;
      m.info.material = data.material;
      m.info.y_sort_offset = top_info.y_sort_offset;
      m.info.beneath = top_info.beneath;
      m.info.accumulation_mask = mask_in_target(data.accumulation_mask);
      m.variants = (l == 0) ? variant_count : 0;
      for (std::size_t f = 1; f < frame_count; ++f)
      {
        // A frame is only ever looked at, so any tile that looks right will do
        const Rgba* px = frames + f * per_tile;
        const std::uint64_t h = hash_bytes(kHashSeed, px, per_tile * sizeof(Rgba));
        const std::uint32_t at = table.find(h, [&](std::uint32_t t) { return looks_like(t, px); });
        m.cycle[f] = (at != kNone) ? static_cast<TileIndex>(at) : add(h, px, MergedTile{});
      }
      const std::uint64_t h = hash_bytes(kHashSeed, frames, per_tile * sizeof(Rgba));
      const std::uint32_t at =
        table.find(h, [&](std::uint32_t t) { return looks_like(t, frames) and says_the_same(t, m, variants.data()); });
      TileIndex index = static_cast<TileIndex>(at);
      if (at == kNone)
      {
        m.first_variant = static_cast<std::uint32_t>(out.variants.size());
        out.variants.insert(out.variants.end(), variants.begin(), variants.begin() + m.variants);
        index = add(h, frames, m);
      }
      if (l == 0)
      {
        out.created[s] = index;
      }
      else
      {
        variants[variant_count++] =
          SeasonalVariant{.season = *looks.looks[l].season, .alternate = index, .material = data.material};
      }
    }
  }

  if (out.added.empty())
  {
    return Status::okay();
  }
  if (const Status s = grow_atlas(ts.slice, atlas, out.added.size(), arena, out.atlas); !s.ok)
  {
    return s;
  }
  for (std::size_t n = 0; n < out.added.size(); ++n)
  {
    const TileRect r = tile_rect(ts.slice, out.atlas.width, out.atlas.height, static_cast<TileIndex>(old_count + n));
    for (int y = 0; y < height; ++y)
    {
      std::copy_n(drawn + n * per_tile + static_cast<std::size_t>(y) * width, width, &out.atlas.at(r.x, r.y + y));
    }
  }
  return Status::okay();
}

void add_merged(TileSets& tilesets, TileSetId target, const MergedTiles& tiles)
{
  if (tiles.added.empty())
  {
    return;
  }
  LVL_ASSERT_LT(target, tilesets.size());
  TileSet& ts = tilesets[target];
  ts.image_width = tiles.atlas.width;
  ts.image_height = tiles.atlas.height;
  // Before anything names the new tiles, since slicing drops whatever is past the end
  reslice(ts);
  for (std::size_t n = 0; n < tiles.added.size(); ++n)
  {
    const MergedTile& m = tiles.added[n];
    const auto index = static_cast<TileIndex>(tiles.first + n);
    LVL_ASSERT_LT(index, ts.tiles.size());
    ts.tiles[index] = m.info;
    set_animation(ts, m.cycle.data(), m.frames);
    for (std::uint32_t v = 0; v < m.variants; ++v)
    {
      SeasonalVariant variant = tiles.variants[m.first_variant + v];
      variant.tile = index;
      set_seasonal_variant(ts, variant);
    }
    if (m.properties.tileset < tilesets.size())
    {
      // By index and by copy: this may be the list being added to
      const auto& from = tilesets[m.properties.tileset].properties;
      for (std::size_t p = 0, count = from.size(); p < count; ++p)
      {
        if (from[p].tile == m.properties.tile)
        {
          const TileProperty property = from[p];
          set_property(ts, index, property.key.view(), property.value.view());
        }
      }
    }
  }
}

SquashResult squash_merged(
  Level& level,
  const std::size_t* layers,
  std::size_t count,
  const MergePlan& plan,
  const memory::Vector<TileIndex>& created,
  bool keep,
  memory::Arena& scratch)
{
  LVL_ASSERT(&scratch != level.arena);
  memory::Scope scope{scratch};
  auto read = layers_read(level, layers, count, SquashPick::kTopVisible, scratch);
  LVL_ASSERT_EQ(read.size(), plan.summary.layers) << "the layers changed since the merge was planned";
  return replace_layers(level, read, keep, [&](Layer& target, SquashResult& result) {
    auto& out = plane<TileGrid>(target);
    LVL_ASSERT_EQ(out.values.size(), plan.cells.size());
    for (std::size_t i = 0; i < out.values.size(); ++i)
    {
      const TileRef t = plan.cells[i];
      out.values[i] = (t.tileset == kMergedCell) ? TileRef{plan.summary.target, created[t.tile]} : t;
    }
    target.opacity = 1.0F;
    target.animation_fps = plan.summary.animation_fps;
    result.cells = plan.summary.cells;
    result.see_through = plan.summary.unmerged;
  });
}

}  // namespace lvl::level
