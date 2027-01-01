// C++ Standard Library
#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <string>
#include <utility>
#include <vector>

// GTest
#include <gtest/gtest.h>

// LVL
#include "lvl/level/frame_edit.hpp"
#include "lvl/level/game_object.hpp"
#include "lvl/level/level.hpp"
#include "lvl/level/sprite.hpp"
#include "lvl/level/squash.hpp"

using namespace lvl;
using namespace lvl::level;

class LevelModel : public ::testing::Test
{
protected:
  void SetUp() override { memory::create(arena, 1 << 24, "document"); }
  void TearDown() override { memory::destroy(arena); }
  memory::Arena arena;
};

TEST_F(LevelModel, DefaultLevelHasCatalogsAndLayers)
{
  Level level{arena};
  create_default(level, Settings{.name = "test", .extents = {8, 4}});
  ASSERT_EQ(level.layers.size(), 4UL);
  EXPECT_EQ(extents(level.layers[1]), (Extents{8, 4}));
  EXPECT_LT(find_layer(level, LayerKind::kCollision), level.layers.size());
}

TEST_F(LevelModel, ResetRewindsArena)
{
  Level level{arena};
  const auto base = arena.utilized;
  create_default(level, Settings{.extents = {256, 256}});
  EXPECT_GT(arena.utilized, base + 256UL * 256UL);
  reset(level);
  EXPECT_LE(arena.utilized, base + 1024UL);
}

TEST_F(LevelModel, ResizeKeepsOverlap)
{
  Level level{arena};
  create_default(level, Settings{.extents = {4, 4}});
  auto& ground = plane<TileGrid>(level.layers[1]);
  ground.at(1, 2) = TileRef{0, 7};
  resize(level, Extents{2, 8});
  EXPECT_EQ(ground.extents, (Extents{2, 8}));
  EXPECT_EQ(ground.at(1, 2), (TileRef{0, 7}));
  EXPECT_TRUE(ground.at(1, 7).empty());
}

TEST_F(LevelModel, MoveAndRemoveLayers)
{
  Level level{arena};
  create_default(level, Settings{.extents = {4, 4}});
  move_layer(level, 0, 3);
  EXPECT_EQ(level.layers[3].kind, LayerKind::kHeight);
  move_layer(level, 3, 0);
  EXPECT_EQ(level.layers[0].kind, LayerKind::kHeight);
  remove_layer(level, 0);
  EXPECT_EQ(level.layers.size(), 3UL);
}

TEST_F(LevelModel, StartingMoistureIsCountedInWholeSteps)
{
  Level level{arena};
  create_default(level, Settings{.extents = {4, 4}});
  for (const LayerKind kind : {LayerKind::kHumidity, LayerKind::kAccumulation, LayerKind::kMoisture})
  {
    EXPECT_TRUE(is_starting_moisture(kind));
    EXPECT_TRUE(is_scalar(kind));
    const Layer& layer = level.layers[add_layer(level, kind, enum_name(kind))];
    EXPECT_EQ(plane<ScalarGrid>(layer).at(3, 3), 0.0F) << "which leaves it to the weather";
  }
  EXPECT_FALSE(is_starting_moisture(LayerKind::kWater));

  EXPECT_EQ(moisture_steps(0.0F), 0);
  EXPECT_EQ(moisture_steps(-1.0F), 0);
  EXPECT_EQ(moisture_steps(std::numeric_limits<float>::quiet_NaN()), 0);
  EXPECT_EQ(moisture_steps(1e-6F), 1) << "next to nothing is still something that was said";
  EXPECT_EQ(moisture_steps(0.001F), 1);
  EXPECT_EQ(moisture_steps(1.0F), 1000);
  EXPECT_EQ(moisture_steps(1.2345F), 1235);
  EXPECT_EQ(moisture_steps(std::numeric_limits<float>::infinity()), 65535);
}

TEST_F(LevelModel, SlicingAndSeasonalVariants)
{
  Level level{arena};
  create_default(level, Settings{.extents = {4, 4}});
  TileSets tilesets = memory::make_vector<TileSet>(arena);
  tilesets.emplace_back(arena);
  auto& ts = tilesets.back();
  ts.slice =
    SliceParams{.tile_width = 16, .tile_height = 16, .margin_x = 1, .margin_y = 1, .spacing_x = 2, .spacing_y = 2};
  ts.image_width = 1 + 4 * 16 + 3 * 2;
  ts.image_height = 1 + 2 * 16 + 1 * 2;
  reslice(ts);
  ASSERT_EQ(ts.tiles.size(), 8UL);
  const TileRect r = tile_rect(ts.slice, ts.image_width, ts.image_height, 5);
  EXPECT_EQ(r.x, 1 + 18);
  EXPECT_EQ(r.y, 1 + 18);

  // Ids into the project's catalogs; this test only needs them to be distinct
  constexpr MaterialId snow = 1;
  constexpr MaterialId grass = 2;
  ts.tiles[2].material = grass;
  set_seasonal_variant(ts, SeasonalVariant{.tile = 2, .season = "winter", .alternate = 6, .material = snow});
  EXPECT_EQ(seasonal_tile(ts, 2, "winter"), 6);
  EXPECT_EQ(seasonal_tile(ts, 2, "summer"), 2);
  EXPECT_EQ(seasonal_material(ts, 2, "winter"), snow);
  EXPECT_EQ(seasonal_material(ts, 2, "summer"), ts.tiles[2].material);
  auto lookup = memory::make_vector<TileIndex>(arena);
  resolve_season(ts, "winter", lookup);
  EXPECT_EQ(lookup[2], 6);
  EXPECT_EQ(lookup[3], 3);
}

TEST_F(LevelModel, TileAnimationsAreCyclesFoundByTheirFirstFrame)
{
  TileSets tilesets = memory::make_vector<TileSet>(arena);
  tilesets.emplace_back(arena);
  auto& ts = tilesets.back();
  ts.slice = SliceParams{.tile_width = 16, .tile_height = 16};
  ts.image_width = 16 * 8;
  ts.image_height = 16 * 4;
  reslice(ts);
  ASSERT_EQ(ts.tiles.size(), 32UL);

  const TileIndex waves[] = {3, 4, 5};
  set_animation(ts, waves, 3);
  ASSERT_EQ(ts.animations.size(), 1UL);
  // Frame 0 is the tile as painted -- what a level's cells hold -- so it is what the cycle is
  // found by, and what a game with no animation draws
  EXPECT_EQ(animation_frame(ts, 3, 0), 3);
  EXPECT_EQ(animation_frame(ts, 3, 1), 4);
  EXPECT_EQ(animation_frame(ts, 3, 2), 5);
  // The counter is unbounded and wraps on the cycle's own length, so one counter drives cycles
  // of different lengths and they meet again at frame 0
  EXPECT_EQ(animation_frame(ts, 3, 3), 3);
  EXPECT_EQ(animation_frame(ts, 3, 100), 4);
  // A tile with no cycle is itself at every frame: that is what makes it safe to ask per cell
  EXPECT_EQ(animation_frame(ts, 7, 2), 7);
  // ... and so is one the atlas does not have
  EXPECT_EQ(animation_frame(ts, 999, 2), 999);

  // A cycle is keyed by frame 0, but the frame someone points at is as likely to be a later one
  EXPECT_EQ(find_animation(ts, 5), nullptr) << "only frame 0 keys a cycle";
  ASSERT_NE(find_animation_with_frame(ts, 5), nullptr);
  EXPECT_EQ(find_animation_with_frame(ts, 5)->tile, 3);
  EXPECT_EQ(find_animation_with_frame(ts, 3)->tile, 3);
  EXPECT_EQ(find_animation_with_frame(ts, 7), nullptr) << "a tile in no cycle";

  // Replaced by its first frame rather than added twice, so re-cutting a cycle changes it
  const TileIndex recut[] = {3, 6};
  set_animation(ts, recut, 2);
  ASSERT_EQ(ts.animations.size(), 1UL);
  EXPECT_EQ(animation_frame(ts, 3, 1), 6);

  // Fewer than two frames is a still, and a still is the ABSENCE of an entry rather than one
  // saying nothing -- otherwise every lookup pays for rows that do not move
  const TileIndex single[] = {3};
  set_animation(ts, single, 1);
  EXPECT_TRUE(ts.animations.empty());
  EXPECT_EQ(find_animation(ts, 3), nullptr);

  // A tile that is frame 0 of its own cycle and a later frame of another answers with its own:
  // that is the one a cell holding it is drawn through
  set_animation(ts, waves, 3);
  const TileIndex borrows[] = {5, 3};
  set_animation(ts, borrows, 2);
  ASSERT_NE(find_animation_with_frame(ts, 5), nullptr);
  EXPECT_EQ(find_animation_with_frame(ts, 5)->tile, 5);
  remove_animation(ts, 5);

  remove_animation(ts, 3);
  EXPECT_TRUE(ts.animations.empty());
}

TEST_F(LevelModel, AnimationFramesReorderAndTileFollowsFrameZero)
{
  TileSets tilesets = memory::make_vector<TileSet>(arena);
  tilesets.emplace_back(arena);
  auto& ts = tilesets.back();
  ts.slice = SliceParams{.tile_width = 16, .tile_height = 16};
  ts.image_width = 16 * 8;
  ts.image_height = 16 * 4;
  reslice(ts);

  const TileIndex waves[] = {3, 4, 5};
  set_animation(ts, waves, 3);

  // The order a cycle runs in is not the order its frames sit in the atlas, which is all the
  // palette can offer: moving a later frame is what says the real order
  EXPECT_TRUE(move_animation_frame(ts, 0, 2, 1));
  EXPECT_EQ(animation_frame(ts, 3, 1), 5);
  EXPECT_EQ(animation_frame(ts, 3, 2), 4);
  EXPECT_EQ(ts.animations[0].tile, 3) << "moving a later frame does not re-key the cycle";

  // A frame twice is how a ping-pong is said, and nothing else can say it
  EXPECT_TRUE(insert_animation_frame(ts, 0, 3, 5));
  ASSERT_EQ(ts.animations[0].count, 4);
  EXPECT_EQ(animation_frame(ts, 3, 3), 5);
  EXPECT_EQ(animation_frame(ts, 3, 4), 3) << "and it still wraps on its own length";

  // Moving a frame into FIRST place re-keys the cycle, because frame 0 is what the cells hold
  // and what the cycle is found by
  EXPECT_TRUE(move_animation_frame(ts, 0, 1, 0));
  EXPECT_EQ(ts.animations[0].tile, 5);
  EXPECT_EQ(find_animation(ts, 3), nullptr) << "the old first frame no longer keys it";
  ASSERT_NE(find_animation(ts, 5), nullptr);
  EXPECT_TRUE(move_animation_frame(ts, 0, 0, 1));
  EXPECT_EQ(ts.animations[0].tile, 3) << "and back";

  // Nothing moves for a bad index, or for a move to where it already is
  EXPECT_FALSE(move_animation_frame(ts, 9, 0, 1));
  EXPECT_FALSE(move_animation_frame(ts, 0, 1, 1));
  EXPECT_FALSE(move_animation_frame(ts, 0, 0, 99));
}

TEST_F(LevelModel, ReKeyingOntoATileAnotherCycleClaimsIsRefused)
{
  TileSets tilesets = memory::make_vector<TileSet>(arena);
  tilesets.emplace_back(arena);
  auto& ts = tilesets.back();
  ts.slice = SliceParams{.tile_width = 16, .tile_height = 16};
  ts.image_width = 16 * 8;
  ts.image_height = 16 * 4;
  reslice(ts);

  const TileIndex first[] = {1, 7, 8};
  const TileIndex second[] = {7, 9};
  set_animation(ts, first, 3);
  set_animation(ts, second, 2);
  ASSERT_EQ(ts.animations.size(), 2UL);

  // Tile 7 already keys the second cycle. Moving it to the front of the first would make two
  // cycles found by one tile, which is a coin toss over which a cell runs -- so it is refused
  // rather than silently made.
  EXPECT_FALSE(move_animation_frame(ts, 0, 1, 0));
  EXPECT_EQ(ts.animations[0].tile, 1) << "and the cycle is left exactly as it was";
  EXPECT_EQ(ts.animations[0].frames[1], 7);
  // The same rule for an insert at the front
  EXPECT_FALSE(insert_animation_frame(ts, 0, 0, 7));
}

TEST_F(LevelModel, ErasingDownToOneFrameRemovesTheCycle)
{
  TileSets tilesets = memory::make_vector<TileSet>(arena);
  tilesets.emplace_back(arena);
  auto& ts = tilesets.back();
  ts.slice = SliceParams{.tile_width = 16, .tile_height = 16};
  ts.image_width = 16 * 8;
  ts.image_height = 16 * 4;
  reslice(ts);

  const TileIndex waves[] = {2, 3, 4};
  set_animation(ts, waves, 3);
  erase_animation_frame(ts, 0, 1);
  ASSERT_EQ(ts.animations.size(), 1UL);
  ASSERT_EQ(ts.animations[0].count, 2);
  EXPECT_EQ(animation_frame(ts, 2, 1), 4);

  // Erasing frame 0 re-keys what is left, as a move into first place does
  erase_animation_frame(ts, 0, 0);
  // ... except that two frames down to one is a still, and a still is no entry at all
  EXPECT_TRUE(ts.animations.empty());
}

TEST_F(LevelModel, ResliceDropsACycleWhoseFramesAreGone)
{
  TileSets tilesets = memory::make_vector<TileSet>(arena);
  tilesets.emplace_back(arena);
  auto& ts = tilesets.back();
  ts.slice = SliceParams{.tile_width = 16, .tile_height = 16};
  ts.image_width = 16 * 8;
  ts.image_height = 16 * 4;
  reslice(ts);

  const TileIndex kept[] = {1, 2};
  const TileIndex lost[] = {3, 30};
  set_animation(ts, kept, 2);
  set_animation(ts, lost, 2);
  ASSERT_EQ(ts.animations.size(), 2UL);

  // The atlas shrinks and frame 30 goes with it. The WHOLE cycle goes rather than the one frame:
  // a cycle that stutters on a tile which is not there is worse than the still it was before
  ts.image_height = 16 * 2;
  reslice(ts);
  ASSERT_EQ(ts.animations.size(), 1UL);
  EXPECT_EQ(ts.animations[0].tile, 1);
}

TEST_F(LevelModel, ResliceDropsAGroundTileThatIsGone)
{
  TileSets tilesets = memory::make_vector<TileSet>(arena);
  tilesets.emplace_back(arena);
  auto& ts = tilesets.back();
  ts.slice = SliceParams{.tile_width = 16, .tile_height = 16};
  ts.image_width = 16 * 8;
  ts.image_height = 16 * 4;
  reslice(ts);
  ASSERT_EQ(ts.tiles.size(), 32UL);

  // A tile whose ground was split into one of the rows the split appended
  ts.tiles[3].beneath_tile = 30;
  ts.tiles[4].beneath_tile = 2;
  ts.tiles[3].accumulation_mask = 31;
  ts.tiles[4].accumulation_mask = 3;

  // The atlas shrinks back, so the appended row is no longer there to point at
  ts.image_height = 16 * 2;
  reslice(ts);
  ASSERT_EQ(ts.tiles.size(), 16UL);
  EXPECT_EQ(ts.tiles[3].beneath_tile, kNoTileIndex) << "a ground tile the atlas no longer has";
  EXPECT_EQ(ts.tiles[4].beneath_tile, 2) << "one it still has is kept";
  EXPECT_EQ(ts.tiles[3].accumulation_mask, kNoTileIndex) << "and the same of a mask";
  EXPECT_EQ(ts.tiles[4].accumulation_mask, 3);
}

TEST_F(LevelModel, TileGroupsSpanOneCellTable)
{
  TileSets tilesets = memory::make_vector<TileSet>(arena);
  tilesets.emplace_back(arena);
  auto& ts = tilesets.back();
  ts.slice = SliceParams{.tile_width = 16, .tile_height = 16};
  ts.image_width = 16 * 8;
  ts.image_height = 16 * 4;
  reslice(ts);
  ASSERT_EQ(ts.tiles.size(), 32UL);

  // A 2x2 house, and a tree whose top corners are holes
  const TileIndex house[] = {0, 1, 8, 9};
  const TileIndex tree[] = {kNoTileIndex, 2, kNoTileIndex, 10, 11, 12};
  const GroupId a = set_group(ts, "house", Extents{2, 2}, house);
  const GroupId b = set_group(ts, "tree", Extents{3, 2}, tree);
  ASSERT_EQ(a, 0);
  ASSERT_EQ(b, 1);
  EXPECT_EQ(find_group(ts, "tree"), b);
  EXPECT_EQ(find_group(ts, "rock"), kNoGroup);
  EXPECT_EQ(ts.group_cells.size(), 4UL + 6UL);
  EXPECT_EQ(ts.groups[b].first, 4U);
  EXPECT_EQ(group_cell(ts, ts.groups[a], 1, 1), 9);
  EXPECT_EQ(group_cell(ts, ts.groups[b], 0, 0), kNoTileIndex);

  // The footprint says which row each tile is on, which is the z-sort baseline: the bottom row
  // meets the ground at its own edge, the row above it sixteen pixels lower down. A hole is not
  // one of the group's tiles, so the tile it would have named keeps whatever it had.
  apply_group_baselines(ts, b);
  EXPECT_EQ(ts.tiles[2].y_sort_offset, 16);  // top row, one row above the base
  EXPECT_EQ(ts.tiles[10].y_sort_offset, 0);  // bottom row
  EXPECT_EQ(ts.tiles[11].y_sort_offset, 0);
  EXPECT_EQ(ts.tiles[12].y_sort_offset, 0);
  EXPECT_EQ(ts.tiles[0].y_sort_offset, 0) << "a tile of another group is untouched";
  apply_group_baselines(ts, a);
  EXPECT_EQ(ts.tiles[0].y_sort_offset, 16);
  EXPECT_EQ(ts.tiles[8].y_sort_offset, 0);
  EXPECT_EQ(group_cell(ts, ts.groups[b], 1, 0), 2);
  EXPECT_EQ(group_cell(ts, ts.groups[b], 2, 1), 12);
  // Outside the footprint is a hole, not a read of the next group's cells
  EXPECT_EQ(group_cell(ts, ts.groups[a], 2, 0), kNoTileIndex);

  // A group is filed under a folder, which is organisation and not identity: find_group still finds
  // it by name, and re-taking it from the palette keeps where it was filed
  ts.groups[a].folder = "nature/huts";
  EXPECT_EQ(find_group(ts, "house"), a);

  // A group of the same name is replaced, and a footprint that grew does not strand its old cells
  const TileIndex bigger[] = {0, 1, 2, 8, 9, 10, 16, 17, 18};
  EXPECT_NE(set_group(ts, "house", Extents{3, 3}, bigger), kNoGroup);
  EXPECT_EQ(ts.groups.size(), 2UL);
  EXPECT_EQ(ts.group_cells.size(), 6UL + 9UL);
  // "tree" kept its cells although "house" moved to the end of the table
  const GroupId moved = find_group(ts, "tree");
  EXPECT_EQ(group_cell(ts, ts.groups[moved], 2, 1), 12);
  EXPECT_EQ(group_cell(ts, ts.groups[find_group(ts, "house")], 2, 2), 18);
  EXPECT_EQ(ts.groups[find_group(ts, "house")].folder, std::string_view{"nature/huts"});
  EXPECT_EQ(validate_groups(ts), 0UL);

  remove_group(ts, find_group(ts, "tree"));
  ASSERT_EQ(ts.groups.size(), 1UL);
  EXPECT_EQ(ts.group_cells.size(), 9UL);
  EXPECT_EQ(ts.groups[0].first, 0U);
  EXPECT_EQ(group_cell(ts, ts.groups[0], 2, 2), 18);
}

