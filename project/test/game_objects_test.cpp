/**
 * @copyright 2026-present Brian Cairl
 *
 * @file game_objects_test.cpp
 *
 * The characters, items, statics and lights of a project: naming them, handing them to each other,
 * and reading and writing them in the shape gft's own config has them.
 */

// C++ Standard Library
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>

// GTest
#include <gtest/gtest.h>

// LVL
#include "lvl/level/game_object.hpp"
#include "lvl/level/io.hpp"
#include "lvl/project/game_objects.hpp"
#include "lvl/project/io.hpp"
#include "lvl/project/project.hpp"

using namespace lvl;
using level::GameObjectKind;
using level::kNoGameObject;

namespace
{

struct Fixture
{
  Fixture()
  {
    memory::create(root, 48UL << 20, "test");
    memory::push(root, project_arena, 24UL << 20, "project");
    memory::push(root, worker.json, 4UL << 20, "io-json");
    memory::push(root, worker.scratch, 4UL << 20, "io-scratch");
    memory::push(root, shared, "io-shared");
    ctx.workers = &worker;
    ctx.worker_count = 1;
    ctx.shared = &shared;
  }

  ~Fixture() { memory::destroy(root); }

  Fixture(const Fixture&) = delete;
  Fixture& operator=(const Fixture&) = delete;

  memory::Arena root;
  memory::Arena project_arena;
  memory::Arena shared;
  level::IoWorker worker;
  level::IoContext ctx;
};

std::string temp_dir(const char* name)
{
  const std::filesystem::path dir = std::filesystem::path{::testing::TempDir()} / name;
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
  std::filesystem::create_directories(dir, ec);
  return dir.string();
}

void write_text(const std::string& path, std::string_view text) { std::ofstream{path} << text; }

std::string read_text(const std::string& path)
{
  std::ifstream in{path};
  return std::string{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

std::size_t
add(project::Project& p, GameObjectKind kind, std::string_view name, std::string_view type, std::string_view at = "a")
{
  level::GameObject object = level::make_game_object(kind, type);
  object.name.assign(name);
  object.level.assign(at);
  return project::add_game_object(p, object);
}

std::size_t find(const project::Project& p, std::string_view name)
{
  return project::find_game_object(p, GameObjectKind::kObject, name);
}

/// What gft's root.json looks like, with the lights under "scene" and the rest of the config beside them
constexpr std::string_view kGameConfig = R"({
  "config": {"memory": {"total": 1}},
  "scene": {"light_emitters": {"torch": {"world": "forest", "position": {"x": 38, "y": 40.5}, "radius": 48}}},
  "objects": {
    "player": {
      "type": "Player", "spawn": "player", "world": "forest", "animations": "assets/animation/red.json",
      "health": {"value": 200, "total": 250},
      "stamina": {"used": 1, "total": 8000, "cooling": 2, "cooling_rate": 20, "use_rate": 10},
      "position": {"linear": {"x": 12.5, "y": -3}, "angular": 0.25},
      "velocity": {"linear": {"x": 1, "y": 2}, "angular": 3},
      "properties": {"mass": 100.0, "inertia": 10.0},
      "attributes": {"resistances": {"cold": 5, "damage": 7}, "speed_bonus": 0.1, "bonus_equipment_slots": 2},
      "light_emitter": {"radius": 64.0},
      "speed_profile": {"slow_speed": 1, "move_speed": 2, "fast_speed": 3},
      "equipment": ["bow"],
      "charm": {"level": 3}
    },
    "bow": {"type": "RangedWeapon1", "world": "cave", "label": null, "equipment": []},
    "wisp": {"type": "Spirit", "world": "nowhere", "animations": {"preview": "inline"}}
  },
  "statics": {
    "door": {
      "type": "Portal", "action": "Inactive", "world": "forest", "material": "wood", "label": "A door",
      "description": "To those reading:\n\nBeyond this door is another level.",
      "status_applied": {"chargeup": 4, "effects": {"cold": 0, "wet": 9, "slowed": 0, "burning": 0, "poisoned": 1}}
    }
  }
})";

}  // namespace

TEST(GameObjects, NamesAreUniqueAmongAKind)
{
  Fixture f;
  project::Project p{f.project_arena};
  EXPECT_NE(add(p, GameObjectKind::kObject, "lamp", "Item"), kNoGameObject);
  EXPECT_EQ(add(p, GameObjectKind::kObject, "lamp", "Item"), kNoGameObject);
  EXPECT_EQ(add(p, GameObjectKind::kObject, "", "Item"), kNoGameObject);
  // gft keeps the three kinds in tables of their own
  EXPECT_NE(add(p, GameObjectKind::kLight, "lamp", ""), kNoGameObject);
  EXPECT_NE(
    project::find_game_object(p, GameObjectKind::kLight, "lamp"),
    project::find_game_object(p, GameObjectKind::kObject, "lamp"));

  EXPECT_EQ(project::unique_game_object_name(p, GameObjectKind::kObject, "sword").view(), "sword");
  EXPECT_EQ(project::unique_game_object_name(p, GameObjectKind::kObject, "lamp").view(), "lamp_1");
  EXPECT_EQ(project::unique_game_object_name(p, GameObjectKind::kStatic, "").view(), "static");
  add(p, GameObjectKind::kObject, "arrow_1", "Item");
  EXPECT_EQ(project::unique_game_object_name(p, GameObjectKind::kObject, "arrow_1").view(), "arrow_2");
  // As long as a name may be, it is shortened rather than coming back as one that is taken
  const std::string longest(Name::kMaxLength, 'x');
  add(p, GameObjectKind::kObject, longest, "Item");
  const Name shortened = project::unique_game_object_name(p, GameObjectKind::kObject, longest);
  EXPECT_EQ(find(p, shortened.view()), kNoGameObject);
}

