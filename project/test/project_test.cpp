/**
 * @copyright 2026-present Brian Cairl
 *
 * @file project_test.cpp
 *
 * The project manifest, the folder tree, path composition and copying assets into a project.
 */

// C++ Standard Library
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>

// GTest
#include <gtest/gtest.h>

// LVL
#include "lvl/core/binary.hpp"
#include "lvl/core/file.hpp"
#include "lvl/core/json.hpp"
#include "lvl/level/level.hpp"
#include "lvl/project/io.hpp"
#include "lvl/project/paths.hpp"
#include "lvl/project/project.hpp"

using namespace lvl;

namespace
{

/// One arena for the project, one for scratch, and the I/O workers, as the editor lays them out
struct Fixture
{
  Fixture()
  {
    memory::create(root, 32UL << 20, "test");
    memory::push(root, project_arena, 8UL << 20, "project");
    memory::push(root, scratch, 4UL << 20, "scratch");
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
  memory::Arena scratch;
  memory::Arena shared;
  level::IoWorker worker;
  level::IoContext ctx;
};

/// A fresh empty directory under the test's temp dir
std::string temp_dir(const char* name)
{
  const std::filesystem::path dir = std::filesystem::path{::testing::TempDir()} / name;
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
  std::filesystem::create_directories(dir, ec);
  return dir.string();
}

bool is_directory(const std::string& path)
{
  std::error_code ec;
  return std::filesystem::is_directory(std::filesystem::path{path}, ec);
}

bool exists(const std::string& path) { return file::exists(path.c_str()); }

void write_text_file(const std::string& path, std::string_view text)
{
  std::error_code ec;
  std::filesystem::create_directories(std::filesystem::path{path}.parent_path(), ec);
  ASSERT_TRUE(file::write(path.c_str(), text.data(), text.size()).ok) << path;
}

}  // namespace

// -------------------------------------------------------------------------------------------------
// Path composition
// -------------------------------------------------------------------------------------------------

TEST(Paths, FolderPaths)
{
  EXPECT_EQ(project::folder_path(project::Folder::kRoot), "");
  EXPECT_EQ(project::folder_path(project::Folder::kLevels), "levels");
  EXPECT_EQ(project::folder_path(project::Folder::kTileSets), "tilesets");
  EXPECT_EQ(project::folder_path(project::Folder::kRules), "rules");
  EXPECT_EQ(project::folder_path(project::Folder::kPaths), "paths");
  EXPECT_EQ(project::folder_path(project::Folder::kAtlases), "assets/atlases");
  EXPECT_EQ(project::folder_path(project::Folder::kImages), "assets/images");
  EXPECT_EQ(project::folder_path(project::Folder::kAudio), "assets/audio");
  EXPECT_EQ(project::folder_path(project::Folder::kSoundfonts), "assets/soundfonts");
  EXPECT_EQ(project::folder_path(project::Folder::kSongs), "songs");
  EXPECT_EQ(project::folder_path(project::Folder::kSounds), "sounds");
  EXPECT_EQ(project::folder_path(project::Folder::kDialogues), "dialogues");
  EXPECT_EQ(project::folder_path(project::Folder::kBehaviors), "behaviors");
  EXPECT_EQ(project::folder_path(project::Folder::kArtifacts), "artifacts");
}

TEST(Paths, Components)
{
  EXPECT_EQ(project::file_name("assets/atlases/a.png"), "a.png");
  EXPECT_EQ(project::file_name("a.png"), "a.png");
  EXPECT_EQ(project::file_name("/"), "");
  EXPECT_EQ(project::extension("a.tileset.json"), ".json");
  EXPECT_EQ(project::extension("a"), "");
  EXPECT_EQ(project::extension(".gitignore"), "");
  EXPECT_EQ(project::stem("a.tileset.json"), "a.tileset");
  EXPECT_EQ(project::stem("dir/a.png"), "a");
  EXPECT_EQ(project::parent_path("/x/y/z.json"), "/x/y");
  EXPECT_EQ(project::parent_path("z.json"), "");
  EXPECT_TRUE(project::is_absolute("/x/y"));
  EXPECT_TRUE(project::is_absolute("C:\\x"));
  EXPECT_FALSE(project::is_absolute("x/y"));
  EXPECT_FALSE(project::is_absolute(""));
}

TEST(Paths, Join)
{
  Path out;
  ASSERT_TRUE(project::join("/p", "levels", out).ok);
  EXPECT_EQ(out, std::string_view{"/p/levels"});
  // A trailing separator on the base and a leading one on the tail collapse to one
  ASSERT_TRUE(project::join("/p/", "/levels", out).ok);
  EXPECT_EQ(out, std::string_view{"/p/levels"});
  ASSERT_TRUE(project::join("/p", "", out).ok);
  EXPECT_EQ(out, std::string_view{"/p"});
  ASSERT_TRUE(project::join("", "levels", out).ok);
  EXPECT_EQ(out, std::string_view{"levels"});
}

TEST(Paths, JoinRefusesToTruncate)
{
  // A truncated path would name a different file, so it is a failure rather than a short string
  const std::string long_name(Path::kMaxLength, 'a');
  Path out;
  const Status s = project::join("/p", long_name, out);
  EXPECT_FALSE(s.ok);
  EXPECT_FALSE(s.message.empty());
}

TEST(Paths, ProjectFileMakesALegalNameFromAnyName)
{
  Path out;
  ASSERT_TRUE(project::project_file(project::Folder::kTileSets, "forest", project::kTileSetSuffix, out).ok);
  EXPECT_EQ(out, std::string_view{"tilesets/forest.tileset.json"});
  ASSERT_TRUE(project::project_file(project::Folder::kRules, "forest", project::kRuleSetSuffix, out).ok);
  EXPECT_EQ(out, std::string_view{"rules/forest.rules.json"});
  // The name is the user's: a run of characters a file name should not hold collapses to one '-',
  // and a leading or trailing one is dropped
  ASSERT_TRUE(project::project_file(project::Folder::kTileSets, " cliffs / rock! ", ".json", out).ok);
  EXPECT_EQ(out, std::string_view{"tilesets/cliffs-rock.json"});
  // Nothing usable left, so the file is still a legal one
  ASSERT_TRUE(project::project_file(project::Folder::kTileSets, "///", ".json", out).ok);
  EXPECT_EQ(out, std::string_view{"tilesets/unnamed.json"});
  ASSERT_TRUE(project::project_file(project::Folder::kTileSets, "", ".json", out).ok);
  EXPECT_EQ(out, std::string_view{"tilesets/unnamed.json"});
  // A name longer than a Name is cut to one rather than refused
  ASSERT_TRUE(project::project_file(project::Folder::kRoot, std::string(200, 'a'), ".json", out).ok);
  EXPECT_EQ(out.size(), Name::kMaxLength + 5);
}

TEST(Paths, ResolveAndRelativize)
{
  Path out;
  ASSERT_TRUE(project::resolve("/p", "assets/atlases/a.png", out).ok);
  EXPECT_EQ(out, std::string_view{"/p/assets/atlases/a.png"});
  // An absolute path is already resolved
  ASSERT_TRUE(project::resolve("/p", "/elsewhere/a.png", out).ok);
  EXPECT_EQ(out, std::string_view{"/elsewhere/a.png"});

  ASSERT_TRUE(project::relativize("/p", "/p/assets/atlases/a.png", out).ok);
  EXPECT_EQ(out, std::string_view{"assets/atlases/a.png"});
  // Outside the project it stays absolute, which is how an external reference is expressed
  ASSERT_TRUE(project::relativize("/p", "/elsewhere/a.png", out).ok);
  EXPECT_EQ(out, std::string_view{"/elsewhere/a.png"});
  // Project files always use '/'
  ASSERT_TRUE(project::relativize("/p", "/p/assets\\atlases\\a.png", out).ok);
  EXPECT_EQ(out, std::string_view{"assets/atlases/a.png"});
  // A sibling whose name merely starts with the root is not inside it
  EXPECT_FALSE(project::is_inside("/p", "/pp/a.png"));
  EXPECT_TRUE(project::is_inside("/p", "/p/a.png"));
  EXPECT_FALSE(project::is_inside("/p", "/p"));
  // As they are stored, one that is not absolute is the project's own, wherever the root is
  EXPECT_FALSE(project::points_outside("/p", "assets/audio/a.ogg"));
  EXPECT_FALSE(project::points_outside("p", "assets/audio/a.ogg"));
  EXPECT_FALSE(project::points_outside("/p", "/p/a.png"));
  EXPECT_FALSE(project::points_outside("/p", "..a.png"));
  EXPECT_TRUE(project::points_outside("/p", "/pp/a.png"));
  EXPECT_TRUE(project::points_outside("/p", "../audio/a.ogg"));
}

TEST(Paths, RoundTripsThroughTheProjectRoot)
{
  Path absolute;
  Path relative;
  ASSERT_TRUE(project::resolve("/p", "assets/images/seed.png", absolute).ok);
  ASSERT_TRUE(project::relativize("/p", absolute.view(), relative).ok);
  EXPECT_EQ(relative, std::string_view{"assets/images/seed.png"});
}

// -------------------------------------------------------------------------------------------------
// The folder tree
// -------------------------------------------------------------------------------------------------

TEST(Tree, EnsureTreeIsIdempotent)
{
  const std::string root = temp_dir("tree");
  ASSERT_TRUE(project::ensure_tree(root).ok);
  // Again, on a tree that is already there
  ASSERT_TRUE(project::ensure_tree(root).ok);
  for (std::size_t i = 0; i < project::kFolderCount; ++i)
  {
    Path dir;
    ASSERT_TRUE(project::subfolder(root, static_cast<project::Folder>(i), dir).ok);
    EXPECT_TRUE(is_directory(dir.c_str())) << dir.c_str();
  }
  EXPECT_FALSE(project::ensure_tree("").ok);
}

TEST(Tree, IsProjectRoot)
{
  const std::string root = temp_dir("is_root");
  EXPECT_FALSE(project::is_project_root(root));
  write_text_file(root + "/project.json", "{}");
  EXPECT_TRUE(project::is_project_root(root));
}

// -------------------------------------------------------------------------------------------------
// Copying assets into the project
// -------------------------------------------------------------------------------------------------

TEST(CopyIn, CopiesAnOutsideFileAndStoresItRelative)
{
  Fixture f;
  const std::string root = temp_dir("copy_in");
  const std::string outside = temp_dir("copy_src");
  ASSERT_TRUE(project::ensure_tree(root).ok);
  write_text_file(outside + "/forest.png", "PNG-A");

  project::CopyPlan plan;
  ASSERT_TRUE(project::plan_copy(root, project::Folder::kAtlases, outside + "/forest.png", f.scratch, plan).ok);
  EXPECT_EQ(plan.destination, std::string_view{"assets/atlases/forest.png"});
  EXPECT_FALSE(plan.renamed);
  EXPECT_FALSE(plan.identical);
  EXPECT_FALSE(plan.inside);

  ASSERT_TRUE(project::apply_copy(root, plan, outside + "/forest.png", f.scratch).ok);
  EXPECT_TRUE(exists(root + "/assets/atlases/forest.png"));
}

TEST(CopyIn, ReusesIdenticalBytesRatherThanLitteringTheTree)
{
  Fixture f;
  const std::string root = temp_dir("copy_same");
  const std::string outside = temp_dir("copy_same_src");
  ASSERT_TRUE(project::ensure_tree(root).ok);
  write_text_file(outside + "/forest.png", "PNG-A");
  write_text_file(root + "/assets/atlases/forest.png", "PNG-A");

  project::CopyPlan plan;
  ASSERT_TRUE(project::plan_copy(root, project::Folder::kAtlases, outside + "/forest.png", f.scratch, plan).ok);
  EXPECT_TRUE(plan.identical);
  EXPECT_FALSE(plan.renamed);
  EXPECT_EQ(plan.destination, std::string_view{"assets/atlases/forest.png"});
  // Nothing is written, and the one file that was there is untouched
  ASSERT_TRUE(project::apply_copy(root, plan, outside + "/forest.png", f.scratch).ok);
  EXPECT_FALSE(exists(root + "/assets/atlases/forest-2.png"));
}

TEST(CopyIn, RenamesAroundADifferentFileOfTheSameName)
{
  Fixture f;
  const std::string root = temp_dir("copy_clash");
  const std::string outside = temp_dir("copy_clash_src");
  ASSERT_TRUE(project::ensure_tree(root).ok);
  write_text_file(outside + "/forest.png", "PNG-A");
  write_text_file(root + "/assets/atlases/forest.png", "PNG-DIFFERENT");

  project::CopyPlan plan;
  ASSERT_TRUE(project::plan_copy(root, project::Folder::kAtlases, outside + "/forest.png", f.scratch, plan).ok);
  EXPECT_TRUE(plan.renamed);
  EXPECT_FALSE(plan.identical);
  EXPECT_EQ(plan.destination, std::string_view{"assets/atlases/forest-2.png"});
  ASSERT_TRUE(project::apply_copy(root, plan, outside + "/forest.png", f.scratch).ok);
  EXPECT_TRUE(exists(root + "/assets/atlases/forest-2.png"));
}

TEST(CopyIn, AFileAlreadyInsideIsJustRelativized)
{
  Fixture f;
  const std::string root = temp_dir("copy_inside");
  ASSERT_TRUE(project::ensure_tree(root).ok);
  write_text_file(root + "/assets/atlases/forest.png", "PNG-A");

  project::CopyPlan plan;
  ASSERT_TRUE(
    project::plan_copy(root, project::Folder::kAtlases, root + "/assets/atlases/forest.png", f.scratch, plan).ok);
  EXPECT_TRUE(plan.inside);
  EXPECT_EQ(plan.destination, std::string_view{"assets/atlases/forest.png"});
  EXPECT_TRUE(project::apply_copy(root, plan, root + "/assets/atlases/forest.png", f.scratch).ok);
}

TEST(CopyIn, AnOutsideFileIsOutsideWhateverIsRelative)
{
  // Every other copy test uses absolute paths for both, which is what a file dialog gives. The
  // editor's root is whatever the manifest was written to, though, and a source may be whatever was
  // typed, so either can be relative -- and resolving the source against the *root* made an outside
  // file look like one already inside, stored under a path that named nothing.
  Fixture f;
  const std::string root = temp_dir("copy_relative");
  ASSERT_TRUE(project::ensure_tree(root).ok);
  const std::string outside = temp_dir("copy_relative_src");
  write_text_file(outside + "/forest.png", "PNG-A");

  // Both named relative to the working directory, which is what they are measured against
  std::error_code ec;
  const std::filesystem::path previous = std::filesystem::current_path(ec);
  ASSERT_FALSE(ec);
  std::filesystem::current_path(std::filesystem::path{::testing::TempDir()}, ec);
  ASSERT_FALSE(ec);

  project::CopyPlan plan;
  const Status planned =
    project::plan_copy("copy_relative", project::Folder::kAtlases, "copy_relative_src/forest.png", f.scratch, plan);
  EXPECT_TRUE(planned.ok) << planned.message.c_str();
  EXPECT_FALSE(plan.inside) << "a file beside the project is not in the project";
  EXPECT_EQ(plan.destination, std::string_view{"assets/atlases/forest.png"});
  const Status copied = project::apply_copy("copy_relative", plan, "copy_relative_src/forest.png", f.scratch);
  EXPECT_TRUE(copied.ok) << copied.message.c_str();
  EXPECT_TRUE(file::exists("copy_relative/assets/atlases/forest.png"));

  // And the copy, now in the tree, is recognised as inside it -- by a relative path either way
  project::CopyPlan second;
  ASSERT_TRUE(
    project::plan_copy(
      "copy_relative", project::Folder::kAtlases, "copy_relative/assets/atlases/forest.png", f.scratch, second)
      .ok);
  EXPECT_TRUE(second.inside);
  EXPECT_EQ(second.destination, std::string_view{"assets/atlases/forest.png"});

  std::filesystem::current_path(previous, ec);
}

TEST(CopyIn, RefusesAnEmptyChoice)
{
  Fixture f;
  const std::string root = temp_dir("copy_empty");
  project::CopyPlan plan;
  EXPECT_FALSE(project::plan_copy(root, project::Folder::kAtlases, "", f.scratch, plan).ok);
}

// -------------------------------------------------------------------------------------------------
// The level index
// -------------------------------------------------------------------------------------------------

TEST(Index, AddsFindsAndRenamesMembers)
{
  Fixture f;
  project::Project p{f.project_arena};
  project::create_default(p, "shoreline", "/p");
  EXPECT_EQ(p.name, std::string_view{"shoreline"});

  const std::size_t over = project::add_level(p, "overworld", "levels/overworld.json");
  const std::size_t cave = project::add_level(p, "cave", "levels/cave.lvlb");
  ASSERT_NE(over, project::kNoLevel);
  ASSERT_NE(cave, project::kNoLevel);
  EXPECT_EQ(project::find_level(p, "cave"), cave);
  EXPECT_EQ(project::find_level(p, "nowhere"), project::kNoLevel);
  EXPECT_EQ(project::find_level_by_file(p, "levels/cave.lvlb"), cave);
  // How a portal that named its destination by path is matched to a member
  EXPECT_EQ(project::find_level_by_file_name(p, "../old/cave.lvlb"), cave);

  // A name already in use is refused, since portals address levels by name
  EXPECT_EQ(project::add_level(p, "cave", "levels/other.json"), project::kNoLevel);
  EXPECT_EQ(project::add_level(p, "", "levels/other.json"), project::kNoLevel);

  EXPECT_TRUE(project::rename_level(p, cave, "caverns"));
  EXPECT_EQ(project::find_level(p, "caverns"), cave);
  EXPECT_FALSE(project::rename_level(p, cave, "overworld"));
  EXPECT_EQ(p.levels[cave].name, std::string_view{"caverns"});
}

TEST(Index, HoldsEachMembersObjectNames)
{
  Fixture f;
  project::Project p{f.project_arena};
  project::create_default(p, "shoreline", "/p");
  const std::size_t over = project::add_level(p, "overworld", "levels/overworld.json");
  const std::size_t cave = project::add_level(p, "cave", "levels/cave.json");

  const Name over_portals[] = {Name{"west_gate"}, Name{"cave_mouth"}};
  const Name over_markers[] = {Name{"spawn"}};
  const Name cave_portals[] = {Name{"exit"}};
  ASSERT_TRUE(
    project::set_level_objects(
      p,
      over,
      project::LevelObjects{
        .extents = {256, 256}, .portals = over_portals, .portal_count = 2, .markers = over_markers, .marker_count = 1},
      f.scratch)
      .ok);
  ASSERT_TRUE(
    project::set_level_objects(
      p, cave, project::LevelObjects{.extents = {64, 48}, .portals = cave_portals, .portal_count = 1}, f.scratch)
      .ok);

  EXPECT_EQ(p.levels[over].extents.width, 256);
  EXPECT_EQ(p.levels[cave].extents.height, 48);
  ASSERT_EQ(p.levels[over].portal_count, 2U);
  EXPECT_EQ(project::portals_of(p, p.levels[over])[0], std::string_view{"west_gate"});
  EXPECT_EQ(project::portals_of(p, p.levels[over])[1], std::string_view{"cave_mouth"});
  ASSERT_EQ(p.levels[over].marker_count, 1U);
  EXPECT_EQ(project::markers_of(p, p.levels[over])[0], std::string_view{"spawn"});
  ASSERT_EQ(p.levels[cave].portal_count, 1U);
  EXPECT_EQ(project::portals_of(p, p.levels[cave])[0], std::string_view{"exit"});

  // Re-saving the first level with fewer portals moves the second one's span, not its contents
  const Name fewer[] = {Name{"west_gate"}};
  ASSERT_TRUE(project::set_level_objects(
                p, over, project::LevelObjects{.extents = {256, 256}, .portals = fewer, .portal_count = 1}, f.scratch)
                .ok);
  EXPECT_EQ(p.levels[over].portal_count, 1U);
  ASSERT_EQ(p.levels[cave].portal_count, 1U);
  EXPECT_EQ(project::portals_of(p, p.levels[cave])[0], std::string_view{"exit"});
}

TEST(Index, ValidatesAPortalLinkWithoutLoadingTheTargetLevel)
{
  Fixture f;
  project::Project p{f.project_arena};
  project::create_default(p, "shoreline", "/p");
  const std::size_t cave = project::add_level(p, "cave", "levels/cave.json");
  const Name cave_portals[] = {Name{"exit"}};
  ASSERT_TRUE(
    project::set_level_objects(
      p, cave, project::LevelObjects{.extents = {64, 48}, .portals = cave_portals, .portal_count = 1}, f.scratch)
      .ok);

  EXPECT_EQ(project::portal_link(p, "cave", "exit"), project::LinkState::kResolved);
  EXPECT_EQ(project::portal_link(p, "cave", ""), project::LinkState::kNoPortal);
  EXPECT_EQ(project::portal_link(p, "attic", ""), project::LinkState::kUnknownLevel);
  EXPECT_EQ(project::portal_link(p, "cave", "front_door"), project::LinkState::kUnknownPortal);
  EXPECT_EQ(project::portal_link(p, "attic", "exit"), project::LinkState::kUnknownLevel);
  EXPECT_EQ(project::portal_link(p, "", "anywhere"), project::LinkState::kSelf);
}

TEST(Index, RemovingAMemberCompactsTheNameTable)
{
  Fixture f;
  project::Project p{f.project_arena};
  project::create_default(p, "shoreline", "/p");
  const std::size_t a = project::add_level(p, "a", "levels/a.json");
  const std::size_t b = project::add_level(p, "b", "levels/b.json");
  const Name a_portals[] = {Name{"a1"}, Name{"a2"}};
  const Name b_portals[] = {Name{"b1"}};
  ASSERT_TRUE(
    project::set_level_objects(p, a, project::LevelObjects{.portals = a_portals, .portal_count = 2}, f.scratch).ok);
  ASSERT_TRUE(
    project::set_level_objects(p, b, project::LevelObjects{.portals = b_portals, .portal_count = 1}, f.scratch).ok);
  ASSERT_EQ(p.object_names.size(), 3U);

  project::remove_level(p, a, f.scratch);
  ASSERT_EQ(p.levels.size(), 1U);
  EXPECT_EQ(p.levels[0].name, std::string_view{"b"});
  EXPECT_EQ(p.object_names.size(), 1U);
  ASSERT_EQ(p.levels[0].portal_count, 1U);
  EXPECT_EQ(project::portals_of(p, p.levels[0])[0], std::string_view{"b1"});
}

TEST(Catalogs, RemovingAnEntryRetiresItAndMovesNoOtherId)
{
  Fixture f;
  project::Project p{f.project_arena};
  project::create_default(p, "shoreline", "/p");
  memory::Arena doc;
  memory::push(f.shared, doc, 4UL << 20, "doc");
  level::Level level{doc};
  level::create_default(level, level::Settings{.extents = {2, 1}});

  const level::SemanticId road = project::intern_semantic(p, "road");
  const level::SemanticId river = project::intern_semantic(p, "river");
  const level::MaterialId dirt = project::intern_material(p, "dirt");
  const level::MaterialId snow = project::intern_material(p, "snow");
  const auto sem = level::add_layer(level, level::LayerKind::kSemantic, "semantics");
  const auto mat = level::add_layer(level, level::LayerKind::kMaterial, "materials");
  level::plane<level::IdGrid>(level.layers[sem]).at(0, 0) = road;
  level::plane<level::IdGrid>(level.layers[sem]).at(1, 0) = river;
  level::plane<level::IdGrid>(level.layers[mat]).at(0, 0) = dirt;
  level::plane<level::IdGrid>(level.layers[mat]).at(1, 0) = snow;
  const level::TileSetId id = project::add_tileset(p, "t");
  auto& ts = p.tilesets[id];
  ts.image_width = 32;
  ts.image_height = 16;
  level::reslice(ts);
  ts.tiles[0] = level::TileInfo{.semantic = river, .material = snow};
  ts.tiles[1] = level::TileInfo{.semantic = road, .material = dirt};
  level::set_seasonal_variant(
    ts, level::SeasonalVariant{.tile = 0, .season = "winter", .alternate = 1, .material = snow});
  const level::WfcTileId w = level::add_tile(p.rules[0].wfc, level::TileRef{id, 0});
  p.rules[0].wfc.tiles[w].semantic = river;

  EXPECT_EQ(project::semantic_uses(p, level, road), 2UL);
  EXPECT_EQ(project::semantic_uses(p, level, river), 3UL);
  EXPECT_EQ(project::material_uses(p, level, snow), 3UL);

  project::remove_semantic(p, level, road);
  // The entry keeps its place, so nothing after it moves: the project's other levels are not
  // resident, and their cells would otherwise keep an id that had come to mean something else
  ASSERT_EQ(p.semantics.size(), 3UL);
  EXPECT_TRUE(p.semantics[road].retired);
  EXPECT_EQ(p.semantics[road].name, std::string_view{"road"});
  EXPECT_FALSE(p.semantics[river].retired);
  EXPECT_EQ(p.semantics[river].name, std::string_view{"river"});
  // What the project and the open level hold is cleared outright
  EXPECT_EQ(level::plane<level::IdGrid>(level.layers[sem]).at(0, 0), level::kNoSemantic);
  EXPECT_EQ(level::plane<level::IdGrid>(level.layers[sem]).at(1, 0), river);
  EXPECT_EQ(ts.tiles[0].semantic, river);
  EXPECT_EQ(ts.tiles[1].semantic, level::kNoSemantic);
  EXPECT_EQ(p.rules[0].wfc.tiles[w].semantic, river);

  project::remove_material(p, level, dirt);
  ASSERT_EQ(p.materials.size(), 3UL);
  EXPECT_TRUE(p.materials[dirt].retired);
  EXPECT_EQ(level::plane<level::IdGrid>(level.layers[mat]).at(0, 0), level::kNoMaterial);
  EXPECT_EQ(level::plane<level::IdGrid>(level.layers[mat]).at(1, 0), snow);
  EXPECT_EQ(ts.tiles[0].material, snow);
  EXPECT_EQ(ts.seasonal[0].material, snow);
  EXPECT_EQ(project::material_uses(p, level, snow), 3UL);

  // Interning the name again is that entry's id, not a duplicate -- and does not bring it back:
  // reading a file is what interns, and a file must not undo the project's decision to remove it
  EXPECT_EQ(project::intern_semantic(p, "road"), road);
  EXPECT_TRUE(p.semantics[road].retired);
  EXPECT_EQ(p.semantics.size(), 3UL);
}

TEST(Catalogs, CompactingRenumbersEveryLevelAtOnce)
{
  Fixture f;
  project::Project p{f.project_arena};
  project::create_default(p, "shoreline", "/p");
  memory::Arena doc_a;
  memory::Arena doc_b;
  memory::push(f.shared, doc_a, 4UL << 20, "doc-a");
  memory::push(f.shared, doc_b, 4UL << 20, "doc-b");
  level::Level open{doc_a};
  level::Level sibling{doc_b};
  for (level::Level* l : {&open, &sibling})
  {
    level::create_default(*l, level::Settings{.extents = {3, 1}});
    level::add_layer(*l, level::LayerKind::kSemantic, "semantics");
  }

  const level::SemanticId road = project::intern_semantic(p, "road");
  const level::SemanticId river = project::intern_semantic(p, "river");
  const level::SemanticId rock = project::intern_semantic(p, "rock");
  const auto sem_of = [](level::Level& l) -> level::IdGrid& {
    return level::plane<level::IdGrid>(l.layers[level::find_layer(l, level::LayerKind::kSemantic)]);
  };
  for (level::Level* l : {&open, &sibling})
  {
    sem_of(*l).at(0, 0) = road;
    sem_of(*l).at(1, 0) = river;
    sem_of(*l).at(2, 0) = rock;
  }
  const level::TileSetId id = project::add_tileset(p, "t");
  p.tilesets[id].image_width = 32;
  p.tilesets[id].image_height = 16;
  level::reslice(p.tilesets[id]);
  p.tilesets[id].tiles[0].semantic = rock;

  EXPECT_FALSE(project::needs_compaction(p));
  project::remove_semantic(p, open, river);
  EXPECT_TRUE(project::needs_compaction(p));
  // The sibling is not resident, so its cells still name the retired entry and the one after it
  EXPECT_EQ(sem_of(sibling).at(1, 0), river);
  EXPECT_EQ(sem_of(sibling).at(2, 0), rock);

  // Planned once, then applied to every level, and only then do the entries go -- until then the
  // plan's old ids are what the project's own vectors are indexed by
  project::CatalogPlan plan{f.scratch};
  project::plan_compaction(p, plan);
  EXPECT_EQ(plan.retired_semantics, 1UL);
  EXPECT_EQ(plan.retired_materials, 0UL);
  project::apply_compaction(plan, open);
  project::apply_compaction(plan, sibling);
  project::finish_compaction(p, plan);

  ASSERT_EQ(p.semantics.size(), 3UL);
  EXPECT_EQ(p.semantics[1].name, std::string_view{"road"});
  EXPECT_EQ(p.semantics[2].name, std::string_view{"rock"});
  EXPECT_FALSE(project::needs_compaction(p));
  // Both levels moved together, and the retired entry's cells are "none"
  for (level::Level* l : {&open, &sibling})
  {
    EXPECT_EQ(sem_of(*l).at(0, 0), 1) << "road";
    EXPECT_EQ(sem_of(*l).at(1, 0), level::kNoSemantic) << "the removed entry";
    EXPECT_EQ(sem_of(*l).at(2, 0), 2) << "rock";
  }
  // As did what the project itself holds
  EXPECT_EQ(p.tilesets[id].tiles[0].semantic, 2);
}

TEST(Catalogs, RemovingATilesetDoesBothHalvesAndRefusesAcrossSeveralLevels)
{
  Fixture f;
  project::Project p{f.project_arena};
  project::create_default(p, "shoreline", "/p");
  memory::Arena doc;
  memory::push(f.shared, doc, 4UL << 20, "doc");
  level::Level level{doc};
  level::create_default(level, level::Settings{.extents = {2, 1}});

  ASSERT_EQ(project::add_tileset(p, "a"), 0);
  ASSERT_EQ(project::add_tileset(p, "b"), 1);
  EXPECT_EQ(project::find_tileset(p, "b"), 1U);
  EXPECT_EQ(project::find_tileset(p, "nowhere"), p.tilesets.size());
  auto& ground = level::plane<level::TileGrid>(level.layers[1]);
  ground.at(0, 0) = level::TileRef{0, 3};
  ground.at(1, 0) = level::TileRef{1, 4};

  // The tileset leaves the project and the level's references follow
  ASSERT_TRUE(project::remove_tileset(p, level, 0).ok);
  ASSERT_EQ(p.tilesets.size(), 1U);
  EXPECT_EQ(p.tilesets[0].name, std::string_view{"b"});
  EXPECT_TRUE(ground.at(0, 0).empty());
  EXPECT_EQ(ground.at(1, 0), (level::TileRef{0, 4}));

  // With several member levels only the open one could be renumbered, so it is refused outright
  project::add_level(p, "one", "levels/one.json");
  project::add_level(p, "two", "levels/two.json");
  const Status s = project::remove_tileset(p, level, 0);
  EXPECT_FALSE(s.ok);
  EXPECT_EQ(p.tilesets.size(), 1U);
}

TEST(Index, SeasonsAreAddedFoundAndRemoved)
{
  Fixture f;
  project::Project p{f.project_arena};
  project::create_default(p, "shoreline", "/p");
  // A project starts with one season, as a level used to
  ASSERT_EQ(p.seasons.size(), 1U);
  EXPECT_EQ(p.seasons[0].name, std::string_view{"default"});

  const level::SeasonId winter = project::add_season(p, "winter");
  EXPECT_EQ(winter, 1);
  EXPECT_EQ(project::find_season(p, "winter"), winter);

  project::remove_season(p, 0);
  ASSERT_EQ(p.seasons.size(), 1U);
  EXPECT_EQ(p.seasons[0].name, std::string_view{"winter"});
  // The cycle must not become empty
  EXPECT_DEATH(project::remove_season(p, 0), "at least one season");
}

TEST(Index, MarkerTypesAreAddedFoundAndRemoved)
{
  Fixture f;
  project::Project p{f.project_arena};
  project::create_default(p, "shoreline", "/p");
  // A project starts with none: which types mean anything is the game's business, so lvl has no
  // vocabulary of its own to start it off with
  EXPECT_TRUE(p.marker_types.empty());

  EXPECT_EQ(project::add_marker_type(p, "player"), 0U);
  EXPECT_EQ(project::add_marker_type(p, "chest"), 1U);
  // Idempotent, because adding is what reading a level's markers does
  EXPECT_EQ(project::add_marker_type(p, "player"), 0U);
  EXPECT_EQ(p.marker_types.size(), 2U);
  EXPECT_EQ(project::find_marker_type(p, "chest"), 1U);
  EXPECT_EQ(project::find_marker_type(p, "nothing"), p.marker_types.size());
  // An empty name is not a type
  EXPECT_EQ(project::add_marker_type(p, ""), p.marker_types.size());
  EXPECT_EQ(p.marker_types.size(), 2U);

  project::remove_marker_type(p, 0);
  ASSERT_EQ(p.marker_types.size(), 1U);
  EXPECT_EQ(p.marker_types[0], std::string_view{"chest"});
  // Unlike the seasons, the list may be emptied: it records which types the project uses, and a
  // project may use none
  project::remove_marker_type(p, 0);
  EXPECT_TRUE(p.marker_types.empty());
  // And an index past the end is ignored rather than asserting, as a stale row click would give
  project::remove_marker_type(p, 4);
}

TEST(Index, InternsCatalogEntriesByName)
{
  Fixture f;
  project::Project p{f.project_arena};
  project::create_default(p, "shoreline", "/p");
  // Index 0 is the reserved "none" entry, as in a level
  ASSERT_EQ(p.semantics.size(), 1U);
  EXPECT_EQ(p.semantics[0].name, std::string_view{"none"});
  const level::SemanticId grass = project::intern_semantic(p, "grass");
  EXPECT_EQ(grass, 1);
  EXPECT_EQ(project::intern_semantic(p, "grass"), grass);
  EXPECT_EQ(project::intern_material(p, "stone"), 1);
  EXPECT_EQ(project::find_season(p, "default"), 0);
  // Not found reads as one past the end, like level::find_season
  EXPECT_EQ(project::find_season(p, "winter"), static_cast<level::SeasonId>(p.seasons.size()));
}

TEST(Index, ResetEmptiesTheProject)
{
  Fixture f;
  project::Project p{f.project_arena};
  project::create_default(p, "shoreline", "/p");
  project::add_level(p, "a", "levels/a.json");
  project::intern_semantic(p, "grass");
  project::reset(p);
  EXPECT_TRUE(p.levels.empty());
  EXPECT_EQ(p.semantics.size(), 1U);
  EXPECT_EQ(p.name, std::string_view{"untitled"});
}

// -------------------------------------------------------------------------------------------------
// The manifest
// -------------------------------------------------------------------------------------------------

namespace
{

/// A project with something in every part of the manifest
void populate(project::Project& p, memory::Arena& scratch, const std::string& root)
{
  project::create_default(p, "shoreline", root);
  p.semantics[project::intern_semantic(p, "grass")].color = {10, 200, 30, 255};
  project::intern_semantic(p, "road");
  level::Material& stone = p.materials[project::intern_material(p, "stone")];
  stone.friction = 0.5F;
  level::set_material_sound(stone, level::MaterialEvent::kRunning, "assets/audio/clatter.ogg");
  level::sound_of(stone, level::MaterialEvent::kRunning).volume = 80.0F;
  p.seasons.clear();
  p.seasons.push_back(level::Season{.name = "summer", .duration_days = 120, .temperature = 24.0F});
  p.seasons.push_back(level::Season{.name = "winter", .duration_days = 60, .temperature = -4.0F});
  project::add_marker_type(p, "player");
  project::add_marker_type(p, "chest");
  // A real tileset and a real rule set: the manifest names their files, and saving the project
  // writes each one through the standalone format it already had
  const level::TileSetId ts = project::add_tileset(p, "forest");
  p.tilesets[ts].image.assign("assets/atlases/forest.png");
  p.tilesets[ts].image_width = 32;
  p.tilesets[ts].image_height = 16;
  level::reslice(p.tilesets[ts]);
  p.tilesets[ts].tiles[1].name.assign("cobble");
  p.tilesets[ts].tiles[1].semantic = project::intern_semantic(p, "road");
  // A tile group: it lives in the tileset, so the manifest carries it through that tileset's file
  const level::TileIndex rock[] = {0, level::kNoTileIndex};
  ASSERT_EQ(level::set_group(p.tilesets[ts], "rock", level::Extents{2, 1}, rock), 0);
  // Two scatter profiles, the second sharing the object table with the first
  const std::size_t forest = project::add_scatter(p, "forest");
  p.scatter[forest].settings = project::ScatterSettings{
    .count = 40,
    .spacing = 2,
    .attempts = 80,
    .use_band = true,
    .lo = 0.3F,
    .hi = 0.6F,
    .use_semantic = true,
    .semantic = project::intern_semantic(p, "grass"),
    .use_collision = true,
    .blocked = level::collision::kSolid | level::collision::kPlatform,
    .only_empty = false,
    .region = false};
  project::add_scatter_object(p, forest, project::ScatterObject{.tileset = "forest", .group = "rock", .weight = 3.0F});
  project::add_scatter_object(p, forest, project::ScatterObject{.tileset = "gone", .group = "hut", .weight = 0.5F});
  const std::size_t boulders = project::add_scatter(p, "boulders");
  project::add_scatter_object(p, boulders, project::ScatterObject{.tileset = "forest", .group = "rock"});
  p.rules[0].wfc.name = "forest";
  level::add_tile(p.rules[0].wfc, level::TileRef{ts, 1});
  level::set_allowed(p.rules[0].wfc, 0, 0, level::Direction::kEast, true);

  const std::size_t over = project::add_level(p, "overworld", "levels/overworld.json");
  const std::size_t cave = project::add_level(p, "cave", "levels/cave.lvlb");
  const Name over_portals[] = {Name{"west_gate"}, Name{"cave_mouth"}};
  const Name over_markers[] = {Name{"spawn"}};
  const Name cave_portals[] = {Name{"exit"}};
  ASSERT_TRUE(
    project::set_level_objects(
      p,
      over,
      project::LevelObjects{
        .extents = {256, 128}, .portals = over_portals, .portal_count = 2, .markers = over_markers, .marker_count = 1},
      scratch)
      .ok);
  ASSERT_TRUE(
    project::set_level_objects(
      p, cave, project::LevelObjects{.extents = {64, 48}, .portals = cave_portals, .portal_count = 1}, scratch)
      .ok);
}

}  // namespace

TEST(Scatter, AProfileWrittenBeforeTheLevelTestReadsWithoutOne)
{
  Fixture f;
  // The level test is appended to the settings, so the bytes a 0.13 editor wrote are these minus
  // its two fields and the one 0.18 put after them, under a header that says 0.13
  const project::ScatterSettings now{.count = 9, .use_level = true, .level = 4, .only_empty = false};
  auto bytes = memory::make_vector<std::uint8_t>(f.scratch);
  const std::size_t n = binary::serialize(bytes, binary::Kind::kScatter, now);
  project::ScatterSettings read;
  ASSERT_TRUE(binary::deserialize(bytes.data(), n, binary::Kind::kScatter, read).ok);
  EXPECT_TRUE(read.use_level);
  EXPECT_EQ(read.level, 4U);

  const std::uint32_t older = 1300;
  std::memcpy(bytes.data() + 4, &older, sizeof(older));
  const std::size_t m = n - 2 * sizeof(std::uint8_t) - sizeof(std::uint16_t);
  project::ScatterSettings from_old;
  const Status status = binary::deserialize(bytes.data(), m, binary::Kind::kScatter, from_old);
  ASSERT_TRUE(status.ok) << status;
  EXPECT_EQ(from_old.count, 9);
  EXPECT_FALSE(from_old.only_empty);
  EXPECT_FALSE(from_old.use_level);
}

TEST(Scatter, AnEntryWrittenBeforeGameObjectsIsATileGroup)
{
  Fixture f;
  const project::ScatterObject now{.tileset = "t", .group = "oak", .weight = 2.0F};
  auto bytes = memory::make_vector<std::uint8_t>(f.scratch);
  const std::size_t n = binary::serialize(bytes, binary::Kind::kScatter, now);
  const std::uint32_t older = 1700;
  std::memcpy(bytes.data() + 4, &older, sizeof(older));
  // Less an empty name, which is its two-byte length, and the kind
  project::ScatterObject from_old;
  const Status status = binary::deserialize(bytes.data(), n - 3, binary::Kind::kScatter, from_old);
  ASSERT_TRUE(status.ok) << status;
  EXPECT_EQ(from_old.group.view(), "oak");
  EXPECT_FLOAT_EQ(from_old.weight, 2.0F);
  EXPECT_FALSE(from_old.is_game_object());
}

TEST(Scatter, ProfilesAndTheirObjectsSpanOneTable)
{
  Fixture f;
  project::Project p{f.project_arena};
  EXPECT_TRUE(p.scatter.empty());
  const std::size_t forest = project::add_scatter(p, "forest");
  const std::size_t rocks = project::add_scatter(p, "rocks");
  ASSERT_EQ(forest, 0U);
  ASSERT_EQ(rocks, 1U);
  EXPECT_EQ(project::find_scatter(p, "rocks"), rocks);
  EXPECT_EQ(project::find_scatter(p, "nothing"), project::kNoScatterProfile);
  // A name already taken, and no name at all, are both refused
  EXPECT_EQ(project::add_scatter(p, "forest"), project::kNoScatterProfile);
  EXPECT_EQ(project::add_scatter(p, ""), project::kNoScatterProfile);

  ASSERT_TRUE(project::add_scatter_object(p, forest, project::ScatterObject{.tileset = "t", .group = "oak"}));
  ASSERT_TRUE(project::add_scatter_object(p, rocks, project::ScatterObject{.tileset = "t", .group = "boulder"}));
  // An object added to the first profile moves the second's along, so the table stays packed
  ASSERT_TRUE(
    project::add_scatter_object(p, forest, project::ScatterObject{.tileset = "t", .group = "pine", .weight = 2.0F}));
  EXPECT_EQ(p.scatter_objects.size(), 3U);
  EXPECT_EQ(p.scatter[forest].count, 2U);
  EXPECT_EQ(p.scatter[rocks].count, 1U);
  EXPECT_EQ(p.scatter[rocks].first, 2U);
  EXPECT_EQ(project::objects_of(p, p.scatter[forest])[1].group, std::string_view{"pine"});
  EXPECT_EQ(project::objects_of(p, p.scatter[rocks])[0].group, std::string_view{"boulder"});
  EXPECT_EQ(project::validate_scatter(p), 0U);

  project::remove_scatter_object(p, forest, 0);
  EXPECT_EQ(p.scatter[forest].count, 1U);
  EXPECT_EQ(project::objects_of(p, p.scatter[forest])[0].group, std::string_view{"pine"});
  EXPECT_EQ(p.scatter[rocks].first, 1U);
  EXPECT_EQ(project::objects_of(p, p.scatter[rocks])[0].group, std::string_view{"boulder"});

  // Removing a profile takes its objects and leaves the rest where they were
  project::remove_scatter(p, forest);
  ASSERT_EQ(p.scatter.size(), 1U);
  EXPECT_EQ(p.scatter[0].name, std::string_view{"rocks"});
  EXPECT_EQ(p.scatter[0].first, 0U);
  EXPECT_EQ(p.scatter_objects.size(), 1U);
  EXPECT_EQ(project::objects_of(p, p.scatter[0])[0].group, std::string_view{"boulder"});

  // A profile with no objects has no span to read
  const std::size_t empty = project::add_scatter(p, "empty");
  EXPECT_EQ(project::objects_of(p, p.scatter[empty]), nullptr);

  // Spans that do not pack the table cannot say which objects are whose, so they all go
  p.scatter[0].first = 9;
  EXPECT_EQ(project::validate_scatter(p), 2U);
  EXPECT_TRUE(p.scatter.empty());
  EXPECT_TRUE(p.scatter_objects.empty());
}

TEST(Scatter, RenamingATileGroupTakesTheObjectsNamingItAlong)
{
  Fixture f;
  project::Project p{f.project_arena};
  const level::TileSetId forest = project::add_tileset(p, "forest");
  const level::TileSetId caves = project::add_tileset(p, "caves");
  for (const level::TileSetId ts : {forest, caves})
  {
    p.tilesets[ts].image_width = 32;
    p.tilesets[ts].image_height = 16;
    level::reslice(p.tilesets[ts]);
  }
  const level::TileIndex one[] = {0};
  ASSERT_EQ(level::set_group(p.tilesets[forest], "oak", level::Extents{1, 1}, one), 0);
  ASSERT_EQ(level::set_group(p.tilesets[forest], "pine", level::Extents{1, 1}, one), 1);
  ASSERT_EQ(level::set_group(p.tilesets[caves], "oak", level::Extents{1, 1}, one), 0);
  p.tilesets[forest].groups[0].folder = "trees";
  const std::size_t woods = project::add_scatter(p, "woods");
  const std::size_t mixed = project::add_scatter(p, "mixed");
  project::add_scatter_object(p, woods, project::ScatterObject{.tileset = "forest", .group = "oak"});
  project::add_scatter_object(p, woods, project::ScatterObject{.tileset = "forest", .group = "pine"});
  project::add_scatter_object(p, mixed, project::ScatterObject{.tileset = "forest", .group = "oak"});
  // The same group name in another tileset is another group
  project::add_scatter_object(p, mixed, project::ScatterObject{.tileset = "caves", .group = "oak"});

  std::size_t rebound = 0;
  ASSERT_TRUE(project::rename_group(p, forest, 0, "elm", &rebound).ok);
  EXPECT_EQ(rebound, 2U);
  EXPECT_EQ(level::find_group(p.tilesets[forest], "elm"), 0);
  EXPECT_EQ(level::find_group(p.tilesets[forest], "oak"), level::kNoGroup);
  EXPECT_EQ(p.tilesets[forest].groups[0].folder, std::string_view{"trees"}) << "a rename does not re-file";
  EXPECT_EQ(project::objects_of(p, p.scatter[woods])[0].group, std::string_view{"elm"});
  EXPECT_EQ(project::objects_of(p, p.scatter[woods])[1].group, std::string_view{"pine"});
  EXPECT_EQ(project::objects_of(p, p.scatter[mixed])[0].group, std::string_view{"elm"});
  EXPECT_EQ(project::objects_of(p, p.scatter[mixed])[1].group, std::string_view{"oak"});
  EXPECT_EQ(p.tilesets[caves].groups[0].name, std::string_view{"oak"});

  // A name the tileset already has, no name, and no such group are refused with nothing moved
  EXPECT_FALSE(project::rename_group(p, forest, 0, "pine").ok);
  EXPECT_FALSE(project::rename_group(p, forest, 0, "").ok);
  EXPECT_FALSE(project::rename_group(p, forest, 7, "ash").ok);
  EXPECT_FALSE(project::rename_group(p, p.tilesets.size(), 0, "ash").ok);
  EXPECT_EQ(p.tilesets[forest].groups[0].name, std::string_view{"elm"});
  // ...while a name another tileset's group has is free, and its own name renames nothing
  EXPECT_TRUE(project::rename_group(p, caves, 0, "elm", &rebound).ok);
  EXPECT_EQ(rebound, 1U);
  EXPECT_TRUE(project::rename_group(p, forest, 0, "elm", &rebound).ok);
  EXPECT_EQ(rebound, 0U);
}

TEST(Scatter, CompactingTheCatalogsMovesAProfilesGroundType)
{
  Fixture f;
  project::Project p{f.project_arena};
  level::Level lv{f.scratch};
  level::create_default(lv, level::Settings{.extents = {4, 4}});
  const auto grass = project::intern_semantic(p, "grass");
  const auto road = project::intern_semantic(p, "road");
  const std::size_t index = project::add_scatter(p, "trees");
  p.scatter[index].settings.use_semantic = true;
  p.scatter[index].settings.semantic = road;
  EXPECT_EQ(project::semantic_uses(p, lv, road), 1U);

  // "grass" retired and compacted away: "road" takes its id, and the profile follows it
  project::remove_semantic(p, lv, grass);
  project::CatalogPlan plan{f.scratch};
  project::plan_compaction(p, plan);
  project::apply_compaction(plan, lv);
  project::finish_compaction(p, plan);
  ASSERT_EQ(p.semantics.size(), 2U);
  EXPECT_EQ(p.semantics[1].name, std::string_view{"road"});
  EXPECT_EQ(p.scatter[index].settings.semantic, 1U);
}

TEST(Manifest, RoundTrips)
{
  Fixture f;
  const std::string root = temp_dir("manifest");
  ASSERT_TRUE(project::ensure_tree(root).ok);
  const std::string manifest = root + "/project.json";

  project::Project written{f.project_arena};
  populate(written, f.scratch, root);
  ASSERT_TRUE(project::save_project(manifest.c_str(), written, f.ctx).ok);

  // A second arena, so the loaded project cannot be the same memory
  memory::Arena other;
  memory::push(f.shared, other, 4UL << 20, "project-b");
  project::Project read{other};
  const Status s = project::load_project(manifest.c_str(), read, f.ctx);
  ASSERT_TRUE(s.ok) << s.message.c_str();

  EXPECT_EQ(read.name, std::string_view{"shoreline"});
  // The root comes from where the file was found, not from the file
  EXPECT_EQ(read.root, std::string_view{root});
  ASSERT_EQ(read.semantics.size(), 3U);
  EXPECT_EQ(read.semantics[1].name, std::string_view{"grass"});
  EXPECT_EQ(read.semantics[1].color.g, 200);
  EXPECT_EQ(read.semantics[2].name, std::string_view{"road"});
  ASSERT_EQ(read.materials.size(), 2U);
  EXPECT_EQ(read.materials[1].name, std::string_view{"stone"});
  EXPECT_FLOAT_EQ(read.materials[1].friction, 0.5F);
  const level::MaterialSound& running = level::sound_of(read.materials[1], level::MaterialEvent::kRunning);
  EXPECT_EQ(running.sound, std::string_view{"assets/audio/clatter.ogg"});
  EXPECT_FLOAT_EQ(running.volume, 80.0F);
  EXPECT_TRUE(running.loop);
  EXPECT_TRUE(level::sound_of(read.materials[1], level::MaterialEvent::kWalking).sound.empty());
  ASSERT_EQ(read.seasons.size(), 2U);
  EXPECT_EQ(read.seasons[0].name, std::string_view{"summer"});
  EXPECT_EQ(read.seasons[1].duration_days, 60U);
  // The parts are files of their own, named after themselves, and their contents came back
  ASSERT_EQ(read.tileset_files.size(), 1U);
  EXPECT_EQ(read.tileset_files[0], std::string_view{"tilesets/forest.tileset.json"});
  ASSERT_EQ(read.rule_files.size(), 1U);
  EXPECT_EQ(read.rule_files[0], std::string_view{"rules/forest.rules.json"});
  ASSERT_EQ(read.scatter_files.size(), 2U);
  EXPECT_EQ(read.scatter_files[0], std::string_view{"scatter/forest.scatter.json"});
  EXPECT_EQ(read.scatter_files[1], std::string_view{"scatter/boulders.scatter.json"});
  ASSERT_EQ(read.tilesets.size(), 1U);
  EXPECT_EQ(read.tilesets[0].name, std::string_view{"forest"});
  EXPECT_EQ(read.tilesets[0].image, std::string_view{"assets/atlases/forest.png"});
  ASSERT_GT(read.tilesets[0].tiles.size(), 1U);
  EXPECT_EQ(read.tilesets[0].tiles[1].name, std::string_view{"cobble"});
  ASSERT_EQ(read.tilesets[0].groups.size(), 1U);
  EXPECT_EQ(read.tilesets[0].groups[0].name, std::string_view{"rock"});
  EXPECT_EQ(level::group_cell(read.tilesets[0], read.tilesets[0].groups[0], 0, 0), 0);
  EXPECT_EQ(level::group_cell(read.tilesets[0], read.tilesets[0].groups[0], 1, 0), level::kNoTileIndex);
  EXPECT_EQ(read.semantics[read.tilesets[0].tiles[1].semantic].name, std::string_view{"road"});
  EXPECT_EQ(read.rules[0].wfc.name, std::string_view{"forest"});
  ASSERT_EQ(read.rules[0].wfc.tiles.size(), 1U);
  EXPECT_TRUE(level::allowed(read.rules[0].wfc, 0, 0, level::Direction::kEast));

  // The scatter profiles, their criteria and the flat object table they span
  ASSERT_EQ(read.scatter.size(), 2U);
  EXPECT_EQ(read.scatter[0].name, std::string_view{"forest"});
  EXPECT_EQ(read.scatter[1].name, std::string_view{"boulders"});
  EXPECT_EQ(project::validate_scatter(read), 0U);
  const project::ScatterSettings& st = read.scatter[0].settings;
  EXPECT_EQ(st.count, 40);
  EXPECT_EQ(st.spacing, 2);
  EXPECT_EQ(st.attempts, 80);
  EXPECT_TRUE(st.use_band);
  EXPECT_FLOAT_EQ(st.lo, 0.3F);
  EXPECT_FLOAT_EQ(st.hi, 0.6F);
  EXPECT_TRUE(st.use_semantic);
  // Interned by name, so the id is whatever this project gave that entry
  EXPECT_EQ(read.semantics[st.semantic].name, std::string_view{"grass"});
  EXPECT_TRUE(st.use_collision);
  EXPECT_EQ(st.blocked, level::collision::kSolid | level::collision::kPlatform);
  EXPECT_FALSE(st.only_empty);
  EXPECT_FALSE(st.region);
  ASSERT_EQ(read.scatter[0].count, 2U);
  const project::ScatterObject* objects = project::objects_of(read, read.scatter[0]);
  ASSERT_NE(objects, nullptr);
  EXPECT_EQ(objects[0].group, std::string_view{"rock"});
  EXPECT_FLOAT_EQ(objects[0].weight, 3.0F);
  // An object naming a tileset the project does not have comes back as it was written: a profile
  // outlives what it was written against, and the editor lists it as dangling rather than dropping it
  EXPECT_EQ(objects[1].tileset, std::string_view{"gone"});
  ASSERT_EQ(read.scatter[1].count, 1U);
  EXPECT_EQ(project::objects_of(read, read.scatter[1])[0].group, std::string_view{"rock"});
  // A profile that uses none of the optional tests writes none of them
  EXPECT_TRUE(read.scatter[1].settings.use_band == false);
  EXPECT_TRUE(read.scatter[1].settings.use_semantic == false);

  ASSERT_EQ(read.levels.size(), 2U);
  EXPECT_EQ(read.levels[0].name, std::string_view{"overworld"});
  EXPECT_EQ(read.levels[0].file, std::string_view{"levels/overworld.json"});
  EXPECT_EQ(read.levels[0].extents.width, 256);
  EXPECT_EQ(read.levels[0].extents.height, 128);
  ASSERT_EQ(read.levels[0].portal_count, 2U);
  EXPECT_EQ(project::portals_of(read, read.levels[0])[1], std::string_view{"cave_mouth"});
  ASSERT_EQ(read.marker_types.size(), 2U);
  EXPECT_EQ(read.marker_types[0], std::string_view{"player"});
  EXPECT_EQ(read.marker_types[1], std::string_view{"chest"});
  ASSERT_EQ(read.levels[0].marker_count, 1U);
  EXPECT_EQ(project::markers_of(read, read.levels[0])[0], std::string_view{"spawn"});
  ASSERT_EQ(read.levels[1].portal_count, 1U);
  EXPECT_EQ(project::portals_of(read, read.levels[1])[0], std::string_view{"exit"});
  // Neither level file was written, so both are flagged rather than silently linked
  EXPECT_TRUE(read.levels[0].missing);
  EXPECT_TRUE(read.levels[1].missing);

  // A link into a sibling resolves from the index alone
  EXPECT_EQ(project::portal_link(read, "cave", "exit"), project::LinkState::kResolved);
}

TEST(Manifest, IsStableWhenWrittenTwice)
{
  Fixture f;
  const std::string root = temp_dir("manifest_stable");
  ASSERT_TRUE(project::ensure_tree(root).ok);
  const std::string first = root + "/project.json";
  const std::string second = root + "/again.json";

  project::Project p{f.project_arena};
  populate(p, f.scratch, root);
  ASSERT_TRUE(project::save_project(first.c_str(), p, f.ctx).ok);

  memory::Arena other;
  memory::push(f.shared, other, 4UL << 20, "project-b");
  project::Project read{other};
  ASSERT_TRUE(project::load_project(first.c_str(), read, f.ctx).ok);
  ASSERT_TRUE(project::save_project(second.c_str(), read, f.ctx).ok);

  // Byte-for-byte: a load/save cycle must not churn the file
  memory::Scope scope{f.scratch};
  char* a = nullptr;
  char* b = nullptr;
  std::size_t size_a = 0;
  std::size_t size_b = 0;
  ASSERT_TRUE(file::read(first.c_str(), f.scratch, a, size_a).ok);
  ASSERT_TRUE(file::read(second.c_str(), f.scratch, b, size_b).ok);
  ASSERT_EQ(size_a, size_b);
  EXPECT_EQ(std::string_view(a, size_a), std::string_view(b, size_b));
}

TEST(Manifest, TracksWhichLevelFilesAreThere)
{
  Fixture f;
  const std::string root = temp_dir("manifest_missing");
  ASSERT_TRUE(project::ensure_tree(root).ok);
  write_text_file(root + "/levels/overworld.json", "{}");
  const std::string manifest = root + "/project.json";

  project::Project p{f.project_arena};
  populate(p, f.scratch, root);
  ASSERT_TRUE(project::save_project(manifest.c_str(), p, f.ctx).ok);

  memory::Arena other;
  memory::push(f.shared, other, 4UL << 20, "project-b");
  project::Project read{other};
  ASSERT_TRUE(project::load_project(manifest.c_str(), read, f.ctx).ok);
  EXPECT_FALSE(read.levels[0].missing);
  EXPECT_TRUE(read.levels[1].missing);
}

TEST(Manifest, CreateProjectWritesTheTreeAndTheManifest)
{
  Fixture f;
  const std::string root = temp_dir("create");
  project::Project p{f.project_arena};
  ASSERT_TRUE(project::create_project(root.c_str(), "shoreline", p, f.ctx).ok);
  EXPECT_TRUE(project::is_project_root(root));
  EXPECT_TRUE(is_directory(root + "/levels"));
  EXPECT_TRUE(is_directory(root + "/assets/atlases"));
  EXPECT_TRUE(is_directory(root + "/artifacts"));
  EXPECT_EQ(p.name, std::string_view{"shoreline"});
  EXPECT_TRUE(p.levels.empty());

  memory::Arena other;
  memory::push(f.shared, other, 4UL << 20, "project-b");
  project::Project read{other};
  ASSERT_TRUE(project::open_project(root.c_str(), read, f.ctx).ok);
  EXPECT_EQ(read.name, std::string_view{"shoreline"});
}

TEST(Manifest, NamesTheProjectAfterItsFolderWhenItHasNoName)
{
  Fixture f;
  const std::string root = temp_dir("unnamed_project");
  ASSERT_TRUE(project::ensure_tree(root).ok);
  write_text_file(root + "/project.json", R"({"format": "lvl-project", "version": 100})");

  project::Project p{f.project_arena};
  ASSERT_TRUE(project::open_project(root.c_str(), p, f.ctx).ok);
  EXPECT_EQ(p.name, std::string_view{"unnamed_project"});
}

TEST(Manifest, RejectsBadFiles)
{
  Fixture f;
  const std::string root = temp_dir("manifest_bad");
  ASSERT_TRUE(project::ensure_tree(root).ok);
  project::Project p{f.project_arena};

  struct Case
  {
    const char* name;
    const char* text;
  };
  const Case cases[] = {
    {"not_json.json", "{ this is not json"},
    {"not_an_object.json", "[1, 2, 3]"},
    {"wrong_format.json", R"({"format": "lvl-level", "version": 100})"},
    {"from_the_future.json", R"({"format": "lvl-project", "version": 99999})"},
    {"nameless_level.json", R"({"format": "lvl-project", "version": 100, "levels": [{"file": "levels/a.json"}]})"},
    {"duplicate_level.json",
     R"({"format": "lvl-project", "version": 100, "levels": [
          {"name": "a", "file": "levels/a.json"}, {"name": "a", "file": "levels/b.json"}]})"},
    {"level_is_not_an_object.json", R"({"format": "lvl-project", "version": 100, "levels": [7]})"},
    {"bad_size.json",
     R"({"format": "lvl-project", "version": 100, "levels": [
          {"name": "a", "file": "levels/a.json", "size": "big"}]})"},
    {"bad_tileset_list.json", R"({"format": "lvl-project", "version": 100, "tilesets": 7})"},
  };
  for (const Case& c : cases)
  {
    const std::string path = root + "/" + c.name;
    write_text_file(path, c.text);
    const Status s = project::load_project(path.c_str(), p, f.ctx);
    EXPECT_FALSE(s.ok) << c.name;
    EXPECT_FALSE(s.message.empty()) << c.name;
  }
  const Status missing = project::load_project((root + "/not_there.json").c_str(), p, f.ctx);
  EXPECT_FALSE(missing.ok);
  EXPECT_FALSE(project::open_project(temp_dir("no_manifest").c_str(), p, f.ctx).ok);
}

