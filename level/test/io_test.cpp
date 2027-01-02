// C++ Standard Library
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <new>
#include <set>
#include <string>
#include <tuple>
#include <vector>

// GTest
#include <gtest/gtest.h>

// LVL
#include "lvl/core/file.hpp"
#include "lvl/core/grid_blob.hpp"
#include "lvl/level/io.hpp"
#include "lvl/project/project.hpp"

using namespace lvl;
using namespace lvl::level;

namespace
{

constexpr std::size_t kWorkers = 4;

class LevelIo : public ::testing::Test
{
protected:
  void SetUp() override
  {
    memory::create(root, 512UL << 20, "root");
    memory::push(root, doc_a, 64UL << 20, "doc_a");
    memory::push(root, doc_b, 64UL << 20, "doc_b");
    memory::push(root, proj_a, 8UL << 20, "proj_a");
    memory::push(root, proj_b, 8UL << 20, "proj_b");
    pr_a = new (pr_a_storage) project::Project{proj_a};
    pr_b = new (pr_b_storage) project::Project{proj_b};
    for (std::size_t w = 0; w < kWorkers; ++w)
    {
      memory::push(root, workers[w].json, 16UL << 20, "json");
      memory::push(root, workers[w].scratch, 16UL << 20, "scratch");
    }
    // Deliberately not wired into the context: most tests exercise the fallback, worker 0's scratch
    memory::push(root, shared, 128UL << 20, "io-shared");
    ctx = IoContext{.workers = workers.data(), .worker_count = kWorkers, .progress = &progress};
  }

  void TearDown() override
  {
    pr_a->~Project();
    pr_b->~Project();
    memory::destroy(root);
  }

  static std::string temp(const char* name) { return std::string{::testing::TempDir()} + name; }

  /// A level using every feature, and the project data it draws on
  void populate(project::Project& project, Level& level)
  {
    // The fixture's projects outlive the local Levels, and some tests populate twice in a loop;
    // everything below appends, so start from an empty project rather than adding to the last one
    project::reset(project);
    create_default(
      level,
      Settings{
        .name = "meadow", .extents = {37, 23}, .cell_width = 16, .cell_height = 16, .seed = 99, .weather_cell = 3});
    // A fresh project starts with one "default" season; this level wants its own two
    project.seasons.clear();
    project.seasons.push_back(Season{.name = "summer"});
    project.seasons.push_back(Season{
      .name = "winter",
      .duration_days = 45,
      .temperature = -5.0F,
      .snow_below = 1.5F,
      .thaw_above = 8.0F,
      .tint = {200, 220, 255, 255}});
    const SemanticId road = project::intern_semantic(project, "road");
    project.semantics[road].color = {120, 100, 80, 255};
    const MaterialId snow = project::intern_material(project, "snow");
    project.materials[snow].friction = 0.3F;
    // A few of the things a material has a sound for, the last of them among them, and the rest left to the game
    set_material_sound(project.materials[snow], MaterialEvent::kWalking, "assets/audio/crunch.ogg");
    sound_of(project.materials[snow], MaterialEvent::kWalking).pitch = 0.9F;
    set_material_sound(project.materials[snow], MaterialEvent::kCollisionSoft, "assets/audio/thud.ogg");
    sound_of(project.materials[snow], MaterialEvent::kCollisionSoft).volume = 25.0F;
    set_material_sound(project.materials[snow], MaterialEvent::kOpenPortal, "assets/audio/creak.ogg");
    set_material_sound(project.materials[snow], MaterialEvent::kMeleeWeapon1Swing2, "assets/audio/swish.ogg");
    const MaterialId grass = project::intern_material(project, "grass");

    const TileSetId id = project::add_tileset(project, "forest");
    TileSet& ts = project.tilesets[id];
    ts.image = "assets/forest.png";
    ts.slice = SliceParams{.tile_width = 16, .tile_height = 16, .spacing_x = 1, .spacing_y = 1};
    ts.image_width = 16 * 8 + 7;
    ts.image_height = 16 * 4 + 3;
    reslice(ts);
    ts.tiles[3] = TileInfo{
      .name = "rock", .semantic = road, .material = grass, .collision = collision::kSolid | collision::kSightBlocker};
    ts.tiles[4].hidden = true;
    ts.tiles[4].scatter_weight = 0.25F;
    // A tile whose object continues two rows below it, so the baseline travels
    ts.tiles[5].y_sort_offset = 32;
    // The row of that object that lies flat on the ground, drawn under the game's objects
    ts.tiles[7].beneath = true;
    // And one whose ground was CUT OUT of it into a tile of its own, which is the commoner case:
    // the tile still draws the thing standing up, tile 12 draws the ground it stands on
    ts.tiles[6].beneath_tile = 12;
    // And one that snow does not stay on all of
    ts.tiles[2].accumulation_mask = 13;
    // A cycle of three frames, and a two-frame one beside it, so a file carrying cycles of
    // different lengths comes back with each its own length
    const TileIndex waves[] = {4, 5, 6};
    set_animation(ts, waves, 3);
    const TileIndex flowers[] = {9, 10};
    set_animation(ts, flowers, 2);
    ts.properties.push_back(TileProperty{.tile = 3, .key = "damage", .value = "2"});
    set_seasonal_variant(ts, SeasonalVariant{.tile = 3, .season = "winter", .alternate = 11, .material = snow});
    // Two tile groups, the second with holes where its bounding box is not part of the thing
    const TileIndex house[] = {8, 9, 16, 17};
    const TileIndex tree[] = {kNoTileIndex, 5, kNoTileIndex, 12, 13, 14};
    ASSERT_EQ(set_group(ts, "house", Extents{2, 2}, house), 0);
    ASSERT_EQ(set_group(ts, "tree", Extents{3, 2}, tree), 1);
    // One filed under a folder and one at the top level, so both shapes travel
    ts.groups[1].folder = "nature/trees";

    auto& height = plane<ScalarGrid>(level.layers[0]);
    for (std::size_t i = 0; i < height.values.size(); ++i)
    {
      height.values[i] = static_cast<float>(i % 97) / 97.0F + 0.123456789F;
    }
    auto& ground = plane<TileGrid>(level.layers[1]);
    for (std::size_t i = 0; i < ground.values.size(); ++i)
    {
      ground.values[i] = (i % 5 == 0) ? kEmptyTile : TileRef{id, static_cast<TileIndex>(i % ts.tiles.size())};
    }
    // A canopy layer draws among the game's objects; the ground under it does not, so both
    // states of the flag travel through every round trip
    level.layers[1].z_sorted = true;
    // One layer runs its tiles' cycles and the ground under it does not, so both states of the
    // rate travel too -- and a fractional rate, since it is a float rather than a frame count
    level.layers[1].animation_fps = 2.5F;
    plane<MaskGrid>(level.layers[3]).at(4, 5) = collision::kSolid;
    const auto water = add_layer(level, LayerKind::kWater, "rivers");
    plane<ScalarGrid>(level.layers[water]).at(1, 2) = 0.5F;
    level.layers[water].preview = Preview::kHeat;
    // What the weather starts with, one of them shown and the others not
    const auto falling = add_layer(level, LayerKind::kHumidity, "rain to begin with");
    plane<ScalarGrid>(level.layers[falling]).at(3, 3) = 1.75F;
    const auto lying = add_layer(level, LayerKind::kAccumulation, "snow to begin with");
    level.layers[lying].visible = false;
    plane<ScalarGrid>(level.layers[lying]).at(20, 9) = 0.4F;
    const auto soaked = add_layer(level, LayerKind::kMoisture, "bog");
    level.layers[soaked].visible = false;
    plane<ScalarGrid>(level.layers[soaked]).at(36, 22) = 0.001F;
    const auto sem = add_layer(level, LayerKind::kSemantic, "semantics");
    plane<IdGrid>(level.layers[sem]).at(2, 2) = road;
    const auto lvls = add_layer(level, LayerKind::kLevel, "levels");
    plane<IdGrid>(level.layers[lvls]).at(3, 1) = 4;

    project.rules[0].wfc.name = "forest rules";
    level.rules = "forest rules";
    const WfcTileId a = add_tile(project.rules[0].wfc, TileRef{id, 1});
    const WfcTileId b = add_tile(project.rules[0].wfc, TileRef{id, 2});
    project.rules[0].wfc.tiles[b] = WfcTile{
      .tile = {id, 2},
      .weight = 3.0F,
      .height_min = 0.2F,
      .height_max = 0.6F,
      .water = WaterRule::kShore,
      .semantic = road};
    set_allowed(project.rules[0].wfc, a, b, Direction::kNorth, true);
    set_allowed(project.rules[0].wfc, a, a, Direction::kEast, true);
    set_allowed(project.rules[0].wfc, a, b, Direction::kNorthWest, true);
    project.rules[0].wfc.diagonals = true;

    // Auto-tiling terrains: a nine-slice blob and a side-only one
    AutoTerrain& shore =
      project.rules[0].auto_tiles.terrains[add_terrain(project.rules[0].auto_tiles, *project.arena, "shore")];
    shore.expand = 1;
    set_variant(shore, kAllNeighbors, TileRef{id, 3});
    set_variant(
      shore, mask_of(Direction::kEast) | mask_of(Direction::kSouth) | mask_of(Direction::kSouthEast), TileRef{id, 4});
    AutoTerrain& road_tiles =
      project.rules[0].auto_tiles.terrains[add_terrain(project.rules[0].auto_tiles, *project.arena, "road")];
    road_tiles.neighborhood = Neighborhood::kSides;
    road_tiles.expand = 0;
    set_variant(road_tiles, kSideNeighbors, TileRef{id, 1});

    // Height-step terrains: a band of levels each, with their eighteen tiles
    StepTerrain& low = project.rules[0].steps.terrains[add_step_terrain(project.rules[0].steps, "lowland")];
    low.level_lo = 0;
    low.level_hi = 1;
    for (std::size_t i = 0; i < kStepTypeCount; ++i)
    {
      low.tiles[i] = TileRef{id, static_cast<TileIndex>(i % 5)};
    }
    StepTerrain& high = project.rules[0].steps.terrains[add_step_terrain(project.rules[0].steps, "highland")];
    high.level_lo = 2;
    high.level_hi = 7;
    high.tiles[static_cast<std::size_t>(StepType::kFlat)] = TileRef{id, 2};

    create_portal(
      level.registry,
      "cave",
      {3, 4},
      {2, 1},
      Portal{
        .target_level = "cave",
        .target_portal = "exit",
        .exit = Direction::kWest,
        .interact = true,
        .arrival_offset = {-1.5F, 0.25F},
        .door = "cave_door"});
    // One that is come out of in the middle and has no door, as all were before 0.24
    create_portal(level.registry, "plain", {6, 6}, {1, 1}, Portal{});
    create_marker(level.registry, "spawn", "player", {10.5F, 11.25F});
    // Two regions that deliberately overlap -- a catch-all and a box inside it -- because the game
    // mixes them by proximity rather than choosing one, which is why they are not cell semantics
    const Entity outer = create_region(
      level.registry,
      "overworld",
      {0, 0},
      {37, 23},
      Region{
        .biome = "temperate",
        // The pattern the region follows, by name: the project holds the pattern itself
        .weather = "coastal_storms",
        .delay = {.wet = 0.1F, .time_s = 0.25F, .feedback = 0.3F},
        .reverb = {.wet = 0.2F, .room_size = 0.4F, .damping = 0.6F}});
    // The temple names none, which is the ordinary case: most of a map is not raining
    const Entity temple = create_region(level.registry, "temple", {4, 5}, {6, 3}, Region{.biome = "temple"});
    create_region_track(
      level.registry, outer, RegionTrack{.track = "assets/audio/meadow_day.ogg", .season = "summer", .level = 0.8F});
    // An empty season means every season, which is how always-on ambience is said once
    create_region_track(
      level.registry,
      outer,
      RegionTrack{.track = "assets/audio/wind.ogg", .day_night = DayNight::kNight, .level = 0.35F});
    // Winter follows a pattern of its own here, so the overworld's own field covers every other
    // season -- two patterns reused rather than a third holding both their tiers
    create_region_weather(level.registry, outer, "winter", "blizzards");
    // The temple deliberately has no tracks and no per-season weather of its own, so a region with
    // neither round-trips too (and writes no "weather_by_season" key at all)
    (void)temple;
    const GraphId g0 = add_graph(level, "roads", GraphKind::kRoad);
    const GraphId g1 = add_graph(level, "guards", GraphKind::kPatrol);
    const Entity n0 = create_path_node(level.registry, g0, {0, 0});
    const Entity n1 = create_path_node(level.registry, g0, {5, 0});
    const Entity n2 = create_path_node(level.registry, g1, {1, 1});
    const Entity n3 = create_path_node(level.registry, g1, {2, 2});
    level.registry.get<PathNode>(n3).wait = 4.0F;
    create_path_edge(level.registry, n0, n1, 2.0F, false);
    create_path_edge(level.registry, n2, n3);
  }

  /// A level whose layers are each too big for one worker's arenas
  void populate_big(project::Project& project, Level& level)
  {
    project::reset(project);
    create_default(level, Settings{.name = "big", .extents = {1280, 1280}, .cell_width = 8, .cell_height = 8});
    const TileSetId id = project::add_tileset(project, "forest");
    TileSet& ts = project.tilesets[id];
    ts.slice = SliceParams{.tile_width = 8, .tile_height = 8};
    ts.image_width = 8 * 16;
    ts.image_height = 8 * 16;
    reslice(ts);
    auto& height = plane<ScalarGrid>(level.layers[0]);
    auto& ground = plane<TileGrid>(level.layers[1]);
    for (std::size_t i = 0; i < height.values.size(); ++i)
    {
      height.values[i] = static_cast<float>(i % 7919) * 0.1234567F;
      ground.values[i] = TileRef{id, static_cast<TileIndex>(i % ts.tiles.size())};
    }
  }

  /// The two files hold the same bytes
  void expect_same_file(const std::string& a_path, const std::string& b_path)
  {
    memory::Scope scope{shared};
    char* a = nullptr;
    char* b = nullptr;
    std::size_t na = 0;
    std::size_t nb = 0;
    ASSERT_TRUE(file::read(a_path.c_str(), shared, a, na).ok);
    ASSERT_TRUE(file::read(b_path.c_str(), shared, b, nb).ok);
    EXPECT_EQ(std::string_view(a, na), std::string_view(b, nb));
  }

  static void expect_equal_layers(const Level& a, const Level& b)
  {
    ASSERT_EQ(a.layers.size(), b.layers.size());
    for (std::size_t i = 0; i < a.layers.size(); ++i)
    {
      const Layer& la = a.layers[i];
      const Layer& lb = b.layers[i];
      EXPECT_EQ(la.name, lb.name);
      EXPECT_EQ(la.kind, lb.kind);
      EXPECT_EQ(la.visible, lb.visible);
      EXPECT_EQ(la.z_sorted, lb.z_sorted);
      EXPECT_FLOAT_EQ(la.animation_fps, lb.animation_fps);
      EXPECT_EQ(la.preview, lb.preview);
      EXPECT_FLOAT_EQ(la.opacity, lb.opacity);
      std::visit(
        [&lb](const auto& ga) {
          using G = std::decay_t<decltype(ga)>;
          const auto& gb = std::get<G>(lb.data);
          ASSERT_EQ(ga.values.size(), gb.values.size());
          for (std::size_t k = 0; k < ga.values.size(); ++k)
          {
            ASSERT_EQ(ga.values[k], gb.values[k]) << "cell " << k;
          }
        },
        la.data);
    }
  }