TEST(GameObjects, CarryingIsATree)
{
  Fixture f;
  project::Project p{f.project_arena};
  const std::size_t player = add(p, GameObjectKind::kObject, "player", "Player", "forest");
  const std::size_t npc = add(p, GameObjectKind::kObject, "npc", "NonPlayer", "cave");
  const std::size_t bow = add(p, GameObjectKind::kObject, "bow", "RangedWeapon1", "forest");
  const std::size_t arrows = add(p, GameObjectKind::kObject, "arrows", "RangedWeapon1Ammo", "forest");
  const std::size_t lamp = add(p, GameObjectKind::kObject, "lamp", "Item", "forest");
  const std::size_t tree = add(p, GameObjectKind::kStatic, "tree", "Basic", "forest");
  p.game_objects[npc].x = 30.0F;

  ASSERT_TRUE(project::equip(p, bow, arrows).ok);
  ASSERT_TRUE(project::equip(p, player, bow).ok);
  EXPECT_EQ(project::carrier_of(p, arrows), bow);
  EXPECT_EQ(project::root_of(p, arrows), player);
  EXPECT_EQ(project::root_of(p, player), player);

  // Nothing carries itself, a character, or a tree; an item has no slots, and nor has a light
  EXPECT_FALSE(project::equip(p, arrows, bow).ok);
  EXPECT_FALSE(project::equip(p, bow, bow).ok);
  EXPECT_FALSE(project::equip(p, player, npc).ok);
  EXPECT_FALSE(project::equip(p, player, tree).ok);
  EXPECT_FALSE(project::equip(p, add(p, GameObjectKind::kLight, "torch", "", "forest"), lamp).ok);
  EXPECT_FALSE(project::equip(p, lamp, arrows).ok);

  // Handed on, it leaves whoever had it
  ASSERT_TRUE(project::equip(p, npc, bow).ok);
  EXPECT_EQ(p.game_objects[player].equipment_count, 0);
  EXPECT_EQ(project::root_of(p, arrows), npc);
  // Put down, it is where its carrier was
  project::unequip(p, bow);
  EXPECT_EQ(project::carrier_of(p, bow), kNoGameObject);
  EXPECT_EQ(p.game_objects[bow].level.view(), "cave");
  EXPECT_FLOAT_EQ(p.game_objects[bow].x, 30.0F);
  EXPECT_EQ(project::carrier_of(p, arrows), bow);
}

TEST(GameObjects, SlotsAreOrderedAndLimited)
{
  Fixture f;
  project::Project p{f.project_arena};
  const std::size_t bow = add(p, GameObjectKind::kObject, "bow", "RangedWeapon1");
  for (const char* name : {"a", "b", "c", "d"})
  {
    add(p, GameObjectKind::kObject, name, "RangedWeapon1Ammo");
  }
  ASSERT_TRUE(project::equip(p, bow, find(p, "a")).ok);
  ASSERT_TRUE(project::equip(p, bow, find(p, "b")).ok);
  ASSERT_TRUE(project::equip(p, bow, find(p, "c"), 0).ok);
  EXPECT_FALSE(project::equip(p, bow, find(p, "d")).ok);
  const auto order = [&] {
    std::string out;
    for (std::size_t i = 0; i < p.game_objects[bow].equipment_count; ++i)
    {
      out += p.game_objects[bow].equipment[i].c_str();
    }
    return out;
  };
  EXPECT_EQ(order(), "cab");
  // Moved among its own slots: the slot is the one it is dropped in front of
  ASSERT_TRUE(project::equip(p, bow, find(p, "c"), 2).ok);
  EXPECT_EQ(order(), "acb");
  ASSERT_TRUE(project::equip(p, bow, find(p, "b"), 0).ok);
  EXPECT_EQ(order(), "bac");
  ASSERT_TRUE(project::equip(p, bow, find(p, "b")).ok);
  EXPECT_EQ(order(), "acb");

  // A pack that unlocks slots counts from the moment it is worn, and no further than the type allows
  const std::size_t player = add(p, GameObjectKind::kObject, "player", "Player");
  EXPECT_EQ(project::equipment_slots(p, player), 8U);
  const std::size_t pack = add(p, GameObjectKind::kObject, "pack", "Item");
  p.game_objects[pack].attributes = level::AttributeData{.bonus_equipment_slots = 2};
  ASSERT_TRUE(project::equip(p, player, pack).ok);
  EXPECT_EQ(project::equipment_slots(p, player), 10U);
  p.game_objects[pack].attributes->bonus_equipment_slots = 200;
  EXPECT_EQ(project::equipment_slots(p, player), 12U);
}

TEST(GameObjects, RenamingAndRemovingKeepWhatNamesThem)
{
  Fixture f;
  project::Project p{f.project_arena};
  const std::size_t player = add(p, GameObjectKind::kObject, "player", "Player", "forest");
  const std::size_t bow = add(p, GameObjectKind::kObject, "bow", "RangedWeapon1", "cave");
  const std::size_t arrows = add(p, GameObjectKind::kObject, "arrows", "RangedWeapon1Ammo", "cave");
  p.game_objects[player].x = 7.0F;
  ASSERT_TRUE(project::equip(p, player, bow).ok);
  ASSERT_TRUE(project::equip(p, bow, arrows).ok);

  // A scatter profile names what it copies, and a static of the same name is something else
  const std::size_t profile = project::add_scatter(p, "armoury");
  ASSERT_TRUE(
    project::add_scatter_object(p, profile, {.object = "bow", .kind = GameObjectKind::kObject}) and
    project::add_scatter_object(p, profile, {.object = "bow", .kind = GameObjectKind::kStatic}));

  ASSERT_TRUE(project::rename_game_object(p, bow, "longbow").ok);
  EXPECT_EQ(p.scatter_objects[0].object.view(), "longbow");
  EXPECT_EQ(p.scatter_objects[1].object.view(), "bow");
  EXPECT_EQ(p.game_objects[player].equipment[0].view(), "longbow");
  EXPECT_FALSE(project::rename_game_object(p, bow, "arrows").ok);
  EXPECT_FALSE(project::rename_game_object(p, bow, "").ok);
  EXPECT_EQ(project::carrier_of(p, bow), player);

  // A copy has copies of what it carries, since one arrow cannot be in two bows
  const std::size_t copy = project::duplicate_game_object(p, bow);
  ASSERT_NE(copy, kNoGameObject);
  EXPECT_EQ(p.game_objects[copy].name.view(), "longbow_1");
  EXPECT_EQ(p.game_objects[copy].equipment[0].view(), "arrows_1");
  EXPECT_EQ(project::carrier_of(p, copy), kNoGameObject);
  EXPECT_EQ(p.game_objects[copy].level.view(), "forest") << "it lies where the original's carrier stands";
  EXPECT_EQ(p.game_objects[bow].equipment[0].view(), "arrows");

  // Removing the bow leaves the arrows where the player stood
  project::remove_game_object(p, bow);
  EXPECT_EQ(find(p, "longbow"), kNoGameObject);
  EXPECT_EQ(p.game_objects[find(p, "player")].equipment_count, 0);
  EXPECT_EQ(p.game_objects[find(p, "arrows")].level.view(), "forest");
  EXPECT_FLOAT_EQ(p.game_objects[find(p, "arrows")].x, 7.0F);

  // A level renamed keeps what is in it
  ASSERT_NE(project::add_level(p, "forest", "levels/forest.json"), project::kNoLevel);
  ASSERT_TRUE(project::rename_level(p, 0, "woods"));
  EXPECT_EQ(p.game_objects[find(p, "player")].level.view(), "woods");
}

