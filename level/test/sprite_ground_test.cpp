/**
 * @copyright 2026-present Brian Cairl
 *
 * @file sprite_ground_test.cpp
 *
 * Cutting the ground out of the sprites of a sheet: where it goes, what shares it, and the atlas that comes of it.
 */

// C++ Standard Library
#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <vector>

// GTest
#include <gtest/gtest.h>

// LVL
#include "lvl/level/sprite_ground.hpp"

using namespace lvl;
using namespace lvl::level;

namespace
{

constexpr int kWidth = 32;
constexpr int kHeight = 24;

class SpriteGround : public ::testing::Test
{
protected:
  SpriteGround() { memory::create(root, 8UL << 20U); }

  ~SpriteGround() override
  {
    sheet.reset();
    plan.reset();
    memory::destroy(root);
  }

  void SetUp() override
  {
    memory::push(root, doc, 2UL << 20U, "doc");
    memory::push(root, work, 4UL << 20U, "work");
    sheet.emplace(doc);
    // Every pixel a color of its own, so that where one ends up says which it was
    atlas = image::create(doc, kWidth, kHeight);
    for (int y = 0; y < kHeight; ++y)
    {
      for (int x = 0; x < kWidth; ++x)
      {
        atlas.at(x, y) = image::Rgba{static_cast<std::uint8_t>(x), static_cast<std::uint8_t>(y), 7, 255};
      }
    }
    mask.assign(static_cast<std::size_t>(kWidth) * kHeight, 0);
  }

  void add(const char* name, const FrameGroup& group) { ASSERT_NE(set_sequence(*sheet, name, &group, 1), kNoSequence); }

  void paint(const PixelRect& r)
  {
    for (int y = r.y; y < r.y + r.h; ++y)
    {
      std::fill_n(mask.begin() + static_cast<std::ptrdiff_t>(y) * atlas.width + r.x, r.w, std::uint8_t{1});
    }
  }

  Status make_plan()
  {
    plan.emplace(work);
    return plan_sprite_ground(*sheet, atlas, mask.data(), work, *plan);
  }

  /// Plans, draws and applies it, leaving the new atlas in place of the one there was with nothing painted
  void split()
  {
    ASSERT_TRUE(make_plan().ok);
    image::Image out;
    ASSERT_TRUE(draw_sprite_ground(*sheet, *plan, atlas, mask.data(), doc, out).ok);
    apply_sprite_ground(*sheet, *plan);
    atlas = out;
    mask.assign(atlas.size(), 0);
  }

  SpriteFrame frame_of(const char* name, std::size_t i = 0)
  {
    SpriteFrame frame;
    EXPECT_TRUE(sequence_frame(*sheet, sheet->sequences[find_sequence(*sheet, name)], i, frame));
    return frame;
  }

  /// A frame as it is drawn, its ground and then the rest over it, has to be what it was on the first atlas
  void expect_whole(const SpriteFrame& frame)
  {
    for (int y = 0; y < frame.rect.h; ++y)
    {
      for (int x = 0; x < frame.rect.w; ++x)
      {
        const image::Rgba top = atlas.at(frame.rect.x + x, frame.rect.y + y);
        image::Rgba low{0, 0, 0, 0};
        if (!frame.beneath.empty())
        {
          low = atlas.at(frame.beneath.x + x, frame.beneath.y + y);
        }
        // In one of the two and never in both, or a part-transparent pixel would be drawn twice
        EXPECT_NE(top.a != 0, low.a != 0) << x << "," << y;
        const image::Rgba is = (top.a != 0) ? top : low;
        EXPECT_EQ(static_cast<int>(is.r), frame.rect.x + x);
        EXPECT_EQ(static_cast<int>(is.g), frame.rect.y + y);
      }
    }
  }