TEST(Project, RuleSetsAreFoundAddedAndInternedByName)
{
  Fixture f;
  project::Project p{f.project_arena};
  memory::Arena doc;
  memory::push(f.shared, doc, 4UL << 20, "doc");
  level::Level level{doc};

  // A project always holds one, as it always holds one season, so a level always has rules
  ASSERT_EQ(p.rules.size(), 1U);
  EXPECT_EQ(project::rules_of(p, level), 0U);

  const std::size_t cave = project::add_rules(p, "cave");
  EXPECT_EQ(cave, 1U);
  EXPECT_EQ(project::find_rules(p, "cave"), 1U);
  EXPECT_EQ(project::find_rules(p, "nowhere"), project::kNoRules);
  // Interning finds the set of that name rather than adding a second
  EXPECT_EQ(project::intern_rules(p, "cave"), 1U);
  EXPECT_EQ(project::intern_rules(p, "cliffs"), 2U);
  ASSERT_EQ(p.rules.size(), 3U);

  // A level names the set it uses; one naming nothing, or a set that has gone, takes the first
  level.rules = "cave";
  EXPECT_EQ(project::rules_of(p, level), 1U);
  level.rules = "never_existed";
  EXPECT_EQ(project::rules_of(p, level), 0U);
  level.rules.clear();
  EXPECT_EQ(project::rules_of(p, level), 0U);

  level.rules = "cliffs";
  project::remove_rules(p, 1);
  ASSERT_EQ(p.rules.size(), 2U);
  EXPECT_EQ(p.rules[1].wfc.name, std::string_view{"cliffs"});
  EXPECT_EQ(project::rules_of(p, level), 1U);
  // A project keeps at least one, so removing the last is a no-op
  project::remove_rules(p, 1);
  project::remove_rules(p, 0);
  EXPECT_EQ(p.rules.size(), 1U);
}