TEST(GameObjects, SaysWhatIsWrong)
{
  Fixture f;
  project::Project p{f.project_arena};
  project::add_level(p, "a", "levels/a.json");
  const std::size_t bow = add(p, GameObjectKind::kObject, "bow", "RangedWeapon1");
  const std::size_t light = add(p, GameObjectKind::kLight, "light", "");
  EXPECT_TRUE(project::check_game_object(p, bow).empty()) << project::check_game_object(p, bow);
  EXPECT_TRUE(project::check_game_object(p, light).empty());

  p.game_objects[light].level = "gone";
  EXPECT_NE(project::check_game_object(p, light).view().find("gone"), std::string_view::npos);
  p.game_objects[bow].animations = "bow";
  EXPECT_NE(project::check_game_object(p, bow).view().find("animation"), std::string_view::npos);
  // One of the game's own files, which lvl has no way to look for
  p.game_objects[bow].animations = "assets/animation/bow.json";
  EXPECT_TRUE(project::check_game_object(p, bow).empty());
  level::insert_equipment(p.game_objects[bow], "ghost");
  project::index_game_objects(p);
  EXPECT_NE(project::check_game_object(p, bow).view().find("ghost"), std::string_view::npos);
  p.game_objects[bow].type = "Blunderbuss";
  EXPECT_NE(project::check_game_object(p, bow).view().find("Blunderbuss"), std::string_view::npos);

  // Text the game's font cannot draw, which only a static shows
  const std::size_t sign = add(p, GameObjectKind::kStatic, "sign", "Basic");
  p.game_objects[sign].description = "To those reading:\n\nExpect nothing ~ {really}.";
  EXPECT_TRUE(project::check_game_object(p, sign).empty()) << project::check_game_object(p, sign);
  p.game_objects[sign].description = "The caf\xC3\xA9 is shut";
  EXPECT_NE(project::check_game_object(p, sign).view().find("'\xC3\xA9'"), std::string_view::npos);
  p.game_objects[sign].description = "a\tb";
  EXPECT_NE(project::check_game_object(p, sign).view().find("tab"), std::string_view::npos);
  p.game_objects[sign].description = {};

  // Two that carry each other, which only a file can say, must not hang anything
  const std::size_t x = add(p, GameObjectKind::kObject, "x", "RangedWeapon1Ammo");
  const std::size_t y = add(p, GameObjectKind::kObject, "y", "RangedWeapon1Ammo");
  for (int i = 0; i < 3; ++i)
  {
    level::insert_equipment(p.game_objects[x], "y");
    level::insert_equipment(p.game_objects[y], "x");
  }
  project::index_game_objects(p);
  EXPECT_EQ(project::equipment_slots(p, x), 3U);
  EXPECT_EQ(project::root_of(p, x), x);
  EXPECT_FALSE(project::can_equip(p, x, y).ok);
}

TEST(GameObjects, TheRestingSpriteIsIdleFacingDown)
{
  Fixture f;
  project::Project p{f.project_arena};
  const std::size_t sheet = project::add_sprite_sheet(p, "sheet");
  const level::FrameGroup frame{.rect = {0, 0, 16, 16}};
  for (const char* name : {"idle_down", "idle_up", "walk", "open", "shut"})
  {
    ASSERT_NE(level::set_sequence(p.sprites[sheet], name, &frame, 1), level::kNoSequence);
  }
  const auto shown = [&](const level::GameObject& object, std::string_view season = {}) {
    const project::RestSprite rest = project::rest_sprite(p, object, season);
    return rest.found() ? rest.entry.frames : Name{"-"};
  };

  level::AnimationSet& walker = p.animations[project::add_animation_set(p, "walker")];
  level::GameObject object = level::make_game_object(GameObjectKind::kObject);
  EXPECT_EQ(shown(object).view(), "-");
  object.animations = "walker";
  EXPECT_EQ(shown(object).view(), "-");
  level::set_binding(walker, "Move", "Down", {.frames = "walk"});
  EXPECT_EQ(shown(object).view(), "walk");
  level::set_binding(walker, "Idle", "Up", {.frames = "idle_up"});
  EXPECT_EQ(shown(object).view(), "idle_up");
  level::set_binding(walker, "Idle", "Down", {.frames = "idle_down"});
  EXPECT_EQ(shown(object).view(), "idle_down");
  // A binding naming nothing is passed over
  level::set_binding(walker, "Idle", "Down", {.frames = "missing"});
  EXPECT_EQ(shown(object).view(), "idle_up");

  level::AnimationSet& door = p.animations[project::add_animation_set(p, "door")];
  door.kind = level::AnimationKind::kStatic;
  level::set_binding(door, "Active", "", {.frames = "open"});
  level::set_binding(door, "Inactive", "", {.frames = "shut"});
  level::GameObject fixed = level::make_game_object(GameObjectKind::kStatic);
  fixed.animations = "door";
  EXPECT_EQ(shown(fixed).view(), "open");
  fixed.action = "Inactive";
  EXPECT_EQ(shown(fixed).view(), "shut");

  // A season's own is shown in that season and no other, and one naming nothing there is goes by the rest of the year
  level::set_binding(door, "Inactive", "", {.frames = "walk"}, "winter");
  EXPECT_EQ(shown(fixed, "winter").view(), "walk");
  EXPECT_EQ(shown(fixed, "summer").view(), "shut");
  EXPECT_EQ(shown(fixed).view(), "shut");
  level::set_binding(door, "Inactive", "", {.frames = "missing"}, "winter");
  EXPECT_EQ(shown(fixed, "winter").view(), "shut");
  // Where it is now, since there has been a set added after it
  level::set_binding(
    p.animations[project::find_animation_set(p, "walker")], "Idle", "Down", {.frames = "idle_down"}, "winter");
  EXPECT_EQ(shown(object, "winter").view(), "idle_down");
  EXPECT_EQ(shown(object, "summer").view(), "idle_up");
}

