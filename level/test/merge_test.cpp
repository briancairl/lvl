/**
 * @copyright 2026-present Brian Cairl
 *
 * @file merge_test.cpp
 *
 * Squashing layers without changing what the map looks like. The map is drawn here, by the plainest code
 * that will do, before and after.
 */

// C++ Standard Library
#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// GTest
#include <gtest/gtest.h>

// LVL
#include "lvl/core/image.hpp"
#include "lvl/level/accumulation.hpp"
#include "lvl/level/level.hpp"
#include "lvl/level/merge.hpp"

using namespace lvl;
using namespace lvl::level;

namespace
{

constexpr int kSide = 4;
constexpr int kColumns = 4;

/// What the tiles of the test atlas are
enum : TileIndex
{
  kGrass = 0,
  kWater,
  kWater2,
  kWater3,
  /// Its left half is drawn
  kHalf,
  /// Its top row is drawn, its ground part (kSkirt) is the bottom row
  kTree,
  kSkirt,
  kBlank,
  /// Its left half is drawn, and half as strongly
  kShade,
  kSnow,
  /// Opaque but for one pixel
  kPinhole,
  kSpare,
  kTiles,
};

using Pixels = std::vector<image::Rgba>;

class Merge : public ::testing::Test
{
protected:
  Merge() { memory::create(root, 32UL << 20U); }

  void SetUp() override
  {
    memory::push(root, doc, 8UL << 20U, "doc");
    memory::push(root, work, 16UL << 20U, "work");
    level.emplace(doc);
    tilesets.emplace(memory::make_vector<TileSet>(doc));
    create_default(*level, Settings{.extents = {8, 1}});
    while (!level->layers.empty())
    {
      remove_layer(*level, level->layers.size() - 1);
    }
    atlases.push_back(make_atlas(kSide));
    tilesets->push_back(make_tileset(atlases[0], kSide, "main"));
    TileSet& ts = tilesets->front();
    ts.tiles[kTree].beneath_tile = kSkirt;
    const TileIndex cycle[] = {kWater, kWater2, kWater3};
    set_animation(ts, cycle, 3);
    set_seasonal_variant(ts, SeasonalVariant{.tile = kGrass, .season = Name{"winter"}, .alternate = kSnow});
  }

  void TearDown() override
  {
    // What is allocated from the arenas goes before they do
    tilesets.reset();
    level.reset();
    memory::destroy(root);
  }

  TileSet make_tileset(const image::Image& atlas, int side, const char* name)
  {
    TileSet ts{doc};
    ts.name.assign(name);
    ts.slice.tile_width = side;
    ts.slice.tile_height = side;
    ts.image_width = atlas.width;
    ts.image_height = atlas.height;
    reslice(ts);
    return ts;
  }

  image::Image make_atlas(int side)
  {
    image::Image img = image::create(doc, side * kColumns, side * (kTiles / kColumns));
    for (int t = 0; t < kTiles; ++t)
    {
      for (int y = 0; y < side; ++y)
      {
        for (int x = 0; x < side; ++x)
        {
          const bool left = x < side / 2;
          int a = 255;
          switch (t)
          {
          case kHalf:
            a = left ? 255 : 0;
            break;
          case kTree:
            a = (y == 0) ? 255 : 0;
            break;
          case kSkirt:
            a = (y == side - 1) ? 255 : 0;
            break;
          case kBlank:
            a = 0;
            break;
          case kShade:
            a = left ? 128 : 0;
            break;
          case kPinhole:
            a = (x == 1 and y == 1) ? 0 : 255;
            break;
          default:
            break;
          }
          img.at((t % kColumns) * side + x, (t / kColumns) * side + y) = image::Rgba{
            static_cast<std::uint8_t>(20 * t),
            static_cast<std::uint8_t>(255 - 15 * t),
            static_cast<std::uint8_t>(x * 30 + y * 7),
            static_cast<std::uint8_t>(a)};
        }
      }
    }
    return img;
  }