TEST(Manifest, ManyRuleSetsEachGetTheirOwnFile)
{
  Fixture f;
  const std::string root = temp_dir("manifest_rule_sets");
  ASSERT_TRUE(project::ensure_tree(root).ok);
  const std::string manifest = root + "/project.json";

  project::Project p{f.project_arena};
  populate(p, f.scratch, root);
  // A second set, so the levels of one project can differ by biome
  const std::size_t cave = project::add_rules(p, "cave");
  level::add_tile(p.rules[cave].wfc, level::TileRef{0, 0});
  ASSERT_TRUE(project::save_project(manifest.c_str(), p, f.ctx).ok);
  ASSERT_EQ(p.rule_files.size(), 2U);
  EXPECT_EQ(p.rule_files[0], std::string_view{"rules/forest.rules.json"});
  EXPECT_EQ(p.rule_files[1], std::string_view{"rules/cave.rules.json"});

  memory::Arena other;
  memory::push(f.shared, other, 4UL << 20, "project-b");
  project::Project read{other};
  const Status s = project::load_project(manifest.c_str(), read, f.ctx);
  ASSERT_TRUE(s.ok) << s.message.c_str();
  // Read in the order the manifest lists them, so each set keeps the index its levels name
  ASSERT_EQ(read.rules.size(), 2U);
  EXPECT_EQ(read.rules[0].wfc.name, std::string_view{"forest"});
  EXPECT_EQ(read.rules[1].wfc.name, std::string_view{"cave"});
  EXPECT_EQ(read.rules[0].wfc.tiles.size(), 1U);
  EXPECT_EQ(read.rules[1].wfc.tiles.size(), 1U);
}