TEST(GameObjects, ReadsTheGamesOwnConfigAndWritesItBack)
{
  const std::string root = temp_dir("lvl-game-objects");
  write_text(root + "/root.json", kGameConfig);
  const std::string manifest = root + "/project.json";
  std::string written;
  {
    Fixture f;
    project::Project p{f.project_arena};
    project::create_default(p, "world", root);
    project::add_animation_set(p, "red");
    project::GameObjectImport in;
    const Status s = level::load_game_objects((root + "/root.json").c_str(), p, f.ctx, in);
    ASSERT_TRUE(s.ok) << s.message;
    EXPECT_EQ(in.added, 5U);
    EXPECT_EQ(in.replaced, 0U);
    // The game's file and the project's set of that name are one thing from here on
    EXPECT_EQ(p.game_objects[find(p, "player")].animations.view(), "red");
    // Again leaves one of each
    ASSERT_TRUE(level::load_game_objects((root + "/root.json").c_str(), p, f.ctx, in).ok);
    EXPECT_EQ(in.added, 0U);
    EXPECT_EQ(in.replaced, 5U);
    ASSERT_TRUE(project::save_project(manifest.c_str(), p, f.ctx).ok);
    EXPECT_EQ(p.game_objects_file.view(), "objects/objects.json");
    written = read_text(root + "/objects/objects.json");
  }
  Fixture f;
  project::Project p{f.project_arena};
  ASSERT_TRUE(project::load_project(manifest.c_str(), p, f.ctx).ok);
  ASSERT_EQ(p.game_objects.size(), 5U);

  const level::GameObject& player = p.game_objects[find(p, "player")];
  EXPECT_EQ(player.type.view(), "Player");
  EXPECT_EQ(player.level.view(), "forest");
  EXPECT_EQ(player.spawn.view(), "player");
  EXPECT_FLOAT_EQ(player.x, 12.5F);
  EXPECT_FLOAT_EQ(player.y, -3.0F);
  EXPECT_FLOAT_EQ(player.angle, 0.25F);
  ASSERT_TRUE(player.velocity and player.health and player.stamina and player.physical);
  ASSERT_TRUE(player.attributes and player.light and player.speed);
  EXPECT_FLOAT_EQ(player.velocity->y, 2.0F);
  EXPECT_EQ(player.health->total, 250U);
  EXPECT_EQ(player.stamina->cooling_rate, 20U);
  EXPECT_EQ(player.physical->mass, 100U);
  EXPECT_EQ(player.attributes->resistances[0], 5);
  EXPECT_EQ(player.attributes->resistances[6], 7);
  EXPECT_FLOAT_EQ(player.attributes->speed_bonus, 0.1F);
  EXPECT_EQ(player.attributes->bonus_equipment_slots, 2);
  EXPECT_FLOAT_EQ(player.light->radius, 64.0F);
  EXPECT_FLOAT_EQ(player.speed->fast_speed, 3.0F);
  ASSERT_EQ(player.equipment_count, 1);
  // What this build has no field for is still there
  EXPECT_EQ(player.extra.view(), R"({"charm":{"level":3}})");

  const level::GameObject& bow = p.game_objects[find(p, "bow")];
  // Carried, so it is written where its carrier is
  EXPECT_EQ(bow.level.view(), "forest");
  EXPECT_FALSE(bow.health.has_value()) << "a block the file left out stays left out";
  const level::GameObject& wisp = p.game_objects[find(p, "wisp")];
  EXPECT_EQ(wisp.type.view(), "Spirit");
  EXPECT_EQ(wisp.level.view(), "nowhere");
  EXPECT_EQ(wisp.extra.view(), R"({"animations":{"preview":"inline"}})");

  const std::size_t at = project::find_game_object(p, GameObjectKind::kStatic, "door");
  ASSERT_NE(at, kNoGameObject);
  const level::GameObject& door = p.game_objects[at];
  EXPECT_EQ(door.action.view(), "Inactive");
  EXPECT_EQ(door.label.view(), "A door");
  EXPECT_EQ(door.description.view(), "To those reading:\n\nBeyond this door is another level.");
  ASSERT_TRUE(door.status_applied.has_value());
  EXPECT_EQ(door.status_applied->chargeup, 4U);
  EXPECT_EQ(door.status_applied->effects[1], 9);

  const std::size_t torch = project::find_game_object(p, GameObjectKind::kLight, "torch");
  ASSERT_NE(torch, kNoGameObject);
  EXPECT_FLOAT_EQ(p.game_objects[torch].y, 40.5F);
  EXPECT_FLOAT_EQ(p.game_objects[torch].light->radius, 48.0F);
  EXPECT_FLOAT_EQ(p.game_objects[torch].light->intensity, 1.0F);
  EXPECT_FLOAT_EQ(p.game_objects[torch].light->flicker, 0.0F) << "a file that says nothing of it has a steady light";

  // And writing what was read says the same thing
  ASSERT_TRUE(project::save_project(manifest.c_str(), p, f.ctx).ok);
  EXPECT_EQ(read_text(root + "/objects/objects.json"), written);
}

TEST(GameObjects, ALightSaysHowMuchItFlickersOnlyWhenItDoes)
{
  const std::string root = temp_dir("lvl-game-objects-flicker");
  const std::string manifest = root + "/project.json";
  const std::string file = root + "/objects/objects.json";
  Fixture f;
  project::Project p{f.project_arena};
  project::create_default(p, "world", root);
  const std::size_t torch = add(p, GameObjectKind::kLight, "torch", "");
  const std::size_t lamp = add(p, GameObjectKind::kObject, "lamp", "Item");
  p.game_objects[lamp].light = level::LightData{};
  ASSERT_TRUE(project::save_project(manifest.c_str(), p, f.ctx).ok);
  EXPECT_EQ(read_text(file).find("flicker"), std::string::npos) << "a steady light is written as it always was";

  p.game_objects[torch].light->flicker = 0.25F;
  p.game_objects[lamp].light->flicker = 0.75F;
  ASSERT_TRUE(project::save_project(manifest.c_str(), p, f.ctx).ok);
  Fixture g;
  project::Project q{g.project_arena};
  ASSERT_TRUE(project::load_project(manifest.c_str(), q, g.ctx).ok);
  const std::size_t torch_read = project::find_game_object(q, GameObjectKind::kLight, "torch");
  ASSERT_NE(torch_read, kNoGameObject);
  EXPECT_FLOAT_EQ(q.game_objects[torch_read].light->flicker, 0.25F);
  EXPECT_TRUE(q.game_objects[torch_read].extra.empty()) << "a key lvl reads is not kept as one it does not";
  ASSERT_NE(find(q, "lamp"), kNoGameObject);
  ASSERT_TRUE(q.game_objects[find(q, "lamp")].light.has_value());
  EXPECT_FLOAT_EQ(q.game_objects[find(q, "lamp")].light->flicker, 0.75F);
}