  static void expect_equal(const project::Project& pa, const Level& a, const project::Project& pb, const Level& b)
  {
    EXPECT_EQ(a.settings.name, b.settings.name);
    EXPECT_EQ(a.settings.extents, b.settings.extents);
    EXPECT_EQ(a.settings.seed, b.settings.seed);
    EXPECT_EQ(b.settings.weather_cell, a.settings.weather_cell);
    // Which rule set the level uses, which a standalone file says through the rules it carries
    EXPECT_EQ(a.rules, b.rules);
    ASSERT_EQ(pa.semantics.size(), pb.semantics.size());
    ASSERT_EQ(pa.materials.size(), pb.materials.size());
    for (std::size_t i = 0; i < pa.materials.size(); ++i)
    {
      EXPECT_EQ(pa.materials[i].name, pb.materials[i].name);
      EXPECT_FLOAT_EQ(pa.materials[i].friction, pb.materials[i].friction);
      for (std::size_t e = 0; e < kMaterialEventCount; ++e)
      {
        EXPECT_EQ(pa.materials[i].sounds[e].sound, pb.materials[i].sounds[e].sound);
        EXPECT_FLOAT_EQ(pa.materials[i].sounds[e].volume, pb.materials[i].sounds[e].volume);
        EXPECT_FLOAT_EQ(pa.materials[i].sounds[e].pitch, pb.materials[i].sounds[e].pitch);
        EXPECT_EQ(pa.materials[i].sounds[e].loop, pb.materials[i].sounds[e].loop);
      }
    }
    EXPECT_EQ(pa.semantics[1].color, pb.semantics[1].color);
    ASSERT_EQ(pa.seasons.size(), pb.seasons.size());
    EXPECT_EQ(pa.seasons[1].name, pb.seasons[1].name);
    EXPECT_FLOAT_EQ(pa.seasons[1].temperature, pb.seasons[1].temperature);
    EXPECT_EQ(pa.seasons[1].tint, pb.seasons[1].tint);
    EXPECT_FLOAT_EQ(pa.seasons[1].snow_below, pb.seasons[1].snow_below);
    EXPECT_FLOAT_EQ(pa.seasons[1].thaw_above, pb.seasons[1].thaw_above);

    ASSERT_EQ(pa.tilesets.size(), pb.tilesets.size());
    const TileSet& ta = pa.tilesets[0];
    const TileSet& tb = pb.tilesets[0];
    EXPECT_EQ(ta.image, tb.image);
    EXPECT_EQ(ta.slice.spacing_x, tb.slice.spacing_x);
    ASSERT_EQ(ta.tiles.size(), tb.tiles.size());
    EXPECT_EQ(tb.tiles[3].name, ta.tiles[3].name);
    EXPECT_EQ(tb.tiles[3].semantic, ta.tiles[3].semantic);
    EXPECT_EQ(tb.tiles[3].material, ta.tiles[3].material);
    EXPECT_EQ(tb.tiles[3].collision, ta.tiles[3].collision);
    EXPECT_TRUE(tb.tiles[4].hidden);
    EXPECT_FLOAT_EQ(tb.tiles[4].scatter_weight, 0.25F);
    EXPECT_FLOAT_EQ(tb.tiles[3].scatter_weight, 1.0F);
    EXPECT_EQ(tb.tiles[5].y_sort_offset, 32);
    EXPECT_TRUE(tb.tiles[7].beneath);
    EXPECT_FALSE(tb.tiles[5].beneath);
    EXPECT_EQ(tb.tiles[6].beneath_tile, 12);
    EXPECT_EQ(tb.tiles[2].accumulation_mask, 13);
    EXPECT_EQ(tb.tiles[6].accumulation_mask, kNoTileIndex);
    ASSERT_EQ(tb.animations.size(), 2UL);
    const TileAnimation* waves_back = find_animation(tb, 4);
    ASSERT_NE(waves_back, nullptr);
    ASSERT_EQ(waves_back->count, 3);
    EXPECT_EQ(waves_back->frames[1], 5);
    EXPECT_EQ(waves_back->frames[2], 6);
    // One counter drives cycles of different lengths, and each wraps on its own
    EXPECT_EQ(animation_frame(tb, 4, 4), 5);
    EXPECT_EQ(animation_frame(tb, 9, 4), 9);
    EXPECT_EQ(animation_frame(tb, 9, 5), 10);
    // A tile with no cycle is itself at every frame, which is what makes it safe per cell
    EXPECT_EQ(animation_frame(tb, 3, 7), 3);
    EXPECT_EQ(tb.tiles[5].beneath_tile, kNoTileIndex) << "a tile with nothing split out of it";
    EXPECT_EQ(tb.tiles[3].y_sort_offset, 0);
    ASSERT_EQ(tb.properties.size(), 1UL);
    EXPECT_EQ(tb.properties[0].value, ta.properties[0].value);
    EXPECT_EQ(seasonal_tile(tb, 3, "winter"), 11);
    EXPECT_EQ(seasonal_material(tb, 3, "winter"), seasonal_material(ta, 3, "winter"));
    // Tile groups, with the cell table they span packed in the order they are listed
    ASSERT_EQ(tb.groups.size(), 2UL);
    EXPECT_EQ(tb.groups[0].name, std::string_view{"house"});
    EXPECT_TRUE(tb.groups[0].folder.empty());
    EXPECT_EQ(tb.groups[1].folder, std::string_view{"nature/trees"});
    EXPECT_EQ(tb.groups[1].size, (Extents{3, 2}));
    EXPECT_EQ(tb.group_cells.size(), ta.group_cells.size());
    EXPECT_EQ(validate_groups(const_cast<TileSet&>(tb)), 0UL);
    EXPECT_EQ(group_cell(tb, tb.groups[0], 1, 1), 17);
    EXPECT_EQ(group_cell(tb, tb.groups[1], 0, 0), kNoTileIndex);
    EXPECT_EQ(group_cell(tb, tb.groups[1], 1, 0), 5);
    EXPECT_EQ(group_cell(tb, tb.groups[1], 2, 1), 14);

    expect_equal_layers(a, b);

    EXPECT_EQ(pa.rules[0].wfc.name, pb.rules[0].wfc.name);
    ASSERT_EQ(pa.rules[0].wfc.tiles.size(), pb.rules[0].wfc.tiles.size());
    EXPECT_EQ(pb.rules[0].wfc.tiles[1].water, WaterRule::kShore);
    EXPECT_FLOAT_EQ(pb.rules[0].wfc.tiles[1].height_max, 0.6F);
    EXPECT_EQ(pb.rules[0].wfc.tiles[1].semantic, pa.rules[0].wfc.tiles[1].semantic);
    EXPECT_EQ(pa.rules[0].wfc.adjacency.size(), pb.rules[0].wfc.adjacency.size());
    EXPECT_TRUE(allowed(pb.rules[0].wfc, 0, 1, Direction::kNorth));
    EXPECT_TRUE(allowed(pb.rules[0].wfc, 1, 0, Direction::kSouthEast));
    EXPECT_FALSE(allowed(pb.rules[0].wfc, 0, 1, Direction::kSouthEast));
    EXPECT_TRUE(pb.rules[0].wfc.diagonals);

    ASSERT_EQ(pb.rules[0].auto_tiles.terrains.size(), 2UL);
    const AutoTerrain& shore = pb.rules[0].auto_tiles.terrains[0];
    EXPECT_EQ(shore.name, std::string_view{"shore"});
    EXPECT_EQ(shore.neighborhood, Neighborhood::kBlob);
    EXPECT_EQ(shore.expand, 1);
    ASSERT_EQ(shore.variants.size(), 2UL);
    EXPECT_EQ(resolve(shore, kAllNeighbors), (TileRef{0, 3}));
    EXPECT_EQ(
      resolve(shore, mask_of(Direction::kEast) | mask_of(Direction::kSouth) | mask_of(Direction::kSouthEast)),
      (TileRef{0, 4}));
    EXPECT_EQ(pb.rules[0].auto_tiles.terrains[1].neighborhood, Neighborhood::kSides);
    EXPECT_EQ(pb.rules[0].auto_tiles.terrains[1].expand, 0);
    EXPECT_EQ(terrain_of(pb.rules[0].auto_tiles, TileRef{0, 4}), 0U);

    const std::size_t lvls = find_layer(b, LayerKind::kLevel);
    ASSERT_LT(lvls, b.layers.size());
    EXPECT_EQ(b.layers[lvls].name, std::string_view{"levels"});
    EXPECT_EQ(plane<IdGrid>(b.layers[lvls]).at(3, 1), 4);

    ASSERT_EQ(pb.rules[0].steps.terrains.size(), 2UL);
    const StepTerrain& low = pb.rules[0].steps.terrains[0];
    EXPECT_EQ(low.name, std::string_view{"lowland"});
    EXPECT_EQ(low.level_lo, 0);
    EXPECT_EQ(low.level_hi, 1);
    for (std::size_t i = 0; i < kStepTypeCount; ++i)
    {
      EXPECT_EQ(low.tiles[i], (TileRef{0, static_cast<TileIndex>(i % 5)})) << "step tile " << i;
    }
    EXPECT_EQ(pb.rules[0].steps.terrains[1].level_hi, 7);
    // The slots the highland terrain never filled come back empty rather than as tile 0
    EXPECT_EQ(pb.rules[0].steps.terrains[1].tiles[static_cast<std::size_t>(StepType::kFlat)], (TileRef{0, 2}));
    EXPECT_TRUE(pb.rules[0].steps.terrains[1].tiles[static_cast<std::size_t>(StepType::kOutwardTop)].empty());
    EXPECT_EQ(step_terrain_at(pb.rules[0].steps, 5), 1);

    ASSERT_EQ(a.graphs.size(), b.graphs.size());
    EXPECT_EQ(b.graphs[1].kind, GraphKind::kPatrol);
    EXPECT_EQ(b.registry.view<PathNode>().size(), 4UL);
    EXPECT_EQ(b.registry.view<PathEdge>().size(), 2UL);
    bool found_wait = false;
    for (auto [e, node] : b.registry.view<PathNode>().each())
    {
      found_wait = found_wait or (node.graph == 1 and node.wait == 4.0F);
    }
    EXPECT_TRUE(found_wait);
    for (auto [e, edge] : b.registry.view<PathEdge>().each())
    {
      EXPECT_EQ(b.registry.get<PathNode>(edge.from).graph, b.registry.get<PathNode>(edge.to).graph);
    }
    const Entity cave = find_portal(b.registry, "cave");
    ASSERT_NE(cave, kNullEntity);
    EXPECT_EQ(b.registry.get<Portal>(cave).target_portal, std::string_view{"exit"});
    EXPECT_EQ(b.registry.get<Portal>(cave).exit, Direction::kWest);
    EXPECT_TRUE(b.registry.get<Portal>(cave).interact);
    EXPECT_FLOAT_EQ(b.registry.get<Extent>(cave).width, 2.0F);
    EXPECT_EQ(b.registry.get<Portal>(cave).arrival_offset.x, -1.5F);
    EXPECT_EQ(b.registry.get<Portal>(cave).arrival_offset.y, 0.25F);
    EXPECT_EQ(b.registry.get<Portal>(cave).door, std::string_view{"cave_door"});
    const Entity plain = find_portal(b.registry, "plain");
    ASSERT_NE(plain, kNullEntity);
    EXPECT_EQ(b.registry.get<Portal>(plain).arrival_offset.x, 0.0F);
    EXPECT_EQ(b.registry.get<Portal>(plain).arrival_offset.y, 0.0F);
    EXPECT_TRUE(b.registry.get<Portal>(plain).door.empty());
    EXPECT_EQ(b.registry.view<Marker>().size(), 1UL);

    ASSERT_EQ(b.registry.view<Region>().size(), 2UL);
    const Entity outer = find_region(b.registry, "overworld");
    const Entity temple = find_region(b.registry, "temple");
    ASSERT_NE(outer, kNullEntity);
    ASSERT_NE(temple, kNullEntity);
    EXPECT_EQ(b.registry.get<Region>(outer).biome, std::string_view{"temperate"});
    EXPECT_EQ(b.registry.get<Region>(outer).weather, std::string_view{"coastal_storms"});
    EXPECT_TRUE(b.registry.get<Region>(temple).weather.empty());
    EXPECT_FLOAT_EQ(b.registry.get<Region>(outer).delay.time_s, 0.25F);
    EXPECT_FLOAT_EQ(b.registry.get<Region>(outer).reverb.damping, 0.6F);
    EXPECT_FLOAT_EQ(b.registry.get<Position>(temple).x, 4.0F);
    EXPECT_FLOAT_EQ(b.registry.get<Extent>(temple).width, 6.0F);
    // The tracks came back under the region they belong to, and none under the one with none
    std::size_t outer_tracks = 0;
    std::size_t temple_tracks = 0;
    bool every_season = false;
    for (auto [e, track] : b.registry.view<RegionTrack>().each())
    {
      outer_tracks += (track.region == outer) ? 1 : 0;
      temple_tracks += (track.region == temple) ? 1 : 0;
      if (track.season.empty())
      {
        every_season = true;
        EXPECT_EQ(track.track, std::string_view{"assets/audio/wind.ogg"});
        EXPECT_EQ(track.day_night, DayNight::kNight);
        EXPECT_FLOAT_EQ(track.level, 0.35F);
      }
      else
      {
        EXPECT_EQ(track.season, std::string_view{"summer"});
        EXPECT_EQ(track.day_night, DayNight::kDay);
        EXPECT_FLOAT_EQ(track.level, 0.8F);
      }
    }
    EXPECT_EQ(outer_tracks, 2UL);
    EXPECT_EQ(temple_tracks, 0UL);
    // The season's own pattern came back under the region it belongs to, and beats the region's own
    // for that season alone
    ASSERT_EQ(b.registry.view<RegionWeather>().size(), 1UL);
    EXPECT_EQ(region_pattern(b.registry, outer, "winter"), std::string_view{"blizzards"});
    EXPECT_EQ(region_pattern(b.registry, outer, "summer"), std::string_view{"coastal_storms"});
    EXPECT_TRUE(region_pattern(b.registry, temple, "winter").empty());
    EXPECT_TRUE(every_season);
  }

  memory::Arena root;
  memory::Arena doc_a;
  memory::Arena doc_b;
  memory::Arena proj_a;
  memory::Arena proj_b;
  // The catalogs, seasons, tilesets and rule sets the levels draw on; one per document
  alignas(project::Project) unsigned char pr_a_storage[sizeof(project::Project)] = {};
  alignas(project::Project) unsigned char pr_b_storage[sizeof(project::Project)] = {};
  project::Project* pr_a = nullptr;
  project::Project* pr_b = nullptr;
  memory::Arena shared;
  std::array<IoWorker, kWorkers> workers;
  jobs::Progress progress;
  IoContext ctx;
};

}  // namespace

TEST_F(LevelIo, ProjectScopeLeavesTheSharedSectionsOutOfTheFile)
{
  Level original{doc_a};
  populate(*pr_a, original);
  const auto path = temp("scoped.json");
  const auto saved = save_level(path.c_str(), *pr_a, original, ctx, LevelScope::kProject);
  ASSERT_TRUE(saved.ok) << saved;

  memory::Scope scope{shared};
  char* text = nullptr;
  std::size_t size = 0;
  ASSERT_TRUE(file::read(path.c_str(), shared, text, size).ok);
  const std::string_view doc{text, size};
  // Every top-level key sits at two spaces of indent on a line of its own, which is what tells one
  // apart from the same word appearing as a value -- a layer really is named "semantics" below.
  const auto top_level_key = [](const char* key) { return "\n  \"" + std::string{key} + "\""; };
  // What the project owns is not in the level's file
  for (const auto* key : {"semantics", "materials", "seasons", "tilesets", "wfc", "auto_tiles", "steps"})
  {
    EXPECT_EQ(doc.find(top_level_key(key)), std::string_view::npos) << key << " should not be in a project-scope level";
  }
  // What the level owns still is
  for (const auto* key : {"settings", "paths", "portals", "markers", "layers"})
  {
    EXPECT_NE(doc.find(top_level_key(key)), std::string_view::npos) << key;
  }
}

TEST_F(LevelIo, ProjectScopeRoundTripsAgainstAProjectThatAlreadyHoldsTheSharedData)
{
  for (const char* name : {"scoped.json", "scoped.lvlb"})
  {
    Level original{doc_a};
    populate(*pr_a, original);
    const auto path = temp(name);
    ASSERT_TRUE(save_level(path.c_str(), *pr_a, original, ctx, LevelScope::kProject).ok);

    // The cells hold project ids, so the target project must already have what they name. Build it
    // the same way, which is what a manifest will do.
    Level loaded{doc_b};
    populate(*pr_b, loaded);
    const auto before_tilesets = pr_b->tilesets.size();
    const auto before_rule_tiles = pr_b->rules[0].wfc.tiles.size();

    const auto status = load_level(path.c_str(), *pr_b, loaded, ctx);
    ASSERT_TRUE(status.ok) << status;
    // The level came back
    EXPECT_EQ(loaded.settings.name, original.settings.name);
    ASSERT_EQ(loaded.layers.size(), original.layers.size());
    EXPECT_EQ(plane<TileGrid>(loaded.layers[1]).values, plane<TileGrid>(original.layers[1]).values);
    EXPECT_NE(find_portal(loaded.registry, "cave"), kNullEntity);
    EXPECT_EQ(loaded.registry.view<PathNode>().size(), original.registry.view<PathNode>().size());
    // And the project was left alone rather than reloaded from the level
    EXPECT_EQ(pr_b->tilesets.size(), before_tilesets);
    EXPECT_EQ(pr_b->rules[0].wfc.tiles.size(), before_rule_tiles);
  }
}

TEST_F(LevelIo, LoadingSaysWhichScopeTheFileWasWrittenIn)
{
  // The editor holds things derived from the shared sections -- decoded atlas images, textures,
  // tile colors -- so it has to know whether the file it just read replaced the project's tilesets
  // or left them alone. Which it is cannot be told from the name, so the loader reports it.
  for (const char* name : {"scope_said.json", "scope_said.lvlb"})
  {
    Level original{doc_a};
    populate(*pr_a, original);
    const auto path = temp(name);

    ASSERT_TRUE(save_level(path.c_str(), *pr_a, original, ctx, LevelScope::kStandalone).ok);
    Level loaded{doc_b};
    project::reset(*pr_b);
    LevelScope carried = LevelScope::kProject;
    ASSERT_TRUE(load_level(path.c_str(), *pr_b, loaded, ctx, &carried).ok);
    EXPECT_EQ(carried, LevelScope::kStandalone) << name;
    EXPECT_FALSE(pr_b->tilesets.empty()) << "a standalone file carries the tilesets it says it does";

    // Into the same document, which load_level resets: a second Level on this arena would be
    // rewound out from under the first
    ASSERT_TRUE(save_level(path.c_str(), *pr_a, original, ctx, LevelScope::kProject).ok);
    carried = LevelScope::kStandalone;
    ASSERT_TRUE(load_level(path.c_str(), *pr_b, loaded, ctx, &carried).ok);
    EXPECT_EQ(carried, LevelScope::kProject) << name;
  }
}