TEST(Manifest, CarriesWhichCatalogEntriesAreRetired)
{
  Fixture f;
  const std::string root = temp_dir("manifest_retired");
  ASSERT_TRUE(project::ensure_tree(root).ok);
  const std::string manifest = root + "/project.json";

  project::Project p{f.project_arena};
  populate(p, f.scratch, root);
  memory::Arena doc;
  memory::push(f.shared, doc, 4UL << 20, "doc");
  level::Level level{doc};
  level::create_default(level, level::Settings{.extents = {1, 1}});
  // Already there (populate interned it), so this finds it rather than adding one
  const level::SemanticId grass = project::intern_semantic(p, "grass");
  ASSERT_EQ(grass, 1);
  project::remove_semantic(p, level, grass);
  ASSERT_TRUE(project::save_project(manifest.c_str(), p, f.ctx).ok);

  memory::Arena other;
  memory::push(f.shared, other, 4UL << 20, "project-b");
  project::Project read{other};
  ASSERT_TRUE(project::load_project(manifest.c_str(), read, f.ctx).ok);
  // The id is still reserved, and still says why
  ASSERT_EQ(read.semantics.size(), p.semantics.size());
  EXPECT_EQ(read.semantics[grass].name, std::string_view{"grass"});
  EXPECT_TRUE(read.semantics[grass].retired);
  EXPECT_FALSE(read.semantics[grass + 1].retired);
  EXPECT_TRUE(project::needs_compaction(read));

  // The key is written only for the entry that has it, so a project with nothing retired writes
  // exactly what it always did
  memory::Scope scope{f.scratch};
  char* text = nullptr;
  std::size_t size = 0;
  ASSERT_TRUE(file::read(manifest.c_str(), f.scratch, text, size).ok);
  const std::string_view written{text, size};
  std::size_t occurrences = 0;
  for (std::size_t at = written.find("\"retired\""); at != std::string_view::npos;
       at = written.find("\"retired\"", at + 1))
  {
    ++occurrences;
  }
  EXPECT_EQ(occurrences, 1U);
}