TEST(GameObjects, CharactersGoAlongThePathsOfTheirLevel)
{
  const std::string root = temp_dir("lvl-game-objects-path");
  const std::string manifest = root + "/project.json";
  const std::string file = root + "/objects/objects.json";
  Fixture f;
  project::Project p{f.project_arena};
  project::create_default(p, "world", root);
  project::add_level(p, "a", "levels/a.json");
  project::add_level(p, "b", "levels/b.json");
  const std::size_t guard = add(p, GameObjectKind::kObject, "guard", "NonPlayer");
  const std::size_t player = add(p, GameObjectKind::kObject, "player", "Player");
  const std::size_t elsewhere = add(p, GameObjectKind::kObject, "elsewhere", "NonPlayer", "b");
  ASSERT_TRUE(project::save_project(manifest.c_str(), p, f.ctx).ok);
  EXPECT_EQ(read_text(file).find("\"path\""), std::string::npos) << "one that goes along none is written as it was";

  for (const std::size_t index : {guard, player, elsewhere})
  {
    p.game_objects[index].path = "rounds";
    EXPECT_NE(project::check_game_object(p, index).view().find("no behavior"), std::string_view::npos);
    p.game_objects[index].behavior = "behaviors/guard.behavior.json";
    EXPECT_TRUE(project::check_game_object(p, index).empty()) << project::check_game_object(p, index);
  }
  p.game_objects[player].path_repeat = false;
  // Renamed in one level, it is another level's that keeps the name
  EXPECT_EQ(project::count_on_path(p, "a", "rounds"), 2U);
  EXPECT_EQ(project::rename_object_path(p, "a", "rounds", "night rounds"), 2U);
  EXPECT_EQ(project::rename_object_path(p, "a", "night rounds", ""), 0U) << "a name being cleared takes nothing along";
  EXPECT_EQ(p.game_objects[guard].path.view(), "night rounds");
  EXPECT_EQ(p.game_objects[elsewhere].path.view(), "rounds");

  ASSERT_TRUE(project::save_project(manifest.c_str(), p, f.ctx).ok);
  Fixture g;
  project::Project q{g.project_arena};
  ASSERT_TRUE(project::load_project(manifest.c_str(), q, g.ctx).ok);
  const level::GameObject& guard_read = q.game_objects[find(q, "guard")];
  EXPECT_EQ(guard_read.path.view(), "night rounds");
  EXPECT_TRUE(guard_read.path_repeat);
  EXPECT_TRUE(guard_read.extra.empty()) << "a key lvl reads is not kept as one it does not";
  EXPECT_FALSE(q.game_objects[find(q, "player")].path_repeat);

  p.game_objects[guard].type = "Item";
  EXPECT_NE(project::check_game_object(p, guard).view().find("night rounds"), std::string_view::npos);
}

TEST(GameObjects, AnyObjectHasABehavior)
{
  const std::string root = temp_dir("lvl-game-objects-behavior");
  const std::string manifest = root + "/project.json";
  const std::string file = root + "/objects/objects.json";
  Fixture f;
  project::Project p{f.project_arena};
  project::create_default(p, "world", root);
  project::add_level(p, "a", "levels/a.json");
  ASSERT_TRUE(project::save_project(manifest.c_str(), p, f.ctx).ok);
  for (const auto& [name, type] : {std::pair{"player", "Player"}, {"guard", "NonPlayer"}, {"lamp", "Item"}})
  {
    const std::size_t index = add(p, GameObjectKind::kObject, name, type);
    p.game_objects[index].behavior = "behaviors/a.behavior.json";
    EXPECT_EQ(project::check_game_object(p, index), std::string_view{}) << name;
  }
  add(p, GameObjectKind::kObject, "other", "Item");
  ASSERT_TRUE(project::save_project(manifest.c_str(), p, f.ctx).ok);
  const std::string text = read_text(file);
  EXPECT_NE(text.find("\"behavior\": \"behaviors/a.behavior.json\""), std::string::npos) << text;

  Fixture g;
  project::Project read{g.project_arena};
  ASSERT_TRUE(project::load_project(manifest.c_str(), read, g.ctx).ok);
  for (const char* const name : {"player", "guard", "lamp"})
  {
    const std::size_t index = project::find_game_object(read, GameObjectKind::kObject, name);
    ASSERT_NE(index, level::kNoGameObject) << name;
    EXPECT_EQ(read.game_objects[index].behavior, std::string_view{"behaviors/a.behavior.json"}) << name;
    EXPECT_TRUE(read.game_objects[index].extra.empty()) << name;
  }
  EXPECT_TRUE(read.game_objects[project::find_game_object(read, GameObjectKind::kObject, "other")].behavior.empty());
}

TEST(GameObjects, CharactersHaveDialoguesWithEachOther)
{
  const std::string root = temp_dir("lvl-game-objects-dialogue");
  const std::string manifest = root + "/project.json";
  const std::string file = root + "/objects/objects.json";
  Fixture f;
  project::Project p{f.project_arena};
  project::create_default(p, "world", root);
  project::add_level(p, "a", "levels/a.json");
  const std::size_t keeper = add(p, GameObjectKind::kObject, "keeper", "NonPlayer");
  const std::size_t guard = add(p, GameObjectKind::kObject, "guard", "NonPlayer");
  const std::size_t player = add(p, GameObjectKind::kObject, "player", "Player");
  const std::size_t lamp = add(p, GameObjectKind::kObject, "lamp", "Item");
  const auto give = [&p](std::size_t object, std::initializer_list<level::DialogueList::Entry> entries) {
    level::DialogueList list;
    for (const level::DialogueList::Entry& entry : entries)
    {
      list.entries[list.count++] = entry;
    }
    p.game_objects[object].dialogues = project::intern_text(p, level::pack_dialogues(list).view());
  };
  const auto problem = [&p](std::size_t object) { return std::string{project::check_game_object(p, object).view()}; };
  ASSERT_TRUE(project::save_project(manifest.c_str(), p, f.ctx).ok);
  EXPECT_EQ(read_text(file).find("dialogue"), std::string::npos);

  give(keeper, {{.with = "", .file = "dialogues/a.dialogue.json"}});
  give(
    guard,
    {{.with = "", .file = "dialogues/a.dialogue.json"}, {.with = "keeper", .file = "dialogues/b.dialogue.json"}});
  EXPECT_EQ(problem(keeper), "");
  EXPECT_EQ(problem(guard), "");
  // Whoever is renamed is still who it is with
  ASSERT_TRUE(project::rename_game_object(p, keeper, "elder").ok);
  ASSERT_TRUE(project::save_project(manifest.c_str(), p, f.ctx).ok);
  const std::string text = read_text(file);
  EXPECT_NE(text.find("\"dialogue\": \"dialogues/a.dialogue.json\""), std::string::npos) << text;

  Fixture g;
  project::Project q{g.project_arena};
  ASSERT_TRUE(project::load_project(manifest.c_str(), q, g.ctx).ok);
  const level::GameObject& read = q.game_objects[find(q, "guard")];
  EXPECT_TRUE(read.extra.empty());
  const level::DialogueList list = level::read_dialogues(read.dialogues.view());
  ASSERT_EQ(list.count, 2U);
  EXPECT_EQ(list.entries[0].with.view(), "");
  EXPECT_EQ(list.entries[0].file.view(), "dialogues/a.dialogue.json");
  EXPECT_EQ(list.entries[1].with.view(), "elder");
  EXPECT_EQ(list.entries[1].file.view(), "dialogues/b.dialogue.json");

  give(lamp, {{.with = "", .file = "dialogues/a.dialogue.json"}});
  EXPECT_NE(problem(lamp), "");
  for (const char* const with : {"nobody", "lamp", "guard"})
  {
    give(guard, {{.with = with, .file = "dialogues/a.dialogue.json"}});
    EXPECT_NE(problem(guard), "") << with;
  }
  give(guard, {{.with = "elder", .file = ""}});
  EXPECT_NE(problem(guard), "");
  give(guard, {{.with = "", .file = "a"}, {.with = "player", .file = "b"}});
  EXPECT_NE(problem(guard), "") << "they are with one and the same";
  EXPECT_EQ(problem(player), "");

  // As many as there is room for, each as long as it can be
  level::DialogueList full;
  while (full.count < level::kMaxObjectDialogues)
  {
    level::DialogueList::Entry& entry = full.entries[full.count++];
    entry.with.assign(std::string(63, 'w'));
    entry.file.assign(std::string(511, 'f'));
  }
  const level::DialogueList again = level::read_dialogues(level::pack_dialogues(full).view());
  ASSERT_EQ(again.count, full.count);
  EXPECT_EQ(again.entries[7].file, full.entries[7].file);
}