  memory::Arena root;
  memory::Arena doc;
  memory::Arena work;
  std::optional<SpriteSheet> sheet;
  std::optional<SpriteGroundPlan> plan;
  image::Image atlas;
  std::vector<std::uint8_t> mask;
};

TEST_F(SpriteGround, GoesToNewRowsAtTheBottomAndMovesNoFrame)
{
  add("sway", FrameGroup{.layout = FrameLayout::kGrid, .rect = {0, 0, 8, 12}, .rows = 1, .cols = 3});
  add("rock", FrameGroup{.rect = {24, 12, 8, 8}});
  add("plain", FrameGroup{.rect = {0, 12, 8, 8}});
  // The bottom of two of the three frames that sway, and of the rock
  paint({0, 9, 16, 3});
  paint({24, 18, 8, 2});
  split();
  EXPECT_EQ(plan->groups, 2U);
  EXPECT_EQ(plan->sequences, 2U);
  // Beside each other, so as tall as the taller
  EXPECT_EQ(atlas.width, kWidth);
  EXPECT_EQ(atlas.height, kHeight + 12);

  for (std::size_t i = 0; i < 3; ++i)
  {
    const SpriteFrame frame = frame_of("sway", i);
    EXPECT_EQ(frame.rect, (PixelRect{static_cast<int>(i) * 8, 0, 8, 12}));
    EXPECT_GE(frame.beneath.y, kHeight);
    expect_whole(frame);
  }
  EXPECT_EQ(atlas.at(0, 9).a, 0);
  EXPECT_EQ(atlas.at(0, 8).a, 255);
  expect_whole(frame_of("rock"));
  EXPECT_TRUE(frame_of("plain").beneath.empty());
  expect_whole(frame_of("plain"));
}

TEST_F(SpriteGround, IsSharedByWhatIsCutFromTheSamePixels)
{
  // A still that is one frame of a walk, one flipped, and the walk itself, which is the biggest and comes last
  add("still", FrameGroup{.rect = {8, 0, 8, 12}});
  add("left", FrameGroup{.rect = {8, 0, 8, 12}, .flip_x = true});
  add("walk", FrameGroup{.layout = FrameLayout::kGrid, .rect = {0, 0, 8, 12}, .rows = 1, .cols = 4});
  paint({8, 10, 8, 2});
  split();
  EXPECT_EQ(plan->sequences, 3U);
  EXPECT_EQ(atlas.height, kHeight + 12);
  EXPECT_EQ(frame_of("still").beneath, frame_of("walk", 1).beneath);
  EXPECT_EQ(frame_of("left").beneath, frame_of("walk", 1).beneath);
  EXPECT_TRUE(frame_of("left").flip_x);
  for (std::size_t i = 0; i < 4; ++i)
  {
    expect_whole(frame_of("walk", i));
  }
}

TEST_F(SpriteGround, FramesThatOnlyOverlapEachGetAllOfTheirOwn)
{
  add("a", FrameGroup{.rect = {0, 0, 8, 8}});
  add("b", FrameGroup{.rect = {4, 0, 8, 8}});
  paint({4, 6, 4, 2});
  split();
  EXPECT_NE(frame_of("a").beneath, frame_of("b").beneath);
  expect_whole(frame_of("a"));
  expect_whole(frame_of("b"));
}

TEST_F(SpriteGround, MoreOfItIsPutWithWhatWasCutOutBefore)
{
  add("sway", FrameGroup{.layout = FrameLayout::kGrid, .rect = {0, 0, 8, 12}, .rows = 1, .cols = 2});
  paint({0, 11, 8, 1});
  split();
  const PixelRect ground = frame_of("sway").beneath;
  const int height = atlas.height;
  // The other frame's too now, and a new animation cut from that one alone
  add("late", FrameGroup{.rect = {8, 0, 8, 12}});
  paint({0, 10, 16, 2});
  split();
  EXPECT_EQ(atlas.height, height);
  EXPECT_EQ(frame_of("sway").beneath, ground);
  EXPECT_EQ(frame_of("late").beneath, frame_of("sway", 1).beneath);
  expect_whole(frame_of("sway", 0));
  expect_whole(frame_of("sway", 1));
}

TEST_F(SpriteGround, IsFoundByFramesCutFromTheAtlasAfterwards)
{
  add("sway", FrameGroup{.layout = FrameLayout::kGrid, .rect = {0, 0, 8, 12}, .rows = 1, .cols = 2});
  paint({0, 10, 16, 2});
  split();
  FrameGroup still{.rect = {8, 0, 8, 12}};
  EXPECT_TRUE(adopt_ground(*sheet, still));
  add("still", still);
  expect_whole(frame_of("still"));
  FrameGroup across{.rect = {12, 0, 8, 12}};
  EXPECT_FALSE(adopt_ground(*sheet, across));
  EXPECT_FALSE(across.has_beneath);
}

TEST_F(SpriteGround, WrapsToAnotherRowWhenTheAtlasIsNotWideEnough)
{
  add("wide", FrameGroup{.rect = {0, 0, 24, 8}});
  add("other", FrameGroup{.rect = {8, 8, 24, 6}});
  paint({0, 7, 24, 1});
  paint({8, 13, 24, 1});
  split();
  EXPECT_EQ(atlas.height, kHeight + 8 + 6);
  expect_whole(frame_of("wide"));
  expect_whole(frame_of("other"));
}

TEST_F(SpriteGround, AGridThatStartsPartOfTheWayInKeepsItsGroundUnderEachFrame)
{
  add(
    "late",
    FrameGroup{.layout = FrameLayout::kGrid, .rect = {0, 0, 8, 8}, .rows = 2, .cols = 3, .start = 2, .stop = 5});
  paint({0, 6, 24, 2});
  paint({0, 14, 24, 2});
  split();
  const SpriteSequence& late = sheet->sequences[find_sequence(*sheet, "late")];
  for (std::size_t i = 0; i < frame_count(*sheet, late); ++i)
  {
    expect_whole(frame_of("late", i));
  }
}

TEST_F(SpriteGround, PaintThatCoversNothingComesToNothing)
{
  add("rock", FrameGroup{.rect = {0, 0, 8, 8}});
  // Outside every frame, and where there is nothing to see
  paint({20, 20, 4, 2});
  atlas.at(3, 3).a = 0;
  paint({3, 3, 1, 1});
  ASSERT_TRUE(make_plan().ok);
  EXPECT_EQ(plan->groups, 0U);
  EXPECT_EQ(plan->height, kHeight);
}

TEST_F(SpriteGround, FramesThatReachOutOfTheAtlasAreRefused)
{
  add("off", FrameGroup{.rect = {28, 0, 8, 8}});
  add("rock", FrameGroup{.rect = {0, 0, 8, 8}});
  // Only if they have any ground, since otherwise they are left alone
  paint({0, 7, 8, 1});
  EXPECT_TRUE(make_plan().ok);
  paint({28, 7, 4, 1});
  const Status s = make_plan();
  EXPECT_FALSE(s.ok);
  EXPECT_NE(s.message.view().find("off"), std::string_view::npos);
}

TEST_F(SpriteGround, TheSnowMaskStaysAsBigAndSaysTheSameOfTheGround)
{
  add("rock", FrameGroup{.rect = {0, 0, 8, 8}});
  paint({0, 6, 8, 2});
  image::Image snow = image::create(doc, kWidth, kHeight);
  for (std::size_t i = 0; i < snow.size(); ++i)
  {
    snow.pixels[i] = image::Rgba{static_cast<std::uint8_t>(i % 251), 0, 0, 255};
  }
  ASSERT_TRUE(make_plan().ok);
  image::Image out;
  ASSERT_TRUE(move_accumulation_mask(*sheet, *plan, atlas, mask.data(), snow, work, out).ok);
  apply_sprite_ground(*sheet, *plan);
  EXPECT_EQ(out.width, kWidth);
  EXPECT_EQ(out.height, plan->height);
  const PixelRect ground = frame_of("rock").beneath;
  for (int x = 0; x < 8; ++x)
  {
    EXPECT_EQ(out.at(ground.x + x, ground.y + 7).r, snow.at(x, 7).r);
    EXPECT_EQ(out.at(x, 3).r, snow.at(x, 3).r);
  }
  // One that is not the atlas's is not made to look as if it were
  const image::Image small = image::create(doc, 8, 8);
  EXPECT_FALSE(move_accumulation_mask(*sheet, *plan, atlas, mask.data(), small, work, out).ok);
}

}  // namespace