TEST(Manifest, RefusesAProjectWhoseTilesetFileIsGone)
{
  Fixture f;
  const std::string root = temp_dir("manifest_lost_tileset");
  ASSERT_TRUE(project::ensure_tree(root).ok);
  // A tileset's place in the list is the id the levels' cells hold, so a file that will not load
  // cannot be skipped: that would shift every tileset after it
  write_text_file(
    root + "/project.json", R"({"format": "lvl-project", "version": 100, "tilesets": ["tilesets/gone.tileset.json"]})");

  project::Project p{f.project_arena};
  const Status s = project::load_project((root + "/project.json").c_str(), p, f.ctx);
  EXPECT_FALSE(s.ok);
  EXPECT_FALSE(s.message.empty());
}

TEST(Manifest, APartKeepsTheFileItWasGiven)
{
  Fixture f;
  const std::string root = temp_dir("manifest_part_files");
  ASSERT_TRUE(project::ensure_tree(root).ok);
  const std::string manifest = root + "/project.json";

  project::Project p{f.project_arena};
  populate(p, f.scratch, root);
  ASSERT_TRUE(project::save_project(manifest.c_str(), p, f.ctx).ok);
  ASSERT_EQ(p.tileset_files.size(), 1U);
  EXPECT_EQ(p.tileset_files[0], std::string_view{"tilesets/forest.tileset.json"});
  EXPECT_TRUE(file::exists((root + "/tilesets/forest.tileset.json").c_str()));
  EXPECT_TRUE(file::exists((root + "/rules/forest.rules.json").c_str()));

  // Renaming the tileset does not move its file: the project remembers where it put it, so a
  // rename never orphans the file the manifest already names
  p.tilesets[0].name.assign("woods");
  ASSERT_TRUE(project::save_project(manifest.c_str(), p, f.ctx).ok);
  EXPECT_EQ(p.tileset_files[0], std::string_view{"tilesets/forest.tileset.json"});
  EXPECT_FALSE(file::exists((root + "/tilesets/woods.tileset.json").c_str()));

  // A tileset added later gets a file of its own, from its own name
  project::add_tileset(p, "cliffs");
  ASSERT_TRUE(project::save_project(manifest.c_str(), p, f.ctx).ok);
  ASSERT_EQ(p.tileset_files.size(), 2U);
  EXPECT_EQ(p.tileset_files[1], std::string_view{"tilesets/cliffs.tileset.json"});
  EXPECT_TRUE(file::exists((root + "/tilesets/cliffs.tileset.json").c_str()));
}