TEST(GameObjects, AFileThatIsWrongLeavesTheProjectAlone)
{
  const std::string root = temp_dir("lvl-game-objects-bad");
  const std::string file = root + "/objects.json";
  Fixture f;
  project::Project p{f.project_arena};
  const std::size_t lamp = add(p, GameObjectKind::kObject, "lamp", "Item");
  for (const std::string_view text :
       {R"({"levels": []})",
        R"([])",
        R"({"objects": []})",
        R"({"objects": {"lamp": {"type": "Player"}, "odd": 3}})",
        R"({"objects": {"lamp": {"type": "Player"}, "odd": {"health": {"value": -1.0, "total": 1}}}})",
        R"({"objects": {"lamp": {"type": "Player"}, "odd": {"attributes": {"bonus_equipment_slots": 300}}}})",
        R"({"objects": {"lamp": {"type": "Player"}}, "statics": {"": {}}})",
        R"({"objects": {"lamp": {"type": "Player"}, "odd": {"equipment": [1]}}})",
        R"({"objects": {"lamp": {"type": "Player"}, "odd": {"label": 1}}})",
        R"({"objects": {"lamp": {"type": "Player"}}, "statics": {"tree": {"x": tru}}})",
        R"({"objects": {"lamp": {"type": "Player"}, "odd": {}})",
        R"({"objects": {"lamp": {"type": "Player"} "odd": {}}})",
        R"({"objects": {"lamp": {"type": "Player"}, }})",
        R"({"objects": {"lamp": {"type": "Player"}}} more)",
        R"({"objects": {"lamp": {"type": "Player"}, "odd": {"label": "never closed}}})",
        ""})
  {
    write_text(file, text);
    project::GameObjectImport in;
    EXPECT_FALSE(level::load_game_objects(file.c_str(), p, f.ctx, in).ok) << text;
    ASSERT_EQ(p.game_objects.size(), 1U) << text;
    EXPECT_EQ(p.game_objects[lamp].type.view(), "Item") << text;
  }
}

TEST(GameObjects, AProjectWithNoneGainsNoFileAndNoKey)
{
  const std::string root = temp_dir("lvl-game-objects-none");
  const std::string manifest = root + "/project.json";
  Fixture f;
  project::Project p{f.project_arena};
  project::create_default(p, "world", root);
  ASSERT_TRUE(project::save_project(manifest.c_str(), p, f.ctx).ok);
  EXPECT_EQ(read_text(manifest).find("\"objects\""), std::string::npos);
  EXPECT_FALSE(std::filesystem::exists(root + "/objects/objects.json"));
  // The last one deleted, the file is written empty rather than left holding it
  add(p, GameObjectKind::kLight, "torch", "");
  ASSERT_TRUE(project::save_project(manifest.c_str(), p, f.ctx).ok);
  project::remove_game_object(p, 0);
  ASSERT_TRUE(project::save_project(manifest.c_str(), p, f.ctx).ok);
  ASSERT_TRUE(project::load_project(manifest.c_str(), p, f.ctx).ok);
  EXPECT_TRUE(p.game_objects.empty());
}

TEST(GameObjects, SharesTheTextTheyHaveInCommon)
{
  Fixture f;
  project::Project p{f.project_arena};
  std::string words = "oak";
  const Text first = project::intern_text(p, words);
  words = "gone";
  EXPECT_EQ(first.view(), "oak");
  EXPECT_EQ(project::intern_text(p, std::string{"oak"}).c_str(), first.c_str());
  EXPECT_TRUE(project::intern_text(p, "").empty());
  // Through several growths of the table, each is still the one it was
  for (int i = 0; i < 2000; ++i)
  {
    EXPECT_EQ(project::intern_text(p, "t" + std::to_string(i)).view(), "t" + std::to_string(i));
  }
  EXPECT_EQ(project::intern_text(p, "oak").c_str(), first.c_str());
  EXPECT_EQ(p.texts.count, 2001U);
}