TEST_F(LevelModel, TileGroupsAreReFiledByFolder)
{
  // A typed folder is made tidy, since the tree splits it on '/'
  EXPECT_EQ(normalize_folder("/nature//trees/ "), std::string_view{"nature/trees"});
  EXPECT_EQ(normalize_folder(" a / b "), std::string_view{"a/b"});
  EXPECT_EQ(normalize_folder("///"), std::string_view{""});
  EXPECT_TRUE(in_folder("nature/trees", "nature"));
  EXPECT_TRUE(in_folder("nature", "nature"));
  EXPECT_TRUE(in_folder("nature", ""));
  EXPECT_FALSE(in_folder("naturestuff", "nature")) << "a prefix of a segment is not a parent folder";
  EXPECT_FALSE(in_folder("nature", "nature/trees"));

  TileSets tilesets = memory::make_vector<TileSet>(arena);
  tilesets.emplace_back(arena);
  auto& ts = tilesets.back();
  ts.slice = SliceParams{.tile_width = 16, .tile_height = 16};
  ts.image_width = 16 * 4;
  ts.image_height = 16 * 2;
  reslice(ts);
  const TileIndex one[] = {3};
  const GroupId oak = set_group(ts, "oak", Extents{1, 1}, one);
  const GroupId pine = set_group(ts, "pine", Extents{1, 1}, one);
  const GroupId moss = set_group(ts, "moss", Extents{1, 1}, one);
  const GroupId hut = set_group(ts, "hut", Extents{1, 1}, one);
  ASSERT_NE(hut, kNoGroup);

  // Filing a group keeps everything but its folder, so what names it still finds it
  EXPECT_TRUE(file_group(ts, oak, "nature/ trees/"));
  EXPECT_EQ(ts.groups[oak].folder, std::string_view{"nature/trees"});
  EXPECT_EQ(find_group(ts, "oak"), oak);
  EXPECT_FALSE(file_group(ts, 99, "x"));
  file_group(ts, pine, "nature/trees/conifers");
  file_group(ts, moss, "nature");
  file_group(ts, hut, "naturestuff");

  // A folder moves with everything inside it and keeps its own name
  std::size_t moved = 0;
  ASSERT_TRUE(move_group_folder(ts, "nature/trees", "props", &moved).ok);
  EXPECT_EQ(moved, 2U);
  EXPECT_EQ(ts.groups[oak].folder, std::string_view{"props/trees"});
  EXPECT_EQ(ts.groups[pine].folder, std::string_view{"props/trees/conifers"});
  EXPECT_EQ(ts.groups[moss].folder, std::string_view{"nature"}) << "the parent stays where it was";
  EXPECT_EQ(ts.groups[hut].folder, std::string_view{"naturestuff"});
  // ...and to the top level
  ASSERT_TRUE(move_group_folder(ts, "props/trees", "", &moved).ok);
  EXPECT_EQ(ts.groups[oak].folder, std::string_view{"trees"});
  EXPECT_EQ(ts.groups[pine].folder, std::string_view{"trees/conifers"});

  // A folder cannot go inside itself, the top level is not a folder to move, and a move that would
  // overflow a name is refused whole rather than truncating one
  EXPECT_FALSE(move_group_folder(ts, "trees", "trees/conifers").ok);
  EXPECT_FALSE(move_group_folder(ts, "trees", "trees").ok);
  EXPECT_FALSE(move_group_folder(ts, "", "props").ok);
  const std::string_view deep = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";  // 61
  EXPECT_FALSE(move_group_folder(ts, "trees", deep, &moved).ok);
  EXPECT_EQ(moved, 0U);
  EXPECT_EQ(ts.groups[oak].folder, std::string_view{"trees"});
  EXPECT_EQ(ts.groups[pine].folder, std::string_view{"trees/conifers"});
}

TEST_F(LevelModel, TileGroupsAreRefusedAndRepaired)
{
  TileSets tilesets = memory::make_vector<TileSet>(arena);
  tilesets.emplace_back(arena);
  auto& ts = tilesets.back();
  ts.slice = SliceParams{.tile_width = 16, .tile_height = 16};
  ts.image_width = 16 * 4;
  ts.image_height = 16 * 2;
  reslice(ts);
  ASSERT_EQ(ts.tiles.size(), 8UL);

  const TileIndex one[] = {3};
  const TileIndex holes[] = {kNoTileIndex, kNoTileIndex};
  EXPECT_EQ(set_group(ts, "", Extents{1, 1}, one), kNoGroup);
  EXPECT_EQ(set_group(ts, "empty", Extents{0, 2}, one), kNoGroup);
  EXPECT_EQ(set_group(ts, "huge", Extents{kMaxGroupExtent + 1, 1}, one), kNoGroup);
  // A group of nothing but holes would stamp nothing
  EXPECT_EQ(set_group(ts, "holes", Extents{2, 1}, holes), kNoGroup);
  EXPECT_TRUE(ts.groups.empty());

  // A cell naming a tile the tileset does not have is taken as a hole rather than kept
  const TileIndex past[] = {3, 900};
  ASSERT_NE(set_group(ts, "edge", Extents{2, 1}, past), kNoGroup);
  EXPECT_EQ(group_cell(ts, ts.groups[0], 1, 0), kNoTileIndex);

  // Re-slicing to a coarser tile keeps the group's shape and holes the tiles it lost
  ts.slice.tile_width = 32;
  ts.slice.tile_height = 32;
  reslice(ts);
  ASSERT_EQ(ts.tiles.size(), 2UL);
  ASSERT_EQ(ts.groups.size(), 1UL);
  EXPECT_EQ(ts.groups[0].size, (Extents{2, 1}));
  EXPECT_EQ(group_cell(ts, ts.groups[0], 0, 0), kNoTileIndex);

  // Groups whose spans do not pack the cell table cannot say which cells are whose, so they all go
  ts.groups[0].first = 7;
  EXPECT_EQ(validate_groups(ts), 1UL);
  EXPECT_TRUE(ts.groups.empty());
  EXPECT_TRUE(ts.group_cells.empty());
}

TEST_F(LevelModel, StepTerrainReadsEitherBlockShape)
{
  // Three across and six down, as gft's sheets hold them: read across and down
  StepRules rules{arena};
  StepTerrain& stacked = rules.terrains[add_step_terrain(rules, "stacked")];
  Grid<TileRef> tall{arena};
  tall.assign(Extents{3, 6}, kEmptyTile);
  for (int y = 0; y < 6; ++y)
  {
    for (int x = 0; x < 3; ++x)
    {
      tall.at(x, y) = TileRef{0, static_cast<TileIndex>(y * 3 + x)};
    }
  }
  EXPECT_EQ(learn_step_layout(stacked, tall), kStepTypeCount);
  for (std::size_t i = 0; i < kStepTypeCount; ++i)
  {
    EXPECT_EQ(stacked.tiles[i], (TileRef{0, static_cast<TileIndex>(i)})) << "type " << i;
  }

  // Six across and three down: the step-ups in the left 3x3, the step-downs in the right one
  StepTerrain& side = rules.terrains[add_step_terrain(rules, "side")];
  Grid<TileRef> wide{arena};
  wide.assign(Extents{6, 3}, kEmptyTile);
  for (int y = 0; y < 3; ++y)
  {
    for (int x = 0; x < 6; ++x)
    {
      // Left block holds the outward rows (0, 2, 4), right block the inward ones (1, 3, 5)
      const int half = (x < 3) ? 0 : 1;
      wide.at(x, y) = TileRef{0, static_cast<TileIndex>((y * 2 + half) * 3 + (x - half * 3))};
    }
  }
  EXPECT_EQ(learn_step_layout(side, wide), kStepTypeCount);
  // Both layouts name the same tile for every type
  for (std::size_t i = 0; i < kStepTypeCount; ++i)
  {
    EXPECT_EQ(side.tiles[i], stacked.tiles[i]) << "type " << i;
  }
  // The left block is the outward nine-slice, read as one
  EXPECT_EQ(side.tiles[static_cast<std::size_t>(StepType::kOutwardTop)], (TileRef{0, 1}));
  EXPECT_EQ(side.tiles[static_cast<std::size_t>(StepType::kFlat)], (TileRef{0, 7}));
  EXPECT_EQ(side.tiles[static_cast<std::size_t>(StepType::kInwardBottomRight)], (TileRef{0, 3}));

  // Any other shape is refused and leaves the terrain alone
  StepTerrain& untouched = rules.terrains[add_step_terrain(rules, "untouched")];
  Grid<TileRef> square{arena};
  square.assign(Extents{4, 4}, TileRef{0, 1});
  EXPECT_EQ(learn_step_layout(untouched, square), 0UL);
  EXPECT_TRUE(untouched.tiles[0].empty());
}

TEST_F(LevelModel, StepTerrainReadsEveryArrangement)
{
  // A block is built from what each cell should mean -- which nine-slice, which row and column of it
  // -- and every arrangement must read the type that names
  struct Case
  {
    StepArrangement arrangement;
    const char* what;
  };
  const Case cases[] = {
    {{StepLayout::kStacked, StepOrder::kUpsFirst}, "alternating rows, step-ups first (gft)"},
    {{StepLayout::kStacked, StepOrder::kDownsFirst}, "alternating rows, step-downs first"},
    {{StepLayout::kSideBySide, StepOrder::kUpsFirst}, "step-ups left"},
    {{StepLayout::kSideBySide, StepOrder::kDownsFirst}, "step-ups right"},
    {{StepLayout::kOverUnder, StepOrder::kUpsFirst}, "step-ups above"},
    {{StepLayout::kOverUnder, StepOrder::kDownsFirst}, "step-ups beneath"},
  };
  StepRules rules{arena};
  for (const Case& c : cases)
  {
    const int w = step_block_width(c.arrangement.layout);
    const int h = step_block_height(c.arrangement.layout);
    Grid<TileRef> block{arena};
    block.assign(Extents{w, h}, kEmptyTile);
    const bool ups_first = c.arrangement.order == StepOrder::kUpsFirst;
    for (int y = 0; y < h; ++y)
    {
      for (int x = 0; x < w; ++x)
      {
        int first = 0;
        int row = y;
        int column = x;
        if (c.arrangement.layout == StepLayout::kStacked)
        {
          first = y % 2;
          row = y / 2;
        }
        else if (c.arrangement.layout == StepLayout::kSideBySide)
        {
          first = x / 3;
          column = x % 3;
        }
        else
        {
          first = y / 3;
          row = y % 3;
        }
        // 0 is the nine-slice that comes first; outward (step-up) rows are 0, 2, 4 of the types
        const int inward = ups_first ? first : 1 - first;
        block.at(x, y) = TileRef{0, static_cast<TileIndex>((row * 2 + inward) * 3 + column)};
      }
    }
    StepTerrain& terrain = rules.terrains[add_step_terrain(rules, c.what)];
    ASSERT_EQ(learn_step_layout(terrain, block, c.arrangement), kStepTypeCount) << c.what;
    for (std::size_t i = 0; i < kStepTypeCount; ++i)
    {
      EXPECT_EQ(terrain.tiles[i], (TileRef{0, static_cast<TileIndex>(i)})) << c.what << ", type " << i;
    }
  }

  // Spot checks against the tileset as a person would see it: the flat middle of the step-ups is
  // the centre of whichever nine-slice they are in
  Grid<TileRef> wide{arena};
  wide.assign(Extents{6, 3}, kEmptyTile);
  for (int y = 0; y < 3; ++y)
  {
    for (int x = 0; x < 6; ++x)
    {
      wide.at(x, y) = TileRef{0, static_cast<TileIndex>(y * 6 + x)};
    }
  }
  StepTerrain& right = rules.terrains[add_step_terrain(rules, "ups right")];
  learn_step_layout(right, wide, {StepLayout::kSideBySide, StepOrder::kDownsFirst});
  EXPECT_EQ(right.tiles[static_cast<std::size_t>(StepType::kFlat)], (TileRef{0, 10}));
  EXPECT_EQ(right.tiles[static_cast<std::size_t>(StepType::kNone)], (TileRef{0, 7}));
  EXPECT_EQ(right.tiles[static_cast<std::size_t>(StepType::kOutwardTopRight)], (TileRef{0, 3}));

  Grid<TileRef> tall{arena};
  tall.assign(Extents{3, 6}, kEmptyTile);
  for (int y = 0; y < 6; ++y)
  {
    for (int x = 0; x < 3; ++x)
    {
      tall.at(x, y) = TileRef{0, static_cast<TileIndex>(y * 3 + x)};
    }
  }
  StepTerrain& beneath = rules.terrains[add_step_terrain(rules, "ups beneath")];
  learn_step_layout(beneath, tall, {StepLayout::kOverUnder, StepOrder::kDownsFirst});
  EXPECT_EQ(beneath.tiles[static_cast<std::size_t>(StepType::kFlat)], (TileRef{0, 13}));
  EXPECT_EQ(beneath.tiles[static_cast<std::size_t>(StepType::kNone)], (TileRef{0, 4}));
  StepTerrain& above = rules.terrains[add_step_terrain(rules, "ups above")];
  learn_step_layout(above, tall, {StepLayout::kOverUnder, StepOrder::kUpsFirst});
  EXPECT_EQ(above.tiles[static_cast<std::size_t>(StepType::kFlat)], (TileRef{0, 4}));
  EXPECT_EQ(above.tiles[static_cast<std::size_t>(StepType::kInwardTopLeft)], (TileRef{0, 17}));

  // A block whose size is not the arrangement's is refused and leaves the terrain alone
  StepTerrain& untouched = rules.terrains[add_step_terrain(rules, "untouched")];
  EXPECT_EQ(learn_step_layout(untouched, wide, {StepLayout::kOverUnder, StepOrder::kUpsFirst}), 0UL);
  EXPECT_EQ(learn_step_layout(untouched, tall, {StepLayout::kSideBySide, StepOrder::kUpsFirst}), 0UL);
  EXPECT_TRUE(untouched.tiles[0].empty());
}

TEST_F(LevelModel, BatchTileEditWritesOnlyTheFieldsItIsGiven)
{
  Level level{arena};
  create_default(level, Settings{.extents = {4, 4}});
  TileSets tilesets = memory::make_vector<TileSet>(arena);
  tilesets.emplace_back(arena);
  auto& ts = tilesets.back();
  ts.image_width = 4 * 16;
  ts.image_height = 16;
  reslice(ts);
  ASSERT_EQ(ts.tiles.size(), 4UL);
  constexpr SemanticId grass = 1;
  constexpr MaterialId dirt = 2;
  ts.tiles[0].material = dirt;
  ts.tiles[0].hidden = true;
  ts.tiles[0].scatter_weight = 3.0F;
  set_property(ts, 0, "sound", "step");

  // Two of the four tiles, plus an index past the end, which is skipped
  const TileIndex tiles[] = {0, 2, 9};
  const TileEdit edit{
    .set_semantic = true,
    .semantic = grass,
    .set_collision = true,
    .collision = collision::kSolid,
    .set_property = true,
    .property_key = "sound",
    .property_value = "grass"};
  EXPECT_EQ(apply_edit(ts, edit, tiles, 3), 2UL);
  EXPECT_EQ(ts.tiles[0].semantic, grass);
  EXPECT_EQ(ts.tiles[2].semantic, grass);
  EXPECT_EQ(ts.tiles[1].semantic, kNoSemantic);
  EXPECT_EQ(ts.tiles[0].collision, collision::kSolid);
  // Fields the edit does not carry are left alone
  EXPECT_EQ(ts.tiles[0].material, dirt);
  EXPECT_TRUE(ts.tiles[0].hidden);
  EXPECT_FALSE(ts.tiles[2].hidden);
  EXPECT_FLOAT_EQ(ts.tiles[0].scatter_weight, 3.0F);
  EXPECT_FLOAT_EQ(ts.tiles[2].scatter_weight, 1.0F);
  ASSERT_NE(find_property(ts, 0, "sound"), nullptr);
  EXPECT_EQ(*find_property(ts, 0, "sound"), std::string_view{"grass"});
  ASSERT_NE(find_property(ts, 2, "sound"), nullptr);
  EXPECT_EQ(ts.properties.size(), 2UL);

  // Removing by key, and an edit that writes nothing
  // The scatter weight is written only when the edit carries it
  const TileEdit reweigh{.set_scatter_weight = true, .scatter_weight = 0.25F};
  EXPECT_EQ(apply_edit(ts, reweigh, tiles, 3), 2UL);
  EXPECT_FLOAT_EQ(ts.tiles[0].scatter_weight, 0.25F);
  EXPECT_FLOAT_EQ(ts.tiles[2].scatter_weight, 0.25F);
  EXPECT_FLOAT_EQ(ts.tiles[1].scatter_weight, 1.0F);

  // Marking a whole row of an object as flat ground, which is what this one is for
  const TileEdit underfoot{.set_beneath = true, .beneath = true};
  EXPECT_EQ(apply_edit(ts, underfoot, tiles, 3), 2UL);
  EXPECT_TRUE(ts.tiles[0].beneath);
  EXPECT_TRUE(ts.tiles[2].beneath);
  EXPECT_FALSE(ts.tiles[1].beneath) << "a tile the edit does not name";
  EXPECT_EQ(apply_edit(ts, reweigh, tiles, 3), 2UL);
  EXPECT_TRUE(ts.tiles[0].beneath) << "an edit that does not carry it leaves it alone";

  // Pointing a row of tiles at the ground cut out of them. The index is the same for all three
  // only because this is a batch edit; the split tool gives each tile its own
  const TileEdit grounded{.set_beneath_tile = true, .beneath_tile = 5};
  EXPECT_EQ(apply_edit(ts, grounded, tiles, 3), 2UL);
  EXPECT_EQ(ts.tiles[0].beneath_tile, 5);
  EXPECT_EQ(ts.tiles[2].beneath_tile, 5);
  EXPECT_EQ(ts.tiles[1].beneath_tile, kNoTileIndex) << "a tile the edit does not name";
  EXPECT_EQ(apply_edit(ts, reweigh, tiles, 3), 2UL);
  EXPECT_EQ(ts.tiles[0].beneath_tile, 5) << "an edit that does not carry it leaves it alone";

  // One mask for the snow on a row of like tiles
  const TileEdit masked{.set_accumulation_mask = true, .accumulation_mask = 4};
  EXPECT_EQ(apply_edit(ts, masked, tiles, 3), 2UL);
  EXPECT_EQ(ts.tiles[2].accumulation_mask, 4);
  EXPECT_EQ(ts.tiles[1].accumulation_mask, kNoTileIndex) << "a tile the edit does not name";
  EXPECT_EQ(apply_edit(ts, reweigh, tiles, 3), 2UL);
  EXPECT_EQ(ts.tiles[0].accumulation_mask, 4) << "an edit that does not carry it leaves it alone";

  const TileEdit remove{.clear_property = true, .property_key = "sound"};
  EXPECT_EQ(apply_edit(ts, remove, tiles, 3), 2UL);
  EXPECT_TRUE(ts.properties.empty());
  EXPECT_EQ(apply_edit(ts, TileEdit{}, tiles, 3), 2UL);
  EXPECT_EQ(ts.tiles[0].semantic, grass);
}