TEST(Manifest, SavingElsewhereMovesTheProjectThere)
{
  Fixture f;
  const std::string root = temp_dir("manifest_from");
  const std::string elsewhere = temp_dir("manifest_to");
  ASSERT_TRUE(project::ensure_tree(root).ok);

  project::Project p{f.project_arena};
  populate(p, f.scratch, root);
  ASSERT_TRUE(project::save_project((root + "/project.json").c_str(), p, f.ctx).ok);
  // A project is where its manifest is, writing as well as reading, so its parts follow it and the
  // tree is created on the way
  ASSERT_TRUE(project::save_project((elsewhere + "/project.json").c_str(), p, f.ctx).ok);
  EXPECT_EQ(p.root, std::string_view{elsewhere});
  EXPECT_TRUE(file::exists((elsewhere + "/tilesets/forest.tileset.json").c_str()));
  EXPECT_TRUE(is_directory(elsewhere + "/levels"));

  memory::Arena other;
  memory::push(f.shared, other, 4UL << 20, "project-b");
  project::Project read{other};
  ASSERT_TRUE(project::open_project(elsewhere.c_str(), read, f.ctx).ok);
  ASSERT_EQ(read.tilesets.size(), 1U);
  EXPECT_EQ(read.tilesets[0].name, std::string_view{"forest"});
}

TEST(Manifest, NamesTheSectorsALevelIsExportedIn)
{
  Fixture f;
  const std::string root = temp_dir("manifest_sectors");
  project::Project p{f.project_arena};
  populate(p, f.scratch, root);
  const std::string manifest = root + "/project.json";
  const auto text = [&] {
    std::ifstream in{manifest};
    return std::string{std::istreambuf_iterator<char>{in}, {}};
  };
  // A project that does not export sectors says nothing about them, as one never has
  ASSERT_TRUE(project::save_project(manifest.c_str(), p, f.ctx).ok);
  EXPECT_EQ(text().find("sector"), std::string::npos);

  ASSERT_FALSE(p.levels.empty());
  p.sector_size = 640;
  p.levels[0].sectors.assign("sectors/overworld/index.json");
  ASSERT_TRUE(project::save_project(manifest.c_str(), p, f.ctx).ok);

  memory::Arena other;
  memory::push(f.shared, other, 4UL << 20, "project-b");
  project::Project read{other};
  ASSERT_TRUE(project::load_project(manifest.c_str(), read, f.ctx).ok);
  EXPECT_EQ(read.sector_size, 640);
  EXPECT_EQ(read.levels[0].sectors, std::string_view{"sectors/overworld/index.json"});
  for (std::size_t i = 1; i < read.levels.size(); ++i)
  {
    EXPECT_TRUE(read.levels[i].sectors.empty());
  }
}

TEST(Manifest, NamesTheSoundfontOnlyWhereThereIsOne)
{
  Fixture f;
  const std::string root = temp_dir("manifest_soundfont");
  project::Project p{f.project_arena};
  populate(p, f.scratch, root);
  const std::string manifest = root + "/project.json";
  const auto text = [&] {
    std::ifstream in{manifest};
    return std::string{std::istreambuf_iterator<char>{in}, {}};
  };
  ASSERT_TRUE(project::save_project(manifest.c_str(), p, f.ctx).ok);
  EXPECT_EQ(text().find("soundfont"), std::string::npos);
  p.soundfont.assign("assets/soundfonts/a.sf2");
  ASSERT_TRUE(project::save_project(manifest.c_str(), p, f.ctx).ok);
  memory::Arena other;
  memory::push(f.shared, other, 4UL << 20, "project-b");
  project::Project read{other};
  ASSERT_TRUE(project::load_project(manifest.c_str(), read, f.ctx).ok);
  EXPECT_EQ(read.soundfont, std::string_view{"assets/soundfonts/a.sf2"});
}

TEST(Manifest, TwoLevelsNeverShareASectorsFolder)
{
  Fixture f;
  const std::string root = temp_dir("sector_folders");
  project::Project p{f.project_arena};
  populate(p, f.scratch, root);
  p.sector_size = 4;
  p.root.assign(root);
  ASSERT_GE(p.levels.size(), 2U);
  p.levels[0].file.assign("levels/cave.json");
  p.levels[1].file.assign("levels/cave.lvlb");
  memory::Arena doc;
  memory::push(f.shared, doc, 8UL << 20, "doc");
  level::Level lv{doc};
  level::create_default(lv, level::Settings{.name = "cave", .extents = {6, 5}});
  ASSERT_TRUE(project::export_sectors(p, lv, "levels/cave.json", f.ctx, p.levels[0].sectors).ok);
  EXPECT_EQ(p.levels[0].sectors, std::string_view{"sectors/cave/index.json"});
  EXPECT_TRUE(file::exists((root + "/sectors/cave/1_1.json").c_str()));
  // Exporting the same level again is the ordinary case; another file of that name is not
  EXPECT_TRUE(project::export_sectors(p, lv, "levels/cave.json", f.ctx, p.levels[0].sectors).ok);
  Path clash;
  EXPECT_FALSE(project::export_sectors(p, lv, "levels/cave.lvlb", f.ctx, clash).ok);
}

TEST(Manifest, RefusesToWriteABinaryManifest)
{
  Fixture f;
  const std::string root = temp_dir("manifest_binary");
  ASSERT_TRUE(project::ensure_tree(root).ok);
  project::Project p{f.project_arena};
  project::create_default(p, "shoreline", root);
  // The manifest is always JSON (see io.hpp); a .lvlb path is a mistake, not a format choice
  EXPECT_FALSE(project::save_project((root + "/project.lvlb").c_str(), p, f.ctx).ok);
}

// -------------------------------------------------------------------------------------------------
// Sprite sheets and animation sets
// -------------------------------------------------------------------------------------------------

TEST(Sprites, SheetsAreFoundAddedAndInternedByName)
{
  Fixture f;
  project::Project p{f.project_arena};
  EXPECT_TRUE(p.sprites.empty());
  const std::size_t red = project::add_sprite_sheet(p, "red");
  const std::size_t blue = project::add_sprite_sheet(p, "blue");
  ASSERT_EQ(red, 0U);
  ASSERT_EQ(blue, 1U);
  EXPECT_EQ(project::find_sprite_sheet(p, "blue"), blue);
  EXPECT_EQ(project::find_sprite_sheet(p, "nothing"), project::kNoSpriteSheet);
  // A name already taken, and no name at all, are both refused
  EXPECT_EQ(project::add_sprite_sheet(p, "red"), project::kNoSpriteSheet);
  EXPECT_EQ(project::add_sprite_sheet(p, ""), project::kNoSpriteSheet);

  const level::FrameGroup group{.layout = level::FrameLayout::kGrid, .rect = {0, 0, 64, 64}, .rows = 1, .cols = 6};
  ASSERT_NE(level::set_sequence(p.sprites[red], "red_walk_down", &group, 1), level::kNoSequence);
  EXPECT_EQ(p.sprites[red].sequences.size(), 1U);

  // Interning is what reading a file does: the same name comes back emptied, ready to be refilled,
  // so reading one twice does not leave two sheets or the file's frames on top of what was there
  EXPECT_EQ(project::intern_sprite_sheet(p, "red"), red);
  EXPECT_TRUE(p.sprites[red].sequences.empty());
  EXPECT_TRUE(p.sprites[red].groups.empty());
  EXPECT_EQ(p.sprites.size(), 2U);
  EXPECT_EQ(project::intern_sprite_sheet(p, "green"), 2U);

  project::remove_sprite_sheet(p, blue);
  ASSERT_EQ(p.sprites.size(), 2U);
  EXPECT_EQ(p.sprites[0].name, std::string_view{"red"});
  EXPECT_EQ(p.sprites[1].name, std::string_view{"green"});
}

TEST(Sprites, RenamingASequenceTakesEverythingPlayingItAlong)
{
  // A sequence is addressed by name from outside its sheet, so a rename that left the bindings and
  // effects naming the old name would be a delete in all but name
  Fixture f;
  project::Project p{f.project_arena};
  const std::size_t red = project::add_sprite_sheet(p, "red");
  const level::FrameGroup group{.rect = {0, 0, 32, 32}};
  ASSERT_NE(level::set_sequence(p.sprites[red], "red_walk_down", &group, 1), level::kNoSequence);
  ASSERT_NE(level::set_sequence(p.sprites[red], "red_walk_up", &group, 1), level::kNoSequence);
  const std::size_t set = project::add_animation_set(p, "red");
  ASSERT_NE(set, project::kNoAnimationSet);
  ASSERT_NE(
    level::set_binding(p.animations[set], "Move", "Down", level::AnimationEntry{.frames = "red_walk_down"}),
    level::kNoBinding);
  ASSERT_NE(
    level::set_binding(p.animations[set], "Idle", "Down", level::AnimationEntry{.frames = "red_walk_down"}),
    level::kNoBinding);
  ASSERT_NE(
    level::set_binding(p.animations[set], "Move", "Up", level::AnimationEntry{.frames = "red_walk_up"}),
    level::kNoBinding);
  ASSERT_TRUE(level::set_binding(p.animations[set], "Move", "Up", {.frames = "red_walk_down"}, "winter"));
  p.animations[set].has_preview = true;
  p.animations[set].preview.frames = "red_walk_down";
  const std::size_t rain = project::add_weather_effect(p, "rain");
  ASSERT_NE(rain, level::kNoWeatherEffect);
  p.weather_effects[rain].sequence = "red_walk_down";

  std::size_t rebound = 0;
  ASSERT_TRUE(project::rename_sequence(p, red, 0, "red_stride_down", &rebound).ok);
  EXPECT_EQ(p.sprites[red].sequences[0].name, std::string_view{"red_stride_down"});
  EXPECT_FALSE(project::find_sequence(p, "red_walk_down").found());
  // Two bindings, one more that is for a season, the preview and the weather effect
  EXPECT_EQ(rebound, 5U);
  const level::AnimationSet& a = p.animations[set];
  EXPECT_EQ(a.bindings[level::find_binding(a, "Move", "Down")].entry.frames, std::string_view{"red_stride_down"});
  EXPECT_EQ(a.bindings[level::find_binding(a, "Idle", "Down")].entry.frames, std::string_view{"red_stride_down"});
  EXPECT_EQ(a.preview.frames, std::string_view{"red_stride_down"});
  EXPECT_EQ(p.weather_effects[rain].sequence, std::string_view{"red_stride_down"});
  // A binding naming another sequence is left alone, and so is that sequence
  EXPECT_EQ(a.bindings[level::find_binding(a, "Move", "Up")].entry.frames, std::string_view{"red_walk_up"});
  EXPECT_EQ(p.sprites[red].sequences[1].name, std::string_view{"red_walk_up"});
  // The frames are the sequence's, not its name's
  EXPECT_EQ(level::frame_count(p.sprites[red], p.sprites[red].sequences[0]), 1U);
}

TEST(Sprites, RenamingASequenceIsRefusedForANameTheGameAlreadyHas)
{
  // A sequence name is global to the game, so one defined by ANY sheet is taken
  Fixture f;
  project::Project p{f.project_arena};
  const std::size_t red = project::add_sprite_sheet(p, "red");
  const std::size_t blue = project::add_sprite_sheet(p, "blue");
  const level::FrameGroup group{.rect = {0, 0, 32, 32}};
  ASSERT_NE(level::set_sequence(p.sprites[red], "red_idle", &group, 1), level::kNoSequence);
  ASSERT_NE(level::set_sequence(p.sprites[red], "red_walk", &group, 1), level::kNoSequence);
  ASSERT_NE(level::set_sequence(p.sprites[blue], "blue_idle", &group, 1), level::kNoSequence);
  const std::size_t set = project::add_animation_set(p, "red");
  ASSERT_NE(
    level::set_binding(p.animations[set], "Idle", "Down", level::AnimationEntry{.frames = "red_idle"}),
    level::kNoBinding);

  EXPECT_FALSE(project::rename_sequence(p, red, 0, "red_walk").ok);
  EXPECT_FALSE(project::rename_sequence(p, red, 0, "blue_idle").ok);
  EXPECT_FALSE(project::rename_sequence(p, red, 0, "").ok);
  EXPECT_FALSE(project::rename_sequence(p, red, 2, "nowhere").ok);
  EXPECT_FALSE(project::rename_sequence(p, p.sprites.size(), 0, "nowhere").ok);
  // Nothing moved for any of them
  EXPECT_EQ(p.sprites[red].sequences[0].name, std::string_view{"red_idle"});
  EXPECT_EQ(p.animations[set].bindings[0].entry.frames, std::string_view{"red_idle"});

  // Its own name is not an error, and changes nothing
  std::size_t rebound = 99;
  EXPECT_TRUE(project::rename_sequence(p, red, 0, "red_idle", &rebound).ok);
  EXPECT_EQ(rebound, 0U);
  EXPECT_EQ(p.animations[set].bindings[0].entry.frames, std::string_view{"red_idle"});
}

TEST(Sprites, ASequenceIsFoundAcrossEverySheetAndADuplicateIsReported)
{
  Fixture f;
  project::Project p{f.project_arena};
  const std::size_t red = project::add_sprite_sheet(p, "red");
  const std::size_t blue = project::add_sprite_sheet(p, "blue");
  const level::FrameGroup group{.rect = {0, 0, 32, 32}};
  ASSERT_NE(level::set_sequence(p.sprites[red], "red_idle_down", &group, 1), level::kNoSequence);
  ASSERT_NE(level::set_sequence(p.sprites[blue], "blue_idle_down", &group, 1), level::kNoSequence);

  // A binding names a sequence, not a sheet, because gft keys one cache on the name for the whole
  // scene -- so the lookup has to search every sheet
  const project::SequenceRef found = project::find_sequence(p, "blue_idle_down");
  ASSERT_TRUE(found.found());
  EXPECT_EQ(found.sheet, blue);
  EXPECT_EQ(found.sequence, 0U);
  EXPECT_FALSE(project::find_sequence(p, "nothing").found());
  EXPECT_TRUE(project::duplicate_sequence(p).empty());

  // Two sheets defining one name is an assert in gft, so it is reported here instead
  ASSERT_NE(level::set_sequence(p.sprites[blue], "red_idle_down", &group, 1), level::kNoSequence);
  std::size_t second = project::kNoSpriteSheet;
  EXPECT_EQ(project::duplicate_sequence(p, &second), std::string_view{"red_idle_down"});
  EXPECT_EQ(second, blue);
}