TEST(GameObjects, StaticsHoldThings)
{
  Fixture f;
  project::Project p{f.project_arena};
  const std::size_t player = add(p, GameObjectKind::kObject, "player", "Player", "forest");
  const std::size_t npc = add(p, GameObjectKind::kObject, "npc", "NonPlayer", "forest");
  // Of the same name as an object, which is another table's
  const std::size_t chest = add(p, GameObjectKind::kStatic, "player", "Chest", "cave");
  const std::size_t tree = add(p, GameObjectKind::kStatic, "tree", "Cache", "forest");
  p.game_objects[chest].x = 40.0F;
  for (const char* name : {"a", "b", "c", "d", "e"})
  {
    add(p, GameObjectKind::kObject, name, "MeleeWeapon1", "forest");
  }

  // Four, whatever is in them, and whatever kind of static it is
  EXPECT_EQ(project::equipment_slots(p, chest), level::kStaticItemSlots);
  EXPECT_EQ(project::equipment_slots(p, add(p, GameObjectKind::kStatic, "rock", "Basic")), level::kStaticItemSlots);
  p.game_objects[find(p, "a")].attributes = level::AttributeData{.bonus_equipment_slots = 2};
  for (const char* name : {"a", "b", "c", "d"})
  {
    ASSERT_TRUE(project::equip(p, chest, find(p, name)).ok) << name;
  }
  EXPECT_FALSE(project::equip(p, chest, find(p, "e")).ok);
  // Nor a character, nor another static, nor by something that is carried itself
  EXPECT_FALSE(project::equip(p, tree, npc).ok);
  EXPECT_FALSE(project::equip(p, tree, chest).ok);
  EXPECT_FALSE(project::equip(p, find(p, "e"), tree).ok);

  // What is in it is where it is, as is what that carries
  ASSERT_TRUE(project::equip(p, find(p, "a"), find(p, "e")).ok);
  EXPECT_EQ(project::carrier_of(p, find(p, "a")), chest);
  EXPECT_EQ(project::root_of(p, find(p, "e")), chest);
  EXPECT_EQ(project::carrier_of(p, chest), kNoGameObject);

  // From one to another, to somebody, and out
  ASSERT_TRUE(project::equip(p, tree, find(p, "b")).ok);
  ASSERT_TRUE(project::equip(p, player, find(p, "c")).ok);
  EXPECT_EQ(p.game_objects[chest].equipment_count, 2);
  EXPECT_EQ(project::carrier_of(p, find(p, "b")), tree);
  project::unequip(p, find(p, "d"));
  EXPECT_EQ(p.game_objects[find(p, "d")].level.view(), "cave");
  EXPECT_FLOAT_EQ(p.game_objects[find(p, "d")].x, 40.0F);
  EXPECT_TRUE(project::check_game_object(p, find(p, "a"), "cave").empty());

  // Two that have the same thing are said to, whatever kind they are
  level::insert_equipment(p.game_objects[tree], "c");
  project::index_game_objects(p);
  EXPECT_NE(project::check_game_object(p, find(p, "c"), "forest").view().find("2 things"), std::string_view::npos);
  project::clear_equipment_slot(p, tree, 1);

  // The names in it follow a rename, and a copy of it has copies of what is in it
  ASSERT_TRUE(project::rename_game_object(p, find(p, "a"), "axe").ok);
  EXPECT_EQ(p.game_objects[chest].equipment[0].view(), "axe");
  const std::size_t copy = project::duplicate_game_object(p, chest);
  ASSERT_NE(copy, kNoGameObject);
  EXPECT_EQ(p.game_objects[copy].name.view(), "player_1");
  ASSERT_EQ(p.game_objects[copy].equipment_count, 1);
  EXPECT_EQ(p.game_objects[copy].equipment[0].view(), "axe_1");
  EXPECT_EQ(project::carrier_of(p, find(p, "axe_1")), copy);
  EXPECT_EQ(project::root_of(p, find(p, "e_1")), copy);
  // And a copy of one thing in it is in nothing, and stands where it does
  const std::size_t loose = project::duplicate_game_object(p, find(p, "axe"));
  ASSERT_NE(loose, kNoGameObject);
  EXPECT_EQ(project::carrier_of(p, loose), kNoGameObject);
  EXPECT_EQ(project::carrier_of(p, find(p, p.game_objects[loose].equipment[0].view())), loose);
  EXPECT_EQ(p.game_objects[loose].level.view(), "cave");

  // Without it, what was in it is left where it stood
  project::remove_game_object(p, chest);
  EXPECT_EQ(project::carrier_of(p, find(p, "axe")), kNoGameObject);
  EXPECT_EQ(p.game_objects[find(p, "axe")].level.view(), "cave");
  EXPECT_FLOAT_EQ(p.game_objects[find(p, "axe")].x, 40.0F);
  // Without what is in it, the slot is free
  project::remove_game_object(p, find(p, "axe_1"));
  EXPECT_EQ(p.game_objects[project::find_game_object(p, GameObjectKind::kStatic, "player_1")].equipment_count, 0);
}

TEST(GameObjects, WhatStaticsHoldIsReadAndWritten)
{
  const std::string root = temp_dir("lvl-game-objects-items");
  const std::string file = root + "/objects.json";
  Fixture f;
  project::Project p{f.project_arena};
  const std::size_t chest = add(p, GameObjectKind::kStatic, "chest", "Chest", "cave");
  // Shut to begin with, where the rest are as the game has them
  EXPECT_EQ(p.game_objects[chest].action.view(), "Inactive");
  EXPECT_TRUE(p.game_objects[add(p, GameObjectKind::kStatic, "tree", "Cache", "forest")].action.empty());
  add(p, GameObjectKind::kObject, "potion", "Item", "forest");
  add(p, GameObjectKind::kObject, "bow", "RangedWeapon1", "forest");
  ASSERT_TRUE(project::equip(p, chest, find(p, "potion")).ok);
  ASSERT_TRUE(project::equip(p, chest, find(p, "bow"), 0).ok);
  ASSERT_TRUE(level::save_game_objects(file.c_str(), p, f.ctx).ok);
  const std::string written = read_text(file);
  EXPECT_NE(written.find("\"items\""), std::string::npos) << written;
  EXPECT_EQ(written.find("\"equipment\""), std::string::npos) << written;
  // What is in it goes by where it is
  EXPECT_EQ(written.find("\"forest\""), written.rfind("\"forest\"")) << written;

  {
    Fixture g;
    project::Project q{g.project_arena};
    project::GameObjectImport in;
    const Status s = level::load_game_objects(file.c_str(), q, g.ctx, in);
    ASSERT_TRUE(s.ok) << s.message;
    const std::size_t at = project::find_game_object(q, GameObjectKind::kStatic, "chest");
    ASSERT_NE(at, kNoGameObject);
    ASSERT_EQ(q.game_objects[at].equipment_count, 2);
    EXPECT_EQ(q.game_objects[at].equipment[0].view(), "bow");
    EXPECT_EQ(q.game_objects[at].equipment[1].view(), "potion");
    EXPECT_TRUE(q.game_objects[at].extra.empty());
    EXPECT_EQ(project::carrier_of(q, find(q, "potion")), at);
    ASSERT_TRUE(level::save_game_objects(file.c_str(), q, g.ctx).ok);
    EXPECT_EQ(read_text(file), written);

    // More than it has room for, or what is not there, is kept and said
    write_text(
      file, R"({"statics": {"heap": {"type": "Cache", "world": "cave", "items": ["1", "2", "3", "4", "5"]}}})");
    ASSERT_TRUE(level::load_game_objects(file.c_str(), q, g.ctx, in).ok);
    const std::size_t heap = project::find_game_object(q, GameObjectKind::kStatic, "heap");
    ASSERT_EQ(q.game_objects[heap].equipment_count, 5);
    EXPECT_NE(project::check_game_object(q, heap, "cave").view().find("no object"), std::string_view::npos);
    for (const char* name : {"1", "2", "3", "4", "5"})
    {
      add(q, GameObjectKind::kObject, name, "Item", "cave");
    }
    EXPECT_NE(project::check_game_object(q, heap, "cave").view().find("slots for 4"), std::string_view::npos);
    // Anything but a list is not something to guess at
    write_text(file, R"({"statics": {"heap": {"type": "Cache", "world": "cave", "items": "potion"}}})");
    EXPECT_FALSE(level::load_game_objects(file.c_str(), q, g.ctx, in).ok);
  }
}