TEST_F(LevelIo, APortalTargetWrittenAsAPathBecomesTheMemberItNames)
{
  // What a file written before projects holds: the destination level as a path
  const auto path = temp("v1_portal.json");
  {
    Level source{doc_a};
    populate(*pr_a, source);
    ASSERT_NE(find_portal(source.registry, "cave"), kNullEntity);
    // A Name cannot hold a path, so write the file and then put one in it, as a v1 editor would
    ASSERT_TRUE(save_level(path.c_str(), *pr_a, source, ctx).ok);
  }
  {
    memory::Scope scope{shared};
    char* text = nullptr;
    std::size_t size = 0;
    ASSERT_TRUE(file::read(path.c_str(), shared, text, size).ok);
    std::string doc{text, size};
    const auto at = doc.find("\"target_level\": \"cave\"");
    ASSERT_NE(at, std::string::npos);
    doc.replace(at, std::strlen("\"target_level\": \"cave\""), "\"target_level\": \"levels/cavern.json\"");
    ASSERT_TRUE(file::write(path.c_str(), doc.data(), doc.size()).ok);
  }

  // A project that has the level as a member, under a name its file does not spell
  Level loaded{doc_b};
  project::reset(*pr_b);
  ASSERT_NE(project::add_level(*pr_b, "the cavern", "levels/cavern.json"), project::kNoLevel);
  ASSERT_TRUE(load_level(path.c_str(), *pr_b, loaded, ctx).ok);
  const Entity door = find_portal(loaded.registry, "cave");
  ASSERT_NE(door, kNullEntity);
  EXPECT_EQ(loaded.registry.get<Portal>(door).target_level, std::string_view{"the cavern"});
  EXPECT_EQ(
    project::portal_link(*pr_b, "the cavern", loaded.registry.get<Portal>(door).target_portal.view()),
    project::LinkState::kUnknownPortal)
    << "the member has no portal names yet, which is what a project that has never saved it knows";
}

TEST_F(LevelIo, APortalTargetThatNamesNoMemberKeepsAStemAndIsNotAnError)
{
  const auto path = temp("dangling_portal.json");
  Level source{doc_a};
  populate(*pr_a, source);
  ASSERT_TRUE(save_level(path.c_str(), *pr_a, source, ctx).ok);

  // No project member of that name at all: the file still loads, and the target is kept as
  // something the user can see and fix rather than silently dropped
  Level loaded{doc_b};
  project::reset(*pr_b);
  const auto status = load_level(path.c_str(), *pr_b, loaded, ctx);
  ASSERT_TRUE(status.ok) << status;
  const Entity door = find_portal(loaded.registry, "cave");
  ASSERT_NE(door, kNullEntity);
  EXPECT_EQ(loaded.registry.get<Portal>(door).target_level, std::string_view{"cave"});
  EXPECT_EQ(project::portal_link(*pr_b, "cave", "exit"), project::LinkState::kUnknownLevel);
}

TEST_F(LevelIo, AProjectScopeLevelNamesTheRuleSetItUses)
{
  for (const char* name : {"which_rules.json", "which_rules.lvlb"})
  {
    Level original{doc_a};
    populate(*pr_a, original);
    // A second set, as a project whose levels differ by biome has
    const std::size_t cave = project::add_rules(*pr_a, "cave rules");
    add_tile(pr_a->rules[cave].wfc, TileRef{0, 1});
    original.rules = "cave rules";

    const auto path = temp(name);
    ASSERT_TRUE(save_level(path.c_str(), *pr_a, original, ctx, LevelScope::kProject).ok);

    // The target project holds the sets at other indices than the one that wrote the file, so
    // resolving by name is what makes the level's cells tile with the rules it was drawn with
    Level loaded{doc_b};
    project::reset(*pr_b);
    project::add_tileset(*pr_b, "forest");
    project::intern_rules(*pr_b, "forest rules");
    const std::size_t cave_b = project::intern_rules(*pr_b, "cave rules");
    ASSERT_NE(cave_b, cave);
    ASSERT_EQ(project::find_rules(*pr_b, "cave rules"), cave_b);

    const auto status = load_level(path.c_str(), *pr_b, loaded, ctx);
    ASSERT_TRUE(status.ok) << status;
    EXPECT_EQ(loaded.rules, std::string_view{"cave rules"});
    EXPECT_EQ(project::rules_of(*pr_b, loaded), cave_b);
    // And the sets themselves were left alone: a project-scope file carries none of them
    EXPECT_EQ(pr_b->rules.size(), 3U);
    EXPECT_TRUE(pr_b->rules[cave_b].wfc.tiles.empty());
  }
}

TEST_F(LevelIo, AStandaloneLevelTakesItsRuleSetNameFromTheRulesItCarries)
{
  for (const char* name : {"carried.json", "carried.lvlb"})
  {
    Level original{doc_a};
    populate(*pr_a, original);
    // Two sets, and the level uses the second
    const std::size_t cave = project::add_rules(*pr_a, "cave rules");
    add_tile(pr_a->rules[cave].wfc, TileRef{0, 1});
    original.rules = "cave rules";

    const auto path = temp(name);
    ASSERT_TRUE(save_level(path.c_str(), *pr_a, original, ctx).ok);

    Level loaded{doc_b};
    project::reset(*pr_b);
    const auto status = load_level(path.c_str(), *pr_b, loaded, ctx);
    ASSERT_TRUE(status.ok) << status;
    // One set, the one the level used, and the level names it -- a standalone file carries exactly
    // the rules its cells were tiled with, so the other set is not in it at all
    ASSERT_EQ(pr_b->rules.size(), 1U);
    EXPECT_EQ(pr_b->rules[0].wfc.name, std::string_view{"cave rules"});
    EXPECT_EQ(pr_b->rules[0].wfc.tiles.size(), 1U);
    EXPECT_EQ(loaded.rules, std::string_view{"cave rules"});
  }
}

TEST_F(LevelIo, StandaloneScopeIsWhatALevelFileHasAlwaysBeen)
{
  Level original{doc_a};
  populate(*pr_a, original);
  const auto implied = temp("implied.json");
  const auto explicit_path = temp("explicit.json");
  // kStandalone is the default, so an unscoped save and an explicit one are the same file
  ASSERT_TRUE(save_level(implied.c_str(), *pr_a, original, ctx).ok);
  ASSERT_TRUE(save_level(explicit_path.c_str(), *pr_a, original, ctx, LevelScope::kStandalone).ok);
  expect_same_file(implied, explicit_path);

  // And it still reads back on its own, into a project that knows nothing
  Level loaded{doc_b};
  project::reset(*pr_b);
  const auto status = load_level(implied.c_str(), *pr_b, loaded, ctx);
  ASSERT_TRUE(status.ok) << status;
  expect_equal(*pr_a, original, *pr_b, loaded);
}

TEST_F(LevelIo, JsonRoundTrip)
{
  Level original{doc_a};
  populate(*pr_a, original);
  const auto path = temp("level.json");
  const auto saved = save_level(path.c_str(), *pr_a, original, ctx);
  ASSERT_TRUE(saved.ok) << saved;
  EXPECT_FLOAT_EQ(progress.fraction(), 1.0F);

  Level loaded{doc_b};
  const auto status = load_level(path.c_str(), *pr_b, loaded, ctx);
  ASSERT_TRUE(status.ok) << status;
  expect_equal(*pr_a, original, *pr_b, loaded);
  EXPECT_FLOAT_EQ(progress.fraction(), 1.0F);
  for (const auto& w : workers)
  {
    EXPECT_EQ(w.scratch.utilized, 0UL);
    EXPECT_EQ(w.json.utilized, 0UL);
  }
}

TEST_F(LevelIo, BinaryRoundTrip)
{
  Level original{doc_a};
  populate(*pr_a, original);
  const auto path = temp("level.lvlb");
  ASSERT_TRUE(save_level(path.c_str(), *pr_a, original, ctx).ok);
  Level loaded{doc_b};
  const auto status = load_level(path.c_str(), *pr_b, loaded, ctx);
  ASSERT_TRUE(status.ok) << status;
  expect_equal(*pr_a, original, *pr_b, loaded);
}

TEST_F(LevelIo, ALevelLeavesItsWeatherGridToTheGameUnlessItSaysOtherwise)
{
  Level original{doc_a};
  Level loaded{doc_b};
  create_default(original, Settings{.name = "plain", .extents = {37, 23}, .seed = 0x1122334455667788});
  EXPECT_EQ(weather_grid(original.settings), (Extents{0, 0}));
  const auto path = temp("plain.json");
  ASSERT_TRUE(save_level(path.c_str(), *pr_a, original, ctx).ok);
  char* text = nullptr;
  std::size_t size = 0;
  ASSERT_TRUE(file::read(path.c_str(), workers[0].scratch, text, size).ok);
  EXPECT_EQ(std::string_view(text, size).find("weather_cell"), std::string_view::npos);
  memory::clear(workers[0].scratch);

  // Rounded up, so the grid always covers the level
  original.settings.weather_cell = 4;
  EXPECT_EQ(weather_grid(original.settings), (Extents{10, 6}));

  // More than a level may ask for is refused rather than clamped, in both formats
  original.settings.weather_cell = kMaxWeatherCell + 1;
  const auto bin = temp("plain.lvlb");
  ASSERT_TRUE(save_level(path.c_str(), *pr_a, original, ctx).ok);
  ASSERT_TRUE(save_level(bin.c_str(), *pr_a, original, ctx).ok);
  EXPECT_FALSE(load_level(path.c_str(), *pr_b, loaded, ctx).ok);
  EXPECT_FALSE(load_level(bin.c_str(), *pr_b, loaded, ctx).ok);
}

/// What the one season of a level is made to thaw at, for drop_season_thaw to know it by
constexpr float kOddThaw = 7.6543F;

/// Takes that out of the bytes of a level, as an editor of before 0.25 wrote them
void drop_season_thaw(std::string& bytes)
{
  const std::string thaw{reinterpret_cast<const char*>(&kOddThaw), sizeof(kOddThaw)};
  const std::size_t at = bytes.find(thaw);
  ASSERT_NE(at, std::string::npos);
  bytes.erase(at, sizeof(kOddThaw));
  ASSERT_EQ(bytes.find(thaw), std::string::npos);
}

/**
 * @brief Takes the sounds from the <code>from</code>th on out of <code>material</code>, whose name is at
 * <code>at</code> in a binary file
 *
 * They are the last of it, and were not there before 0.21, nor were those after the fifth before 0.23.
 */
void drop_material_sounds(std::string& bytes, std::size_t at, const Material& material, std::size_t from = 0)
{
  ASSERT_LT(at, bytes.size());
  const auto text = [](const auto& s) { return sizeof(std::uint16_t) + s.size(); };
  std::size_t kept = 0;
  std::size_t size = 0;
  for (std::size_t i = 0; i < kMaterialEventCount; ++i)
  {
    const MaterialSound& sound = material.sounds[i];
    (i < from ? kept : size) += text(sound.sound) + sizeof(sound.volume) + sizeof(sound.pitch) + 1;
  }
  bytes.erase(
    at + material.name.size() + sizeof(Color) + sizeof(material.friction) + sizeof(material.speed) +
      text(material.sound) + kept,
    size);
}

TEST_F(LevelIo, ABinaryLevelFromBeforeTheWeatherGridStillReads)
{
  Level original{doc_a};
  constexpr std::uint64_t kSeed = 0x1122334455667788;
  create_default(original, Settings{.name = "old", .extents = {5, 4}, .seed = kSeed, .weather_cell = 7});
  const auto path = temp("old.lvlb");
  ASSERT_EQ(pr_a->seasons.size(), 1UL);
  pr_a->seasons[0].thaw_above = kOddThaw;
  ASSERT_TRUE(save_level(path.c_str(), *pr_a, original, ctx).ok);
  char* text = nullptr;
  std::size_t size = 0;
  ASSERT_TRUE(file::read(path.c_str(), workers[0].scratch, text, size).ok);
  std::string bytes{text, size};
  memory::clear(workers[0].scratch);

  // The field is appended to the settings, right after the seed, so the bytes a 0.14 editor wrote
  // are these without it, under a header that says 0.14
  const std::string seed{reinterpret_cast<const char*>(&kSeed), sizeof(kSeed)};
  const std::size_t at = bytes.find(seed);
  ASSERT_NE(at, std::string::npos);
  bytes.erase(at + sizeof(kSeed), sizeof(std::int32_t));
  // Nor had its materials any sounds, of which it has only "none", after the semantic type of that name
  drop_material_sounds(bytes, bytes.find("none", bytes.find("none") + 1), Material{.name = "none"});
  drop_season_thaw(bytes);
  const std::uint32_t older = 1400;
  std::memcpy(bytes.data() + 4, &older, sizeof(older));
  std::ofstream{path, std::ios::binary}.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));

  Level loaded{doc_b};
  loaded.settings.weather_cell = 9;
  const auto status = load_level(path.c_str(), *pr_b, loaded, ctx);
  ASSERT_TRUE(status.ok) << status;
  ASSERT_EQ(pr_b->seasons.size(), 1UL);
  EXPECT_FLOAT_EQ(pr_b->seasons[0].thaw_above, Season{}.thaw_above);
  EXPECT_EQ(loaded.settings.seed, kSeed);
  EXPECT_EQ(loaded.settings.weather_cell, 0);
  EXPECT_EQ(loaded.layers.size(), original.layers.size());
}

TEST_F(LevelIo, ABinaryLevelFromBeforePortalsHadDoorsStillReads)
{
  Level original{doc_a};
  create_default(original, Settings{.name = "old", .extents = {5, 4}});
  for (const char* name : {"first_door", "second_door"})
  {
    create_portal(
      original.registry,
      name,
      {1, 2},
      {1, 1},
      Portal{
        .target_portal = "beyond",
        .exit = Direction::kEast,
        .interact = true,
        .arrival_offset = {2, 3},
        .door = "shut"});
  }
  create_marker(original.registry, "after", "spawn", {4, 3});
  const auto path = temp("old_portals.lvlb");
  ASSERT_EQ(pr_a->seasons.size(), 1UL);
  pr_a->seasons[0].thaw_above = kOddThaw;
  ASSERT_TRUE(save_level(path.c_str(), *pr_a, original, ctx).ok);
  char* text = nullptr;
  std::size_t size = 0;
  ASSERT_TRUE(file::read(path.c_str(), workers[0].scratch, text, size).ok);
  std::string bytes{text, size};
  memory::clear(workers[0].scratch);

  // The offset and the door are the last of each portal, after the name of its target portal and two bytes
  std::size_t at = 0;
  for (int i = 0; i < 2; ++i)
  {
    at = bytes.find("beyond", at);
    ASSERT_NE(at, std::string::npos);
    at += std::string_view{"beyond"}.size() + 2;
    bytes.erase(at, sizeof(Position) + sizeof(std::uint16_t) + std::string_view{"shut"}.size());
  }
  drop_season_thaw(bytes);
  const std::uint32_t older = 2300;
  std::memcpy(bytes.data() + 4, &older, sizeof(older));
  std::ofstream{path, std::ios::binary}.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));

  Level loaded{doc_b};
  const auto status = load_level(path.c_str(), *pr_b, loaded, ctx);
  ASSERT_TRUE(status.ok) << status;
  ASSERT_EQ(pr_b->seasons.size(), 1UL);
  EXPECT_FLOAT_EQ(pr_b->seasons[0].thaw_above, Season{}.thaw_above);
  for (const char* name : {"first_door", "second_door"})
  {
    const Entity door = find_portal(loaded.registry, name);
    ASSERT_NE(door, kNullEntity);
    const Portal& portal = loaded.registry.get<Portal>(door);
    EXPECT_EQ(portal.exit, Direction::kEast);
    EXPECT_TRUE(portal.interact);
    EXPECT_EQ(portal.arrival_offset.x, 0.0F);
    EXPECT_EQ(portal.arrival_offset.y, 0.0F);
    EXPECT_TRUE(portal.door.empty());
  }
  EXPECT_EQ(loaded.registry.view<Marker>().size(), 1UL);
  EXPECT_EQ(loaded.layers.size(), original.layers.size());
}

TEST_F(LevelIo, JsonToBinaryToJsonIsStable)
{
  Level original{doc_a};
  populate(*pr_a, original);
  const auto json_a = temp("a.json");
  const auto bin = temp("a.lvlb");
  const auto json_b = temp("b.json");
  ASSERT_TRUE(save_level(json_a.c_str(), *pr_a, original, ctx).ok);
  Level loaded{doc_b};
  ASSERT_TRUE(load_level(json_a.c_str(), *pr_b, loaded, ctx).ok);
  ASSERT_TRUE(save_level(bin.c_str(), *pr_b, loaded, ctx).ok);
  ASSERT_TRUE(load_level(bin.c_str(), *pr_a, original, ctx).ok);
  ASSERT_TRUE(save_level(json_b.c_str(), *pr_a, original, ctx).ok);

  char* a = nullptr;
  char* b = nullptr;
  std::size_t na = 0;
  std::size_t nb = 0;
  ASSERT_TRUE(file::read(json_a.c_str(), workers[0].scratch, a, na).ok);
  ASSERT_TRUE(file::read(json_b.c_str(), workers[0].scratch, b, nb).ok);
  EXPECT_EQ(std::string_view(a, na), std::string_view(b, nb));
  memory::clear(workers[0].scratch);
}