TEST(Sprites, AnimationSetsAreFoundAddedAndInternedByName)
{
  Fixture f;
  project::Project p{f.project_arena};
  const std::size_t red = project::add_animation_set(p, "red");
  ASSERT_EQ(red, 0U);
  EXPECT_EQ(project::find_animation_set(p, "red"), red);
  EXPECT_EQ(project::add_animation_set(p, "red"), project::kNoAnimationSet);
  EXPECT_EQ(project::add_animation_set(p, ""), project::kNoAnimationSet);

  ASSERT_TRUE(level::set_binding(p.animations[red], "Move", "Down", level::AnimationEntry{.frames = "red_walk_down"}));
  p.animations[red].has_preview = true;
  EXPECT_EQ(project::intern_animation_set(p, "red"), red);
  EXPECT_TRUE(p.animations[red].bindings.empty());
  EXPECT_FALSE(p.animations[red].has_preview);

  project::remove_animation_set(p, red);
  EXPECT_TRUE(p.animations.empty());
}

TEST(Sprites, TheManifestNamesEachSheetsAndSetsOwnFile)
{
  const std::string root = temp_dir("lvl-sprite-manifest");
  const std::string manifest = root + "/project.json";
  {
    Fixture f;
    project::Project p{f.project_arena};
    project::create_default(p, "world", root);
    const std::size_t red = project::add_sprite_sheet(p, "red");
    ASSERT_NE(red, project::kNoSpriteSheet);
    p.sprites[red].atlas = "assets/atlases/red.png";
    const level::FrameGroup groups[] = {
      {.layout = level::FrameLayout::kGrid,
       .rect = {0, 64, 64, 64},
       .aabb = {28, 34, 8, 6},
       .rows = 1,
       .cols = 6,
       .speeds_first = 0,
       .speeds_count = 6},
      {.rect = {0, 0, 64, 64}, .aabb = {28, 34, 8, 6}, .speed = 1.5F, .has_speed = true}};
    const float speeds[] = {0.0F, 0.0F, 0.5F, 0.1F, 0.0F, 0.0F};
    ASSERT_NE(level::set_sequence(p.sprites[red], "red_walk_down", groups, 2, speeds, 6), level::kNoSequence);

    const std::size_t set = project::add_animation_set(p, "red");
    ASSERT_NE(set, project::kNoAnimationSet);
    ASSERT_TRUE(
      level::set_binding(p.animations[set], "Move", "Down", level::AnimationEntry{.frames = "red_walk_down"}));
    ASSERT_TRUE(level::set_binding(
      p.animations[set], "Idle", "Up", level::AnimationEntry{.frames = "red_walk_down", .frame_multiplier = 4}));
    ASSERT_TRUE(project::save_project(manifest.c_str(), p, f.ctx).ok);
  }
  // Each part got its own file in the folder its kind belongs in, named after the part
  EXPECT_TRUE(exists(root + "/sprites/red.sprite.json"));
  EXPECT_TRUE(exists(root + "/animation/red.animation.json"));
  {
    Fixture f;
    project::Project p{f.project_arena};
    ASSERT_TRUE(project::load_project(manifest.c_str(), p, f.ctx).ok);
    ASSERT_EQ(p.sprites.size(), 1U);
    const level::SpriteSheet& sheet = p.sprites[0];
    // The sheet's name is its file's, since gft's format carries none
    EXPECT_EQ(sheet.name, std::string_view{"red"});
    EXPECT_EQ(sheet.atlas, std::string_view{"assets/atlases/red.png"});
    ASSERT_EQ(sheet.sequences.size(), 1U);
    EXPECT_EQ(sheet.sequences[0].name, std::string_view{"red_walk_down"});
    ASSERT_EQ(sheet.groups.size(), 2U);
    EXPECT_EQ(sheet.groups[0].layout, level::FrameLayout::kGrid);
    EXPECT_EQ(sheet.groups[0].cols, 6);
    EXPECT_EQ(sheet.groups[0].aabb, (level::PixelRect{28, 34, 8, 6}));
    ASSERT_EQ(sheet.groups[0].speeds_count, 6U);
    EXPECT_FLOAT_EQ(sheet.speeds[sheet.groups[0].speeds_first + 2], 0.5F);
    EXPECT_EQ(sheet.groups[1].layout, level::FrameLayout::kSingle);
    EXPECT_TRUE(sheet.groups[1].has_speed);
    EXPECT_FLOAT_EQ(sheet.groups[1].speed, 1.5F);
    // A grid of six and a single is seven frames in all
    EXPECT_EQ(level::frame_count(sheet, sheet.sequences[0]), 7U);

    ASSERT_EQ(p.animations.size(), 1U);
    const level::AnimationSet& set = p.animations[0];
    EXPECT_EQ(set.kind, level::AnimationKind::kObject);
    ASSERT_EQ(set.bindings.size(), 2U);
    const std::size_t idle = level::find_binding(set, "Idle", "Up");
    ASSERT_NE(idle, level::kNoBinding);
    EXPECT_EQ(set.bindings[idle].entry.frame_multiplier, 4U);
    EXPECT_NE(level::find_binding(set, "Move", "Down"), level::kNoBinding);
    EXPECT_EQ(level::find_binding(set, "Move", "Up"), level::kNoBinding);
    EXPECT_EQ(p.sprite_files[0], std::string_view{"sprites/red.sprite.json"});
    EXPECT_EQ(p.animation_files[0], std::string_view{"animation/red.animation.json"});
  }
}

TEST(Sprites, TwoFilesHoldingASheetOfOneNameRefuseTheProject)
{
  const std::string root = temp_dir("lvl-sprite-clash");
  // Both files are named "red", so both land in one sheet and the manifest's list no longer says
  // where each sheet lives -- the same refusal two rule files of one name get
  write_text_file(root + "/sprites/red.sprite.json", R"({"atlas":"a.png","sequences":{"a":[{"rect":{"w":1,"h":1}}]}})");
  write_text_file(
    root + "/sprites/other/red.sprite.json", R"({"atlas":"b.png","sequences":{"b":[{"rect":{"w":1,"h":1}}]}})");
  write_text_file(root + "/project.json", R"({
    "format": "lvl-project", "version": 100, "name": "world",
    "semantics": [], "materials": [], "seasons": [{"name": "default"}],
    "tilesets": [], "rules": [],
    "sprites": ["sprites/red.sprite.json", "sprites/other/red.sprite.json"],
    "levels": []
  })");
  Fixture f;
  project::Project p{f.project_arena};
  const Status status = project::load_project((root + "/project.json").c_str(), p, f.ctx);
  EXPECT_FALSE(status.ok);
  EXPECT_NE(std::string_view{status.message.c_str()}.find("same name"), std::string_view::npos)
    << status.message.c_str();
}

// -------------------------------------------------------------------------------------------------
// Material sounds
// -------------------------------------------------------------------------------------------------

namespace
{

/// Loads a project whose one material has <code>audio</code> for its "audio"
Status load_with_audio(const char* folder, const std::string& audio, project::Project& p, Fixture& f)
{
  const std::string root = temp_dir(folder);
  write_text_file(
    root + "/project.json",
    R"({"format": "lvl-project", "version": 100, "name": "world", "semantics": [],
        "materials": [{"name": "dirt", "audio": )" +
      audio + R"(}], "seasons": [{"name": "default"}], "tilesets": [], "rules": [], "levels": []})");
  return project::load_project((root + "/project.json").c_str(), p, f.ctx);
}

}  // namespace

TEST(MaterialSounds, WhatIsLeftOutIsTheDefaultForTheEvent)
{
  Fixture f;
  project::Project p{f.project_arena};
  const Status status = load_with_audio(
    "lvl-material-sounds", R"({"Walking": {"sound": "a.ogg"}, "CollisionHard": {"sound": "b.ogg", "pitch": 2}})", p, f);
  ASSERT_TRUE(status.ok) << status.message.c_str();
  ASSERT_EQ(p.materials.size(), 2UL);
  // Footsteps go on for as long as the walking does, and a knock is heard once
  const level::MaterialSound& walking = level::sound_of(p.materials[1], level::MaterialEvent::kWalking);
  EXPECT_EQ(walking.sound, std::string_view{"a.ogg"});
  EXPECT_FLOAT_EQ(walking.volume, level::kMaxSoundVolume);
  EXPECT_TRUE(walking.loop);
  const level::MaterialSound& hit = level::sound_of(p.materials[1], level::MaterialEvent::kCollisionHard);
  EXPECT_FLOAT_EQ(hit.pitch, 2.0F);
  EXPECT_FALSE(hit.loop);

  // Another file keeps how the sound was set, and no file starts it afresh
  level::set_material_sound(p.materials[1], level::MaterialEvent::kCollisionHard, "c.ogg");
  EXPECT_FLOAT_EQ(hit.pitch, 2.0F);
  level::set_material_sound(p.materials[1], level::MaterialEvent::kCollisionHard, "");
  EXPECT_TRUE(hit.sound.empty());
  EXPECT_FLOAT_EQ(hit.pitch, 1.0F);
}

TEST(MaterialSounds, EveryOneThatTheGameHasIsReadByTheGamesNameForIt)
{
  // gft's EventAudioType, in its own order: what is in its materials.json is what can be in a project
  std::string audio = "{";
  constexpr std::array kGameEvents = {
    "CollisionHard",
    "CollisionSoft",
    "StoppingHard",
    "OpenPortal",
    "ClosePortal",
    "Running",
    "Walking",
    "EquipAmmo",
    "LoadingRangedWeapon1",
    "RangedWeapon1ProjectileHit",
    "PlayerStaminaDepleted",
    "MeleeWeapon1Prepare",
    "MeleeWeapon1Swing1",
    "MeleeWeapon1Swing2"};
  static_assert(kGameEvents.size() == level::kMaterialEventCount);
  for (const char* event : kGameEvents)
  {
    audio += std::string{audio.size() > 1 ? "," : ""} + '"' + event + R"(": {"sound": ")" + event + R"(.ogg"})";
  }
  Fixture f;
  project::Project p{f.project_arena};
  const Status status = load_with_audio("lvl-material-sounds-all", audio + '}', p, f);
  ASSERT_TRUE(status.ok) << status.message.c_str();
  for (std::size_t i = 0; i < level::kMaterialEventCount; ++i)
  {
    const auto event = static_cast<level::MaterialEvent>(i);
    const level::MaterialSound& sound = level::sound_of(p.materials[1], event);
    EXPECT_EQ(sound.sound, std::string_view{std::string{enum_name(event)} + ".ogg"});
    EXPECT_EQ(sound.loop, event == level::MaterialEvent::kWalking or event == level::MaterialEvent::kRunning);
  }
}

TEST(MaterialSounds, WhatTheGameCouldNotPlayIsRefused)
{
  for (const char* audio :
       {R"([])",
        R"({"Swimming": {"sound": "a.ogg"}})",
        R"({"Walking": "a.ogg"})",
        R"({"Walking": {"volume": 10}})",
        R"({"Walking": {"sound": "a.ogg", "volume": 101}})",
        R"({"Walking": {"sound": "a.ogg", "volume": -1}})",
        R"({"Walking": {"sound": "a.ogg", "pitch": 0}})",
        R"({"Walking": {"sound": "a.ogg", "loop": 1}})"})
  {
    Fixture f;
    project::Project p{f.project_arena};
    EXPECT_FALSE(load_with_audio("lvl-material-sounds-bad", audio, p, f).ok) << audio;
  }
}

// -------------------------------------------------------------------------------------------------
// Weather
// -------------------------------------------------------------------------------------------------

TEST(Weather, EffectsAndPatternsAreFoundAndAddedByName)
{
  Fixture f;
  project::Project p{f.project_arena};
  project::create_default(p, "world", "");

  EXPECT_EQ(project::find_weather_effect(p, "rain"), level::kNoWeatherEffect);
  const std::size_t rain = project::add_weather_effect(p, "rain");
  ASSERT_NE(rain, level::kNoWeatherEffect);
  EXPECT_EQ(project::find_weather_effect(p, "rain"), rain);
  // A second of that name is refused rather than added beside it
  EXPECT_EQ(project::add_weather_effect(p, "rain"), level::kNoWeatherEffect);
  EXPECT_EQ(project::add_weather_effect(p, ""), level::kNoWeatherEffect);

  const std::size_t storm = project::add_weather_pattern(p, "storm");
  ASSERT_NE(storm, level::kNoWeatherPattern);
  EXPECT_EQ(project::find_weather_pattern(p, "storm"), storm);
  EXPECT_EQ(project::add_weather_pattern(p, "storm"), level::kNoWeatherPattern);
}

TEST(Weather, TiersSpanOnePackedTableAcrossSeveralPatterns)
{
  Fixture f;
  project::Project p{f.project_arena};
  project::create_default(p, "world", "");

  const std::size_t a = project::add_weather_pattern(p, "coast");
  const std::size_t b = project::add_weather_pattern(p, "inland");
  ASSERT_NE(a, level::kNoWeatherPattern);
  ASSERT_NE(b, level::kNoWeatherPattern);
  // Deliberately out of order: the tiers of a pattern are kept sorted by level, so "the heaviest
  // the shed reaches" never has to search
  ASSERT_TRUE(project::add_weather_tier(p, a, {.level = 20, .overlay = "heavy_rain"}));
  ASSERT_TRUE(project::add_weather_tier(p, a, {.level = 3, .overlay = "light_rain"}));
  ASSERT_TRUE(project::add_weather_tier(p, b, {.level = 5, .overlay = "mist"}));

  EXPECT_EQ(p.weather_tiers.size(), 3U);
  EXPECT_EQ(p.weather_patterns[a].first, 0U);
  EXPECT_EQ(p.weather_patterns[a].count, 2U);
  EXPECT_EQ(p.weather_patterns[b].first, 2U);
  EXPECT_EQ(p.weather_patterns[b].count, 1U);
  EXPECT_EQ(p.weather_tiers[0].level, 3);
  EXPECT_EQ(p.weather_tiers[1].level, 20);
  // Adding to the FIRST pattern moves the second's span along, which is the whole of the flat table
  ASSERT_TRUE(project::add_weather_tier(p, a, {.level = 40, .overlay = "downpour"}));
  EXPECT_EQ(p.weather_patterns[b].first, 3U);
  EXPECT_EQ(p.weather_tiers[3].overlay, std::string_view{"mist"});
  EXPECT_EQ(level::validate_patterns(p.weather_patterns, p.weather_tiers), 0U);

  // Removing one takes its tiers and compacts the table the other spans
  project::remove_weather_pattern(p, a);
  EXPECT_EQ(p.weather_patterns.size(), 1U);
  EXPECT_EQ(p.weather_tiers.size(), 1U);
  EXPECT_EQ(p.weather_patterns[0].first, 0U);
  EXPECT_EQ(p.weather_tiers[0].overlay, std::string_view{"mist"});
  EXPECT_EQ(level::validate_patterns(p.weather_patterns, p.weather_tiers), 0U);
}