TEST_F(LevelModel, DeriveCollisionAndMaterialsFromTiles)
{
  Level level{arena};
  create_default(level, Settings{.extents = {3, 1}});
  TileSets tilesets = memory::make_vector<TileSet>(arena);
  tilesets.emplace_back(arena);
  constexpr TileSetId id = 0;
  auto& ts = tilesets.back();
  ts.image_width = 32;
  ts.image_height = 16;
  reslice(ts);
  ts.tiles[1].collision = collision::kSolid;
  ts.tiles[1].material = 1;
  auto& ground = plane<TileGrid>(level.layers[1]);
  ground.at(0, 0) = TileRef{id, 0};
  ground.at(1, 0) = TileRef{id, 1};
  const auto col = find_layer(level, LayerKind::kCollision);
  EXPECT_EQ(derive_collision(tilesets, level, col, "default", CollisionDerive::kReplace, arena), 1UL);
  const auto& mask = plane<MaskGrid>(level.layers[col]);
  EXPECT_EQ(mask.at(0, 0), collision::kNone);
  EXPECT_EQ(mask.at(1, 0), collision::kSolid);
  // Re-running changes nothing, so the count tells a real refresh from one that had nothing to do
  EXPECT_EQ(derive_collision(tilesets, level, col, "default", CollisionDerive::kReplace, arena), 0UL);

  const auto mat = add_layer(level, LayerKind::kMaterial, "materials");
  derive_materials(tilesets, level, mat, "default");
  EXPECT_EQ(plane<IdGrid>(level.layers[mat]).at(1, 0), ts.tiles[1].material);
}

TEST_F(LevelModel, DeriveCollisionReplacesOrOnlyAdds)
{
  Level level{arena};
  create_default(level, Settings{.extents = {3, 1}});
  TileSets tilesets = memory::make_vector<TileSet>(arena);
  tilesets.emplace_back(arena);
  constexpr TileSetId id = 0;
  auto& ts = tilesets.back();
  ts.image_width = 32;
  ts.image_height = 16;
  reslice(ts);
  ts.tiles[1].collision = collision::kSolid;
  plane<TileGrid>(level.layers[1]).at(1, 0) = TileRef{id, 1};

  // A wall of the level's own, which no tile accounts for: the water-shedding pass writes these, and
  // so does painting the mask by hand
  const auto col = find_layer(level, LayerKind::kCollision);
  auto& mask = plane<MaskGrid>(level.layers[col]);
  mask.at(2, 0) = collision::kSolid;

  // Adding sets the tile's cell and leaves the hand-painted one alone
  EXPECT_EQ(derive_collision(tilesets, level, col, "default", CollisionDerive::kAdd, arena), 1UL);
  EXPECT_EQ(mask.at(1, 0), collision::kSolid);
  EXPECT_EQ(mask.at(2, 0), collision::kSolid);
  EXPECT_EQ(derive_collision(tilesets, level, col, "default", CollisionDerive::kAdd, arena), 0UL);

  // Adding never takes a bit away, so the wall survives its tile going
  plane<TileGrid>(level.layers[1]).at(1, 0) = kEmptyTile;
  EXPECT_EQ(derive_collision(tilesets, level, col, "default", CollisionDerive::kAdd, arena), 0UL);
  EXPECT_EQ(mask.at(1, 0), collision::kSolid);

  // Replacing says exactly what the tiles say, so both of them go
  EXPECT_EQ(derive_collision(tilesets, level, col, "default", CollisionDerive::kReplace, arena), 2UL);
  EXPECT_EQ(mask.at(1, 0), collision::kNone);
  EXPECT_EQ(mask.at(2, 0), collision::kNone);

  // A hidden tile layer counts for neither mode
  plane<TileGrid>(level.layers[1]).at(1, 0) = TileRef{id, 1};
  level.layers[1].visible = false;
  EXPECT_EQ(derive_collision(tilesets, level, col, "default", CollisionDerive::kAdd, arena), 0UL);
  EXPECT_EQ(mask.at(1, 0), collision::kNone);
}

TEST_F(LevelModel, AddGroundLayerTakesTheGroundPartsOfOneLayer)
{
  Level level{arena};
  create_default(level, Settings{.extents = {4, 1}});
  TileSets tilesets = memory::make_vector<TileSet>(arena);
  for (int i = 0; i < 2; ++i)
  {
    tilesets.emplace_back(arena);
    tilesets.back().image_width = 16 * 4;
    tilesets.back().image_height = 16;
    reslice(tilesets.back());
  }
  tilesets[1].tiles[0].beneath_tile = 3;

  constexpr std::size_t kSource = 1;
  const std::size_t layers = level.layers.size();
  plane<TileGrid>(level.layers[kSource]).at(0, 0) = TileRef{0, 0};
  EXPECT_EQ(add_ground_layer(tilesets, level, kSource), 0UL) << "the other tileset's tile 0 is the split one";
  EXPECT_EQ(level.layers.size(), layers) << "nothing split, so no layer";

  plane<TileGrid>(level.layers[kSource]).at(1, 0) = TileRef{1, 0};
  plane<TileGrid>(level.layers[kSource]).at(2, 0) = TileRef{1, 1};
  // On another layer, so not this one's to take
  plane<TileGrid>(level.layers[kSource + 1]).at(3, 0) = TileRef{1, 0};
  level.layers[kSource].name = "trees";
  level.layers[kSource].opacity = 0.5F;
  level.layers[kSource].z_sorted = true;
  EXPECT_EQ(add_ground_layer(tilesets, level, kSource), 1UL);

  ASSERT_EQ(level.layers.size(), layers + 1);
  const Layer& ground = level.layers[kSource];
  EXPECT_EQ(ground.name.view(), "trees ground");
  EXPECT_EQ(ground.opacity, 0.5F);
  EXPECT_FALSE(ground.z_sorted) << "ground is never drawn among the objects";
  const auto& cells = plane<TileGrid>(ground);
  EXPECT_TRUE(cells.at(0, 0).empty());
  EXPECT_EQ(cells.at(1, 0), (TileRef{1, 3}));
  EXPECT_TRUE(cells.at(2, 0).empty()) << "a tile with nothing split out of it";
  EXPECT_TRUE(cells.at(3, 0).empty());

  // The source is one above it, as it was
  EXPECT_EQ(level.layers[kSource + 1].name.view(), "trees");
  EXPECT_TRUE(level.layers[kSource + 1].z_sorted);
  EXPECT_EQ(plane<TileGrid>(level.layers[kSource + 1]).at(1, 0), (TileRef{1, 0}));

  // A name with no room for the suffix is cut to make some
  const std::string longest(Name::kMaxLength, 'x');
  level.layers[kSource + 1].name = Name{longest};
  EXPECT_EQ(add_ground_layer(tilesets, level, kSource + 1), 1UL);
  const Name cut = level.layers[kSource + 1].name;
  EXPECT_EQ(cut.size(), Name::kMaxLength);
  EXPECT_TRUE(cut.view().ends_with(" ground"));
}

namespace
{

constexpr std::size_t kSquashGround = 1;
constexpr std::size_t kSquashDetail = 2;

/**
 * @brief Three tile layers stacked over six cells ("ground", "detail", "top"); returns the top one
 *
 * The tiles are 0 solid, 1 half there, 2 a little of it, 3 all but transparent. By cell, bottom to top:
 * solid alone; solid, half, little; solid under bare; two bare ones; nothing; little under solid.
 */
std::size_t make_squash_stack(Level& level)
{
  create_default(level, Settings{.extents = {6, 1}});
  const std::size_t top = add_layer(level, LayerKind::kTiles, "top");
  constexpr int kTiles[3][6] = {{0, 0, 0, 3, -1, 2}, {-1, 1, -1, 3, -1, -1}, {-1, 2, 3, -1, -1, 0}};
  const std::size_t at[] = {kSquashGround, kSquashDetail, top};
  for (std::size_t n = 0; n < 3; ++n)
  {
    for (int x = 0; x < 6; ++x)
    {
      if (kTiles[n][x] >= 0)
      {
        // The detail layer's come from a second tileset, so which layer a tile is from can be told
        const auto tileset = static_cast<TileSetId>(at[n] == kSquashDetail ? 1 : 0);
        plane<TileGrid>(level.layers[at[n]]).at(x, 0) = TileRef{tileset, static_cast<TileIndex>(kTiles[n][x])};
      }
    }
  }
  return top;
}

TileCoverage make_squash_coverage(memory::Arena& arena)
{
  auto coverage = memory::make_vector<memory::Vector<std::uint8_t>>(arena);
  coverage.reserve(2);
  for (int i = 0; i < 2; ++i)
  {
    coverage.push_back(memory::make_vector<std::uint8_t>(arena, 4, 255));
    coverage.back()[1] = 128;
    coverage.back()[2] = 40;
    coverage.back()[3] = 2;
  }
  return coverage;
}

/// A layer's cells as tileset * 10 + tile, -1 where there is none
std::vector<int> tile_codes(const Layer& layer)
{
  std::vector<int> out;
  for (const TileRef t : plane<TileGrid>(layer).values)
  {
    out.push_back(t.empty() ? -1 : t.tileset * 10 + static_cast<int>(t.tile));
  }
  return out;
}

}  // namespace

TEST_F(LevelModel, SquashKeepsTheTileThePickNames)
{
  memory::Arena scratch;
  memory::push(arena, scratch, 1 << 16, "scratch");
  const TileCoverage coverage = make_squash_coverage(arena);
  const std::pair<SquashPick, std::vector<int>> cases[] = {
    {SquashPick::kTopVisible, {0, 2, 0, 13, -1, 0}},
    {SquashPick::kTop, {0, 2, 3, 13, -1, 0}},
    {SquashPick::kMostOpaque, {0, 0, 0, 13, -1, 0}},
    {SquashPick::kBottomVisible, {0, 0, 0, 3, -1, 2}},
  };
  for (const auto& [pick, expected] : cases)
  {
    SCOPED_TRACE(enum_name(pick));
    Level level{arena};
    const std::size_t top = make_squash_stack(level);
    const std::size_t before = level.layers.size();
    // Listed the wrong way round: the order is the level's
    const std::size_t layers[] = {top, kSquashDetail, kSquashGround};
    const SquashResult plan = plan_squash(level, layers, 3, pick, coverage, scratch);
    EXPECT_EQ(level.layers.size(), before) << "a plan changes nothing";
    const SquashResult result = squash_layers(level, layers, 3, pick, coverage, false, scratch);

    EXPECT_EQ(result.layers, 3UL);
    EXPECT_EQ(result.cells, 5UL);
    EXPECT_EQ(result.dropped, 5UL);
    EXPECT_EQ(plan.cells, result.cells);
    EXPECT_EQ(plan.dropped, result.dropped);
    EXPECT_EQ(plan.see_through, result.see_through);
    ASSERT_EQ(level.layers.size(), before - 2);
    ASSERT_EQ(result.layer, kSquashGround) << "the lowest one's place";
    EXPECT_EQ(tile_codes(level.layers[result.layer]), expected);
    EXPECT_EQ(level.layers[result.layer].name.view(), "ground squashed");
    EXPECT_EQ(level.layers[result.layer + 1].kind, LayerKind::kCollision) << "other kinds are left alone";
    EXPECT_EQ(scratch.utilized, 0UL);
  }
}

TEST_F(LevelModel, SquashCountsTheCellsThatMayLookDifferent)
{
  memory::Arena scratch;
  memory::push(arena, scratch, 1 << 16, "scratch");
  const TileCoverage coverage = make_squash_coverage(arena);
  Level level{arena};
  const std::size_t layers[] = {kSquashGround, kSquashDetail, make_squash_stack(level)};
  // The little one over the rest of cell 1, and the bare ones of cell 3
  EXPECT_EQ(plan_squash(level, layers, 3, SquashPick::kTopVisible, coverage, scratch).see_through, 2UL);
  EXPECT_EQ(plan_squash(level, layers, 3, SquashPick::kMostOpaque, coverage, scratch).see_through, 1UL);
}

TEST_F(LevelModel, SquashLeavesTheLayersItDoesNotReadAlone)
{
  memory::Arena scratch;
  memory::push(arena, scratch, 1 << 16, "scratch");
  const TileCoverage coverage = make_squash_coverage(arena);
  {
    Level level{arena};
    const std::size_t top = make_squash_stack(level);
    level.layers[top].visible = false;
    const std::vector<int> hidden = tile_codes(level.layers[top]);
    const std::size_t layers[] = {kSquashGround, kSquashDetail, top};
    const SquashResult result = squash_layers(level, layers, 3, SquashPick::kTopVisible, coverage, false, scratch);
    EXPECT_EQ(result.layers, 2UL);
    EXPECT_EQ(tile_codes(level.layers[result.layer]), (std::vector<int>{0, 11, 0, 13, -1, 2}));
    EXPECT_EQ(level.layers.back().name.view(), "top");
    EXPECT_EQ(tile_codes(level.layers.back()), hidden);
  }
  {
    // The top-most pick does read it
    Level level{arena};
    const std::size_t top = make_squash_stack(level);
    level.layers[top].visible = false;
    const std::size_t layers[] = {kSquashGround, kSquashDetail, top};
    const SquashResult result = squash_layers(level, layers, 3, SquashPick::kTop, coverage, false, scratch);
    EXPECT_EQ(result.layers, 3UL);
    EXPECT_EQ(tile_codes(level.layers[result.layer]), (std::vector<int>{0, 2, 3, 13, -1, 0}));
    EXPECT_TRUE(level.layers[result.layer].visible);
  }
  {
    // One layer left to read, or one of another kind, is nothing to squash
    Level level{arena};
    make_squash_stack(level);
    level.layers[kSquashDetail].opacity = 0.0F;
    const std::size_t before = level.layers.size();
    const std::size_t layers[] = {0, kSquashGround, kSquashDetail};
    EXPECT_EQ(squash_layers(level, layers, 3, SquashPick::kTopVisible, coverage, false, scratch).layers, 1UL);
    EXPECT_EQ(level.layers.size(), before);
    EXPECT_EQ(level.layers[kSquashGround].name.view(), "ground");
  }
}

TEST_F(LevelModel, SquashCanKeepTheLayersItReadHidden)
{
  memory::Arena scratch;
  memory::push(arena, scratch, 1 << 16, "scratch");
  const TileCoverage coverage = make_squash_coverage(arena);
  Level level{arena};
  const std::size_t top = make_squash_stack(level);
  level.layers[kSquashDetail].z_sorted = true;
  level.layers[kSquashDetail].opacity = 0.5F;
  level.layers[kSquashDetail].animation_fps = 2.0F;
  const std::vector<int> detail = tile_codes(level.layers[kSquashDetail]);
  const std::vector<int> over = tile_codes(level.layers[top]);
  const std::size_t before = level.layers.size();

  const std::size_t layers[] = {kSquashDetail, top};
  const SquashResult result = squash_layers(level, layers, 2, SquashPick::kTopVisible, coverage, true, scratch);
  ASSERT_EQ(level.layers.size(), before + 1);
  ASSERT_EQ(result.layer, kSquashDetail + 1);
  const Layer& squashed = level.layers[result.layer];
  EXPECT_EQ(tile_codes(squashed), (std::vector<int>{-1, 2, 3, 13, -1, 0}));
  EXPECT_EQ(squashed.name.view(), "detail squashed");
  EXPECT_TRUE(squashed.visible);
  EXPECT_TRUE(squashed.z_sorted);
  EXPECT_EQ(squashed.opacity, 0.5F);
  EXPECT_EQ(squashed.animation_fps, 2.0F);

  EXPECT_FALSE(level.layers[kSquashDetail].visible);
  EXPECT_FALSE(level.layers[top + 1].visible);
  EXPECT_EQ(tile_codes(level.layers[kSquashDetail]), detail);
  EXPECT_EQ(tile_codes(level.layers[top + 1]), over);
  EXPECT_TRUE(level.layers[kSquashGround].visible) << "not one of those squashed";
}