TEST_F(LevelIo, StandaloneTilesetMovesBetweenLevels)
{
  for (const char* name : {"forest.tileset.json", "forest.tileset.bin"})
  {
    Level source{doc_a};
    populate(*pr_a, source);
    const auto path = temp(name);
    ASSERT_TRUE(save_tileset(path.c_str(), *pr_a, 0, ctx).ok);

    Level target{doc_b};
    create_default(target, Settings{});
    project::reset(*pr_b);
    project::intern_material(*pr_b, "lava");  // shifts material ids relative to the source project
    TileSetId id = kNoTileSet;
    const auto status = load_tileset(path.c_str(), *pr_b, ctx, id);
    ASSERT_TRUE(status.ok) << status;
    ASSERT_EQ(id, 0);
    const TileSet& ts = pr_b->tilesets[id];
    EXPECT_EQ(ts.tiles.size(), pr_a->tilesets[0].tiles.size());
    EXPECT_EQ(pr_b->materials[ts.tiles[3].material].name, std::string_view{"grass"});
    EXPECT_EQ(pr_b->semantics[ts.tiles[3].semantic].name, std::string_view{"road"});
    EXPECT_EQ(pr_b->materials[seasonal_material(ts, 3, "winter")].name, std::string_view{"snow"});
    EXPECT_FLOAT_EQ(pr_b->materials[seasonal_material(ts, 3, "winter")].friction, 0.3F);
    // The groups travel with the tileset, which is the whole point of them living in it
    ASSERT_EQ(ts.groups.size(), 2UL);
    EXPECT_EQ(ts.groups[1].name, std::string_view{"tree"});
    EXPECT_EQ(ts.groups[1].folder, std::string_view{"nature/trees"});
    EXPECT_EQ(group_cell(ts, ts.groups[1], 1, 0), 5);
    EXPECT_EQ(group_cell(ts, ts.groups[1], 0, 0), kNoTileIndex);
  }
}

TEST_F(LevelIo, ABinaryTilesetFromBeforeMaterialsHadSoundsStillReads)
{
  project::reset(*pr_a);
  project::intern_material(*pr_a, "after");
  Material& stone = pr_a->materials[project::intern_material(*pr_a, "stone")];
  stone.sound = "game_stone";
  set_material_sound(stone, MaterialEvent::kCollisionHard, "assets/audio/clack.ogg");
  ASSERT_EQ(project::add_tileset(*pr_a, "old"), 0);
  const auto path = temp("old.tileset.lvlb");
  ASSERT_TRUE(save_tileset(path.c_str(), *pr_a, 0, ctx).ok);
  char* text = nullptr;
  std::size_t size = 0;
  ASSERT_TRUE(file::read(path.c_str(), workers[0].scratch, text, size).ok);
  std::string bytes{text, size};
  memory::clear(workers[0].scratch);

  // "none", which every catalog starts with, is the second of that name: the semantic types come first
  drop_material_sounds(bytes, bytes.find("none", bytes.find("none") + 1), Material{.name = "none"});
  drop_material_sounds(bytes, bytes.find("stone"), stone);
  drop_material_sounds(bytes, bytes.find("after"), Material{.name = "after"});
  const std::uint32_t older = 2000;
  std::memcpy(bytes.data() + 4, &older, sizeof(older));
  std::ofstream{path, std::ios::binary}.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));

  project::reset(*pr_b);
  TileSetId id = kNoTileSet;
  const auto status = load_tileset(path.c_str(), *pr_b, ctx, id);
  ASSERT_TRUE(status.ok) << status;
  EXPECT_EQ(pr_b->tilesets[id].name, std::string_view{"old"});
  ASSERT_EQ(pr_b->materials.size(), 3UL);
  EXPECT_EQ(pr_b->materials[2].sound, std::string_view{"game_stone"});
  EXPECT_EQ(pr_b->materials[1].name, std::string_view{"after"});
  for (const MaterialSound& sound : pr_b->materials[2].sounds)
  {
    EXPECT_TRUE(sound.sound.empty());
  }
}

TEST_F(LevelIo, ABinaryTilesetFromWhenMaterialsHadFiveSoundsStillReads)
{
  project::reset(*pr_a);
  Material& stone = pr_a->materials[project::intern_material(*pr_a, "stone")];
  set_material_sound(stone, MaterialEvent::kRunning, "assets/audio/clatter.ogg");
  set_material_sound(stone, MaterialEvent::kOpenPortal, "assets/audio/creak.ogg");
  project::intern_material(*pr_a, "after");
  ASSERT_EQ(project::add_tileset(*pr_a, "old"), 0);
  const auto path = temp("five.tileset.lvlb");
  ASSERT_TRUE(save_tileset(path.c_str(), *pr_a, 0, ctx).ok);
  char* text = nullptr;
  std::size_t size = 0;
  ASSERT_TRUE(file::read(path.c_str(), workers[0].scratch, text, size).ok);
  std::string bytes{text, size};
  memory::clear(workers[0].scratch);

  const std::size_t five = kMaterialContactEventCount;
  drop_material_sounds(bytes, bytes.find("none", bytes.find("none") + 1), Material{.name = "none"}, five);
  drop_material_sounds(bytes, bytes.find("stone"), stone, five);
  drop_material_sounds(bytes, bytes.find("after"), Material{.name = "after"}, five);
  const std::uint32_t older = 2100;
  std::memcpy(bytes.data() + 4, &older, sizeof(older));
  std::ofstream{path, std::ios::binary}.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));

  project::reset(*pr_b);
  TileSetId id = kNoTileSet;
  const auto status = load_tileset(path.c_str(), *pr_b, ctx, id);
  ASSERT_TRUE(status.ok) << status;
  EXPECT_EQ(pr_b->tilesets[id].name, std::string_view{"old"});
  ASSERT_EQ(pr_b->materials.size(), 3UL);
  EXPECT_EQ(sound_of(pr_b->materials[1], MaterialEvent::kRunning).sound, std::string_view{"assets/audio/clatter.ogg"});
  EXPECT_TRUE(sound_of(pr_b->materials[1], MaterialEvent::kOpenPortal).sound.empty());
  EXPECT_EQ(pr_b->materials[2].name, std::string_view{"after"});
}

TEST_F(LevelIo, StandaloneScatterProfileMovesBetweenProjects)
{
  for (const char* name : {"forest.scatter.json", "forest.scatter.bin"})
  {
    project::reset(*pr_a);
    const auto grass = project::intern_semantic(*pr_a, "grass");
    const std::size_t index = project::add_scatter(*pr_a, "forest");
    ASSERT_NE(index, project::kNoScatterProfile);
    pr_a->scatter[index].settings = project::ScatterSettings{
      .count = 40,
      .spacing = 2,
      .attempts = 80,
      .use_band = true,
      .lo = 0.25F,
      .hi = 0.75F,
      .use_semantic = true,
      .semantic = grass,
      .use_level = true,
      .level = 3,
      .use_collision = true,
      .blocked = collision::kSolid | collision::kPlatform,
      .only_empty = false,
      .region = false,
      .jitter = false};
    ASSERT_TRUE(project::add_scatter_object(
      *pr_a, index, project::ScatterObject{.tileset = "trees", .group = "oak", .weight = 3.0F}));
    ASSERT_TRUE(project::add_scatter_object(*pr_a, index, project::ScatterObject{.tileset = "trees", .group = "pine"}));
    // And a game object, which there need be no tileset for
    ASSERT_TRUE(project::add_scatter_object(
      *pr_a, index, project::ScatterObject{.weight = 2.0F, .object = "birch", .kind = GameObjectKind::kObject}));

    const auto path = temp(name);
    ASSERT_TRUE(save_scatter(path.c_str(), *pr_a, index, ctx).ok);

    // A project with no tilesets at all and different catalog ids: the objects name what they place,
    // so the profile reads back whole and the ground type is interned by name
    project::reset(*pr_b);
    project::intern_semantic(*pr_b, "lava");
    std::size_t landed = project::kNoScatterProfile;
    const Status status = load_scatter(path.c_str(), *pr_b, ctx, landed);
    ASSERT_TRUE(status.ok) << status;
    ASSERT_EQ(landed, 0U);
    const project::ScatterProfile& profile = pr_b->scatter[landed];
    EXPECT_EQ(profile.name, std::string_view{"forest"});
    EXPECT_EQ(profile.settings.count, 40);
    EXPECT_EQ(profile.settings.spacing, 2);
    EXPECT_EQ(profile.settings.attempts, 80);
    EXPECT_TRUE(profile.settings.use_band);
    EXPECT_FLOAT_EQ(profile.settings.lo, 0.25F);
    EXPECT_FLOAT_EQ(profile.settings.hi, 0.75F);
    EXPECT_TRUE(profile.settings.use_semantic);
    EXPECT_EQ(pr_b->semantics[profile.settings.semantic].name, std::string_view{"grass"});
    EXPECT_NE(profile.settings.semantic, grass);  // the ids differ; the name is what travelled
    EXPECT_TRUE(profile.settings.use_level);
    EXPECT_EQ(profile.settings.level, 3U);
    EXPECT_TRUE(profile.settings.use_collision);
    EXPECT_EQ(profile.settings.blocked, collision::kSolid | collision::kPlatform);
    EXPECT_FALSE(profile.settings.only_empty);
    EXPECT_FALSE(profile.settings.region);
    EXPECT_FALSE(profile.settings.jitter);
    ASSERT_EQ(profile.count, 3U);
    const project::ScatterObject* objects = project::objects_of(*pr_b, profile);
    ASSERT_NE(objects, nullptr);
    EXPECT_EQ(objects[0].group, std::string_view{"oak"});
    EXPECT_FLOAT_EQ(objects[0].weight, 3.0F);
    EXPECT_EQ(objects[1].group, std::string_view{"pine"});
    EXPECT_FLOAT_EQ(objects[1].weight, 1.0F);
    EXPECT_FALSE(objects[1].is_game_object());
    EXPECT_TRUE(objects[2].is_game_object());
    EXPECT_EQ(objects[2].object, std::string_view{"birch"});
    EXPECT_EQ(objects[2].kind, GameObjectKind::kObject);
    EXPECT_FLOAT_EQ(objects[2].weight, 2.0F);

    // Reading the same file twice interns by name, so it replaces rather than leaving two -- and
    // the objects are the file's, not the file's on top of what was there
    ASSERT_TRUE(load_scatter(path.c_str(), *pr_b, ctx, landed).ok);
    EXPECT_EQ(landed, 0U);
    EXPECT_EQ(pr_b->scatter.size(), 1U);
    EXPECT_EQ(pr_b->scatter[0].count, 3U);
    EXPECT_EQ(pr_b->scatter_objects.size(), 3U);
    EXPECT_EQ(project::validate_scatter(*pr_b), 0U);

    // A second profile of another name sits beside it, each addressed on its own
    project::ScatterProfile& second = pr_b->scatter[project::add_scatter(*pr_b, "rocks")];
    second.settings.count = 7;
    EXPECT_EQ(pr_b->scatter.size(), 2U);
    EXPECT_EQ(pr_b->scatter[project::find_scatter(*pr_b, "forest")].settings.count, 40);
    EXPECT_EQ(pr_b->scatter[project::find_scatter(*pr_b, "rocks")].settings.count, 7);
  }
}

TEST_F(LevelIo, AScatterProfileThatUsesNoOptionalTestCarriesNone)
{
  project::reset(*pr_a);
  const std::size_t index = project::add_scatter(*pr_a, "plain");
  pr_a->scatter[index].settings = project::ScatterSettings{
    .count = 5, .use_band = false, .use_semantic = false, .use_collision = false, .only_empty = true};
  const auto path = temp("plain.scatter.json");
  ASSERT_TRUE(save_scatter(path.c_str(), *pr_a, index, ctx).ok);

  project::reset(*pr_b);
  std::size_t landed = project::kNoScatterProfile;
  ASSERT_TRUE(load_scatter(path.c_str(), *pr_b, ctx, landed).ok);
  const project::ScatterSettings& st = pr_b->scatter[landed].settings;
  EXPECT_FALSE(st.use_band);
  EXPECT_FALSE(st.use_semantic);
  EXPECT_FALSE(st.use_level);
  EXPECT_FALSE(st.use_collision);
  EXPECT_TRUE(st.only_empty);
  EXPECT_EQ(pr_b->scatter[landed].count, 0U);
  // A profile naming no ground type leaves the reading project's catalogs alone
  EXPECT_EQ(pr_b->semantics.size(), 1U);
}

TEST_F(LevelIo, StandaloneWfcRulesAndPaths)
{
  for (const char* ext : {".json", ".bin"})
  {
    Level source{doc_a};
    populate(*pr_a, source);
    const auto wfc_path = temp((std::string{"rules"} + ext).c_str());
    const auto paths_path = temp((std::string{"paths"} + ext).c_str());
    ASSERT_TRUE(save_wfc_rules(wfc_path.c_str(), *pr_a, 0, ctx).ok);
    ASSERT_TRUE(save_paths(paths_path.c_str(), source, ctx).ok);

    Level target{doc_b};
    create_default(target, Settings{});
    project::reset(*pr_b);
    // WFC rules need their tilesets
    std::size_t set = project::kNoRules;
    EXPECT_FALSE(load_wfc_rules(wfc_path.c_str(), *pr_b, ctx, set).ok);
    project::add_tileset(*pr_b, "forest");
    const auto status = load_wfc_rules(wfc_path.c_str(), *pr_b, ctx, set);
    ASSERT_TRUE(status.ok) << status;
    // The file's set is added beside the project's own, which the reader does not touch
    EXPECT_EQ(set, 1U);
    ASSERT_EQ(pr_b->rules.size(), 2U);
    EXPECT_EQ(pr_b->rules[1].wfc.name, std::string_view{"forest rules"});
    EXPECT_EQ(pr_b->rules[set].wfc.tiles.size(), 2UL);
    EXPECT_TRUE(allowed(pr_b->rules[set].wfc, 0, 1, Direction::kNorth));
    EXPECT_EQ(pr_b->semantics[pr_b->rules[set].wfc.tiles[1].semantic].name, std::string_view{"road"});
    // The same file carries the auto-tiling terrains, remapped onto this level's tilesets
    ASSERT_EQ(pr_b->rules[set].auto_tiles.terrains.size(), 2UL);
    EXPECT_EQ(pr_b->rules[set].auto_tiles.terrains[0].name, std::string_view{"shore"});
    EXPECT_EQ(resolve(pr_b->rules[set].auto_tiles.terrains[0], kAllNeighbors), (TileRef{0, 3}));
    EXPECT_EQ(pr_b->rules[set].auto_tiles.terrains[1].neighborhood, Neighborhood::kSides);
    // As it does the height-step terrains
    ASSERT_EQ(pr_b->rules[set].steps.terrains.size(), 2UL);
    EXPECT_EQ(pr_b->rules[set].steps.terrains[0].name, std::string_view{"lowland"});
    EXPECT_EQ(pr_b->rules[set].steps.terrains[0].level_hi, 1);
    EXPECT_EQ(pr_b->rules[set].steps.terrains[0].tiles[static_cast<std::size_t>(StepType::kFlat)], (TileRef{0, 2}));
    EXPECT_TRUE(pr_b->rules[set].steps.terrains[1].tiles[static_cast<std::size_t>(StepType::kOutwardTop)].empty());
    // Loading again replaces rather than duplicates: the file names its set, and that set is there
    ASSERT_TRUE(load_wfc_rules(wfc_path.c_str(), *pr_b, ctx, set).ok);
    EXPECT_EQ(set, 1U);
    EXPECT_EQ(pr_b->rules.size(), 2U);
    EXPECT_EQ(pr_b->rules[set].auto_tiles.terrains.size(), 2UL);
    EXPECT_EQ(pr_b->rules[set].steps.terrains.size(), 2UL);

    const auto paths_status = load_paths(paths_path.c_str(), target, ctx);
    ASSERT_TRUE(paths_status.ok) << paths_status;
    EXPECT_EQ(target.graphs.size(), 2UL);
    EXPECT_EQ(target.registry.view<PathNode>().size(), 4UL);
    EXPECT_EQ(target.registry.view<PathEdge>().size(), 2UL);
    // Loading again replaces rather than duplicates
    ASSERT_TRUE(load_paths(paths_path.c_str(), target, ctx).ok);
    EXPECT_EQ(target.registry.view<PathNode>().size(), 4UL);
  }
}