  /// Adds a tile layer holding <code>tiles</code>, -1 for none
  std::size_t add(const char* name, const std::vector<int>& tiles, TileSetId tileset = 0)
  {
    const std::size_t at = add_layer(*level, LayerKind::kTiles, name);
    for (std::size_t x = 0; x < tiles.size(); ++x)
    {
      if (tiles[x] >= 0)
      {
        plane<TileGrid>(level->layers[at]).at(static_cast<int>(x), 0) =
          TileRef{tileset, static_cast<TileIndex>(tiles[x])};
      }
    }
    return at;
  }

  /// One cell as the game would show it at <code>frame</code> of every animated layer, over magenta
  Pixels draw(int cell, std::string_view season = {}, std::size_t frame = 0) const
  {
    Pixels out(kSide * kSide, image::Rgba{255, 0, 255, 255});
    for (const Layer& layer : level->layers)
    {
      const TileRef t =
        (layer.kind == LayerKind::kTiles and layer.visible) ? plane<TileGrid>(layer).at(cell, 0) : kEmptyTile;
      if (t.empty())
      {
        continue;
      }
      const TileSet& ts = (*tilesets)[t.tileset];
      TileIndex drawn = seasonal_tile(ts, t.tile, season);
      drawn = (layer.animation_fps > 0.0F) ? animation_frame(ts, drawn, frame) : drawn;
      for (const TileIndex which : {ts.tiles[drawn].beneath_tile, drawn})
      {
        if (which == kNoTileIndex)
        {
          continue;
        }
        const image::Image& img = atlases[t.tileset];
        const TileRect r = tile_rect(ts.slice, img.width, img.height, which);
        for (int i = 0; i < kSide * kSide; ++i)
        {
          out[i] = image::blend(out[i], img.at(r.x + i % kSide, r.y + i / kSide), layer.opacity);
        }
      }
    }
    return out;
  }

  /// Every cell in every season at every frame
  std::vector<Pixels> draw_all() const
  {
    std::vector<Pixels> out;
    for (int x = 0; x < level->settings.extents.width; ++x)
    {
      for (const char* season : {"", "winter"})
      {
        for (std::size_t frame = 0; frame < 6; ++frame)
        {
          out.push_back(draw(x, season, frame));
        }
      }
    }
    return out;
  }

  /// Squashes every layer, as the editor does, and returns the plan's summary
  MergeSummary squash(bool keep = false)
  {
    std::vector<std::size_t> layers(level->layers.size());
    for (std::size_t i = 0; i < layers.size(); ++i)
    {
      layers[i] = i;
    }
    memory::clear(work);
    memory::Arena plans;
    memory::push(work, plans, 14UL << 20U, "plans");
    MergePlan plan{plans};
    EXPECT_TRUE(
      plan_merge(*tilesets, atlases.data(), atlases.size(), *level, layers.data(), layers.size(), plans, plan).ok);
    MergedTiles tiles{plans};
    EXPECT_TRUE(draw_merged(*tilesets, atlases.data(), atlases.size(), plan, plans, tiles).ok);
    drawn = tiles.added.size();
    if (!tiles.added.empty())
    {
      const image::Image& old = atlases[plan.summary.target];
      EXPECT_TRUE(std::equal(old.pixels, old.pixels + old.width * old.height, tiles.atlas.pixels))
        << "the tiles that were there have moved";
      image::Image copy = image::create(doc, tiles.atlas.width, tiles.atlas.height);
      std::copy_n(tiles.atlas.pixels, copy.width * copy.height, copy.pixels);
      atlases[plan.summary.target] = copy;
    }
    add_merged(*tilesets, plan.summary.target, tiles);
    result = squash_merged(*level, layers.data(), layers.size(), plan, tiles.created, keep, work);
    return plan.summary;
  }

  [[nodiscard]] TileRef cell(std::size_t layer, int x) const { return plane<TileGrid>(level->layers[layer]).at(x, 0); }