TEST_F(LevelModel, SquashedNamesFitAndDoNotPileUp)
{
  memory::Arena scratch;
  memory::push(arena, scratch, 1 << 16, "scratch");
  const TileCoverage coverage = make_squash_coverage(arena);
  Level level{arena};
  const std::size_t top = make_squash_stack(level);
  const std::string longest(Name::kMaxLength, 'x');
  level.layers[kSquashGround].name = Name{longest};
  const std::size_t first[] = {kSquashGround, kSquashDetail};
  squash_layers(level, first, 2, SquashPick::kTopVisible, coverage, false, scratch);
  const Name cut = level.layers[kSquashGround].name;
  EXPECT_EQ(cut.size(), Name::kMaxLength);
  EXPECT_TRUE(cut.view().ends_with(" squashed"));
  const std::size_t second[] = {kSquashGround, top - 1};
  EXPECT_EQ(squash_layers(level, second, 2, SquashPick::kTopVisible, coverage, false, scratch).layers, 2UL);
  EXPECT_EQ(level.layers[kSquashGround].name, cut);
}

TEST_F(LevelModel, DeriveSemanticsSquashesTheChosenTileLayersTopFirst)
{
  constexpr SemanticId kGrass = 1;
  constexpr SemanticId kPath = 2;
  constexpr SemanticId kRock = 3;

  Level level{arena};
  create_default(level, Settings{.extents = {4, 1}});
  TileSets tilesets = memory::make_vector<TileSet>(arena);
  tilesets.emplace_back(arena);
  constexpr TileSetId id = 0;
  auto& ts = tilesets.back();
  ts.image_width = 16 * 4;
  ts.image_height = 16;
  reslice(ts);
  ASSERT_EQ(ts.tiles.size(), 4UL);
  // Tile 0 has no semantic type at all, so it never has a say
  ts.tiles[1].semantic = kGrass;
  ts.tiles[2].semantic = kPath;
  ts.tiles[3].semantic = kRock;

  // Layer 1 is the default ground layer; two more go above it. Every plane is taken after the last
  // add_layer, since adding one may move the layer vector
  const auto middle = add_layer(level, LayerKind::kTiles, "middle");
  const auto top = add_layer(level, LayerKind::kTiles, "top");
  const auto semantic = add_layer(level, LayerKind::kSemantic, "semantics");
  auto& ground = plane<TileGrid>(level.layers[1]);
  auto& middle_tiles = plane<TileGrid>(level.layers[middle]);
  auto& top_tiles = plane<TileGrid>(level.layers[top]);

  // Cell 0: grass only. Cell 1: grass with a path over it. Cell 2: grass, a path, and rock on top.
  // Cell 3: grass under a tile that has no semantic type of its own
  ground.at(0, 0) = TileRef{id, 1};
  ground.at(1, 0) = TileRef{id, 1};
  ground.at(2, 0) = TileRef{id, 1};
  ground.at(3, 0) = TileRef{id, 1};
  middle_tiles.at(1, 0) = TileRef{id, 2};
  middle_tiles.at(2, 0) = TileRef{id, 2};
  top_tiles.at(2, 0) = TileRef{id, 3};
  top_tiles.at(3, 0) = TileRef{id, 0};

  // All three layers, listed bottom-up
  const std::size_t all[] = {1, middle, top};
  std::size_t changed = derive_semantics(tilesets, level, semantic, all, 3, "default", false, arena);
  const auto& ids = plane<IdGrid>(level.layers[semantic]);
  EXPECT_EQ(changed, 4UL);
  EXPECT_EQ(ids.at(0, 0), kGrass);
  EXPECT_EQ(ids.at(1, 0), kPath);
  EXPECT_EQ(ids.at(2, 0), kRock);
  // A tile with no semantic type does not mask the one below it
  EXPECT_EQ(ids.at(3, 0), kGrass);

  // Precedence is the level's order, not the order the layers are listed in
  const std::size_t reversed[] = {top, middle, 1};
  EXPECT_EQ(derive_semantics(tilesets, level, semantic, reversed, 3, "default", false, arena), 0UL);
  EXPECT_EQ(ids.at(2, 0), kRock);

  // Only the bottom layer: the path and the rock stop counting
  const std::size_t bottom[] = {1};
  changed = derive_semantics(tilesets, level, semantic, bottom, 1, "default", false, arena);
  EXPECT_EQ(changed, 2UL);
  for (int x = 0; x < 4; ++x)
  {
    EXPECT_EQ(ids.at(x, 0), kGrass) << x;
  }

  // Running it twice over changes nothing
  EXPECT_EQ(derive_semantics(tilesets, level, semantic, bottom, 1, "default", false, arena), 0UL);
}

TEST_F(LevelModel, DeriveSemanticsClearsOrKeepsWhatTheTilesDoNotAccountFor)
{
  constexpr SemanticId kGrass = 1;
  constexpr SemanticId kPainted = 2;

  Level level{arena};
  create_default(level, Settings{.extents = {3, 1}});
  TileSets tilesets = memory::make_vector<TileSet>(arena);
  tilesets.emplace_back(arena);
  auto& ts = tilesets.back();
  ts.image_width = 32;
  ts.image_height = 16;
  reslice(ts);
  ts.tiles[1].semantic = kGrass;
  const auto semantic = add_layer(level, LayerKind::kSemantic, "semantics");
  plane<TileGrid>(level.layers[1]).at(0, 0) = TileRef{0, 1};
  auto& ids = plane<IdGrid>(level.layers[semantic]);
  // Cells 1 and 2 were painted by hand; no tile accounts for them
  ids.at(1, 0) = kPainted;
  ids.at(2, 0) = kPainted;

  const std::size_t layers[] = {1};
  EXPECT_EQ(derive_semantics(tilesets, level, semantic, layers, 1, "default", true, arena), 1UL);
  EXPECT_EQ(ids.at(0, 0), kGrass);
  EXPECT_EQ(ids.at(1, 0), kPainted);
  EXPECT_EQ(ids.at(2, 0), kPainted);

  // Without keep_unmatched the layer says exactly what the tiles say
  EXPECT_EQ(derive_semantics(tilesets, level, semantic, layers, 1, "default", false, arena), 2UL);
  EXPECT_EQ(ids.at(0, 0), kGrass);
  EXPECT_EQ(ids.at(1, 0), kNoSemantic);
  EXPECT_EQ(ids.at(2, 0), kNoSemantic);

  // No layers named at all: every cell is unmatched, so the layer is cleared entire or left alone
  ids.at(1, 0) = kPainted;
  EXPECT_EQ(derive_semantics(tilesets, level, semantic, nullptr, 0, "default", true, arena), 0UL);
  EXPECT_EQ(ids.at(1, 0), kPainted);
  EXPECT_EQ(derive_semantics(tilesets, level, semantic, nullptr, 0, "default", false, arena), 2UL);
  EXPECT_EQ(ids.at(0, 0), kNoSemantic);
  EXPECT_EQ(ids.at(1, 0), kNoSemantic);
}

TEST_F(LevelModel, DeriveSemanticsReadsTheTileAsDrawnInTheSeason)
{
  constexpr SemanticId kGrass = 1;
  constexpr SemanticId kSnow = 2;

  Level level{arena};
  create_default(level, Settings{.extents = {1, 1}});
  TileSets tilesets = memory::make_vector<TileSet>(arena);
  tilesets.emplace_back(arena);
  auto& ts = tilesets.back();
  ts.image_width = 32;
  ts.image_height = 16;
  reslice(ts);
  ts.tiles[0].semantic = kGrass;
  ts.tiles[1].semantic = kSnow;
  set_seasonal_variant(ts, SeasonalVariant{.tile = 0, .season = "winter", .alternate = 1});
  const auto semantic = add_layer(level, LayerKind::kSemantic, "semantics");
  plane<TileGrid>(level.layers[1]).at(0, 0) = TileRef{0, 0};
  const auto& ids = plane<IdGrid>(level.layers[semantic]);
  const std::size_t layers[] = {1};

  derive_semantics(tilesets, level, semantic, layers, 1, "summer", false, arena);
  EXPECT_EQ(ids.at(0, 0), kGrass);
  derive_semantics(tilesets, level, semantic, layers, 1, "winter", false, arena);
  EXPECT_EQ(ids.at(0, 0), kSnow);
}

TEST_F(LevelModel, ClearingTilesetReferencesEmptiesAndRenumbersCells)
{
  Level level{arena};
  create_default(level, Settings{.extents = {2, 1}});
  auto& ground = plane<TileGrid>(level.layers[1]);
  ground.at(0, 0) = TileRef{0, 3};
  ground.at(1, 0) = TileRef{1, 4};
  clear_tileset_refs(level, 0);
  EXPECT_TRUE(ground.at(0, 0).empty());
  EXPECT_EQ(ground.at(1, 0), (TileRef{0, 4}));
}

TEST_F(LevelModel, PortalsAndPathGraphs)
{
  Level level{arena};
  create_default(level, Settings{.extents = {32, 32}});
  const Entity door = create_portal(level.registry, "door", {2, 3}, {1, 2}, Portal{.target_level = "cave.json"});
  EXPECT_EQ(find_portal(level.registry, "door"), door);
  EXPECT_EQ(pick(level.registry, Position{2.5F, 4.0F}, 0.5F), door);

  const GraphId road = add_graph(level, "road", GraphKind::kRoad);
  const Entity a = create_path_node(level.registry, road, {0, 0});
  const Entity b = create_path_node(level.registry, road, {10, 0});
  const Entity c = create_path_node(level.registry, road, {10, 10});
  const Entity d = create_path_node(level.registry, road, {0, 10});
  create_path_edge(level.registry, a, b);
  create_path_edge(level.registry, b, c);
  create_path_edge(level.registry, a, d, 5.0F);
  create_path_edge(level.registry, d, c, 5.0F);

  auto path = memory::make_vector<Entity>(arena);
  shortest_path(level.registry, a, c, path);
  ASSERT_EQ(path.size(), 3UL);
  EXPECT_EQ(path[1], b);

  destroy_path_node(level.registry, b);
  shortest_path(level.registry, a, c, path);
  ASSERT_EQ(path.size(), 3UL);
  EXPECT_EQ(path[1], d);

  remove_graph(level, road);
  EXPECT_TRUE(level.registry.view<PathNode>().empty());
  EXPECT_TRUE(level.registry.view<PathEdge>().empty());
}

TEST_F(LevelModel, APathIsALineOrALoopOrHasPartsNobodyComesTo)
{
  Level level{arena};
  create_default(level, Settings{.extents = {32, 32}});
  Registry& reg = level.registry;
  const GraphId other = add_graph(level, "other", GraphKind::kRoad);
  create_path_edge(reg, create_path_node(reg, other, {1, 1}), create_path_node(reg, other, {2, 1}));
  const GraphId id = add_graph(level, "guards", GraphKind::kPatrol);
  EXPECT_EQ(path_shape(reg, id).nodes, 0UL);

  const Entity a = create_path_node(reg, id, {0, 0});
  PathShape shape = path_shape(reg, id);
  EXPECT_EQ(shape.nodes, 1UL);
  EXPECT_FALSE(shape.closed or shape.forks or shape.in_pieces) << "a post to stand at";

  const Entity b = create_path_node(reg, id, {10, 0});
  const Entity c = create_path_node(reg, id, {10, 10});
  create_path_edge(reg, b, a, 1.0F, false);
  EXPECT_TRUE(path_shape(reg, id).in_pieces);
  create_path_edge(reg, b, c);
  shape = path_shape(reg, id);
  EXPECT_EQ(shape.nodes, 3UL);
  EXPECT_FALSE(shape.closed or shape.forks or shape.in_pieces) << "a line, whichever way its edges were drawn";

  const Entity closing = create_path_edge(reg, c, a);
  shape = path_shape(reg, id);
  EXPECT_TRUE(shape.closed);
  EXPECT_FALSE(shape.forks or shape.in_pieces);
  const Entity d = create_path_node(reg, id, {0, 20});
  EXPECT_TRUE(path_shape(reg, id).in_pieces) << "a loop, and a node that is not on it";
  create_path_edge(reg, b, d);
  EXPECT_TRUE(path_shape(reg, id).forks);

  // Away with that, and there are two ways between two nodes, which is a loop as well
  destroy_path_node(reg, d);
  reg.destroy(closing);
  destroy_path_node(reg, c);
  create_path_edge(reg, a, b, 1.0F, false);
  shape = path_shape(reg, id);
  EXPECT_EQ(shape.nodes, 2UL);
  EXPECT_TRUE(shape.closed);
  EXPECT_FALSE(shape.forks or shape.in_pieces);
}

TEST_F(LevelModel, APortalIsComeOutOfInItsMiddleOrSoFarOffIt)
{
  Portal portal{.exit = Direction::kSouth};
  EXPECT_EQ(arrival_of({2, 3}, {4, 2}, portal).x, 4.0F);
  EXPECT_EQ(arrival_of({2, 3}, {4, 2}, portal).y, 4.0F);

  // A cell past the edge on the side that is faced, however big it is
  portal.arrival_offset = offset_in_front({4, 2}, portal.exit);
  EXPECT_EQ(arrival_of({2, 3}, {4, 2}, portal).x, 4.0F);
  EXPECT_EQ(arrival_of({2, 3}, {4, 2}, portal).y, 6.0F);
  portal.arrival_offset = offset_in_front({4, 2}, Direction::kNorthWest);
  EXPECT_EQ(arrival_of({2, 3}, {4, 2}, portal).x, 1.0F);
  EXPECT_EQ(arrival_of({2, 3}, {4, 2}, portal).y, 2.0F);
}

TEST_F(LevelModel, RegionsAreNotPickedWithTheObjectsStandingInThem)
{
  Level level{arena};
  create_default(level, Settings{.extents = {32, 32}});
  // The catch-all every level needs, and a box inside it: they overlap on purpose
  const Entity outer = create_region(level.registry, "overworld", {0, 0}, {32, 32}, Region{.biome = "temperate"});
  const Entity temple = create_region(level.registry, "temple", {4, 4}, {8, 8}, Region{.biome = "temple"});
  const Entity door = create_portal(level.registry, "door", {5, 5}, {1, 1}, Portal{});
  EXPECT_EQ(find_region(level.registry, "temple"), temple);

  // A region covering the whole map must not swallow the portal standing in it
  EXPECT_EQ(pick(level.registry, Position{5.5F, 5.5F}, 0.5F), door);
  // Nor anything else: pick never answers with a region at all
  EXPECT_EQ(pick(level.registry, Position{20.0F, 20.0F}, 0.5F), kNullEntity);
  // The smallest containing region wins, so the box nested in the catch-all is still reachable
  EXPECT_EQ(pick_region(level.registry, Position{5.5F, 5.5F}), temple);
  EXPECT_EQ(pick_region(level.registry, Position{20.0F, 20.0F}), outer);
  EXPECT_EQ(pick_region(level.registry, Position{40.0F, 40.0F}), kNullEntity);

  // One that is partly on the map is one that can be gone to
  EXPECT_FALSE(is_off_map({8, 4}, {0, 0}, {8, 4}));
  EXPECT_FALSE(is_off_map({8, 4}, {-3, 3.5F}, {4, 4}));
  EXPECT_TRUE(is_off_map({8, 4}, {8, 0}, {4, 4}));
  EXPECT_TRUE(is_off_map({8, 4}, {2, -4}, {4, 4}));
  EXPECT_TRUE(is_off_map({8, 4}, {-5.1e36F, -5.1e36F}, {72, 56}));
}

TEST_F(LevelModel, DestroyingARegionTakesItsTracks)
{
  Level level{arena};
  create_default(level, Settings{.extents = {8, 8}});
  const Entity a = create_region(level.registry, "a", {0, 0}, {8, 8}, Region{});
  const Entity b = create_region(level.registry, "b", {1, 1}, {2, 2}, Region{});
  create_region_track(level.registry, a, RegionTrack{.track = "a_day.ogg", .season = "summer"});
  create_region_track(level.registry, a, RegionTrack{.track = "a_night.ogg", .day_night = DayNight::kNight});
  create_region_track(level.registry, b, RegionTrack{.track = "b.ogg"});
  ASSERT_EQ(level.registry.view<RegionTrack>().size(), 3UL);
  // A track belongs to its region the way an edge belongs to its nodes, so it goes with it
  destroy_region(level.registry, a);
  EXPECT_EQ(level.registry.view<Region>().size(), 1UL);
  ASSERT_EQ(level.registry.view<RegionTrack>().size(), 1UL);
  for (auto [e, track] : level.registry.view<RegionTrack>().each())
  {
    EXPECT_EQ(track.region, b);
    EXPECT_EQ(track.track, std::string_view{"b.ogg"});
  }
}

TEST_F(LevelModel, ASeasonsOwnWeatherBeatsTheRegionsAndGoesWithIt)
{
  Level level{arena};
  create_default(level, Settings{.extents = {8, 8}});
  const Entity a = create_region(level.registry, "a", {0, 0}, {8, 8}, Region{.weather = "temperate"});
  const Entity b = create_region(level.registry, "b", {1, 1}, {2, 2}, Region{});
  create_region_weather(level.registry, a, "winter", "arctic");
  create_region_weather(level.registry, b, "winter", "indoors");
  ASSERT_EQ(level.registry.view<RegionWeather>().size(), 2UL);

  // The season's own row where there is one, and the region's own field everywhere else -- which is
  // the whole point: two patterns reused rather than a third holding both their tiers
  EXPECT_EQ(region_pattern(level.registry, a, "winter"), std::string_view{"arctic"});
  EXPECT_EQ(region_pattern(level.registry, a, "summer"), std::string_view{"temperate"});
  EXPECT_EQ(region_pattern(level.registry, a, ""), std::string_view{"temperate"});
  // A region with no weather of its own still has none in the seasons it has not named
  EXPECT_EQ(region_pattern(level.registry, b, "winter"), std::string_view{"indoors"});
  EXPECT_TRUE(region_pattern(level.registry, b, "summer").empty());

  // Naming a season twice replaces its row rather than adding a second, which the lookup could not
  // resolve between
  create_region_weather(level.registry, a, "winter", "blizzard");
  EXPECT_EQ(level.registry.view<RegionWeather>().size(), 2UL);
  EXPECT_EQ(region_pattern(level.registry, a, "winter"), std::string_view{"blizzard"});

  // And a row belongs to its region exactly as an ambient track does, so it goes with it
  destroy_region(level.registry, a);
  ASSERT_EQ(level.registry.view<RegionWeather>().size(), 1UL);
  for (auto [e, weather] : level.registry.view<RegionWeather>().each())
  {
    EXPECT_EQ(weather.region, b);
    EXPECT_EQ(weather.pattern, std::string_view{"indoors"});
  }
}