TEST_F(LevelIo, BadFilesAreReportedNotFatal)
{
  Level level{doc_a};
  EXPECT_FALSE(load_level("/nonexistent.json", *pr_b, level, ctx).ok);

  const auto garbage = temp("garbage.json");
  ASSERT_TRUE(file::write(garbage.c_str(), "{\"format\": \"lvl-level\", \"layers\": [", 35).ok);
  EXPECT_FALSE(load_level(garbage.c_str(), *pr_b, level, ctx).ok);

  const auto wrong_kind = temp("wrong.json");
  const char text[] = R"({"format": "lvl-tileset", "version": 100})";
  ASSERT_TRUE(file::write(wrong_kind.c_str(), text, sizeof(text) - 1).ok);
  const auto status = load_level(wrong_kind.c_str(), *pr_b, level, ctx);
  EXPECT_FALSE(status.ok);
  EXPECT_NE(status.message.view().find("lvl-tileset"), std::string_view::npos) << status;

  // A layer with the wrong number of cells
  const auto bad_layer = temp("bad_layer.json");
  const char layer_text[] = R"({"format": "lvl-level", "version": 100,
    "settings": {"name": "x", "size": [2, 2]},
    "layers": [{"name": "h", "kind": "height", "data": [1, 2, 3]}]})";
  ASSERT_TRUE(file::write(bad_layer.c_str(), layer_text, sizeof(layer_text) - 1).ok);
  const auto layer_status = load_level(bad_layer.c_str(), *pr_b, level, ctx);
  EXPECT_FALSE(layer_status.ok);
  EXPECT_NE(layer_status.message.view().find("expected 4"), std::string_view::npos) << layer_status;

  // A truncated binary file
  Level original{doc_b};
  populate(*pr_a, original);
  const auto bin = temp("trunc.lvlb");
  ASSERT_TRUE(save_level(bin.c_str(), *pr_a, original, ctx).ok);
  char* data = nullptr;
  std::size_t size = 0;
  ASSERT_TRUE(file::read(bin.c_str(), workers[0].scratch, data, size).ok);
  ASSERT_TRUE(file::write(bin.c_str(), data, size - 10).ok);
  memory::clear(workers[0].scratch);
  EXPECT_FALSE(load_level(bin.c_str(), *pr_b, level, ctx).ok);
}

TEST_F(LevelIo, JsonSaveSplitsLayersIntoWaves)
{
  Level original{doc_a};
  populate(*pr_a, original);
  const auto one_wave = temp("waves_one.json");
  const auto many_waves = temp("waves_many.json");

  ctx.shared = &shared;
  ASSERT_TRUE(save_level(one_wave.c_str(), *pr_a, original, ctx).ok);
  // Every layer's text at once needs more than the arena the same save gets below
  constexpr std::size_t kTight = 24UL << 10;
  EXPECT_GT(shared.peak, kTight);

  memory::Arena tight;
  memory::push(shared, tight, kTight, "tight");
  ctx.shared = &tight;
  const auto status = save_level(many_waves.c_str(), *pr_a, original, ctx);
  ASSERT_TRUE(status.ok) << status;
  ctx.shared = nullptr;
  memory::pop(shared, tight);

  // Splitting the layers across waves is invisible in the file
  expect_same_file(one_wave, many_waves);

  Level loaded{doc_b};
  ctx.shared = &shared;
  ASSERT_TRUE(load_level(many_waves.c_str(), *pr_b, loaded, ctx).ok);
  expect_equal(*pr_a, original, *pr_b, loaded);
}

TEST_F(LevelIo, RoundTripsALevelBiggerThanOneWorkersShare)
{
  Level original{doc_a};
  populate_big(*pr_a, original);
  ctx.shared = &shared;

  for (const char* name : {"big.json", "big.lvlb"})
  {
    const auto path = temp(name);
    const auto saved = save_level(path.c_str(), *pr_a, original, ctx);
    ASSERT_TRUE(saved.ok) << saved;
    // What the shared arena is for: neither the file nor one layer's text fits a worker's scratch
    std::size_t size = 0;
    ASSERT_TRUE(file::size(path.c_str(), size).ok);
    EXPECT_GT(size, workers[0].scratch.capacity);

    Level loaded{doc_b};
    const auto status = load_level(path.c_str(), *pr_b, loaded, ctx);
    ASSERT_TRUE(status.ok) << status;
    expect_equal_layers(original, loaded);
  }
}

TEST_F(LevelIo, JsonSaveStreamsLayersTooBigToBuffer)
{
  Level original{doc_a};
  populate_big(*pr_a, original);
  const auto buffered = temp("streamed_a.json");
  const auto streamed = temp("streamed_b.json");

  ctx.shared = &shared;
  ASSERT_TRUE(save_level(buffered.c_str(), *pr_a, original, ctx).ok);

  // Not even one layer's text fits, so every layer goes straight to the file
  memory::Arena tiny;
  memory::push(shared, tiny, 1UL << 20, "tiny");
  ctx.shared = &tiny;
  const auto status = save_level(streamed.c_str(), *pr_a, original, ctx);
  ASSERT_TRUE(status.ok) << status;
  EXPECT_LT(tiny.peak, 1UL << 20);
  ctx.shared = nullptr;
  memory::pop(shared, tiny);

  // Streaming a layer is invisible in the file
  ctx.shared = &shared;
  expect_same_file(buffered, streamed);

  Level loaded{doc_b};
  const auto reloaded = load_level(streamed.c_str(), *pr_b, loaded, ctx);
  ASSERT_TRUE(reloaded.ok) << reloaded;
  expect_equal_layers(original, loaded);
}

TEST_F(LevelIo, LoadsLayersWithoutStagingThemInWorkerArenas)
{
  Level original{doc_a};
  populate_big(*pr_a, original);
  const auto path = temp("no_staging.json");
  ctx.shared = &shared;
  ASSERT_TRUE(save_level(path.c_str(), *pr_a, original, ctx).ok);

  // Worker arenas far too small to hold a layer's cells, which is no longer where they land: the
  // workers scan the file's text straight into the document's planes
  std::array<IoWorker, 2> small;
  for (auto& worker : small)
  {
    memory::push(shared, worker.json, 1UL << 20, "small-json");
    memory::push(shared, worker.scratch, 256UL << 10, "small-scratch");
  }
  const std::size_t cells = plane<ScalarGrid>(original.layers[0]).values.size() * sizeof(float);
  ASSERT_LT(small[0].scratch.capacity, cells);
  IoContext small_ctx{.workers = small.data(), .worker_count = small.size(), .shared = &shared, .progress = &progress};

  Level loaded{doc_b};
  const auto status = load_level(path.c_str(), *pr_b, loaded, small_ctx);
  ASSERT_TRUE(status.ok) << status;
  expect_equal_layers(original, loaded);
}

TEST_F(LevelIo, RoundTripsLayerHeadersAtTheirWidest)
{
  Level original{doc_a};
  // One cell per layer, so a layer's text is almost all header: what the encode buffer is sized for
  create_default(original, Settings{.name = "widest", .extents = {1, 1}});
  // Names whose every character grows when written as JSON, and the longest a float's shortest
  // round-trip form gets
  constexpr float kWidest = -1.12854834e-32F;
  ASSERT_TRUE(original.layers[0].name.assign(std::string(Name::capacity() - 1, '"')));
  ASSERT_TRUE(original.layers[1].name.assign(std::string(Name::capacity() - 1, '\\')));
  for (auto& layer : original.layers)
  {
    layer.opacity = kWidest;
    layer.range_min = kWidest;
    layer.range_max = kWidest;
    layer.contour_interval = kWidest;
  }

  const auto path = temp("widest.json");
  ctx.shared = &shared;
  const auto saved = save_level(path.c_str(), *pr_a, original, ctx);
  ASSERT_TRUE(saved.ok) << saved;

  Level loaded{doc_b};
  const auto status = load_level(path.c_str(), *pr_b, loaded, ctx);
  ASSERT_TRUE(status.ok) << status;
  expect_equal_layers(original, loaded);
}

TEST_F(LevelIo, DeletingARegionTakesItsTracksAndRenumbersTheRest)
{
  Level original{doc_a};
  populate(*pr_a, original);
  // A third region with a track of its own, deleted between the other two, so what is written is
  // not simply what was made: the tracks are renumbered per region on save, exactly as path nodes
  // are renumbered per graph, and an off-by-one there would hand the wrong region's ambience over
  const Entity cave = create_region(original.registry, "cave", {20, 2}, {4, 4}, Region{.biome = "cave"});
  create_region_track(original.registry, cave, RegionTrack{.track = "assets/audio/drip.ogg", .season = "winter"});
  const Entity temple = find_region(original.registry, "temple");
  ASSERT_NE(temple, kNullEntity);
  create_region_track(original.registry, temple, RegionTrack{.track = "assets/audio/chant.ogg", .season = "summer"});
  ASSERT_EQ(original.registry.view<RegionTrack>().size(), 4UL);
  // The per-season weather rows are renumbered the same way and so can be handed over wrong the
  // same way: give the cave and the temple one each, with the cave's in the middle
  create_region_weather(original.registry, cave, "winter", "cave_drip");
  create_region_weather(original.registry, temple, "winter", "temple_calm");
  ASSERT_EQ(original.registry.view<RegionWeather>().size(), 3UL);

  destroy_region(original.registry, cave);
  // The region's own track and its own season went with it, and nothing else did
  EXPECT_EQ(original.registry.view<Region>().size(), 2UL);
  ASSERT_EQ(original.registry.view<RegionTrack>().size(), 3UL);
  ASSERT_EQ(original.registry.view<RegionWeather>().size(), 2UL);

  for (const char* name : {"regions_compact.json", "regions_compact.lvlb"})
  {
    const auto path = temp(name);
    ASSERT_TRUE(save_level(path.c_str(), *pr_a, original, ctx).ok) << name;
    Level loaded{doc_b};
    const auto status = load_level(path.c_str(), *pr_b, loaded, ctx);
    ASSERT_TRUE(status.ok) << name << ": " << status;
    ASSERT_EQ(loaded.registry.view<Region>().size(), 2UL) << name;
    EXPECT_EQ(find_region(loaded.registry, "cave"), kNullEntity) << name;
    const Entity outer = find_region(loaded.registry, "overworld");
    const Entity inner = find_region(loaded.registry, "temple");
    ASSERT_NE(outer, kNullEntity) << name;
    ASSERT_NE(inner, kNullEntity) << name;
    std::size_t outer_tracks = 0;
    std::size_t inner_tracks = 0;
    for (auto [e, track] : loaded.registry.view<RegionTrack>().each())
    {
      outer_tracks += (track.region == outer) ? 1 : 0;
      if (track.region == inner)
      {
        ++inner_tracks;
        // The one the temple was given, and not the deleted cave's
        EXPECT_EQ(track.track, std::string_view{"assets/audio/chant.ogg"}) << name;
      }
    }
    EXPECT_EQ(outer_tracks, 2UL) << name;
    EXPECT_EQ(inner_tracks, 1UL) << name;
    // And each region kept exactly its own season, not the deleted cave's
    EXPECT_EQ(region_pattern(loaded.registry, inner, "winter"), std::string_view{"temple_calm"}) << name;
    EXPECT_EQ(region_pattern(loaded.registry, outer, "winter"), std::string_view{"blizzards"}) << name;
  }
}

TEST_F(LevelIo, SingleWorkerWorksToo)
{
  ctx.worker_count = 1;
  Level original{doc_a};
  populate(*pr_a, original);
  const auto path = temp("single.json");
  ASSERT_TRUE(save_level(path.c_str(), *pr_a, original, ctx).ok);
  Level loaded{doc_b};
  ASSERT_TRUE(load_level(path.c_str(), *pr_b, loaded, ctx).ok);
  expect_equal(*pr_a, original, *pr_b, loaded);
}

// -------------------------------------------------------------------------------------------------
// gft's sprite sheets and animation files
// -------------------------------------------------------------------------------------------------

