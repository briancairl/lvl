/**
 * @copyright 2026-present Brian Cairl
 *
 * @file accumulation_test.cpp
 *
 * The masks that say how much of the snow on a tile stays: which counts at a cell, and drawing them into
 * the atlas.
 */

// C++ Standard Library
#include <algorithm>
#include <optional>
#include <vector>

// GTest
#include <gtest/gtest.h>

// LVL
#include "lvl/level/accumulation.hpp"

using namespace lvl;
using namespace lvl::level;

namespace
{

constexpr int kSide = 4;
constexpr std::size_t kPixels = kSide * kSide;

class Accumulated : public ::testing::Test
{
protected:
  Accumulated() { memory::create(root, 8UL << 20U); }

  void SetUp() override
  {
    memory::push(root, doc, 4UL << 20U, "doc");
    memory::push(root, work, 2UL << 20U, "work");
    level.emplace(doc);
    tilesets.emplace(memory::make_vector<TileSet>(doc));
    create_default(*level, Settings{.extents = {4, 1}});
    while (!level->layers.empty())
    {
      remove_layer(*level, level->layers.size() - 1);
    }
    // Four tiles across and three down, each of a color of its own
    atlas = image::create(doc, 4 * kSide, 3 * kSide);
    for (int y = 0; y < atlas.height; ++y)
    {
      for (int x = 0; x < atlas.width; ++x)
      {
        atlas.at(x, y) = image::Rgba{static_cast<std::uint8_t>(x * 9), static_cast<std::uint8_t>(y * 11), 40, 255};
      }
    }
    tilesets->emplace_back(doc);
    set().slice.tile_width = kSide;
    set().slice.tile_height = kSide;
    set().image_width = atlas.width;
    set().image_height = atlas.height;
    reslice(set());
  }

  void TearDown() override
  {
    tilesets.reset();
    level.reset();
    memory::destroy(root);
  }

  TileSet& set() { return tilesets->front(); }

  void add(const std::vector<int>& tiles, bool visible = true)
  {
    const std::size_t at = add_layer(*level, LayerKind::kTiles, "tiles");
    level->layers[at].visible = visible;
    for (std::size_t x = 0; x < tiles.size(); ++x)
    {
      plane<TileGrid>(level->layers[at]).values[x] =
        (tiles[x] < 0) ? kEmptyTile : TileRef{0, static_cast<TileIndex>(tiles[x])};
    }
  }

  /// Masks <code>tiles</code> with one amount all over each, through to the tileset, and says how many were added
  std::size_t draw(const std::vector<TileIndex>& tiles, const std::vector<int>& amounts)
  {
    std::vector<std::uint8_t> bytes;
    for (const int amount : amounts)
    {
      bytes.insert(bytes.end(), kPixels, static_cast<std::uint8_t>(amount));
    }
    memory::clear(work);
    AccumulationMasks masks;
    EXPECT_TRUE(draw_accumulation_masks(set(), atlas, tiles.data(), bytes.data(), tiles.size(), work, masks).ok);
    apply_accumulation_masks(set(), tiles.data(), tiles.size(), masks);
    atlas = image::create(doc, masks.atlas.width, masks.atlas.height);
    std::copy_n(masks.atlas.pixels, atlas.width * atlas.height, atlas.pixels);
    return masks.added;
  }

  /// How much stays on <code>tile</code> at its first pixel
  int amount(TileIndex tile)
  {
    std::vector<std::uint8_t> out(kPixels);
    read_accumulation_mask(set(), atlas, tile, out.data());
    return out.front();
  }

  memory::Arena root;
  memory::Arena doc;
  memory::Arena work;
  std::optional<Level> level;
  std::optional<TileSets> tilesets;
  image::Image atlas;
};

}  // namespace

TEST_F(Accumulated, IsHowLightAMaskIsTimesHowOpaque)
{
  EXPECT_EQ(accumulation_at({255, 255, 255, 255}), 255);
  EXPECT_EQ(accumulation_at({0, 0, 0, 255}), 0) << "black";
  EXPECT_EQ(accumulation_at({255, 255, 255, 0}), 0) << "nothing there";
  EXPECT_EQ(accumulation_at({128, 128, 128, 255}), 128) << "grey";
  for (int amount = 0; amount < 256; ++amount)
  {
    EXPECT_EQ(accumulation_at(accumulation_pixel(static_cast<std::uint8_t>(amount))), amount);
  }
}

TEST_F(Accumulated, NoneLiesOnWhatIsMostlySeeThrough)
{
  const image::Rgba half{255, 255, 255, 128};
  EXPECT_EQ(accumulation_on({10, 20, 30, 255}, half), 128);
  EXPECT_EQ(accumulation_on({10, 20, 30, 128}, half), 128);
  EXPECT_EQ(accumulation_on({10, 20, 30, 127}, half), 0) << "a shadow";
}