TEST(GameObjects, SomethingMissingIsCarriedOnceItIsThere)
{
  Fixture f;
  project::Project p{f.project_arena};
  const std::size_t bow = add(p, GameObjectKind::kObject, "bow", "RangedWeapon1");
  level::insert_equipment(p.game_objects[bow], "arrows");
  project::index_game_objects(p);
  EXPECT_EQ(p.game_object_index.dangling, 1U);
  // Not the static of that name, which is another table's
  add(p, GameObjectKind::kStatic, "arrows", "Basic");
  EXPECT_EQ(p.game_object_index.dangling, 1U);
  const std::size_t arrows = add(p, GameObjectKind::kObject, "arrows", "RangedWeapon1Ammo");
  EXPECT_EQ(project::carrier_of(p, arrows), bow);
  EXPECT_EQ(p.game_object_index.dangling, 0U);
  level::insert_equipment(p.game_objects[bow], "ghost");
  project::index_game_objects(p);
  project::clear_equipment_slot(p, bow, 1);
  EXPECT_EQ(p.game_objects[bow].equipment_count, 1);
  EXPECT_EQ(p.game_object_index.dangling, 0U);
}

TEST(GameObjects, RemovesManyAtOnce)
{
  Fixture f;
  project::Project p{f.project_arena};
  const std::size_t player = add(p, GameObjectKind::kObject, "player", "Player", "forest");
  const std::size_t pack = add(p, GameObjectKind::kObject, "quiver", "RangedWeapon1", "cave");
  const std::size_t arrows = add(p, GameObjectKind::kObject, "arrows", "RangedWeapon1Ammo", "cave");
  const std::size_t lamp = add(p, GameObjectKind::kObject, "lamp", "Item", "cave");
  add(p, GameObjectKind::kStatic, "tree", "Basic", "forest");
  p.game_objects[player].x = 9.0F;
  ASSERT_TRUE(project::equip(p, player, pack).ok);
  ASSERT_TRUE(project::equip(p, player, lamp).ok);
  ASSERT_TRUE(project::equip(p, pack, arrows).ok);
  auto doomed = memory::make_vector<std::uint8_t>(f.project_arena, p.game_objects.size());
  doomed[pack] = 1;
  doomed[4] = 1;
  EXPECT_EQ(project::remove_game_objects(p, doomed), 2U);
  ASSERT_EQ(p.game_objects.size(), 3U);
  // What was in the quiver is at the player's feet, and the lamp is still in their hand
  EXPECT_FLOAT_EQ(p.game_objects[find(p, "arrows")].x, 9.0F);
  EXPECT_EQ(p.game_objects[find(p, "arrows")].level.view(), "forest");
  EXPECT_EQ(project::carrier_of(p, find(p, "arrows")), kNoGameObject);
  EXPECT_EQ(project::carrier_of(p, find(p, "lamp")), find(p, "player"));
  ASSERT_EQ(p.game_objects[find(p, "player")].equipment_count, 1);
}

TEST(GameObjects, ACopyDoesNotStartAtTheOriginalsMarker)
{
  Fixture f;
  project::Project p{f.project_arena};
  const std::size_t tree = add(p, GameObjectKind::kStatic, "oak", "Basic");
  p.game_objects[tree].spawn = "door";
  p.game_objects[tree].animations = "oak";
  p.game_objects[tree].group = "trees";
  const std::size_t copy = project::duplicate_game_object(p, tree);
  ASSERT_NE(copy, kNoGameObject);
  EXPECT_EQ(p.game_objects[copy].name.view(), "oak_1");
  EXPECT_TRUE(p.game_objects[copy].spawn.empty());
  EXPECT_EQ(p.game_objects[copy].animations.view(), "oak");
  EXPECT_EQ(p.game_objects[copy].group.view(), "trees");
}

TEST(GameObjects, AForestIsReadAndWrittenALineATree)
{
  const std::string root = temp_dir("lvl-game-objects-many");
  const std::string file = root + "/objects.json";
  std::string written;
  {
    Fixture f;
    project::Project p{f.project_arena};
    std::size_t hint = 1;
    for (std::size_t i = 0; i < level::kMaxGameObjects; ++i)
    {
      level::GameObject tree = level::make_game_object(GameObjectKind::kStatic);
      tree.name = project::unique_game_object_name(p, GameObjectKind::kStatic, "oak", &hint);
      tree.level = "forest";
      tree.animations = "oak";
      tree.group = "trees";
      tree.x = static_cast<float>(i);
      ASSERT_EQ(project::add_game_object(p, tree), i);
    }
    EXPECT_EQ(add(p, GameObjectKind::kLight, "torch", ""), kNoGameObject) << "it is full";
    EXPECT_EQ(project::duplicate_game_object(p, 3), kNoGameObject);
    EXPECT_EQ(p.game_objects.size(), level::kMaxGameObjects);
    ASSERT_TRUE(level::save_game_objects(file.c_str(), p, f.ctx).ok);
    written = read_text(file);
    // One line for each, and the braces around them
    EXPECT_EQ(static_cast<std::size_t>(std::count(written.begin(), written.end(), '\n')), level::kMaxGameObjects + 5);
  }
  Fixture f;
  project::Project p{f.project_arena};
  project::GameObjectImport in;
  const Status s = level::load_game_objects(file.c_str(), p, f.ctx, in);
  ASSERT_TRUE(s.ok) << s.message;
  EXPECT_EQ(in.added, level::kMaxGameObjects);
  const std::size_t last = project::find_game_object(p, GameObjectKind::kStatic, "oak_16383");
  ASSERT_NE(last, kNoGameObject);
  EXPECT_FLOAT_EQ(p.game_objects[last].x, 16383.0F);
  EXPECT_EQ(p.game_objects[last].group.view(), "trees");
  EXPECT_EQ(p.game_objects[last].animations.c_str(), p.game_objects[0].animations.c_str());
  ASSERT_TRUE(level::save_game_objects(file.c_str(), p, f.ctx).ok);
  EXPECT_EQ(read_text(file), written);

  // One too many is refused with nothing brought in
  write_text(file, R"({"statics": {"one_more": {}}})");
  EXPECT_FALSE(level::load_game_objects(file.c_str(), p, f.ctx, in).ok);
  EXPECT_EQ(p.game_objects.size(), level::kMaxGameObjects);
}