TEST_F(LevelModel, WfcRulesLearnFromExample)
{
  Level level{arena};
  create_default(level, Settings{.extents = {3, 2}});
  auto& ground = plane<TileGrid>(level.layers[1]);
  // a b a
  // c c c
  ground.at(0, 0) = {0, 1};
  ground.at(1, 0) = {0, 2};
  ground.at(2, 0) = {0, 1};
  ground.at(0, 1) = {0, 3};
  ground.at(1, 1) = {0, 3};
  ground.at(2, 1) = {0, 3};
  WfcRules wfc{arena};
  learn(wfc, ground);
  ASSERT_EQ(wfc.tiles.size(), 3UL);
  const WfcTileId a = find_tile(wfc, {0, 1});
  const WfcTileId b = find_tile(wfc, {0, 2});
  const WfcTileId c = find_tile(wfc, {0, 3});
  EXPECT_FLOAT_EQ(wfc.tiles[c].weight, 3.0F);
  EXPECT_TRUE(allowed(wfc, a, b, Direction::kEast));
  EXPECT_TRUE(allowed(wfc, b, a, Direction::kWest));
  EXPECT_TRUE(allowed(wfc, b, a, Direction::kEast));
  EXPECT_TRUE(allowed(wfc, c, a, Direction::kNorth));
  EXPECT_FALSE(allowed(wfc, a, a, Direction::kEast));
  EXPECT_FALSE(allowed(wfc, a, c, Direction::kNorth));
  set_allowed(wfc, a, a, Direction::kEast, true);
  EXPECT_TRUE(allowed(wfc, a, a, Direction::kWest));
  remove_tile(wfc, a);
  EXPECT_EQ(wfc.tiles.size(), 2UL);
}

TEST_F(LevelModel, BatchWfcConstraintsWriteOnlyTheFieldsTheyAreGiven)
{
  WfcRules rules{arena};
  const WfcTileId a = add_tile(rules, TileRef{0, 1});
  const WfcTileId b = add_tile(rules, TileRef{0, 2});
  add_tile(rules, TileRef{0, 3});
  rules.tiles[a].semantic = 4;
  rules.tiles[b].weight = 7.0F;

  const WfcTileId tiles[] = {a, b, 9};
  const WfcTileEdit edit{
    .set_height = true, .height_min = 0.25F, .height_max = 0.75F, .set_water = true, .water = WaterRule::kDry};
  EXPECT_EQ(apply_edit(rules, edit, tiles, 3), 2UL);
  EXPECT_FLOAT_EQ(rules.tiles[a].height_min, 0.25F);
  EXPECT_FLOAT_EQ(rules.tiles[b].height_max, 0.75F);
  EXPECT_EQ(rules.tiles[a].water, WaterRule::kDry);
  // Untouched fields and tiles keep what they had
  EXPECT_FLOAT_EQ(rules.tiles[b].weight, 7.0F);
  EXPECT_EQ(rules.tiles[a].semantic, 4);
  EXPECT_FLOAT_EQ(rules.tiles[2].height_max, 1.0F);
  EXPECT_EQ(rules.tiles[2].water, WaterRule::kAny);
}

TEST_F(LevelModel, WfcRulesFromAPaletteLayout)
{
  WfcRules rules{arena};
  // The tile an unrelated rule uses, and two tiles laid out side by side:  a b
  const WfcTileId other = add_tile(rules, TileRef{0, 9});
  memory::Arena scratch;
  memory::create(scratch, 1 << 16, "scratch");
  Grid<TileRef> layout{arena};
  layout.assign(Extents{2, 1}, kEmptyTile);
  layout.at(0, 0) = TileRef{0, 1};
  layout.at(1, 0) = TileRef{0, 2};
  EXPECT_EQ(constrain_from_layout(rules, layout, LayoutMode::kAllow, scratch), 1UL);
  const WfcTileId a = find_tile(rules, TileRef{0, 1});
  const WfcTileId b = find_tile(rules, TileRef{0, 2});
  EXPECT_TRUE(allowed(rules, a, b, Direction::kEast));
  EXPECT_TRUE(allowed(rules, b, a, Direction::kWest));
  EXPECT_FALSE(allowed(rules, a, b, Direction::kSouth));
  // Corners are ignored until the rules use them
  layout.assign(Extents{2, 2}, kEmptyTile);
  layout.at(0, 0) = TileRef{0, 1};
  layout.at(1, 1) = TileRef{0, 2};
  EXPECT_EQ(constrain_from_layout(rules, layout, LayoutMode::kAllow, scratch), 0UL);
  rules.diagonals = true;
  EXPECT_EQ(constrain_from_layout(rules, layout, LayoutMode::kAllow, scratch), 1UL);
  EXPECT_TRUE(allowed(rules, a, b, Direction::kSouthEast));
  rules.diagonals = false;

  // Anything else east of a was allowed before; exclusive mode leaves only what the layout shows
  set_allowed(rules, a, other, Direction::kEast, true);
  set_allowed(rules, a, other, Direction::kNorth, true);
  layout.assign(Extents{2, 1}, kEmptyTile);
  layout.at(0, 0) = TileRef{0, 1};
  layout.at(1, 0) = TileRef{0, 2};
  EXPECT_EQ(constrain_from_layout(rules, layout, LayoutMode::kExclusive, scratch), 1UL);
  EXPECT_TRUE(allowed(rules, a, b, Direction::kEast));
  EXPECT_FALSE(allowed(rules, a, other, Direction::kEast));
  // The layout says nothing about what is north of a, or about tiles it does not contain
  EXPECT_TRUE(allowed(rules, a, other, Direction::kNorth));
  EXPECT_TRUE(allowed(rules, a, b, Direction::kSouthEast));
  EXPECT_EQ(scratch.utilized, 0UL);
  memory::destroy(scratch);
}

TEST_F(LevelModel, WfcDiagonalRules)
{
  for (const Direction d : kNeighbors)
  {
    EXPECT_EQ(opposite(opposite(d)), d);
    EXPECT_NE(opposite(d), d);
    EXPECT_EQ(diagonal(d), diagonal(opposite(d)));
    const Cell n = step(step(Cell{5, 5}, d), opposite(d));
    EXPECT_EQ(n.x, 5);
    EXPECT_EQ(n.y, 5);
  }
  EXPECT_EQ(opposite(Direction::kNorthEast), Direction::kSouthWest);
  EXPECT_EQ(opposite(Direction::kNorthWest), Direction::kSouthEast);

  Level level{arena};
  create_default(level, Settings{.extents = {3, 2}});
  auto& ground = plane<TileGrid>(level.layers[1]);
  // a b a
  // c c c
  ground.at(0, 0) = {0, 1};
  ground.at(1, 0) = {0, 2};
  ground.at(2, 0) = {0, 1};
  ground.at(0, 1) = {0, 3};
  ground.at(1, 1) = {0, 3};
  ground.at(2, 1) = {0, 3};
  WfcRules wfc{arena};
  learn(wfc, ground);
  const WfcTileId a = find_tile(wfc, {0, 1});
  const WfcTileId b = find_tile(wfc, {0, 2});
  const WfcTileId c = find_tile(wfc, {0, 3});
  EXPECT_TRUE(allowed(wfc, a, c, Direction::kSouthEast));
  EXPECT_TRUE(allowed(wfc, a, c, Direction::kSouthWest));
  EXPECT_TRUE(allowed(wfc, c, a, Direction::kNorthWest));
  EXPECT_TRUE(allowed(wfc, c, b, Direction::kNorthEast));
  EXPECT_FALSE(allowed(wfc, a, b, Direction::kSouthEast));
  EXPECT_FALSE(allowed(wfc, c, c, Direction::kNorthEast));
  EXPECT_EQ(diagonal_count(wfc), 4UL);  // a-c SE, a-c SW, b-c SE, b-c SW

  // Corners derived from sides: a east of a, b south of a => b south-east of a
  WfcRules rules{arena};
  const WfcTileId x = add_tile(rules, TileRef{0, 1});
  const WfcTileId y = add_tile(rules, TileRef{0, 2});
  set_allowed(rules, x, x, Direction::kEast, true);
  set_allowed(rules, x, y, Direction::kSouth, true);
  memory::Arena scratch;
  memory::create(scratch, 1 << 16, "scratch");
  derive_diagonals(rules, scratch);
  EXPECT_TRUE(allowed(rules, x, y, Direction::kSouthEast));
  EXPECT_TRUE(allowed(rules, x, y, Direction::kSouthWest));
  EXPECT_TRUE(allowed(rules, y, x, Direction::kNorthWest));
  EXPECT_FALSE(allowed(rules, x, x, Direction::kSouthEast));
  EXPECT_FALSE(allowed(rules, y, y, Direction::kSouthEast));
  EXPECT_EQ(diagonal_count(rules), 2UL);
  EXPECT_EQ(scratch.utilized, 0UL);
  memory::destroy(scratch);
}

TEST_F(LevelModel, AutoTileRulesFromANineSliceLayout)
{
  AutoTileRules rules{arena};
  const TerrainId id = add_terrain(rules, arena, "path");
  ASSERT_EQ(id, 0U);
  AutoTerrain& path = rules.terrains[id];
  // The nine tiles of a large patch of path: corners, edges, middle
  Grid<TileRef> layout{arena};
  layout.assign(Extents{3, 3}, kEmptyTile);
  for (int y = 0; y < 3; ++y)
  {
    for (int x = 0; x < 3; ++x)
    {
      layout.at(x, y) = TileRef{0, static_cast<TileIndex>(y * 3 + x)};
    }
  }
  EXPECT_EQ(learn_from_layout(path, layout), 9U);
  ASSERT_EQ(path.variants.size(), 9U);
  // The middle tile is surrounded; the edges and outer corners are not
  EXPECT_EQ(resolve(path, kAllNeighbors), (TileRef{0, 4}));
  EXPECT_EQ(
    resolve(path, mask_of(Direction::kEast) | mask_of(Direction::kSouth) | mask_of(Direction::kSouthEast)),
    (TileRef{0, 0}));
  EXPECT_EQ(
    resolve(
      path,
      mask_of(Direction::kEast) | mask_of(Direction::kWest) | mask_of(Direction::kSouth) |
        mask_of(Direction::kSouthEast) | mask_of(Direction::kSouthWest)),
    (TileRef{0, 1}));
  EXPECT_EQ(
    resolve(path, mask_of(Direction::kWest) | mask_of(Direction::kNorth) | mask_of(Direction::kNorthWest)),
    (TileRef{0, 8}));
  // A pattern no tile covers falls back to the nearest one rather than leaving the cell empty
  EXPECT_FALSE(resolve(path, kNoNeighbors).empty());
  EXPECT_EQ(terrain_of(rules, TileRef{0, 4}), id);
  EXPECT_EQ(terrain_of(rules, TileRef{0, 40}), kNoTerrain);
  EXPECT_EQ(terrain_of(rules, kEmptyTile), kNoTerrain);
}

TEST_F(LevelModel, AutoTileInnerCornersNeedTheBlobNeighborhood)
{
  AutoTileRules rules{arena};
  AutoTerrain& terrain = rules.terrains[add_terrain(rules, arena, "water")];
  Grid<TileRef> inner{arena};
  inner.assign(Extents{2, 2}, kEmptyTile);
  inner.at(0, 0) = TileRef{0, 10};
  inner.at(1, 0) = TileRef{0, 11};
  inner.at(0, 1) = TileRef{0, 12};
  inner.at(1, 1) = TileRef{0, 13};

  EXPECT_EQ(learn_from_layout(terrain, inner), 4U);
  // Surrounded except at one corner: the one the tile sits at in the block
  EXPECT_EQ(
    resolve(terrain, static_cast<NeighborMask>(kAllNeighbors & ~mask_of(Direction::kNorthWest))), (TileRef{0, 10}));
  EXPECT_EQ(
    resolve(terrain, static_cast<NeighborMask>(kAllNeighbors & ~mask_of(Direction::kSouthEast))), (TileRef{0, 13}));

  // Side-only tiling cannot tell them apart, so it refuses the block instead of overwriting one slot
  AutoTerrain& sides = rules.terrains[add_terrain(rules, arena, "road")];
  sides.neighborhood = Neighborhood::kSides;
  EXPECT_EQ(learn_from_layout(sides, inner), 0U);
  EXPECT_TRUE(sides.variants.empty());
}

TEST_F(LevelModel, AutoTileNeighborhoodsDistinguishTheExpectedPatterns)
{
  // Corner bits only count where both of the corner's sides are terrain too
  EXPECT_EQ(reduce(kAllNeighbors, Neighborhood::kSides), kSideNeighbors);
  EXPECT_EQ(reduce(kAllNeighbors, Neighborhood::kBlob), kAllNeighbors);
  EXPECT_EQ(reduce(mask_of(Direction::kNorthEast), Neighborhood::kBlob), kNoNeighbors);
  EXPECT_EQ(
    reduce(
      mask_of(Direction::kNorth) | mask_of(Direction::kEast) | mask_of(Direction::kNorthEast), Neighborhood::kBlob),
    mask_of(Direction::kNorth) | mask_of(Direction::kEast) | mask_of(Direction::kNorthEast));
  EXPECT_EQ(patterns(Neighborhood::kSides, arena).size(), 16U);
  EXPECT_EQ(patterns(Neighborhood::kBlob, arena).size(), 47U);

  // A side-only terrain stores its tiles under the reduced patterns, so a nine-slice fills all 16
  AutoTileRules rules{arena};
  AutoTerrain& terrain = rules.terrains[add_terrain(rules, arena, "sides")];
  terrain.neighborhood = Neighborhood::kSides;
  Grid<TileRef> layout{arena};
  layout.assign(Extents{3, 3}, kEmptyTile);
  for (int i = 0; i < 9; ++i)
  {
    layout.values[i] = TileRef{0, static_cast<TileIndex>(i)};
  }
  EXPECT_EQ(learn_from_layout(terrain, layout), 9U);
  // The nine tiles of the block cover nine of the sixteen side patterns; the rest come from the
  // nearest-pattern fallback
  EXPECT_EQ(terrain.variants.size(), 9U);
  for (const NeighborMask mask : patterns(Neighborhood::kSides, arena))
  {
    EXPECT_FALSE(resolve(terrain, mask).empty()) << "pattern " << static_cast<int>(mask);
  }
}

TEST_F(LevelModel, AutoTileVariantsAreSetRemovedAndFollowTilesets)
{
  AutoTileRules auto_tiles{arena};
  AutoTerrain& terrain = auto_tiles.terrains[add_terrain(auto_tiles, arena, "grass")];
  set_variant(terrain, kAllNeighbors, TileRef{1, 3});
  set_variant(terrain, kSideNeighbors, TileRef{0, 5});
  ASSERT_EQ(terrain.variants.size(), 2U);
  ASSERT_NE(find_variant(terrain, kAllNeighbors), nullptr);
  EXPECT_EQ(find_variant(terrain, kAllNeighbors)->tile, (TileRef{1, 3}));
  // Setting the same pattern again replaces the tile; an empty tile clears the slot
  set_variant(terrain, kAllNeighbors, TileRef{1, 4});
  EXPECT_EQ(find_variant(terrain, kAllNeighbors)->tile, (TileRef{1, 4}));
  set_variant(terrain, kSideNeighbors, kEmptyTile);
  EXPECT_EQ(find_variant(terrain, kSideNeighbors), nullptr);

  // Removing a tileset drops the variants that used it and renumbers the rest
  set_variant(terrain, kNoNeighbors, TileRef{0, 2});
  clear_tileset_refs(auto_tiles, 0);
  ASSERT_EQ(terrain.variants.size(), 1U);
  EXPECT_EQ(terrain.variants[0].tile, (TileRef{0, 4}));

  remove_terrain(auto_tiles, 0);
  EXPECT_TRUE(auto_tiles.terrains.empty());
}