TEST_F(Accumulated, WhatStandsAmongTheObjectsHasNoSayOfTheGround)
{
  auto& tiles = set().tiles;
  tiles[0].semantic = 1;
  tiles[1].accumulation_mask = 8;
  tiles[2].accumulation_mask = 9;
  tiles[2].beneath = true;
  add({0, 0, -1, 0});
  add({1, 2, 1, 1});
  Layer& top = level->layers.back();
  top.z_sorted = true;
  EXPECT_TRUE(accumulation_of(*tilesets, *level, 0, "").mask.empty()) << "the mask of what stands is its own";
  EXPECT_EQ(accumulation_of(*tilesets, *level, 1, "").mask, (TileRef{0, 9})) << "drawn beneath the objects";
  EXPECT_TRUE(accumulation_of(*tilesets, *level, 2, "").ground) << "whatever is there, there is ground under it";
  top.z_sorted = false;
  EXPECT_EQ(accumulation_of(*tilesets, *level, 0, "").mask, (TileRef{0, 8}));
}

TEST_F(Accumulated, TheTopmostTileThatSaysAnythingCounts)
{
  auto& tiles = set().tiles;
  // 0: masked. 1: ground of a kind, with no mask. 2: neither. 3: masked, and of a kind
  tiles[0].accumulation_mask = 8;
  tiles[1].semantic = 1;
  tiles[3].semantic = 1;
  tiles[3].accumulation_mask = 9;
  set_seasonal_variant(set(), SeasonalVariant{.tile = 2, .season = "winter", .alternate = 3});
  add({0, 0, 3, -1});
  add({2, 1, 2, -1});
  add({-1, 3, 1, -1}, false);

  const auto mask = [&](std::size_t cell, std::string_view season = {}) {
    return accumulation_of(*tilesets, *level, cell, season).mask;
  };
  EXPECT_EQ(mask(0), (TileRef{0, 8})) << "seen through a tile that says nothing of the ground";
  EXPECT_EQ(mask(1), kEmptyTile) << "covered by ground without one, and the layer over that is hidden";
  EXPECT_EQ(mask(2), (TileRef{0, 9}));
  EXPECT_EQ(mask(0, "winter"), (TileRef{0, 9})) << "the alternate's own, in its season";
  EXPECT_TRUE(accumulation_of(*tilesets, *level, 1).ground);
  EXPECT_FALSE(accumulation_of(*tilesets, *level, 3).ground);
}

TEST_F(Accumulated, MasksGoInNewRowsAndAlikeOnesShareATile)
{
  const auto before = std::vector<image::Rgba>(atlas.pixels, atlas.pixels + atlas.width * atlas.height);
  EXPECT_EQ(draw({0, 1, 2, 3}, {0, 100, 0, 255}), 2UL);
  EXPECT_EQ(atlas.height, 4 * kSide) << "one row more";
  EXPECT_TRUE(std::equal(before.begin(), before.end(), atlas.pixels)) << "a tile that was there has changed";
  EXPECT_EQ(set().tiles[0].accumulation_mask, 12);
  EXPECT_EQ(set().tiles[1].accumulation_mask, 13);
  EXPECT_EQ(set().tiles[2].accumulation_mask, 12) << "the same mask";
  EXPECT_EQ(set().tiles[3].accumulation_mask, kNoTileIndex) << "one that takes nothing away is none";
  EXPECT_TRUE(set().tiles[12].hidden);
  EXPECT_FALSE(set().tiles[0].hidden);
  EXPECT_EQ(amount(0), 0);
  EXPECT_EQ(amount(1), 100);
  EXPECT_EQ(amount(3), 255);

  // One already in the atlas that a tile elsewhere uses
  EXPECT_EQ(draw({4}, {100}), 0UL);
  EXPECT_EQ(set().tiles[4].accumulation_mask, 13);
}

TEST_F(Accumulated, GoingBackToAMaskDrawsOverIt)
{
  draw({0, 1}, {10, 20});
  const int height = atlas.height;
  EXPECT_EQ(draw({0, 1}, {20, 30}), 0UL);
  EXPECT_EQ(atlas.height, height);
  EXPECT_EQ(amount(0), 20);
  EXPECT_EQ(amount(1), 30);

  // But not over what another tile needs
  draw({2}, {30});
  ASSERT_EQ(set().tiles[2].accumulation_mask, set().tiles[1].accumulation_mask);
  EXPECT_EQ(draw({1}, {40}), 1UL);
  EXPECT_EQ(amount(1), 40);
  EXPECT_EQ(amount(2), 30);

  // Nor over a tile that is not hidden, which may be on a map
  set().tiles[5].accumulation_mask = 6;
  const int was = amount(5);
  EXPECT_EQ(draw({5}, {77}), 1UL);
  EXPECT_EQ(amount(5), 77);
  EXPECT_EQ(accumulation_at(atlas.at(2 * kSide, kSide)), was);

  // Taking a mask away takes nothing from the atlas
  EXPECT_EQ(draw({5}, {255}), 0UL);
  EXPECT_EQ(set().tiles[5].accumulation_mask, kNoTileIndex);
}

TEST_F(Accumulated, AnAtlasThatCannotGrowIsRefused)
{
  set().slice.rows = 3;
  const TileIndex tile = 0;
  const std::vector<std::uint8_t> bytes(kPixels, 0);
  AccumulationMasks masks;
  EXPECT_FALSE(draw_accumulation_masks(set(), atlas, &tile, bytes.data(), 1, work, masks).ok);
}