  memory::Arena root;
  memory::Arena doc;
  memory::Arena work;
  std::optional<Level> level;
  std::optional<TileSets> tilesets;
  std::vector<image::Image> atlases;
  std::size_t drawn = 0;
  SquashResult result;
};

/// Nearly the same: a stack of part-transparent tiles is rounded once more than the layers were
void expect_close(const std::vector<Pixels>& a, const std::vector<Pixels>& b)
{
  ASSERT_EQ(a.size(), b.size());
  int worst = 0;
  for (std::size_t n = 0; n < a.size(); ++n)
  {
    for (std::size_t i = 0; i < a[n].size(); ++i)
    {
      worst = std::max(
        {worst, std::abs(a[n][i].r - b[n][i].r), std::abs(a[n][i].g - b[n][i].g), std::abs(a[n][i].b - b[n][i].b)});
    }
  }
  EXPECT_LE(worst, 2);
}

TEST_F(Merge, KeepsTheLookOfEveryCellInEverySeasonAndFrame)
{
  add("ground", {kGrass, kGrass, kWater, kWater, kSpare, kGrass, -1, kSpare});
  level->layers.back().animation_fps = 2.0F;
  add("detail", {kHalf, kHalf, kTree, kGrass, kPinhole, -1, kHalf, kShade});
  add("top", {-1, -1, kShade, -1, -1, kBlank, kShade, kTree});
  level->layers.back().opacity = 0.5F;
  const auto before = draw_all();
  const MergeSummary sum = squash();

  ASSERT_EQ(level->layers.size(), 1UL);
  EXPECT_EQ(level->layers[0].opacity, 1.0F) << "it is in the tiles now";
  EXPECT_EQ(level->layers[0].animation_fps, 2.0F);
  expect_close(before, draw_all());
  EXPECT_EQ(sum.unmerged, 0UL);
  EXPECT_EQ(sum.cells, 8UL);
  EXPECT_EQ(cell(0, 0), cell(0, 1)) << "stacked alike, so one tile";
  EXPECT_EQ(cell(0, 3), (TileRef{0, kGrass})) << "opaque, whatever is under it";
  EXPECT_EQ(cell(0, 5), (TileRef{0, kGrass})) << "a tile with nothing on it hides nothing";
  EXPECT_GE(cell(0, 4).tile, kTiles) << "one clear pixel is enough";
  EXPECT_EQ(find_animation(tilesets->front(), cell(0, 2).tile)->count, 3);
}

TEST_F(Merge, SquashingTheSameAgainAddsNothing)
{
  const auto lay = [this] {
    while (!level->layers.empty())
    {
      remove_layer(*level, level->layers.size() - 1);
    }
    // The last is a still that looks like a frame of the one before it and says something else, so it is a tile of its
    // own
    add("ground", {kGrass, kWater, kSpare, kWater, kWater2});
    level->layers.back().animation_fps = 2.0F;
    add("detail", {kHalf, kTree, kShade, kHalf, kHalf});
  };
  tilesets->front().tiles[kWater2].collision = collision::kTrigger;
  lay();
  squash();
  EXPECT_GT(drawn, 4UL);
  const std::size_t count = tilesets->front().tiles.size();
  std::vector<TileRef> first;
  for (int x = 0; x < 5; ++x)
  {
    first.push_back(cell(0, x));
  }
  lay();
  squash();
  EXPECT_EQ(drawn, 0UL);
  EXPECT_EQ(tilesets->front().tiles.size(), count);
  for (int x = 0; x < 5; ++x)
  {
    EXPECT_EQ(cell(0, x), first[static_cast<std::size_t>(x)]);
  }
  // The same picture with something else to say is another tile
  lay();
  tilesets->front().tiles[kHalf].collision = collision::kSolid;
  squash();
  EXPECT_GT(drawn, 0UL);
}

TEST_F(Merge, WhatTheTilesSayOfACellStaysTheSame)
{
  auto& tiles = tilesets->front().tiles;
  tiles[kGrass].semantic = 1;
  tiles[kGrass].material = 2;
  tiles[kSpare].collision = collision::kNorthWest;
  tiles[kSpare].semantic = 3;
  tiles[kHalf].collision = collision::kSouthEast;
  tiles[kBlank].collision = collision::kSolid;
  tiles[kShade].semantic = 2;
  // Seen through; hidden behind an opaque tile; and blocked by a tile with nothing drawn on it
  add("ground", {kGrass, kSpare, kGrass, kSpare, kBlank});
  add("detail", {kHalf, kWater, -1, kGrass, -1});
  add("top", {kShade, -1, kBlank, -1, kBlank});
  const auto derive = [this](std::size_t layer_count) {
    std::vector<std::vector<int>> out;
    std::vector<std::size_t> layers;
    for (std::size_t i = 0; i < layer_count; ++i)
    {
      layers.push_back(i);
    }
    for (int x = 0; x < 8; ++x)
    {
      std::vector<int> v(3, 0);
      for (std::size_t i = layer_count; i-- > 0;)
      {
        const TileRef t = cell(i, x);
        if (t.empty())
        {
          continue;
        }
        const TileInfo& info = tilesets->front().tiles[t.tile];
        v[0] |= info.collision;
        v[1] = (v[1] == 0) ? info.semantic : v[1];
        v[2] = (v[2] == 0) ? info.material : v[2];
      }
      out.push_back(v);
    }
    return out;
  };
  const auto before = derive(3);
  const auto look = draw_all();
  squash();
  EXPECT_EQ(derive(1), before);
  expect_close(look, draw_all());
}

TEST_F(Merge, TheSnowOnACellStaysTheSame)
{
  // A second tileset, whose masks have to be brought along
  atlases.push_back(make_atlas(kSide));
  tilesets->push_back(make_tileset(atlases[1], kSide, "other"));
  auto& tiles = tilesets->front().tiles;
  auto& others = tilesets->back().tiles;
  tiles[kGrass].accumulation_mask = kShade;
  tiles[kSnow].accumulation_mask = kPinhole;
  tiles[kSpare].semantic = 1;
  others[kHalf].accumulation_mask = kTree;
  // Its own; under what says nothing, seen and not; covered by ground; another tileset's; and a season's
  add("ground", {kGrass, kGrass, kSnow, kGrass, kSpare, kGrass, kGrass});
  add("detail", {-1, kHalf, kWater, kSpare, -1, -1, kHalf});
  add("other", {-1, -1, -1, -1, kHalf, kHalf, kBlank}, 1);

  const auto snow = [this] {
    std::vector<std::vector<int>> out;
    for (std::size_t x = 0; x < 7; ++x)
    {
      for (const char* season : {"", "winter"})
      {
        const TileRef mask = accumulation_of(*tilesets, *level, x, season).mask;
        std::vector<int>& v = out.emplace_back(kSide * kSide, 255);
        for (int i = 0; i < kSide * kSide and !mask.empty(); ++i)
        {
          const image::Image& img = atlases[mask.tileset];
          const TileRect r = tile_rect((*tilesets)[mask.tileset].slice, img.width, img.height, mask.tile);
          v[static_cast<std::size_t>(i)] = accumulation_at(img.at(r.x + i % kSide, r.y + i / kSide));
        }
      }
    }
    return out;
  };
  const auto before = snow();
  EXPECT_NE(before[0], before[1]) << "a mask that changes with the season";
  EXPECT_EQ(before[6], std::vector<int>(kSide * kSide, 255)) << "covered";
  const auto look = draw_all();
  squash();
  EXPECT_GT(drawn, 0UL);
  EXPECT_EQ(snow(), before);
  expect_close(look, draw_all());
}

TEST_F(Merge, AStillTileDoesNotStartToMove)
{
  add("ground", {kWater, kWater});
  add("waves", {-1, kWater});
  level->layers.back().animation_fps = 3.0F;
  const auto before = draw_all();
  squash();
  expect_close(before, draw_all());
  EXPECT_EQ(cell(0, 1), (TileRef{0, kWater}));
  EXPECT_EQ(find_animation(tilesets->front(), cell(0, 0).tile), nullptr);
}

TEST_F(Merge, TakesTheBaselineAndPropertiesOfTheTopmostTile)
{
  TileSet& ts = tilesets->front();
  ts.tiles[kHalf].y_sort_offset = 12;
  ts.tiles[kGrass].y_sort_offset = 3;
  set_property(ts, kHalf, "sound", "rustle");
  set_property(ts, kGrass, "sound", "step");
  add("ground", {kGrass});
  add("detail", {kHalf});
  squash();
  const TileIndex merged = cell(0, 0).tile;
  EXPECT_GE(merged, kTiles);
  EXPECT_EQ(ts.tiles[merged].y_sort_offset, 12);
  ASSERT_NE(find_property(ts, merged, "sound"), nullptr);
  EXPECT_EQ(find_property(ts, merged, "sound")->view(), "rustle");
}

TEST_F(Merge, TilesOfAnotherSizeAreKeptAsTheyAreAndCounted)
{
  atlases.push_back(make_atlas(kSide * 2));
  tilesets->push_back(make_tileset(atlases[1], kSide * 2, "big"));
  add("ground", {kGrass, kGrass, kGrass});
  add("detail", {-1, -1, kHalf});
  add("big", {kHalf, kGrass}, 1);
  const MergeSummary sum = squash();
  EXPECT_EQ(sum.unmerged, 1UL);
  EXPECT_EQ(result.see_through, 1UL);
  EXPECT_EQ(cell(0, 0), (TileRef{1, kHalf}));
  EXPECT_EQ(cell(0, 1), (TileRef{1, kGrass})) << "opaque, so nothing had to be drawn";
  EXPECT_GE(cell(0, 2).tile, kTiles);
}

TEST_F(Merge, ATilesetThatCannotGrowMergesNothing)
{
  tilesets->front().slice.rows = kTiles / kColumns;
  add("ground", {kGrass});
  add("detail", {kHalf});
  EXPECT_EQ(squash().unmerged, 1UL);
  EXPECT_EQ(cell(0, 0), (TileRef{0, kHalf}));
  EXPECT_EQ(drawn, 0UL);
}

TEST_F(Merge, HiddenLayersAreLeftAloneAndTheOriginalsCanBeKept)
{
  add("ground", {kGrass});
  add("hidden", {kSpare});
  level->layers.back().visible = false;
  add("detail", {kHalf});
  const auto before = draw_all();
  EXPECT_EQ(squash(true).layers, 2UL);
  ASSERT_EQ(level->layers.size(), 4UL);
  EXPECT_EQ(result.layer, 1UL);
  EXPECT_FALSE(level->layers[0].visible);
  EXPECT_TRUE(level->layers[1].visible);
  EXPECT_FALSE(level->layers[3].visible);
  EXPECT_EQ(cell(3, 0), (TileRef{0, kHalf}));
  expect_close(before, draw_all());
}

TEST_F(Merge, CyclesTooUnlikeForOneAreCounted)
{
  TileSet& ts = tilesets->front();
  // Three frames and five meet again after fifteen
  const TileIndex cycle[] = {kHalf, kTree, kShade, kPinhole, kSkirt};
  set_animation(ts, cycle, 5);
  add("ground", {kWater, kSpare});
  level->layers.back().animation_fps = 2.0F;
  add("detail", {kHalf, kHalf});
  level->layers.back().animation_fps = 4.0F;
  const MergeSummary sum = squash();
  EXPECT_EQ(sum.uneven, 1UL);
  EXPECT_TRUE(sum.rates_differ);
  EXPECT_EQ(sum.animation_fps, 2.0F);
  EXPECT_EQ(find_animation(ts, cell(0, 0).tile)->count, 5);
}

TEST_F(Merge, AnAtlasGrowsByWholeRowsAndNotPastTheLastIndex)
{
  const SliceParams slice{.tile_width = kSide, .tile_height = kSide};
  image::Image out;
  ASSERT_TRUE(grow_atlas(slice, atlases[0], kColumns + 1, work, out).ok);
  EXPECT_EQ(out.height, atlases[0].height + 2 * kSide);
  EXPECT_FALSE(grow_atlas(slice, atlases[0], kNoTileIndex, work, out).ok);
  memory::Arena small;
  memory::push(doc, small, 256, "small");
  EXPECT_FALSE(grow_atlas(slice, atlases[0], 1, small, out).ok);
}

}  // namespace