TEST_F(LevelModel, AutoTileReadsInnerCornersOnAnySideOfTheNineSlice)
{
  // Every cell of each rectangle is selected, as a dragged palette rectangle is: the nine-slice
  // (tiles 100..108), the inner corners beside it (200..203) and two spare tiles (300, 301)
  struct Case
  {
    InnerCornerSide side;
    InnerCornerAlign align;
    Extents extents;
    Cell nine;
    Cell inner;
    Cell spare[2];
  };
  // Lined up with the nine-slice's top (or left), and then with its bottom (or right), where the
  // spare tiles sit on the other side of the 2x2 and a search from the start would take them
  const Case cases[] = {
    {InnerCornerSide::kRight, InnerCornerAlign::kStart, {5, 3}, {0, 0}, {3, 0}, {{3, 2}, {4, 2}}},
    {InnerCornerSide::kLeft, InnerCornerAlign::kStart, {5, 3}, {2, 0}, {0, 0}, {{0, 2}, {1, 2}}},
    {InnerCornerSide::kBelow, InnerCornerAlign::kStart, {3, 5}, {0, 0}, {0, 3}, {{2, 3}, {2, 4}}},
    {InnerCornerSide::kAbove, InnerCornerAlign::kStart, {3, 5}, {0, 2}, {0, 0}, {{2, 0}, {2, 1}}},
    {InnerCornerSide::kRight, InnerCornerAlign::kEnd, {5, 3}, {0, 0}, {3, 1}, {{3, 0}, {4, 0}}},
    {InnerCornerSide::kLeft, InnerCornerAlign::kEnd, {5, 3}, {2, 0}, {0, 1}, {{0, 0}, {1, 0}}},
    {InnerCornerSide::kBelow, InnerCornerAlign::kEnd, {3, 5}, {0, 0}, {1, 3}, {{0, 3}, {0, 4}}},
    {InnerCornerSide::kAbove, InnerCornerAlign::kEnd, {3, 5}, {0, 2}, {1, 0}, {{0, 0}, {0, 1}}},
  };
  // The pattern a nine-slice cell answers: the neighbors that fall inside the 3x3
  const auto nine_mask = [](int x, int y) {
    NeighborMask mask = kNoNeighbors;
    for (const Direction d : kNeighbors)
    {
      const Cell o = step(Cell{0, 0}, d);
      if (x + o.x >= 0 and x + o.x < 3 and y + o.y >= 0 and y + o.y < 3)
      {
        mask = static_cast<NeighborMask>(mask | mask_of(d));
      }
    }
    return mask;
  };
  const auto missing = [](Direction d) { return static_cast<NeighborMask>(kAllNeighbors & ~mask_of(d)); };
  AutoTileRules rules{arena};
  for (const Case& c : cases)
  {
    const auto side = std::string{EnumNames<InnerCornerSide>::kNames[static_cast<std::size_t>(c.side)]} + ", " +
      std::string{EnumNames<InnerCornerAlign>::kNames[static_cast<std::size_t>(c.align)]};
    Grid<TileRef> layout{arena};
    layout.assign(c.extents, kEmptyTile);
    for (int y = 0; y < 3; ++y)
    {
      for (int x = 0; x < 3; ++x)
      {
        layout.at(c.nine.x + x, c.nine.y + y) = TileRef{0, static_cast<TileIndex>(100 + y * 3 + x)};
      }
    }
    for (int y = 0; y < 2; ++y)
    {
      for (int x = 0; x < 2; ++x)
      {
        layout.at(c.inner.x + x, c.inner.y + y) = TileRef{0, static_cast<TileIndex>(200 + y * 2 + x)};
      }
    }
    layout.at(c.spare[0].x, c.spare[0].y) = TileRef{0, 300};
    layout.at(c.spare[1].x, c.spare[1].y) = TileRef{0, 301};

    AutoTerrain& terrain = rules.terrains[add_terrain(rules, arena, "inner corners")];
    ASSERT_EQ(learn_from_layout(terrain, layout, {.inner_side = c.side, .align = c.align}), 15U) << side;
    for (int y = 0; y < 3; ++y)
    {
      for (int x = 0; x < 3; ++x)
      {
        const AutoVariant* v = find_variant(terrain, nine_mask(x, y));
        ASSERT_NE(v, nullptr) << side;
        EXPECT_EQ(v->tile, (TileRef{0, static_cast<TileIndex>(100 + y * 3 + x)}))
          << side << " (" << x << ", " << y << ")";
      }
    }
    EXPECT_EQ(find_variant(terrain, missing(Direction::kNorthWest))->tile, (TileRef{0, 200})) << side;
    EXPECT_EQ(find_variant(terrain, missing(Direction::kSouthEast))->tile, (TileRef{0, 203})) << side;
    // The spare tiles join the middle's pool rather than any edge
    EXPECT_EQ(variant_count(terrain, kAllNeighbors), 3U) << side;
    rules.terrains.clear();
  }

  // Read with the default, inner corners on the left take the 2x2 and the spare tiles under it as
  // the nine-slice's first columns -- which is what the toggle is for
  Grid<TileRef> left{arena};
  left.assign(Extents{5, 3}, TileRef{0, 1});
  left.at(0, 0) = TileRef{0, 200};
  AutoTerrain& wrong = rules.terrains[add_terrain(rules, arena, "wrong")];
  learn_from_layout(wrong, left);
  EXPECT_EQ(find_variant(wrong, nine_mask(0, 0))->tile, (TileRef{0, 200}));

  // And lined up with the bottom but searched for from the top, the 2x2 is the spare tile above it
  // and its own top row
  Grid<TileRef> low{arena};
  low.assign(Extents{5, 3}, TileRef{0, 1});
  low.at(3, 0) = TileRef{0, 300};
  AutoTerrain& high = rules.terrains[add_terrain(rules, arena, "high")];
  learn_from_layout(high, low);
  EXPECT_EQ(find_variant(high, missing(Direction::kNorthWest))->tile, (TileRef{0, 300}));
}

TEST_F(LevelModel, AutoTileInnerCornersFacingInDrawAHole)
{
  AutoTileRules rules{arena};
  Grid<TileRef> inner{arena};
  inner.assign(Extents{2, 2}, kEmptyTile);
  inner.at(0, 0) = TileRef{0, 10};
  inner.at(1, 0) = TileRef{0, 11};
  inner.at(0, 1) = TileRef{0, 12};
  inner.at(1, 1) = TileRef{0, 13};
  const auto missing = [](Direction d) { return static_cast<NeighborMask>(kAllNeighbors & ~mask_of(d)); };

  // Facing in: each tile is missing the corner nearest the middle of the block
  AutoTerrain& in = rules.terrains[add_terrain(rules, arena, "in")];
  EXPECT_EQ(learn_from_layout(in, inner, {.facing = InnerCornerFacing::kIn}), 4U);
  EXPECT_EQ(find_variant(in, missing(Direction::kSouthEast))->tile, (TileRef{0, 10}));
  EXPECT_EQ(find_variant(in, missing(Direction::kSouthWest))->tile, (TileRef{0, 11}));
  EXPECT_EQ(find_variant(in, missing(Direction::kNorthEast))->tile, (TileRef{0, 12}));
  EXPECT_EQ(find_variant(in, missing(Direction::kNorthWest))->tile, (TileRef{0, 13}));

  // Facing out, the default: the corner the tile sits at
  AutoTerrain& out = rules.terrains[add_terrain(rules, arena, "out")];
  EXPECT_EQ(learn_from_layout(out, inner, {.facing = InnerCornerFacing::kOut}), 4U);
  EXPECT_EQ(find_variant(out, missing(Direction::kNorthWest))->tile, (TileRef{0, 10}));
  EXPECT_EQ(find_variant(out, missing(Direction::kNorthEast))->tile, (TileRef{0, 11}));
  EXPECT_EQ(find_variant(out, missing(Direction::kSouthWest))->tile, (TileRef{0, 12}));
  EXPECT_EQ(find_variant(out, missing(Direction::kSouthEast))->tile, (TileRef{0, 13}));
}

TEST_F(LevelModel, AutoTileTakesTheWholeThirteenTileSetFromOneSelection)
{
  AutoTileRules rules{arena};
  AutoTerrain& terrain = rules.terrains[add_terrain(rules, arena, "path")];
  // The nine-slice, the inner corners beside it, and two further tiles: alternative middles
  Grid<TileRef> layout{arena};
  layout.assign(Extents{5, 3}, kEmptyTile);
  for (int y = 0; y < 3; ++y)
  {
    for (int x = 0; x < 3; ++x)
    {
      layout.at(x, y) = TileRef{0, static_cast<TileIndex>(y * 3 + x)};
    }
  }
  layout.at(3, 0) = TileRef{0, 9};
  layout.at(4, 0) = TileRef{0, 10};
  layout.at(3, 1) = TileRef{0, 11};
  layout.at(4, 1) = TileRef{0, 12};
  layout.at(3, 2) = TileRef{0, 13};
  layout.at(4, 2) = TileRef{0, 14};

  EXPECT_EQ(learn_from_layout(terrain, layout), 15U);
  // The nine-slice's edges and outer corners
  EXPECT_EQ(
    resolve(terrain, mask_of(Direction::kEast) | mask_of(Direction::kSouth) | mask_of(Direction::kSouthEast)),
    (TileRef{0, 0}));
  EXPECT_EQ(
    resolve(terrain, mask_of(Direction::kWest) | mask_of(Direction::kNorth) | mask_of(Direction::kNorthWest)),
    (TileRef{0, 8}));
  // The 2x2 block beside it: surrounded except at the corner the tile sits at
  EXPECT_EQ(
    resolve(terrain, static_cast<NeighborMask>(kAllNeighbors & ~mask_of(Direction::kNorthWest))), (TileRef{0, 9}));
  EXPECT_EQ(
    resolve(terrain, static_cast<NeighborMask>(kAllNeighbors & ~mask_of(Direction::kNorthEast))), (TileRef{0, 10}));
  EXPECT_EQ(
    resolve(terrain, static_cast<NeighborMask>(kAllNeighbors & ~mask_of(Direction::kSouthWest))), (TileRef{0, 11}));
  EXPECT_EQ(
    resolve(terrain, static_cast<NeighborMask>(kAllNeighbors & ~mask_of(Direction::kSouthEast))), (TileRef{0, 12}));
  // What is left over joins the middle's pool, which a key picks between
  EXPECT_EQ(variant_count(terrain, kAllNeighbors), 3U);
  bool all_three = true;
  for (const TileIndex expected : {TileIndex{4}, TileIndex{13}, TileIndex{14}})
  {
    bool found = false;
    for (std::uint64_t key = 0; key < 3; ++key)
    {
      found = found or resolve(terrain, kAllNeighbors, key) == TileRef{0, expected};
    }
    all_three = all_three and found;
  }
  EXPECT_TRUE(all_three);
  // The same key always gives the same tile
  EXPECT_EQ(resolve(terrain, kAllNeighbors, 7), resolve(terrain, kAllNeighbors, 7));
  // Taking the blocks one at a time comes to the same thing
  AutoTerrain& twice = rules.terrains[add_terrain(rules, arena, "twice")];
  Grid<TileRef> nine{arena};
  nine.assign(Extents{3, 3}, kEmptyTile);
  Grid<TileRef> inner{arena};
  inner.assign(Extents{2, 2}, kEmptyTile);
  for (int i = 0; i < 9; ++i)
  {
    nine.values[i] = TileRef{0, static_cast<TileIndex>(i)};
  }
  for (int i = 0; i < 4; ++i)
  {
    inner.values[i] = TileRef{0, static_cast<TileIndex>(9 + i)};
  }
  EXPECT_EQ(learn_from_layout(twice, nine), 9U);
  EXPECT_EQ(learn_from_layout(twice, inner), 4U);
  EXPECT_EQ(twice.variants.size(), 13U);
  EXPECT_EQ(
    resolve(twice, static_cast<NeighborMask>(kAllNeighbors & ~mask_of(Direction::kSouthEast))), (TileRef{0, 12}));
}

TEST_F(LevelModel, AutoTileAnswersAMissingPatternWithTheRightEdge)
{
  AutoTileRules rules{arena};
  AutoTerrain& terrain = rules.terrains[add_terrain(rules, arena, "path")];
  Grid<TileRef> layout{arena};
  layout.assign(Extents{3, 3}, kEmptyTile);
  for (int i = 0; i < 9; ++i)
  {
    layout.values[i] = TileRef{0, static_cast<TileIndex>(i)};
  }
  learn_from_layout(terrain, layout);
  // A nine-slice has no tile for "surrounded but for one corner": the sides decide, so the middle
  // answers, never an edge tile that happens to share corners
  EXPECT_EQ(
    resolve(terrain, static_cast<NeighborMask>(kAllNeighbors & ~mask_of(Direction::kNorthWest))), (TileRef{0, 4}));
  // A north edge missing a far corner is still the north edge
  const NeighborMask north_edge = mask_of(Direction::kEast) | mask_of(Direction::kWest) | mask_of(Direction::kSouth) |
    mask_of(Direction::kSouthEast) | mask_of(Direction::kSouthWest);
  EXPECT_EQ(resolve(terrain, static_cast<NeighborMask>(north_edge & ~mask_of(Direction::kSouthWest))), (TileRef{0, 1}));
  // With the inner corners added, that first pattern has its own tile
  Grid<TileRef> inner{arena};
  inner.assign(Extents{2, 2}, kEmptyTile);
  for (int i = 0; i < 4; ++i)
  {
    inner.values[i] = TileRef{0, static_cast<TileIndex>(9 + i)};
  }
  learn_from_layout(terrain, inner);
  EXPECT_EQ(
    resolve(terrain, static_cast<NeighborMask>(kAllNeighbors & ~mask_of(Direction::kNorthWest))), (TileRef{0, 9}));
}

// -------------------------------------------------------------------------------------------------
// Sprite sheets
// -------------------------------------------------------------------------------------------------

TEST_F(LevelModel, SequencesSpanOnePackedFrameTable)
{
  SpriteSheet sheet{arena};
  const FrameGroup walk{.layout = FrameLayout::kGrid, .rect = {0, 0, 64, 64}, .rows = 1, .cols = 6};
  const FrameGroup idle{.rect = {0, 64, 64, 64}};
  ASSERT_EQ(set_sequence(sheet, "walk", &walk, 1), 0U);
  ASSERT_EQ(set_sequence(sheet, "idle", &idle, 1), 1U);
  EXPECT_EQ(find_sequence(sheet, "idle"), 1U);
  EXPECT_EQ(find_sequence(sheet, "nothing"), kNoSequence);
  EXPECT_EQ(sheet.groups.size(), 2U);
  EXPECT_EQ(sheet.sequences[1].first, 1U);
  // An unnamed sequence, and one with no frames, are both refused
  EXPECT_EQ(set_sequence(sheet, "", &walk, 1), kNoSequence);
  EXPECT_EQ(set_sequence(sheet, "empty", &walk, 0), kNoSequence);
  EXPECT_EQ(validate_sequences(sheet), 0U);

  // Re-taking a sequence replaces it: a cut that changed size must not strand its old frames, and
  // the one after it closes up
  const FrameGroup wider[] = {{.layout = FrameLayout::kGrid, .rect = {0, 0, 32, 32}, .rows = 2, .cols = 4}};
  ASSERT_NE(set_sequence(sheet, "walk", wider, 1), kNoSequence);
  EXPECT_EQ(sheet.sequences.size(), 2U);
  EXPECT_EQ(sheet.groups.size(), 2U);
  EXPECT_EQ(validate_sequences(sheet), 0U);
  const std::size_t walk_at = find_sequence(sheet, "walk");
  ASSERT_NE(walk_at, kNoSequence);
  EXPECT_EQ(frame_count(sheet, sheet.sequences[walk_at]), 8U);

  remove_sequence(sheet, find_sequence(sheet, "idle"));
  ASSERT_EQ(sheet.sequences.size(), 1U);
  EXPECT_EQ(sheet.groups.size(), 1U);
  EXPECT_EQ(sheet.sequences[0].first, 0U);
  EXPECT_EQ(validate_sequences(sheet), 0U);
}

TEST_F(LevelModel, ARectangleDrawnOnAnAtlasIsCutIntoWholeFramesOnIt)
{
  // Both of the pixels it is dragged between are in it, whichever way that is
  EXPECT_EQ(dragged_rect(10, 20, 57, 51, 128, 64), (PixelRect{10, 20, 48, 32}));
  EXPECT_EQ(dragged_rect(57, 51, 10, 20, 128, 64), (PixelRect{10, 20, 48, 32}));
  // What is off the atlas is left out, and one that is all off it is none
  EXPECT_EQ(dragged_rect(-5, 60, 3, 90, 128, 64), (PixelRect{0, 60, 4, 4}));
  EXPECT_TRUE(dragged_rect(130, 10, 140, 20, 128, 64).empty());

  EXPECT_EQ(lattice_frame({10, 20, 48, 32}, 1, 1, 128, 64), (PixelRect{10, 20, 48, 32}));
  EXPECT_EQ(lattice_frame({10, 20, 48, 32}, 2, 3, 128, 64), (PixelRect{10, 20, 16, 16}));
  // A pixel short or over is still the frames that were meant
  EXPECT_EQ(lattice_frame({10, 20, 47, 33}, 2, 3, 128, 64), (PixelRect{10, 20, 16, 16}));
  EXPECT_EQ(lattice_frame({10, 20, 49, 31}, 2, 3, 128, 64), (PixelRect{10, 20, 16, 16}));
  // Unless that would take them off the atlas
  EXPECT_EQ(lattice_frame({80, 0, 48, 10}, 1, 5, 128, 64), (PixelRect{80, 0, 9, 10}));
  EXPECT_EQ(lattice_frame({0, 0, 2, 2}, 4, 4, 128, 64), (PixelRect{0, 0, 1, 1}));
  EXPECT_TRUE(lattice_frame({126, 0, 2, 2}, 1, 3, 128, 64).empty());
  EXPECT_TRUE(lattice_frame({}, 1, 1, 128, 64).empty());
}

TEST_F(LevelModel, RemovingASequenceTakesItsFrameSpeedsWithIt)
{
  SpriteSheet sheet{arena};
  const FrameGroup swing{
    .layout = FrameLayout::kGrid, .rect = {0, 0, 64, 64}, .rows = 1, .cols = 3, .speeds_first = 0, .speeds_count = 3};
  const float first[] = {0.0F, 0.5F, 0.0F};
  const float second[] = {1.0F, 2.0F, 3.0F};
  ASSERT_NE(set_sequence(sheet, "swing_a", &swing, 1, first, 3), kNoSequence);
  ASSERT_NE(set_sequence(sheet, "swing_b", &swing, 1, second, 3), kNoSequence);
  ASSERT_EQ(sheet.speeds.size(), 6U);
  EXPECT_EQ(sheet.groups[1].speeds_first, 3U);

  // The later sequence's span closes up over the dropped one's, so the table stays packed and
  // nothing ends up reading another sequence's speeds
  remove_sequence(sheet, 0);
  ASSERT_EQ(sheet.sequences.size(), 1U);
  ASSERT_EQ(sheet.speeds.size(), 3U);
  EXPECT_EQ(sheet.groups[0].speeds_first, 0U);
  EXPECT_EQ(validate_sequences(sheet), 0U);
  SpriteFrame frame;
  ASSERT_TRUE(sequence_frame(sheet, sheet.sequences[0], 1, frame));
  EXPECT_FLOAT_EQ(frame.speed, 2.0F);
}

TEST_F(LevelModel, SequencesThatDoNotPackTheTableAreAllDropped)
{
  SpriteSheet sheet{arena};
  const FrameGroup group{.rect = {0, 0, 16, 16}};
  ASSERT_NE(set_sequence(sheet, "a", &group, 1), kNoSequence);
  ASSERT_NE(set_sequence(sheet, "b", &group, 1), kNoSequence);
  // A file whose sequences overlap cannot say which frames are whose, and one sequence playing
  // another's frames is worse than a sheet with no sequences at all
  sheet.sequences[1].first = 0;
  EXPECT_EQ(validate_sequences(sheet), 2U);
  EXPECT_TRUE(sheet.sequences.empty());
  EXPECT_TRUE(sheet.groups.empty());
}

TEST_F(LevelModel, AGridsStartAndStopPickPartOfARow)
{
  SpriteSheet sheet{arena};
  // Six frames in two rows of three, taking frames 2..4 of the lattice: the third, fourth and fifth
  const FrameGroup group{
    .layout = FrameLayout::kGrid, .rect = {10, 20, 8, 8}, .rows = 2, .cols = 3, .start = 2, .stop = 4};
  ASSERT_NE(set_sequence(sheet, "part", &group, 1), kNoSequence);
  EXPECT_EQ(frame_count(group), 3U);
  SpriteFrame frame;
  ASSERT_TRUE(sequence_frame(sheet, sheet.sequences[0], 0, frame));
  // Lattice index 2 is the last of the first row
  EXPECT_EQ(frame.rect, (PixelRect{10 + 16, 20, 8, 8}));
  ASSERT_TRUE(sequence_frame(sheet, sheet.sequences[0], 1, frame));
  EXPECT_EQ(frame.rect, (PixelRect{10, 20 + 8, 8, 8}));
  EXPECT_FALSE(sequence_frame(sheet, sheet.sequences[0], 3, frame));
}