namespace
{

/// Writes text straight to a file, for reading one of gft's own files back rather than lvl's
void put_text(const std::string& path, std::string_view text)
{
  ASSERT_TRUE(file::write(path.c_str(), text.data(), text.size()).ok) << path;
}

/// Reads a file back as text, for checking what lvl really wrote into one of gft's own formats
std::string read_text(const std::string& path)
{
  std::ifstream in{path, std::ios::binary};
  return std::string{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

}  // namespace

TEST_F(LevelIo, ASpriteSheetRoundTripsInGftsOwnShape)
{
  project::reset(*pr_a);
  const std::size_t sheet = project::add_sprite_sheet(*pr_a, "red");
  ASSERT_NE(sheet, project::kNoSpriteSheet);
  pr_a->sprites[sheet].atlas = "assets/atlases/red.png";
  pr_a->sprites[sheet].accumulation_mask = "assets/atlases/red-snow.png";
  // A grid with per-frame speeds and a sorting box, and a single frame beside it: between them they
  // use every field gft's format has
  const FrameGroup groups[] = {
    {.layout = FrameLayout::kGrid,
     .rect = {0, 64, 64, 64},
     .aabb = {28, 34, 8, 6},
     .flip_x = true,
     .sorting = {-32.0F, 32.0F, -64.0F, 32.0F},
     .has_sorting = true,
     .rows = 1,
     .cols = 4,
     .start = 1,
     .speeds_first = 0,
     .speeds_count = 3},
    {.rect = {0, 0, 64, 64}, .aabb = {0, 0, 64, 64}, .flip_y = true, .speed = 1.0F, .has_speed = true}};
  const float speeds[] = {0.0F, 0.5F, 0.25F};
  ASSERT_NE(set_sequence(pr_a->sprites[sheet], "red_walk_down", groups, 2, speeds, 3), kNoSequence);

  const std::string path = temp("sheet.sprite.json");
  ASSERT_TRUE(save_sprite_sheet(path.c_str(), *pr_a, sheet, ctx).ok);

  project::reset(*pr_b);
  std::size_t back = project::kNoSpriteSheet;
  ASSERT_TRUE(load_sprite_sheet(path.c_str(), *pr_b, ctx, back).ok);
  ASSERT_NE(back, project::kNoSpriteSheet);
  const SpriteSheet& in = pr_b->sprites[back];
  // The name is the file's, since gft's format carries none
  EXPECT_EQ(in.name, std::string_view{"sheet"});
  EXPECT_EQ(in.atlas, std::string_view{"assets/atlases/red.png"});
  EXPECT_EQ(in.accumulation_mask, std::string_view{"assets/atlases/red-snow.png"});
  // The one key lvl adds, and the file really carries it -- which is the whole point of taking the
  // exception, since a shape change has to be migrable rather than guessed at from the content
  EXPECT_EQ(in.version, kSpriteSheetVersion);
  EXPECT_NE(read_text(path).find(R"("version": 1)"), std::string::npos);
  ASSERT_EQ(in.sequences.size(), 1U);
  ASSERT_EQ(in.groups.size(), 2U);
  EXPECT_EQ(in.groups[0].layout, FrameLayout::kGrid);
  EXPECT_EQ(in.groups[0].start, 1);
  EXPECT_EQ(in.groups[0].stop, 0);
  EXPECT_TRUE(in.groups[0].flip_x);
  EXPECT_TRUE(in.groups[0].has_sorting);
  EXPECT_FLOAT_EQ(in.groups[0].sorting.y_offset_max, 32.0F);
  EXPECT_FALSE(in.groups[0].has_speed);
  ASSERT_EQ(in.groups[0].speeds_count, 3U);
  EXPECT_FLOAT_EQ(in.speeds[in.groups[0].speeds_first + 1], 0.5F);
  EXPECT_EQ(in.groups[1].layout, FrameLayout::kSingle);
  EXPECT_TRUE(in.groups[1].flip_y);
  EXPECT_TRUE(in.groups[1].has_speed);
  EXPECT_FALSE(in.groups[1].has_sorting);
  // start skips one of the four, so the grid is three frames and the single makes four
  EXPECT_EQ(frame_count(in, in.sequences[0]), 4U);

  // Re-reading it over the sheet of that name replaces it rather than appending to it
  std::size_t again = project::kNoSpriteSheet;
  ASSERT_TRUE(load_sprite_sheet(path.c_str(), *pr_b, ctx, again).ok);
  EXPECT_EQ(again, back);
  EXPECT_EQ(pr_b->sprites.size(), 1U);
  EXPECT_EQ(pr_b->sprites[back].groups.size(), 2U);

  // One with no snow mask says nothing of it, and read over one that had it takes it away
  pr_a->sprites[sheet].accumulation_mask.clear();
  ASSERT_TRUE(save_sprite_sheet(path.c_str(), *pr_a, sheet, ctx).ok);
  EXPECT_EQ(read_text(path).find("accumulation_mask"), std::string::npos);
  ASSERT_TRUE(load_sprite_sheet(path.c_str(), *pr_b, ctx, again).ok);
  EXPECT_TRUE(pr_b->sprites[back].accumulation_mask.empty());
}

TEST_F(LevelIo, TheGroundCutOutOfSpritesRoundTrips)
{
  project::reset(*pr_a);
  const std::size_t sheet = project::add_sprite_sheet(*pr_a, "tree");
  pr_a->sprites[sheet].atlas = "assets/atlases/tree-split.png";
  FrameGroup sway{.layout = FrameLayout::kGrid, .rect = {0, 0, 32, 48}, .rows = 1, .cols = 4};
  sway.beneath_x = 8;
  sway.beneath_y = 96;
  sway.has_beneath = true;
  FrameGroup bob{.layout = FrameLayout::kRepeat, .rect = {32, 0, 32, 48}, .offsets_count = 2};
  bob.beneath_x = 40;
  bob.beneath_y = 96;
  bob.has_beneath = true;
  const FrameOffset offsets[] = {{0, 0}, {0, -2}};
  const FrameGroup whole{.rect = {0, 48, 32, 48}};
  ASSERT_NE(set_sequence(pr_a->sprites[sheet], "sway", &sway, 1), kNoSequence);
  ASSERT_NE(set_sequence(pr_a->sprites[sheet], "bob", &bob, 1, nullptr, 0, offsets, 2), kNoSequence);
  ASSERT_NE(set_sequence(pr_a->sprites[sheet], "whole", &whole, 1), kNoSequence);
  const std::string path = temp("tree.sprite.json");
  ASSERT_TRUE(save_sprite_sheet(path.c_str(), *pr_a, sheet, ctx).ok);
  // Said only of those that have some
  const std::string text = read_text(path);
  const std::size_t first = text.find("\"beneath\"");
  ASSERT_NE(first, std::string::npos);
  const std::size_t second = text.find("\"beneath\"", first + 1);
  ASSERT_NE(second, std::string::npos);
  EXPECT_EQ(text.find("\"beneath\"", second + 1), std::string::npos);

  project::reset(*pr_b);
  std::size_t back = project::kNoSpriteSheet;
  ASSERT_TRUE(load_sprite_sheet(path.c_str(), *pr_b, ctx, back).ok);
  const SpriteSheet& in = pr_b->sprites[back];
  SpriteFrame frame;
  // Laid out as the frames are
  ASSERT_TRUE(sequence_frame(in, in.sequences[find_sequence(in, "sway")], 2, frame));
  EXPECT_EQ(frame.beneath, (PixelRect{72, 96, 32, 48}));
  ASSERT_TRUE(sequence_frame(in, in.sequences[find_sequence(in, "bob")], 1, frame));
  EXPECT_EQ(frame.beneath, (PixelRect{40, 96, 32, 48}));
  EXPECT_EQ(frame.offset, (FrameOffset{0, -2}));
  ASSERT_TRUE(sequence_frame(in, in.sequences[find_sequence(in, "whole")], 0, frame));
  EXPECT_TRUE(frame.beneath.empty());
  const std::string again = temp("tree-again.sprite.json");
  ASSERT_TRUE(save_sprite_sheet(again.c_str(), *pr_b, back, ctx).ok);
  EXPECT_EQ(read_text(again), text);
}

TEST_F(LevelIo, OneOfGftsOwnSpriteSheetsReadsUnchanged)
{
  // Byte for byte one of gft's assets/sprites files: no "format" or "version" key, a "grid" group
  // with its frames under "data", and the single-frame form with no "type" at all
  const std::string path = temp("front_movement.json");
  put_text(path, R"({
  "atlas": "assets/sprites/red/front_movement.png",
  "sequences": {
    "red_idle_down": [
      {"type": "grid", "layout": {"rows": 1, "cols": 6},
       "data": {"rect": {"x": 0, "y": 0, "w": 64, "h": 64},
                "aabb": {"x": 28, "y": 34, "w": 8, "h": 6},
                "flags": {"flip_x": false, "flip_y": false}}}
    ],
    "red_stop_down": [
      {"rect": {"x": 0, "y": 192, "w": 64, "h": 64}, "aabb": {"x": 28, "y": 34, "w": 8, "h": 6},
       "flags": {"flip_x": false, "flip_y": false}, "speed": 1.0}
    ]
  }
})");
  project::reset(*pr_a);
  std::size_t sheet = project::kNoSpriteSheet;
  ASSERT_TRUE(load_sprite_sheet(path.c_str(), *pr_a, ctx, sheet).ok);
  const SpriteSheet& in = pr_a->sprites[sheet];
  EXPECT_EQ(in.name, std::string_view{"front_movement"});
  ASSERT_EQ(in.sequences.size(), 2U);
  const std::size_t idle = find_sequence(in, "red_idle_down");
  ASSERT_NE(idle, kNoSequence);
  EXPECT_EQ(frame_count(in, in.sequences[idle]), 6U);
  // The sixth frame of a 1x6 row sits five frame-widths along, which is the whole of what the grid
  // layout means and the one thing a wrong reading would get wrong silently
  SpriteFrame frame;
  ASSERT_TRUE(sequence_frame(in, in.sequences[idle], 5, frame));
  EXPECT_EQ(frame.rect, (PixelRect{320, 0, 64, 64}));
  EXPECT_EQ(frame.aabb, (PixelRect{28, 34, 8, 6}));
  EXPECT_FALSE(sequence_frame(in, in.sequences[idle], 6, frame));

  const std::size_t stop = find_sequence(in, "red_stop_down");
  ASSERT_NE(stop, kNoSequence);
  EXPECT_EQ(frame_count(in, in.sequences[stop]), 1U);
  ASSERT_TRUE(sequence_frame(in, in.sequences[stop], 0, frame));
  EXPECT_FLOAT_EQ(frame.speed, 1.0F);
  // No "version" key is version 0, and the migration stamps it up to what this build writes --
  // which moves nothing, since 0 and 1 hold the identical data
  EXPECT_EQ(in.version, kSpriteSheetVersion);
}

TEST_F(LevelIo, ARepeatedFrameRoundTripsWithItsOffsets)
{
  project::reset(*pr_a);
  const std::size_t sheet = project::add_sprite_sheet(*pr_a, "crystal");
  pr_a->sprites[sheet].atlas = "assets/atlases/crystal.png";
  const FrameGroup groups[] = {
    {.layout = FrameLayout::kGrid, .rect = {0, 0, 16, 16}, .rows = 1, .cols = 2, .speeds_first = 0, .speeds_count = 2},
    {.layout = FrameLayout::kRepeat,
     .rect = {32, 0, 16, 24},
     .aabb = {4, 16, 8, 8},
     .flip_x = true,
     .sorting = {0, 0, 0, 12},
     .has_sorting = true,
     .speed = 0.5F,
     .has_speed = true,
     .offsets_first = 0,
     .offsets_count = 4},
    {.rect = {48, 0, 16, 16}}};
  const float speeds[] = {1, 2};
  const FrameOffset offsets[] = {{0, 0}, {0.25F, -2}, {0, -3.5F}, {-1, 0}};
  const FrameGroup alone{.layout = FrameLayout::kRepeat, .rect = {0, 0, 8, 8}, .offsets_first = 0, .offsets_count = 1};
  const FrameOffset still[] = {{7, 9}};
  ASSERT_NE(set_sequence(pr_a->sprites[sheet], "bob", groups, 3, speeds, 2, offsets, 4), kNoSequence);
  ASSERT_NE(set_sequence(pr_a->sprites[sheet], "off", &alone, 1, nullptr, 0, still, 1), kNoSequence);
  const std::string path = temp("crystal.sprite.json");
  ASSERT_TRUE(save_sprite_sheet(path.c_str(), *pr_a, sheet, ctx).ok);
  const std::string written = read_text(path);
  EXPECT_NE(written.find(R"("type": "repeat")"), std::string::npos) << written;

  project::reset(*pr_b);
  std::size_t back = project::kNoSpriteSheet;
  // Twice: the second replaces the first, offsets and all
  for (int pass = 0; pass < 2; ++pass)
  {
    ASSERT_TRUE(load_sprite_sheet(path.c_str(), *pr_b, ctx, back).ok);
    const SpriteSheet& in = pr_b->sprites[back];
    ASSERT_EQ(in.offsets.size(), 5U);
    const SpriteSequence& bob = in.sequences[find_sequence(in, "bob")];
    ASSERT_EQ(frame_count(in, bob), 7U);
    for (std::size_t i = 0; i < 7; ++i)
    {
      SpriteFrame was;
      SpriteFrame now;
      ASSERT_TRUE(sequence_frame(pr_a->sprites[sheet], pr_a->sprites[sheet].sequences[0], i, was));
      ASSERT_TRUE(sequence_frame(in, bob, i, now));
      EXPECT_EQ(now.offset, was.offset) << i;
      EXPECT_EQ(now.rect, was.rect) << i;
      EXPECT_EQ(now.aabb, was.aabb) << i;
      EXPECT_EQ(now.flip_x, was.flip_x) << i;
      EXPECT_EQ(now.speed, was.speed) << i;
      EXPECT_EQ(in.groups[now.group].sorting.y_offset_max, pr_a->sprites[sheet].groups[was.group].sorting.y_offset_max);
    }
    SpriteFrame one;
    ASSERT_TRUE(sequence_frame(in, in.sequences[find_sequence(in, "off")], 0, one));
    EXPECT_EQ(one.offset, still[0]);
  }
  // And comes out again as it went in
  const std::string again = temp("crystal-again.sprite.json");
  ASSERT_TRUE(save_sprite_sheet(again.c_str(), *pr_b, back, ctx).ok);
  EXPECT_EQ(read_text(again), written);
}

TEST_F(LevelIo, ARepeatedFrameNeedsAnOffsetForEachTimeItIsShown)
{
  project::reset(*pr_a);
  std::size_t sheet = project::kNoSpriteSheet;
  const auto read = [&](std::string_view group) {
    const std::string path = temp("repeat.sprite.json");
    put_text(path, R"({"atlas":"a.png","sequences":{"a":[)" + std::string{group} + "]}}");
    return load_sprite_sheet(path.c_str(), *pr_a, ctx, sheet);
  };
  constexpr std::string_view kData = R"("data":{"rect":{"x":0,"y":0,"w":4,"h":4}})";
  const std::string head = std::string{R"({"type":"repeat",)"} + std::string{kData};
  // By hand, a direction it does not move in can be left out
  ASSERT_TRUE(read(head + R"(,"offsets":[{},{"x":3},{"y":-1.5}]})").ok);
  const SpriteSheet& in = pr_a->sprites[sheet];
  ASSERT_EQ(in.offsets.size(), 3U);
  EXPECT_EQ(in.offsets[0], FrameOffset{});
  EXPECT_EQ(in.offsets[1], (FrameOffset{3, 0}));
  EXPECT_EQ(in.offsets[2], (FrameOffset{0, -1.5F}));

  EXPECT_FALSE(read(head + "}").ok);
  EXPECT_FALSE(read(head + R"(,"offsets":[]})").ok);
  EXPECT_FALSE(read(head + R"(,"offsets":3})").ok);
  EXPECT_FALSE(read(head + R"(,"offsets":[1,2]})").ok);
  EXPECT_FALSE(read(head + R"(,"offsets":[{"x":"left"}]})").ok);
  EXPECT_FALSE(read(R"({"type":"repeat","offsets":[{"x":1}]})").ok);
}

TEST_F(LevelIo, ASheetFromALaterLvlIsReadAndKeepsItsOwnVersion)
{
  // A version this build has never heard of: read as far as it is understood rather than refused,
  // since a later shape is far likelier to have appended something than to have moved what is here
  // -- and NOT stamped down to ours, which would claim it had been understood.
  const std::string path = temp("later.sprite.json");
  put_text(path, R"({
  "atlas": "assets/atlases/red.png",
  "version": 9999,
  "sequences": {
    "red_walk_down": [
      {"rect": {"x": 0, "y": 0, "w": 32, "h": 32}}
    ]
  }
})");
  project::reset(*pr_a);
  std::size_t sheet = project::kNoSpriteSheet;
  ASSERT_TRUE(load_sprite_sheet(path.c_str(), *pr_a, ctx, sheet).ok);
  EXPECT_EQ(pr_a->sprites[sheet].version, 9999U);
  EXPECT_EQ(pr_a->sprites[sheet].sequences.size(), 1U);
}

TEST_F(LevelIo, AnAnimationSetRoundTripsAndKeepsAnActionLvlDoesNotKnow)
{
  project::reset(*pr_a);
  const std::size_t set = project::add_animation_set(*pr_a, "red");
  ASSERT_NE(set, project::kNoAnimationSet);
  AnimationSet& out = pr_a->animations[set];
  out.has_preview = true;
  out.preview.frames = "red_idle_down";
  ASSERT_TRUE(set_binding(out, "Move", "Down", AnimationEntry{.frames = "red_walk_down"}));
  ASSERT_TRUE(set_binding(
    out,
    "Stopping",
    "UpRight",
    AnimationEntry{.frames = "red_stop_up_right", .reversed = true, .frame_multiplier = 2, .frame_tint = 0xFF00FF00U}));
  // An action a later gft gained: lvl has no row for it, and must still not lose it
  ASSERT_TRUE(set_binding(out, "Swim", "Left", AnimationEntry{.frames = "red_swim_left"}));

  const std::string path = temp("red.animation.json");
  ASSERT_TRUE(save_animation_set(path.c_str(), *pr_a, set, ctx).ok);

  project::reset(*pr_b);
  std::size_t back = project::kNoAnimationSet;
  ASSERT_TRUE(load_animation_set(path.c_str(), *pr_b, ctx, back).ok);
  const AnimationSet& in = pr_b->animations[back];
  EXPECT_EQ(in.name, std::string_view{"red"});
  EXPECT_EQ(in.kind, AnimationKind::kObject);
  EXPECT_TRUE(in.has_preview);
  EXPECT_EQ(in.preview.frames, std::string_view{"red_idle_down"});
  ASSERT_EQ(in.bindings.size(), 3U);

  const std::size_t move = find_binding(in, "Move", "Down");
  ASSERT_NE(move, kNoBinding);
  EXPECT_TRUE(in.bindings[move].entry.terse());
  EXPECT_TRUE(known_binding(in, in.bindings[move]));

  const std::size_t stopping = find_binding(in, "Stopping", "UpRight");
  ASSERT_NE(stopping, kNoBinding);
  EXPECT_TRUE(in.bindings[stopping].entry.reversed);
  EXPECT_EQ(in.bindings[stopping].entry.frame_multiplier, 2U);
  EXPECT_EQ(in.bindings[stopping].entry.frame_tint, 0xFF00FF00U);

  const std::size_t swim = find_binding(in, "Swim", "Left");
  ASSERT_NE(swim, kNoBinding);
  EXPECT_EQ(in.bindings[swim].entry.frames, std::string_view{"red_swim_left"});
  EXPECT_FALSE(known_binding(in, in.bindings[swim]));

  // As text, which is how gft's own files have it, so the one written reads like them; and the
  // number it spells is taken too
  std::string text = read_text(path);
  EXPECT_NE(text.find("\"frame_tint\": \"FF00FF00\""), std::string::npos) << text;
  text.replace(text.find("\"FF00FF00\""), 10, "4278255360");
  std::ofstream{path} << text;
  std::size_t again = project::kNoAnimationSet;
  ASSERT_TRUE(load_animation_set(path.c_str(), *pr_b, ctx, again).ok);
  EXPECT_EQ(
    pr_b->animations[again].bindings[find_binding(pr_b->animations[again], "Stopping", "UpRight")].entry.frame_tint,
    0xFF00FF00U);
  text.replace(text.find("4278255360"), 10, "\"FF00FFZZ\"");
  std::ofstream{path} << text;
  EXPECT_FALSE(load_animation_set(path.c_str(), *pr_b, ctx, again).ok);
}

TEST_F(LevelIo, AStaticAnimationSetIsToldFromAnObjectsByItsOwnKeys)
{
  // gft's assets/animation/brown_door.json: activity states holding an entry each, rather than
  // actions holding a direction each. Which shape a file is follows from its keys, since the two
  // differ in depth and nothing in the file says which it is.
  const std::string path = temp("brown_door.json");
  put_text(path, R"({
  "preview": {"frames": "poke_brown_door_with_window_closed", "reversed": false},
  "animations": {
    "Active": {"frames": "poke_brown_door_with_window_open", "reversed": false},
    "Inactive": {"frames": "poke_brown_door_with_window_closed", "reversed": false},
    "TransitionToInactive": {"frames": "poke_brown_door_with_window_opening", "reversed": true}
  }
})");
  project::reset(*pr_a);
  std::size_t set = project::kNoAnimationSet;
  ASSERT_TRUE(load_animation_set(path.c_str(), *pr_a, ctx, set).ok);
  {
    const AnimationSet& in = pr_a->animations[set];
    EXPECT_EQ(in.kind, AnimationKind::kStatic);
    ASSERT_EQ(in.bindings.size(), 3U);
    const std::size_t off = find_binding(in, "TransitionToInactive", "");
    ASSERT_NE(off, kNoBinding);
    EXPECT_TRUE(in.bindings[off].entry.reversed);
    EXPECT_TRUE(known_binding(in, in.bindings[off]));
    EXPECT_EQ(in.preview.frames, std::string_view{"poke_brown_door_with_window_closed"});
  }
  // It is written back in the same shape, so saving a static set does not turn it into an object's
  const std::string again = temp("brown_door-again.json");
  ASSERT_TRUE(save_animation_set(again.c_str(), *pr_a, set, ctx).ok);
  project::reset(*pr_b);
  std::size_t back = project::kNoAnimationSet;
  ASSERT_TRUE(load_animation_set(again.c_str(), *pr_b, ctx, back).ok);
  EXPECT_EQ(pr_b->animations[back].kind, AnimationKind::kStatic);
  EXPECT_NE(find_binding(pr_b->animations[back], "Active", ""), kNoBinding);
}