TEST(Weather, TheHeaviestTierTheShedReachesDrawsAndASeasonBeatsAllYear)
{
  Fixture f;
  project::Project p{f.project_arena};
  project::create_default(p, "world", "");
  const std::size_t at = project::add_weather_pattern(p, "temperate");
  ASSERT_NE(at, level::kNoWeatherPattern);
  // Rain all year, snow in winter at the same thresholds
  ASSERT_TRUE(project::add_weather_tier(p, at, {.level = 3, .overlay = "light_rain"}));
  ASSERT_TRUE(project::add_weather_tier(p, at, {.level = 20, .overlay = "heavy_rain"}));
  ASSERT_TRUE(project::add_weather_tier(p, at, {.season = "winter", .level = 3, .overlay = "light_snow"}));

  const auto overlay_at = [&](std::string_view season, std::int32_t shed) -> std::string_view {
    const std::size_t t = level::tier_at(p.weather_patterns, p.weather_tiers, at, season, shed);
    return (t == level::kNoWeatherTier) ? std::string_view{"(none)"} : p.weather_tiers[t].overlay.view();
  };

  // Below the lightest threshold nothing draws at all -- dry weather is the ordinary case
  EXPECT_EQ(overlay_at("spring", 0), std::string_view{"(none)"});
  EXPECT_EQ(overlay_at("spring", 2), std::string_view{"(none)"});
  EXPECT_EQ(overlay_at("spring", 3), std::string_view{"light_rain"});
  EXPECT_EQ(overlay_at("spring", 19), std::string_view{"light_rain"});
  EXPECT_EQ(overlay_at("spring", 20), std::string_view{"heavy_rain"});
  EXPECT_EQ(overlay_at("spring", 999), std::string_view{"heavy_rain"});
  // In winter the tier that names the season wins at the level they share...
  EXPECT_EQ(overlay_at("winter", 3), std::string_view{"light_snow"});
  // ...but the all-year tier still answers above it, so naming one season does not switch the rest off
  EXPECT_EQ(overlay_at("winter", 20), std::string_view{"heavy_rain"});
}

TEST(Weather, ARegionResolvesItsPatternSeasonBySeason)
{
  Fixture f;
  project::Project p{f.project_arena};
  project::create_default(p, "world", "");
  const std::size_t temperate = project::add_weather_pattern(p, "temperate");
  const std::size_t arctic = project::add_weather_pattern(p, "arctic");
  ASSERT_NE(temperate, level::kNoWeatherPattern);
  ASSERT_NE(arctic, level::kNoWeatherPattern);

  // The fixture's scratch arena is not otherwise used here, so the document lives in it
  level::Level lv{f.scratch};
  level::create_default(lv, level::Settings{.extents = {8, 8}});
  const level::Entity region =
    level::create_region(lv.registry, "outer", {0, 0}, {8, 8}, level::Region{.weather = "temperate"});
  level::create_region_weather(lv.registry, region, "winter", "arctic");

  // The season's own row resolves to its pattern, and every other season to the region's own: two
  // patterns the project already holds, rather than a third carrying both their tiers
  EXPECT_EQ(project::weather_of(p, lv.registry, region, "winter"), arctic);
  EXPECT_EQ(project::weather_of(p, lv.registry, region, "summer"), temperate);
  // The field-only overload is still the region's own, whatever season it is
  EXPECT_EQ(project::weather_of(p, lv.registry.get<level::Region>(region)), temperate);

  // A row naming a pattern the project does not hold resolves to nothing rather than to the
  // region's own -- the season was given its own weather, and that weather has gone
  level::create_region_weather(lv.registry, region, "autumn", "monsoon");
  EXPECT_EQ(project::weather_of(p, lv.registry, region, "autumn"), level::kNoWeatherPattern);
}

TEST(Weather, PatternsThatDoNotPackTheTableAreAllDropped)
{
  Fixture f;
  project::Project p{f.project_arena};
  project::create_default(p, "world", "");
  const std::size_t at = project::add_weather_pattern(p, "storm");
  ASSERT_TRUE(project::add_weather_tier(p, at, {.level = 1, .overlay = "rain"}));
  // A pattern reading another's tiers is worse than a project with no weather, so all of them go
  p.weather_patterns[0].first = 7;
  EXPECT_EQ(level::validate_patterns(p.weather_patterns, p.weather_tiers), 1U);
  EXPECT_TRUE(p.weather_patterns.empty());
  EXPECT_TRUE(p.weather_tiers.empty());
}

TEST(Weather, TheManifestCarriesTheEffectsAndThePatternsTiers)
{
  const std::string root = temp_dir("lvl-weather-manifest");
  const std::string manifest = root + "/project.json";
  {
    Fixture f;
    project::Project p{f.project_arena};
    project::create_default(p, "world", root);
    const std::size_t rain = project::add_weather_effect(p, "heavy_rain");
    ASSERT_NE(rain, level::kNoWeatherEffect);
    p.weather_effects[rain].sequence = "heavy_rain";
    p.weather_effects[rain].repeat = level::WeatherRepeat::kBoth;
    p.weather_effects[rain].drift_y = 420.0F;
    p.weather_effects[rain].opacity = 0.75F;
    p.weather_effects[rain].fps = 10.0F;
    p.weather_effects[rain].sound = "assets/audio/rain_heavy.ogg";
    p.weather_effects[rain].sound_level = 0.5F;
    // An underlay, which is what gft has never managed to draw: its four underlay names name nothing
    const std::size_t splash = project::add_weather_effect(p, "rain_impact");
    ASSERT_NE(splash, level::kNoWeatherEffect);
    p.weather_effects[splash].sequence = "rain_impact";
    p.weather_effects[splash].layer = level::WeatherLayer::kUnderlay;

    const std::size_t at = project::add_weather_pattern(p, "forest");
    ASSERT_NE(at, level::kNoWeatherPattern);
    ASSERT_TRUE(project::add_weather_tier(
      p,
      at,
      {.level = 20,
       .overlay = "heavy_rain",
       .underlay = "rain_impact",
       .statuses = {.cold = 0, .wet = 30, .slowed = 10}}));
    ASSERT_TRUE(project::add_weather_tier(p, at, {.season = "winter", .level = 3, .overlay = "light_snow"}));
    ASSERT_TRUE(project::save_project(manifest.c_str(), p, f.ctx).ok);
  }
  {
    Fixture f;
    project::Project p{f.project_arena};
    ASSERT_TRUE(project::load_project(manifest.c_str(), p, f.ctx).ok);
    ASSERT_EQ(p.weather_effects.size(), 2U);
    const std::size_t rain = project::find_weather_effect(p, "heavy_rain");
    ASSERT_NE(rain, level::kNoWeatherEffect);
    EXPECT_EQ(p.weather_effects[rain].sequence, std::string_view{"heavy_rain"});
    EXPECT_EQ(p.weather_effects[rain].layer, level::WeatherLayer::kOverlay);
    EXPECT_EQ(p.weather_effects[rain].repeat, level::WeatherRepeat::kBoth);
    EXPECT_FLOAT_EQ(p.weather_effects[rain].drift_y, 420.0F);
    EXPECT_FLOAT_EQ(p.weather_effects[rain].opacity, 0.75F);
    EXPECT_FLOAT_EQ(p.weather_effects[rain].fps, 10.0F);
    EXPECT_EQ(p.weather_effects[rain].sound, std::string_view{"assets/audio/rain_heavy.ogg"});
    EXPECT_FLOAT_EQ(p.weather_effects[rain].sound_level, 0.5F);
    const std::size_t splash = project::find_weather_effect(p, "rain_impact");
    ASSERT_NE(splash, level::kNoWeatherEffect);
    EXPECT_EQ(p.weather_effects[splash].layer, level::WeatherLayer::kUnderlay);
    EXPECT_TRUE(p.weather_effects[splash].sound.empty());

    ASSERT_EQ(p.weather_patterns.size(), 1U);
    ASSERT_EQ(p.weather_tiers.size(), 2U);
    EXPECT_EQ(level::validate_patterns(p.weather_patterns, p.weather_tiers), 0U);
    // Sorted by level, so the winter drizzle comes first
    EXPECT_EQ(p.weather_tiers[0].level, 3);
    EXPECT_EQ(p.weather_tiers[0].season, std::string_view{"winter"});
    EXPECT_EQ(p.weather_tiers[1].level, 20);
    EXPECT_EQ(p.weather_tiers[1].underlay, std::string_view{"rain_impact"});
    EXPECT_EQ(p.weather_tiers[1].statuses.wet, 30);
    EXPECT_EQ(p.weather_tiers[1].statuses.slowed, 10);
    EXPECT_EQ(p.weather_tiers[1].statuses.cold, 0);
    // The all-year tier carries no season, which is how "every season" is said once
    EXPECT_TRUE(p.weather_tiers[1].season.empty());
  }
}

TEST(Weather, ASoundThatTheGameCouldNotPlayIsRefused)
{
  const std::string root = temp_dir("lvl-weather-sound");
  const auto load_with = [&root](const std::string& track, project::Project& p, Fixture& f) {
    write_text_file(
      root + "/project.json",
      R"({"format": "lvl-project", "version": 100, "name": "world", "semantics": [], "materials": [],
          "seasons": [{"name": "default"}], "tilesets": [], "rules": [], "levels": [],
          "weather_effects": [{"name": "rain", "sound_track": )" +
        track + "}]}");
    return project::load_project((root + "/project.json").c_str(), p, f.ctx);
  };
  for (const char* track : {R"("a.ogg")", R"({"level": 0.5})", R"({"track": "a.ogg", "level": 1.5})"})
  {
    Fixture f;
    project::Project p{f.project_arena};
    EXPECT_FALSE(load_with(track, p, f).ok) << track;
  }
  Fixture f;
  project::Project p{f.project_arena};
  const Status status = load_with(R"({"track": "a.ogg"})", p, f);
  ASSERT_TRUE(status.ok) << status.message.c_str();
  EXPECT_EQ(p.weather_effects[0].sound, std::string_view{"a.ogg"});
  EXPECT_FLOAT_EQ(p.weather_effects[0].sound_level, 1.0F);
}

TEST(Weather, WhatIsSnowIsKeptAndAnOlderProjectGoesByTheName)
{
  const std::string root = temp_dir("lvl-weather-snow");
  const std::string manifest = root + "/project.json";
  {
    Fixture f;
    project::Project p{f.project_arena};
    project::create_default(p, "world", root);
    // A new one starts as what it is called, and is what it is told to be from there
    const std::size_t rain = project::add_weather_effect(p, "rain");
    const std::size_t flurry = project::add_weather_effect(p, "Light_Snow");
    const std::size_t sleet = project::add_weather_effect(p, "snowless");
    EXPECT_FALSE(p.weather_effects[rain].snow);
    EXPECT_TRUE(p.weather_effects[flurry].snow);
    p.weather_effects[sleet].snow = false;
    p.seasons[0].snow_below = -1.0F;
    p.seasons[0].thaw_above = 7.0F;
    ASSERT_TRUE(project::save_project(manifest.c_str(), p, f.ctx).ok);
  }
  std::ifstream in{manifest};
  std::string text{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
  const auto load_with = [&](bool rain, bool flurry, bool sleet) {
    Fixture f;
    project::Project p{f.project_arena};
    ASSERT_TRUE(project::load_project(manifest.c_str(), p, f.ctx).ok);
    ASSERT_EQ(p.weather_effects.size(), 3UL);
    EXPECT_EQ(p.weather_effects[0].snow, rain);
    EXPECT_EQ(p.weather_effects[1].snow, flurry);
    EXPECT_EQ(p.weather_effects[2].snow, sleet);
    EXPECT_FLOAT_EQ(p.seasons[0].snow_below, -1.0F);
    EXPECT_FLOAT_EQ(p.seasons[0].thaw_above, 7.0F);
  };
  load_with(false, true, false);

  // Written before it could be said
  const std::string now = "\"version\": " + std::to_string(kVersion);
  const auto at = text.find(now);
  ASSERT_NE(at, std::string::npos);
  text.replace(at, now.size(), "\"version\": 2400");
  write_text_file(manifest, text);
  load_with(false, true, true);
}

TEST(Weather, AManifestWithNoWeatherReadsBackWithNone)
{
  const std::string root = temp_dir("lvl-weather-absent");
  const std::string manifest = root + "/project.json";
  {
    Fixture f;
    project::Project p{f.project_arena};
    project::create_default(p, "world", root);
    ASSERT_TRUE(project::save_project(manifest.c_str(), p, f.ctx).ok);
  }
  // A project whose world never rains gains neither key, so one written before 0.12 reads unchanged
  std::ifstream in{manifest};
  const std::string text{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
  EXPECT_EQ(text.find("weather_effects"), std::string::npos);
  EXPECT_EQ(text.find("weather_patterns"), std::string::npos);
  {
    Fixture f;
    project::Project p{f.project_arena};
    ASSERT_TRUE(project::load_project(manifest.c_str(), p, f.ctx).ok);
    EXPECT_TRUE(p.weather_effects.empty());
    EXPECT_TRUE(p.weather_patterns.empty());
    EXPECT_TRUE(p.weather_tiers.empty());
  }
}