// -------------------------------------------------------------------------------------------------
// Editing the frames of several sequences at once
// -------------------------------------------------------------------------------------------------

namespace
{

/// Everything about one frame that the game reads, for telling whether an edit moved anything
struct FrameFacts
{
  SpriteFrame frame;
  bool sorted = false;
  float baseline = 0.0F;
};

FrameFacts facts(const SpriteSheet& sheet, std::string_view name, std::size_t index)
{
  FrameFacts out;
  EXPECT_TRUE(sequence_frame(sheet, sheet.sequences[find_sequence(sheet, name)], index, out.frame)) << name << index;
  out.sorted = sheet.groups[out.frame.group].has_sorting;
  out.baseline = frame_field(sheet.groups[out.frame.group], FrameField::kBaseline);
  return out;
}

FramePick pick_of(std::size_t length, std::initializer_list<std::size_t> frames, FrameAlign align = FrameAlign::kNumber)
{
  FramePick pick{.every = false, .align = align, .length = length};
  for (const std::size_t i : frames)
  {
    pick.frames.set(i);
  }
  return pick;
}

}  // namespace

TEST_F(LevelModel, OneBoxAndBaselineGoToGridsAndSingleFramesAlike)
{
  memory::Arena scratch;
  memory::create(scratch, 1 << 20, "scratch");
  SpriteSheet sheet{arena};
  const FrameGroup grid{
    .layout = FrameLayout::kGrid, .rect = {0, 0, 64, 64}, .aabb = {1, 2, 3, 4}, .rows = 1, .cols = 6};
  const FrameGroup singles[] = {{.rect = {0, 64, 64, 64}}, {.rect = {64, 64, 64, 64}, .aabb = {9, 9, 9, 9}}};
  ASSERT_NE(set_sequence(sheet, "walk_down", &grid, 1), kNoSequence);
  ASSERT_NE(set_sequence(sheet, "walk_up", singles, 2), kNoSequence);

  FrameSummary before;
  summarize_frames(sheet, sheet.sequences[0], FramePick{}, before);
  summarize_frames(sheet, sheet.sequences[1], FramePick{}, before);
  EXPECT_EQ(before.frames, 8U);
  EXPECT_EQ(before.sorted, 0U);
  EXPECT_TRUE(before.is_mixed(FrameField::kBoxX));
  EXPECT_FALSE(before.is_mixed(FrameField::kBaseline));

  FrameEdit edit;
  edit.set(FrameField::kBoxX, -4)
    .set(FrameField::kBoxY, 2)
    .set(FrameField::kBoxWidth, 8)
    .set(FrameField::kBoxHeight, 6);
  edit.set(FrameField::kBaseline, 8);
  std::size_t changed = 0;
  ASSERT_TRUE(edit_frames(sheet, 0, FramePick{}, edit, scratch, &changed).ok);
  EXPECT_EQ(changed, 6U);
  ASSERT_TRUE(edit_frames(sheet, 1, FramePick{}, edit, scratch, &changed).ok);
  EXPECT_EQ(changed, 2U);

  // A grid edited whole stays the one grid it was, and single frames stay single
  ASSERT_EQ(sheet.groups.size(), 3U);
  EXPECT_EQ(sheet.groups[0].layout, FrameLayout::kGrid);
  EXPECT_EQ(sheet.groups[1].layout, FrameLayout::kSingle);
  for (const FrameGroup& group : sheet.groups)
  {
    EXPECT_EQ(group.aabb, (PixelRect{28, 34, 8, 6}));
    EXPECT_TRUE(group.has_sorting);
    EXPECT_FLOAT_EQ(group.sorting.y_offset_max, 8.0F);
  }
  FrameSummary after;
  summarize_frames(sheet, sheet.sequences[0], FramePick{}, after);
  summarize_frames(sheet, sheet.sequences[1], FramePick{}, after);
  EXPECT_TRUE(after.mixed.none());
  EXPECT_EQ(after.sorted, 8U);
  // Saying the same again changes nothing, and is not reported as a change
  ASSERT_TRUE(edit_frames(sheet, 0, FramePick{}, edit, scratch, &changed).ok);
  EXPECT_EQ(changed, 0U);
  EXPECT_EQ(scratch.utilized, 0U);
  memory::destroy(scratch);
}

TEST_F(LevelModel, ABoxIsTheSamePlaceOnFramesOfDifferentSizes)
{
  memory::Arena scratch;
  memory::create(scratch, 1 << 20, "scratch");
  SpriteSheet sheet{arena};
  const FrameGroup groups[] = {{.rect = {0, 0, 64, 64}, .aabb = {28, 34, 8, 6}}, {.rect = {0, 64, 16, 26}}};
  ASSERT_NE(set_sequence(sheet, "a", groups, 2), kNoSequence);
  // What one frame says, given to the other: the corner-relative numbers differ, the place does not
  ASSERT_TRUE(edit_frames(sheet, 0, FramePick{}, frame_edit_of(sheet.groups[0]), scratch).ok);
  EXPECT_EQ(sheet.groups[0].aabb, (PixelRect{28, 34, 8, 6}));
  EXPECT_EQ(sheet.groups[1].aabb, (PixelRect{4, 15, 8, 6}));
  EXPECT_FALSE(sheet.groups[1].has_sorting);
  memory::destroy(scratch);
}

TEST_F(LevelModel, TheGroundOfAFrameGroupGoesAlongWithItsRect)
{
  FrameGroup group{
    .layout = FrameLayout::kGrid, .rect = {16, 32, 8, 8}, .rows = 2, .cols = 3, .beneath_x = 0, .beneath_y = 64};
  group.has_beneath = true;
  EXPECT_EQ(frame_lattice(group), (PixelRect{16, 32, 24, 16}));
  // Nudged, it is still mostly the same picture
  set_group_rect(group, PixelRect{17, 30, 8, 8});
  EXPECT_TRUE(group.has_beneath);
  EXPECT_EQ(group.beneath_x, 1);
  EXPECT_EQ(group.beneath_y, 62);
  // Cut from somewhere else, it is another thing, whose ground that is not
  set_group_rect(group, PixelRect{200, 200, 8, 8});
  EXPECT_FALSE(group.has_beneath);
  EXPECT_EQ(group.rect, (PixelRect{200, 200, 8, 8}));
}

TEST_F(LevelModel, EditingPartOfAGridMovesNoFrameAndJoinsBackUp)
{
  memory::Arena scratch;
  memory::create(scratch, 1 << 20, "scratch");
  constexpr std::size_t kFrames = 8;
  // A 3x3 lattice starting one frame in, with a speed for each frame but the last: every way a piece
  // can start and end mid-row, and a list of speeds that runs out
  const FrameGroup grid{
    .layout = FrameLayout::kGrid,
    .rect = {10, 20, 8, 12},
    .aabb = {1, 1, 4, 4},
    .rows = 3,
    .cols = 3,
    .start = 1,
    .speeds_first = 0,
    .speeds_count = 7,
    .beneath_x = 100,
    .beneath_y = 200,
    .has_beneath = true};
  const float speeds[] = {1, 2, 3, 4, 5, 6, 7};
  const FrameGroup other{
    .layout = FrameLayout::kGrid, .rect = {0, 99, 8, 8}, .rows = 1, .cols = 2, .speeds_first = 0, .speeds_count = 2};
  const float other_speeds[] = {50, 60};

  for (unsigned mask = 1; mask < (1U << kFrames); ++mask)
  {
    SpriteSheet sheet{arena};
    // Between two others, whose groups and speeds have to stay their own
    ASSERT_NE(set_sequence(sheet, "before", &other, 1, other_speeds, 2), kNoSequence);
    ASSERT_NE(set_sequence(sheet, "it", &grid, 1, speeds, 7), kNoSequence);
    ASSERT_NE(set_sequence(sheet, "after", &other, 1, other_speeds, 2), kNoSequence);
    std::array<SpriteFrame, kFrames> was;
    for (std::size_t i = 0; i < kFrames; ++i)
    {
      was[i] = facts(sheet, "it", i).frame;
    }
    FramePick pick{.every = false, .length = kFrames};
    pick.frames = std::bitset<kMaxPickedFrames>{mask};
    std::size_t changed = 0;
    ASSERT_TRUE(edit_frames(sheet, 1, pick, FrameEdit{}.set(FrameField::kBaseline, 5), scratch, &changed).ok);
    EXPECT_EQ(changed, pick.frames.count());
    ASSERT_EQ(frame_count(sheet, sheet.sequences[1]), kFrames);
    for (std::size_t i = 0; i < kFrames; ++i)
    {
      const FrameFacts now = facts(sheet, "it", i);
      EXPECT_EQ(now.frame.rect, was[i].rect) << "mask " << mask << " frame " << i;
      EXPECT_EQ(now.frame.speed, was[i].speed) << "mask " << mask << " frame " << i;
      EXPECT_EQ(now.frame.aabb, was[i].aabb);
      // The ground that was cut out of a frame is that frame's, whatever grid it ends up in
      EXPECT_EQ(now.frame.beneath, (PixelRect{was[i].rect.x + 90, was[i].rect.y + 180, 8, 12}));
      EXPECT_EQ(now.baseline, pick.has(i, kFrames) ? 5.0F : 0.0F) << "mask " << mask << " frame " << i;
    }
    EXPECT_EQ(facts(sheet, "before", 1).frame.speed, 60.0F);
    EXPECT_EQ(facts(sheet, "after", 1).frame.speed, 60.0F);
    EXPECT_EQ(facts(sheet, "after", 1).frame.rect, (PixelRect{8, 99, 8, 8}));

    // Agreeing again, they are the fewest grids that lattice makes: the short first row, and the rest
    ASSERT_TRUE(edit_frames(sheet, 1, FramePick{}, FrameEdit{}.set(FrameField::kBaseline, 6), scratch).ok);
    if (mask != (1U << kFrames) - 1U)
    {
      EXPECT_EQ(sheet.sequences[1].count, 2U) << "mask " << mask;
    }
    for (std::size_t i = 0; i < kFrames; ++i)
    {
      EXPECT_EQ(facts(sheet, "it", i).frame.rect, was[i].rect);
      EXPECT_EQ(facts(sheet, "it", i).frame.speed, was[i].speed);
      EXPECT_EQ(facts(sheet, "it", i).frame.beneath, was[i].beneath);
    }
    // Packed throughout, which is what a file is held to when it is read back
    ASSERT_EQ(validate_sequences(sheet), 0U) << "mask " << mask;
    ASSERT_EQ(sheet.sequences.size(), 3U);
  }
  memory::destroy(scratch);
}

TEST_F(LevelModel, ARepeatedFrameIsAFrameForEachOfItsOffsets)
{
  SpriteSheet sheet{arena};
  const FrameGroup grid{
    .layout = FrameLayout::kGrid, .rect = {0, 0, 8, 8}, .rows = 1, .cols = 2, .speeds_first = 0, .speeds_count = 2};
  const float speeds[] = {3, 4};
  const FrameGroup bob{
    .layout = FrameLayout::kRepeat,
    .rect = {40, 8, 16, 24},
    .aabb = {4, 16, 8, 8},
    .flip_x = true,
    .sorting = {0, 0, 0, 12},
    .has_sorting = true,
    .speed = 2,
    .has_speed = true,
    .offsets_first = 0,
    .offsets_count = 3};
  const FrameOffset offsets[] = {{0, 0}, {1.5F, -4}, {0, 2}};
  const FrameGroup both[] = {grid, bob};
  ASSERT_NE(set_sequence(sheet, "both", both, 2, speeds, 2, offsets, 3), kNoSequence);
  ASSERT_NE(set_sequence(sheet, "bob", &bob, 1, nullptr, 0, offsets, 3), kNoSequence);
  EXPECT_EQ(validate_sequences(sheet), 0U);

  ASSERT_EQ(frame_count(sheet, sheet.sequences[0]), 5U);
  EXPECT_EQ(facts(sheet, "both", 1).frame.offset, FrameOffset{});
  for (std::size_t i = 0; i < 3; ++i)
  {
    // The same picture, box and speed every time, and only where it is drawn to tell them apart
    const FrameFacts frame = facts(sheet, "both", 2 + i);
    EXPECT_EQ(frame.frame.offset, offsets[i]) << i;
    EXPECT_EQ(frame.frame.rect, bob.rect);
    EXPECT_EQ(frame.frame.aabb, bob.aabb);
    EXPECT_TRUE(frame.frame.flip_x);
    EXPECT_FLOAT_EQ(frame.frame.speed, 2.0F);
    EXPECT_FLOAT_EQ(frame.baseline, 12.0F);
    EXPECT_EQ(facts(sheet, "bob", i).frame.offset, offsets[i]) << i;
  }

  FrameOffset low;
  FrameOffset high;
  offset_bounds(sheet, sheet.sequences[1], low, high);
  EXPECT_EQ(low, (FrameOffset{0, -4}));
  EXPECT_EQ(high, (FrameOffset{1.5F, 2}));
  // Where the object stands is always part of it, even if no frame is drawn there
  const FrameOffset away[] = {{3, 5}, {4, 5}};
  ASSERT_TRUE(set_frame_offsets(sheet, 2, away, 2));
  offset_bounds(sheet, sheet.sequences[1], low, high);
  EXPECT_EQ(low, FrameOffset{});
  EXPECT_EQ(high, (FrameOffset{4, 5}));

  // Gone with the sequence, leaving the other's
  remove_sequence(sheet, 0);
  EXPECT_EQ(validate_sequences(sheet), 0U);
  ASSERT_EQ(sheet.offsets.size(), 2U);
  EXPECT_EQ(facts(sheet, "bob", 1).frame.offset, away[1]);
}

TEST_F(LevelModel, GivingAGroupOffsetsMovesTheLaterOnesAlong)
{
  SpriteSheet sheet{arena};
  const FrameGroup grid{
    .layout = FrameLayout::kGrid, .rect = {0, 0, 8, 8}, .rows = 1, .cols = 2, .speeds_first = 0, .speeds_count = 2};
  const FrameGroup bob{.layout = FrameLayout::kRepeat, .rect = {8, 8, 8, 8}, .offsets_first = 0, .offsets_count = 2};
  const FrameOffset offsets[] = {{0, 0}, {0, 7}};
  const float first[] = {1, 2};
  const float last[] = {3, 4};
  ASSERT_NE(set_sequence(sheet, "a", &bob, 1, nullptr, 0, offsets, 2), kNoSequence);
  ASSERT_NE(set_sequence(sheet, "b", &grid, 1, first, 2), kNoSequence);
  ASSERT_NE(set_sequence(sheet, "c", &grid, 1, last, 2), kNoSequence);
  ASSERT_NE(set_sequence(sheet, "d", &bob, 1, nullptr, 0, offsets, 2), kNoSequence);

  // A grid made a repeated frame loses its speeds, which were of frames it no longer has
  const FrameOffset hop[] = {{0, -1}, {0, -2}, {0, -1}};
  ASSERT_TRUE(set_frame_offsets(sheet, 1, hop, 3));
  EXPECT_EQ(sheet.groups[1].layout, FrameLayout::kRepeat);
  EXPECT_EQ(sheet.groups[1].speeds_count, 0U);
  EXPECT_EQ(validate_sequences(sheet), 0U);
  EXPECT_EQ(facts(sheet, "a", 1).frame.offset, offsets[1]);
  EXPECT_EQ(facts(sheet, "b", 1).frame.offset, hop[1]);
  EXPECT_FLOAT_EQ(facts(sheet, "c", 1).frame.speed, 4.0F);
  EXPECT_EQ(facts(sheet, "d", 1).frame.offset, offsets[1]);

  // And with none it is the one frame again
  ASSERT_TRUE(set_frame_offsets(sheet, 1, nullptr, 0));
  EXPECT_EQ(sheet.groups[1].layout, FrameLayout::kSingle);
  EXPECT_EQ(frame_count(sheet, sheet.sequences[1]), 1U);
  EXPECT_EQ(validate_sequences(sheet), 0U);
  EXPECT_EQ(facts(sheet, "d", 1).frame.offset, offsets[1]);

  // More than a sheet holds, or a group there is not, and nothing is touched
  memory::Arena scratch;
  memory::create(scratch, 1 << 20, "scratch");
  const auto many = memory::make_vector<FrameOffset>(scratch, kMaxFrameOffsets - 1);
  EXPECT_FALSE(set_frame_offsets(sheet, 0, many.data(), many.size()));
  EXPECT_FALSE(set_frame_offsets(sheet, 4, hop, 3));
  EXPECT_EQ(sheet.offsets.size(), 4U);
  EXPECT_EQ(facts(sheet, "a", 1).frame.offset, offsets[1]);
  EXPECT_TRUE(set_frame_offsets(sheet, 0, many.data(), many.size() - 1));
  memory::destroy(scratch);

  // A repeated frame with nothing saying how often is not one a file can have meant
  sheet.groups[2].layout = FrameLayout::kRepeat;
  EXPECT_EQ(validate_sequences(sheet), 4U);
  EXPECT_TRUE(sheet.offsets.empty());
}