TEST_F(LevelIo, AnAnimationSetRoundTripsWhatIsPlayedInASeason)
{
  project::reset(*pr_a);
  const std::size_t red = project::add_animation_set(*pr_a, "red");
  const std::size_t oak = project::add_animation_set(*pr_a, "oak");
  AnimationSet& object = pr_a->animations[red];
  ASSERT_TRUE(set_binding(object, "Move", "Down", {.frames = "red_walk_down"}));
  ASSERT_TRUE(set_binding(object, "Move", "Down", {.frames = "red_trudge_down", .frame_multiplier = 2}, "winter"));
  ASSERT_TRUE(set_binding(object, "Move", "Up", {.frames = "red_trudge_up"}, "winter"));
  // One the project need not have, kept as it was
  ASSERT_TRUE(set_binding(object, "Idle", "Down", {.frames = "red_drenched"}, "monsoon"));
  // Nothing all year, so only the season's own keys say which kind of set it is
  pr_a->animations[oak].kind = AnimationKind::kStatic;
  ASSERT_TRUE(set_binding(pr_a->animations[oak], "Active", "", {.frames = "oak_bare"}, "winter"));

  const std::string red_path = temp("red.animation.json");
  const std::string oak_path = temp("oak.animation.json");
  ASSERT_TRUE(save_animation_set(red_path.c_str(), *pr_a, red, ctx).ok);
  ASSERT_TRUE(save_animation_set(oak_path.c_str(), *pr_a, oak, ctx).ok);
  EXPECT_NE(read_text(oak_path).find("\"seasons\""), std::string::npos);

  project::reset(*pr_b);
  std::size_t back = project::kNoAnimationSet;
  ASSERT_TRUE(load_animation_set(red_path.c_str(), *pr_b, ctx, back).ok);
  const AnimationSet& in = pr_b->animations[back];
  EXPECT_EQ(in.kind, AnimationKind::kObject);
  ASSERT_EQ(in.bindings.size(), 4U);
  EXPECT_EQ(in.bindings[find_binding(in, "Move", "Down")].entry.frames, std::string_view{"red_walk_down"});
  const std::size_t winter = find_binding(in, "Move", "Down", "winter");
  ASSERT_NE(winter, kNoBinding);
  EXPECT_EQ(in.bindings[winter].entry.frames, std::string_view{"red_trudge_down"});
  EXPECT_EQ(in.bindings[winter].entry.frame_multiplier, 2U);
  EXPECT_EQ(find_binding(in, "Move", "Up"), kNoBinding);
  EXPECT_NE(find_binding(in, "Move", "Up", "winter"), kNoBinding);
  EXPECT_NE(find_binding(in, "Idle", "Down", "monsoon"), kNoBinding);

  ASSERT_TRUE(load_animation_set(oak_path.c_str(), *pr_b, ctx, back).ok);
  EXPECT_EQ(pr_b->animations[back].kind, AnimationKind::kStatic);
  EXPECT_NE(find_binding(pr_b->animations[back], "Active", "", "winter"), kNoBinding);

  // A set that is the same all year is written as it was before there were any seasons
  pr_a->animations[oak].bindings.clear();
  ASSERT_TRUE(set_binding(pr_a->animations[oak], "Active", "", {.frames = "oak"}));
  ASSERT_TRUE(save_animation_set(oak_path.c_str(), *pr_a, oak, ctx).ok);
  EXPECT_EQ(read_text(oak_path).find("seasons"), std::string::npos);

  for (const char* bad :
       {R"({"animations": {}, "seasons": []})",
        R"({"animations": {}, "seasons": {"": {"Active": "oak"}}})",
        R"({"animations": {"Active": "oak"}, "seasons": {"winter": "oak_bare"}})",
        R"({"animations": {"Active": "oak"}, "seasons": {"winter": {"Active": 3}}})"})
  {
    put_text(oak_path, bad);
    EXPECT_FALSE(load_animation_set(oak_path.c_str(), *pr_b, ctx, back).ok) << bad;
  }
}

TEST_F(LevelIo, AFileThatIsNeitherKindIsRefused)
{
  const std::string path = temp("not-a-sheet.json");
  put_text(path, R"({"atlas": "a.png"})");
  project::reset(*pr_a);
  std::size_t sheet = project::kNoSpriteSheet;
  EXPECT_FALSE(load_sprite_sheet(path.c_str(), *pr_a, ctx, sheet).ok);
  std::size_t set = project::kNoAnimationSet;
  EXPECT_FALSE(load_animation_set(path.c_str(), *pr_a, ctx, set).ok);
  // A frame group of a type lvl does not know is frames it would silently drop, so it is refused
  const std::string odd = temp("odd-type.json");
  put_text(odd, R"({"atlas":"a.png","sequences":{"a":[{"type":"spiral","rect":{"w":1,"h":1}}]}})");
  EXPECT_FALSE(load_sprite_sheet(odd.c_str(), *pr_a, ctx, sheet).ok);
}

namespace
{

/// Reads a JSON file and hands its document to <code>fn</code>
template <typename Fn> void read_json(memory::Arena& arena, const std::string& path, Fn&& fn)
{
  json::Installation installation{arena};
  const Status read = json::read_file(path.c_str(), [&](const Json& j) {
    fn(j);
    return Status::okay();
  });
  ASSERT_TRUE(read.ok) << read;
}

/// What a cell is written as: the encoding the level files use
long long code_of(TileRef t) { return t.empty() ? -1 : t.tileset * 65536LL + t.tile; }
long long code_of(int v) { return v; }

}  // namespace

TEST_F(LevelIo, SectorsHoldEveryCellTheGameReads)
{
  Level original{doc_a};
  populate(*pr_a, original);
  // One layer the game never draws, one it needs whether or not the editor shows it
  const auto hidden = add_layer(original, LayerKind::kTiles, "scratchpad");
  original.layers[hidden].visible = false;
  const auto levels = add_layer(original, LayerKind::kLevel, "terraces");
  original.layers[levels].visible = false;
  plane<IdGrid>(original.layers[levels]).at(36, 22) = 3;

  // 37x23 in tens: neither side divides evenly, so the last column and row are cut short
  const auto dir = temp("sectors_whole");
  const auto saved = save_sectors(dir.c_str(), *pr_a, original, 10, ctx, CellStorage::kInline);
  ASSERT_TRUE(saved.ok) << saved;

  // Which level layer each exported one is, by position
  std::vector<std::size_t> exported;
  read_json(workers[0].json, dir + "/index.json", [&](const Json& j) {
    EXPECT_EQ(j["format"].get<std::string>(), "lvl-sectors");
    EXPECT_EQ(j["sector_size"].get<int>(), 10);
    EXPECT_EQ(j["sectors"][0].get<int>(), 4);
    EXPECT_EQ(j["sectors"][1].get<int>(), 3);
    EXPECT_EQ(j["portals"].size(), original.registry.view<Portal>().size());
    // Which is there for the one that has it, and only there
    EXPECT_EQ(j["portals"][0]["arrival_offset"][0], -1.5F);
    EXPECT_FALSE(j["portals"][1].contains("arrival_offset"));
    EXPECT_EQ(j["portals"][0]["door"], "cave_door");
    EXPECT_FALSE(j["portals"][1].contains("door"));
    for (const auto& layer : j["layers"])
    {
      const auto name = layer["name"].get<std::string>();
      EXPECT_FALSE(layer.contains("data"));
      EXPECT_NE(name, "scratchpad") << "a hidden tile layer is not drawn";
      for (std::size_t i = 0; i < original.layers.size(); ++i)
      {
        if (original.layers[i].name == name and !is_scalar(original.layers[i].kind))
        {
          exported.push_back(i);
          if (original.layers[i].kind == LayerKind::kTiles)
          {
            std::set<long long> cells;
            for (const auto t : plane<TileGrid>(original.layers[i]).values)
            {
              cells.insert(code_of(t));
            }
            cells.erase(-1);
            std::set<long long> palette;
            for (const auto& c : layer["palette"])
            {
              palette.insert(c.get<long long>());
            }
            EXPECT_EQ(palette, cells) << name;
          }
        }
      }
    }
  });
  EXPECT_NE(std::find(exported.begin(), exported.end(), levels), exported.end());

  // Put back together, the sectors are the level
  std::vector<std::vector<long long>> cells(exported.size());
  for (std::size_t k = 0; k < exported.size(); ++k)
  {
    cells[k].assign(37 * 23, original.layers[exported[k]].kind == LayerKind::kTiles ? -1 : 0);
  }
  for (int y = 0; y < 3; ++y)
  {
    for (int x = 0; x < 4; ++x)
    {
      const auto path = dir + "/" + std::to_string(x) + "_" + std::to_string(y) + ".json";
      read_json(workers[0].json, path, [&](const Json& j) {
        const int w = j["size"][0].get<int>();
        const int h = j["size"][1].get<int>();
        EXPECT_EQ(w, x == 3 ? 7 : 10);
        EXPECT_EQ(h, y == 2 ? 3 : 10);
        for (const auto& layer : j["layers"])
        {
          if (layer["layer"].get<std::size_t>() >= exported.size())
          {
            continue;  // what the weather is seeded from, which comes last and has tests of its own
          }
          auto& out = cells.at(layer["layer"].get<std::size_t>());
          int at = 0;
          const auto& runs = layer["runs"];
          for (std::size_t r = 0; r < runs.size(); r += 2)
          {
            for (int n = runs[r + 1].get<int>(); n > 0; --n, ++at)
            {
              out[static_cast<std::size_t>((y * 10 + at / w) * 37 + x * 10 + at % w)] = runs[r].get<long long>();
            }
          }
          EXPECT_EQ(at, w * h) << "a layer's runs cover its sector exactly";
        }
      });
    }
  }
  for (std::size_t k = 0; k < exported.size(); ++k)
  {
    std::vector<long long> expected;
    std::visit(
      [&](const auto& grid) {
        for (const auto v : grid.values)
        {
          if constexpr (std::is_same_v<std::decay_t<decltype(v)>, TileRef>)
          {
            expected.push_back(code_of(v));
          }
          else
          {
            expected.push_back(code_of(static_cast<int>(v)));
          }
        }
      },
      original.layers[exported[k]].data);
    EXPECT_EQ(cells[k], expected) << original.layers[exported[k]].name;
  }
}

TEST_F(LevelIo, SectorsCarryTheFirstHeightmapLastAndInWholeSteps)
{
  Level original{doc_a};
  create_default(original, Settings{.name = "hills", .extents = {13, 9}});
  original.layers.clear();
  const auto heights = add_layer(original, LayerKind::kHeight, "hills");
  original.layers[heights].visible = false;
  plane<ScalarGrid>(original.layers[add_layer(original, LayerKind::kHeight, "unused")]).at(0, 0) = 50.0F;
  add_layer(original, LayerKind::kTiles, "ground");
  auto& terraces = plane<IdGrid>(original.layers[add_layer(original, LayerKind::kLevel, "terraces")]);
  std::fill(terraces.values.begin(), terraces.values.end(), 2);
  terraces.at(12, 8) = 7;
  auto& height = plane<ScalarGrid>(original.layers[heights]);
  for (int y = 0; y < 9; ++y)
  {
    for (int x = 0; x < 13; ++x)
    {
      height.at(x, y) = -0.5F + 0.02F * static_cast<float>(x * y);
    }
  }
  const auto dir = temp("sectors_height");
  ASSERT_TRUE(save_sectors(dir.c_str(), *pr_a, original, 5, ctx, CellStorage::kInline).ok);
  float low = 0.0F;
  float high = 0.0F;
  read_json(workers[0].json, dir + "/index.json", [&](const Json& j) {
    const auto& layers = j["layers"];
    ASSERT_EQ(layers.size(), 3UL) << "the second heightmap is not what elevation is read from";
    EXPECT_EQ(layers[1]["cell_range"][0].get<int>(), 2);
    EXPECT_EQ(layers[1]["cell_range"][1].get<int>(), 7);
    EXPECT_EQ(layers[2]["name"].get<std::string>(), "hills");
    EXPECT_EQ(layers[2]["kind"].get<std::string>(), "height");
    EXPECT_EQ(layers[2]["steps"].get<int>(), 65535);
    low = layers[2]["cell_range"][0].get<float>();
    high = layers[2]["cell_range"][1].get<float>();
  });
  EXPECT_EQ(low, height.at(0, 0));
  EXPECT_EQ(high, height.at(12, 8));
  read_json(workers[0].json, dir + "/2_1.json", [&](const Json& j) {
    const auto& layer = j["layers"].back();
    ASSERT_EQ(layer["layer"].get<int>(), 2);
    int at = 0;
    const auto& runs = layer["runs"];
    for (std::size_t r = 0; r < runs.size(); r += 2)
    {
      for (int n = runs[r + 1].get<int>(); n > 0; --n, ++at)
      {
        const float expected = height.at(10 + at % 3, 5 + at / 3);
        EXPECT_NEAR(low + (high - low) * runs[r].get<float>() / 65535.0F, expected, 1e-4F) << at;
      }
    }
    EXPECT_EQ(at, 3 * 4);
  });

  // A flat one says nothing, so there is no such layer
  std::fill(height.values.begin(), height.values.end(), 3.0F);
  ASSERT_TRUE(save_sectors(dir.c_str(), *pr_a, original, 5, ctx, CellStorage::kInline).ok);
  read_json(workers[0].json, dir + "/index.json", [&](const Json& j) { EXPECT_EQ(j["layers"].size(), 2UL); });
}

TEST_F(LevelIo, SectorsCarryWhatTheWeatherStartsWithBeforeTheHeightmap)
{
  Level original{doc_a};
  create_default(original, Settings{.name = "bog", .extents = {13, 9}});
  original.layers.clear();
  const auto hills = add_layer(original, LayerKind::kHeight, "hills");
  plane<ScalarGrid>(original.layers[hills]).at(12, 8) = 1.0F;
  // In no order, and hidden or not; only the first of a kind counts, and only if it says anything
  const auto soaked = add_layer(original, LayerKind::kMoisture, "soaked");
  original.layers[soaked].visible = false;
  plane<ScalarGrid>(original.layers[soaked]).at(11, 6) = 0.25F;
  const auto air = add_layer(original, LayerKind::kHumidity, "air");
  auto& humidity = plane<ScalarGrid>(original.layers[air]);
  humidity.at(10, 5) = 1.2345F;
  humidity.at(11, 5) = 0.0001F;
  humidity.at(12, 5) = 1e30F;
  humidity.at(10, 6) = -2.0F;
  plane<ScalarGrid>(original.layers[add_layer(original, LayerKind::kHumidity, "draft")]).at(0, 0) = 1.0F;
  add_layer(original, LayerKind::kAccumulation, "says nothing");
  add_layer(original, LayerKind::kTiles, "ground");

  const auto dir = temp("sectors_moisture");
  ASSERT_TRUE(save_sectors(dir.c_str(), *pr_a, original, 5, ctx, CellStorage::kInline).ok);
  read_json(workers[0].json, dir + "/index.json", [&](const Json& j) {
    const auto& layers = j["layers"];
    ASSERT_EQ(layers.size(), 4UL);
    const char* kNames[] = {"ground", "air", "soaked", "hills"};
    for (std::size_t i = 0; i < 4; ++i)
    {
      EXPECT_EQ(layers[i]["name"].get<std::string>(), kNames[i]);
    }
    EXPECT_EQ(layers[1]["kind"].get<std::string>(), "humidity");
    EXPECT_EQ(layers[1]["steps"].get<int>(), 1000);
    EXPECT_EQ(layers[2]["kind"].get<std::string>(), "moisture");
    EXPECT_EQ(layers[2]["steps"].get<int>(), 1000);
  });
  read_json(workers[0].json, dir + "/2_1.json", [&](const Json& j) {
    const auto& layers = j["layers"];
    ASSERT_EQ(layers.size(), 3UL);
    EXPECT_EQ(layers[0]["layer"].get<int>(), 1);
    EXPECT_EQ(layers[0]["runs"].get<std::vector<int>>(), (std::vector<int>{1235, 1, 1, 1, 65535, 1, 0, 9}));
    EXPECT_EQ(layers[1]["layer"].get<int>(), 2);
    EXPECT_EQ(layers[1]["runs"].get<std::vector<int>>(), (std::vector<int>{0, 4, 250, 1, 0, 7}));
    EXPECT_EQ(layers[2]["layer"].get<int>(), 3);
  });
  // Nothing is said of the first sector, so it holds nothing
  read_json(workers[0].json, dir + "/0_0.json", [&](const Json& j) { EXPECT_TRUE(j["layers"].empty()); });
}

TEST_F(LevelIo, ExportingFewerSectorsRemovesTheOnesLeftOver)
{
  Level original{doc_a};
  populate(*pr_a, original);
  const auto dir = temp("sectors_shrunk");
  std::filesystem::remove_all(dir);
  ASSERT_TRUE(save_sectors(dir.c_str(), *pr_a, original, 10, ctx).ok);
  ASSERT_TRUE(file::exists((dir + "/3_2.json").c_str()));
  // Not something an export writes, so not something it may remove
  std::ofstream{dir + "/9_9.json.bak"} << "mine";
  std::ofstream{dir + "/notes.json"} << "mine";
  ASSERT_TRUE(save_sectors(dir.c_str(), *pr_a, original, 20, ctx).ok);
  EXPECT_TRUE(file::exists((dir + "/1_1.json").c_str()));
  EXPECT_FALSE(file::exists((dir + "/2_0.json").c_str()));
  EXPECT_FALSE(file::exists((dir + "/3_2.json").c_str()));
  EXPECT_TRUE(file::exists((dir + "/9_9.json.bak").c_str()));
  EXPECT_TRUE(file::exists((dir + "/notes.json").c_str()));
}

TEST_F(LevelIo, SectorsThatCannotBeMadeAreReportedNotFatal)
{
  Level original{doc_a};
  populate(*pr_a, original);
  EXPECT_FALSE(save_sectors(temp("sectors_zero").c_str(), *pr_a, original, 0, ctx).ok);
  // A file where the folder should go
  const auto blocked = temp("sectors_blocked");
  std::ofstream{blocked} << "in the way";
  EXPECT_FALSE(save_sectors(blocked.c_str(), *pr_a, original, 10, ctx).ok);
  // Cells of a tileset the project does not have
  plane<TileGrid>(original.layers[1]).at(0, 0) = TileRef{7, 0};
  EXPECT_FALSE(save_sectors(temp("sectors_unknown").c_str(), *pr_a, original, 10, ctx).ok);
}