TEST_F(LevelModel, EditingPartOfARepeatedFrameKeepsEveryOffsetAndJoinsBackUp)
{
  memory::Arena scratch;
  memory::create(scratch, 1 << 20, "scratch");
  constexpr std::size_t kFrames = 6;
  const FrameOffset offsets[] = {{0, 0}, {0, -1}, {1, -2}, {1, -2}, {0, -1}, {-1, 0}};
  const FrameGroup bob{
    .layout = FrameLayout::kRepeat, .rect = {8, 8, 16, 16}, .aabb = {4, 4, 8, 8}, .offsets_count = kFrames};
  const FrameGroup other{.layout = FrameLayout::kRepeat, .rect = {99, 0, 8, 8}, .offsets_count = 2};
  const FrameOffset other_offsets[] = {{50, 0}, {60, 0}};
  for (unsigned mask = 1; mask < (1U << kFrames); ++mask)
  {
    SpriteSheet sheet{arena};
    ASSERT_NE(set_sequence(sheet, "before", &other, 1, nullptr, 0, other_offsets, 2), kNoSequence);
    ASSERT_NE(set_sequence(sheet, "it", &bob, 1, nullptr, 0, offsets, kFrames), kNoSequence);
    ASSERT_NE(set_sequence(sheet, "after", &other, 1, nullptr, 0, other_offsets, 2), kNoSequence);
    FramePick pick{.every = false, .length = kFrames};
    pick.frames = std::bitset<kMaxPickedFrames>{mask};
    std::size_t changed = 0;
    ASSERT_TRUE(edit_frames(sheet, 1, pick, FrameEdit{}.set(FrameField::kBaseline, 5), scratch, &changed).ok);
    EXPECT_EQ(changed, pick.frames.count());
    ASSERT_EQ(frame_count(sheet, sheet.sequences[1]), kFrames);
    for (std::size_t i = 0; i < kFrames; ++i)
    {
      const FrameFacts now = facts(sheet, "it", i);
      EXPECT_EQ(now.frame.offset, offsets[i]) << "mask " << mask << " frame " << i;
      EXPECT_EQ(now.frame.rect, bob.rect);
      EXPECT_EQ(now.baseline, pick.has(i, kFrames) ? 5.0F : 0.0F) << "mask " << mask << " frame " << i;
    }
    EXPECT_EQ(facts(sheet, "before", 1).frame.offset, other_offsets[1]);
    EXPECT_EQ(facts(sheet, "after", 1).frame.offset, other_offsets[1]);
    ASSERT_EQ(validate_sequences(sheet), 0U) << "mask " << mask;

    ASSERT_TRUE(edit_frames(sheet, 1, FramePick{}, FrameEdit{}.set(FrameField::kBaseline, 6), scratch).ok);
    EXPECT_EQ(sheet.sequences[1].count, 1U) << "mask " << mask;
    EXPECT_EQ(sheet.offsets.size(), kFrames + 4);
    for (std::size_t i = 0; i < kFrames; ++i)
    {
      EXPECT_EQ(facts(sheet, "it", i).frame.offset, offsets[i]) << "mask " << mask << " frame " << i;
    }
    ASSERT_EQ(validate_sequences(sheet), 0U) << "mask " << mask;
  }
  memory::destroy(scratch);
}

TEST_F(LevelModel, AMotionComesBackToWhereItStarted)
{
  const auto path = [](const FrameMotion& motion) {
    std::vector<std::pair<float, float>> out;
    for (int i = 0; i < motion.frames; ++i)
    {
      const FrameOffset at = motion_offset(motion, static_cast<std::size_t>(i));
      out.emplace_back(at.x, at.y);
    }
    return out;
  };
  using Path = std::vector<std::pair<float, float>>;
  // As far to the other side as to the one it is given
  EXPECT_EQ(path({.path = MotionPath::kSway, .frames = 4, .x = 0, .y = -3}), (Path{{0, 0}, {0, -3}, {0, 0}, {0, 3}}));
  // Never past where it started
  EXPECT_EQ(
    path({.path = MotionPath::kHop, .frames = 4, .x = 0, .y = -10}), (Path{{0, 0}, {0, -7}, {0, -10}, {0, -7}}));
  EXPECT_EQ(
    path({.path = MotionPath::kCircle, .frames = 4, .x = 5, .y = -2}), (Path{{0, -2}, {5, 0}, {0, 2}, {-5, 0}}));
  for (const MotionPath kind : {MotionPath::kSway, MotionPath::kHop, MotionPath::kCircle})
  {
    for (const bool whole : {true, false})
    {
      const FrameMotion motion{.path = kind, .frames = 7, .x = 3.3F, .y = -4.7F, .whole = whole};
      for (std::size_t i = 0; i < 7; ++i)
      {
        const FrameOffset at = motion_offset(motion, i);
        EXPECT_LE(std::abs(at.x), whole ? 4.0F : 3.3F);
        EXPECT_LE(std::abs(at.y), whole ? 5.0F : 4.7F);
        if (whole)
        {
          EXPECT_EQ(at, (FrameOffset{std::round(at.x), std::round(at.y)}));
        }
        // Written to a file, a negative zero is "-0.0"
        EXPECT_FALSE(at.x == 0.0F and std::signbit(at.x));
        EXPECT_FALSE(at.y == 0.0F and std::signbit(at.y));
        // Played over and over, it goes on from the last frame to the first as from any to the next
        if (kind != MotionPath::kHop)
        {
          EXPECT_EQ(motion_offset(motion, i + 7), at);
        }
      }
    }
  }
  EXPECT_EQ(motion_offset({.frames = 0}, 0), FrameOffset{});
}

TEST_F(LevelModel, APickIsFoundInAnimationsOfOtherLengths)
{
  // Every frame is every frame, however many there are
  EXPECT_TRUE(FramePick{}.has(8, 9));
  EXPECT_FALSE(FramePick{}.has(9, 9));

  // By number: the ones an animation is too short for are not there, and no others stand in
  const FramePick last_two = pick_of(6, {4, 5});
  EXPECT_TRUE(last_two.has(4, 9));
  EXPECT_FALSE(last_two.has(8, 9));
  for (std::size_t i = 0; i < 4; ++i)
  {
    EXPECT_FALSE(last_two.has(i, 4));
  }

  // Stretched: the first is the first and the last is the last, in one longer and one shorter
  const FramePick ends = pick_of(6, {0, 5}, FrameAlign::kStretch);
  for (const std::size_t count : {2U, 4U, 6U, 9U, 37U})
  {
    EXPECT_TRUE(ends.has(0, count)) << count;
    EXPECT_TRUE(ends.has(count - 1, count)) << count;
  }
  EXPECT_FALSE(ends.has(1, 4));
  EXPECT_FALSE(ends.has(4, 9));
  // Nothing picked is ever without a counterpart, even in a single frame
  for (std::size_t i = 0; i < 6; ++i)
  {
    for (std::size_t count = 1; count < 12; ++count)
    {
      std::size_t found = 0;
      for (std::size_t j = 0; j < count; ++j)
      {
        found += pick_of(6, {i}, FrameAlign::kStretch).has(j, count) ? 1 : 0;
      }
      EXPECT_GE(found, 1U) << "frame " << i << " of 6 in " << count;
    }
  }
  // Said again of another length, it picks the same frames there
  const FramePick again = repick(ends, 9);
  EXPECT_EQ(again.length, 9U);
  for (std::size_t i = 0; i < 9; ++i)
  {
    EXPECT_EQ(again.has(i, 9), ends.has(i, 9)) << i;
  }
}

TEST_F(LevelModel, SortingIsTakenAwayAndGivenBack)
{
  memory::Arena scratch;
  memory::create(scratch, 1 << 20, "scratch");
  SpriteSheet sheet{arena};
  const FrameGroup tree{.rect = {0, 0, 80, 112}, .sorting = {-32, 32, -64, 32}, .has_sorting = true};
  ASSERT_NE(set_sequence(sheet, "tree", &tree, 1), kNoSequence);
  // One of the four leaves the others as they were
  ASSERT_TRUE(edit_frames(sheet, 0, FramePick{}, FrameEdit{}.set(FrameField::kBaseline, 40), scratch).ok);
  EXPECT_FLOAT_EQ(sheet.groups[0].sorting.x_offset_min, -32.0F);
  EXPECT_FLOAT_EQ(sheet.groups[0].sorting.y_offset_max, 40.0F);
  FrameEdit off;
  off.sorting = false;
  ASSERT_TRUE(edit_frames(sheet, 0, FramePick{}, off, scratch).ok);
  EXPECT_FALSE(sheet.groups[0].has_sorting);
  EXPECT_FLOAT_EQ(sheet.groups[0].sorting.x_offset_min, 0.0F);
  EXPECT_FALSE(edit_frames(sheet, 1, FramePick{}, off, scratch).ok);
  memory::destroy(scratch);
}

TEST_F(LevelModel, ASheetTooFullToCutAGridIsLeftAlone)
{
  memory::Arena scratch;
  memory::create(scratch, 8 << 20, "scratch");
  SpriteSheet sheet{arena};
  const FrameGroup grid{.layout = FrameLayout::kGrid, .rect = {0, 0, 8, 8}, .rows = 1, .cols = 6};
  auto filler = memory::make_vector<FrameGroup>(scratch, kMaxFrameGroups - 1, FrameGroup{.rect = {0, 0, 8, 8}});
  ASSERT_NE(set_sequence(sheet, "filler", filler.data(), filler.size()), kNoSequence);
  ASSERT_NE(set_sequence(sheet, "walk", &grid, 1), kNoSequence);
  const FrameEdit edit = FrameEdit{}.set(FrameField::kBaseline, 5);
  EXPECT_FALSE(edit_frames(sheet, 1, pick_of(6, {2}), edit, scratch).ok);
  EXPECT_EQ(sheet.groups.size(), kMaxFrameGroups);
  EXPECT_FALSE(sheet.groups.back().has_sorting);
  // Edited whole it needs no more room than it has
  EXPECT_TRUE(edit_frames(sheet, 1, FramePick{}, edit, scratch).ok);
  memory::destroy(scratch);
}

TEST_F(LevelModel, TheStemOfASequenceIsItsNameWithoutADirection)
{
  EXPECT_EQ(sequence_stem("red_walk_down"), "red_walk");
  EXPECT_EQ(sequence_stem("red_walk_down_right"), "red_walk");
  EXPECT_EQ(sequence_stem("red_walk_up_left"), "red_walk");
  EXPECT_EQ(sequence_stem("red_idle_tired"), "red_idle_tired");
  EXPECT_EQ(sequence_stem("breakdown"), "breakdown");
  EXPECT_EQ(sequence_stem("_down"), "_down");
}

// -------------------------------------------------------------------------------------------------
// Animation sets
// -------------------------------------------------------------------------------------------------

TEST_F(LevelModel, ABindingIsKeyedOnItsActionAndDirectionByName)
{
  AnimationSet set{arena};
  EXPECT_TRUE(set_binding(set, "Move", "Down", AnimationEntry{.frames = "red_walk_down"}));
  EXPECT_TRUE(set_binding(set, "Move", "Up", AnimationEntry{.frames = "red_walk_up"}));
  EXPECT_EQ(set.bindings.size(), 2U);
  // Binding a cell twice replaces it rather than adding a second answer for it
  EXPECT_TRUE(set_binding(set, "Move", "Down", AnimationEntry{.frames = "red_run_down"}));
  ASSERT_EQ(set.bindings.size(), 2U);
  const std::size_t down = find_binding(set, "Move", "Down");
  ASSERT_NE(down, kNoBinding);
  EXPECT_EQ(set.bindings[down].entry.frames, std::string_view{"red_run_down"});
  EXPECT_FALSE(set_binding(set, "", "Down", AnimationEntry{}));

  clear_binding(set, "Move", "Down");
  EXPECT_EQ(find_binding(set, "Move", "Down"), kNoBinding);
  EXPECT_NE(find_binding(set, "Move", "Up"), kNoBinding);
}

TEST_F(LevelModel, ASeasonPlaysItsOwnAnimationsAndTheRestAsAllYear)
{
  AnimationSet set{arena};
  set.kind = AnimationKind::kStatic;
  const auto played = [&set](std::string_view state, std::string_view season) {
    const std::size_t at = binding_in_season(set, state, "", season);
    return (at == kNoBinding) ? Name{} : set.bindings[at].entry.frames;
  };
  ASSERT_TRUE(set_binding(set, "Active", "", {.frames = "oak"}));
  ASSERT_TRUE(set_binding(set, "Inactive", "", {.frames = "oak_still"}));
  ASSERT_TRUE(set_binding(set, "Active", "", {.frames = "oak_bare"}, "winter"));
  EXPECT_EQ(set.bindings.size(), 3U);
  EXPECT_EQ(played("Active", ""), std::string_view{"oak"});
  EXPECT_EQ(played("Active", "summer"), std::string_view{"oak"});
  EXPECT_EQ(played("Active", "winter"), std::string_view{"oak_bare"});
  EXPECT_EQ(played("Inactive", "winter"), std::string_view{"oak_still"});
  EXPECT_EQ(played("Disabled", "winter"), std::string_view{});

  // One that names nothing says nothing
  ASSERT_TRUE(set_binding(set, "Inactive", "", {}, "winter"));
  EXPECT_EQ(played("Inactive", "winter"), std::string_view{"oak_still"});

  clear_binding(set, "Active", "", "winter");
  EXPECT_EQ(played("Active", "winter"), std::string_view{"oak"});
  EXPECT_NE(find_binding(set, "Active", ""), kNoBinding);
}

TEST_F(LevelModel, TheActionVocabularyMatchesGfts)
{
  // These are the keys of a gft animation file, so they are gft's names verbatim; a build of lvl
  // that drifts from gft/game/include/gft/game/action.hpp writes a file gft reads nothing from
  EXPECT_EQ(kActionNames.front(), "Idle");
  EXPECT_EQ(kActionNames.back(), "Swing2MeleeWeapon1");
  EXPECT_EQ(name_index(kActionNames, "Move"), 2U);
  EXPECT_EQ(name_index(kActionNames, "Swim"), kActionNames.size());
  EXPECT_EQ(name_index(kDirectionNames, "DownLeft"), 7U);
  EXPECT_EQ(kDirectionSuffixes[name_index(kDirectionNames, "DownLeft")], "down_left");
  EXPECT_EQ(name_index(kActivityNames, "TransitionToActive"), 2U);

  AnimationSet set{arena};
  ASSERT_TRUE(set_binding(set, "Move", "Down", AnimationEntry{}));
  ASSERT_TRUE(set_binding(set, "Swim", "Down", AnimationEntry{}));
  EXPECT_TRUE(known_binding(set, set.bindings[0]));
  EXPECT_FALSE(known_binding(set, set.bindings[1]));
  // A static set is keyed on the activity states instead, with no direction at all
  set.kind = AnimationKind::kStatic;
  ASSERT_TRUE(set_binding(set, "Active", "", AnimationEntry{}));
  EXPECT_TRUE(known_binding(set, set.bindings[2]));
  EXPECT_FALSE(known_binding(set, set.bindings[0]));
}

TEST(FloatingText, BreaksLinesWhereTheGameDoes)
{
  struct Placed
  {
    std::string_view word;
    float x;
    int line;
  };
  const auto lay_out = [](std::string_view text) {
    std::vector<Placed> out;
    lay_out_floating_text(text, [&out](std::string_view word, float x, float y) {
      out.push_back(Placed{word, x, static_cast<int>(std::lround(y / kFloatingTextLine))});
    });
    return out;
  };
  EXPECT_TRUE(lay_out("").empty());

  // A blank line is one, and 26 letters fit on a line: "Beyond this door is another" is 27
  const auto door = lay_out("To those reading:\n\nBeyond this door is another level.");
  ASSERT_EQ(door.size(), 9U);
  EXPECT_EQ(door[2].word, "reading:");
  EXPECT_EQ(door[2].line, 0);
  EXPECT_EQ(door[3].word, "Beyond");
  EXPECT_EQ(door[3].line, 2);
  EXPECT_EQ(door[3].x, door[0].x);
  EXPECT_EQ(door[6].word, "is");
  EXPECT_EQ(door[6].line, 2);
  EXPECT_EQ(door[7].word, "another");
  EXPECT_EQ(door[7].line, 3);
  EXPECT_EQ(door[7].x, door[0].x);
  EXPECT_FLOAT_EQ(door[1].x - door[0].x, 3.0F * kFloatingTextAdvance);

  // A word too long for any line is on one by itself, and nothing is lost past the bottom of the box
  const auto tall = lay_out("a abcdefghijklmnopqrstuvwxyzabcdefgh b\n\n\n\n\n\n\nend");
  ASSERT_EQ(tall.size(), 4U);
  EXPECT_EQ(tall[1].line, 1);
  EXPECT_EQ(tall[2].line, 2);
  EXPECT_EQ(tall[3].line, 9);
}

TEST(FloatingText, FindsWhatTheGameHasNoLetterFor)
{
  EXPECT_EQ(find_undrawable(""), std::string_view::npos);
  EXPECT_EQ(find_undrawable("One line,\nand ~another~ (really)!"), std::string_view::npos);
  EXPECT_EQ(find_undrawable("caf\xC3\xA9"), 3U);
  EXPECT_EQ(find_undrawable("a\tb"), 1U);
}

TEST(LightFlicker, TakesAwayUpToTheAmountAndNoMore)
{
  EXPECT_EQ(LightData{}.flicker, 0.0F) << "a new light is steady";
  for (const float flicker : {0.0F, 0.25F, 1.0F, 7.0F, -1.0F})
  {
    const float depth = std::clamp(flicker, 0.0F, 1.0F);
    float lowest = 1.0F;
    float highest = 0.0F;
    float largest_step = 0.0F;
    // From the start, and as smoothly after a week of running
    for (const double start : {0.0, 604800.0})
    {
      float last = light_flicker(flicker, 7, start);
      for (int frame = 1; frame < 6000; ++frame)
      {
        const float shown = light_flicker(flicker, 7, start + frame / 60.0);
        lowest = std::min(lowest, shown);
        highest = std::max(highest, shown);
        largest_step = std::max(largest_step, std::abs(shown - last));
        last = shown;
      }
    }
    EXPECT_GE(lowest, 1.0F - depth) << flicker;
    EXPECT_LE(highest, 1.0F) << flicker;
    // It uses nearly all it is given, and never jumps across it from one frame to the next
    EXPECT_LE(lowest, 1.0F - 0.9F * depth) << flicker;
    EXPECT_GE(highest, 1.0F - 0.1F * depth) << flicker;
    EXPECT_LE(largest_step, 0.2F * depth) << flicker;
  }
}

TEST(LightFlicker, LightsFlickerApart)
{
  float apart = 0.0F;
  for (int frame = 0; frame < 600; ++frame)
  {
    const double at = frame / 60.0;
    EXPECT_EQ(light_flicker(0.5F, 1, at), light_flicker(0.5F, 1, at));
    apart = std::max(apart, std::abs(light_flicker(0.5F, 1, at) - light_flicker(0.5F, 2000, at)));
  }
  EXPECT_GT(apart, 0.2F);
  // gft's atmosphere_test holds its own to the same number, so that the game looks as the viewport does
  EXPECT_NEAR(light_flicker(0.5F, 1234, 12.5), 0.925095F, 1e-5F);
}