namespace
{

/// Names of the files of grids in a folder
std::set<std::string> grids_in(const std::string& folder)
{
  std::set<std::string> names;
  for (const auto& entry : std::filesystem::directory_iterator{folder})
  {
    if (entry.path().extension() == ".grid")
    {
      names.insert(entry.path().filename().string());
    }
  }
  return names;
}

std::string text_of(const std::string& path)
{
  std::ifstream in{path, std::ios::binary};
  return {std::istreambuf_iterator<char>{in}, {}};
}

/// A folder of its own for a test, empty
std::string folder_for(const char* name)
{
  const auto folder = std::string{::testing::TempDir()} + name;
  std::filesystem::remove_all(folder);
  std::filesystem::create_directories(folder);
  return folder;
}

/// Reads two JSON files, of which only one can be open at a time with <code>read_json</code>
template <typename Fn> void read_both(memory::Arena& arena, const std::string& a, const std::string& b, Fn&& fn)
{
  json::Installation installation{arena};
  const auto status = json::read_file(a.c_str(), [&](const Json& ja) {
    return json::read_file(b.c_str(), [&](const Json& jb) {
      fn(ja, jb);
      return Status::okay();
    });
  });
  ASSERT_TRUE(status.ok) << status;
}

/// The cells that the "runs" of a sector's layer come to, whichever way it has them
std::vector<long long> expand(const std::string& sector, const Json& runs, std::size_t count)
{
  std::vector<long long> out;
  if (runs.is_array())
  {
    for (std::size_t r = 0; r < runs.size(); r += 2)
    {
      out.insert(out.end(), runs[r + 1].get<std::size_t>(), runs[r].get<long long>());
    }
    return out;
  }
  grid_blob::Link link;
  const Status parsed = grid_blob::load(runs, link);
  EXPECT_TRUE(parsed.ok) << parsed;
  EXPECT_EQ(static_cast<std::size_t>(link.width * link.height), count);
  std::vector<char> bytes(count * grid_blob::cell_bytes(link.type));
  const Status read = grid_blob::read(sector.c_str(), link, bytes.data());
  EXPECT_TRUE(read.ok) << read;
  for (std::size_t i = 0; i < count; ++i)
  {
    std::int32_t v = 0;
    std::memcpy(&v, bytes.data() + i * grid_blob::cell_bytes(link.type), grid_blob::cell_bytes(link.type));
    out.push_back(v);
  }
  return out;
}

}  // namespace

TEST_F(LevelIo, AProjectsLevelHasItsCellsInAFileBesideIt)
{
  Level original{doc_a};
  populate(*pr_a, original);
  const auto folder = folder_for("linked");
  const auto path = folder + "/meadow.json";
  const auto inline_path = folder + "/inline.json";
  ASSERT_TRUE(save_level(path.c_str(), *pr_a, original, ctx, LevelScope::kProject).ok);
  ASSERT_TRUE(save_level(inline_path.c_str(), *pr_a, original, ctx, LevelScope::kProject, CellStorage::kInline).ok);
  const auto grids = grids_in(folder);
  ASSERT_EQ(grids.size(), 1UL);
  EXPECT_EQ(grids.begin()->rfind("meadow.", 0), 0UL);

  read_json(workers[0].json, path, [&](const Json& j) {
    ASSERT_EQ(j["layers"].size(), original.layers.size());
    for (std::size_t i = 0; i < original.layers.size(); ++i)
    {
      const auto& data = j["layers"][i]["data"];
      ASSERT_TRUE(data.is_object()) << i;
      EXPECT_EQ(data["blob"].get<std::string>(), *grids.begin());
      // As the game has to find them: see gft's data/lvl/level.cpp
      const auto kind = original.layers[i].kind;
      const char* type = kind == LayerKind::kTiles ? "i32"
        : kind == LayerKind::kCollision            ? "u8"
        : is_scalar(kind)                          ? "f32"
                                                   : "u16";
      EXPECT_EQ(data["type"].get<std::string>(), type) << i;
      EXPECT_EQ(data["size"][0].get<int>(), 37);
      EXPECT_EQ(data["size"][1].get<int>(), 23);
    }
  });
  read_json(workers[0].json, inline_path, [&](const Json& j) {
    for (const auto& layer : j["layers"])
    {
      EXPECT_TRUE(layer["data"].is_array());
    }
  });

  // Each opens, and made into the other it is byte for byte what the other was
  Level loaded{doc_b};
  for (const auto& [from, to, cells] :
       {std::tuple{path, inline_path, CellStorage::kInline}, std::tuple{inline_path, path, CellStorage::kLinked}})
  {
    const auto read = load_level(from.c_str(), *pr_a, loaded, ctx);
    ASSERT_TRUE(read.ok) << read;
    expect_equal_layers(original, loaded);
    const auto again = folder + "/again/" + std::filesystem::path{to}.filename().string();
    std::filesystem::create_directories(folder + "/again");
    ASSERT_TRUE(save_level(again.c_str(), *pr_a, loaded, ctx, LevelScope::kProject, cells).ok);
    expect_same_file(to, again);
  }
  ASSERT_EQ(grids_in(folder + "/again"), grids);
  expect_same_file(folder + "/" + *grids.begin(), folder + "/again/" + *grids.begin());

  // A file on its own is all there is to it, unless it is asked not to be
  const auto alone = folder_for("linked_alone");
  ASSERT_TRUE(save_level((alone + "/meadow.json").c_str(), *pr_a, original, ctx).ok);
  EXPECT_TRUE(grids_in(alone).empty());
  ASSERT_TRUE(
    save_level((alone + "/meadow.json").c_str(), *pr_a, original, ctx, LevelScope::kStandalone, CellStorage::kLinked)
      .ok);
  EXPECT_EQ(grids_in(alone).size(), 1UL);
  ASSERT_TRUE(load_level((alone + "/meadow.json").c_str(), *pr_b, loaded, ctx).ok);
  expect_equal(*pr_a, original, *pr_b, loaded);
}

TEST_F(LevelIo, ALevelMayHaveSomeLayersLinkedAndOthersNot)
{
  Level original{doc_a};
  populate(*pr_a, original);
  const auto folder = folder_for("linked_mixed");
  const auto path = folder + "/meadow.json";
  const auto inline_path = folder + "/inline.json";
  ASSERT_TRUE(save_level(path.c_str(), *pr_a, original, ctx, LevelScope::kProject).ok);
  ASSERT_TRUE(save_level(inline_path.c_str(), *pr_a, original, ctx, LevelScope::kProject, CellStorage::kInline).ok);
  std::string mixed;
  read_both(workers[0].json, path, inline_path, [&](const Json& linked, const Json& j) {
    Json both = linked;
    for (std::size_t i = 0; i < both["layers"].size(); i += 2)
    {
      both["layers"][i]["data"] = j["layers"][i]["data"];
    }
    const JsonString text = json::dump(both, 1);
    mixed.assign(text.data(), text.size());
  });
  std::ofstream{path} << mixed;
  Level loaded{doc_b};
  const auto status = load_level(path.c_str(), *pr_a, loaded, ctx);
  ASSERT_TRUE(status.ok) << status;
  expect_equal_layers(original, loaded);
}

TEST_F(LevelIo, SavingAgainLeavesNoCellsThatNothingHas)
{
  Level level{doc_a};
  populate(*pr_a, level);
  const auto folder = folder_for("linked_again");
  const auto path = folder + "/meadow.json";
  const auto save = [&](LevelScope scope = LevelScope::kProject) {
    const auto saved = save_level(path.c_str(), *pr_a, level, ctx, scope);
    EXPECT_TRUE(saved.ok) << saved;
  };
  save();
  const auto first = grids_in(folder);
  ASSERT_EQ(first.size(), 1UL);
  // With the same cells it is the same file, so what keeps versions of it has nothing to keep
  level.settings.seed += 1;
  save();
  EXPECT_EQ(grids_in(folder), first);

  plane<MaskGrid>(level.layers[3]).at(0, 0) = collision::kSolid;
  save();
  const auto second = grids_in(folder);
  ASSERT_EQ(second.size(), 1UL);
  EXPECT_NE(second, first);

  // Somebody's copy of the level has the same cells, which are not this one's to remove
  std::filesystem::copy_file(path, folder + "/meadow (copy).json");
  plane<MaskGrid>(level.layers[3]).at(1, 0) = collision::kSolid;
  save();
  EXPECT_EQ(grids_in(folder).size(), 2UL);
  Level copy{doc_b};
  ASSERT_TRUE(load_level((folder + "/meadow (copy).json").c_str(), *pr_a, copy, ctx).ok);
  EXPECT_EQ(plane<MaskGrid>(copy.layers[3]).at(0, 0), collision::kSolid);
  EXPECT_EQ(plane<MaskGrid>(copy.layers[3]).at(1, 0), collision::kNone);

  // And saved on its own it has them in itself
  std::filesystem::remove(folder + "/meadow (copy).json");
  save(LevelScope::kStandalone);
  EXPECT_TRUE(grids_in(folder).empty());
}

TEST_F(LevelIo, ASaveThatIsCutShortLeavesTheLevelAsItWas)
{
  Level level{doc_a};
  populate(*pr_a, level);
  const auto folder = folder_for("linked_cut");
  const auto path = folder + "/meadow.json";
  ASSERT_TRUE(save_level(path.c_str(), *pr_a, level, ctx, LevelScope::kProject).ok);
  const auto before = grids_in(folder);
  const auto text = text_of(path);
  auto& mask = plane<MaskGrid>(level.layers[3]);
  const auto was = mask.at(0, 0);
  const auto opens_as = [&](std::uint8_t cell) {
    Level loaded{doc_b};
    const auto status = load_level(path.c_str(), *pr_a, loaded, ctx);
    ASSERT_TRUE(status.ok) << status;
    EXPECT_EQ(plane<MaskGrid>(loaded.layers[3]).at(0, 0), cell);
  };
  mask.at(0, 0) = collision::kTrigger;

  // Before the cells are written: a folder is where the JSON's temporary file goes, and one where that of the
  // cells does
  std::string wanted;
  {
    const auto elsewhere = folder_for("linked_cut_name");
    ASSERT_TRUE(save_level((elsewhere + "/meadow.json").c_str(), *pr_a, level, ctx, LevelScope::kProject).ok);
    wanted = *grids_in(elsewhere).begin();
  }
  std::filesystem::create_directories(folder + "/" + wanted + ".tmp/in the way");
  EXPECT_FALSE(save_level(path.c_str(), *pr_a, level, ctx, LevelScope::kProject).ok);
  EXPECT_EQ(grids_in(folder), before);
  opens_as(was);
  std::filesystem::remove_all(folder + "/" + wanted + ".tmp");

  // Between the cells and the JSON
  std::filesystem::create_directories(path + ".tmp/in the way");
  EXPECT_FALSE(save_level(path.c_str(), *pr_a, level, ctx, LevelScope::kProject).ok);
  EXPECT_EQ(grids_in(folder).size(), 2UL);
  EXPECT_EQ(text_of(path), text);
  opens_as(was);
  std::filesystem::remove_all(path + ".tmp");

  // Between the JSON and the old cells being removed
  const auto old = text_of(folder + "/" + *before.begin());
  ASSERT_TRUE(save_level(path.c_str(), *pr_a, level, ctx, LevelScope::kProject).ok);
  EXPECT_EQ(grids_in(folder), std::set<std::string>{wanted});
  std::ofstream{folder + "/" + *before.begin(), std::ios::binary} << old;
  opens_as(collision::kTrigger);

  // The next one sees to what was left behind
  ASSERT_TRUE(save_level(path.c_str(), *pr_a, level, ctx, LevelScope::kProject).ok);
  EXPECT_EQ(grids_in(folder), std::set<std::string>{wanted});
}

TEST_F(LevelIo, CellsThatAreNotTheLevelsAreReportedNotFatal)
{
  Level original{doc_a};
  populate(*pr_a, original);
  const auto folder = folder_for("linked_bad");
  const auto path = folder + "/meadow.json";
  ASSERT_TRUE(save_level(path.c_str(), *pr_a, original, ctx, LevelScope::kProject).ok);
  const auto text = text_of(path);
  const auto blob = folder + "/" + *grids_in(folder).begin();
  const auto bytes = text_of(blob);
  Level loaded{doc_b};
  const auto fails_with = [&](const char* what) {
    const auto status = load_level(path.c_str(), *pr_a, loaded, ctx);
    EXPECT_FALSE(status.ok) << what;
    EXPECT_NE(status.message.view().find(what), std::string_view::npos) << status;
    EXPECT_NE(status.message.view().find("layer '"), std::string_view::npos) << status;
  };
  const auto edited = [&](const std::string& from, const std::string& to, const char* what) {
    std::string out = text;
    const auto at = out.find(from);
    ASSERT_NE(at, std::string::npos) << from;
    std::ofstream{path} << out.replace(at, from.size(), to);
    fails_with(what);
    std::ofstream{path} << text;
  };
  edited("\"size\":[37,23]", "\"size\":[23,37]", "expected 37x23");
  edited("\"type\":\"f32\"", "\"type\":\"i32\"", "expected f32");
  edited("\"blob\":\"", "\"blob\":\"../", "same folder");
  edited("\"checksum\":\"", "\"note\":\"", "checksum");

  std::ofstream{blob, std::ios::binary} << bytes.substr(0, bytes.size() / 2);
  fails_with("cut off");
  auto flipped = bytes;
  flipped[flipped.size() - 3] = static_cast<char>(~flipped[flipped.size() - 3]);
  std::ofstream{blob, std::ios::binary} << flipped;
  fails_with("meadow.");
  std::filesystem::remove(blob);
  fails_with("cannot open");
  std::ofstream{blob, std::ios::binary} << bytes;
  EXPECT_TRUE(load_level(path.c_str(), *pr_a, loaded, ctx).ok);
}

TEST_F(LevelIo, LinkedSectorsHoldTheSameCells)
{
  Level original{doc_a};
  populate(*pr_a, original);
  const auto linked = folder_for("sectors_linked");
  const auto inlined = folder_for("sectors_inline");
  ASSERT_TRUE(save_sectors(linked.c_str(), *pr_a, original, 10, ctx).ok);
  ASSERT_TRUE(save_sectors(inlined.c_str(), *pr_a, original, 10, ctx, CellStorage::kInline).ok);
  EXPECT_TRUE(grids_in(inlined).empty());
  expect_same_file(linked + "/index.json", inlined + "/index.json");
  std::size_t layers = 0;
  for (int y = 0; y < 3; ++y)
  {
    for (int x = 0; x < 4; ++x)
    {
      const auto stem = "/" + std::to_string(x) + "_" + std::to_string(y);
      // The game goes through it in order, and needs to know whose cells they are first
      EXPECT_EQ(text_of(linked + stem + ".json").find("{\"runs\""), std::string::npos);
      read_both(workers[0].json, linked + stem + ".json", inlined + stem + ".json", [&](const Json& a, const Json& b) {
        EXPECT_EQ(a["size"], b["size"]);
        const auto count = a["size"][0].get<std::size_t>() * a["size"][1].get<std::size_t>();
        ASSERT_EQ(a["layers"].size(), b["layers"].size());
        for (std::size_t i = 0; i < a["layers"].size(); ++i)
        {
          const auto& la = a["layers"][i];
          EXPECT_EQ(la["layer"], b["layers"][i]["layer"]);
          EXPECT_TRUE(la["runs"].is_object());
          EXPECT_EQ(la["runs"]["size"], a["size"]);
          EXPECT_EQ(
            expand(linked + stem + ".json", la["runs"], count),
            expand(inlined + stem + ".json", b["layers"][i]["runs"], count));
          ++layers;
        }
      });
    }
  }
  EXPECT_GT(layers, 20UL);
}

TEST_F(LevelIo, SectorsLeaveNoCellsOfAnExportBefore)
{
  Level level{doc_a};
  create_default(level, Settings{.name = "plain", .extents = {20, 10}});
  level.layers.clear();
  auto& mask = plane<MaskGrid>(level.layers[add_layer(level, LayerKind::kCollision, "walls")]);
  mask.at(0, 0) = collision::kSolid;
  mask.at(19, 9) = collision::kSolid;
  const auto folder = folder_for("sectors_cells");
  const auto save = [&](int size, CellStorage cells = CellStorage::kDefault) {
    ASSERT_TRUE(save_sectors(folder.c_str(), *pr_a, level, size, ctx, cells).ok);
  };
  save(5);
  // Only where there are any
  EXPECT_EQ(grids_in(folder), (std::set<std::string>{"0_0.grid", "3_1.grid"}));
  std::ofstream{folder + "/mine.grid"} << "mine";
  save(10);
  EXPECT_EQ(grids_in(folder), (std::set<std::string>{"0_0.grid", "1_0.grid", "mine.grid"}));
  mask.at(0, 0) = collision::kNone;
  save(10);
  EXPECT_EQ(grids_in(folder), (std::set<std::string>{"1_0.grid", "mine.grid"}));
  save(10, CellStorage::kInline);
  EXPECT_EQ(grids_in(folder), (std::set<std::string>{"mine.grid"}));
}
