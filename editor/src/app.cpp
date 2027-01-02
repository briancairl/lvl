/**
 * @copyright 2026-present Brian Cairl
 *
 * @file app.cpp
 *
 * Editor lifecycle, main menu, shortcuts, background-job handling and dialogs.
 */

// C++ Standard Library
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <new>
#include <utility>

// Dear ImGui
#include <imgui.h>
#include <imgui_internal.h>

// LVL
#include "behaviors.hpp"
#include "dialogues.hpp"
#include "internal.hpp"
#include "lvl/audio/song_edit.hpp"
#include "lvl/audio/song_io.hpp"
#include "lvl/core/file.hpp"
#include "lvl/core/json.hpp"
#include "lvl/core/logging.hpp"
#include "lvl/core/random.hpp"
#include "lvl/core/visitor.hpp"
#include "lvl/editor/app.hpp"
#include "lvl/editor/config.hpp"
#include "lvl/editor/web.hpp"
#include "lvl/level/accumulation.hpp"
#include "lvl/level/io.hpp"
#include "lvl/procgen/autotile.hpp"
#include "lvl/procgen/wfc.hpp"
#include "lvl/project/game_objects.hpp"
#include "lvl/project/io.hpp"
#include "lvl/project/paths.hpp"
#include "songs.hpp"
#include "sprite_paint.hpp"

namespace lvl::editor
{
namespace
{

constexpr ImVec4 kErrorColor{1.0F, 0.45F, 0.4F, 1.0F};
/// The browser has no processes to run git in, so the window is not offered there
constexpr bool vcs_ui = !web::kAvailable;

/// Fractions of the total memory given to each arena
void reserve_memory(App& app)
{
  Memory& m = app.memory;
  memory::create(m.root, app.config.total, "editor");
  // What there is to hear, most of it for a soundfont (see create_sound). The rest are parts of what is left.
  memory::push(m.root, m.sound, app.config.total / 5, "sound");
  const std::size_t total = app.config.total - app.config.total / 5;
  memory::push(m.root, m.documents[0], total / 100 * 15, "document-a");
  memory::push(m.root, m.documents[1], total / 100 * 15, "document-b");
  // The catalogs, seasons, tilesets and rule sets the levels share (paired like the documents)
  memory::push(m.root, m.projects[0], total / 100 * 4, "project-a");
  memory::push(m.root, m.projects[1], total / 100 * 4, "project-b");
  memory::push(m.root, m.assets[0], total / 100 * 7, "assets-a");
  memory::push(m.root, m.assets[1], total / 100 * 7, "assets-b");
  memory::push(m.root, m.undo, total / 100 * 8, "undo");
  memory::push(m.root, m.frame, total / 100 * 3, "frame");
  memory::push(m.root, m.json, total / 100 * 2, "json");
  memory::push(m.root, m.split, total / 100 * 1, "split");
  memory::push(m.root, m.sprite_mask, total / 100 * 1, "sprite-mask");
  memory::push(m.root, m.sprite_split, total / 100 * 1, "sprite-split");
  // Sprite atlases, decoded on demand while a sprite window is open (see kResidentSpriteAtlases)
  memory::push(m.root, m.sprites, total / 100 * 5, "sprites");
  // The version history the Version control window shows: names and short lines of text
  memory::push(m.root, m.vcs, total / 1000 * 4, "vcs");
  // A dialogue and another beside it take most of this where there is little memory, and the rest is undoing
  memory::push(m.root, m.dialogue, total / 100 * 1, "dialogue");
  // The same for a behavior, of which a step takes less
  memory::push(m.root, m.behavior, total / 100 * 1, "behavior");
  // What a soundfont has is some megabytes at most, and one instrument of it a few more
  memory::push(m.root, m.font_tool, total / 100 * 2, "font-tool");
  memory::push(m.root, m.jobs, "jobs");
  LVL_LOG_INFO() << "Reserved " << memory::Bytes{app.config.total} << " for the editor";
}

/// Uploads freshly decoded atlases (now in asset arena <code>index</code>) and computes tile colors
void apply_atlases(App& app, AtlasImages& atlases, std::size_t index)
{
  app.assets.current = index;
  memory::Arena& arena = app.memory.assets[index];
  for (std::size_t i = 0; i < kMaxTileSets; ++i)
  {
    const bool present = i < atlases.count and i < app.project->tilesets.size();
    app.assets.images[i] = present ? atlases.images[i] : image::Image{};
    app.assets.status[i] = present ? atlases.status[i] : Status::okay();
    app.assets.tile_colors[i] = memory::make_vector<image::Rgba>(arena);
    if (present and !atlases.images[i].empty())
    {
      upload(app.assets.textures[i], atlases.images[i]);
      app.assets.snow_ready[i] = false;
      app.assets.standing_snow_key[i] = 0;
      level::TileSet& ts = app.project->tilesets[i];
      // The atlas defines the slicing grid
      if (ts.image_width != atlases.images[i].width or ts.image_height != atlases.images[i].height)
      {
        ts.image_width = atlases.images[i].width;
        ts.image_height = atlases.images[i].height;
        level::reslice(ts);
      }
      render::average_tile_colors(ts, atlases.images[i], app.assets.tile_colors[i]);
    }
    else
    {
      release(app.assets.textures[i]);
      release(app.assets.snow[i]);
      app.assets.snow_ready[i] = false;
      release(app.assets.standing_snow[i]);
      app.assets.standing_snow_key[i] = 0;
    }
  }
  invalidate_view(app);
}

void update_title(App& app)
{
  // The project, the level, and the open song, dialogue and behavior are saved separately, so the star means "one of
  // them has changes"
  const bool dirty = app.modified or app.project_modified or documents_modified(app);
  if (app.project_path.empty())
  {
    set_title(format<600>("lvl - %s%s", app.path.empty() ? "untitled" : app.path.c_str(), dirty ? " *" : ""));
    return;
  }
  set_title(format<600>(
    "lvl - %s/%s%s",
    app.project->name.c_str(),
    app.level->settings.name.empty() ? "untitled" : app.level->settings.name.c_str(),
    dirty ? " *" : ""));
}

/**
 * @brief Makes the open level a member of its project, and refreshes what the index says about it
 *
 * Called whenever a level is saved or loaded, because the index is what lets a portal in another
 * level name this one and have its portals offered without this level being loaded. A member is
 * found by name first, since that is how levels address each other; a level saved under a new name
 * keeps the file it had and takes the new name, rather than becoming a second member.
 *
 * <code>index_changed</code>, when given, says whether the index now holds anything different. The
 * index lives only in the manifest, so a save that changes it is a save the manifest has to be
 * rewritten after -- otherwise the association between the level and the project is never recorded.
 */
Status
add_member(App& app, std::string_view name, std::string_view file, level::Level& lv, bool* index_changed = nullptr)
{
  project::Project& pr = *app.project;
  Path relative;
  if (!project::relativize(pr.root.view(), file, relative).ok)
  {
    relative.assign(file);
  }

  bool changed = false;
  std::size_t index = project::find_level(pr, name);
  if (index == project::kNoLevel)
  {
    if (const std::size_t by_file = project::find_level_by_file(pr, relative.view()); by_file != project::kNoLevel)
    {
      index = by_file;
      project::rename_level(pr, index, name);
      changed = true;
    }
  }
  if (index == project::kNoLevel)
  {
    index = project::add_level(pr, name, relative.view());
    if (index == project::kNoLevel)
    {
      return Status::error(
        "'%.*s' cannot be added: the project is full, or another level of that name is already a "
        "member",
        static_cast<int>(name.size()),
        name.data());
    }
    changed = true;
  }
  changed = changed or pr.levels[index].file != relative or pr.levels[index].missing;
  pr.levels[index].file = relative;
  pr.levels[index].missing = false;

  memory::Scope scope{app.memory.frame};
  auto portals = memory::make_vector<Name>(app.memory.frame);
  auto markers = memory::make_vector<Name>(app.memory.frame);
  for (auto [e, label, portal] : lv.registry.view<level::Label, level::Portal>().each())
  {
    portals.push_back(label.name);
  }
  for (auto [e, label, marker] : lv.registry.view<level::Label, level::Marker>().each())
  {
    markers.push_back(label.name);
  }

  // Whether the index now says anything different, compared before set_level_objects rebuilds the
  // name table. This runs on every load as well as every save, and loading a member re-reads what
  // the manifest already said: a project must not report unsaved changes for being opened.
  const project::LevelEntry& entry = pr.levels[index];
  const auto same_names = [](const Name* was, std::size_t was_count, const memory::Vector<Name>& now) {
    return was_count == now.size() and std::equal(now.begin(), now.end(), was);
  };
  changed = changed or entry.extents != lv.settings.extents or
    !same_names(project::portals_of(pr, entry), entry.portal_count, portals) or
    !same_names(project::markers_of(pr, entry), entry.marker_count, markers);

  const Status s = project::set_level_objects(
    pr,
    index,
    project::LevelObjects{
      .extents = lv.settings.extents,
      .portals = portals.data(),
      .portal_count = portals.size(),
      .markers = markers.data(),
      .marker_count = markers.size()},
    app.memory.frame);
  app.project_modified = app.project_modified or (s.ok and changed);
  if (index_changed != nullptr)
  {
    *index_changed = s.ok and changed;
  }
  return s;
}

/// Records the open level as a member, and refreshes what the index says about it
void refresh_level_entry(App& app, std::string_view file, bool* index_changed = nullptr)
{
  const Status s = add_member(app, app.level->settings.name.view(), file, *app.level, index_changed);
  if (!s.ok)
  {
    report(app, s);
  }
  // Every type the level's markers carry is one the project uses, whether or not the list already
  // said so. Harvesting on load is what fills the list in for a project built before it existed,
  // or by hand, or by another tool -- the list is a record of what is used, so it must not depend
  // on the types having been added through the editor's own combo.
  for (auto [e, marker] : app.level->registry.view<const level::Marker>().each())
  {
    if (
      !marker.type.empty() and
      project::find_marker_type(*app.project, marker.type.view()) == app.project->marker_types.size())
    {
      project::add_marker_type(*app.project, marker.type.view());
      app.project_modified = true;
    }
  }
}

/// Records where a member's sectored export is, or with an empty path that it has none; true if that is news
bool record_sectors(App& app, std::string_view name, const Path& sectors)
{
  project::Project& pr = *app.project;
  const std::size_t index = project::find_level(pr, name);
  if (index == project::kNoLevel or pr.levels[index].sectors == sectors)
  {
    return false;
  }
  pr.levels[index].sectors = sectors;
  app.project_modified = true;
  return true;
}

/// Makes <code>name</code> one no member of <code>project</code> already has ("untitled" -> "untitled-2")
void unique_level_name(const project::Project& project, Name& name)
{
  if (name.empty())
  {
    name.assign("untitled");
  }
  const Name base = name;
  for (int n = 2; project::find_level(project, name.view()) != project::kNoLevel and n < 1000; ++n)
  {
    name.assign(format<Name::capacity() + 1>("%s-%d", base.c_str(), n));
  }
}

/**
 * @brief Where a new member level named <code>name</code> is written, relative to the project root
 *
 * <code>levels/&lt;name&gt;.json</code>, or <code>-2</code>, <code>-3</code>... after it when a file of
 * that name is already there: the file might belong to a level the index does not list, and creating
 * a level must never overwrite one.
 */
Status new_member_file(const project::Project& project, std::string_view name, Path& out)
{
  for (int n = 1; n < 1000; ++n)
  {
    // Copied out, since format's buffer is shared by every later call of that size
    const FixedString<Name::capacity() + 8> stem{
      (n == 1)
        ? std::string_view{name}
        : std::string_view{format<Name::capacity() + 8>("%.*s-%d", static_cast<int>(name.size()), name.data(), n)}};
    LVL_RETURN_IF_ERROR(project::project_file(project::Folder::kLevels, stem.view(), ".json", out));
    Path absolute;
    LVL_RETURN_IF_ERROR(project::resolve(project.root.view(), out.view(), absolute));
    if (!file::exists(absolute.c_str()) and project::find_level_by_file(project, out.view()) == project::kNoLevel)
    {
      return Status::okay();
    }
  }
  return Status::error("no free file name for '%.*s' in levels/", static_cast<int>(name.size()), name.data());
}

/**
 * @brief Replaces the open level with a new, empty member of the open project
 *
 * The project is what the level draws on, so it stays exactly as it is -- tilesets, atlases,
 * catalogs, rule sets and the other members -- and the new level carries on with the rule set the
 * last one used. It is saved into levels/ at once: saving into the tree is what makes a level a
 * member, and finish_job then rewrites the manifest because the index has grown.
 */
void new_member_level(App& app, const level::Settings& settings)
{
  Path relative;
  Path absolute;
  if (Status s = new_member_file(*app.project, settings.name.view(), relative); !s.ok)
  {
    report(app, s);
    return;
  }
  if (Status s = project::resolve(app.project->root.view(), relative.view(), absolute); !s.ok)
  {
    report(app, s);
    return;
  }
  const Name rules = app.level->rules;
  level::create_default(*app.level, settings);
  app.level->rules = rules;
  app.undo.clear();
  app.path.clear();
  app.modified = false;
  app.squash.open = false;
  app.layer = 1;
  app.entity = level::kNullEntity;
  app.view.fit = true;
  app.view.season = 0;
  // The overlay textures and the mini-preview describe the level that was open
  invalidate_view(app);
  update_title(app);
  file_action(app, FileAction::kSaveLevel, absolute.c_str());
}

/// Creates the level the New level prompt asked for: a member of the open project, or a bare level
void create_new_level(App& app, const level::Settings& settings)
{
  if (app.project_path.empty())
  {
    new_level(app, settings);
  }
  else
  {
    new_member_level(app, settings);
  }
}

/**
 * @brief Finds the project folder that holds <code>path</code>, if any
 *
 * A project is where its manifest is, so walking up from the file and testing each folder for a
 * project.json is the whole of "which project does this level belong to?". That question has to be
 * asked, because a member level is saved in project scope: its file carries none of the tilesets,
 * catalogs or rules its cells name, so reading it without the manifest beside it gives a level
 * whose tilesets are simply not there.
 *
 * The walk stops at a parent that is empty or no shorter than the one before it, so it terminates
 * on an absolute path, on a relative one, and at a filesystem root.
 */
bool enclosing_project(std::string_view path, Path& manifest)
{
  // A path with no separator at all names a file in the working directory, which is where the walk
  // starts for it -- that is how a level named on the command line from inside its own project
  // folder finds the manifest beside it
  const std::string_view parent = project::parent_path(path);
  std::string_view folder = parent.empty() ? std::string_view{"."} : parent;
  while (!folder.empty())
  {
    if (project::is_project_root(folder) and project::join(folder, project::kManifestName, manifest).ok)
    {
      return true;
    }
    const std::string_view parent = project::parent_path(folder);
    if (parent.size() >= folder.size())
    {
      break;
    }
    folder = parent;
  }
  return false;
}

/**
 * @brief Opens member level <code>index</code> of the open project in place of the open one
 *
 * The file is a member, so it carries none of the shared sections: it is read into the open project
 * rather than the spare, and the project and its tilesets stay as they are. The caller is
 * responsible for the unsaved-changes prompt.
 *
 * <code>decode_atlases</code> is false for an ordinary switch, where the tilesets are the same
 * objects and their atlases are already decoded, and true when the project itself has just been
 * read in and the tilesets are new.
 */
void switch_to_level(App& app, std::size_t index, bool decode_atlases = false)
{
  project::Project& pr = *app.project;
  if (index >= pr.levels.size())
  {
    return;
  }
  Path absolute;
  if (Status s = project::resolve(pr.root.view(), pr.levels[index].file.view(), absolute); !s.ok)
  {
    report(app, s);
    return;
  }
  if (auto* job = prepare_job<LoadLevelJob>(app); job != nullptr)
  {
    job->project = app.project;
    job->level = app.spare;
    job->keep_project = true;
    // The tilesets are the same objects, so their atlases are already decoded
    job->decode_atlases = decode_atlases;
    job->assets = &app.memory.assets[1 - app.assets.current];
    job->path = absolute;
    start_job(app);
  }
}

/// Applies a finished job's results on the UI thread
void finish_job(App& app)
{
  bool level_saved = false;
  std::visit(
    overloaded{
      [](std::monostate&) {},
      [&app, &level_saved](jobs::Background<SaveLevelJob>& bg) {
        auto& job = bg.job();
        if (job.result.ok)
        {
          app.path = job.path;
          app.modified = false;
          bool index_changed = false;
          refresh_level_entry(app, job.path.view(), &index_changed);
          // Where the game finds the level's sectors, or that it has none: an export that failed, or
          // one from before the project stopped making them, describes a level that has since moved on
          index_changed = record_sectors(app, app.level->settings.name.view(), job.sectors) or index_changed;
          report(app, job.sectors_result);
          // Saving into the tree is what makes a level a member, and the index that records it
          // lives only in the manifest: without this the association is never written down, so the
          // level comes back as a stranger to its project -- or, worse, as a project-scope file
          // with nothing on disk saying which project holds the tilesets its cells name.
          // So does everything else the project holds, its game objects among them: "Save and quit"
          // that wrote the level alone would leave an object just placed behind without a word.
          const bool leaving = app.exit_after_save or app.switch_after_save;
          app.save_manifest =
            app.save_manifest or (!app.project_path.empty() and (index_changed or (leaving and app.project_modified)));
          remember_recent_file(app, job.path.view());
          web::offer_download(job.path.c_str());
          // Quitting and switching both waited on this save, and are left to the tail of
          // finish_job, which runs once the job slot is free and the manifest is written
          level_saved = true;
          report(app, job.result);
          return;
        }
        app.exit_after_save = false;
        app.switch_after_save = false;
        app.switch_to = project::kNoLevel;
        app.new_after_save = false;
        report(app, job.result);
      },
      [&app](jobs::Background<LoadLevelJob>& bg) {
        auto& job = bg.job();
        if (job.result.ok)
        {
          std::swap(app.level, app.spare);
          level::reset(*app.spare);
          if (!job.keep_project)
          {
            // Opening a level brings its project with it; switching within one, or opening a
            // project whose manifest is already in, does not
            std::swap(app.project, app.spare_project);
            project::reset(*app.spare_project);
            // The project that was open is not the open one any more. Leaving its manifest named
            // here would have the next save write a member file into a project that is gone, and
            // leave the panels disagreeing about whether there is a tree to put assets in.
            app.project_path.clear();
            app.project_modified = false;
            // The decoded sprite atlases describe sheets of the project that has just gone
            release_sprite_atlases(app);
            app.sprite.sheet = 0;
            app.sprite.sequence = 0;
            app.animation.set = 0;
            forget_game_objects(app);
          }
          // The run decodes on a standalone file whatever was asked for, since such a file replaces
          // the project's tilesets; this has to follow it
          if (job.decode_atlases or job.carried == level::LevelScope::kStandalone)
          {
            apply_atlases(app, job.atlases, 1 - app.assets.current);
          }
          // The overlay textures and the mini-preview describe the cells of the level that was open,
          // so every load has to throw them away. Only apply_atlases did it, and a switch within a
          // project deliberately does not decode the atlases again -- which left the viewport
          // drawing the *previous* level wherever it draws overlays rather than tiles, so the map
          // was right zoomed in and the level before it zoomed out.
          invalidate_view(app);
          // The layers it had ticked were the other level's
          app.squash.open = false;
          app.path = job.path;
          app.modified = false;
          refresh_level_entry(app, job.path.view());
          remember_recent_file(app, job.path.view());
          app.undo.clear();
          app.layer = std::min<std::size_t>(app.layer, app.level->layers.empty() ? 0 : app.level->layers.size() - 1);
          app.tileset = 0;
          app.entity = level::kNullEntity;
          app.view.fit = true;
          app.view.season = 0;
        }
        else
        {
          level::reset(*app.spare);
          if (!job.keep_project)
          {
            project::reset(*app.spare_project);
          }
          // A level that could not be loaded does not belong in the recent list
          forget_recent_file(app, job.path.view());
          report(app, job.result);
        }
      },
      [&app](jobs::Background<ReloadAtlasesJob>& bg) { apply_atlases(app, bg.job().atlases, 1 - app.assets.current); },
      [&app](jobs::Background<ExportJob>& bg) {
        if (bg.job().result.ok)
        {
          LVL_LOG_INFO() << "Exported '" << bg.job().path << "'";
          web::offer_download(bg.job().path.c_str());
        }
        report(app, bg.job().result);
      },
      [&app](jobs::Background<HeightmapJob>& bg) {
        auto& job = bg.job();
        const std::size_t layer = app.generators.height_layer;
        if (!job.result.ok or bg.progress().cancelled())
        {
          report(app, job.result);
          return;
        }
        if (
          layer >= app.level->layers.size() or app.level->layers[layer].kind != level::LayerKind::kHeight or
          level::extents(app.level->layers[layer]) != job.height.extents)
        {
          report(app, Status::error("the height layer changed while generating"));
          return;
        }
        app.undo.snapshot(*app.level, layer, "Generate heightmap");
        auto& plane = level::plane<level::ScalarGrid>(app.level->layers[layer]);
        std::copy(job.height.values.begin(), job.height.values.end(), plane.values.begin());
        level::fit_range(app.level->layers[layer]);
        app.modified = true;
        invalidate_layer(app, layer);
      },
      [&app](jobs::Background<WatershedJob>& bg) {
        auto& job = bg.job();
        if (bg.progress().cancelled())
        {
          return;
        }
        level::Level& lv = *app.level;
        const std::size_t height = app.generators.height_layer;
        const std::size_t water = level::find_layer(lv, level::LayerKind::kWater);
        const std::size_t semantic = level::find_layer(lv, level::LayerKind::kSemantic);
        app.undo.begin_group();
        app.undo.snapshot(lv, height, "Water-shed");
        app.undo.snapshot(lv, water, "Water-shed");
        if (job.semantics and semantic < lv.layers.size())
        {
          app.undo.snapshot(lv, semantic, "Water-shed");
          auto& s = level::plane<level::IdGrid>(lv.layers[semantic]);
          std::copy(job.semantic.values.begin(), job.semantic.values.end(), s.values.begin());
          invalidate_layer(app, semantic);
        }
        app.undo.end_group();
        auto& h = level::plane<level::ScalarGrid>(lv.layers[height]);
        std::copy(job.height.values.begin(), job.height.values.end(), h.values.begin());
        auto& w = level::plane<level::ScalarGrid>(lv.layers[water]);
        std::copy(job.water.values.begin(), job.water.values.end(), w.values.begin());
        level::fit_range(lv.layers[water]);
        lv.layers[water].range_min = 0.0F;
        invalidate_layer(app, height);
        invalidate_layer(app, water);
        app.modified = true;
        LVL_LOG_INFO_FMT(
          "Water-shed: %zu river, %zu lake, %zu tunnel cells",
          job.summary.river_cells,
          job.summary.lake_cells,
          job.summary.tunnel_cells);
      },
      [&app](jobs::Background<WfcJob>& bg) {
        auto& job = bg.job();
        if (!job.result.status.ok)
        {
          report(app, job.result.status);
          return;
        }
        if (job.layer >= app.level->layers.size() or app.level->layers[job.layer].kind != level::LayerKind::kTiles)
        {
          report(app, Status::error("the target layer changed while generating"));
          return;
        }
        app.undo.snapshot(*app.level, job.layer, "Wave function collapse");
        auto& tiles = level::plane<level::TileGrid>(app.level->layers[job.layer]);
        std::copy(job.tiles.values.begin(), job.tiles.values.end(), tiles.values.begin());
        invalidate_layer(app, job.layer);
        app.modified = true;
        LVL_LOG_INFO_FMT(
          "WFC: solved in %d attempt(s), %zu contradiction(s)", job.result.attempts, job.result.contradictions);
      },
      [&app](jobs::Background<RescanProjectJob>& bg) {
        auto& job = bg.job();
        project::Project& pr = *app.project;
        // Written here rather than in the job, because the project is the thing the panels read
        std::size_t updated = 0;
        for (std::size_t i = 0; i < job.member_count and i < pr.levels.size(); ++i)
        {
          const auto& member = job.members[i];
          if (!member.read)
          {
            pr.levels[i].missing = true;
            continue;
          }
          const Status s = project::set_level_objects(
            pr,
            i,
            project::LevelObjects{
              .extents = member.extents,
              .portals = job.names + member.portals_begin,
              .portal_count = member.portal_count,
              .markers = job.names + member.markers_begin,
              .marker_count = member.marker_count},
            app.memory.frame);
          if (!s.ok)
          {
            report(app, s);
            break;
          }
          pr.levels[i].missing = false;
          ++updated;
        }
        app.project_modified = app.project_modified or updated > 0;
        if (job.failed > 0)
        {
          report(
            app,
            Status::error(
              "%zu of %zu levels could not be read: %s", job.failed, job.member_count, job.result.message.c_str()));
        }
        else
        {
          LVL_LOG_INFO_FMT("Rescanned %zu level(s)", updated);
        }
      },
      [&app](jobs::Background<CompactCatalogsJob>& bg) {
        auto& job = bg.job();
        if (!job.result.ok)
        {
          // Nothing is dropped, so the ids on disk and the ids in the project still agree. The
          // members already rewritten hold the new ids, which is why this says where it stopped.
          report(
            app,
            Status::error(
              "compacting stopped at '%s' after %zu level(s): %s. The catalogs were left as they "
              "were; fix that file and run it again.",
              job.stopped_on.c_str(),
              job.rewritten,
              job.result.message.c_str()));
          return;
        }
        // The open level is the one the job skipped, because a job may not touch the document
        project::apply_compaction(*job.plan, *app.level);
        project::finish_compaction(*app.project, *job.plan);
        app.undo.clear();
        invalidate_view(app);
        app.modified = true;
        app.project_modified = true;
        LVL_LOG_INFO_FMT("Compacted the catalogs; %zu other level(s) rewritten", job.rewritten);
      },
      [&app](jobs::Background<ExportSectorsJob>& bg) {
        auto& job = bg.job();
        for (std::size_t i = 0; i < job.member_count and i < app.project->levels.size(); ++i)
        {
          record_sectors(app, app.project->levels[i].name.view(), job.sectors[i]);
        }
        // The export is of no use to the game until the manifest names it
        app.save_manifest = true;
        if (job.failed > 0)
        {
          report(
            app,
            Status::error(
              "%zu of %zu levels could not be exported in sectors: %s",
              job.failed,
              job.member_count,
              job.result.message.c_str()));
          return;
        }
        LVL_LOG_INFO_FMT("Exported %zu level(s) in sectors", job.member_count);
      },
      [&app](jobs::Background<SplitTilesJob>& bg) {
        auto& job = bg.job();
        if (!job.result.ok)
        {
          report(app, job.result);
          return;
        }
        if (app.split.tileset >= app.project->tilesets.size())
        {
          report(app, Status::error("the tileset was removed while its tiles were being split"));
          return;
        }
        level::TileSet& ts = app.project->tilesets[app.split.tileset];
        // The atlas grew, so the tileset is re-sliced for it FIRST: re-slicing clears a
        // beneath_tile that is past the end, and until the new rows are sliced every index the
        // job just handed back is
        ts.image_width = job.image_width;
        ts.image_height = job.image_height;
        level::reslice(ts);
        // Stored relative to the project root, like every other asset path a project file holds
        if (!project::relativize(app.project->root.view(), job.path.view(), ts.image).ok)
        {
          ts.image.assign(job.path.view());
        }
        for (std::size_t i = 0; i < app.split.count; ++i)
        {
          const level::TileIndex tile = app.split.tiles[i];
          if (job.created[i] != level::kNoTileIndex and tile < ts.tiles.size())
          {
            ts.tiles[tile].beneath_tile = job.created[i];
          }
        }
        app.project_modified = true;
        clear_split(app);
        // The art on disk is not the art in memory until this runs; it is deferred to the tail
        // because starting a job needs the slot this one still holds
        app.reload_atlases_after_job = true;
        LVL_LOG_INFO_FMT("Split the ground out of %zu tile(s) into %s", job.split_count, job.path.c_str());
      },
      [&app](jobs::Background<AccumulationMasksJob>& bg) {
        auto& job = bg.job();
        if (!job.result.ok)
        {
          report(app, job.result);
          return;
        }
        if (app.split.tileset >= app.project->tilesets.size())
        {
          report(app, Status::error("the tileset was removed while masks were being drawn for it"));
          return;
        }
        level::TileSet& ts = app.project->tilesets[app.split.tileset];
        level::apply_accumulation_masks(ts, app.split.tiles.data(), app.split.count, job.masks);
        if (!project::relativize(app.project->root.view(), job.path.view(), ts.image).ok)
        {
          ts.image.assign(job.path.view());
        }
        // What is painted stays, so that it can be looked at on the map and gone back to
        app.project_modified = true;
        app.reload_atlases_after_job = true;
        LVL_LOG_INFO_FMT("Drew %zu new mask(s) into %s", job.masks.added, job.path.c_str());
      },
      [&app](jobs::Background<SpriteMaskJob>& bg) { finish_sprite_mask(app, bg.job()); },
      [&app](jobs::Background<SplitSpritesJob>& bg) { finish_sprite_split(app, bg.job()); },
      [&app](jobs::Background<MergeTilesJob>& bg) { apply_merge(app, bg.job()); },
      [&app](jobs::Background<ExportFontJob>& bg) { finish_font_export(app, bg.job(), bg.progress().cancelled()); },
      [&app](jobs::Background<GitJob>& bg) {
        auto& job = bg.job();
        if (!job.result.ok)
        {
          report(app, job.result);
          return;
        }
        switch (job.operation)
        {
        case GitOperation::kInit:
          LVL_LOG_INFO() << "Started version control in '" << job.root << "'";
          break;
        case GitOperation::kCommit:
          LVL_LOG_INFO() << "Committed a version: " << job.message.view().substr(0, job.message.view().find('\n'));
          app.version.message.clear();
          break;
        case GitOperation::kPush:
          LVL_LOG_INFO() << "Pushed " << job.summary;
          break;
        case GitOperation::kAddRemote:
          LVL_LOG_INFO() << "Added remote '" << job.remote << "' (" << job.url << ")";
          app.version.remote_url.clear();
          break;
        case GitOperation::kRestore:
          LVL_LOG_INFO() << "Restored the project's files to " << job.hash.view().substr(0, 7);
          // The files under the open project are not the ones it was read from any more. Reopening
          // needs the job slot, so it waits for the tail.
          app.version.reopen_after_job = true;
          break;
        }
      },
    },
    app.job);
  app.job.emplace<std::monostate>();
  memory::clear(app.memory.jobs);

  // What a finished job asked for but could not do itself: both of these need the job slot, which
  // the finished job still held above. Writing the manifest comes first, since switching starts a
  // job of its own that would displace it.
  if (app.save_manifest)
  {
    app.save_manifest = false;
    if (!app.project_path.empty())
    {
      file_action(app, FileAction::kSaveProjectAs, app.project_path.c_str());
      if (app.project_modified)
      {
        // It could not be written, and the error says why: leaving now would lose what it holds
        app.exit_after_save = false;
        app.switch_after_save = false;
        app.switch_to = project::kNoLevel;
        app.new_after_save = false;
      }
    }
  }
  if (app.exit_after_save and level_saved)
  {
    app.exit_after_save = false;
    app.exit = true;
  }
  if (app.reload_atlases_after_job)
  {
    app.reload_atlases_after_job = false;
    reload_atlases(app);
  }
  if (app.switch_after_save and app.switch_to != project::kNoLevel)
  {
    const std::size_t index = app.switch_to;
    app.switch_to = project::kNoLevel;
    app.switch_after_save = false;
    switch_to_level(app, index);
  }
  if (app.switch_after_save and app.new_after_save)
  {
    app.switch_after_save = false;
    app.new_after_save = false;
    create_new_level(app, app.new_settings);
  }
  if (app.version.reopen_after_job)
  {
    // A restore rewrote the project's files: read them back, coming back to the level that was open
    // if the restored project still has it
    app.version.reopen_after_job = false;
    app.reopen_level = app.level->settings.name;
    const Path manifest = app.project_path;
    reread_song(app);
    reread_dialogue(app);
    reread_behavior(app);
    reload_soundfont(app);
    file_action(app, FileAction::kOpenProject, manifest.c_str());
  }
  // Whatever the job was, it may have written into the project folder
  app.version.stale = true;
  update_title(app);
}

/// Polls the running job; shows its progress dialog
void job_progress(App& app)
{
  jobs::Progress* progress = std::visit(
    overloaded{
      [](std::monostate&) -> jobs::Progress* { return nullptr; },
      [](auto& bg) -> jobs::Progress* { return &bg.progress(); },
    },
    app.job);
  if (progress == nullptr)
  {
    return;
  }
  const bool done = std::visit(
    overloaded{
      [](std::monostate&) { return true; },
      [](auto& bg) { return bg.done(); },
    },
    app.job);
  if (done)
  {
    if (ImGui::IsPopupOpen("Working"))
    {
      ImGui::OpenPopup("Working");
      if (ImGui::BeginPopupModal("Working", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
      {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
      }
    }
    finish_job(app);
    return;
  }
  ImGui::OpenPopup("Working");
  ImGui::SetNextWindowSize(ImVec2{420, 0});
  if (ImGui::BeginPopupModal("Working", nullptr, ImGuiWindowFlags_NoResize))
  {
    const auto stage = progress->stage();
    ImGui::TextUnformatted(stage.empty() ? "Working..." : stage.c_str());
    ImGui::ProgressBar(progress->fraction(), ImVec2{-1, 0});
    ImGui::TextDisabled("%zu / %zu", progress->completed(), progress->total());
    if (ImGui::Button(progress->cancelled() ? "Cancelling..." : "Cancel"))
    {
      progress->cancel();
    }
    ImGui::EndPopup();
  }
}

/**
 * @brief The start-up prompt: open one of the recent projects, or make a new one
 *
 * A project is what the editor is for, and it is also the thing that is tedious to reach through
 * the menus on a cold start -- the manifest is always called the same thing, so File > Open would
 * have the user navigating to a folder to pick a file whose name they already know. This asks the
 * one question that start-up has an answer to, and asks it only when the command line did not
 * already answer it.
 *
 * It is deliberately an escape rather than a gate: behind it is the blank level the editor has
 * always started with, and New project turns that into a project at any time.
 */
void welcome_prompt(App& app)
{
  if (!app.welcome)
  {
    return;
  }
  // Every way out of the prompt clears the flag first, so a job in flight means something has
  // already been chosen; the modal must not sit over the progress dialog
  if (busy(app) or file_dialog_open())
  {
    app.welcome = false;
    return;
  }
  load_recent_files(app);
  if (!ImGui::IsPopupOpen("Welcome to lvl"))
  {
    ImGui::OpenPopup("Welcome to lvl");
  }
  ImGui::SetNextWindowSize(ImVec2{480, 0});
  if (!ImGui::BeginPopupModal("Welcome to lvl", nullptr, ImGuiWindowFlags_NoResize))
  {
    return;
  }
  ImGui::TextWrapped("Open one of your projects, or start a new one.");
  ImGui::Spacing();
  // The recent list holds levels as well, and entries whose file has gone away. Neither belongs in
  // a start-up prompt: a level is not what you reopen, and a path that no longer resolves is worse
  // than a shorter list. Both are still reachable through File > Open recent, which says which of
  // its entries are missing rather than hiding them
  Path chosen;
  std::size_t listed = 0;
  ImGui::BeginChild("projects", ImVec2{0, 6 * ImGui::GetTextLineHeightWithSpacing()}, ImGuiChildFlags_Borders);
  for (std::size_t i = 0; i < app.recent.count; ++i)
  {
    const Path& path = app.recent.paths[i];
    if (project::file_name(path.view()) != project::kManifestName or !file::exists(path.c_str()))
    {
      continue;
    }
    ++listed;
    // Every manifest is called the same thing, so a project is named by its folder
    const std::string_view name = project::file_name(project::parent_path(path.view()));
    ImGui::PushID(static_cast<int>(i));
    if (ImGui::Selectable(format<Path::capacity()>("%.*s", static_cast<int>(name.size()), name.data())))
    {
      chosen = path;
    }
    if (ImGui::IsItemHovered())
    {
      ImGui::SetTooltip("%s", path.c_str());
    }
    ImGui::PopID();
  }
  if (listed == 0)
  {
    ImGui::TextDisabled("No projects yet.");
  }
  ImGui::EndChild();
  ImGui::Spacing();
  const bool make = ImGui::Button("New project...");
  ImGui::SameLine();
  // Offered beside the list because a project the editor has not seen before is in neither: a fresh
  // checkout of someone else's project has an empty recent list
  const bool open = ImGui::Button("Open project...");
  ImGui::SameLine();
  const bool skip = ImGui::Button("Not now") or ImGui::IsKeyPressed(ImGuiKey_Escape);
  if (!chosen.empty() or make or open or skip)
  {
    app.welcome = false;
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
  // Acted on once the popup is closed out, so the file dialog does not open underneath it
  if (!chosen.empty())
  {
    // A project is opened as a project, which goes on to load its first member
    file_action(app, FileAction::kOpenProject, chosen.c_str());
  }
  else if (make)
  {
    open_file_dialog(app, FileAction::kNewProject);
  }
  else if (open)
  {
    open_file_dialog(app, FileAction::kOpenProject);
  }
}

/// "Save changes before quitting?"
void exit_prompt(App& app)
{
  if (app.confirm_exit and !ImGui::IsPopupOpen("Unsaved changes"))
  {
    ImGui::OpenPopup("Unsaved changes");
  }
  if (!ImGui::BeginPopupModal("Unsaved changes", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
  {
    return;
  }
  const bool switching = app.switch_to != project::kNoLevel or app.new_after_save;
  const bool level_too = app.modified or app.project_modified;
  if (level_too)
  {
    ImGui::Text("'%s' has unsaved changes.", app.path.empty() ? app.level->settings.name.c_str() : app.path.c_str());
  }
  if (!switching and song_modified(app))
  {
    ImGui::Text(
      "The %s '%s' has unsaved changes.", app.song.song.one_shot ? "sound" : "song", app.song.song.name.c_str());
  }
  if (!switching and dialogue_modified(app))
  {
    const std::string_view file = project::file_name(app.dialogue.path.view());
    ImGui::Text("The dialogue '%.*s' has unsaved changes.", static_cast<int>(file.size()), file.data());
  }
  if (!switching and behavior_modified(app))
  {
    const std::string_view file = project::file_name(app.behavior.path.view());
    ImGui::Text("The behavior '%.*s' has unsaved changes.", static_cast<int>(file.size()), file.data());
  }
  ImGui::TextUnformatted(
    !switching             ? "Save them before quitting?"
      : app.new_after_save ? "Save them before starting a new level?"
                           : "Save them before opening the other level?");
  ImGui::Spacing();
  const char* save_label = switching ? (app.path.empty() ? "Save as... and switch" : "Save and switch")
                                     : (level_too and app.path.empty() ? "Save as... and quit" : "Save and quit");
  if (ImGui::Button(save_label) or ImGui::IsKeyPressed(ImGuiKey_Enter))
  {
    ImGui::CloseCurrentPopup();
    if (switching)
    {
      save_and_switch(app);
    }
    else
    {
      save_and_exit(app);
    }
  }
  ImGui::SameLine();
  if (ImGui::Button(switching ? "Discard and switch" : "Quit without saving"))
  {
    ImGui::CloseCurrentPopup();
    app.confirm_exit = false;
    if (switching and app.new_after_save)
    {
      app.new_after_save = false;
      app.modified = false;
      create_new_level(app, app.new_settings);
    }
    else if (switching)
    {
      const std::size_t index = app.switch_to;
      app.switch_to = project::kNoLevel;
      app.modified = false;
      switch_to_level(app, index);
    }
    else
    {
      app.exit = true;
    }
  }
  ImGui::SameLine();
  if (ImGui::Button("Cancel") or ImGui::IsKeyPressed(ImGuiKey_Escape) or !app.confirm_exit)
  {
    ImGui::CloseCurrentPopup();
    app.confirm_exit = false;
    app.switch_to = project::kNoLevel;
    app.new_after_save = false;
  }
  ImGui::EndPopup();
}

/// Stores the chosen image, by whatever route the user and the project left open
void apply_import(App& app, FileAction action, std::string_view stored)
{
  switch (action)
  {
  case FileAction::kAtlasImage:
    if (app.tileset < app.project->tilesets.size())
    {
      app.project->tilesets[app.tileset].image.assign(stored);
      // The atlas belongs to a tileset, which belongs to the project
      app.project_modified = true;
      reload_atlases(app);
    }
    break;
  case FileAction::kSpriteAtlas:
    if (app.sprite.sheet < app.project->sprites.size())
    {
      app.project->sprites[app.sprite.sheet].atlas.assign(stored);
      app.project_modified = true;
      // The decoded atlas describes the image that was there, so it goes with the path
      release_sprite_atlases(app);
    }
    break;
  case FileAction::kSpriteSnowMask:
    if (app.sprite.sheet < app.project->sprites.size())
    {
      app.project->sprites[app.sprite.sheet].accumulation_mask.assign(stored);
      app.project_modified = true;
      release_sprite_atlases(app);
    }
    break;
  case FileAction::kSeedImage:
    app.generators.seed_image.assign(stored);
    break;
  case FileAction::kSoundfont:
    set_soundfont(app, stored);
    // At once, so that one that will not do says so
    static_cast<void>(soundfont(app));
    break;
  case FileAction::kRegionTrack:
    // The row that asked for a track is remembered, because the dialog and the prompt both outlive
    // the frame that drew it
    if (
      app.level->registry.valid(app.track_target) and app.level->registry.all_of<level::RegionTrack>(app.track_target))
    {
      app.level->registry.get<level::RegionTrack>(app.track_target).track.assign(stored);
      app.modified = true;
    }
    app.track_target = level::kNullEntity;
    break;
  case FileAction::kMaterialSound:
    if (app.sound_material != level::kNoMaterial and app.sound_material < app.project->materials.size())
    {
      level::set_material_sound(app.project->materials[app.sound_material], app.sound_event, stored);
      app.project_modified = true;
    }
    app.sound_material = level::kNoMaterial;
    break;
  case FileAction::kWeatherSound:
    if (app.weather.effect < app.project->weather_effects.size())
    {
      app.project->weather_effects[app.weather.effect].sound.assign(stored);
      app.project_modified = true;
    }
    break;
  default:
    break;
  }
}

/// For reading what is copied into the project, which may be a soundfont and so more than a frame has room for
[[nodiscard]] memory::Arena& copy_scratch(App& app) { return busy(app) ? app.memory.frame : app.memory.jobs; }

/**
 * @brief Takes an image or a sound the user chose, asking first if it is outside the project
 *
 * A file already inside the tree is simply relativized, which is what makes a project portable
 * without the user thinking about it. One outside raises the prompt below; with no project folder
 * yet there is nowhere to copy to, so the path is stored as it is.
 */
void request_import(App& app, FileAction action, const char* path)
{
  project::Project& pr = *app.project;
  if (app.project_path.empty() or pr.root.empty())
  {
    apply_import(app, action, std::string_view{path});
    return;
  }
  const bool atlas =
    action == FileAction::kAtlasImage or action == FileAction::kSpriteAtlas or action == FileAction::kSpriteSnowMask;
  const bool audio =
    action == FileAction::kRegionTrack or action == FileAction::kMaterialSound or action == FileAction::kWeatherSound;
  const audio::SoundKind kind = audio::sound_kind(std::string_view{path});
  const project::Folder folder = atlas   ? project::Folder::kAtlases
    : (action == FileAction::kSoundfont) ? project::Folder::kSoundfonts
    : !audio                             ? project::Folder::kImages
    : (kind == audio::SoundKind::kSong)  ? project::Folder::kSongs
    : (kind == audio::SoundKind::kSound) ? project::Folder::kSounds
                                         : project::Folder::kAudio;
  project::CopyPlan plan;
  if (const Status s = project::plan_copy(pr.root.view(), folder, std::string_view{path}, copy_scratch(app), plan);
      !s.ok)
  {
    report(app, s);
    return;
  }
  if (plan.inside)
  {
    // Already in the tree: nothing to ask, and the stored path is its relative one
    apply_import(app, action, plan.destination.view());
    return;
  }
  app.pending_import = PendingImport{.action = action, .plan = plan};
  app.pending_import.source.assign(path);
}

/**
 * @brief Brings the atlas of a just-imported tileset in with it
 *
 * A tileset file stores its atlas path as the project it was exported from stored it: relative to
 * <em>that</em> root. Resolved against this project's root it names a file that is not there, so
 * the atlas draws red and the only way on is the "..." button -- which is the tileset import
 * leaving half the job undone, since the file does say which image it wants.
 *
 * So the path is looked for where it could plausibly be, nearest first, and the first candidate
 * that exists goes through <code>request_import</code>: a file inside this tree is stored relative
 * to the root with nothing asked, and one outside raises the same copy-into-the-project prompt
 * choosing an atlas by hand does. Nothing found leaves the stored path alone, and the red status in
 * the Tilesets panel is then the right report.
 *
 * <code>file</code> is the tileset file that was read.
 */
void adopt_tileset_atlas(App& app, const char* file)
{
  project::Project& pr = *app.project;
  if (app.tileset >= pr.tilesets.size())
  {
    return;
  }
  const Path stored{pr.tilesets[app.tileset].image.view()};
  if (stored.empty())
  {
    // The tileset names no atlas, so there is nothing to find
    return;
  }
  Path candidate;
  if (project::resolve(pr.root.view(), stored.view(), candidate).ok and file::exists(candidate.c_str()))
  {
    // It already resolves against this project; the reload that follows the import will find it
    return;
  }
  // A file with no separator is in the working directory, which is the folder it is "beside"
  const std::string_view parent = project::parent_path(std::string_view{file});
  const Path folder{parent.empty() ? std::string_view{"."} : parent};
  // Nearest first: as stored beside the file, then its bare name beside the file (an atlas handed
  // over next to the tileset), then as stored against the project the file came out of
  Path source_manifest;
  const std::string_view source_root = enclosing_project(std::string_view{file}, source_manifest)
    ? project::parent_path(source_manifest.view())
    : std::string_view{};
  const std::string_view tails[] = {stored.view(), project::file_name(stored.view())};
  const std::string_view bases[] = {folder.view(), source_root};
  for (const std::string_view base : bases)
  {
    for (const std::string_view tail : tails)
    {
      if (base.empty() or tail.empty())
      {
        continue;
      }
      if (project::join(base, tail, candidate).ok and file::exists(candidate.c_str()))
      {
        request_import(app, FileAction::kAtlasImage, candidate.c_str());
        return;
      }
    }
  }
}

/**
 * @brief Finds an image that a just-imported sprite sheet names, and brings it in
 *
 * Exactly the problem <code>adopt_tileset_atlas</code> solves, for the same reason: a gft sprite
 * file stores its atlas relative to the gft run directory ("assets/sprites/red/front_movement.png"),
 * which names nothing under this project's root. The file does say which image it wants, so it is
 * looked for nearest first and the first candidate that exists goes through
 * <code>request_import</code> -- inside the tree it is stored relative to the root with nothing
 * asked, outside it raises the same copy-into-the-project prompt. Nothing found leaves the stored
 * path alone, and what is wrong is then said in red in the Sprite sheets window.
 */
void adopt_sprite_image(App& app, const char* file, const Path& stored, FileAction action)
{
  if (stored.empty())
  {
    return;
  }
  Path candidate;
  if (project::resolve(app.project->root.view(), stored.view(), candidate).ok and file::exists(candidate.c_str()))
  {
    return;
  }
  const std::string_view parent = project::parent_path(std::string_view{file});
  const Path folder{parent.empty() ? std::string_view{"."} : parent};
  Path source_manifest;
  const std::string_view source_root = enclosing_project(std::string_view{file}, source_manifest)
    ? project::parent_path(source_manifest.view())
    : std::string_view{};
  // A gft sprite's PNG sits beside its JSON, so the bare name beside the file is the likeliest of
  // these rather than the last resort it is for a tileset
  const std::string_view tails[] = {project::file_name(stored.view()), stored.view()};
  const std::string_view bases[] = {folder.view(), source_root};
  for (const std::string_view base : bases)
  {
    for (const std::string_view tail : tails)
    {
      if (base.empty() or tail.empty())
      {
        continue;
      }
      if (project::join(base, tail, candidate).ok and file::exists(candidate.c_str()))
      {
        request_import(app, action, candidate.c_str());
        return;
      }
    }
  }
}

/// Brings the atlas of a just-imported sprite sheet in with it, and then the mask for the snow on it
void adopt_sprite_atlas(App& app, const char* file)
{
  if (app.sprite.sheet >= app.project->sprites.size())
  {
    return;
  }
  const Path stored = app.project->sprites[app.sprite.sheet].atlas;
  app.sprite.adopting.assign(file);
  adopt_sprite_image(app, file, stored, FileAction::kSpriteAtlas);
}

/// Goes on to the mask once whatever was asked about the atlas is answered, as one thing is asked at a time
void adopt_sprite_mask(App& app)
{
  if (app.sprite.adopting.empty() or !app.pending_import.source.empty())
  {
    return;
  }
  const Path file = app.sprite.adopting;
  app.sprite.adopting.clear();
  if (app.sprite.sheet < app.project->sprites.size())
  {
    const Path stored = app.project->sprites[app.sprite.sheet].accumulation_mask;
    adopt_sprite_image(app, file.c_str(), stored, FileAction::kSpriteSnowMask);
  }
}

/// The copy-into-project prompt, drawn once a frame beside the other modals
void import_prompt(App& app)
{
  if (app.pending_import.action == FileAction::kNone)
  {
    return;
  }
  if (!ImGui::IsPopupOpen("Copy into the project?"))
  {
    ImGui::OpenPopup("Copy into the project?");
  }
  if (!ImGui::BeginPopupModal("Copy into the project?", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
  {
    return;
  }
  const PendingImport& pending = app.pending_import;
  const std::string_view name = project::file_name(pending.source.view());
  ImGui::Text("'%.*s' is outside the project.", static_cast<int>(name.size()), name.data());
  ImGui::TextWrapped("Keeping everything inside the project folder is what makes it portable.");
  ImGui::Spacing();
  // plan_copy has already worked out what copying would do, so this says it rather than guessing
  if (pending.plan.identical)
  {
    ImGui::TextWrapped("The same bytes are already at %s, which will be used.", pending.plan.destination.c_str());
  }
  else if (pending.plan.renamed)
  {
    ImGui::TextWrapped(
      "A different file of that name is already there, so the copy will be %s.", pending.plan.destination.c_str());
  }
  else
  {
    ImGui::TextWrapped("It will be copied to %s.", pending.plan.destination.c_str());
  }
  ImGui::Spacing();

  const FileAction action = pending.action;
  if (ImGui::Button("Copy into the project") or ImGui::IsKeyPressed(ImGuiKey_Enter))
  {
    const Status s =
      project::apply_copy(app.project->root.view(), pending.plan, pending.source.view(), copy_scratch(app));
    // The relative path is what the project file stores, so a moved folder still works
    const Path stored = pending.plan.destination;
    app.pending_import = PendingImport{};
    ImGui::CloseCurrentPopup();
    if (s.ok)
    {
      apply_import(app, action, stored.view());
    }
    else
    {
      report(app, s);
    }
  }
  ImGui::SameLine();
  if (ImGui::Button("Link in place"))
  {
    // Deliberately allowed: a reference may point outside on purpose, and the Project panel lists
    // every one of them with a button to copy it in later
    const Path outside = pending.source;
    app.pending_import = PendingImport{};
    ImGui::CloseCurrentPopup();
    apply_import(app, action, outside.view());
  }
  ImGui::SameLine();
  if (ImGui::Button("Cancel") or ImGui::IsKeyPressed(ImGuiKey_Escape))
  {
    app.pending_import = PendingImport{};
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
}

void error_popup(App& app)
{
  if (app.show_error)
  {
    ImGui::OpenPopup("Error");
    app.show_error = false;
  }
  if (ImGui::BeginPopupModal("Error", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
  {
    ImGui::PushTextWrapPos(520.0F);
    ImGui::TextUnformatted(app.error.c_str());
    ImGui::PopTextWrapPos();
    if (ImGui::Button("OK") or ImGui::IsKeyPressed(ImGuiKey_Enter))
    {
      ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
  }
}

void undo(App& app)
{
  if (app.undo.undo(*app.level))
  {
    invalidate_view(app);
    app.modified = true;
  }
}

void redo(App& app)
{
  if (app.undo.redo(*app.level))
  {
    invalidate_view(app);
    app.modified = true;
  }
}

void save(App& app)
{
  // The open song too, unless that would mean asking where to put it
  if (song_modified(app) and song_has_place(app))
  {
    static_cast<void>(save_song(app));
  }
  if (dialogue_modified(app))
  {
    static_cast<void>(save_dialogue(app));
  }
  if (behavior_modified(app))
  {
    static_cast<void>(save_behavior(app));
  }
  // The manifest first, and synchronously: a member level is written in project scope, so its file
  // means nothing without the manifest that holds the catalogs, tilesets and rules its cells name.
  // Writing the manifest before the level job starts also keeps the two out of each other's way.
  if (!app.project_path.empty())
  {
    file_action(app, FileAction::kSaveProjectAs, app.project_path.c_str());
  }
  if (app.path.empty())
  {
    open_file_dialog(app, FileAction::kSaveLevel);
  }
  else
  {
    file_action(app, FileAction::kSaveLevel, app.path.c_str());
  }
}

void shortcuts(App& app)
{
  const ImGuiIO& io = ImGui::GetIO();
  // ImGui has already closed a menu that this frame's Escape was for, so it is the last frame's that count
  const bool popup_was_open =
    std::exchange(app.popup_open, ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel));
  if (io.WantTextInput or !std::holds_alternative<std::monostate>(app.job))
  {
    return;
  }
  // The Songs window has notes to delete and a song to undo, which are not to be the level's
  if (song_shortcuts(app) or dialogue_shortcuts(app) or behavior_shortcuts(app))
  {
    return;
  }
  // Whatever window has the focus, which after "Place more like it" is the one that was clicked in
  if (!popup_was_open and !app.popup_open and ImGui::IsKeyPressed(ImGuiKey_Escape, false))
  {
    stop_placing(app);
  }
  const bool ctrl = io.KeyCtrl;
  if (ctrl and ImGui::IsKeyPressed(ImGuiKey_Z))
  {
    io.KeyShift ? redo(app) : undo(app);
  }
  else if (ctrl and ImGui::IsKeyPressed(ImGuiKey_Y))
  {
    redo(app);
  }
  else if (ctrl and ImGui::IsKeyPressed(ImGuiKey_S))
  {
    io.KeyShift ? open_file_dialog(app, FileAction::kSaveLevel) : save(app);
  }
  else if (ctrl and ImGui::IsKeyPressed(ImGuiKey_O))
  {
    open_file_dialog(app, FileAction::kOpenLevel);
  }
  else if (ctrl and io.KeyShift and ImGui::IsKeyPressed(ImGuiKey_A))
  {
    // Both answers to "what does a stamp write?" go, so painting is back to one tile
    app.selection.clear();
    app.group.clear();
  }
  if (ctrl or io.WantCaptureKeyboard)
  {
    return;
  }
  struct Hotkey
  {
    ImGuiKey key;
    Tool tool;
  };
  static constexpr Hotkey kHotkeys[] = {
    {ImGuiKey_H, Tool::kPan},
    {ImGuiKey_B, Tool::kPaint},
    {ImGuiKey_T, Tool::kAutoTile},
    {ImGuiKey_E, Tool::kErase},
    {ImGuiKey_G, Tool::kFill},
    {ImGuiKey_R, Tool::kRect},
    {ImGuiKey_I, Tool::kPick},
    {ImGuiKey_V, Tool::kSelect},
    {ImGuiKey_P, Tool::kPortal},
    {ImGuiKey_M, Tool::kMarker},
    {ImGuiKey_N, Tool::kPathNode},
    {ImGuiKey_K, Tool::kPathEdge},
    {ImGuiKey_W, Tool::kRegion},
    {ImGuiKey_O, Tool::kObject},
  };
  // Unmodified keys: shift+G is the Tilesets panel's "new group", not the Fill tool
  if (!io.KeyShift)
  {
    for (const auto& h : kHotkeys)
    {
      if (ImGui::IsKeyPressed(h.key, false))
      {
        app.tool = h.tool;
      }
    }
  }
  if (ImGui::IsKeyPressed(ImGuiKey_LeftBracket))
  {
    app.brush.radius = std::max(0, app.brush.radius - 1);
  }
  if (ImGui::IsKeyPressed(ImGuiKey_RightBracket))
  {
    app.brush.radius = std::min(64, app.brush.radius + 1);
  }
}

void new_level_popup(App& app, bool open)
{
  static level::Settings settings;
  if (open)
  {
    settings = level::Settings{};
    // A member is addressed by name, so the default must not already be one
    if (!app.project_path.empty())
    {
      unique_level_name(*app.project, settings.name);
    }
    ImGui::OpenPopup("New level");
  }
  if (ImGui::BeginPopupModal("New level", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
  {
    input_text("Name", settings.name);
    ImGui::InputInt2("Size (cells)", &settings.extents.width);
    ImGui::InputInt2("Cell size (px)", &settings.cell_width);
    int seed = static_cast<int>(settings.seed);
    if (ImGui::InputInt("Seed", &seed))
    {
      settings.seed = static_cast<std::uint64_t>(std::max(seed, 0));
    }
    settings.extents.width = std::clamp(settings.extents.width, 1, 4096);
    settings.extents.height = std::clamp(settings.extents.height, 1, 4096);
    settings.cell_width = std::clamp(settings.cell_width, 1, 512);
    settings.cell_height = std::clamp(settings.cell_height, 1, 512);

    // With a project open the level joins it: it keeps the project's tilesets, catalogs and rules,
    // and is written into levels/ straight away so the project lists it
    bool can_create = true;
    if (!app.project_path.empty())
    {
      Path file;
      if (settings.name.empty())
      {
        can_create = false;
        ImGui::TextColored(kErrorColor, "A member level needs a name.");
      }
      else if (project::find_level(*app.project, settings.name.view()) != project::kNoLevel)
      {
        can_create = false;
        ImGui::TextColored(kErrorColor, "'%s' is already a level of this project.", settings.name.c_str());
      }
      else if (const Status s = new_member_file(*app.project, settings.name.view(), file); !s.ok)
      {
        can_create = false;
        ImGui::TextColored(kErrorColor, "%s", s.message.c_str());
      }
      else
      {
        ImGui::TextDisabled("Joins project '%s' as %s", app.project->name.c_str(), file.c_str());
      }
    }
    ImGui::BeginDisabled(!can_create);
    if (ImGui::Button("Create"))
    {
      request_new_level(app, settings);
      ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Cancel"))
    {
      ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
  }
}

void resize_popup(App& app, bool open)
{
  static level::Extents extents;
  if (open)
  {
    extents = app.level->settings.extents;
    ImGui::OpenPopup("Resize level");
  }
  if (ImGui::BeginPopupModal("Resize level", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
  {
    ImGui::InputInt2("Size (cells)", &extents.width);
    extents.width = std::clamp(extents.width, 1, 4096);
    extents.height = std::clamp(extents.height, 1, 4096);
    ImGui::TextDisabled("Cells are kept from the top-left corner. Clears undo history.");
    if (ImGui::Button("Resize"))
    {
      level::resize(*app.level, extents);
      app.undo.clear();
      app.modified = true;
      invalidate_view(app);
      ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel"))
    {
      ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
  }
}

}  // namespace

void save_open(App& app) { save(app); }

void set_sector_size(App& app, int size)
{
  project::Project& pr = *app.project;
  size = std::max(size, 0);
  if (pr.sector_size == size)
  {
    return;
  }
  pr.sector_size = size;
  app.project_modified = true;
  if (size == 0)
  {
    // Nothing will keep the exports up to date from here on, so the game must not be sent to them
    for (project::LevelEntry& entry : pr.levels)
    {
      entry.sectors.clear();
    }
  }
}

void export_all_sectors(App& app)
{
  if (app.project_path.empty() or app.project->sector_size <= 0)
  {
    report(app, Status::error("only a project on disk that is set to export sectors can export them"));
    return;
  }
  if (auto* job = prepare_job<ExportSectorsJob>(app); job != nullptr)
  {
    job->project = app.project;
    job->scratch = app.spare;
    job->scratch_project = app.spare_project;
    start_job(app);
  }
}

void refresh_semantics(App& app)
{
  level::Level& lv = *app.level;
  SemanticDerive& d = app.derive;
  memory::Scope scope{app.memory.frame};
  auto chosen = memory::make_vector<std::size_t>(app.memory.frame);
  for (std::size_t i = 0; i < lv.layers.size() and i < kMaxDeriveLayers; ++i)
  {
    if (d.layers.test(i) and lv.layers[i].kind == level::LayerKind::kTiles)
    {
      chosen.push_back(i);
    }
  }
  // A level with no semantic layer gets one, so the command works on a map that never had one
  std::size_t target = d.layer;
  if (target >= lv.layers.size() or lv.layers[target].kind != level::LayerKind::kSemantic)
  {
    target = level::find_layer(lv, level::LayerKind::kSemantic);
    if (target >= lv.layers.size())
    {
      target = level::add_layer(lv, level::LayerKind::kSemantic, "semantics");
    }
    d.layer = target;
  }
  app.undo.snapshot(lv, target, "Refresh semantics");
  d.changed = level::derive_semantics(
    app.project->tilesets,
    lv,
    target,
    chosen.data(),
    chosen.size(),
    view_season(app),
    d.keep_unmatched,
    app.memory.frame);
  d.ran = true;
  app.modified = app.modified or d.changed > 0;
  invalidate_layer(app, target);
  LVL_LOG_INFO() << "Refreshed semantics from " << chosen.size() << " tile layer(s): " << d.changed
                 << " cell(s) changed";
}

void refresh_collision(App& app)
{
  level::Level& lv = *app.level;
  CollisionRefresh& c = app.collision;
  // A level with no collision layer gets one, as the old menu item did, so the command works on a
  // map that never had one
  std::size_t target = c.layer;
  if (target >= lv.layers.size() or lv.layers[target].kind != level::LayerKind::kCollision)
  {
    target = level::find_layer(lv, level::LayerKind::kCollision);
    if (target >= lv.layers.size())
    {
      target = level::add_layer(lv, level::LayerKind::kCollision, "collision");
    }
    c.layer = target;
  }
  app.undo.snapshot(lv, target, "Refresh collision");
  c.changed = level::derive_collision(app.project->tilesets, lv, target, view_season(app), c.mode, app.memory.frame);
  c.ran = true;
  app.modified = app.modified or c.changed > 0;
  invalidate_layer(app, target);
  LVL_LOG_INFO() << "Refreshed collision from the tiles ("
                 << (c.mode == level::CollisionDerive::kReplace ? "replacing" : "adding only") << "): " << c.changed
                 << " cell(s) changed";
}

namespace
{

/**
 * @brief Edit > Refresh semantics from tiles: squash one or more tile layers into a semantic layer
 *
 * A dialog rather than a menu item because the layers are chosen. Which of them wins is not a
 * choice, so the dialog says what the rule is instead of offering one: the level's layer order is
 * the order they are drawn in, so the layer on top has the last word.
 */
void semantics_popup(App& app, bool open)
{
  level::Level& lv = *app.level;
  SemanticDerive& d = app.derive;
  if (open)
  {
    // Every tile layer to begin with, which is what the collision and material derivations do
    d.layers.reset();
    for (std::size_t i = 0; i < lv.layers.size() and i < kMaxDeriveLayers; ++i)
    {
      d.layers.set(i, lv.layers[i].kind == level::LayerKind::kTiles);
    }
    d.layer = level::find_layer(lv, level::LayerKind::kSemantic);
    d.ran = false;
    ImGui::OpenPopup("Refresh semantics");
  }
  if (!ImGui::BeginPopupModal("Refresh semantics", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
  {
    return;
  }
  ImGui::TextDisabled("Each cell takes the semantic type of the topmost tile that has one.");

  // The target: an existing semantic layer, or one made on the way
  const std::size_t none = lv.layers.size();
  const bool have_target = d.layer < none and lv.layers[d.layer].kind == level::LayerKind::kSemantic;
  if (have_target)
  {
    if (ImGui::BeginCombo("Semantic layer", lv.layers[d.layer].name.c_str()))
    {
      for (std::size_t i = 0; i < lv.layers.size(); ++i)
      {
        if (
          lv.layers[i].kind == level::LayerKind::kSemantic and
          ImGui::Selectable(format<96>("%s##%zu", lv.layers[i].name.c_str(), i), i == d.layer))
        {
          d.layer = i;
        }
      }
      ImGui::EndCombo();
    }
  }
  else
  {
    ImGui::TextDisabled("The level has no semantic layer; one will be added.");
  }

  // Listed top first, as the viewport stacks them, so the order on screen is the order of precedence
  ImGui::SeparatorText("From these tile layers (topmost first)");
  std::size_t tile_layers = 0;
  for (std::size_t n = lv.layers.size(); n > 0; --n)
  {
    const std::size_t i = n - 1;
    if (lv.layers[i].kind != level::LayerKind::kTiles or i >= kMaxDeriveLayers)
    {
      continue;
    }
    ++tile_layers;
    bool on = d.layers.test(i);
    if (ImGui::Checkbox(format<96>("%s##derive%zu", lv.layers[i].name.c_str(), i), &on))
    {
      d.layers.set(i, on);
    }
    if (!lv.layers[i].visible)
    {
      ImGui::SameLine();
      ImGui::TextDisabled("(hidden; it still counts)");
    }
  }
  if (tile_layers == 0)
  {
    ImGui::TextDisabled("The level has no tile layers.");
  }
  ImGui::SeparatorText("");
  ImGui::Checkbox("Keep the cells no chosen layer accounts for", &d.keep_unmatched);
  if (ImGui::IsItemHovered())
  {
    ImGui::SetTooltip("On: a cell no tile on a chosen layer gives a semantic type for keeps what it has, so "
                      "semantics painted by hand or written by the water-shedding pass survive. Off: it is "
                      "cleared, so the layer says exactly what the tiles say.");
  }
  if (d.ran)
  {
    ImGui::TextDisabled("%zu cell(s) changed.", d.changed);
  }

  const bool ready = (d.count() > 0);
  ImGui::BeginDisabled(!ready);
  if (ImGui::Button("Refresh"))
  {
    refresh_semantics(app);
  }
  ImGui::EndDisabled();
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) and !ready)
  {
    ImGui::SetTooltip("Choose at least one tile layer to read");
  }
  ImGui::SameLine();
  if (ImGui::Button("Close") or ImGui::IsKeyPressed(ImGuiKey_Escape))
  {
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
}

/**
 * @brief Edit > Refresh collision from tiles: the visible tile layers' collision masks unioned
 *
 * A dialog rather than a menu item because of the mode: which layers are read is not a choice (a
 * cell's collision is the union of all of them), but what happens to collision no tile accounts for
 * is -- and getting that wrong the quiet way, by wiping a wall that was painted by hand, is exactly
 * what a confirmation is for.
 */
void collision_popup(App& app, bool open)
{
  level::Level& lv = *app.level;
  CollisionRefresh& c = app.collision;
  if (open)
  {
    c.layer = level::find_layer(lv, level::LayerKind::kCollision);
    c.ran = false;
    ImGui::OpenPopup("Refresh collision");
  }
  if (!ImGui::BeginPopupModal("Refresh collision", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
  {
    return;
  }
  ImGui::TextDisabled("Each cell takes the union of the collision masks of the tiles on every");
  ImGui::TextDisabled("visible tile layer, as they are drawn this season.");

  const std::size_t none = lv.layers.size();
  if (c.layer < none and lv.layers[c.layer].kind == level::LayerKind::kCollision)
  {
    if (ImGui::BeginCombo("Collision layer", lv.layers[c.layer].name.c_str()))
    {
      for (std::size_t i = 0; i < lv.layers.size(); ++i)
      {
        if (
          lv.layers[i].kind == level::LayerKind::kCollision and
          ImGui::Selectable(format<96>("%s##%zu", lv.layers[i].name.c_str(), i), i == c.layer))
        {
          c.layer = i;
        }
      }
      ImGui::EndCombo();
    }
  }
  else
  {
    ImGui::TextDisabled("The level has no collision layer; one will be added.");
  }

  ImGui::SeparatorText("What happens to what the layer holds");
  bool replace = (c.mode == level::CollisionDerive::kReplace);
  if (ImGui::RadioButton("Replace it", replace))
  {
    c.mode = level::CollisionDerive::kReplace;
  }
  if (ImGui::IsItemHovered())
  {
    ImGui::SetTooltip("The layer ends up saying exactly what the tiles say: every cell is cleared first, so a "
                      "wall whose tile has gone goes with it. Collision painted by hand, or written by the "
                      "water-shedding pass, goes too.");
  }
  if (ImGui::RadioButton("Add to it", !replace))
  {
    c.mode = level::CollisionDerive::kAdd;
  }
  if (ImGui::IsItemHovered())
  {
    ImGui::SetTooltip("Only ever sets bits, clearing nothing, so collision no tile accounts for survives -- at "
                      "the price of not being able to take a wall away.");
  }
  std::size_t tile_layers = 0;
  for (const level::Layer& layer : lv.layers)
  {
    tile_layers += (layer.kind == level::LayerKind::kTiles and layer.visible) ? 1 : 0;
  }
  ImGui::SeparatorText("");
  if (tile_layers == 0)
  {
    ImGui::TextColored(
      ImVec4{1.0F, 0.6F, 0.3F, 1.0F},
      c.mode == level::CollisionDerive::kReplace ? "No visible tile layer, so the layer will be cleared."
                                                 : "No visible tile layer, so nothing will change.");
  }
  else
  {
    ImGui::TextDisabled("Reading %zu visible tile layer(s).", tile_layers);
  }
  if (c.ran)
  {
    ImGui::TextDisabled("%zu cell(s) changed.", c.changed);
  }

  if (ImGui::Button("Refresh"))
  {
    refresh_collision(app);
  }
  ImGui::SameLine();
  if (ImGui::Button("Close") or ImGui::IsKeyPressed(ImGuiKey_Escape))
  {
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
}

void main_menu(App& app)
{
  bool open_new = false;
  bool open_resize = false;
  bool open_collision = false;
  bool open_semantics = false;
  if (ImGui::BeginMainMenuBar())
  {
    if (ImGui::BeginMenu("File"))
    {
      open_new = ImGui::MenuItem("New...", "Ctrl+N");
      if (ImGui::MenuItem("New demo level"))
      {
        demo_level(app);
      }
      if (ImGui::MenuItem("Open...", "Ctrl+O"))
      {
        open_file_dialog(app, FileAction::kOpenLevel);
      }
      recent_files_menu(app);
      if (ImGui::MenuItem("Save", "Ctrl+S"))
      {
        save(app);
      }
      if (ImGui::MenuItem("Save as...", "Ctrl+Shift+S"))
      {
        open_file_dialog(app, FileAction::kSaveLevel);
      }
      ImGui::Separator();
      if (ImGui::MenuItem("New project..."))
      {
        open_file_dialog(app, FileAction::kNewProject);
      }
      if (ImGui::MenuItem("Open project..."))
      {
        open_file_dialog(app, FileAction::kOpenProject);
      }
      if (ImGui::MenuItem("Save project", nullptr, false, !app.project_path.empty()))
      {
        file_action(app, FileAction::kSaveProjectAs, app.project_path.c_str());
      }
      if (ImGui::MenuItem("Save project as..."))
      {
        open_file_dialog(app, FileAction::kSaveProjectAs);
      }
      if constexpr (vcs_ui)
      {
        if (ImGui::MenuItem("Version control...", nullptr, false, !app.project_path.empty()))
        {
          app.version.open = true;
          app.version.stale = true;
          ImGui::SetWindowFocus("Version control");
        }
      }
      if (ImGui::MenuItem(
            "Compact catalogs",
            nullptr,
            false,
            project::needs_compaction(*app.project) and !app.project->levels.empty()))
      {
        if (auto* job = prepare_job<CompactCatalogsJob>(app); job != nullptr)
        {
          job->project = app.project;
          job->skip = app.level->settings.name;
          job->scratch = app.spare;
          job->scratch_project = app.spare_project;
          start_job(app);
        }
      }
      ImGui::Separator();
      if (ImGui::BeginMenu("Import"))
      {
        if (ImGui::MenuItem("Tileset..."))
        {
          open_file_dialog(app, FileAction::kLoadTileSet);
        }
        if (ImGui::MenuItem("WFC rules..."))
        {
          open_file_dialog(app, FileAction::kLoadWfc);
        }
        if (ImGui::MenuItem("Path graphs..."))
        {
          open_file_dialog(app, FileAction::kLoadPaths);
        }
        ImGui::EndMenu();
      }
      if (ImGui::BeginMenu("Export"))
      {
        if (ImGui::MenuItem("Tileset...", nullptr, false, app.tileset < app.project->tilesets.size()))
        {
          open_file_dialog(app, FileAction::kSaveTileSet);
        }
        if (ImGui::MenuItem("WFC rules..."))
        {
          open_file_dialog(app, FileAction::kSaveWfc);
        }
        if (ImGui::MenuItem("Path graphs..."))
        {
          open_file_dialog(app, FileAction::kSavePaths);
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Map as PNG..."))
        {
          open_file_dialog(app, FileAction::kExportPng);
        }
        if (ImGui::MenuItem("Mini-preview as PNG..."))
        {
          open_file_dialog(app, FileAction::kExportMinimap);
        }
        if (ImGui::MenuItem("Selected layer as PNG...", nullptr, false, app.layer < app.level->layers.size()))
        {
          open_file_dialog(app, FileAction::kExportLayerImage);
        }
        ImGui::EndMenu();
      }
      if constexpr (web::kAvailable)
      {
        ImGui::Separator();
        if (ImGui::MenuItem("Upload files..."))
        {
          web::request_upload(app.dialog.directory.c_str());
        }
      }
      else
      {
        ImGui::Separator();
        if (ImGui::MenuItem("Quit"))
        {
          request_exit(app);
        }
      }
      ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Edit"))
    {
      if (ImGui::MenuItem(format<96>("Undo %s", app.undo.undo_label()), "Ctrl+Z", false, app.undo.can_undo()))
      {
        undo(app);
      }
      if (ImGui::MenuItem(format<96>("Redo %s", app.undo.redo_label()), "Ctrl+Y", false, app.undo.can_redo()))
      {
        redo(app);
      }
      if (ImGui::MenuItem(
            format<64>("Deselect all tiles (%zu)", app.selection.count),
            "Ctrl+Shift+A",
            false,
            app.selection.count > 0 or app.group.active()))
      {
        app.selection.clear();
        app.group.clear();
      }
      ImGui::Separator();
      open_resize = ImGui::MenuItem("Resize level...");
      if (ImGui::MenuItem("Squash tile layers..."))
      {
        open_squash(app);
      }
      open_collision = ImGui::MenuItem("Refresh collision from tiles...") or open_collision;
      open_semantics = ImGui::MenuItem("Refresh semantics from tiles...") or open_semantics;
      if (ImGui::MenuItem("Derive materials from tiles"))
      {
        std::size_t m = level::find_layer(*app.level, level::LayerKind::kMaterial);
        if (m == app.level->layers.size())
        {
          m = level::add_layer(*app.level, level::LayerKind::kMaterial, "materials");
        }
        app.undo.snapshot(*app.level, m, "Derive materials");
        level::derive_materials(app.project->tilesets, *app.level, m, view_season(app));
        invalidate_layer(app, m);
        app.modified = true;
      }
      ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("View"))
    {
      ImGui::MenuItem("Grid", nullptr, &app.view.grid);
      ImGui::MenuItem("Objects", nullptr, &app.view.objects);
      ImGui::MenuItem("Season tint", nullptr, &app.view.tint);
      ImGui::MenuItem("Animate", nullptr, &app.view.animate);
      ImGui::SetItemTooltip(
        "Run the tile cycles of layers that animate (Layers > Animate), and flicker the lights that do.\n"
        "Off, every cell shows frame 0, which is what it holds, and every light is steady.");
      ImGui::MenuItem("Full snow", nullptr, &app.view.snow);
      ImGui::SetItemTooltip(
        "The ground under as much snow as its tiles let stay (Tile metadata > Snow mask).\n"
        "The game draws this much where the snow is deepest, and less of it, in patches, elsewhere.\n"
        "It leaves water bare, and draws what is z-sorted over the snow.");
      if (ImGui::BeginMenu("Ground parts"))
      {
        // The ground split out of a tile is drawn under it, so a correct split looks like nothing
        // happened. These are the two ways of seeing one: where it landed, and what is left
        // without it
        if (ImGui::MenuItem("Drawn", nullptr, app.view.split_parts == SplitParts::kDrawn))
        {
          app.view.split_parts = SplitParts::kDrawn;
        }
        ImGui::SetItemTooltip("Under the tiles they came from, as a game draws them beneath its objects.");
        if (ImGui::MenuItem("Coloured", nullptr, app.view.split_parts == SplitParts::kColoured))
        {
          app.view.split_parts = SplitParts::kColoured;
        }
        ImGui::SetItemTooltip("Coloured where they lie, so a split can be seen to have happened.");
        if (ImGui::MenuItem("Hidden", nullptr, app.view.split_parts == SplitParts::kHidden))
        {
          app.view.split_parts = SplitParts::kHidden;
        }
        ImGui::SetItemTooltip("Not drawn at all, leaving the half that stands up off the ground --\n"
                              "which is what a character standing there will be sorted against.");
        ImGui::EndMenu();
      }
      if (ImGui::MenuItem("Fit map", "F"))
      {
        app.view.fit = true;
      }
      ImGui::Separator();
      ImGui::MenuItem("Layers", nullptr, &app.panels.layers);
      ImGui::MenuItem("Tilesets", nullptr, &app.panels.tilesets);
      ImGui::MenuItem("Tile groups", nullptr, &app.panels.tile_groups);
      ImGui::MenuItem("Split ground", nullptr, &app.split.open);
      ImGui::MenuItem("Sprite sheets", nullptr, &app.sprite.open);
      ImGui::MenuItem("Sprite snow masks", nullptr, &app.sprite_mask.open);
      ImGui::SetItemTooltip("Where on the trees, houses and other things that stand still snow stays");
      ImGui::MenuItem("Object animations", nullptr, &app.animation.open);
      ImGui::MenuItem("Boxes and baselines", nullptr, &app.box.open);
      ImGui::SetItemTooltip("The collision box and baseline of many frames, of many animations, at once");
      ImGui::MenuItem("Game objects", nullptr, &app.game_object.open);
      ImGui::SetItemTooltip("The characters, items, trees, doors and lights placed in this project's levels");
      ImGui::MenuItem("Songs", nullptr, &app.song.open);
      ImGui::SetItemTooltip("Music and sounds, made here and played by the game");
      ImGui::MenuItem("Soundfonts", nullptr, &app.font_tool.open);
      ImGui::SetItemTooltip("Pick instruments from a big soundfont to make a small one");
      ImGui::MenuItem("Dialogues", nullptr, &app.dialogue.open);
      ImGui::SetItemTooltip("What characters say to each other, and what that depends on");
      ImGui::MenuItem("Behaviors", nullptr, &app.behavior.open);
      ImGui::SetItemTooltip("What objects do by themselves, and what has them do it");
      ImGui::MenuItem("Weather", nullptr, &app.weather.open);
      ImGui::SetItemTooltip("The full-screen effects this project draws, and the patterns a region follows");
      if constexpr (vcs_ui)
      {
        if (ImGui::MenuItem("Version control", nullptr, &app.version.open) and app.version.open)
        {
          app.version.stale = true;
        }
        ImGui::SetItemTooltip("The project folder's history, kept in git: commit, push and restore versions");
      }
      ImGui::MenuItem("Tile metadata", nullptr, &app.panels.tile_meta);
      ImGui::MenuItem("Catalogs & seasons", nullptr, &app.panels.catalogs);
      ImGui::MenuItem("Project", nullptr, &app.panels.project);
      ImGui::MenuItem("Generate", nullptr, &app.panels.generate);
      ImGui::MenuItem("Tile adjacency rules", nullptr, &app.panels.adjacency);
      if (kWfcUi)
      {
        // The neighbor editor edits the WFC adjacencies alone, which are held back for now
        ImGui::MenuItem("Tile neighbors", nullptr, &app.panels.neighbors);
      }
      ImGui::MenuItem("Objects & paths", nullptr, &app.panels.objects);
      // The properties of the selected object are a window rather than a block under the Objects
      // panel's lists, so there has to be a way to it that is not a double-click on a row
      ImGui::MenuItem("Object properties", nullptr, &app.properties_window);
      ImGui::MenuItem("Mini-preview", nullptr, &app.panels.minimap);
      ImGui::MenuItem("Log", nullptr, &app.panels.log);
      ImGui::MenuItem("Style editor", nullptr, &app.panels.style);
      ImGui::MenuItem("ImGui demo", nullptr, &app.panels.demo);
      ImGui::Separator();
      if (ImGui::MenuItem("Reset layout"))
      {
        app.layout.reset = true;
      }
      ImGui::SetItemTooltip("Dock the windows where a first run puts them, and open only the ones open by default.\n"
                            "Where each window is and which are open is otherwise kept between sessions.");
      ImGui::EndMenu();
    }
    // Season selector, right of the menus
    ImGui::Separator();
    ImGui::SetNextItemWidth(140.0F);
    const auto& seasons = app.project->seasons;
    app.view.season = std::min(app.view.season, seasons.size() - 1);
    if (ImGui::BeginCombo("##season", seasons[app.view.season].name.c_str()))
    {
      for (std::size_t i = 0; i < seasons.size(); ++i)
      {
        if (ImGui::Selectable(seasons[i].name.c_str(), i == app.view.season))
        {
          app.view.season = i;
          invalidate_view(app);
        }
      }
      ImGui::EndCombo();
    }
    ImGui::TextDisabled(
      "%s | %dx%d | undo %zu | %s",
      app.level->settings.name.c_str(),
      app.level->settings.extents.width,
      app.level->settings.extents.height,
      app.undo.size(),
      memory::is_valid(app.memory.documents[0]) ? format<64>("doc %zu MiB", app.level->arena->utilized >> 20) : "");
    ImGui::EndMainMenuBar();
  }
  if (ImGui::GetIO().KeyCtrl and ImGui::IsKeyPressed(ImGuiKey_N) and !ImGui::GetIO().WantTextInput)
  {
    open_new = true;
  }
  new_level_popup(app, open_new);
  resize_popup(app, open_resize);
  collision_popup(app, open_collision);
  semantics_popup(app, open_semantics);
  squash_popup(app);
}

/// Opaque pixels of one tile of the chosen tileset's decoded atlas (the scripted session's check
/// that a split moves pixels rather than copying or dropping them)
std::size_t smoke_opaque_pixels(const App& app, level::TileIndex tile)
{
  const project::Project& pr = *app.project;
  if (app.tileset >= pr.tilesets.size())
  {
    return 0;
  }
  const image::Image& atlas = app.assets.images[app.tileset];
  if (atlas.empty())
  {
    return 0;
  }
  const level::TileRect r = level::tile_rect(pr.tilesets[app.tileset].slice, atlas.width, atlas.height, tile);
  std::size_t count = 0;
  for (int y = r.y; y < r.y + r.height and y < atlas.height; ++y)
  {
    for (int x = r.x; x < r.x + r.width and x < atlas.width; ++x)
    {
      count += (atlas.at(x, y).a > 0) ? 1 : 0;
    }
  }
  return count;
}

/// The first scripted step after the version control ones, which a machine without git skips to
constexpr int kSmokeAfterVersionControl = 108;

/// Chooses the audio file <code>name</code>, made for it outside the project, and answers the prompt with a copy,
/// which should go to <code>destination</code>
void copy_in_sound(App& app, FileAction action, const char* name, std::string_view destination)
{
  report(app, file::write(name, name, std::strlen(name)));
  file_action(app, action, name);
  const PendingImport pending = app.pending_import;
  app.pending_import = PendingImport{};
  if (pending.action != action or pending.plan.destination != destination)
  {
    report(app, Status::error(format<200>("'%s' was not going to be copied into the project", name)));
    return;
  }
  report(app, project::apply_copy(app.project->root.view(), pending.plan, pending.source.view(), app.memory.frame));
  apply_import(app, pending.action, pending.plan.destination.view());
}

/// The id of the "Sounds" node of material <code>id</code> in the catalogs panel, whose window's is <code>window</code>
ImGuiID material_sounds_id(ImGuiID window, level::MaterialId id)
{
  const int row = id;
  return ImHashStr("sounds", 0, ImHashData(&row, sizeof(row), ImHashStr("Materials", 0, window)));
}

/// The child <code>name</code> of a window, or nullptr if that is not on screen
ImGuiWindow* smoke_child(const char* window_name, const char* name)
{
  ImGuiWindow* const window = ImGui::FindWindowByName(window_name);
  for (int i = 0; window != nullptr and window->Active and i < window->DC.ChildWindows.Size; ++i)
  {
    ImGuiWindow* const child = window->DC.ChildWindows[i];
    if (child->ChildId == window->GetID(name))
    {
      return child;
    }
  }
  return nullptr;
}

/// Whether all of a rectangle of the image that <code>view</code> scrolls over is in view, at <code>zoom</code>
bool smoke_in_view(const ImGuiWindow& view, const level::PixelRect& r, float zoom)
{
  const ImVec2 from{
    view.DC.CursorStartPos.x + static_cast<float>(r.x) * zoom,
    view.DC.CursorStartPos.y + static_cast<float>(r.y) * zoom};
  const ImVec2 to{from.x + static_cast<float>(r.w) * zoom, from.y + static_cast<float>(r.h) * zoom};
  return view.InnerRect.Contains(ImRect{from, to});
}

/**
 * @brief Drags the left button over the atlas of the Sprite sheets window, from one of its pixels to another
 *
 * All of it goes in at once and ImGui spreads it over the next two frames, so a real cursor over the window,
 * which the platform reports after it, comes too late to take part.
 */
void smoke_drag_on_atlas(App& app, int from_x, int from_y, int to_x, int to_y)
{
  const ImGuiWindow* const atlas = smoke_child("Sprite sheets", "##atlas");
  if (atlas == nullptr)
  {
    report(app, Status::error("the atlas of the Sprite sheets window is not on screen"));
    return;
  }
  const auto post = [&](int x, int y) {
    // The middle of the pixel
    ImGui::GetIO().AddMousePosEvent(
      atlas->DC.CursorStartPos.x + (static_cast<float>(x) + 0.5F) * app.sprite.zoom,
      atlas->DC.CursorStartPos.y + (static_cast<float>(y) + 0.5F) * app.sprite.zoom);
  };
  post(from_x, from_y);
  ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, true);
  post(to_x, to_y);
  ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
}

/// Drags over the piano roll the same way, from the one tick and pitch to the other
void smoke_drag_on_roll(App& app, float from_tick, int from_pitch, float to_tick, int to_pitch)
{
  const PianoRoll& r = app.song.roll;
  const auto post = [&r](float tick, int pitch) {
    ImGui::GetIO().AddMousePosEvent(
      r.origin_x + (tick - r.left) * r.beat_width / static_cast<float>(sound::kTicksPerBeat),
      r.origin_y + (r.top - static_cast<float>(pitch) - 0.5F) * r.row_height);
  };
  post(from_tick, from_pitch);
  ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, true);
  post(to_tick, to_pitch);
  ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
}

/// Clicks in the lane with a curve, where a parameter is so far from the least to the most it can be; or drags from
/// there
void smoke_drag_on_curve(App& app, ImVec2 from, ImVec2 to, ImGuiMouseButton button)
{
  const SongWindow& w = app.song;
  const auto post = [&w](ImVec2 at) {
    ImGui::GetIO().AddMousePosEvent(
      w.curve.origin_x + (at.x - w.roll.left) * w.roll.beat_width / static_cast<float>(sound::kTicksPerBeat),
      std::lerp(w.curve.bottom, w.curve.top, at.y));
  };
  post(from);
  ImGui::GetIO().AddMouseButtonEvent(button, true);
  post(to);
  ImGui::GetIO().AddMouseButtonEvent(button, false);
}

/// The points of the curve that the speaker's level has in the scene shown
std::span<const sound::CurvePoint> smoke_level_curve(const App& app)
{
  const SongWindow& w = app.song;
  const sound::ParamCurve* const curve = sound::find_curve(w.song, w.scene, w.curve.element, sound::speaker::kGain);
  return (curve == nullptr) ? std::span<const sound::CurvePoint>{} : sound::points_of(w.song, *curve);
}

/// Presses the button of a soundfont's row in the Project panel, as of the next frame
void smoke_remove_soundfont(const char* stored)
{
  if (ImGuiWindow* const win = ImGui::FindWindowByName("Project"); win != nullptr)
  {
    ImGui::ActivateItemByID(ImHashStr("x##delete", 0, ImHashStr(stored, 0, win->GetID("soundfonts"))));
  }
}

/// Presses what a row of the Soundfonts window has, as of the next frame
void smoke_font_row(int preset, const char* item)
{
  if (const ImGuiWindow* const win = ImGui::FindWindowByName("Soundfonts"); win != nullptr)
  {
    const ImGuiID table = ImHashStr("##presets", 0, win->ID);
    ImGui::ActivateItemByID(ImHashStr(item, 0, ImHashData(&preset, sizeof(preset), table)));
  }
}

void smoke_press(ImGuiKey key, bool ctrl)
{
  ImGuiIO& io = ImGui::GetIO();
  if (ctrl)
  {
    io.AddKeyEvent(ImGuiMod_Ctrl, true);
  }
  io.AddKeyEvent(key, true);
  io.AddKeyEvent(key, false);
  if (ctrl)
  {
    io.AddKeyEvent(ImGuiMod_Ctrl, false);
  }
}

/// A cell for the smoke test to change, of the collision layer that every new level has
std::uint8_t& smoke_first_wall(level::Level& level)
{
  const std::size_t layer = level::find_layer(level, level::LayerKind::kCollision);
  LVL_ASSERT_LT(layer, level.layers.size());
  return level::plane<level::MaskGrid>(level.layers[layer]).at(0, 0);
}

/// True if what has changed since the last version is the new member level and nothing else: its JSON, and the
/// files of its cells, the one it had and the one that it has
bool smoke_only_level_changed(const vcs::Snapshot& s)
{
  bool level = false;
  std::size_t cells = 0;
  for (std::size_t i = 0; i < s.change_count; ++i)
  {
    const std::string_view path = s.changes[i].path.view();
    const bool is_cells = path.substr(0, 17) == "levels/smoke_new." and
      file::extension(s.changes[i].path.c_str()) == std::string_view{".grid"};
    level = level or path == "levels/smoke_new.json";
    // One taking the place of the other may be told as a rename
    cells += is_cells ? (s.changes[i].from.empty() ? 1 : 2) : 0;
    if (!is_cells and path != "levels/smoke_new.json")
    {
      return false;
    }
  }
  return level and cells == 2;
}

/// The loudest there is in the next second of whatever is playing
float smoke_listen(App& app)
{
  memory::Scope scope{app.memory.frame};
  constexpr std::size_t kSamples = 2UL * sound::kSampleRate;
  const std::span<float> heard{memory::allocate<float>(app.memory.frame, kSamples, 0.0F), kSamples};
  audio::render(*app.sound.output, heard);
  float peak = 0.0F;
  for (const float s : heard)
  {
    peak = std::max(peak, std::abs(s));
  }
  return peak;
}

/// The only note of the clip that is shown, or an error if it has another number of them
sound::Note smoke_only_note(App& app, const char* after)
{
  const SongWindow& w = app.song;
  const auto notes =
    (w.notes < w.song.element_count) ? sound::notes_of(w.song, w.scene, w.notes) : std::span<const sound::Note>{};
  if (notes.size() != 1)
  {
    report(app, Status::error("there are %zu notes in the piano roll after %s, and not one", notes.size(), after));
    return {};
  }
  return notes[0];
}

/// The middle of what the viewport shows, in cells
ImVec2 smoke_map_middle(const App& app)
{
  const View& v = app.view;
  return ImVec2{v.x + v.canvas_w * 0.5F / v.cell_pixels, v.y + v.canvas_h * 0.5F / v.cell_pixels};
}

/// Clicks the right button in the middle of the viewport: pressed in the next frame, let go of in the one after
void smoke_right_click_map(const App& app)
{
  const View& v = app.view;
  ImGui::GetIO().AddMousePosEvent(v.canvas_x + v.canvas_w * 0.5F, v.canvas_y + v.canvas_h * 0.5F);
  ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, true);
  ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, false);
}

/// Drags over the canvas of the open dialogue or behavior, from the one place on the screen to the other, or clicks
/// where they are the same
void smoke_drag_on_canvas(ImVec2 from, ImVec2 to, ImGuiMouseButton button)
{
  ImGui::GetIO().AddMousePosEvent(from.x, from.y);
  ImGui::GetIO().AddMouseButtonEvent(button, true);
  ImGui::GetIO().AddMousePosEvent(to.x, to.y);
  ImGui::GetIO().AddMouseButtonEvent(button, false);
}

/// One scripted action per idle frame (see App::smoke); closes the editor when done
void smoke(App& app)
{
  if (!std::holds_alternative<std::monostate>(app.job) or app.frame_count < 5)
  {
    return;
  }
  if (app.show_error or ImGui::IsPopupOpen("Error"))
  {
    LVL_LOG_ERROR() << "Smoke test failed at step " << app.smoke_step;
    app.smoke = false;
    request_exit(app, true);
    return;
  }
  const int step = app.smoke_step++;
  LVL_LOG_INFO() << "Smoke step " << step;
  switch (step)
  {
  case 0:
    // Started with nothing named, so the start-up prompt should be up. It is a modal, but it stops
    // nothing: the scripted session answers it the way a user would who wants no project yet, by
    // going on to make a level. The prompt is drawn and dismissed through the same code a click
    // takes, which is the point of checking it here rather than skipping it in scripted runs
    if (!app.welcome)
    {
      report(app, Status::error("the start-up prompt did not come up with nothing on the command line"));
    }
    demo_level(app);
    if (app.welcome)
    {
      report(app, Status::error("the start-up prompt stayed up after a level was made"));
    }
    break;
  case 1:
    start_heightmap(app);
    break;
  case 2:
    app.generators.watershed.erosion.droplets = 2000;
    app.generators.watershed.iterations = 2;
    start_watershed(app);
    break;
  case 3: {
    // Water-shedding should have left beds several cells across rather than one-cell cracks. The
    // widths come from the generator's own defaults, so this is what checks that the path a user
    // takes still asks for them
    const std::size_t water = level::find_layer(*app.level, level::LayerKind::kWater);
    if (water >= app.level->layers.size())
    {
      report(app, Status::error("water-shedding left no water layer"));
      break;
    }
    const auto& wet = level::plane<level::ScalarGrid>(app.level->layers[water]);
    constexpr float kWet = 1e-4F;
    bool wide = false;
    for (int y = 1; y + 1 < wet.height() and !wide; ++y)
    {
      for (int x = 1; x + 1 < wet.width() and !wide; ++x)
      {
        wide = wet.at(x, y) > kWet and
          ((wet.at(x - 1, y) > kWet and wet.at(x + 1, y) > kWet) or
           (wet.at(x, y - 1) > kWet and wet.at(x, y + 1) > kWet));
      }
    }
    if (!wide)
    {
      report(app, Status::error("water-shedding left no river wider than one cell"));
    }
    start_wfc(app, 1);
    break;
  }
  case 4:
    // Undo the WFC run, then redo it
    if (!app.undo.can_undo())
    {
      report(app, Status::error("nothing to undo after generating"));
      break;
    }
    undo(app);
    redo(app);
    break;
  case 5:
    file_action(app, FileAction::kSaveLevel, "smoke.json");
    break;
  case 6:
    file_action(app, FileAction::kSaveLevel, "smoke.lvlb");
    break;
  case 7:
    file_action(app, FileAction::kOpenLevel, "smoke.lvlb");
    break;
  case 8:
    file_action(app, FileAction::kExportPng, "smoke.png");
    break;
  case 9:
    file_action(app, FileAction::kExportMinimap, "smoke_preview.png");
    break;
  case 10:
    file_action(app, FileAction::kSaveTileSet, "smoke.tileset.json");
    break;
  case 11:
    file_action(app, FileAction::kSaveWfc, "smoke.wfc.json");
    break;
  case 12:
    file_action(app, FileAction::kSavePaths, "smoke.paths.lvlb");
    break;
  case 13:
    // Style profile round trip: save a modified light style, reset, load it back
    app.panels.style = true;
    {
      style::Profile light;
      style::apply(style::Preset::kLight, light);
      light.style.FrameRounding = 5.0F;
      style::activate(light);
    }
    file_action(app, FileAction::kSaveStyle, "smoke.style.json");
    style::activate(app.style_reference);
    style::apply(style::Preset::kDark, app.style_reference);
    style::activate(app.style_reference);
    file_action(app, FileAction::kLoadStyle, "smoke.style.json");
    if (ImGui::GetStyle().FrameRounding != 5.0F)
    {
      report(app, Status::error("style profile did not round-trip"));
    }
    break;
  case 15:
    // The file dialog (ImGuiFileDialog) opens and draws for a frame, then is closed
    open_file_dialog(app, FileAction::kOpenLevel);
    break;
  case 16:
    if (!file_dialog_open())
    {
      report(app, Status::error("the file dialog did not open"));
    }
    close_file_dialog(app);
    break;
  case 17:
    // The adjacency rules window draws for a frame; corner rules are derived from the sides. The
    // neighbor editor is only shown while the WFC UI is (kWfcUi), so the window follows the flag.
    app.panels.adjacency = true;
    app.panels.neighbors = kWfcUi;
    rule_set(app).wfc.diagonals = true;
    level::derive_diagonals(rule_set(app).wfc, app.memory.frame);
    if (level::diagonal_count(rule_set(app).wfc) == 0)
    {
      report(app, Status::error("no corner rules were derived"));
    }
    break;
  case 18:
    // WFC with 8-way adjacency
    start_wfc(app, 1);
    break;
  case 14: {
    // Deletes (confirmed, as with Shift+click): a material and a semantic type in use, a portal, a graph
    level::Level& lv = *app.level;
    project::Project& pr = *app.project;
    const auto material = std::min<std::size_t>(project::intern_material(pr, "snow"), pr.materials.size() - 1);
    app.pending_delete =
      PendingDelete{.kind = DeleteKind::kMaterial, .index = material, .what = "material 'snow'", .confirmed = true};
    process_deletes(app);
    const auto semantic = project::intern_semantic(pr, "tunnel");
    app.pending_delete = PendingDelete{
      .kind = DeleteKind::kSemantic, .index = semantic, .what = "semantic type 'tunnel'", .confirmed = true};
    process_deletes(app);
    app.pending_delete = PendingDelete{
      .kind = DeleteKind::kObject,
      .entity = level::find_portal(lv.registry, "east_exit"),
      .what = "portal",
      .confirmed = true};
    process_deletes(app);
    if (!lv.graphs.empty())
    {
      app.pending_delete = PendingDelete{.kind = DeleteKind::kGraph, .index = 0, .what = "graph", .confirmed = true};
      process_deletes(app);
    }
    if (
      level::find_portal(lv.registry, "east_exit") != level::kNullEntity or !lv.graphs.empty() or
      !lv.registry.view<level::PathNode>().empty())
    {
      report(app, Status::error("deletes did not apply"));
    }
    // Removal retires the entry rather than erasing it, so the name is still there and the id
    // after it has not moved. It does not survive the level reopen in step 22: a standalone file is
    // the whole source of the project it is read into, and retirement is the manifest's to carry.
    if (!pr.materials[material].retired or !pr.semantics[semantic].retired)
    {
      report(app, Status::error("deleting a catalog entry did not retire it"));
    }
    if (!project::needs_compaction(pr))
    {
      report(app, Status::error("the project does not report that it has something to compact"));
    }
    break;
  }
  case 19: {
    // A batch metadata edit over a palette selection (which the tile panel then draws)
    level::TileSet& ts = app.project->tilesets[app.tileset];
    app.selection.retarget(app.tileset);
    app.selection.clear();
    for (std::size_t t = 0; t < std::min<std::size_t>(4, ts.tiles.size()); ++t)
    {
      app.selection.set(static_cast<level::TileIndex>(t), true);
    }
    app.batch = level::TileEdit{
      .set_collision = true,
      .collision = level::collision::kSolid,
      .set_beneath = true,
      .beneath = true,
      .set_property = true,
      .property_key = "batch",
      .property_value = "yes"};
    const auto tiles = selected_tiles(app, app.memory.frame);
    if (level::apply_edit(ts, app.batch, tiles.data(), tiles.size()) != app.selection.count)
    {
      report(app, Status::error("the batch edit did not reach every selected tile"));
    }
    for (const level::TileIndex t : tiles)
    {
      if (
        ts.tiles[t].collision != level::collision::kSolid or !ts.tiles[t].beneath or
        level::find_property(ts, t, "batch") == nullptr)
      {
        report(app, Status::error("the batch edit did not apply"));
      }
    }
    break;
  }
  case 20: {
    // WFC rules from the palette layout: the three tiles may only meet as the palette lays them out
    level::WfcRules& rules = rule_set(app).wfc;
    const level::Extents grid = palette_grid(app, app.tileset);
    app.selection.retarget(app.tileset);
    app.selection.clear();
    for (int x = 0; x < std::min(3, grid.width); ++x)
    {
      app.selection.set(static_cast<level::TileIndex>(x), true);
    }
    app.generators.wfc_layout = level::LayoutMode::kExclusive;
    level::Grid<level::TileRef> layout{app.memory.frame};
    if (!palette_layout(app, layout))
    {
      report(app, Status::error("the palette selection has no layout"));
      break;
    }
    if (level::constrain_from_layout(rules, layout, app.generators.wfc_layout, app.memory.frame) == 0)
    {
      report(app, Status::error("no rules came from the palette layout"));
      break;
    }
    const auto tileset = static_cast<level::TileSetId>(app.tileset);
    const auto first = level::find_tile(rules, level::TileRef{tileset, 0});
    const auto second = level::find_tile(rules, level::TileRef{tileset, 1});
    if (!level::allowed(rules, first, second, level::Direction::kEast))
    {
      report(app, Status::error("the palette layout did not allow its own neighbors"));
    }
    // The same selection, as a batch edit of those rule tiles' constraints
    app.wfc_batch = level::WfcTileEdit{.set_weight = true, .weight = 2.5F};
    const auto rule_tiles = selected_rule_tiles(app, app.memory.frame);
    if (level::apply_edit(rules, app.wfc_batch, rule_tiles.data(), rule_tiles.size()) < 2)
    {
      report(app, Status::error("the batch constraints reached fewer than two rule tiles"));
    }
    for (const level::WfcTileId id : rule_tiles)
    {
      if (rules.tiles[id].weight != 2.5F)
      {
        report(app, Status::error("the batch constraints did not apply"));
      }
    }
    // Deselect all (Edit > Deselect all tiles, Ctrl+Shift+A): the batch sections go back to their hints
    app.selection.clear();
    if (selection_size(app) != 0 or !selected_rule_tiles(app, app.memory.frame).empty())
    {
      report(app, Status::error("deselecting all left tiles selected"));
    }
    break;
  }
  case 21: {
    // A multi-tile paint stamp: the selected tiles keep their relative positions in the palette
    app.selection.retarget(app.tileset);
    app.selection.clear();
    const level::Extents palette = palette_grid(app, app.tileset);
    if (palette.width < 2 or palette.height < 2)
    {
      report(app, Status::error("the demo palette is too small for a multi-tile stamp"));
      break;
    }
    const auto columns = static_cast<level::TileIndex>(palette.width);
    for (const level::TileIndex tile : {level::TileIndex{0}, level::TileIndex{1}, columns})
    {
      app.selection.set(tile, true);
    }
    level::Grid<level::TileRef> stamp{app.memory.frame};
    const level::Extents footprint = stamp_extents(app);
    if (!paint_stamp(app, stamp) or stamp.extents != level::Extents{2, 2} or footprint != stamp.extents)
    {
      report(app, Status::error("the palette selection did not become a 2x2 paint stamp"));
      break;
    }
    const auto tileset = static_cast<level::TileSetId>(app.tileset);
    if (
      stamp.at(0, 0) != level::TileRef{tileset, 0} or stamp.at(1, 0) != level::TileRef{tileset, 1} or
      stamp.at(0, 1) != level::TileRef{tileset, columns} or !stamp.at(1, 1).empty())
    {
      report(app, Status::error("the paint stamp does not hold the selection's layout"));
    }
    app.selection.clear();
    break;
  }
  case 22: {
    // The recent levels: the saves and the load above left their paths in the list, newest first,
    // and the newest one opens again from it (as File > Open recent does)
    load_recent_files(app);
    if (app.recent.count < 2 or app.recent.paths[0] != std::string_view{"smoke.lvlb"})
    {
      report(app, Status::error("the recent levels did not record the smoke test's files"));
      break;
    }
    const Path newest = app.recent.paths[0];
    file_action(app, FileAction::kOpenLevel, newest.c_str());
    break;
  }
  case 23: {
    // Auto-tiled painting from a terrain: the adjacency rules window's auto-tiling tab, a terrain
    // taken from a 3x3 palette block, and one painted cell laying down the whole nine-slice
    level::Level& lv = *app.level;
    project::Project& pr = *app.project;
    app.tool = Tool::kAutoTile;
    app.panels.adjacency = true;
    app.rules_mode = RulesMode::kAutoTile;
    const std::size_t layer = 1;
    if (layer >= lv.layers.size() or lv.layers[layer].kind != level::LayerKind::kTiles)
    {
      report(app, Status::error("the demo level has no tile layer to auto-tile"));
      break;
    }
    app.layer = layer;
    const level::Extents palette = palette_grid(app, app.tileset);
    if (palette.width < 3 or palette.height < 3)
    {
      report(app, Status::error("the demo palette is too small for a nine-slice"));
      break;
    }
    // The whole thirteen-tile set in one selection: the 3x3 nine-slice at the palette's top-left
    // corner, and a 2x2 block of inner corners beside it
    if (palette.width < 6)
    {
      report(app, Status::error("the demo palette is too narrow for a nine-slice and inner corners"));
      break;
    }
    app.selection.retarget(app.tileset);
    app.selection.clear();
    for (int y = 0; y < 3; ++y)
    {
      for (int x = 0; x < 3; ++x)
      {
        app.selection.set(static_cast<level::TileIndex>(y * palette.width + x), true);
      }
    }
    for (int y = 0; y < 2; ++y)
    {
      for (int x = 4; x < 6; ++x)
      {
        app.selection.set(static_cast<level::TileIndex>(y * palette.width + x), true);
      }
    }
    level::Grid<level::TileRef> layout{app.memory.frame};
    if (!palette_layout(app, layout) or layout.extents != level::Extents{6, 3})
    {
      report(app, Status::error("the palette selection is not the two blocks"));
      break;
    }
    level::AutoTerrain& terrain =
      rule_set(app).auto_tiles.terrains[add_terrain(rule_set(app).auto_tiles, *pr.arena, "demo_path")];
    app.terrain = level::find_terrain(rule_set(app).auto_tiles, "demo_path");
    if (take_terrain_layout(app, terrain, layout) != 13)
    {
      report(app, Status::error("the terrain did not take all thirteen tiles of the palette selection"));
      break;
    }
    // The inner corners came from the 2x2 block, not the nine-slice
    const auto inner =
      static_cast<level::NeighborMask>(level::kAllNeighbors & ~level::mask_of(level::Direction::kSouthEast));
    if (
      level::resolve(terrain, inner) !=
      level::TileRef{static_cast<level::TileSetId>(app.tileset), static_cast<level::TileIndex>(palette.width + 5)})
    {
      report(app, Status::error("the inner corner did not come from the 2x2 block"));
      break;
    }
    // The tab's toggles: a whole 5x3 rectangle dragged over inner corners on the left of the
    // nine-slice, lined up with its bottom and facing in, read through the call the tab's button makes. Into a terrain
    // of its own, so the one painted below is untouched
    {
      app.selection.clear();
      for (int y = 0; y < 3; ++y)
      {
        for (int x = 0; x < 5; ++x)
        {
          app.selection.set(static_cast<level::TileIndex>(y * palette.width + x), true);
        }
      }
      level::Grid<level::TileRef> rect{app.memory.frame};
      level::AutoTerrain toggled{app.memory.frame};
      app.terrain_layout = level::AutoTileArrangement{
        .inner_side = level::InnerCornerSide::kLeft,
        .facing = level::InnerCornerFacing::kIn,
        .align = level::InnerCornerAlign::kEnd};
      const bool read = palette_layout(app, rect) and take_terrain_layout(app, toggled, rect) == 15;
      app.terrain_layout = level::AutoTileArrangement{};
      const auto at = [&](int x, int y) {
        return level::TileRef{
          static_cast<level::TileSetId>(app.tileset), static_cast<level::TileIndex>(y * palette.width + x)};
      };
      const auto nw_corner = static_cast<level::NeighborMask>(
        level::mask_of(level::Direction::kEast) | level::mask_of(level::Direction::kSouth) |
        level::mask_of(level::Direction::kSouthEast));
      const auto hole_se =
        static_cast<level::NeighborMask>(level::kAllNeighbors & ~level::mask_of(level::Direction::kSouthEast));
      const level::AutoVariant* corner = level::find_variant(toggled, nw_corner);
      const level::AutoVariant* hole = level::find_variant(toggled, hole_se);
      if (!read or corner == nullptr or corner->tile != at(2, 0) or hole == nullptr or hole->tile != at(0, 1))
      {
        report(app, Status::error("the inner-corner toggles did not change how the palette block was read"));
        break;
      }
    }
    app.selection.clear();

    auto& grid = level::plane<level::TileGrid>(lv.layers[layer]);
    const auto tileset = static_cast<level::TileSetId>(app.tileset);
    const auto background =
      level::TileRef{tileset, static_cast<level::TileIndex>(pr.tilesets[app.tileset].tiles.size() - 1)};
    grid.fill(background);
    app.paint.tile = level::resolve(terrain, level::kAllNeighbors);
    if (level::terrain_of(rule_set(app).auto_tiles, app.paint.tile) != app.terrain)
    {
      report(app, Status::error("the terrain's middle tile does not belong to it"));
      break;
    }
    const level::Cell painted{grid.width() / 2, grid.height() / 2};
    // Through the same entry point the Auto tool's strokes use, so the dispatch is covered too
    app.tool = Tool::kAutoTile;
    auto_tile_stroke(app, layer, &painted, 1);
    const AutoTileStatus& result = app.auto_tile_status;
    if (!result.terrain or result.name != terrain.name)
    {
      report(app, Status::error("the Auto tool did not paint with the tile's terrain"));
      break;
    }
    if (result.trouble != 0 or result.cells != 9)
    {
      report(app, Status::error("painting one cell of the terrain did not tile the ring around it"));
      break;
    }
    for (int y = 0; y < 3; ++y)
    {
      for (int x = 0; x < 3; ++x)
      {
        // The ring is the nine-slice block (the inner corners sit where the terrain wraps, which
        // one painted cell never does)
        if (grid.at(painted.x - 1 + x, painted.y - 1 + y) != layout.at(x, y))
        {
          report(app, Status::error("the terrain's border does not match the palette block it came from"));
        }
      }
    }
    // A tile of no terrain leaves the Auto tool with only the WFC fallback
    app.paint.tile = background;
    if (auto_tile_terrain(app) != level::kNoTerrain)
    {
      report(app, Status::error("the background tile should belong to no terrain"));
    }
    break;
  }
  case 24: {
    // A masked fill: the selected tiles scattered over the cells a height band lets through
    level::Level& lv = *app.level;
    const std::size_t tiles_layer = level::find_layer(lv, level::LayerKind::kTiles);
    const std::size_t height_layer = level::find_layer(lv, level::LayerKind::kHeight);
    if (tiles_layer == lv.layers.size() or height_layer == lv.layers.size())
    {
      report(app, Status::error("the smoke level has no tile or height layer to fill"));
      break;
    }
    const auto& height = level::plane<level::ScalarGrid>(lv.layers[height_layer]);
    auto& grid = level::plane<level::TileGrid>(lv.layers[tiles_layer]);
    float lo = height.values[0];
    float hi = height.values[0];
    for (const float v : height.values)
    {
      lo = std::min(lo, v);
      hi = std::max(hi, v);
    }
    if (!(hi > lo))
    {
      report(app, Status::error("the smoke level's heightmap is flat, so a band cannot be tested"));
      break;
    }
    // The lower half of the range, so some cells are inside the band and some are not
    Generators& g = app.generators;
    g.fill_use_band = true;
    g.fill_use_id = false;
    g.fill_only_empty = false;
    g.fill_scatter = true;
    g.fill_region = false;
    g.fill_band_layer = height_layer;
    g.fill_lo = lo;
    g.fill_hi = lo + (hi - lo) * 0.5F;

    // Three tiles of the palette, as a ctrl+click selection
    app.selection.retarget(app.tileset);
    app.selection.clear();
    for (const level::TileIndex tile : {level::TileIndex{0}, level::TileIndex{1}, level::TileIndex{2}})
    {
      app.selection.set(tile, true);
    }
    const auto tileset = static_cast<level::TileSetId>(app.tileset);
    memory::Scope fill_scope{app.memory.frame};
    auto before = memory::make_vector<level::TileRef>(app.memory.frame);
    before.assign(grid.values.begin(), grid.values.end());
    const level::TileRef chosen[3] = {
      level::TileRef{tileset, 0}, level::TileRef{tileset, 1}, level::TileRef{tileset, 2}};
    apply_fill(app, tiles_layer, chosen, nullptr, 3);
    const procgen::FillResult result = g.fill_result;
    if (result.matched == 0 or result.matched == grid.values.size())
    {
      report(app, Status::error("the height band matched every cell or none, so it masked nothing"));
      break;
    }
    // Every cell in the band holds one of the three, and every cell outside it is untouched
    std::size_t seen[3] = {0, 0, 0};
    for (std::size_t i = 0; i < grid.values.size(); ++i)
    {
      const bool inside = (height.values[i] >= g.fill_lo and height.values[i] <= g.fill_hi);
      if (!inside)
      {
        if (grid.values[i] != before[i])
        {
          report(app, Status::error("the fill wrote outside its height band"));
          break;
        }
        continue;
      }
      std::size_t which = 3;
      for (std::size_t t = 0; t < 3; ++t)
      {
        which = (grid.values[i] == chosen[t]) ? t : which;
      }
      if (which == 3)
      {
        report(app, Status::error("a cell inside the height band did not take one of the selected tiles"));
        break;
      }
      ++seen[which];
    }
    if (seen[0] == 0 or seen[1] == 0 or seen[2] == 0)
    {
      report(app, Status::error("the fill did not scatter all three of the selected tiles"));
      break;
    }
    // Running it again writes the same tiles, so the scatter stays put
    apply_fill(app, tiles_layer, chosen, nullptr, 3);
    if (g.fill_result.changed != 0)
    {
      report(app, Status::error("filling again moved the scattered tiles"));
    }
    // Weights change the shares: the first tile is asked for four times as much as the others
    const float weights[3] = {4.0F, 1.0F, 1.0F};
    apply_fill(app, tiles_layer, chosen, weights, 3);
    std::size_t weighted[3] = {0, 0, 0};
    for (std::size_t i = 0; i < grid.values.size(); ++i)
    {
      if (height.values[i] < g.fill_lo or height.values[i] > g.fill_hi)
      {
        continue;
      }
      for (std::size_t t = 0; t < 3; ++t)
      {
        weighted[t] += (grid.values[i] == chosen[t]) ? 1U : 0U;
      }
    }
    if (weighted[0] + weighted[1] + weighted[2] != result.matched)
    {
      report(app, Status::error("a weighted fill left cells of the band without one of the selected tiles"));
      break;
    }
    if (weighted[0] <= weighted[1] + weighted[2] or weighted[1] == 0 or weighted[2] == 0)
    {
      report(app, Status::error("the scatter weights did not change the shares"));
      break;
    }
    // A weight of zero keeps a tile out altogether
    const float without[3] = {1.0F, 0.0F, 1.0F};
    apply_fill(app, tiles_layer, chosen, without, 3);
    for (std::size_t i = 0; i < grid.values.size(); ++i)
    {
      const bool inside = (height.values[i] >= g.fill_lo and height.values[i] <= g.fill_hi);
      if (inside and grid.values[i] == chosen[1])
      {
        report(app, Status::error("a tile of weight zero was still scattered"));
        break;
      }
    }

    // With the scatter off, one tile covers the band instead
    g.fill_scatter = false;
    apply_fill(app, tiles_layer, chosen, nullptr, 1);
    for (std::size_t i = 0; i < grid.values.size(); ++i)
    {
      const bool inside = (height.values[i] >= g.fill_lo and height.values[i] <= g.fill_hi);
      if (inside and grid.values[i] != chosen[0])
      {
        report(app, Status::error("an unscattered fill did not use the first selected tile"));
        break;
      }
    }
    app.selection.clear();
    break;
  }
  case 25: {
    // Height steps: the heightmap cut into levels, tidied, and the cliffs between them drawn --
    // each terrace onto its own tile layer, since a cliff tile is transparent where the terrace
    // below shows through it
    level::Level& lv = *app.level;
    Generators& g = app.generators;
    const std::size_t height_layer = level::find_layer(lv, level::LayerKind::kHeight);
    const std::size_t collision_layer = level::find_layer(lv, level::LayerKind::kCollision);
    if (height_layer == lv.layers.size() or collision_layer == lv.layers.size())
    {
      report(app, Status::error("the smoke level is missing a layer the height steps need"));
      break;
    }
    const std::size_t level_layer = level::add_layer(lv, level::LayerKind::kLevel, "levels");

    // A step terrain per terrace, whose tiles are the step type itself, so the drawing can be read
    app.rules_mode = RulesMode::kSteps;
    rule_set(app).steps.terrains.clear();
    const auto tileset = static_cast<level::TileSetId>(app.tileset);
    static constexpr int kBands = 3;
    // One terrain covering every level: the ordinary case, where every terrace is drawn in the
    // same eighteen tiles and it is the levels, not the terrains, that make the layers
    {
      level::StepTerrain& terrain =
        rule_set(app).steps.terrains[level::add_step_terrain(rule_set(app).steps, "ground")];
      terrain.level_lo = 0;
      terrain.level_hi = 255;
      // Every arrangement the Height steps tab's toggles offer, read through the lookup the tab
      // uses: each block numbers its cells by position, so where the flat step-up middle came
      // from says whether the toggle was honoured
      {
        struct Toggle
        {
          level::StepLayout shape;
          level::StepOrder wide;
          level::StepArrangement tall;
          int flat_x;
          int flat_y;
          const char* what;
        };
        using level::StepArrangement;
        using level::StepLayout;
        using level::StepOrder;
        static constexpr Toggle kToggles[] = {
          {StepLayout::kSideBySide, StepOrder::kUpsFirst, {}, 1, 1, "step-ups left"},
          {StepLayout::kSideBySide, StepOrder::kDownsFirst, {}, 4, 1, "step-ups right"},
          {StepLayout::kStacked, {}, {StepLayout::kStacked, StepOrder::kUpsFirst}, 1, 2, "alternating rows"},
          {StepLayout::kStacked, {}, {StepLayout::kOverUnder, StepOrder::kUpsFirst}, 1, 1, "step-ups above"},
          {StepLayout::kStacked, {}, {StepLayout::kOverUnder, StepOrder::kDownsFirst}, 1, 4, "step-ups beneath"},
        };
        for (const Toggle& t : kToggles)
        {
          app.step_wide_order = t.wide;
          app.step_tall = t.tall;
          const int w = level::step_block_width(t.shape);
          const int h = level::step_block_height(t.shape);
          level::Grid<level::TileRef> block{app.memory.frame};
          block.assign(level::Extents{w, h}, level::kEmptyTile);
          for (int by = 0; by < h; ++by)
          {
            for (int bx = 0; bx < w; ++bx)
            {
              block.at(bx, by) = level::TileRef{tileset, static_cast<level::TileIndex>(by * w + bx)};
            }
          }
          if (
            level::learn_step_layout(terrain, block, step_arrangement(app, t.shape)) != level::kStepTypeCount or
            terrain.tiles[static_cast<std::size_t>(level::StepType::kFlat)] !=
              level::TileRef{tileset, static_cast<level::TileIndex>(t.flat_y * w + t.flat_x)})
          {
            report(app, Status::error(format<96>("the %s step block was not read as arranged", t.what)));
          }
        }
        app.step_wide_order = StepOrder::kUpsFirst;
        app.step_tall = StepArrangement{};
      }
      // Through the side-by-side block, so the layout the palette offers is covered too
      level::Grid<level::TileRef> block{app.memory.frame};
      block.assign(level::Extents{level::kSideBySideWidth, level::kSideBySideHeight}, level::kEmptyTile);
      for (int by = 0; by < level::kSideBySideHeight; ++by)
      {
        for (int bx = 0; bx < level::kSideBySideWidth; ++bx)
        {
          const std::size_t type = level::step_type_at(level::StepArrangement{level::StepLayout::kSideBySide}, bx, by);
          block.at(bx, by) = level::TileRef{tileset, static_cast<level::TileIndex>(type)};
        }
      }
      if (level::learn_step_layout(terrain, block) != level::kStepTypeCount)
      {
        report(app, Status::error("the side-by-side step block was not taken"));
      }
      for (std::size_t i = 0; i < level::kStepTypeCount; ++i)
      {
        if (terrain.tiles[i] != level::TileRef{tileset, static_cast<level::TileIndex>(i)})
        {
          report(app, Status::error("the side-by-side block put a tile in the wrong slot"));
          break;
        }
      }
    }
    app.step_terrain = 0;

    g.step_height_layer = height_layer;
    g.step_level_layer = level_layer;
    g.step_collision_layer = collision_layer;
    // A skew below 1, so the bands thin out towards the top as well
    g.terrace = procgen::TerraceParams{.levels = kBands, .skew = 0.75F};
    g.step_collision = procgen::StepCollision::kBelow;
    g.step_tile_after_terrace = true;
    g.step_tidy = true;
    g.tidy = procgen::TidyParams{};
    // Cutting the levels adds a layer per level and draws them, all from the one call
    apply_terrace(app);
    for (int band = 0; band < kBands; ++band)
    {
      if (step_layer_of(lv, band) >= lv.layers.size())
      {
        report(app, Status::error("a height level was left without a layer"));
      }
    }
    if (g.terrace_result.top != kBands - 1)
    {
      report(app, Status::error("cutting the heightmap did not produce the levels asked for"));
      break;
    }
    if (!(g.terrace_result.top_rate < g.terrace_result.rate))
    {
      report(app, Status::error("the skew did not make the upper bands thinner"));
      break;
    }
    if (!g.tidy_result.stable or g.tidy_result.changed == 0)
    {
      report(app, Status::error("tidying the levels did not settle, or found nothing to square off"));
      break;
    }
    if (g.step_result.missing != 0 or g.step_result.unexpressed != 0 or g.step_result.untermed != 0)
    {
      report(app, Status::error("drawing the steps left shapes it could not draw"));
      break;
    }
    // The tidy holds open the band between one terrace and the next, so no cliff is drawn hard
    // against the one above it
    if (g.step_result.pinched != 0)
    {
      report(app, Status::error("a terrace was left drawn hard against the one above it"));
      break;
    }

    const auto& levels = level::plane<level::IdGrid>(lv.layers[level_layer]);
    const auto& mask = level::plane<level::MaskGrid>(lv.layers[collision_layer]);
    // Each terrace's layer holds its own ground and nothing else, and the tile of every cell is
    // the one its own terrace's shape calls for
    std::size_t cliffs = 0;
    bool ok = true;
    for (int band = 0; band < kBands and ok; ++band)
    {
      const std::size_t at = step_layer_of(lv, band);
      const auto& grid = level::plane<level::TileGrid>(lv.layers[at]);
      for (int y = 0; y < levels.extents.height and ok; ++y)
      {
        for (int x = 0; x < levels.extents.width and ok; ++x)
        {
          const bool inside = static_cast<int>(levels.at(x, y)) >= band;
          if (!inside)
          {
            if (!grid.at(x, y).empty())
            {
              report(app, Status::error("a terrace's layer holds a tile below its own ground"));
              ok = false;
            }
            continue;
          }
          level::StepCode code = 0;
          for (std::size_t n = 0; n < level::kStepNeighbors.size(); ++n)
          {
            const level::Cell c = level::step(level::Cell{x, y}, level::kStepNeighbors[n]);
            const bool below = levels.extents.contains(c) and static_cast<int>(levels.at(c.x, c.y)) < band;
            code = level::step_code_with(code, n, below ? level::StepRelation::kBelow : level::StepRelation::kLevel);
          }
          const auto expected = static_cast<level::TileIndex>(level::step_type_of(code));
          if (grid.at(x, y) != level::TileRef{tileset, expected})
          {
            report(app, Status::error("a cell did not take the tile its terrace's shape calls for"));
            ok = false;
          }
        }
      }
    }
    if (!ok)
    {
      break;
    }
    // The collision mask stays one flat layer over the whole map, marking the foot of every step
    for (int y = 0; y < levels.extents.height; ++y)
    {
      for (int x = 0; x < levels.extents.width; ++x)
      {
        const int here = static_cast<int>(levels.at(x, y));
        bool above = false;
        for (const level::Direction d : level::kStepNeighbors)
        {
          const level::Cell c = level::step(level::Cell{x, y}, d);
          above = above or (levels.extents.contains(c) and static_cast<int>(levels.at(c.x, c.y)) > here);
        }
        if (((mask.at(x, y) & level::collision::kSolid) != 0) != above)
        {
          report(app, Status::error("the cells blocked are not the ones at the foot of a step"));
          ok = false;
          break;
        }
        cliffs += above ? 1U : 0U;
      }
    }
    if (!ok)
    {
      break;
    }
    if (cliffs == 0)
    {
      report(app, Status::error("the terraced heightmap has no steps at all"));
      break;
    }
    // Drawing again changes nothing
    apply_steps(app);
    if (g.step_result.changed != 0)
    {
      report(app, Status::error("drawing the steps again moved tiles"));
    }

    // The levels touched up by hand, through the Rect tool's own commit: a square painted a level
    // above the highest there was gets a layer of its own and is drawn as soon as it is done
    {
      const std::size_t layer_before = app.layer;
      const level::Extents e = lv.settings.extents;
      const level::Cell inside{3, 3};
      const level::Cell outside{e.width - 1, e.height - 1};
      app.layer = level_layer;
      app.paint.level = static_cast<std::uint16_t>(kBands);
      paint_rect(app, level::Cell{2, 2}, level::Cell{5, 5}, false);
      const std::size_t top = step_layer_of(lv, kBands);
      if (level::plane<level::IdGrid>(lv.layers[level_layer]).at(inside) != kBands)
      {
        report(app, Status::error("painting the level layer did not write the level"));
      }
      else if (top >= lv.layers.size())
      {
        report(app, Status::error("painting a new level by hand did not add a layer for it"));
      }
      else if (
        level::plane<level::TileGrid>(lv.layers[top]).at(inside).empty() or
        !level::plane<level::TileGrid>(lv.layers[top]).at(outside).empty())
      {
        report(app, Status::error("the steps were not redrawn after the level layer was painted"));
      }
      // With "Redraw the tiles too" off the edit is left for the user to draw, as cutting is
      g.step_tile_after_terrace = false;
      paint_rect(app, level::Cell{2, 2}, level::Cell{5, 5}, true);
      if (top < lv.layers.size() and level::plane<level::TileGrid>(lv.layers[top]).at(inside).empty())
      {
        report(app, Status::error("the steps were redrawn with \"Redraw the tiles too\" off"));
      }
      g.step_tile_after_terrace = true;
      levels_edited(app, level_layer);
      if (top < lv.layers.size() and !level::plane<level::TileGrid>(lv.layers[top]).at(inside).empty())
      {
        report(app, Status::error("erasing the painted level did not take its steps away"));
      }
      app.layer = layer_before;
    }
    app.rules_mode = kWfcUi ? RulesMode::kWfc : RulesMode::kAutoTile;
    break;
  }
  case 26: {
    // Portals name a level the project knows, and the index is what answers for one that is not
    // loaded. The saves above made the open level a member, so its own portals resolve from the
    // live registry and a name no member has does not.
    project::Project& pr = *app.project;
    level::Level& lv = *app.level;
    if (project::find_level(pr, lv.settings.name.view()) == project::kNoLevel)
    {
      report(app, Status::error("saving the level did not make it a member of its project"));
    }
    const level::Entity door = level::create_portal(lv.registry, "ring_road", {1, 1}, {1, 1}, level::Portal{});
    auto& portal = lv.registry.get<level::Portal>(door);
    // This level, and a portal of it that really is there
    portal.target_portal.assign("ring_road");
    if (portal_link_of(app, portal) != project::LinkState::kSelf)
    {
      report(app, Status::error("a portal pointing at this level's own portal did not resolve"));
    }
    // A level no member is named after
    portal.target_level.assign("nowhere_at_all");
    if (portal_link_of(app, portal) != project::LinkState::kUnknownLevel)
    {
      report(app, Status::error("a portal naming no member was not reported as dangling"));
    }
    if (*link_message(project::LinkState::kUnknownLevel, portal) == '\0')
    {
      report(app, Status::error("a dangling portal has nothing to say about what is missing"));
    }
    // And a member that has no portal of that name
    portal.target_level = lv.settings.name;
    portal.target_portal.assign("not_a_portal");
    if (portal_link_of(app, portal) != project::LinkState::kUnknownPortal)
    {
      report(app, Status::error("a portal naming a portal that is not there was not reported"));
    }
    app.pending_delete =
      PendingDelete{.kind = DeleteKind::kObject, .entity = door, .what = "portal", .confirmed = true};
    process_deletes(app);
    break;
  }
  case 27: {
    // Removing a catalog entry retires it: the id stays reserved because the project's other levels
    // are not loaded. Compacting is the deliberate act that renumbers every level at once, and the
    // only thing that moves a catalog id. This is the panel's own path, with one member level.
    //
    // The entry is retired here rather than relying on the ones step 14 removed: step 22 reopened a
    // level, and a standalone level file is the whole source of the project it is read into, so it
    // brings no retirement with it. Retirement is the manifest's to carry, and there is no manifest
    // until step 28.
    project::Project& pr = *app.project;
    level::Level& lv = *app.level;
    const auto doomed = project::intern_semantic(pr, "scaffold");
    project::remove_semantic(pr, lv, doomed);
    if (!project::needs_compaction(pr))
    {
      report(app, Status::error("removing a catalog entry did not retire it"));
    }
    std::size_t retired = 0;
    for (const auto& e : pr.semantics)
    {
      retired += e.retired ? 1U : 0U;
    }
    for (const auto& e : pr.materials)
    {
      retired += e.retired ? 1U : 0U;
    }
    const std::size_t before = pr.semantics.size() + pr.materials.size();
    project::CatalogPlan plan{app.memory.frame};
    project::plan_compaction(pr, plan);
    project::apply_compaction(plan, lv);
    project::finish_compaction(pr, plan);
    app.undo.clear();
    invalidate_view(app);
    if (pr.semantics.size() + pr.materials.size() + retired != before)
    {
      report(app, Status::error("compacting dropped the wrong number of catalog entries"));
    }
    if (project::needs_compaction(pr))
    {
      report(app, Status::error("compacting left a retired entry behind"));
    }
    // And the entry itself is gone, by name: the count above would be satisfied by dropping the
    // wrong one
    for (const auto& e : pr.semantics)
    {
      if (e.name == std::string_view{"scaffold"})
      {
        report(app, Status::error("the retired semantic type survived compacting"));
      }
    }
    break;
  }
  case 28:
    // A project on disk: the manifest goes where the user puts it, and that folder is the root
    file_action(app, FileAction::kNewProject, "smoke_project/project.json");
    break;
  case 29: {
    project::Project& pr = *app.project;
    if (app.project_path.empty() or pr.root.empty())
    {
      report(app, Status::error("creating a project did not record where it is"));
    }
    if (!project::is_project_root(pr.root.view()))
    {
      report(app, Status::error("creating a project did not write its manifest"));
    }
    // The folder tree is not checked here: file::exists is for regular files, as it says, and
    // //project:project_test checks ensure_tree properly with is_directory. The save below is the
    // evidence that matters anyway -- it writes into levels/, which only works if the tree is there.
    // Into the project's own levels/ folder, which is what makes it a member
    file_action(app, FileAction::kSaveLevel, "smoke_project/levels/demo.json");
    break;
  }
  case 30: {
    project::Project& pr = *app.project;
    level::Level& lv = *app.level;
    if (project::find_level(pr, lv.settings.name.view()) == project::kNoLevel)
    {
      report(app, Status::error("saving into a project did not make the level a member"));
    }
    // A member is written in project scope, so its file carries none of the shared sections
    memory::Scope scope{app.memory.frame};
    char* text = nullptr;
    std::size_t size = 0;
    if (file::read(app.path.c_str(), app.memory.frame, text, size).ok)
    {
      if (std::string_view{text, size}.find("\n  \"tilesets\"") != std::string_view::npos)
      {
        report(app, Status::error("a member level was saved standalone, not in project scope"));
      }
    }
    // And the manifest on disk says so. The index is the only record that this file is a member,
    // and saving into the tree is what makes it one, so a save that changes the index has to write
    // the manifest -- before the fix it was written only by a later Ctrl+S, and quitting straight
    // after the save left the level a stranger to its project.
    char* manifest = nullptr;
    std::size_t manifest_size = 0;
    if (file::read(app.project_path.c_str(), app.memory.frame, manifest, manifest_size).ok)
    {
      if (std::string_view{manifest, manifest_size}.find("levels/demo.json") == std::string_view::npos)
      {
        report(app, Status::error("saving a level into the tree did not record it in the manifest"));
      }
    }
    else
    {
      report(app, Status::error("the project manifest is not on disk"));
    }
    // A second member: the same level saved under another name, which is what the index follows
    lv.settings.name.assign("east");
    file_action(app, FileAction::kSaveLevel, "smoke_project/levels/east.json");
    break;
  }
  case 31: {
    project::Project& pr = *app.project;
    if (pr.levels.size() != 2)
    {
      report(app, Status::error("saving under a new name did not add a second member"));
    }
    // A portal of the open level pointing at the other member resolves from the index alone --
    // the other level is not loaded, and will not be
    const std::size_t other = (project::find_level(pr, "east") == 0) ? 1 : 0;
    const Name target = pr.levels[other].name;
    const level::Entity door =
      level::create_portal(app.level->registry, "west_gate", {0, 0}, {1, 1}, level::Portal{.target_level = target});
    auto& portal = app.level->registry.get<level::Portal>(door);
    if (pr.levels[other].portal_count == 0)
    {
      report(app, Status::error("the other member has no portal names in the index"));
    }
    // With the level chosen and not the portal it leads nowhere in the game, and says so
    if (
      portal_link_of(app, portal) != project::LinkState::kNoPortal or
      *link_message(project::LinkState::kNoPortal, portal) == '\0')
    {
      report(app, Status::error("a portal naming a level and none of its portals was not reported"));
    }
    portal.target_portal = project::portals_of(pr, pr.levels[other])[0];
    if (portal_link_of(app, portal) != project::LinkState::kResolved)
    {
      report(app, Status::error("a portal into a sibling level did not resolve from the index"));
    }
    // Choosing the level, as the panel does, chooses its portal too where there is only the one
    aim_portal(pr, pr.levels[other], portal);
    if (portal.target_level != target or portal.target_portal.empty() != (pr.levels[other].portal_count != 1))
    {
      report(app, Status::error("choosing a portal's level did not choose the only portal there"));
    }
    app.pending_delete =
      PendingDelete{.kind = DeleteKind::kObject, .entity = door, .what = "portal", .confirmed = true};
    process_deletes(app);
    // Switch to that sibling. Nothing is unsaved, so it goes straight to the load.
    app.modified = false;
    app.smoke_check.tilesets = pr.tilesets.size();
    app.smoke_check.assets = app.assets.current;
    request_switch(app, other);
    break;
  }
  case 32: {
    project::Project& pr = *app.project;
    if (app.level->settings.name == std::string_view{"east"})
    {
      report(app, Status::error("switching level did not replace the open document"));
    }
    // A member carries none of the shared sections, so the project is untouched and its atlases
    // are not decoded again -- which is most of the point of the project owning the tilesets
    if (pr.tilesets.size() != app.smoke_check.tilesets)
    {
      report(app, Status::error("switching level replaced the project's tilesets"));
    }
    if (app.assets.current != app.smoke_check.assets)
    {
      report(app, Status::error("switching level decoded the atlases again"));
    }
    // Not decoding them again must not extend to the overlay textures, which describe the cells of
    // the level that was open and so are wrong for this one. They are what the viewport draws
    // wherever it does not draw tiles from the atlas -- zoomed out, and for every layer that is not
    // a tile layer -- so a switch that left them alone showed the previous level's map. Nothing has
    // drawn since the load was applied, a few calls up this frame, so their being dirty is the load
    // having thrown them away
    if (!app.overlays.all_dirty)
    {
      report(app, Status::error("switching level left the previous level's overlay textures up"));
    }
    // Something to compact, now that the project has two members and the job can do it
    const auto doomed = project::intern_semantic(pr, "scaffold_again");
    project::remove_semantic(pr, *app.level, doomed);
    if (!project::needs_compaction(pr))
    {
      report(app, Status::error("removing a catalog entry did not leave anything to compact"));
    }
    app.smoke_check.semantics = pr.semantics.size();
    if (auto* job = prepare_job<CompactCatalogsJob>(app); job != nullptr)
    {
      job->project = app.project;
      job->skip = app.level->settings.name;
      job->scratch = app.spare;
      job->scratch_project = app.spare_project;
      start_job(app);
    }
    break;
  }
  case 33: {
    project::Project& pr = *app.project;
    if (project::needs_compaction(pr))
    {
      report(app, Status::error("the compaction job left a retired entry behind"));
    }
    if (pr.semantics.size() != app.smoke_check.semantics - 1)
    {
      report(app, Status::error("the compaction job dropped the wrong number of entries"));
    }
    // By name as well: the count alone would be satisfied by dropping the wrong entry
    for (const auto& e : pr.semantics)
    {
      if (e.name == std::string_view{"scaffold_again"})
      {
        report(app, Status::error("the entry the compaction job was meant to drop is still there"));
      }
    }
    // Rescan: read every member again and rebuild what the index says
    if (auto* job = prepare_job<RescanProjectJob>(app); job != nullptr)
    {
      job->project = app.project;
      job->scratch = app.spare;
      job->scratch_project = app.spare_project;
      start_job(app);
    }
    break;
  }
  case 34: {
    const project::Project& pr = *app.project;
    for (const project::LevelEntry& entry : pr.levels)
    {
      if (entry.missing)
      {
        report(app, Status::error(format<160>("the rescan could not read '%s'", entry.file.c_str())));
      }
      if (entry.extents.width <= 0)
      {
        report(app, Status::error(format<160>("the rescan left '%s' without a size", entry.name.c_str())));
      }
    }
    // Ctrl+S: the manifest first and synchronously, then the level, so what is on disk is what the
    // rescan and the compaction left
    save(app);
    break;
  }
  case 35:
    // And open it again: the manifest, its tilesets and rule sets, then its first member
    file_action(app, FileAction::kOpenProject, "smoke_project/project.json");
    break;
  case 36: {
    const project::Project& pr = *app.project;
    if (pr.levels.size() != 2)
    {
      report(app, Status::error("reopening the project did not bring both levels back"));
    }
    if (pr.tilesets.empty())
    {
      report(app, Status::error("reopening the project did not bring its tilesets back"));
    }
    if (app.project_modified)
    {
      report(app, Status::error("a project just opened already reports unsaved changes"));
    }
    // And it is in the recent list, so it can be reopened as a project. Not necessarily at the
    // top: the member level it went on to load was touched after it, and the list is ordered by
    // what was touched last.
    bool listed = false;
    for (std::size_t i = 0; i < app.recent.count; ++i)
    {
      listed = listed or app.recent.paths[i] == app.project_path;
    }
    if (!listed)
    {
      report(app, Status::error("opening a project did not record it in the recent list"));
    }
    // A layer as a PNG, one pixel per cell, into the project's own artifacts folder
    file_action(app, FileAction::kExportLayerImage, "smoke_project/artifacts/demo.layer.png");
    break;
  }
  case 37: {
    if (!file::exists("smoke_project/artifacts/demo.layer.png"))
    {
      report(app, Status::error("exporting a layer as a PNG wrote nothing"));
    }
    // An asset from outside the project asks before anything is stored, and says what copying
    // would do. The demo level wrote its atlas into the working directory, which is outside.
    project::Project& pr = *app.project;
    file_action(app, FileAction::kAtlasImage, "lvl_demo_atlas.png");
    if (app.pending_import.action != FileAction::kAtlasImage)
    {
      report(app, Status::error("choosing an atlas from outside the project did not ask first"));
    }
    const project::CopyPlan plan = app.pending_import.plan;
    const Path source = app.pending_import.source;
    if (plan.inside)
    {
      report(app, Status::error("a file outside the project was planned as already inside it"));
    }
    if (plan.destination != std::string_view{"assets/atlases/lvl_demo_atlas.png"})
    {
      report(app, Status::error(format<200>("the copy would land at '%s'", plan.destination.c_str())));
    }
    // What the prompt's "Copy into the project" button does
    app.pending_import = PendingImport{};
    if (const Status copied = project::apply_copy(pr.root.view(), plan, source.view(), app.memory.frame); !copied.ok)
    {
      report(app, copied);
    }
    Path absolute;
    if (project::resolve(pr.root.view(), plan.destination.view(), absolute).ok and !file::exists(absolute.c_str()))
    {
      report(app, Status::error("the atlas was not copied into the project"));
    }
    // And now that it is inside, choosing it asks nothing and is stored relative to the root --
    // which is what makes the folder portable
    file_action(app, FileAction::kAtlasImage, absolute.c_str());
    if (app.pending_import.action != FileAction::kNone)
    {
      report(app, Status::error("a file already inside the project asked anyway"));
    }
    if (pr.tilesets[app.tileset].image != plan.destination)
    {
      report(
        app,
        Status::error(
          format<200>("an atlas inside the project was stored as '%s'", pr.tilesets[app.tileset].image.c_str())));
    }
    break;
  }
  case 38:
    // The atlas just copied in is stored relative to the project root, and the reload that followed
    // had to resolve it against that root rather than against the working directory. An atlas that
    // will not load only draws red in the Tilesets panel, which is why this is checked here
    if (app.tileset < app.project->tilesets.size() and !app.assets.status[app.tileset].ok)
    {
      report(app, app.assets.status[app.tileset]);
    }
    // Each kind of file opens where it belongs in the project tree, which there now is one of.
    // The dialog has to draw a frame before it reports a folder, so this takes a step each.
    open_file_dialog(app, FileAction::kSaveLevel);
    break;
  case 39: {
    // The level's own file is in levels/ already, but the point is that the dialog says so rather
    // than offering wherever it was last used
    const Path directory = file_dialog_directory();
    if (project::file_name(directory.view()) != std::string_view{"levels"})
    {
      report(app, Status::error(format<200>("saving a level offered '%s'", directory.c_str())));
    }
    close_file_dialog(app);
    open_file_dialog(app, FileAction::kSaveTileSet);
    break;
  }
  case 40: {
    const Path directory = file_dialog_directory();
    if (project::file_name(directory.view()) != std::string_view{"tilesets"})
    {
      report(app, Status::error(format<200>("exporting a tileset offered '%s'", directory.c_str())));
    }
    close_file_dialog(app);
    break;
  }
  case 41: {
    // A tile group: made out of the palette selection, chosen from the tileset's list, and stamped
    // as one thing -- holes and all, since a group's bounding box is not all part of the thing
    project::Project& pr = *app.project;
    // The groups have a window of their own, so the session draws it rather than only the model
    app.panels.tile_groups = true;
    if (app.tileset >= pr.tilesets.size())
    {
      report(app, Status::error("no tileset to put a group in"));
      break;
    }
    const level::Extents palette = palette_grid(app, app.tileset);
    if (palette.width < 2 or palette.height < 2)
    {
      report(app, Status::error("the palette is too small for a tile group"));
      break;
    }
    const auto columns = static_cast<level::TileIndex>(palette.width);
    app.selection.retarget(app.tileset);
    app.selection.clear();
    for (const level::TileIndex tile : {level::TileIndex{0}, level::TileIndex{1}, columns})
    {
      app.selection.set(tile, true);
    }
    level::Grid<level::TileRef> layout{app.memory.frame};
    if (!palette_layout(app, layout))
    {
      report(app, Status::error("the palette selection has no layout"));
      break;
    }
    auto cells = memory::make_vector<level::TileIndex>(app.memory.frame, layout.extents.count(), level::kNoTileIndex);
    for (std::size_t i = 0; i < layout.extents.count(); ++i)
    {
      cells[i] = layout.values[i].empty() ? level::kNoTileIndex : layout.values[i].tile;
    }
    level::TileSet& ts = pr.tilesets[app.tileset];
    const level::GroupId id = level::set_group(ts, "hut", layout.extents, cells.data());
    if (id == level::kNoGroup or level::find_group(ts, "hut") != id)
    {
      report(app, Status::error("the palette selection did not become a tile group"));
      break;
    }
    choose_group(app, id);
    // Choosing a group empties the palette selection, so what a stamp writes is never ambiguous
    if (chosen_group(app) == nullptr or selection_size(app) != 0)
    {
      report(app, Status::error("choosing a tile group left the palette selection in place"));
      break;
    }
    level::Grid<level::TileRef> stamp{app.memory.frame};
    const level::Extents footprint = stamp_extents(app);
    if (!paint_stamp(app, stamp) or stamp.extents != level::Extents{2, 2} or footprint != stamp.extents)
    {
      report(app, Status::error("the chosen tile group is not what a stamp writes"));
      break;
    }
    const auto tileset = static_cast<level::TileSetId>(app.tileset);
    if (
      stamp.at(0, 0) != level::TileRef{tileset, 0} or stamp.at(1, 0) != level::TileRef{tileset, 1} or
      stamp.at(0, 1) != level::TileRef{tileset, columns} or !stamp.at(1, 1).empty())
    {
      report(app, Status::error("the tile group's stamp does not hold its cells"));
    }
    // Filed under a folder: organisation only, so it is still found by name, and the list the
    // folder tree walks puts a folder's groups after the ones at the top level
    ts.groups[id].folder = "nature/huts";
    if (level::find_group(ts, "hut") != id)
    {
      report(app, Status::error("filing a tile group under a folder lost it"));
    }
    if (
      path_segments(ts.groups[id].folder.view()) != 2 or
      path_segment(ts.groups[id].folder.view(), 0) != std::string_view{"nature"} or
      path_segment(ts.groups[id].folder.view(), 1) != std::string_view{"huts"} or
      !path_segment(ts.groups[id].folder.view(), 2).empty())
    {
      report(app, Status::error("a tile group's folder does not split into its segments"));
    }
    const level::GroupId shed = level::set_group(ts, "shed", layout.extents, cells.data());
    if (shed == level::kNoGroup)
    {
      report(app, Status::error("could not add a second tile group"));
      break;
    }
    {
      const auto order = group_order(ts, app.memory.frame);
      if (order.size() != ts.groups.size() or order.front() != shed or order.back() != id)
      {
        report(app, Status::error("the tile groups are not ordered for the folder tree"));
      }
    }
    // It is removed again so the steps after this one see the one group they expect
    level::remove_group(ts, shed);
    if (level::find_group(ts, "hut") != id or ts.groups.size() != 1)
    {
      report(app, Status::error("removing the second tile group disturbed the first"));
    }
    // Shift+G in the Tilesets panel: the New group fields as a modal, which the next frame draws
    app.group_name = "prompted";
    app.group_folder = "nature/huts";
    app.new_group_prompt = true;
    break;
  }
  case 42: {
    // The New group prompt drew, and cancelling it (Escape, or its Cancel button) adds nothing
    project::Project& pr = *app.project;
    if (!app.new_group_prompt)
    {
      report(app, Status::error("the New group prompt went away on its own"));
    }
    app.new_group_prompt = false;
    if (app.tileset < pr.tilesets.size() and level::find_group(pr.tilesets[app.tileset], "prompted") != level::kNoGroup)
    {
      report(app, Status::error("the New group prompt added a group before it was answered"));
    }
    break;
  }
  case 43: {
    // Scattering that group over the map (Generate > Scatter): a profile naming it, the criteria
    // off so the whole map is fair game, and every placement whole and clear of the others
    project::Project& pr = *app.project;
    Generators& g = app.generators;
    const std::size_t layer = 1;
    if (layer >= app.level->layers.size() or app.level->layers[layer].kind != level::LayerKind::kTiles)
    {
      report(app, Status::error("the level has no tile layer to scatter into"));
      break;
    }
    app.panels.generate = true;
    g.scatter_layer = layer;
    const std::size_t profile = project::add_scatter(pr, "huts");
    if (profile == project::kNoScatterProfile or project::find_scatter(pr, "huts") != profile)
    {
      report(app, Status::error("could not add a scatter profile"));
      break;
    }
    g.scatter_profile = profile;
    const project::ScatterObject object{.tileset = pr.tilesets[app.tileset].name, .group = "hut", .weight = 1.0F};
    if (!project::add_scatter_object(pr, profile, object))
    {
      report(app, Status::error("could not add an object to the scatter profile"));
      break;
    }
    pr.scatter[profile].settings = project::ScatterSettings{
      .count = 8,
      .spacing = 1,
      .attempts = 200,
      .use_band = false,
      .use_semantic = false,
      .use_collision = false,
      .only_empty = false,
      .region = false};
    // A profile is project data, so making one is an unsaved change to the project
    if (!app.project_modified)
    {
      report(app, Status::error("adding a scatter profile did not mark the project modified"));
    }
    apply_scatter(app);
    const procgen::ScatterResult& result = g.scatter_result;
    if (result.placed == 0)
    {
      report(app, Status::error("the scatter placed nothing"));
      break;
    }
    // The group is 2x2 with one hole, so three cells per placement -- and exactly three, which is
    // what says no placement was written over another
    if (result.cells != result.placed * 3)
    {
      report(
        app, Status::error(format<200>("the scatter wrote %zu cells for %zu placements", result.cells, result.placed)));
    }
    if (result.placed + result.unplaced != 8)
    {
      report(app, Status::error("the scatter neither placed nor gave up on every object"));
    }
    // Hovering the object's row previews it: drawn here through the same call the tooltip makes,
    // in a tooltip of its own, so the picture really draws and keeps to the group's shape and the
    // tooltip's bounds (the hut is 2x2, so it comes out as wide as it is tall in tiles)
    {
      const level::TileSet& ts = pr.tilesets[app.tileset];
      const level::GroupId hut = level::find_group(ts, "hut");
      ImGui::BeginTooltip();
      const bool drawn = hut != level::kNoGroup and group_image(app, app.tileset, ts.groups[hut], 192.0F, 48.0F);
      const ImVec2 size = ImGui::GetItemRectSize();
      ImGui::EndTooltip();
      const float aspect = static_cast<float>(ts.slice.tile_width) / static_cast<float>(ts.slice.tile_height);
      if (!drawn)
      {
        report(app, Status::error("the scatter object's preview did not draw"));
      }
      else if (
        size.x <= 0.0F or size.y <= 0.0F or std::max(size.x, size.y) > 192.0F or
        std::abs(size.x / size.y - aspect) > 0.01F)
      {
        report(app, Status::error(format<160>("the scatter object's preview is %.0f x %.0f", size.x, size.y)));
      }
    }
    // Held to one height level, through the panel's own command: the terraces cut earlier are the
    // level layer, and every tile the scatter writes must be on the one asked for. The target layer
    // is emptied first so every tile on it afterwards is this run's -- the same seed over the huts
    // already there would otherwise rewrite them in place -- and put back as it was after
    {
      level::Level& lv = *app.level;
      const std::size_t levels_at = level::find_layer(lv, level::LayerKind::kLevel);
      if (levels_at >= lv.layers.size())
      {
        report(app, Status::error("the level has no level layer for the scatter's height-level test"));
        break;
      }
      const level::IdGrid& levels = level::plane<level::IdGrid>(lv.layers[levels_at]);
      level::TileGrid& tiles = level::plane<level::TileGrid>(lv.layers[layer]);
      memory::Scope level_scope{app.memory.frame};
      auto before = memory::make_vector<level::TileRef>(app.memory.frame);
      before.assign(tiles.values.begin(), tiles.values.end());
      std::fill(tiles.values.begin(), tiles.values.end(), level::kEmptyTile);
      project::ScatterSettings& st = pr.scatter[profile].settings;
      constexpr std::uint16_t kTerrace = 1;
      st.use_level = true;
      st.level = kTerrace;
      g.scatter_level_layer = levels_at;
      apply_scatter(app);
      std::size_t written = 0;
      std::size_t astray = 0;
      for (std::size_t i = 0; i < tiles.values.size(); ++i)
      {
        if (!tiles.values[i].empty())
        {
          ++written;
          astray += (levels.values[i] != kTerrace) ? 1U : 0U;
        }
      }
      if (g.scatter_result.placed == 0 or written != g.scatter_result.cells)
      {
        report(
          app,
          Status::error(format<160>(
            "the scatter held to one height level placed %zu objects and left %zu tiles for %zu cells written",
            g.scatter_result.placed,
            written,
            g.scatter_result.cells)));
      }
      if (astray != 0)
      {
        report(
          app, Status::error(format<160>("the scatter wrote %zu cells off the height level it was held to", astray)));
      }
      st.use_level = false;
      undo(app);
      std::copy(before.begin(), before.end(), tiles.values.begin());
      invalidate_layer(app, layer);
    }
    break;
  }
  case 44: {
    // A profile is a file of its own: exported, it reads back into a project that already holds it
    // by name rather than becoming a second copy, and other profiles sit beside it untouched
    project::Project& pr = *app.project;
    const std::size_t huts = project::find_scatter(pr, "huts");
    if (huts == project::kNoScatterProfile)
    {
      report(app, Status::error("the scatter profile went away before it was exported"));
      break;
    }
    app.generators.scatter_profile = huts;
    file_action(app, FileAction::kSaveScatter, "smoke.scatter.json");
    // A second profile, so the import has to leave something alone as well as replace something
    const std::size_t rocks = project::add_scatter(pr, "rocks");
    if (rocks == project::kNoScatterProfile)
    {
      report(app, Status::error("could not add a second scatter profile"));
      break;
    }
    pr.scatter[rocks].settings.count = 3;
    const std::size_t before = pr.scatter.size();
    file_action(app, FileAction::kLoadScatter, "smoke.scatter.json");
    if (pr.scatter.size() != before)
    {
      report(app, Status::error("importing a scatter profile it already had did not replace it"));
    }
    const std::size_t landed = project::find_scatter(pr, "huts");
    if (landed == project::kNoScatterProfile or app.generators.scatter_profile != landed)
    {
      report(app, Status::error("importing a scatter profile did not select it"));
      break;
    }
    if (pr.scatter[landed].count != 1)
    {
      report(app, Status::error("the imported scatter profile did not bring its object back"));
    }
    if (pr.scatter[landed].settings.count != 8 or pr.scatter[landed].settings.spacing != 1)
    {
      report(app, Status::error("the imported scatter profile did not bring its criteria back"));
    }
    // The other profile is addressed on its own and kept what it had
    const std::size_t other = project::find_scatter(pr, "rocks");
    if (other == project::kNoScatterProfile or pr.scatter[other].settings.count != 3)
    {
      report(app, Status::error("importing one scatter profile disturbed another"));
    }
    if (project::validate_scatter(pr) != 0)
    {
      report(app, Status::error("the scatter profiles' object table is not packed"));
    }
    // Both go through the same confirmed deletes the panel's buttons raise
    app.pending_delete = PendingDelete{
      .kind = DeleteKind::kScatterProfile,
      .index = landed,
      .what = format<128>("scatter profile 'huts'"),
      .confirmed = true};
    break;
  }
  case 45: {
    const project::Project& pr = *app.project;
    if (project::find_scatter(pr, "huts") != project::kNoScatterProfile)
    {
      report(app, Status::error("deleting the scatter profile left it in the project"));
    }
    // "rocks" is still there and has no objects, so the table is empty again and still packed
    if (!pr.scatter_objects.empty() or project::find_scatter(pr, "rocks") == project::kNoScatterProfile)
    {
      report(app, Status::error("deleting one scatter profile did not take only its own objects"));
    }
    const level::GroupId group =
      (app.tileset < pr.tilesets.size()) ? level::find_group(pr.tilesets[app.tileset], "hut") : level::kNoGroup;
    if (group == level::kNoGroup)
    {
      report(app, Status::error("the tile group went away before it was deleted"));
      break;
    }
    app.pending_delete = PendingDelete{
      .kind = DeleteKind::kTileGroup,
      .index = group,
      .owner = app.tileset,
      .what = format<128>("tile group 'hut'"),
      .confirmed = true};
    break;
  }
  case 46: {
    // The delete was applied at the end of the last frame, and stamping stopped with it
    const project::Project& pr = *app.project;
    if (app.tileset < pr.tilesets.size() and level::find_group(pr.tilesets[app.tileset], "hut") != level::kNoGroup)
    {
      report(app, Status::error("deleting the tile group left it in the tileset"));
    }
    if (chosen_group(app) != nullptr)
    {
      report(app, Status::error("deleting the chosen tile group left it being stamped"));
    }
    break;
  }
  case 47: {
    // Refreshing the semantic layer from the tile layers: the topmost tile that has a semantic type
    // is the one that lands, which is the whole point of reading them as a stack
    level::Level& lv = *app.level;
    project::Project& pr = *app.project;
    if (app.tileset >= pr.tilesets.size() or pr.tilesets[app.tileset].tiles.size() < 2)
    {
      report(app, Status::error("no tileset to read semantic types from"));
      break;
    }
    const level::SemanticId under = project::intern_semantic(pr, "under");
    const level::SemanticId over = project::intern_semantic(pr, "over");
    level::TileSet& ts = pr.tilesets[app.tileset];
    ts.tiles[0].semantic = under;
    ts.tiles[1].semantic = over;
    // A second tile layer above the ground one; every plane is taken after the last add_layer,
    // since adding one may move the layer vector
    const std::size_t ground = 1;
    if (ground >= lv.layers.size() or lv.layers[ground].kind != level::LayerKind::kTiles)
    {
      report(app, Status::error("the level has no ground tile layer"));
      break;
    }
    const std::size_t above = level::add_layer(lv, level::LayerKind::kTiles, "over");
    const std::size_t semantic = level::find_layer(lv, level::LayerKind::kSemantic) < lv.layers.size()
      ? level::find_layer(lv, level::LayerKind::kSemantic)
      : level::add_layer(lv, level::LayerKind::kSemantic, "semantics");
    const auto tileset = static_cast<level::TileSetId>(app.tileset);
    plane<level::TileGrid>(lv.layers[ground]).at(0, 0) = level::TileRef{tileset, 0};
    plane<level::TileGrid>(lv.layers[ground]).at(1, 0) = level::TileRef{tileset, 0};
    plane<level::TileGrid>(lv.layers[above]).at(0, 0) = level::TileRef{tileset, 1};

    app.derive = SemanticDerive{};
    app.derive.layer = semantic;
    app.derive.layers.set(ground, true);
    app.derive.layers.set(above, true);
    refresh_semantics(app);
    {
      const auto& ids = plane<level::IdGrid>(lv.layers[semantic]);
      if (ids.at(0, 0) != over)
      {
        report(app, Status::error("the topmost tile layer did not win the squash"));
      }
      if (ids.at(1, 0) != under)
      {
        report(app, Status::error("a cell only the lower layer covers did not take its semantic type"));
      }
    }
    // Reading only the lower layer puts that cell back to what the ground says
    app.derive.layers.set(above, false);
    refresh_semantics(app);
    {
      const auto& ids = plane<level::IdGrid>(lv.layers[semantic]);
      if (ids.at(0, 0) != under or app.derive.changed != 1)
      {
        report(app, Status::error("dropping the top layer did not re-read the one below it"));
      }
    }
    // And a cell no chosen layer accounts for is cleared, unless that is turned off. This level is a
    // populated project member, so the cell has to be emptied to be unaccounted for at all
    plane<level::TileGrid>(lv.layers[ground]).at(2, 0) = level::kEmptyTile;
    plane<level::TileGrid>(lv.layers[above]).at(2, 0) = level::kEmptyTile;
    plane<level::IdGrid>(lv.layers[semantic]).at(2, 0) = over;
    app.derive.keep_unmatched = true;
    refresh_semantics(app);
    if (plane<level::IdGrid>(lv.layers[semantic]).at(2, 0) != over)
    {
      report(app, Status::error("keeping the unmatched cells did not keep one"));
    }
    app.derive.keep_unmatched = false;
    refresh_semantics(app);
    if (plane<level::IdGrid>(lv.layers[semantic]).at(2, 0) != level::kNoSemantic)
    {
      report(app, Status::error("a cell no chosen layer accounts for was not cleared"));
    }
    break;
  }
  case 48: {
    // The palette overlays: the tile metadata drawn over the atlas, so a tile with none is obvious.
    // All three on at once, with a tile given a semantic type and a material and the one beside it
    // left bare, which is the pair the stripes have to tell apart.
    project::Project& pr = *app.project;
    if (app.tileset >= pr.tilesets.size() or pr.tilesets[app.tileset].tiles.size() < 2)
    {
      report(app, Status::error("no tileset to draw the palette overlays over"));
      break;
    }
    app.panels.tilesets = true;
    app.palette_overlay.collision = true;
    app.palette_overlay.semantic = true;
    app.palette_overlay.material = true;
    app.palette_overlay.opacity = 0.75F;
    if (app.palette_overlay.count() != 3 or !app.palette_overlay.any())
    {
      report(app, Status::error("the palette overlays do not count their stripes"));
    }
    level::TileSet& ts = pr.tilesets[app.tileset];
    ts.tiles[0].semantic = static_cast<level::SemanticId>(pr.semantics.size() > 1 ? 1 : 0);
    ts.tiles[0].material = static_cast<level::MaterialId>(pr.materials.size() > 1 ? 1 : 0);
    ts.tiles[0].collision = level::collision::kSolid;
    ts.tiles[1].semantic = level::kNoSemantic;
    ts.tiles[1].material = level::kNoMaterial;
    ts.tiles[1].collision = level::collision::kNone;
    break;
  }
  case 49: {
    // Edit > Refresh collision from tiles, in both modes: a tile that blocks put on a layer, and a
    // cell of the mask blocked by hand beside it, which is what the two modes disagree about
    project::Project& pr = *app.project;
    level::Level& lv = *app.level;
    const std::size_t tiles = level::find_layer(lv, level::LayerKind::kTiles);
    const std::size_t col = level::find_layer(lv, level::LayerKind::kCollision);
    if (app.tileset >= pr.tilesets.size() or tiles >= lv.layers.size() or col >= lv.layers.size())
    {
      report(app, Status::error("no tile or collision layer to refresh collision from"));
      break;
    }
    pr.tilesets[app.tileset].tiles[0].collision = level::collision::kSolid;
    lv.layers[tiles].visible = true;
    plane<level::TileGrid>(lv.layers[tiles]).at(0, 0) = level::TileRef{static_cast<level::TileSetId>(app.tileset), 0};
    // Cell (1,0) is emptied on every tile layer, so no tile accounts for it at all: this is a
    // populated demo level, and a cell the tiles still cover would make the two modes agree
    for (level::Layer& layer : lv.layers)
    {
      if (layer.kind == level::LayerKind::kTiles)
      {
        plane<level::TileGrid>(layer).at(1, 0) = level::kEmptyTile;
      }
    }
    auto& mask = plane<level::MaskGrid>(lv.layers[col]);
    mask.fill(level::collision::kNone);
    mask.at(1, 0) = level::collision::kSolid;

    app.collision = CollisionRefresh{};
    app.collision.layer = col;
    app.collision.mode = level::CollisionDerive::kAdd;
    refresh_collision(app);
    if (mask.at(0, 0) != level::collision::kSolid or mask.at(1, 0) != level::collision::kSolid)
    {
      report(app, Status::error("adding collision from the tiles did not keep the cell blocked by hand"));
    }
    if (!app.collision.ran or app.collision.changed == 0)
    {
      report(app, Status::error("the additive collision refresh reported nothing"));
    }
    // Replacing says exactly what the tiles say, so the cell no tile accounts for is cleared
    app.collision.mode = level::CollisionDerive::kReplace;
    refresh_collision(app);
    if (mask.at(0, 0) != level::collision::kSolid or mask.at(1, 0) != level::collision::kNone)
    {
      report(app, Status::error("replacing the collision did not clear the cell no tile accounts for"));
    }
    break;
  }
  case 50: {
    // The Layers panel's heightmap tools, which only show while a heightmap is the selected layer:
    // a mound stamped over the map or over the select tool's region, and a smoothing pass
    level::Level& lv = *app.level;
    Generators& g = app.generators;
    const std::size_t height_layer = level::find_layer(lv, level::LayerKind::kHeight);
    if (height_layer >= lv.layers.size())
    {
      report(app, Status::error("the smoke level has no height layer to shape"));
      break;
    }
    app.layer = height_layer;
    auto& heights = plane<level::ScalarGrid>(lv.layers[height_layer]);
    heights.fill(0.0F);

    // A stepped square pyramid over the whole map: the shape worth having, since its terraces are
    // nested squares the step tiles have a corner for
    g.shape_region = false;
    g.pyramid = procgen::PyramidParams{
      .kind = procgen::ShapeKind::kPyramid,
      .blend = procgen::ShapeBlend::kReplace,
      .peak = 1.0F,
      .base = 0.0F,
      .steps = 3};
    stamp_pyramid(app, height_layer);
    if (g.pyramid_result.changed == 0 or g.pyramid_result.cells != heights.size())
    {
      report(app, Status::error("stamping a pyramid over the whole map changed nothing"));
    }
    const level::Cell middle{heights.width() / 2, heights.height() / 2};
    if (!(heights.at(middle) > heights.at(0, 0)))
    {
      report(app, Status::error("the stamped pyramid has no peak above its rim"));
    }
    // It is one undoable layer edit, like a fill
    app.undo.undo(lv);
    if (heights.at(middle) != 0.0F)
    {
      report(app, Status::error("undo did not take the stamped pyramid back off"));
    }

    // Over the select tool's region instead, which is what leaves the rest of the map alone
    g.region_x = 2;
    g.region_y = 2;
    g.region_w = 5;
    g.region_h = 5;
    g.shape_region = true;
    stamp_pyramid(app, height_layer);
    if (g.pyramid_result.cells != 25)
    {
      report(app, Status::error("the pyramid did not honour the selected region"));
    }
    if (heights.at(4, 4) == 0.0F or heights.at(10, 10) != 0.0F)
    {
      report(app, Status::error("the pyramid was not confined to the selected region"));
    }

    // Smoothing: a spike put beside the mound comes down, and a second pass over ground that is
    // already smooth reports nothing moved
    heights.at(12, 12) = 1.0F;
    g.shape_region = false;
    g.smooth = procgen::SmoothParams{.radius = 1, .amount = 1.0F, .iterations = 1};
    smooth_heights(app, height_layer);
    if (g.smooth_result.changed == 0 or g.smooth_result.max_delta <= 0.0F)
    {
      report(app, Status::error("smoothing the heightmap reported no change"));
    }
    if (!(heights.at(12, 12) < 1.0F) or !(heights.at(11, 12) > 0.0F))
    {
      report(app, Status::error("smoothing did not even out the spike"));
    }
    heights.fill(0.25F);
    smooth_heights(app, height_layer);
    if (g.smooth_result.changed != 0)
    {
      report(app, Status::error("smoothing flat ground reported that it moved"));
    }
    g.region_w = 0;
    g.region_h = 0;
    heights.fill(0.0F);
    break;
  }
  case 51: {
    // Opening a member level by its file -- what File > Open and the recent list do -- has to open
    // the project it is in, because a member's file carries none of the shared sections. Reading it
    // into a spare project, as this once did for every level, left the level with no tilesets at
    // all: the commonest way to lose them.
    project::Project& pr = *app.project;
    if (pr.levels.size() != 2 or pr.tilesets.empty())
    {
      report(app, Status::error("the project is not the two-member one the earlier steps built"));
      break;
    }
    const std::size_t other = (pr.levels[0].name == app.level->settings.name) ? 1 : 0;
    app.smoke_check.tilesets = pr.tilesets.size();
    app.smoke_check.semantics = pr.semantics.size();
    app.smoke_check.project_path.assign(app.project_path.view());
    Path file;
    if (const Status s = project::resolve(pr.root.view(), pr.levels[other].file.view(), file); !s.ok)
    {
      report(app, s);
      break;
    }
    app.modified = false;
    file_action(app, FileAction::kOpenLevel, file.c_str());
    break;
  }
  case 52: {
    project::Project& pr = *app.project;
    if (pr.tilesets.size() != app.smoke_check.tilesets)
    {
      report(app, Status::error("opening a member level by its file lost the project's tilesets"));
    }
    if (pr.semantics.size() != app.smoke_check.semantics)
    {
      report(app, Status::error("opening a member level by its file lost the project's catalogs"));
    }
    if (app.project_path != app.smoke_check.project_path)
    {
      report(app, Status::error("opening a member level did not keep the project it belongs to open"));
    }
    if (pr.levels.size() != 2)
    {
      report(app, Status::error("opening a member level by its file emptied the level index"));
    }
    // And its atlas is still decoded, since the tilesets are the same objects. An atlas that will
    // not load only draws red in the Tilesets panel, so the status is checked here
    if (app.tileset < pr.tilesets.size() and !app.assets.status[app.tileset].ok)
    {
      report(app, app.assets.status[app.tileset]);
    }
    // Now the tileset import. Exported outside the project, so importing it back is the
    // across-projects case rather than a file that already resolves.
    file_action(app, FileAction::kSaveTileSet, "smoke_imported.tileset.json");
    break;
  }
  case 53: {
    // The exported file names its atlas as the project stores it, relative to the root. Rewrite
    // that to a bare name, which is what a tileset handed over beside its PNG looks like: it names
    // nothing under this project's root, so before the fix the atlas simply did not load and had to
    // be imported by hand.
    memory::Scope scope{app.memory.frame};
    char* text = nullptr;
    std::size_t size = 0;
    if (!file::read("smoke_imported.tileset.json", app.memory.frame, text, size).ok)
    {
      report(app, Status::error("the exported tileset was not written"));
      break;
    }
    const std::string_view document{text, size};
    const std::string_view stored{"assets/atlases/lvl_demo_atlas.png"};
    const std::size_t at = document.find(stored);
    if (at == std::string_view::npos)
    {
      report(app, Status::error("the exported tileset does not name the atlas copied into the project"));
      break;
    }
    auto rewritten = memory::make_vector<char>(app.memory.frame);
    rewritten.reserve(size);
    for (const char c : document.substr(0, at))
    {
      rewritten.push_back(c);
    }
    for (const char c : std::string_view{"lvl_demo_atlas.png"})
    {
      rewritten.push_back(c);
    }
    for (const char c : document.substr(at + stored.size()))
    {
      rewritten.push_back(c);
    }
    if (!file::write("smoke_imported.tileset.json", rewritten.data(), rewritten.size()).ok)
    {
      report(app, Status::error("could not rewrite the exported tileset"));
      break;
    }
    app.smoke_check.tilesets = app.project->tilesets.size();
    file_action(app, FileAction::kLoadTileSet, "smoke_imported.tileset.json");
    break;
  }
  case 54: {
    project::Project& pr = *app.project;
    if (pr.tilesets.size() != app.smoke_check.tilesets + 1)
    {
      report(app, Status::error("importing a tileset did not add one"));
      break;
    }
    // The import found the atlas beside the file it came from and offered to bring it in, rather
    // than leaving the new tileset with a path that names nothing
    if (app.pending_import.action != FileAction::kAtlasImage)
    {
      report(app, Status::error("importing a tileset did not offer to bring its atlas in"));
      break;
    }
    const project::CopyPlan plan = app.pending_import.plan;
    if (plan.destination != std::string_view{"assets/atlases/lvl_demo_atlas.png"})
    {
      report(app, Status::error(format<200>("the atlas would land at '%s'", plan.destination.c_str())));
    }
    if (!plan.identical)
    {
      report(app, Status::error("the same atlas is already in the project, which the plan should say"));
    }
    // What the prompt's "Copy into the project" button does: the bytes are already there, so this
    // only stores the path -- and the reload it starts is what proves the atlas now resolves
    const Path source = app.pending_import.source;
    app.pending_import = PendingImport{};
    if (const Status copied = project::apply_copy(pr.root.view(), plan, source.view(), app.memory.frame); !copied.ok)
    {
      report(app, copied);
    }
    apply_import(app, FileAction::kAtlasImage, plan.destination.view());
    break;
  }
  case 55:
    if (app.tileset >= app.project->tilesets.size())
    {
      report(app, Status::error("the imported tileset is gone"));
      break;
    }
    if (!app.assets.status[app.tileset].ok)
    {
      report(app, app.assets.status[app.tileset]);
    }
    if (app.project->tilesets[app.tileset].image != std::string_view{"assets/atlases/lvl_demo_atlas.png"})
    {
      report(app, Status::error("an imported tileset's atlas was not stored relative to the root"));
    }
    break;
  case 56: {
    // "Save and switch": the prompt's first button when the open document has changes and another
    // member is about to replace it. The save and the switch are two jobs and only one runs at a
    // time, so the switch has to wait for the save's slot to be free -- it used to be started while
    // the finished save still held it, which only reported "another operation is still running".
    project::Project& pr = *app.project;
    const std::size_t other = (pr.levels[0].name == app.level->settings.name) ? 1 : 0;
    app.smoke_check.level_name.assign(pr.levels[other].name.view());
    app.modified = true;
    request_switch(app, other);
    if (!app.confirm_exit or app.switch_to != other)
    {
      report(app, Status::error("switching with unsaved changes did not ask first"));
      break;
    }
    // What the prompt's "Save and switch" button does
    save_and_switch(app);
    break;
  }
  case 57:
    if (app.level->settings.name != app.smoke_check.level_name.view())
    {
      report(app, Status::error("save and switch saved but did not switch"));
    }
    if (app.modified)
    {
      report(app, Status::error("save and switch left the document unsaved"));
    }
    break;
  case 58: {
    // A region, its ambient tracks, and the delete that takes them with it: the one path a user
    // takes, which a round-trip test over the registry alone would not reach
    level::Registry& reg = app.level->registry;
    const level::Entity region = level::create_region(
      reg,
      "smoke_region",
      level::Position{0.0F, 0.0F},
      level::Extent{
        static_cast<float>(app.level->settings.extents.width), static_cast<float>(app.level->settings.extents.height)},
      level::Region{.biome = "tundra", .reverb = {.wet = 0.3F, .room_size = 0.5F, .damping = 0.4F}});
    level::create_region_track(
      reg, region, level::RegionTrack{.track = "assets/audio/wind.ogg", .season = "winter", .level = 0.6F});
    // An empty season is "every season", which is how always-on ambience is said once
    level::create_region_track(
      reg,
      region,
      level::RegionTrack{.track = "assets/audio/night.ogg", .day_night = level::DayNight::kNight, .level = 0.4F});
    if (level::find_region(reg, "smoke_region") != region)
    {
      report(app, Status::error("the region just made is not findable by name"));
    }
    // A region covering the whole map must not become what every click selects
    const level::Position middle{
      static_cast<float>(app.level->settings.extents.width) * 0.5F,
      static_cast<float>(app.level->settings.extents.height) * 0.5F};
    if (level::pick(reg, middle, 0.5F) == region)
    {
      report(app, Status::error("a region was picked ahead of the objects standing in it"));
    }
    if (level::pick_region(reg, middle) != region)
    {
      report(app, Status::error("the region covering the map was not picked by pick_region"));
    }
    app.entity = region;
    app.smoke_check.tracks = reg.view<level::RegionTrack>().size();
    if (app.smoke_check.tracks != 2UL)
    {
      report(app, Status::error("the region did not take both of its ambient tracks"));
    }
    break;
  }
  case 59: {
    // Delete it the way the panel's row does: a confirmed PendingDelete through process_deletes
    level::Registry& reg = app.level->registry;
    const level::Entity region = level::find_region(reg, "smoke_region");
    if (region == level::kNullEntity)
    {
      report(app, Status::error("the region is gone before it was deleted"));
      break;
    }
    app.pending_delete =
      PendingDelete{.kind = DeleteKind::kObject, .entity = region, .what = "region 'smoke_region'", .confirmed = true};
    process_deletes(app);
    if (level::find_region(reg, "smoke_region") != level::kNullEntity)
    {
      report(app, Status::error("the region survived its delete"));
    }
    if (!reg.view<level::RegionTrack>().empty())
    {
      report(app, Status::error("deleting the region left its ambient tracks behind"));
    }
    if (app.entity != level::kNullEntity)
    {
      report(app, Status::error("the deleted region is still selected"));
    }
    break;
  }
  case 60: {
    // The split tool, through the same calls the window makes: take the palette selection, paint
    // the bottom half of each tile as ground, split. The point of running it here rather than only
    // testing the job is that nothing else checks the atlas actually grows and the tiles come back
    // pointing at their ground -- which happens across a job, its finish_job and an atlas reload
    project::Project& pr = *app.project;
    if (app.tileset >= pr.tilesets.size() or app.assets.images[app.tileset].empty())
    {
      report(app, Status::error("no loaded atlas to split"));
      break;
    }
    app.split.open = true;
    app.selection.retarget(app.tileset);
    app.selection.clear();
    app.selection.set(0, true);
    app.selection.set(1, true);
    if (const Status s = take_split_selection(app); !s.ok)
    {
      report(app, s);
      break;
    }
    if (app.split.count != 2)
    {
      report(app, Status::error("the split tool did not take both selected tiles"));
      break;
    }
    // "Pick similar", which is how the mask is really made. Checked here because the one thing
    // that can quietly be wrong about it is the atlas-space coordinate mapping, and a wrong
    // mapping marks pixels that have nothing to do with the colour clicked
    {
      const image::Image& atlas = app.assets.images[app.tileset];
      const level::TileSet& set = pr.tilesets[app.tileset];
      const level::TileRect r0 = level::tile_rect(set.slice, atlas.width, atlas.height, 0);
      const image::Rgba seed = atlas.at(r0.x + 8, r0.y + 8);
      const auto marked = [&](std::size_t slot) {
        const auto per = static_cast<std::size_t>(app.split.tile_width) * app.split.tile_height;
        const std::uint8_t* m = app.split.mask + slot * per;
        return static_cast<std::size_t>(std::count_if(m, m + per, [](std::uint8_t v) { return v != 0; }));
      };
      // Tight: the flood cannot leave the shade it started in, which on this gradient keeps it
      // inside the tile it was seeded in
      app.split.contiguous = true;
      app.split.tolerance = 0.02F;
      clear_split_mask(app);
      pick_similar(app, 0, 8, 8, true);
      if (marked(0) == 0)
      {
        report(app, Status::error("a contiguous pick did not even take the pixel clicked"));
      }
      if (marked(1) != 0)
      {
        report(app, Status::error("a tight contiguous pick leaked into the neighbouring tile"));
      }
      // Loose: the shades either side of the tile edge are within tolerance, so the flood crosses
      // it -- which is the point, since a thing drawn over several tiles carries on through them
      app.split.tolerance = 0.3F;
      clear_split_mask(app);
      pick_similar(app, 0, 8, 8, true);
      const std::size_t crossed = marked(1);
      if (crossed == 0)
      {
        report(app, Status::error("a contiguous pick did not flow across the tile edge"));
      }
      // Whatever it took, it took pixels of the colour asked for: a mis-mapped mask byte would
      // mark a pixel somewhere else entirely
      for (std::size_t slot = 0; slot < 2; ++slot)
      {
        const level::TileRect r = level::tile_rect(set.slice, atlas.width, atlas.height, app.split.tiles[slot]);
        const auto per = static_cast<std::size_t>(app.split.tile_width) * app.split.tile_height;
        for (int y = 0; y < app.split.tile_height; ++y)
        {
          for (int x = 0; x < app.split.tile_width; ++x)
          {
            if (app.split.mask[slot * per + static_cast<std::size_t>(y) * app.split.tile_width + x] == 0)
            {
              continue;
            }
            const image::Rgba p = atlas.at(r.x + x, r.y + y);
            const int d = std::max(
              {std::abs(p.r - seed.r), std::abs(p.g - seed.g), std::abs(p.b - seed.b), std::abs(p.a - seed.a)});
            if (static_cast<float>(d) / 255.0F > app.split.tolerance + 0.001F)
            {
              report(app, Status::error("a contiguous pick marked a pixel of another colour"));
              y = app.split.tile_height;
              break;
            }
          }
        }
      }
      // Right-clicking takes it back, which is the erase the brush is not
      pick_similar(app, 0, 8, 8, false);
      if (marked(0) != 0 or marked(1) != 0)
      {
        report(app, Status::error("picking with the right button did not take the mask back"));
      }
      // And matching everywhere takes at least as much as the splash the click landed in
      app.split.contiguous = false;
      clear_split_mask(app);
      pick_similar(app, 0, 8, 8, true);
      if (marked(1) < crossed)
      {
        report(app, Status::error("matching the colour everywhere took less than the contiguous pick"));
      }
      clear_split_mask(app);
    }
    app.smoke_tiles_before = pr.tilesets[app.tileset].tiles.size();
    app.smoke_atlas_height = pr.tilesets[app.tileset].image_height;
    app.smoke_split_opaque = smoke_opaque_pixels(app, 1);
    // A radius of 0 paints the one pixel under the cursor, so the mask is exactly the bottom half
    // and the pixel counts afterwards can be compared against it
    app.split.brush = 0;
    // Only the second tile is painted, so the first one is the control: a tile the mask leaves
    // alone must come back with nothing split out of it rather than an empty tile of its own
    for (int y = app.split.tile_height / 2; y < app.split.tile_height; ++y)
    {
      for (int x = 0; x < app.split.tile_width; ++x)
      {
        paint_split_mask(app, 1, x, y, true);
      }
    }
    split_tiles(app);
    break;
  }
  case 61: {
    // The job, its finish_job and the atlas reload have all run by now: the driver skips a frame
    // while any job is in flight
    project::Project& pr = *app.project;
    if (app.tileset >= pr.tilesets.size())
    {
      report(app, Status::error("the tileset went away during the split"));
      break;
    }
    const level::TileSet& ts = pr.tilesets[app.tileset];
    if (ts.image_height <= app.smoke_atlas_height or ts.tiles.size() <= app.smoke_tiles_before)
    {
      report(app, Status::error("the split did not append any tiles to the atlas"));
      break;
    }
    const level::TileIndex ground = ts.tiles[1].beneath_tile;
    if (ground == level::kNoTileIndex or ground < app.smoke_tiles_before)
    {
      report(app, Status::error("the painted tile does not name a newly appended ground tile"));
    }
    if (ts.tiles[0].beneath_tile != level::kNoTileIndex)
    {
      report(app, Status::error("a tile the mask left alone was split anyway"));
    }
    if (!app.assets.status[app.tileset].ok)
    {
      report(app, app.assets.status[app.tileset]);
    }
    // The atlas the tileset now names is the split one, beside the original rather than over it
    if (const std::string_view v = ts.image.view(); v.size() < 10 or v.substr(v.size() - 10) != "-split.png")
    {
      report(app, Status::error(format<200>("the tileset still names '%s'", ts.image.c_str())));
    }
    if (app.split.count != 0)
    {
      report(app, Status::error("the split tool kept its working set after splitting"));
    }
    if (!app.project_modified)
    {
      report(app, Status::error("splitting tiles did not mark the project modified"));
    }
    // View > Ground parts colours the halves that were cut out, which is the only way to see from
    // the map that a split happened at all -- the editor otherwise draws the two together
    app.view.split_parts = SplitParts::kColoured;
    // The pixels were MOVED, not copied: what the tile had is what the two halves have between
    // them, so nothing is drawn twice (once flat and once among the objects) and nothing is lost
    {
      const std::size_t kept = smoke_opaque_pixels(app, 1);
      const std::size_t moved = smoke_opaque_pixels(app, ground);
      if (kept + moved != app.smoke_split_opaque)
      {
        report(
          app,
          Status::error(format<200>(
            "the split tile had %zu opaque pixels and its halves have %zu + %zu",
            app.smoke_split_opaque,
            kept,
            moved)));
      }
      if (kept == 0 or moved == 0)
      {
        report(app, Status::error("the split left one half of the tile empty"));
      }
    }
    break;
  }
  case 62:
    // A frame was drawn with the ground parts coloured; now a frame with them hidden, which is
    // the other way of looking at a split
    app.view.split_parts = SplitParts::kHidden;
    // The Layers panel's "New layer from ground parts", through the button's own command, on a tile
    // layer given one split tile and one whole one
    {
      level::Level& lv = *app.level;
      const std::size_t source = level::add_layer(lv, level::LayerKind::kTiles, "smoke split");
      app.smoke_ground_source = source;
      const auto id = static_cast<level::TileSetId>(app.tileset);
      // Nothing split on it yet: that is said, and no layer is made
      const std::size_t before = lv.layers.size();
      if (level::add_ground_layer(app.project->tilesets, lv, source) != 0 or lv.layers.size() != before)
      {
        report(app, Status::error("a layer with no split tiles still gave a ground layer"));
      }
      auto& cells = level::plane<level::TileGrid>(lv.layers[source]);
      cells.at(0, 0) = level::TileRef{id, 0};
      cells.at(1, 0) = level::TileRef{id, 1};
      app.layer = source;
      add_ground_layer(app, source);
      if (
        lv.layers.size() != before + 1 or app.layer != source or lv.layers[source].name.view() != "smoke split ground")
      {
        report(app, Status::error("the ground layer was not made below its source and selected"));
        break;
      }
      const auto& ground = level::plane<level::TileGrid>(lv.layers[source]);
      const level::TileRef part{id, app.project->tilesets[app.tileset].tiles[1].beneath_tile};
      if (!ground.at(0, 0).empty() or ground.at(1, 0) != part)
      {
        report(app, Status::error("the ground layer does not hold exactly the split tile's ground part"));
      }
    }
    break;
  case 63:
    // A frame was drawn with the ground layer in place; the later steps know nothing of these two
    if (app.level->layers.size() >= app.smoke_ground_source + 2)
    {
      level::remove_layer(*app.level, app.smoke_ground_source + 1);
      level::remove_layer(*app.level, app.smoke_ground_source);
      app.layer = 0;
      invalidate_view(app);
    }
    // Both ways exercised; back to drawing the map as it is
    app.view.split_parts = SplitParts::kDrawn;
    // Quitting with unsaved changes asks first; Cancel keeps the editor open
    app.modified = true;
    request_exit(app);
    if (app.exit or !app.confirm_exit)
    {
      report(app, Status::error("quitting with unsaved changes did not ask first"));
    }
    break;
  case 64:
    // The prompt was drawn; choose Cancel
    if (!ImGui::IsPopupOpen("Unsaved changes") or app.exit)
    {
      report(app, Status::error("the unsaved-changes prompt is not showing"));
    }
    app.confirm_exit = false;
    break;
  case 65: {
    // Dragging a Layers panel row: where a drop lands, and the move it makes. Three rows drawn top
    // layer first, each 10 high: above the list is the top layer, below it is layer 0
    const std::array<float, 3> bottoms = {10.0F, 20.0F, 30.0F};
    if (
      layer_drop_target(bottoms.data(), 3, -5.0F) != 2 or layer_drop_target(bottoms.data(), 3, 15.0F) != 1 or
      layer_drop_target(bottoms.data(), 3, 99.0F) != 0)
    {
      report(app, Status::error("a dragged layer row does not land on the row under the mouse"));
      break;
    }
    level::Level& lv = *app.level;
    if (lv.layers.size() < 2)
    {
      report(app, Status::error("the demo level has too few layers to reorder"));
      break;
    }
    const std::size_t top = lv.layers.size() - 1;
    const Name bottom_name = lv.layers[0].name;
    reorder_layer(app, 0, top);
    if (lv.layers[top].name != bottom_name or app.layer != top)
    {
      report(app, Status::error("dropping layer 0 on the top row did not move it there and keep it selected"));
      break;
    }
    reorder_layer(app, top, 0);
    // Picked up with no button held: the next frame's panel must put it back rather than drop it
    app.layer_drag = LayerDrag{.from = 0, .active = true};
    app.panels.layers = true;
    break;
  }
  case 66:
    if (app.layer_drag.active)
    {
      report(app, Status::error("a layer row picked up without the button held was not put back"));
    }
    break;
  case 67: {
    // Alt over the map names the topmost tile layer drawn at the cursor. Find a cell whose top tile
    // is on some layer below the highest tile layer, copy that tile up onto the highest one, and the
    // answer must follow it up -- then hiding the highest must look through it again
    level::Level& lv = *app.level;
    std::size_t highest = lv.layers.size();
    for (std::size_t n = lv.layers.size(); n-- > 0;)
    {
      if (lv.layers[n].kind == level::LayerKind::kTiles)
      {
        highest = n;
        break;
      }
    }
    if (highest == lv.layers.size())
    {
      report(app, Status::error("the demo level has no tile layer to look for the top tile on"));
      break;
    }
    auto& top = level::plane<level::TileGrid>(lv.layers[highest]);
    bool checked = false;
    for (int y = 0; y < top.extents.height and !checked; ++y)
    {
      for (int x = 0; x < top.extents.width and !checked; ++x)
      {
        const level::Cell c{x, y};
        const std::size_t below = top_tile_layer(app, c);
        if (below >= highest or !top.at(c).empty())
        {
          continue;
        }
        checked = true;
        top.at(c) = level::plane<level::TileGrid>(lv.layers[below]).at(c);
        // Alt+right-click answers both halves of one question -- which layer draws this cell,
        // and which tile it draws it with -- so the peek takes the tile as the eyedropper does
        app.selection.set(0, true);
        app.group = GroupSelection{.tileset = app.tileset, .group = 0};
        pick_tile_into_palette(app, top.at(c));
        if (app.paint.tile != top.at(c) or app.tile != top.at(c).tile or app.tileset != top.at(c).tileset)
        {
          report(app, Status::error("taking a tile from the map did not make it the palette's"));
        }
        if (app.selection.count != 0 or app.group.group != level::kNoGroup)
        {
          report(app, Status::error("taking a tile left another answer to what a stamp writes"));
        }
        const std::size_t raised = top_tile_layer(app, c);
        lv.layers[highest].visible = false;
        const std::size_t hidden = top_tile_layer(app, c);
        lv.layers[highest].visible = true;
        top.at(c) = level::TileRef{};
        if (raised != highest)
        {
          report(app, Status::error("the top tile layer at a cell is not the highest one drawn there"));
        }
        else if (hidden != below)
        {
          report(app, Status::error("a hidden tile layer was not looked through for the top tile"));
        }
      }
    }
    if (!checked)
    {
      report(app, Status::error("no cell of the demo level has a tile under an empty top layer"));
    }
    break;
  }
  case 68: {
    // The Objects panel's right-click menus: centering on a marker, and the Region tool drawing a
    // region and then redrawing it, which is what "Draw its rectangle" arms
    level::Registry& reg = app.level->registry;
    app.smoke_marker = level::create_marker(reg, "smoke_center", "spawn", level::Position{3.5F, 2.5F});
    center_view_on(app, app.smoke_marker);
    const std::size_t regions = reg.view<level::Region>().size();
    // Corners given the wrong way round on purpose: the drag can go either way
    const level::Entity region = commit_region_rect(app, level::Cell{5, 2}, level::Cell{2, 4});
    if (
      region == level::kNullEntity or reg.view<level::Region>().size() != regions + 1 or
      reg.get<level::Position>(region).x != 2.0F or reg.get<level::Position>(region).y != 2.0F or
      reg.get<level::Extent>(region).width != 4.0F or reg.get<level::Extent>(region).height != 3.0F)
    {
      report(app, Status::error("the Region tool did not make a region covering the rectangle dragged"));
      break;
    }
    app.region_redraw = region;
    if (
      commit_region_rect(app, level::Cell{1, 1}, level::Cell{1, 1}) != region or
      reg.view<level::Region>().size() != regions + 1 or reg.get<level::Extent>(region).width != 1.0F or
      app.region_redraw != level::kNullEntity)
    {
      report(app, Status::error("redrawing a region's rectangle did not replace that region's"));
      break;
    }
    app.properties_window = true;
    break;
  }
  case 69: {
    level::Registry& reg = app.level->registry;
    const View& v = app.view;
    const float mid_x = v.x + v.canvas_w / v.cell_pixels * 0.5F;
    const float mid_y = v.y + v.canvas_h / v.cell_pixels * 0.5F;
    if (v.canvas_w <= 0.0F or std::abs(mid_x - 3.5F) > 0.01F or std::abs(mid_y - 2.5F) > 0.01F)
    {
      report(app, Status::error("centering on a marker did not put it in the middle of the viewport"));
    }
    // One window serves every kind, and it follows the selection, so its title names whatever is
    // picked rather than the object it was opened on
    const ImGuiWindow* window = ImGui::FindWindowByName("###Object properties");
    if (window == nullptr or !(window->WasActive or window->Active))
    {
      report(app, Status::error("the object properties window was not drawn"));
    }
    else if (std::string_view{window->Name}.find("Region '") == std::string_view::npos)
    {
      report(app, Status::error(format<200>("the properties window is titled '%s'", window->Name)));
    }
    // Selecting a marker instead walks it along, which is what following the selection buys
    app.entity = app.smoke_marker;
    while (true)
    {
      const auto view = reg.view<level::Region>();
      if (view.begin() == view.end())
      {
        break;
      }
      // Taken one at a time and the view rebuilt: destroy_region removes the region AND its
      // tracks, so iterating the view while destroying through it walks freed storage
      level::destroy_region(reg, *view.begin());
    }
    reg.destroy(app.smoke_marker);
    app.properties_window = false;
    app.entity = level::kNullEntity;
    break;
  }
  case 70: {
    // A marker's TYPE is what a game places something at, so the project keeps a list of the ones
    // it uses -- and the list has to be filled in from the levels themselves, not only from the
    // editor's own combo, or a project built by hand or by another tool would show none
    project::Project& pr = *app.project;
    level::Registry& reg = app.level->registry;
    const std::size_t before = pr.marker_types.size();
    const level::Entity marker = level::create_marker(reg, "smoke_spawn", "chest", level::Position{2.5F, 2.5F});
    app.project_modified = false;
    refresh_level_entry(app, app.path.view());
    if (project::find_marker_type(pr, "chest") == pr.marker_types.size())
    {
      report(app, Status::error("saving the level did not record its marker's type in the project"));
    }
    if (pr.marker_types.size() != before + 1 or !app.project_modified)
    {
      report(app, Status::error("recording a new marker type did not mark the project modified"));
    }
    // Idempotent: a project opened twice must not grow a second copy of every type
    app.project_modified = false;
    refresh_level_entry(app, app.path.view());
    if (pr.marker_types.size() != before + 1 or app.project_modified)
    {
      report(app, Status::error("the marker's type was recorded twice"));
    }
    // Removing it from the list leaves the marker carrying it: the list says which types the
    // project uses and is not what gives a marker its meaning
    project::remove_marker_type(pr, project::find_marker_type(pr, "chest"));
    if (reg.get<level::Marker>(marker).type != std::string_view{"chest"})
    {
      report(app, Status::error("removing a marker type changed the marker carrying it"));
    }
    reg.destroy(marker);
    break;
  }
  case 71: {
    // A layer that animates: the frames on the tileset, the rate on the layer. Checked here
    // because the two halves are authored in different panels and nothing else would notice if
    // one of them stopped reaching the other.
    project::Project& pr = *app.project;
    level::Level& lv = *app.level;
    if (app.tileset >= pr.tilesets.size())
    {
      report(app, Status::error("no tileset to animate"));
      break;
    }
    level::TileSet& ts = pr.tilesets[app.tileset];
    const std::size_t tiles = level::find_layer(lv, level::LayerKind::kTiles);
    if (tiles >= lv.layers.size() or ts.tiles.size() < 4)
    {
      report(app, Status::error("no tile layer to animate"));
      break;
    }
    const level::TileIndex cycle[] = {1, 2, 3};
    level::set_animation(ts, cycle, 3);
    if (level::find_animation(ts, 1) == nullptr)
    {
      report(app, Status::error("the cycle was not recorded on the tileset"));
    }
    // One counter, wrapping on the cycle's own length
    if (
      level::animation_frame(ts, 1, 0) != 1 or level::animation_frame(ts, 1, 2) != 3 or
      level::animation_frame(ts, 1, 3) != 1)
    {
      report(app, Status::error("the cycle does not wrap on its own length"));
    }
    // A tile with no cycle is itself whatever the frame, which is what lets the viewport ask for
    // every cell without first asking whether this one animates
    if (level::animation_frame(ts, 0, 2) != 0)
    {
      report(app, Status::error("a tile with no cycle moved"));
    }
    lv.layers[tiles].animation_fps = 4.0F;
    plane<level::TileGrid>(lv.layers[tiles]).at(0, 0) = level::TileRef{static_cast<level::TileSetId>(app.tileset), 1};
    // The palette selects by tile index, so a cycle comes out in atlas order and the real order
    // is put in afterwards one frame at a time. Checked here because the arrows are the only way
    // to say an order the atlas does not already have, and a ping-pong at all.
    {
      const std::size_t cycle = 0;
      if (!level::move_animation_frame(ts, cycle, 2, 1))
      {
        report(app, Status::error("a frame could not be moved within its cycle"));
      }
      if (level::animation_frame(ts, 1, 1) != 3 or level::animation_frame(ts, 1, 2) != 2)
      {
        report(app, Status::error("moving a frame did not change the order the cycle runs in"));
      }
      if (ts.animations[cycle].tile != 1)
      {
        report(app, Status::error("moving a later frame re-keyed the cycle"));
      }
      // A frame twice is a ping-pong, which no order of distinct frames can say
      if (!level::insert_animation_frame(ts, cycle, 3, 3) or level::animation_frame(ts, 1, 3) != 3)
      {
        report(app, Status::error("a frame could not be repeated"));
      }
      level::erase_animation_frame(ts, cycle, 3);
      if (ts.animations[cycle].count != 3)
      {
        report(app, Status::error("removing a frame did not shorten the cycle"));
      }
      // Put it back the way the rest of the step expects
      if (!level::move_animation_frame(ts, cycle, 2, 1))
      {
        report(app, Status::error("a frame could not be moved back"));
      }
    }

    // Alt+click in the palette takes the whole cycle, which is what "Cycle from the palette
    // selection" re-cuts from -- so taking one and re-cutting it must give the same cycle back
    app.selection.retarget(app.tileset);
    app.selection.clear();
    for (std::size_t f = 0; f < level::find_animation(ts, 1)->count; ++f)
    {
      app.selection.set(level::find_animation(ts, 1)->frames[f], true);
    }
    app.selection.anchor = 1;
    app.tile = 1;
    if (app.selection.count != 3 or !app.selection.has(2) or !app.selection.has(3))
    {
      report(app, Status::error("taking the cycle did not select its frames"));
    }
    // Pointed at a LATER frame, which is as likely as frame 0: the cycle is keyed by its first
    // frame, so asking by the key alone finds nothing from where the user is looking
    if (level::find_animation(ts, 2) != nullptr)
    {
      report(app, Status::error("a later frame should not key a cycle of its own"));
    }
    if (level::find_animation_with_frame(ts, 2) == nullptr or level::find_animation_with_frame(ts, 2)->tile != 1)
    {
      report(app, Status::error("a later frame did not find the cycle it belongs to"));
    }
    {
      const auto frames = selected_tiles(app, app.memory.frame);
      level::set_animation(ts, frames.data(), frames.size());
      const level::TileAnimation* recut = level::find_animation(ts, 1);
      if (recut == nullptr or recut->count != 3 or recut->frames[1] != 2 or recut->frames[2] != 3)
      {
        report(app, Status::error("re-cutting the taken cycle did not give the same cycle back"));
      }
    }
    // View > Animate is the only thing that plays it here; off, the map is frame 0, which is
    // what the cells hold
    app.view.animate = true;
    app.modified = true;
    app.project_modified = true;
    break;
  }
  case 72:
    // Drawn for a frame with the cycles running; back to the map as its cells hold it
    app.view.animate = false;
    break;
  case 73: {
    // Sprite sequences, in gft's own format. Run through the editor's own calls rather than only
    // the model's, because the atlas goes through a second arena, project::resolve and a texture
    // upload that nothing else in the editor exercises.
    project::Project& pr = *app.project;
    if (app.tileset >= pr.tilesets.size() or pr.tilesets[app.tileset].image.empty())
    {
      report(app, Status::error("no tileset atlas to cut sprites from"));
      break;
    }
    const std::size_t sheet = project::add_sprite_sheet(pr, "smoke_sprites");
    if (sheet == project::kNoSpriteSheet)
    {
      report(app, Status::error("the sprite sheet was not added"));
      break;
    }
    // The demo atlas, already copied into the project and therefore stored relative to its root
    pr.sprites[sheet].atlas = pr.tilesets[app.tileset].image;
    app.sprite.sheet = sheet;
    app.sprite.open = true;
    app.animation.open = true;

    const level::FrameGroup groups[] = {
      {.layout = level::FrameLayout::kGrid, .rect = {0, 0, 16, 16}, .aabb = {4, 10, 8, 6}, .rows = 1, .cols = 4},
      {.rect = {0, 16, 16, 16}, .aabb = {4, 10, 8, 6}}};
    if (level::set_sequence(pr.sprites[sheet], "smoke_walk_down", groups, 2) == level::kNoSequence)
    {
      report(app, Status::error("the sequence was not cut onto the sheet"));
      break;
    }
    if (level::set_sequence(pr.sprites[sheet], "smoke_walk_up", groups, 1) == level::kNoSequence)
    {
      report(app, Status::error("the second sequence was not cut onto the sheet"));
    }
    const level::SpriteSheet& cut = pr.sprites[sheet];
    if (level::frame_count(cut, cut.sequences[0]) != 5)
    {
      report(app, Status::error("a grid of four and a single frame did not come to five frames"));
    }
    // The fourth frame of a 1x4 row sits three frame-widths along, which is the whole of what a
    // grid layout means and the one thing a wrong reading gets wrong silently
    level::SpriteFrame frame;
    if (!level::sequence_frame(cut, cut.sequences[0], 3, frame) or frame.rect.x != 48 or frame.rect.y != 0)
    {
      report(app, Status::error("the grid's frames do not step across the atlas"));
    }
    if (project::find_sequence(pr, "smoke_walk_down").sheet != sheet)
    {
      report(app, Status::error("a sequence was not found across the project's sheets"));
    }
    // The editor-only half: decoded into Memory::sprites, resolved against the project root
    const SpriteAtlas* atlas = sprite_atlas(app, sheet);
    if (atlas == nullptr or !atlas->status.ok or !atlas->texture.valid())
    {
      report(
        app,
        Status::error(format<200>(
          "the sprite atlas did not load: %s", (atlas == nullptr) ? "no slot" : atlas->status.message.c_str())));
    }
    app.project_modified = true;
    break;
  }
  case 74: {
    // The bindings: a whole row filled from one naming stem, which is what makes a grid of 120
    // cells bearable, and a cell naming nothing kept red rather than dropped
    project::Project& pr = *app.project;
    const std::size_t set = project::add_animation_set(pr, "smoke_animation");
    if (set == project::kNoAnimationSet)
    {
      report(app, Status::error("the animation set was not added"));
      break;
    }
    app.animation.set = set;
    app.animation.action = level::name_index(level::kActionNames, "Move");
    app.animation.fill_stem.assign("smoke_walk");
    fill_animation_row(app, pr.animations[set], app.animation.action, false);
    // Two of the eight directions have a sequence; the other six name nothing and are left alone
    if (app.animation.filled != 2 or app.animation.fill_missing != 6)
    {
      report(
        app,
        Status::error(format<200>(
          "filling the row bound %zu and missed %zu, expected 2 and 6",
          app.animation.filled,
          app.animation.fill_missing)));
    }
    const level::AnimationSet& filled = pr.animations[set];
    const std::size_t down = level::find_binding(filled, "Move", "Down");
    if (down == level::kNoBinding or filled.bindings[down].entry.frames != std::string_view{"smoke_walk_down"})
    {
      report(app, Status::error("the Move/Down cell was not bound from the stem"));
    }
    if (level::find_binding(filled, "Move", "Left") != level::kNoBinding)
    {
      report(app, Status::error("a direction naming no sequence was bound anyway"));
    }
    // A binding naming nothing is a thing to fix, so it is kept and shown rather than emptied
    if (!level::set_binding(pr.animations[set], "Idle", "Down", level::AnimationEntry{.frames = "smoke_missing"}))
    {
      report(app, Status::error("a binding could not be added by hand"));
    }
    if (project::find_sequence(pr, "smoke_missing").found())
    {
      report(app, Status::error("'smoke_missing' should name nothing"));
    }
    // An action this build of lvl has no row for still round-trips, so a gft that gains one loses
    // nothing in the meantime
    if (!level::set_binding(pr.animations[set], "Swim", "Left", level::AnimationEntry{.frames = "smoke_walk_up"}))
    {
      report(app, Status::error("an unknown action could not be bound"));
    }
    if (level::known_binding(pr.animations[set], pr.animations[set].bindings.back()))
    {
      report(app, Status::error("'Swim' should not be an action lvl knows"));
    }
    app.project_modified = true;
    break;
  }
  case 75: {
    // Written to disk and read back: the manifest names each sheet's and set's own file, and the
    // sheet comes back with the frames, boxes and layouts the editor cut
    if (app.project_path.empty())
    {
      report(app, Status::error("no project manifest to save the sprites into"));
      break;
    }
    file_action(app, FileAction::kSaveProjectAs, app.project_path.c_str());
    if (!file::exists("smoke_project/sprites/smoke_sprites.sprite.json"))
    {
      report(app, Status::error("the sprite sheet was not written into the project's sprites folder"));
    }
    if (!file::exists("smoke_project/animation/smoke_animation.animation.json"))
    {
      report(app, Status::error("the animation set was not written into the project's animation folder"));
    }
    break;
  }
  case 76: {
    // Read back over the sheet of that name rather than beside it, which is what interning buys
    project::Project& pr = *app.project;
    const std::size_t before = pr.sprites.size();
    file_action(app, FileAction::kLoadSpriteSheet, "smoke_project/sprites/smoke_sprites.sprite.json");
    if (pr.sprites.size() != before)
    {
      report(app, Status::error("reading the sheet back left two of it"));
      break;
    }
    const std::size_t sheet = project::find_sprite_sheet(pr, "smoke_sprites");
    if (sheet == project::kNoSpriteSheet)
    {
      report(app, Status::error("the sheet did not come back under its own name"));
      break;
    }
    const level::SpriteSheet& back = pr.sprites[sheet];
    if (back.sequences.size() != 2 or back.groups.size() != 3)
    {
      report(app, Status::error("the sheet did not come back with its sequences and groups"));
      break;
    }
    if (back.groups[0].layout != level::FrameLayout::kGrid or back.groups[0].cols != 4)
    {
      report(app, Status::error("the grid layout did not survive the round trip"));
    }
    if (back.groups[0].aabb != (level::PixelRect{4, 10, 8, 6}))
    {
      report(app, Status::error("the collision box did not survive the round trip"));
    }
    // The atlas still resolves, which is what adopting it on import is for
    const SpriteAtlas* atlas = sprite_atlas(app, sheet);
    if (atlas == nullptr or !atlas->status.ok)
    {
      report(app, Status::error("the sheet read back from the project has no atlas"));
    }
    break;
  }
  case 77: {
    // Deleting a sequence through the panel's own confirmed delete leaves every binding naming it
    // dangling -- which is what makes one deleted by mistake something to put back
    project::Project& pr = *app.project;
    const std::size_t set = project::find_animation_set(pr, "smoke_animation");
    const std::size_t sheet = project::find_sprite_sheet(pr, "smoke_sprites");
    if (set == project::kNoAnimationSet or sheet == project::kNoSpriteSheet)
    {
      report(app, Status::error("the sprite sheet or animation set went away"));
      break;
    }
    const std::size_t down = level::find_binding(pr.animations[set], "Move", "Down");
    if (down == level::kNoBinding)
    {
      report(app, Status::error("the Move/Down binding went away"));
      break;
    }
    // Assigned rather than requested, since request_delete takes "confirmed" from the Shift key
    app.pending_delete = PendingDelete{
      .kind = DeleteKind::kSpriteSequence,
      .index = level::find_sequence(pr.sprites[sheet], "smoke_walk_down"),
      .owner = sheet,
      .what = "sequence 'smoke_walk_down'",
      .confirmed = true};
    // Selected now so the NEXT frame's Begin returns true: both windows are docked as tabs, and a
    // window whose tab is not selected draws no body at all -- which is why the busy path below
    // has to be reached with the window really on screen, as it was when this aborted for real
    ImGui::SetWindowFocus("Sprite sheets");
    // process_deletes runs after the panels, so the check is the next step's
    break;
  }
  case 78: {
    project::Project& pr = *app.project;
    const std::size_t sheet = project::find_sprite_sheet(pr, "smoke_sprites");
    const std::size_t set = project::find_animation_set(pr, "smoke_animation");
    if (sheet == project::kNoSpriteSheet or set == project::kNoAnimationSet)
    {
      report(app, Status::error("the sprite sheet or animation set went away"));
      break;
    }
    if (level::find_sequence(pr.sprites[sheet], "smoke_walk_down") != level::kNoSequence)
    {
      report(app, Status::error("the sequence was not deleted"));
    }
    if (level::validate_sequences(pr.sprites[sheet]) != 0)
    {
      report(app, Status::error("deleting a sequence left the sheet's frame table unpacked"));
    }
    const std::size_t down = level::find_binding(pr.animations[set], "Move", "Down");
    if (down == level::kNoBinding)
    {
      report(app, Status::error("deleting a sequence also dropped the binding naming it"));
      break;
    }
    if (project::find_sequence(pr, pr.animations[set].bindings[down].entry.frames.view()).found())
    {
      report(app, Status::error("the binding still resolves to a sequence that has gone"));
    }
    // Both windows are left OPEN and a save job started under them, because the frame AFTER a
    // smoke step draws the panels: so the next frame draws them while a job is in flight. That is
    // the one state they are otherwise never drawn in -- and the state in which a window that ends
    // itself twice (skip_while_busy already ends it) aborts on ImGui's "Calling End() too many
    // times". Ctrl+S with the Sprite sheets window open is exactly that, so it is checked here.
    if (!app.sprite.open or !app.animation.open)
    {
      report(app, Status::error("the sprite windows should still be open for the save that follows"));
    }
    if (!ImGui::FindWindowByName("Sprite sheets")->WasActive)
    {
      report(app, Status::error("the Sprite sheets window is not on screen to be drawn while busy"));
      break;
    }
    file_action(app, FileAction::kSaveLevel, "smoke_project/levels/demo.json");
    if (!busy(app))
    {
      report(app, Status::error("the save did not start a job for the window to be drawn under"));
      break;
    }
    // Drawn HERE rather than left to the next frame, because a save of this level finishes before
    // the frame after it draws anything -- so waiting would not reliably put the window on screen
    // while a job is in flight. ImGui allows a second Begin/End on a window within one frame (it
    // appends), and the busy path is one line and an End, so this is the real call in the real
    // state: a window that ends itself twice aborts right here.
    sprite_window(app);
    ImGui::SetWindowFocus("Object animations");
    break;
  }
  case 79: {
    // The same for the other window, a step later because only one docked tab is selected at once
    if (!ImGui::FindWindowByName("Object animations")->WasActive)
    {
      report(app, Status::error("the Object animations window is not on screen to be drawn while busy"));
      break;
    }
    file_action(app, FileAction::kSaveLevel, "smoke_project/levels/demo.json");
    if (!busy(app))
    {
      report(app, Status::error("the save did not start a job for the window to be drawn under"));
      break;
    }
    animation_window(app);
    app.sprite.open = false;
    app.animation.open = false;
    break;
  }
  case 80: {
    // Weather: an effect over one of the sprite sheet's own sequences, a pattern of two tiers, and
    // a region following it -- the whole chain a game reads, made the way a user makes it
    project::Project& pr = *app.project;
    const std::size_t rain = project::add_weather_effect(pr, "smoke_rain");
    if (rain == level::kNoWeatherEffect)
    {
      report(app, Status::error("could not add a weather effect"));
      break;
    }
    if (pr.sprites.empty() or pr.sprites[0].sequences.empty())
    {
      report(app, Status::error("no sprite sequence for the weather effect to draw"));
      break;
    }
    pr.weather_effects[rain].sequence = pr.sprites[0].sequences[0].name;
    pr.weather_effects[rain].drift_y = 300.0F;
    pr.weather_effects[rain].opacity = 0.6F;
    pr.weather_effects[rain].fps = 8.0F;
    const std::size_t splash = project::add_weather_effect(pr, "smoke_splash");
    if (splash == level::kNoWeatherEffect)
    {
      report(app, Status::error("could not add the underlay effect"));
      break;
    }
    pr.weather_effects[splash].sequence = pr.sprites[0].sequences[0].name;
    pr.weather_effects[splash].layer = level::WeatherLayer::kUnderlay;

    const std::size_t pattern = project::add_weather_pattern(pr, "smoke_weather");
    if (pattern == level::kNoWeatherPattern)
    {
      report(app, Status::error("could not add a weather pattern"));
      break;
    }
    // Deliberately heaviest-first, to check the tiers come back sorted by level
    if (
      !project::add_weather_tier(
        pr,
        pattern,
        level::WeatherTier{
          .level = 20, .overlay = "smoke_rain", .underlay = "smoke_splash", .statuses = {.wet = 30}}) or
      !project::add_weather_tier(pr, pattern, level::WeatherTier{.level = 3, .overlay = "smoke_rain"}))
    {
      report(app, Status::error("could not add the weather tiers"));
      break;
    }
    if (pr.weather_tiers.size() != 2 or pr.weather_tiers[0].level != 3)
    {
      report(app, Status::error("a pattern's tiers are not sorted by level"));
      break;
    }
    if (level::validate_patterns(pr.weather_patterns, pr.weather_tiers) != 0)
    {
      report(app, Status::error("the weather tiers do not pack the project's table"));
      break;
    }
    // The lookup gft reads: below the lightest threshold nothing falls, and the heaviest tier the
    // shed reaches is what draws
    const std::string_view season = view_season(app);
    if (level::tier_at(pr.weather_patterns, pr.weather_tiers, pattern, season, 2) != level::kNoWeatherTier)
    {
      report(app, Status::error("weather fell below the lightest tier's threshold"));
      break;
    }
    const std::size_t heavy = level::tier_at(pr.weather_patterns, pr.weather_tiers, pattern, season, 50);
    if (heavy == level::kNoWeatherTier or pr.weather_tiers[heavy].level != 20)
    {
      report(app, Status::error("the heaviest tier the shed reaches is not what draws"));
      break;
    }
    // A region follows it, which is how an effect is assigned to a place
    // A region of its own: the one made earlier in this session was deleted by the delete test
    const level::Entity place = commit_region_rect(app, level::Cell{2, 2}, level::Cell{12, 12});
    level::Registry& reg = app.level->registry;
    if (place == level::kNullEntity or !reg.all_of<level::Region>(place))
    {
      report(app, Status::error("no region to give the weather pattern to"));
      break;
    }
    reg.get<level::Region>(place).weather = "smoke_weather";
    // The lookup a region goes through, which is what says the name really resolves
    if (project::weather_of(pr, reg.get<level::Region>(place)) != pattern)
    {
      report(app, Status::error("the region's weather name does not resolve to its pattern"));
      break;
    }
    // And one season follows a pattern of its own, which beats the region's field for that season
    // alone -- the whole point being two patterns reused rather than a third holding both's tiers
    const std::size_t calm = project::add_weather_pattern(pr, "smoke_calm");
    if (calm == level::kNoWeatherPattern)
    {
      report(app, Status::error("a second weather pattern could not be added"));
      break;
    }
    if (pr.seasons.empty())
    {
      report(app, Status::error("the project has no seasons to give weather to"));
      break;
    }
    const Name winter = pr.seasons.back().name;
    level::create_region_weather(reg, place, winter.view(), "smoke_calm");
    if (
      project::weather_of(pr, reg, place, winter.view()) != calm or
      project::weather_of(pr, reg, place, season) != pattern)
    {
      report(app, Status::error("a season's own weather pattern does not beat the region's"));
      break;
    }
    // Naming the season twice replaces its row rather than leaving two for the lookup to choose
    // between
    level::create_region_weather(reg, place, winter.view(), "smoke_weather");
    if (reg.view<level::RegionWeather>().size() != 1UL)
    {
      report(app, Status::error("naming one season twice left two rows for it"));
      break;
    }
    level::create_region_weather(reg, place, winter.view(), "smoke_calm");
    // And the repeat is drawn over the viewport for a frame, which is the screen-repeat path
    app.weather.open = true;
    app.weather.effect = rain;
    app.weather.pattern = pattern;
    app.weather.preview = true;
    app.project_modified = true;
    break;
  }
  case 81: {
    // The preview drew a frame without complaint; put it away and write the project, so the
    // weather really goes through the manifest rather than only through the model
    if (!app.weather.preview)
    {
      report(app, Status::error("the weather preview turned itself off"));
      break;
    }
    // The axis an effect does NOT repeat along is a single band, and a band pulled back by a phase
    // it has nothing to wrap against sits a whole tile off the canvas and draws nothing -- which
    // looks exactly like weather that is simply not falling, so the numbers are checked here
    // rather than left to the eye. (`kHorizontal` and `kVertical` were both invisible for that.)
    constexpr float kOrigin = 100.0F;
    constexpr float kSize = 500.0F;
    constexpr float kTile = 128.0F;
    const WeatherSpan tiled = weather_span(kOrigin, kSize, kTile, 40.0F, true);
    if (tiled.from >= kOrigin or tiled.to < kOrigin + kSize)
    {
      report(app, Status::error("a tiled weather axis should start off the canvas and cover all of it"));
    }
    const WeatherSpan band = weather_span(kOrigin, kSize, kTile, 40.0F, false);
    if (band.to <= band.from)
    {
      report(app, Status::error("a weather band should be drawn once rather than not at all"));
    }
    if (band.from < kOrigin or band.from >= kOrigin + kSize)
    {
      report(app, Status::error("a weather band should be anchored inside the canvas, not off it"));
    }
    // And the one-band path is drawn for real on the next frame, so the branch is exercised and
    // not only measured
    app.project->weather_effects[app.weather.effect].repeat = level::WeatherRepeat::kHorizontal;
    break;
  }
  case 82:
    // Back to a field, put the preview away, and write the project, so the weather really goes
    // through the manifest rather than only through the model
    app.weather.preview = false;
    app.weather.open = false;
    app.project->weather_effects[app.weather.effect].repeat = level::WeatherRepeat::kBoth;
    file_action(app, FileAction::kSaveProjectAs, "smoke_project/project.json");
    break;
  case 83: {
    // The manifest on disk says what the editor was holding -- the effects, the pattern and its
    // tiers, written by the same save a user's Ctrl+S makes
    memory::Scope scope{app.memory.frame};
    char* text = nullptr;
    std::size_t size = 0;
    if (const Status read = file::read("smoke_project/project.json", app.memory.frame, text, size); !read.ok)
    {
      report(app, Status::error("could not read back the manifest the weather was saved into"));
      break;
    }
    const std::string_view manifest{text, size};
    if (
      manifest.find("weather_effects") == std::string_view::npos or
      manifest.find("smoke_weather") == std::string_view::npos or
      manifest.find("smoke_splash") == std::string_view::npos)
    {
      report(app, Status::error("the manifest does not carry the weather the project was holding"));
      break;
    }
    break;
  }
  case 84: {
    // A region's weather pattern is edited in the Object properties window, and that window takes
    // the same care the sprite windows do: skip_while_busy ends it, so a second End() under a job
    // in flight aborts on ImGui's "Calling End() too many times". Ctrl+S with it open is exactly
    // that state, and it is the window the weather combo lives in, so it is checked here.
    level::Registry& reg = app.level->registry;
    level::Entity region = level::kNullEntity;
    for (const level::Entity e : reg.view<level::Region>())
    {
      region = e;
      break;
    }
    if (region == level::kNullEntity)
    {
      report(app, Status::error("no region left to show in the object properties window"));
      break;
    }
    app.entity = region;
    app.properties_window = true;
    app.weather.open = true;
    break;
  }
  case 85: {
    // Active, not WasActive: that is last frame's state, and the panels have already drawn this
    // one by the time a step runs, so Active is what says the window is really on screen now
    const ImGuiWindow* win = ImGui::FindWindowByName("###Object properties");
    if (win == nullptr or !win->Active)
    {
      report(app, Status::error("the object properties window is not on screen to be drawn while busy"));
      break;
    }
    file_action(app, FileAction::kSaveLevel, "smoke_project/levels/demo.json");
    if (!busy(app))
    {
      report(app, Status::error("the save did not start a job for the properties window to be drawn under"));
      break;
    }
    // Drawn from the step itself, in the frame the job was started in: see step 78
    object_properties_window(app);
    break;
  }
  case 86: {
    // And the Weather window, which is drawn under a job the same way
    const ImGuiWindow* win = ImGui::FindWindowByName("Weather");
    if (win == nullptr or !win->Active)
    {
      report(app, Status::error("the weather window is not on screen to be drawn while busy"));
      break;
    }
    file_action(app, FileAction::kSaveLevel, "smoke_project/levels/demo.json");
    if (!busy(app))
    {
      report(app, Status::error("the save did not start a job for the weather window to be drawn under"));
      break;
    }
    weather_window(app);
    app.properties_window = false;
    app.weather.open = false;
    break;
  }
  case 87:
    // A docked window whose tab is not selected draws no body, and so would never open the prompt.
    // Selected a step ahead of it, because the dock applies the selection a frame later by
    // focusing the window -- which closes every popup above it, the prompt included
    app.sprite.open = true;
    ImGui::SetWindowFocus("Sprite sheets");
    break;
  case 88: {
    // A sequence is renamed from its row's context menu, whose "Rename..." arms the prompt exactly
    // as this does: the sequence it is for, and its current name in the field to be edited
    project::Project& pr = *app.project;
    const project::SequenceRef up = project::find_sequence(pr, "smoke_walk_up");
    if (!up.found())
    {
      report(app, Status::error("the sequence went away before it could be renamed"));
      break;
    }
    app.sprite.sheet = up.sheet;
    app.sprite.sequence = up.sequence;
    app.sprite.renaming = up.sequence;
    app.sprite.rename = pr.sprites[up.sheet].sequences[up.sequence].name;
    break;
  }
  case 89: {
    // Renaming a sequence carries everything that plays it along: a binding names its sequence, as
    // a weather effect does, so a rename that left them naming the old name would be a delete in
    // all but name. By now "smoke_walk_up" is played by bindings (steps 73-74) and by both weather
    // effects (step 80), and the deleted "smoke_walk_down" is still named by the Move row.
    project::Project& pr = *app.project;
    // Active, not WasActive: the panels have drawn this frame by the time a step runs
    const ImGuiWindow* prompt = ImGui::FindWindowByName("Rename sequence");
    if (prompt == nullptr or !prompt->Active)
    {
      report(app, Status::error("the row's Rename... did not bring up the rename prompt"));
      break;
    }
    const project::SequenceRef up = project::find_sequence(pr, "smoke_walk_up");
    if (!up.found() or app.sprite.renaming != up.sequence or app.sprite.rename != std::string_view{"smoke_walk_up"})
    {
      report(app, Status::error("the rename prompt is not open for the sequence, with its name to edit"));
      break;
    }
    const auto naming = [&pr](std::string_view name) {
      std::size_t n = 0;
      for (const level::AnimationSet& set : pr.animations)
      {
        for (const level::AnimationBinding& binding : set.bindings)
        {
          n += (binding.entry.frames == name) ? 1 : 0;
        }
      }
      for (const level::WeatherEffect& effect : pr.weather_effects)
      {
        n += (effect.sequence == name) ? 1 : 0;
      }
      return n;
    };
    const std::size_t before = naming("smoke_walk_up");
    const std::size_t dangling = naming("smoke_walk_down");
    if (before < 3)
    {
      report(app, Status::error("expected a binding and two weather effects to play 'smoke_walk_up'"));
      break;
    }
    // What the prompt's Rename button does with what was typed into it
    app.sprite.rename.assign("smoke_stride_up");
    app.project_modified = false;
    if (!rename_sequence(app, app.sprite.renaming, app.sprite.rename.view()))
    {
      report(app, Status::error("the sequence could not be renamed"));
      break;
    }
    app.sprite.renaming = level::kNoSequence;
    if (
      project::find_sequence(pr, "smoke_walk_up").found() or
      project::find_sequence(pr, "smoke_stride_up").sequence != up.sequence)
    {
      report(app, Status::error("the renamed sequence is not findable under its new name alone"));
    }
    if (naming("smoke_walk_up") != 0 or naming("smoke_stride_up") != before)
    {
      report(app, Status::error("not everything playing the sequence followed its rename"));
    }
    // A binding naming some other sequence -- here one already deleted -- is nobody's to rewrite
    if (naming("smoke_walk_down") != dangling)
    {
      report(app, Status::error("a rename touched a binding naming a different sequence"));
    }
    if (!app.project_modified)
    {
      report(app, Status::error("renaming a sequence should mark the project modified"));
    }
    // A name the project already defines is refused, since gft asserts on two of one name
    // (a copy of the group, since adding a sequence may move the table it would be read from)
    const level::FrameGroup group = pr.sprites[up.sheet].groups.front();
    if (level::set_sequence(pr.sprites[up.sheet], "smoke_taken", &group, 1) == level::kNoSequence)
    {
      report(app, Status::error("could not add a second sequence to collide with"));
      break;
    }
    if (project::rename_sequence(pr, up.sheet, up.sequence, "smoke_taken").ok)
    {
      report(app, Status::error("a sequence was renamed to a name another one has"));
    }
    level::remove_sequence(pr.sprites[up.sheet], level::find_sequence(pr.sprites[up.sheet], "smoke_taken"));
    break;
  }
  case 90:
    // The prompt saw it had nothing left to rename this frame and put itself away, clearing its
    // field as it did. Checked before the save, since a window under a job in flight draws nothing
    if (!app.sprite.rename.empty())
    {
      report(app, Status::error("the rename prompt did not put itself away after the rename"));
    }
    app.sprite.open = false;
    // Written to disk, so the next step reads the rename back out of the files themselves
    file_action(app, FileAction::kSaveProjectAs, app.project_path.c_str());
    break;
  case 91: {
    // The sheet's file holds the new name and not the old, and the animation file plays it
    memory::Scope scope{app.memory.frame};
    char* text = nullptr;
    std::size_t size = 0;
    if (const Status read = file::read("smoke_project/sprites/smoke_sprites.sprite.json", app.memory.frame, text, size);
        !read.ok)
    {
      report(app, read);
      break;
    }
    const std::string_view sheet{text, size};
    if (
      sheet.find("\"smoke_stride_up\"") == std::string_view::npos or
      sheet.find("\"smoke_walk_up\"") != std::string_view::npos)
    {
      report(app, Status::error("the sheet's file does not carry the renamed sequence"));
    }
    if (const Status read =
          file::read("smoke_project/animation/smoke_animation.animation.json", app.memory.frame, text, size);
        !read.ok)
    {
      report(app, read);
      break;
    }
    if (std::string_view{text, size}.find("\"smoke_stride_up\"") == std::string_view::npos)
    {
      report(app, Status::error("the animation file does not play the renamed sequence"));
    }
    break;
  }
  case 92: {
    // A panel explains itself behind an info button. Nothing is shown until it is clicked, so the
    // pop-up is opened here under the id the click opens it with -- the Layers panel's, scoped as
    // info_button scopes it -- and the next step checks the panel itself then drew it
    const ImGuiWindow* win = ImGui::FindWindowByName("Layers");
    if (win == nullptr or !win->Active or busy(app))
    {
      report(app, Status::error("the layers panel is not on screen for its info button to be drawn"));
      break;
    }
    if (ImGui::IsPopupOpen(0U, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
    {
      report(app, Status::error("a pop-up is already open before any info button was clicked"));
      break;
    }
    ImGui::OpenPopupEx(ImHashStr("##info", 0, ImHashStr("layers", 0, win->ID)));
    break;
  }
  case 93: {
    // Active only if the panel's own BeginPopup took it this frame and drew the text into it
    const ImGuiWindow* win = ImGui::FindWindowByName("Layers");
    char name[24];
    ImFormatString(
      name,
      sizeof(name),
      "##Popup_%08x",
      ImHashStr("##info", 0, ImHashStr("layers", 0, (win == nullptr) ? 0 : win->ID)));
    const ImGuiWindow* popup = ImGui::FindWindowByName(name);
    if (popup == nullptr or !popup->Active)
    {
      report(app, Status::error("the layers panel's info button did not draw its pop-up once opened"));
    }
    ImGui::ClosePopupToLevel(0, false);
    break;
  }
  case 94: {
    // The UI layout: a window closed and another opened is a change ImGui cannot see for itself,
    // so it has to mark the layout as wanting a write -- or closing a panel would never be saved
    // Whatever else has changed is written first: a write that came due on this very frame would clear the
    // mark as soon as it was made, and one still to come would pass for it.
    save_layout(app, true);
    app.panels.log = false;
    app.weather.open = true;
    save_layout(app);
    if (ImGui::GetCurrentContext()->SettingsDirtyTimer <= 0.0F)
    {
      report(app, Status::error("closing a window did not mark the UI layout as changed"));
      break;
    }
    // Written as it is on the way out, to the user's config rather than the working directory
    save_layout(app, true);
    memory::Scope scope{app.memory.frame};
    char* text = nullptr;
    std::size_t size = 0;
    if (const Status read = file::read(config_path(kLayoutFile).c_str(), app.memory.frame, text, size); !read.ok)
    {
      report(app, read);
      break;
    }
    const std::string_view ini{text, size};
    if (ini.find("[Docking]") == std::string_view::npos or ini.find("[Window][Viewport]") == std::string_view::npos)
    {
      report(app, Status::error("the UI layout file does not carry ImGui's docking and windows"));
    }
    if (ini.find("\nlog=0\n") == std::string_view::npos or ini.find("\nweather=1\n") == std::string_view::npos)
    {
      report(app, Status::error("the UI layout file does not say which windows are open"));
    }
    // And read back as loading it does: the flags flipped since are put back as the file has them
    app.panels.log = true;
    app.weather.open = false;
    if (!read_layout_windows(app, ini) or app.panels.log or !app.weather.open)
    {
      report(app, Status::error("the UI layout's open windows did not read back as written"));
    }
    // View > Reset layout, applied at the top of the next frame, before the panels draw
    app.layout.reset = true;
    break;
  }
  case 95: {
    const ImGuiWindow* log = ImGui::FindWindowByName("Log");
    if (app.layout.reset or !app.panels.log or app.weather.open)
    {
      report(app, Status::error("resetting the layout did not put back the default windows"));
    }
    else if (log == nullptr or log->DockId == 0)
    {
      report(app, Status::error("resetting the layout did not dock the Log window again"));
    }
    // Left different from the defaults, so the next launch (up_down_test.sh runs one) can tell a
    // layout read back from one it built itself
    app.panels.minimap = false;
    app.weather.open = true;
    break;
  }
  case 96: {
    // File > New with a project open makes a new member of that project, rather than an empty
    // project that the next save writes over the manifest. The default name already steers clear of
    // the members the project has.
    project::Project& pr = *app.project;
    if (app.project_path.empty() or pr.tilesets.empty())
    {
      report(app, Status::error("the scripted session should have a project with tilesets open by now"));
      break;
    }
    Name suggested{pr.levels.front().name.view()};
    unique_level_name(pr, suggested);
    if (project::find_level(pr, suggested.view()) != project::kNoLevel)
    {
      report(app, Status::error("the suggested name for a new level is already a member's"));
    }
    app.smoke_check.tilesets = pr.tilesets.size();
    app.smoke_check.semantics = pr.levels.size();
    app.smoke_check.project_path.assign(app.project_path.view());
    // Unsaved changes in the open level go through the prompt switching uses, before anything is
    // replaced; the session answers it with "Discard", which is the branch exit_prompt takes
    app.modified = true;
    const level::Settings settings{.name = "smoke_new", .extents = {24, 16}};
    request_new_level(app, settings);
    if (!app.confirm_exit or !app.new_after_save or app.level->settings.name == settings.name)
    {
      report(app, Status::error("a new level replaced unsaved changes without asking"));
      break;
    }
    app.confirm_exit = false;
    app.new_after_save = false;
    app.modified = false;
    create_new_level(app, app.new_settings);
    break;
  }
  case 97: {
    // The save the new level started has run: the project is the one that was open, with what it
    // had, and the new level is a member written into levels/ in project scope -- and the manifest
    // on disk already says so, so the association survives without another Ctrl+S
    const project::Project& pr = *app.project;
    if (app.project_path != app.smoke_check.project_path or pr.tilesets.size() != app.smoke_check.tilesets)
    {
      report(app, Status::error("a new level did not keep the project it was made in"));
      break;
    }
    if (app.assets.textures[0].id == 0)
    {
      report(app, Status::error("a new member level threw away the project's decoded atlases"));
    }
    const std::size_t member = project::find_level(pr, "smoke_new");
    if (member == project::kNoLevel or pr.levels.size() != app.smoke_check.semantics + 1)
    {
      report(app, Status::error("a new level in a project did not become one of its members"));
      break;
    }
    if (pr.levels[member].file.view() != "levels/smoke_new.json" or app.modified or app.path.empty())
    {
      report(app, Status::error("a new member level was not saved into levels/"));
    }
    memory::Scope scope{app.memory.frame};
    char* text = nullptr;
    std::size_t size = 0;
    if (const Status read = file::read(app.project_path.c_str(), app.memory.frame, text, size); !read.ok)
    {
      report(app, read);
      break;
    }
    const std::string_view manifest{text, size};
    if (
      manifest.find("levels/smoke_new.json") == std::string_view::npos or
      manifest.find("\"tilesets\"") == std::string_view::npos)
    {
      report(app, Status::error("the manifest on disk does not list the new member beside the tilesets"));
    }
    if (const Status read = file::read(app.path.c_str(), app.memory.frame, text, size); !read.ok)
    {
      report(app, read);
      break;
    }
    if (std::string_view{text, size}.find("\"tilesets\"") != std::string_view::npos)
    {
      report(app, Status::error("a new member level was written standalone"));
    }
    break;
  }
  case 98: {
    // Version control, through the window's own commands. The project folder is not in a repository
    // yet -- unless the session is running inside someone's checkout, whose history is not the
    // test's to write to, or on a machine with no git: either way the steps are skipped, and say so.
    app.version.open = true;
    refresh_version(app);
    const vcs::Snapshot& s = app.version.snapshot;
    if (!s.git or s.repository)
    {
      LVL_LOG_INFO() << "Smoke: skipping version control (" << (s.git ? "already inside a repository" : "no git")
                     << ")";
      app.version.open = false;
      app.smoke_step = kSmokeAfterVersionControl;
      break;
    }
    app.version.ignore_artifacts = true;
    init_version(app);
    break;
  }
  case 99: {
    const ImGuiWindow* win = ImGui::FindWindowByName("Version control");
    if (win == nullptr or !win->Active)
    {
      report(app, Status::error("the version control window is not on screen"));
      break;
    }
    refresh_version(app);
    const vcs::Snapshot& s = app.version.snapshot;
    if (!s.repository or !s.initial or !s.prefix.empty())
    {
      report(app, Status::error("starting version control did not make the project folder a repository"));
      break;
    }
    bool manifest = false;
    bool member = false;
    for (std::size_t i = 0; i < s.change_count; ++i)
    {
      manifest = manifest or s.changes[i].path.view() == "project.json";
      member = member or s.changes[i].path.view() == "levels/smoke_new.json";
      if (s.changes[i].path.view().substr(0, 10) == "artifacts/")
      {
        report(app, Status::error("the artifacts folder was not left out of the history"));
      }
    }
    if (!manifest or !member)
    {
      report(app, Status::error("the project's files are not listed as changes to commit"));
      break;
    }
    app.version.message.assign("First version of the smoke project");
    commit_version(app);
    break;
  }
  case 100: {
    refresh_version(app);
    const vcs::Snapshot& s = app.version.snapshot;
    if (s.commit_count != 1 or s.change_count != 0 or !app.version.message.empty())
    {
      report(app, Status::error("committing did not make one version of every change"));
      break;
    }
    // A remote on the local disk, beside the project, stands in for GitHub
    if (const Status made = vcs::init_bare("smoke_remote.git", app.memory.frame); !made.ok)
    {
      report(app, made);
      break;
    }
    app.version.remote_name.assign("origin");
    app.version.remote_url.assign("../smoke_remote.git");
    add_version_remote(app);
    break;
  }
  case 101: {
    refresh_version(app);
    const vcs::Snapshot& s = app.version.snapshot;
    if (s.remote_count != 1 or !s.upstream.empty())
    {
      report(app, Status::error("adding a remote did not leave one remote and no upstream yet"));
      break;
    }
    push_version(app);
    break;
  }
  case 102: {
    refresh_version(app);
    const vcs::Snapshot& s = app.version.snapshot;
    if (s.upstream.empty() or s.ahead != 0)
    {
      report(app, Status::error("the first push did not set an upstream and send the version"));
      break;
    }
    // Something worth a second version: the level's seed, saved the way Ctrl+S saves
    app.smoke_check.semantics = static_cast<std::size_t>(app.level->settings.seed);
    app.level->settings.seed += 1000;
    // And a cell of it, which is in a file of its own beside the level's
    smoke_first_wall(*app.level) ^= level::collision::kTrigger;
    app.modified = true;
    save_open(app);
    break;
  }
  case 103: {
    refresh_version(app);
    const vcs::Snapshot& s = app.version.snapshot;
    if (!smoke_only_level_changed(s))
    {
      report(app, Status::error("saving the level did not show it, and only it, as changed"));
      break;
    }
    app.version.message.assign("Reseed the new level");
    commit_version(app);
    break;
  }
  case 104: {
    refresh_version(app);
    const vcs::Snapshot& s = app.version.snapshot;
    if (s.commit_count != 2 or s.ahead != 1)
    {
      report(app, Status::error("the second version is not one ahead of the remote"));
      break;
    }
    // Back to the first version: the files are put back and the project reopened from them, on the
    // level that was open
    app.version.restore = s.commits[1].hash;
    restore_version(app);
    break;
  }
  case 105: {
    if (app.level->settings.name.view() != "smoke_new" or app.project_path != app.smoke_check.project_path)
    {
      report(app, Status::error("restoring a version did not reopen the project on the level that was open"));
      break;
    }
    if (
      app.level->settings.seed != app.smoke_check.semantics or app.modified or
      (smoke_first_wall(*app.level) & level::collision::kTrigger) != 0)
    {
      report(app, Status::error("the reopened level is not the one the restored version holds"));
      break;
    }
    refresh_version(app);
    const vcs::Snapshot& s = app.version.snapshot;
    // The history is untouched; the restore is a change waiting to be committed
    if (s.commit_count != 2 or !smoke_only_level_changed(s))
    {
      report(app, Status::error("a restore rewrote the history rather than leaving a change to commit"));
      break;
    }
    app.version.message.assign("Back to the first seed");
    commit_version(app);
    break;
  }
  case 106: {
    refresh_version(app);
    const vcs::Snapshot& s = app.version.snapshot;
    if (s.commit_count != 3 or s.change_count != 0 or s.ahead != 2)
    {
      report(app, Status::error("the restore was not committed as a third version"));
      break;
    }
    push_version(app);
    break;
  }
  case 107: {
    refresh_version(app);
    if (app.version.snapshot.ahead != 0)
    {
      report(app, Status::error("pushing to the upstream left versions behind"));
    }
    app.version.open = false;
    break;
  }
  case 108: {
    // Tile groups filed in folders, which the Tile groups window draws as a tree whose rows and
    // folders are dragged to re-file them and whose rows' menus rename and move them. Raised a step
    // ahead of the rename prompt, since focusing a docked window closes the popups above it
    project::Project& pr = *app.project;
    if (app.tileset >= pr.tilesets.size() or pr.tilesets[app.tileset].tiles.empty())
    {
      report(app, Status::error("no tileset to file tile groups in"));
      break;
    }
    level::TileSet& ts = pr.tilesets[app.tileset];
    const level::TileIndex one[] = {0};
    const level::GroupId oak = level::set_group(ts, "smoke_oak", level::Extents{1, 1}, one);
    const level::GroupId pine = level::set_group(ts, "smoke_pine", level::Extents{1, 1}, one);
    const level::GroupId rock = level::set_group(ts, "smoke_rock", level::Extents{1, 1}, one);
    if (oak == level::kNoGroup or pine == level::kNoGroup or rock == level::kNoGroup)
    {
      report(app, Status::error("could not add the tile groups to file"));
      break;
    }
    level::file_group(ts, oak, "smoke_nature/trees");
    level::file_group(ts, pine, "smoke_nature/trees/conifers");
    {
      // Every folder is offered by the "Move to" menu, the ones holding only folders included
      memory::Scope scope{app.memory.frame};
      const auto folders = group_folders(ts, app.memory.frame);
      const auto listed = [&folders](std::string_view f) {
        return std::find(folders.begin(), folders.end(), f) != folders.end();
      };
      if (!listed("smoke_nature") or !listed("smoke_nature/trees") or !listed("smoke_nature/trees/conifers"))
      {
        report(app, Status::error("the Move to menu does not offer every folder the groups are in"));
      }
      if (listed(""))
      {
        report(app, Status::error("the top level is offered as a folder of its own"));
      }
    }
    // A scatter profile naming the group, which a rename has to take along
    const std::size_t woods = project::add_scatter(pr, "smoke_woods");
    if (
      woods == project::kNoScatterProfile or
      !project::add_scatter_object(pr, woods, project::ScatterObject{.tileset = ts.name, .group = "smoke_oak"}))
    {
      report(app, Status::error("could not add a scatter profile naming the tile group"));
      break;
    }
    app.panels.tile_groups = true;
    ImGui::SetWindowFocus("Tile groups");
    break;
  }
  case 109: {
    // A group's row menu "Rename..." arms the prompt exactly as this does: the group it is for, and
    // its current name in the field to be edited
    project::Project& pr = *app.project;
    const level::GroupId oak = level::find_group(pr.tilesets[app.tileset], "smoke_oak");
    if (oak == level::kNoGroup)
    {
      report(app, Status::error("the tile group went away before it could be renamed"));
      break;
    }
    app.group_renaming = oak;
    app.group_rename = pr.tilesets[app.tileset].groups[oak].name;
    break;
  }
  case 110: {
    project::Project& pr = *app.project;
    level::TileSet& ts = pr.tilesets[app.tileset];
    // Active, not WasActive: the panels have drawn this frame by the time a step runs -- and the
    // window drawing means the tree did, with its folders' drag sources and drop targets
    const ImGuiWindow* window = ImGui::FindWindowByName("Tile groups");
    const ImGuiWindow* prompt = ImGui::FindWindowByName("Rename tile group");
    if (window == nullptr or !window->Active)
    {
      report(app, Status::error("the Tile groups window is not on screen"));
      break;
    }
    if (prompt == nullptr or !prompt->Active)
    {
      report(app, Status::error("the row's Rename... did not bring up the rename prompt"));
      break;
    }
    const level::GroupId oak = level::find_group(ts, "smoke_oak");
    if (app.group_renaming != oak or app.group_rename != std::string_view{"smoke_oak"})
    {
      report(app, Status::error("the rename prompt is not open for the group, with its name to edit"));
      break;
    }
    // What the prompt's Rename button does with what was typed into it
    app.group_rename.assign("smoke_elm");
    app.project_modified = false;
    if (!rename_group(app, app.group_renaming, app.group_rename.view()))
    {
      report(app, Status::error("the tile group could not be renamed"));
      break;
    }
    app.group_renaming = level::kNoGroup;
    if (level::find_group(ts, "smoke_oak") != level::kNoGroup or level::find_group(ts, "smoke_elm") != oak)
    {
      report(app, Status::error("the renamed tile group is not findable under its new name alone"));
    }
    if (!app.project_modified)
    {
      report(app, Status::error("renaming a tile group did not mark the project modified"));
    }
    const std::size_t woods = project::find_scatter(pr, "smoke_woods");
    if (
      woods == project::kNoScatterProfile or pr.scatter[woods].count != 1 or
      project::objects_of(pr, pr.scatter[woods])[0].group != std::string_view{"smoke_elm"})
    {
      report(app, Status::error("the scatter object naming the tile group did not follow its rename"));
    }
    // A group moved to a new folder, typed untidily, as the row's "Move to > New folder" and a drop
    // onto a folder both do
    const level::GroupId rock = level::find_group(ts, "smoke_rock");
    if (
      !move_group(app, rock, " smoke_props//rocks/ ") or
      ts.groups[rock].folder != std::string_view{"smoke_props/rocks"})
    {
      report(app, Status::error("moving a tile group to a new folder did not file it there, tidied"));
    }
    // A folder dropped onto another goes inside it with everything it holds, keeping its own name
    if (!move_group_folder(app, "smoke_nature/trees", "smoke_props"))
    {
      report(app, Status::error("a folder could not be moved into another"));
      break;
    }
    const level::GroupId pine = level::find_group(ts, "smoke_pine");
    if (
      ts.groups[oak].folder != std::string_view{"smoke_props/trees"} or
      ts.groups[pine].folder != std::string_view{"smoke_props/trees/conifers"})
    {
      report(app, Status::error("moving a folder did not take its groups and subfolders with it"));
    }
    // And back to the top level, which is what a drop on the empty part of the list does
    if (!move_group(app, oak, "") or !ts.groups[oak].folder.empty())
    {
      report(app, Status::error("moving a tile group to the top level left it in a folder"));
    }
    // Re-filing is organisation only: what has the group chosen still has it
    app.group = GroupSelection{.tileset = app.tileset, .group = pine};
    move_group(app, pine, "smoke_elsewhere");
    if (chosen_group(app) != &ts.groups[pine])
    {
      report(app, Status::error("re-filing the chosen tile group lost the choice"));
    }
    app.group.clear();
    break;
  }
  case 111: {
    // The project exports its levels in sectors from here: small ones, so the level spans several
    set_sector_size(app, 24);
    app.modified = true;
    save_open(app);
    break;
  }
  case 112: {
    // What saving the level did: its sectors written, its member naming them, and the manifest on
    // disk saying so -- which is the only place the game would find it out
    const project::Project& pr = *app.project;
    const std::size_t open = project::find_level(pr, app.level->settings.name.view());
    if (open == project::kNoLevel or pr.levels[open].sectors.empty())
    {
      report(app, Status::error("saving a level of a project that exports sectors did not export them"));
      break;
    }
    Path index;
    if (!project::resolve(pr.root.view(), pr.levels[open].sectors.view(), index).ok or !file::exists(index.c_str()))
    {
      report(app, Status::error("the level's sector index is not where its member says it is"));
    }
    memory::Scope scope{app.memory.frame};
    char* text = nullptr;
    std::size_t size = 0;
    if (const Status read = file::read(app.project_path.c_str(), app.memory.frame, text, size); !read.ok)
    {
      report(app, read);
    }
    else if (std::string_view{text, size}.find(pr.levels[open].sectors.view()) == std::string_view::npos)
    {
      report(app, Status::error("the manifest on disk does not name the level's sectors"));
    }
    if (std::all_of(pr.levels.begin(), pr.levels.end(), [](const auto& e) { return !e.sectors.empty(); }))
    {
      report(app, Status::error("saving one level claims to have exported every other"));
    }
    // And the rest at once, which is what the Project panel's button does
    app.panels.project = true;
    ImGui::SetWindowFocus("Project");
    export_all_sectors(app);
    break;
  }
  case 113: {
    const project::Project& pr = *app.project;
    for (const project::LevelEntry& entry : pr.levels)
    {
      Path index;
      if (
        entry.sectors.empty() or !project::resolve(pr.root.view(), entry.sectors.view(), index).ok or
        !file::exists(index.c_str()))
      {
        report(app, Status::error("exporting every level left '%s' without its sectors", entry.name.c_str()));
      }
    }
    // Off again: nothing would keep the exports up to date, so no level may go on naming one
    set_sector_size(app, 0);
    if (std::any_of(pr.levels.begin(), pr.levels.end(), [](const auto& e) { return !e.sectors.empty(); }))
    {
      report(app, Status::error("turning sectors off left a level sending the game to its old export"));
    }
    break;
  }
  case 114: {
    // Game objects. Reaching for the Object tool opens the window that says what it places, and with
    // it up the viewport draws what a click would put down
    app.game_object.prototype = level::make_game_object(level::GameObjectKind::kObject, "NonPlayer");
    app.game_object.prototype.animations = "smoke_animation";
    app.game_object.open = false;
    app.tool = Tool::kObject;
    ImGui::SetWindowFocus("Viewport");
    break;
  }
  case 115: {
    project::Project& pr = *app.project;
    if (!app.game_object.open)
    {
      report(app, Status::error("choosing the Object tool did not open the Game objects window"));
      break;
    }
    app.project_modified = false;
    const std::size_t walker = place_game_object(app, 3.0F, 3.5F);
    if (
      walker == level::kNoGameObject or !app.project_modified or selected_game_object(app) != walker or
      pr.game_objects[walker].name != std::string_view{"smoke_animation"} or
      pr.game_objects[walker].level != open_level_name(app) or
      pr.game_objects[walker].y != 3.5F * static_cast<float>(app.level->settings.cell_height))
    {
      report(app, Status::error("placing an object did not put one in the open level where it was asked for"));
      break;
    }
    if (!project::rest_sprite(pr, pr.game_objects[walker]).found())
    {
      report(app, Status::error("a placed object's animations resolve to no sprite to draw it with"));
    }
    if (const FixedString<192> problem = game_object_problem(app, walker); !problem.empty())
    {
      report(app, Status::error("a newly placed object already has something wrong: %s", problem.c_str()));
    }
    if (game_object_at(app, 3.0F, 3.5F) != walker)
    {
      report(app, Status::error("a placed object is not what is under the cursor where it was placed"));
    }
    // Another of the same is named apart, and one of each of the other kinds
    const std::size_t second = place_game_object(app, 6.0F, 3.5F);
    app.game_object.prototype = level::make_game_object(level::GameObjectKind::kLight);
    app.game_object.prototype.name = "smoke_torch";
    app.game_object.prototype.light->flicker = 0.5F;
    const std::size_t torch = place_game_object(app, 8.0F, 2.0F);
    app.game_object.prototype = level::make_game_object(level::GameObjectKind::kStatic, "Portal");
    const std::size_t door = place_game_object(app, 10.0F, 2.0F);
    app.game_object.prototype = level::make_game_object(level::GameObjectKind::kObject, "Item");
    app.game_object.prototype.name = "smoke_lamp";
    const std::size_t lamp = place_game_object(app, 12.0F, 6.0F);
    if (
      door == level::kNoGameObject or torch == level::kNoGameObject or lamp == level::kNoGameObject or
      pr.game_objects[second].name != std::string_view{"smoke_animation_1"})
    {
      report(app, Status::error("could not place one of each kind of object, named apart"));
      break;
    }
    // A light that flickers is steady until the view animates, which it does over the next frames
    if (light_shown(app, pr.game_objects[torch]) != 1.0F)
    {
      report(app, Status::error("a light flickers on a map that is not animated"));
    }
    app.view.animate = true;
    // Handed over, it is no longer on the map where it was put down
    if (
      !equip_game_object(app, walker, lamp, level::kMaxEquipment) or
      game_object_at(app, 12.0F, 6.0F) != level::kNoGameObject)
    {
      report(app, Status::error("an object that is carried is still standing on the map"));
    }
    // A copy of what carries it carries a copy, beside the original
    const std::size_t copy = duplicate_game_object(app, walker);
    if (
      copy == level::kNoGameObject or pr.game_objects[copy].equipment_count != 1 or
      pr.game_objects[copy].equipment[0] != std::string_view{"smoke_lamp_1"} or
      pr.game_objects[copy].x <= pr.game_objects[walker].x)
    {
      report(app, Status::error("duplicating an object did not copy what it carries, beside it"));
    }
    if (
      !rename_game_object(app, lamp, "smoke_lantern") or
      pr.game_objects[walker].equipment[0] != std::string_view{"smoke_lantern"})
    {
      report(app, Status::error("renaming a carried object did not carry its carrier's slot along"));
    }
    // It goes along a path of the level, which its name is followed to and which is to be one line or loop
    const Name here = open_level_name(app);
    pr.game_objects[walker].path = "smoke_patrol";
    if (game_object_problem(app, walker).empty() or path_of(app, pr.game_objects[walker], here) != kNoGraph)
    {
      report(app, Status::error("an object that goes along a path that is not there says nothing of it"));
    }
    level::Registry& reg = app.level->registry;
    const level::GraphId patrol = level::add_graph(*app.level, "smoke_patrol", level::GraphKind::kPatrol);
    const level::Entity corner = level::create_path_node(reg, patrol, {3.0F, 5.0F});
    const level::Entity post = level::create_path_node(reg, patrol, {7.0F, 5.0F});
    level::create_path_edge(reg, corner, post);
    reg.get<level::PathNode>(post).wait = 1.5F;
    if (!game_object_problem(app, walker).empty() or path_of(app, pr.game_objects[walker], here) != patrol)
    {
      report(app, Status::error("an object does not go along the path that it names"));
    }
    const level::Entity loose = level::create_path_node(reg, patrol, {9.0F, 5.0F});
    if (game_object_problem(app, walker).empty())
    {
      report(app, Status::error("nothing is said of a path in pieces"));
    }
    level::destroy_path_node(reg, loose);
    // There is one selection: an entity picked since takes it, and the window follows
    select_game_object(app, walker);
    app.game_object.all_levels = true;
    app.properties_window = true;
    app.tool = Tool::kSelect;
    app.view.center = false;
    center_view_on_object(app, walker);
    ImGui::SetWindowFocus("###Object properties");
    break;
  }
  case 116:
    // For a frame of a light's fields in the properties window
    select_game_object(app, project::find_game_object(*app.project, level::GameObjectKind::kLight, "smoke_torch"));
    ImGui::SetWindowFocus("Game objects");
    // Placing more of one is asked for in that window, and Escape, which the next frame sees, puts an end to it
    place_more_like(app, 0);
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, false);
    break;
  case 117: {
    project::Project& pr = *app.project;
    if (app.tool != Tool::kSelect)
    {
      report(app, Status::error("Escape did not put the Object tool down"));
    }
    const std::size_t walker = project::find_game_object(pr, level::GameObjectKind::kObject, "smoke_animation");
    const std::size_t sheet = project::find_sprite_sheet(pr, "smoke_sprites");
    const bool drawn = sheet != project::kNoSpriteSheet and
      std::any_of(app.sprite_textures.begin(), app.sprite_textures.end(), [&](const SpriteTexture& slot) {
                         return slot.atlas == pr.sprites[sheet].atlas and slot.texture.valid() and !slot.failed;
                       });
    const std::size_t torch = project::find_game_object(pr, level::GameObjectKind::kLight, "smoke_torch");
    if (torch == level::kNoGameObject)
    {
      report(app, Status::error("the light that was placed is gone"));
      break;
    }
    const float shown = light_shown(app, pr.game_objects[torch]);
    if (
      shown >= 1.0F or shown < 0.5F or
      (walker != level::kNoGameObject and light_shown(app, pr.game_objects[walker]) != 1.0F))
    {
      report(app, Status::error("an animated view shows a light that half flickers at %.3f of itself", shown));
    }
    app.view.animate = false;
    if (!drawn)
    {
      report(app, Status::error("drawing the placed objects did not read in the atlas they are drawn from"));
    }
    const ImGuiWindow* window = ImGui::FindWindowByName("Game objects");
    if (window == nullptr or !window->Active or walker == level::kNoGameObject)
    {
      report(app, Status::error("the Game objects window is not on screen"));
      break;
    }
    // Deleted through the dialog's own path, answered with Shift held
    const std::size_t copy = project::find_game_object(pr, level::GameObjectKind::kObject, "smoke_animation_2");
    request_delete_game_object(app, copy);
    app.pending_delete.confirmed = true;
    select_game_object(app, walker);
    file_action(app, FileAction::kSaveProjectAs, app.project_path.c_str());
    // Under a job in flight, drawn from the step itself: see step 78
    file_action(app, FileAction::kSaveLevel, app.path.c_str());
    if (!busy(app))
    {
      report(app, Status::error("the save did not start a job for the Game objects window to be drawn under"));
      break;
    }
    game_objects_window(app);
    object_properties_window(app);
    break;
  }
  case 118: {
    // The delete waited for the save, and is applied at the end of the first frame without one. Meanwhile a
    // right click on the map puts the Object tool down too
    place_more_like(app, 0);
    if (const ImGuiWindow* window = ImGui::FindWindowByName("Viewport"); window != nullptr)
    {
      const ImVec2 at = window->InnerRect.GetCenter();
      ImGui::GetIO().AddMousePosEvent(at.x, at.y);
      ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, true);
      ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, false);
    }
    break;
  }
  case 119: {
    project::Project& pr = *app.project;
    if (app.tool != Tool::kSelect)
    {
      report(app, Status::error("a right click on the map did not put the Object tool down"));
    }
    const std::size_t left = project::find_game_object(pr, level::GameObjectKind::kObject, "smoke_lamp_1");
    if (
      project::find_game_object(pr, level::GameObjectKind::kObject, "smoke_animation_2") != level::kNoGameObject or
      left == level::kNoGameObject or project::carrier_of(pr, left) != level::kNoGameObject)
    {
      report(app, Status::error("deleting an object did not leave what it carried behind"));
      break;
    }
    // The file on disk was written before the delete, so reading it back brings the deleted one home
    // and replaces the rest, rather than leaving two of each
    const std::size_t before = pr.game_objects.size();
    file_action(app, FileAction::kLoadObjects, "smoke_project/objects/objects.json");
    if (pr.game_objects.size() != before + 1 or project::carrier_of(pr, left) == level::kNoGameObject)
    {
      report(app, Status::error("the objects did not read back from the project's own file as they were written"));
    }
    if (const std::size_t torch = project::find_game_object(pr, level::GameObjectKind::kLight, "smoke_torch");
        torch == level::kNoGameObject or pr.game_objects[torch].light->flicker != 0.5F)
    {
      report(app, Status::error("a light did not read back flickering as it was written"));
    }
    app.game_object.all_levels = false;
    app.game_object.open = false;
    app.properties_window = false;
    file_action(app, FileAction::kSaveProjectAs, app.project_path.c_str());
    break;
  }
  case 120: {
    // A static made from the window: in the middle of the view, selected, and given a picture by choosing
    // one sequence, which is all a tree has to say
    project::Project& pr = *app.project;
    Name still;
    for (const level::SpriteSheet& sheet : pr.sprites)
    {
      still = (still.empty() and !sheet.sequences.empty()) ? sheet.sequences.front().name : still;
    }
    app.project_modified = false;
    const std::size_t tree = create_game_object(app, level::GameObjectKind::kStatic, "Basic");
    if (
      still.empty() or tree == level::kNoGameObject or selected_game_object(app) != tree or !app.properties_window or
      !app.project_modified or !rename_game_object(app, tree, "smoke_tree"))
    {
      report(app, Status::error("the window did not make a static, select it and open its properties"));
      break;
    }
    const std::size_t set = give_animation_set(app, tree, project::kNoAnimationSet);
    if (set == project::kNoAnimationSet or pr.animations[set].kind != level::AnimationKind::kStatic)
    {
      report(app, Status::error("a static was not given an animation set of the kind it plays"));
      break;
    }
    fill_static_animations(app, pr.animations[set], still);
    if (
      pr.animations[set].bindings.size() != level::kActivityNames.size() or
      !project::rest_sprite(pr, pr.game_objects[tree]).found() or !game_object_problem(app, tree).empty())
    {
      report(app, Status::error("a static showing one sequence in every state has no sprite to draw"));
    }
    // A clone looks the same and is its own, and then has a set of its own to change
    const std::size_t clone = duplicate_game_object(app, tree);
    if (
      clone == level::kNoGameObject or pr.game_objects[clone].name != std::string_view{"smoke_tree_1"} or
      pr.game_objects[clone].animations != pr.game_objects[tree].animations)
    {
      report(app, Status::error("cloning a static did not make another that looks like it"));
      break;
    }
    const std::size_t own = give_animation_set(app, clone, set);
    if (
      own == project::kNoAnimationSet or own == set or
      pr.game_objects[clone].animations == pr.game_objects[tree].animations or
      pr.animations[own].bindings.size() != pr.animations[set].bindings.size())
    {
      report(app, Status::error("a clone was not given a copy of the animations it shared"));
    }
    // Text being typed is the object's once anything needs it
    app.game_object.text.object = clone;
    app.game_object.text.field = &level::GameObject::label;
    app.game_object.text.text = "typed";
    move_to_group(app, tree, "smoke woods");
    move_to_group(app, clone, "smoke woods");
    remove_game_objects(app, memory::make_vector<std::uint8_t>(app.memory.frame, pr.game_objects.size()));
    if (pr.game_objects[clone].label != std::string_view{"typed"})
    {
      report(app, Status::error("text being typed for an object was not kept"));
    }
    rename_group(app, level::GameObjectKind::kStatic, "smoke woods", "smoke_grove", false);
    // Something put in it is in it, and no longer on the map; the properties window lists it from here on
    app.game_object.prototype = level::make_game_object(level::GameObjectKind::kObject, "Item");
    app.game_object.prototype.name = "smoke_coin";
    const std::size_t coin = place_game_object(app, 12.0F, 6.0F);
    pr.game_objects[clone].type = "Chest";
    if (
      coin == level::kNoGameObject or !equip_game_object(app, clone, coin, level::kMaxEquipment) or
      project::root_of(pr, coin) != clone or game_object_at(app, 12.0F, 6.0F) == coin or
      !game_object_problem(app, clone).empty())
    {
      report(app, Status::error("a static was not given something to hold"));
    }
    // Its floating text is on the map from the first letter, and red where the game could not draw it
    app.game_object.text.object = clone;
    app.game_object.text.field = &level::GameObject::description;
    app.game_object.text.text = "Caf\xC3\xA9";
    const bool typed = floating_text_of(app, clone) == "Caf\xC3\xA9";
    commit_text_edit(app);
    if (!typed or game_object_problem(app, clone).view().find("\xC3\xA9") == std::string_view::npos)
    {
      report(app, Status::error("floating text the game has no letters for went unnoticed"));
    }
    app.game_object.text.object = clone;
    app.game_object.text.field = &level::GameObject::description;
    app.game_object.text.text = "Here lies a chest.\n\nIt is a very old one, up a tree.";
    commit_text_edit(app);
    if (!game_object_problem(app, clone).empty() or !floating_text_of(app, coin).empty())
    {
      report(app, Status::error("a static's floating text is not as it was typed, or an object has some"));
    }
    // Selected from elsewhere, its folder is to open and its row to come into view
    app.game_object.all_levels = false;
    app.game_object.open = true;
    app.game_object.filter.clear();
    app.game_object.shown = level::kNoGameObject;
    select_game_object(app, clone);
    ImGui::SetWindowFocus("Game objects");
    break;
  }
  case 121: {
    // The menu a right click on the map opens, which is the listing's
    ImGuiWindow* const map = ImGui::FindWindowByName("Viewport");
    ImGui::SetWindowFocus("Viewport");
    ImGui::OpenPopupEx(map->GetID(kMapMenu));
    break;
  }
  case 122:
    break;
  case 123: {
    project::Project& pr = *app.project;
    const ImGuiWindow* const map = ImGui::FindWindowByName("Viewport");
    if (app.game_object.shown != selected_game_object(app) or app.game_object.rows < 5)
    {
      report(app, Status::error("the Game objects window did not list what is in the level"));
    }
    if (!map->Active)
    {
      report(app, Status::error("the viewport is not on screen to open a menu over"));
    }
    if (!ImGui::IsPopupOpen(0U, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
    {
      report(app, Status::error("the menu of an object on the map did not stay open"));
    }
    ImGui::ClosePopupToLevel(0, false);

    // Scattered: copies of the static stood all over the level, filed together, and moved about rather than
    // added to when it is run again
    const std::size_t tree = project::find_game_object(pr, level::GameObjectKind::kStatic, "smoke_tree");
    Generators& g = app.generators;
    const std::size_t before = pr.scatter.size();
    const std::size_t profile = project::add_scatter(pr, "smoke_forest");
    g.scatter_profile = profile;
    if (profile != before or !scatter_game_object(app, tree) or pr.scatter[profile].count != 1)
    {
      report(app, Status::error("an object could not be added to a scatter profile"));
      break;
    }
    project::ScatterSettings& st = pr.scatter[profile].settings;
    st.count = 60;
    st.spacing = 1;
    st.region = false;
    st.use_collision = false;
    const std::size_t had = pr.game_objects.size();
    apply_scatter(app);
    const std::size_t stood = g.scatter_stood;
    const FixedString<96> group = scatter_group("smoke_forest");
    std::size_t filed = 0;
    float x = 0.0F;
    for (const level::GameObject& object : pr.game_objects)
    {
      if (object.group == group)
      {
        ++filed;
        x += object.x;
        if (object.level != open_level_name(app) or object.animations != pr.game_objects[tree].animations)
        {
          report(app, Status::error("a scattered copy is not a copy, or is not in the open level"));
          break;
        }
      }
    }
    if (stood < 10 or filed != stood or pr.game_objects.size() != had + stood)
    {
      report(app, Status::error("scattering a static stood %zu copies and filed %zu", stood, filed));
    }
    apply_scatter(app);
    float again = 0.0F;
    for (const level::GameObject& object : pr.game_objects)
    {
      again += (object.group == group) ? object.x : 0.0F;
    }
    if (g.scatter_replaced != stood or pr.game_objects.size() != had + g.scatter_stood or again != x)
    {
      report(app, Status::error("scattering again did not put the same copies in the place of the last"));
    }
    // Read back from the file they were written to, every one of them replaces itself
    file_action(app, FileAction::kSaveProjectAs, app.project_path.c_str());
    file_action(app, FileAction::kLoadObjects, "smoke_project/objects/objects.json");
    if (pr.game_objects.size() != had + stood)
    {
      report(app, Status::error("the scattered copies did not read back as they were written"));
    }
    app.pending_delete = PendingDelete{
      .kind = DeleteKind::kGameObjectGroup, .index = static_cast<std::size_t>(level::GameObjectKind::kStatic)};
    app.pending_delete.group = project::intern_text(pr, group.view());
    app.pending_delete.confirmed = true;
    app.smoke_check.assets = had;
    break;
  }
  case 124: {
    project::Project& pr = *app.project;
    if (pr.game_objects.size() != app.smoke_check.assets)
    {
      report(app, Status::error("deleting a folder of objects did not remove what is in it and nothing else"));
    }
    const std::size_t clone = project::find_game_object(pr, level::GameObjectKind::kStatic, "smoke_tree_1");
    if (clone == level::kNoGameObject or pr.game_objects[clone].group != std::string_view{"smoke_grove"})
    {
      report(app, Status::error("renaming a folder of objects did not refile what is in it"));
    }
    // It has been written and read back since, by the scattering
    if (floating_text_of(app, clone) != "Here lies a chest.\n\nIt is a very old one, up a tree.")
    {
      report(app, Status::error("a static's floating text did not read back as it was written"));
    }
    app.game_object.open = false;
    // One season of its own, by the command its properties have: drawn in that season and in no other, on the
    // ground that it stands on all year
    const std::size_t set = (clone == level::kNoGameObject)
      ? project::kNoAnimationSet
      : project::find_animation_set(pr, pr.game_objects[clone].animations.view());
    if (set == project::kNoAnimationSet or pr.seasons.size() < 2)
    {
      report(app, Status::error("no static, or no second season, to give seasonal animations"));
      break;
    }
    const project::RestSprite all_year = project::rest_sprite(pr, pr.game_objects[clone]);
    const Name snowy = "smoke_snowy";
    const level::FrameGroup drift{.rect = {16, 16, 16, 16}};
    if (
      !all_year.found() or
      level::set_sequence(pr.sprites[all_year.sequence.sheet], snowy.view(), &drift, 1) == level::kNoSequence)
    {
      report(app, Status::error("no sprite for a static to have in one season"));
      break;
    }
    const std::size_t viewed = app.view.season;
    app.view.season = 0;
    const ObjectLook before = look_of(app, pr.game_objects[clone]);
    app.project_modified = false;
    fill_static_animations(app, pr.animations[set], snowy, pr.seasons[1].name.view());
    const ObjectLook same = look_of(app, pr.game_objects[clone]);
    app.view.season = 1;
    const ObjectLook seasonal = look_of(app, pr.game_objects[clone]);
    app.view.season = viewed;
    const auto drawn_alike = [](const ObjectLook& a, const ObjectLook& b) {
      return a.texture == b.texture and a.uv0.x == b.uv0.x and a.uv0.y == b.uv0.y and a.uv1.x == b.uv1.x and
        a.uv1.y == b.uv1.y;
    };
    if (!app.project_modified or !drawn_alike(before, same) or drawn_alike(before, seasonal))
    {
      report(app, Status::error("a static's animations for one season are not what the map shows in that one alone"));
    }
    if (before.ground.width != seasonal.ground.width or before.ground.top != seasonal.ground.top)
    {
      report(app, Status::error("the ground a static stands on changed with the season being looked at"));
    }
    // Both windows that edit them are drawn with the season chosen
    select_game_object(app, clone);
    app.properties_window = true;
    app.animation.season = pr.seasons[1].name;
    edit_animation_set(app, set);
    file_action(app, FileAction::kSaveProjectAs, app.project_path.c_str());
    break;
  }
  case 125: {
    // One box and one baseline over animations of three lengths, cut three ways, on two sheets
    project::Project& pr = *app.project;
    {
      const ImGuiWindow* const animations = ImGui::FindWindowByName("Object animations");
      if (animations == nullptr or !animations->Active)
      {
        report(app, Status::error("the Object animations window is not on screen"));
      }
      const Name name = pr.animations[app.animation.set].name;
      const std::size_t bound = pr.animations[app.animation.set].bindings.size();
      file_action(
        app, FileAction::kLoadAnimation, format<256>("smoke_project/animation/%s.animation.json", name.c_str()));
      const std::size_t back = project::find_animation_set(pr, name.view());
      if (
        bound != 2 * level::kActivityNames.size() or back == project::kNoAnimationSet or
        pr.animations[back].bindings.size() != bound or
        level::find_binding(pr.animations[back], "Active", {}, pr.seasons[1].name.view()) == level::kNoBinding)
      {
        report(app, Status::error("a season's animations did not read back as they were written"));
      }
      app.animation.season.clear();
      app.animation.open = false;
      app.properties_window = false;
    }
    const project::SequenceRef up = project::find_sequence(pr, "smoke_stride_up");
    const std::size_t sheet = project::add_sprite_sheet(pr, "smoke_boxes");
    if (!up.found() or sheet == project::kNoSpriteSheet)
    {
      report(app, Status::error("no sprite sheets to edit the boxes of"));
      break;
    }
    pr.sprites[sheet].atlas = pr.sprites[up.sheet].atlas;
    const level::FrameGroup row{
      .layout = level::FrameLayout::kGrid, .rect = {0, 0, 16, 16}, .aabb = {2, 2, 4, 4}, .rows = 2, .cols = 3};
    const level::FrameGroup singles[] = {{.rect = {0, 32, 16, 32}}, {.rect = {16, 32, 16, 32}}};
    level::set_sequence(pr.sprites[sheet], "smoke_stride_down", &row, 1);
    level::set_sequence(pr.sprites[sheet], "smoke_stride_left", singles, 2);
    open_boxes(app, {});
    tick_like(app, "smoke_stride_up");
    if (app.box.ticked_count != 3 or !is_ticked(app, "smoke_stride_left") or summarize_boxes(app).frames != 12)
    {
      report(app, Status::error("the three directions of one animation were not ticked together"));
    }
    if (!summarize_boxes(app).is_mixed(level::FrameField::kBoxX))
    {
      report(app, Status::error("boxes that differ were not said to"));
    }
    app.project_modified = false;
    break;
  }
  case 126: {
    // Drawn for a frame with the boxes differing; then dragged by the box's own corner and the baseline
    const ImGuiWindow* window = ImGui::FindWindowByName("Boxes and baselines");
    if (window == nullptr or !window->Active)
    {
      report(app, Status::error("the Boxes and baselines window is not on screen"));
    }
    level::FrameSummary from = summarize_boxes(app);
    const float right = from.value(level::FrameField::kBoxX) + from.value(level::FrameField::kBoxWidth);
    edit_boxes(app, drag_grip(from, BoxGrip{.edges = BoxGrip::kAll}, 1, 1));
    from = summarize_boxes(app);
    if (from.is_mixed(level::FrameField::kBoxWidth) or from.is_mixed(level::FrameField::kBoxY))
    {
      report(app, Status::error("dragging the box did not give every frame the one box"));
    }
    edit_boxes(app, drag_grip(from, BoxGrip{.edges = BoxGrip::kRight | BoxGrip::kBottom}, 2, 1));
    if (edit_boxes(app, drag_grip(from, BoxGrip{.reach = true, .edges = BoxGrip::kBottom}, 0, 6)) != 12)
    {
      report(app, Status::error("the baseline did not reach every frame of every animation"));
    }
    const level::FrameSummary to = summarize_boxes(app);
    if (
      to.mixed.any() or to.sorted != 12 or to.value(level::FrameField::kBaseline) != 6.0F or
      to.value(level::FrameField::kBoxX) + to.value(level::FrameField::kBoxWidth) != right + 3.0F)
    {
      report(app, Status::error("the animations were not all given the one box and baseline"));
    }
    if (!app.project_modified)
    {
      report(app, Status::error("editing the boxes did not mark the project modified"));
    }
    // A near edge dragged past the far one stops a pixel short of it
    const level::FrameEdit past = drag_grip(to, BoxGrip{.edges = BoxGrip::kLeft}, 100, 0);
    if (past.values[static_cast<std::size_t>(level::FrameField::kBoxWidth)] != 1.0F)
    {
      report(app, Status::error("a box was dragged inside out"));
    }
    // The last frame of each, whatever its number
    app.box.pick.align = level::FrameAlign::kStretch;
    pick_frame(app, 3, 4, PickMode::kOnly);
    const std::size_t last = edit_boxes(app, level::FrameEdit{}.set(level::FrameField::kBaseline, 9.0F));
    const project::Project& pr = *app.project;
    const project::SequenceRef down = project::find_sequence(pr, "smoke_stride_down");
    const level::SpriteSheet& sheet = pr.sprites[down.sheet];
    level::SpriteFrame frame;
    if (
      last != 3 or level::frame_count(sheet, sheet.sequences[down.sequence]) != 6 or
      !level::sequence_frame(sheet, sheet.sequences[down.sequence], 5, frame) or
      frame.rect != (level::PixelRect{32, 16, 16, 16}) or sheet.groups[frame.group].sorting.y_offset_max != 9.0F)
    {
      report(app, Status::error("the last frame of each animation was not the one edited"));
    }
    // Then the first two by number as well, picked with Ctrl and Shift in animations of two lengths
    app.box.pick.align = level::FrameAlign::kNumber;
    pick_frame(app, 0, 6, PickMode::kOnly);
    pick_frame(app, 1, 2, PickMode::kExtend);
    pick_frame(app, 4, 6, PickMode::kToggle);
    if (summarize_boxes(app).frames != 7)
    {
      report(app, Status::error("frames picked by number were not the ones each animation has"));
    }
    // The game reads what it always did: a file with the grid in pieces comes back as it was
    file_action(app, FileAction::kSaveProjectAs, app.project_path.c_str());
    file_action(app, FileAction::kLoadSpriteSheet, "smoke_project/sprites/smoke_boxes.sprite.json");
    const project::SequenceRef back = project::find_sequence(pr, "smoke_stride_down");
    if (
      !back.found() or summarize_boxes(app).frames != 7 or
      !level::sequence_frame(pr.sprites[back.sheet], pr.sprites[back.sheet].sequences[back.sequence], 5, frame) or
      pr.sprites[back.sheet].groups[frame.group].sorting.y_offset_max != 9.0F)
    {
      report(app, Status::error("the edited boxes did not come back from the sheet's file"));
    }
    break;
  }
  case 127: {
    // Every frame alike again, which has the grid whole again; and drawn under a job
    app.box.pick = level::FramePick{};
    edit_boxes(app, level::FrameEdit{}.set(level::FrameField::kBaseline, 7.0F));
    const project::SequenceRef down = project::find_sequence(*app.project, "smoke_stride_down");
    if (!down.found() or app.project->sprites[down.sheet].sequences[down.sequence].count != 1)
    {
      report(app, Status::error("a grid whose frames agree again was left in pieces"));
    }
    file_action(app, FileAction::kSaveLevel, app.path.c_str());
    if (!busy(app) or !ImGui::FindWindowByName("Boxes and baselines")->Active)
    {
      report(app, Status::error("the Boxes and baselines window is not on screen to be drawn while busy"));
      break;
    }
    boxes_window(app);
    app.box.open = false;
    break;
  }
  case 128: {
    // One frame of a grid made to bob, by what the Sprite sheets window's own controls do
    project::Project& pr = *app.project;
    const std::size_t at = project::find_sprite_sheet(pr, "smoke_boxes");
    const std::size_t tree = project::find_game_object(pr, level::GameObjectKind::kStatic, "smoke_tree_1");
    if (at == project::kNoSpriteSheet or tree == level::kNoGameObject)
    {
      report(app, Status::error("nothing to make bob"));
      break;
    }
    level::SpriteSheet& sheet = pr.sprites[at];
    const level::FrameGroup row{
      .layout = level::FrameLayout::kGrid,
      .rect = {0, 0, 16, 16},
      .aabb = {4, 8, 8, 8},
      .rows = 2,
      .cols = 3,
      .start = 4};
    const std::size_t sequence = level::set_sequence(sheet, "smoke_bob", &row, 1);
    const std::size_t group = sheet.sequences[sequence].first;
    app.sprite.open = true;
    app.sprite.sheet = at;
    app.sprite.sequence = sequence;
    app.sprite.motion = level::FrameMotion{.path = level::MotionPath::kSway, .frames = 4, .x = 0.0F, .y = -3.0F};
    app.project_modified = false;
    const auto offsets_are = [&](std::initializer_list<level::FrameOffset> want) {
      const level::FrameGroup& g = sheet.groups[group];
      return std::equal(
        want.begin(),
        want.end(),
        sheet.offsets.begin() + g.offsets_first,
        sheet.offsets.begin() + g.offsets_first + g.offsets_count);
    };
    // The frame it repeats is the first the grid showed, which its rectangle was not
    if (
      !set_frame_layout(app, group, level::FrameLayout::kRepeat) or !app.project_modified or
      sheet.groups[group].rect != (level::PixelRect{16, 16, 16, 16}) or !offsets_are({{0, 0}, {0, -3}, {0, 0}, {0, 3}}))
    {
      report(app, Status::error("a grid was not made a repeat of its first frame, along the motion asked for"));
    }
    if (
      !edit_frame_offset(app, group, 1, OffsetEdit::kDuplicate) or
      !edit_frame_offset(app, group, 0, OffsetEdit::kLater) or !edit_frame_offset(app, group, 4, OffsetEdit::kRemove) or
      edit_frame_offset(app, group, 0, OffsetEdit::kEarlier) or !offsets_are({{0, -3}, {0, 0}, {0, -3}, {0, 0}}))
    {
      report(app, Status::error("the offsets of a repeated frame were not the ones edited"));
    }
    if (
      !set_frame_motion(app, group, level::FrameMotion{.frames = 1}) or !offsets_are({{0, 0}}) or
      edit_frame_offset(app, group, 0, OffsetEdit::kRemove))
    {
      report(app, Status::error("the last frame of a sequence was removed from it"));
    }
    set_frame_motion(app, group, level::FrameMotion{.path = level::MotionPath::kCircle, .frames = 8, .x = 6, .y = -40});
    // A static that plays it is drawn, and so is taken hold of, where its frame is
    const std::size_t set = project::find_animation_set(pr, pr.game_objects[tree].animations.view());
    fill_static_animations(app, pr.animations[set], "smoke_bob");
    select_game_object(app, tree);
    center_view_on_object(app, tree);
    app.sprite.playing = true;
    ImGui::SetWindowFocus("Sprite sheets");
    break;
  }
  case 129: {
    project::Project& pr = *app.project;
    const ImGuiWindow* window = ImGui::FindWindowByName("Sprite sheets");
    if (window == nullptr or !window->Active)
    {
      report(app, Status::error("the Sprite sheets window is not on screen"));
    }
    const std::size_t tree = project::find_game_object(pr, level::GameObjectKind::kStatic, "smoke_tree_1");
    const float cell_x = pr.game_objects[tree].x / static_cast<float>(app.level->settings.cell_width);
    const float cell_y = pr.game_objects[tree].y / static_cast<float>(app.level->settings.cell_height);
    const float up = 40.0F / static_cast<float>(app.level->settings.cell_height);
    if (game_object_at(app, cell_x, cell_y - up) != tree or game_object_at(app, cell_x, cell_y) == tree)
    {
      report(app, Status::error("an object whose frame is offset was not found where it is drawn"));
    }
    if (const GroundBox ground = ground_box(app, pr.game_objects[tree]); ground.top != 0.0F or ground.height != 8.0F)
    {
      report(app, Status::error("offsetting a frame moved the ground its object stands on"));
    }
    file_action(app, FileAction::kSaveProjectAs, app.project_path.c_str());
    file_action(app, FileAction::kLoadSpriteSheet, "smoke_project/sprites/smoke_boxes.sprite.json");
    const project::SequenceRef bob = project::find_sequence(pr, "smoke_bob");
    level::SpriteFrame frame;
    if (
      !bob.found() or level::frame_count(pr.sprites[bob.sheet], pr.sprites[bob.sheet].sequences[bob.sequence]) != 8 or
      !level::sequence_frame(pr.sprites[bob.sheet], pr.sprites[bob.sheet].sequences[bob.sequence], 2, frame) or
      !(frame.offset == level::FrameOffset{6, 0}) or frame.rect != (level::PixelRect{16, 16, 16, 16}))
    {
      report(app, Status::error("a repeated frame did not come back from the sheet's file"));
      break;
    }
    // Back to the one frame, and to a repeat again for the window to draw once more
    if (
      !set_frame_layout(app, frame.group, level::FrameLayout::kSingle) or !pr.sprites[bob.sheet].offsets.empty() or
      !set_frame_layout(app, frame.group, level::FrameLayout::kRepeat))
    {
      report(app, Status::error("a repeated frame was not made a single one"));
    }
    app.sprite.playing = false;
    ImGui::SetWindowFocus("Sprite sheets");
    break;
  }
  case 130:
    app.sprite.open = false;
    break;
  case 131: {
    // Squashing tile layers, through the dialog's own commands. Three layers of a stack and one above
    // it: what shows at the first cell is on the middle one, under a tile with nothing drawn on it
    level::Level& lv = *app.level;
    constexpr level::TileIndex kBlankTile = 20;
    const auto id = static_cast<level::TileSetId>(app.tileset);
    if (
      app.tileset >= app.project->tilesets.size() or tile_coverage(app, level::TileRef{id, 0}, true) != 255 or
      tile_coverage(app, level::TileRef{id, kBlankTile}, true) != 0)
    {
      report(app, Status::error("the demo atlas does not have the solid and the blank tile the squash needs"));
      break;
    }
    const std::size_t base = level::add_layer(lv, level::LayerKind::kTiles, "smoke base");
    app.smoke_squash_base = base;
    for (const char* name : {"smoke middle", "smoke top", "smoke above"})
    {
      level::add_layer(lv, level::LayerKind::kTiles, name);
    }
    const auto put = [&lv, id](std::size_t layer, int x, level::TileIndex t) {
      level::plane<level::TileGrid>(lv.layers[layer]).at(x, 0) = level::TileRef{id, t};
    };
    put(base, 0, 0);
    put(base, 1, 2);
    put(base + 1, 0, 3);
    put(base + 2, 0, kBlankTile);
    lv.layers[base + 3].locked = true;
    app.generators.fill_layer = base + 2;
    app.generators.scatter_layer = base + 3;
    open_squash(app);
    if (
      app.squash.pick != level::SquashPick::kTopVisible or !app.squash.layers.test(base + 2) or
      app.squash.layers.test(base + 3))
    {
      report(app, Status::error("the squash dialog did not start with the visible, unlocked layers ticked"));
    }
    app.squash.layers.reset();
    for (std::size_t i = 0; i < 3; ++i)
    {
      app.squash.layers.set(base + i);
    }
    break;
  }
  case 132: {
    // The dialog was drawn, and counted what the choice would do
    level::Level& lv = *app.level;
    const std::size_t base = app.smoke_squash_base;
    const std::size_t before = lv.layers.size();
    const level::SquashResult& plan = app.squash.plan;
    if (
      !ImGui::IsPopupOpen("Squash tile layers") or app.squash.stale or plan.layers != 3 or plan.cells != 2 or
      plan.dropped != 2)
    {
      report(app, Status::error("the squash dialog did not come up and count what it would do"));
    }
    squash_tile_layers(app);
    const auto id = static_cast<level::TileSetId>(app.tileset);
    if (
      lv.layers.size() != before - 2 or app.layer != base or lv.layers[base].name.view() != "smoke base squashed" or
      app.squash.open)
    {
      report(app, Status::error("three layers were not squashed into one, selected and in the lowest one's place"));
      break;
    }
    const auto& cells = level::plane<level::TileGrid>(lv.layers[base]);
    if (cells.at(0, 0) != level::TileRef{id, 3} or cells.at(1, 0) != level::TileRef{id, 2} or !cells.at(2, 0).empty())
    {
      report(app, Status::error("the squash did not keep the topmost tile that shows"));
    }
    if (app.generators.fill_layer != base or app.generators.scatter_layer != base + 1)
    {
      report(app, Status::error("the Generate panel's layers did not follow the squash"));
    }
    break;
  }
  case 133: {
    // The dialog has gone. Again with what is above it, taking the lowest tile and keeping both
    level::Level& lv = *app.level;
    const std::size_t base = app.smoke_squash_base;
    if (ImGui::IsPopupOpen("Squash tile layers"))
    {
      report(app, Status::error("the squash dialog did not put itself away"));
    }
    const auto id = static_cast<level::TileSetId>(app.tileset);
    level::plane<level::TileGrid>(lv.layers[base + 1]).at(0, 0) = level::TileRef{id, 0};
    const std::size_t before = lv.layers.size();
    open_squash(app);
    app.squash.layers.reset();
    app.squash.layers.set(base);
    app.squash.layers.set(base + 1);
    app.squash.pick = level::SquashPick::kBottomVisible;
    app.squash.keep = true;
    squash_tile_layers(app);
    if (
      lv.layers.size() != before + 1 or app.layer != base + 1 or !lv.layers[base + 1].visible or
      lv.layers[base].visible or lv.layers[base + 2].visible or app.generators.scatter_layer != base + 2 or
      level::plane<level::TileGrid>(lv.layers[base + 1]).at(0, 0) != level::TileRef{id, 3})
    {
      report(app, Status::error("squashing with the originals kept did not add a layer and hide them"));
    }
    break;
  }
  case 134:
    // The later steps know nothing of these
    while (app.level->layers.size() > app.smoke_squash_base)
    {
      level::remove_layer(*app.level, app.level->layers.size() - 1);
    }
    app.layer = 0;
    invalidate_view(app);
    break;
  case 135:
  case 137: {
    // "Preserve the look": two stacks with a tile at half strength on top, and a tile alone. Twice, since the second
    // time has nothing left to draw
    level::Level& lv = *app.level;
    const auto id = static_cast<level::TileSetId>(app.tileset);
    const level::TileSet& ts = app.project->tilesets[app.tileset];
    const std::size_t base = level::add_layer(lv, level::LayerKind::kTiles, "smoke base");
    app.smoke_squash_base = base;
    level::add_layer(lv, level::LayerKind::kTiles, "smoke over");
    level::add_layer(lv, level::LayerKind::kTiles, "smoke faint");
    const auto put = [&lv, id](std::size_t layer, int x, level::TileIndex t) {
      level::plane<level::TileGrid>(lv.layers[layer]).at(x, 0) = level::TileRef{id, t};
    };
    put(base, 0, 3);
    put(base + 2, 0, 2);
    put(base, 1, 2);
    put(base + 1, 1, 0);
    put(base + 2, 1, 3);
    put(base, 2, 3);
    lv.layers[base + 2].opacity = 0.5F;
    if (step == 135)
    {
      app.smoke_tile_count = ts.tiles.size();
    }
    open_squash(app);
    app.squash.layers.reset();
    for (std::size_t i = 0; i < 3; ++i)
    {
      app.squash.layers.set(base + i);
    }
    if (app.squash.preserve)
    {
      report(app, Status::error("adding tiles to the atlas has to be asked for"));
    }
    app.squash.preserve = true;
    break;
  }
  case 136:
  case 138: {
    const level::MergeSummary& sum = app.squash.merge;
    if (
      !ImGui::IsPopupOpen("Squash tile layers") or app.squash.stale or !app.squash.merge_status.ok or sum.layers != 3 or
      sum.cells != 3 or sum.merged != 2 or sum.stacks != 2 or sum.tiles < 2 or sum.target != app.tileset)
    {
      report(app, Status::error("the squash dialog did not count the tiles it would draw"));
    }
    squash_tile_layers(app);
    break;
  }
  case 139: {
    // Both jobs and the reload after them are done
    const level::Level& lv = *app.level;
    const std::size_t base = app.smoke_squash_base;
    const level::TileSet& ts = app.project->tilesets[app.tileset];
    const image::Image& atlas = app.assets.images[app.tileset];
    if (lv.layers.size() != base + 1 or lv.layers[base].opacity != 1.0F or !app.assets.status[app.tileset].ok)
    {
      report(app, Status::error("the layers were not squashed into one, over an atlas that loads"));
      break;
    }
    const auto& cells = level::plane<level::TileGrid>(lv.layers[base]);
    const std::size_t columns = level::slice_grid(ts.slice, atlas.width, atlas.height).width;
    if (
      !ts.image.view().ends_with("-merged.png") or ts.tiles.size() != app.smoke_tile_count + columns or
      cells.at(0, 0).tile < app.smoke_tile_count or cells.at(1, 0).tile < app.smoke_tile_count or
      cells.at(2, 0).tile != 3 or cells.values != level::plane<level::TileGrid>(lv.layers[base - 1]).values)
    {
      report(
        app,
        Status::error("squashing twice did not add the merged tiles once, in one new row, and use them both times"));
      break;
    }
    const auto pixel = [&](level::TileIndex t, int x, int y) {
      const level::TileRect r = level::tile_rect(ts.slice, atlas.width, atlas.height, t);
      return atlas.at(r.x + x, r.y + y);
    };
    std::size_t wrong = 0;
    for (int y = 0; y < ts.slice.tile_height; ++y)
    {
      for (int x = 0; x < ts.slice.tile_width; ++x)
      {
        // Tile 0 is solid, so what is under it at the second cell does not count
        const image::Rgba first = image::blend(pixel(3, x, y), pixel(2, x, y), 0.5F);
        const image::Rgba second = image::blend(pixel(0, x, y), pixel(3, x, y), 0.5F);
        wrong += (pixel(cells.at(0, 0).tile, x, y) == first) ? 0 : 1;
        wrong += (pixel(cells.at(1, 0).tile, x, y) == second) ? 0 : 1;
      }
    }
    if (wrong > 0)
    {
      report(app, Status::error(format<96>("%zu pixel(s) of the merged tiles are not what was there", wrong)));
    }
    // What is on disk is what is in memory: the project names the new atlas once it is saved
    file_action(app, FileAction::kSaveProjectAs, app.project_path.c_str());
    if (app.project_modified)
    {
      report(app, Status::error("the project with the merged tiles could not be written"));
    }
    level::remove_layer(*app.level, base);
    level::remove_layer(*app.level, base - 1);
    app.layer = 0;
    invalidate_view(app);
    break;
  }
  case 140: {
    // How much water the weather starts with, painted as any other layer of amounts is
    level::Level& lv = *app.level;
    app.panels.layers = true;
    for (const auto kind : {level::LayerKind::kMoisture, level::LayerKind::kAccumulation, level::LayerKind::kHumidity})
    {
      app.layer = add_layer(lv, kind, enum_name(kind));
      app.brush.scalar_mode = ScalarMode::kSet;
      app.brush.value = 1.5F;
      paint_rect(app, level::Cell{1, 1}, level::Cell{4, 3}, false);
      paint_rect(app, level::Cell{4, 3}, level::Cell{4, 3}, true);
      const auto& cells = level::plane<level::ScalarGrid>(lv.layers[app.layer]);
      if (cells.at(1, 1) != 1.5F or cells.at(4, 3) != 0.0F or cells.at(0, 0) != 0.0F)
      {
        report(app, Status::error("painting how much water the weather starts with did not write it"));
      }
      app.undo.undo(lv);
      if (cells.at(4, 3) != 1.5F)
      {
        report(app, Status::error("erasing what the weather starts with was not undone"));
      }
    }
    ImGui::SetWindowFocus("Layers");
    break;
  }
  case 141:
  case 142:
  case 143: {
    // The Layers panel and the map, drawn with each of them selected in turn; then they go
    level::Level& lv = *app.level;
    if (!level::is_starting_moisture(lv.layers[app.layer].kind))
    {
      report(app, Status::error("the layer of what the weather starts with is not selected"));
      break;
    }
    level::remove_layer(lv, app.layer);
    app.layer = lv.layers.size() - 1;
    app.undo.clear();
    invalidate_view(app);
    break;
  }
  case 144: {
    // Masks for the snow on two tiles, painted as the window does: one keeps all of it, and the other
    // none on its lower half and half of it at one pixel
    level::Level& lv = *app.level;
    app.selection.retarget(app.tileset);
    app.selection.clear();
    app.selection.set(0, true);
    app.selection.set(1, true);
    open_accumulation_masks(app);
    const std::size_t bytes = app.split.mask_bytes();
    if (
      app.split.count != 2 or app.split.mode != SplitMode::kAccumulation or
      std::count(app.split.mask, app.split.mask + bytes, std::uint8_t{255}) != static_cast<std::ptrdiff_t>(bytes))
    {
      report(app, Status::error("the tiles to be masked do not start under all of the snow"));
      break;
    }
    // Nothing is drawn over what keeps all of the snow, and the more a mask takes away the more there is
    const auto opacity = [](std::uint8_t kept) {
      return split_tint(SplitMode::kAccumulation, kept) >> IM_COL32_A_SHIFT;
    };
    if (opacity(255) != 0 or opacity(128) == 0 or opacity(0) <= opacity(128))
    {
      report(app, Status::error("the mask for the snow is not drawn where it takes snow away"));
    }
    app.split.brush = 0;
    app.split.strength = 1.0F;
    for (int y = app.split.tile_height / 2; y < app.split.tile_height; ++y)
    {
      for (int x = 0; x < app.split.tile_width; ++x)
      {
        paint_split_mask(app, 1, x, y, true);
      }
    }
    app.split.strength = 0.5F;
    paint_split_mask(app, 1, 0, 0, true);
    app.smoke_tile_count = app.project->tilesets[app.tileset].tiles.size();
    app.smoke_atlas_height = app.project->tilesets[app.tileset].image_height;
    // Something on the map for the preview to lie on
    const auto id = static_cast<level::TileSetId>(app.tileset);
    app.layer = level::add_layer(lv, level::LayerKind::kTiles, "smoke snow");
    auto& cells = level::plane<level::TileGrid>(lv.layers[app.layer]);
    for (std::size_t i = 0; i < cells.values.size(); ++i)
    {
      cells.values[i] = level::TileRef{id, static_cast<level::TileIndex>(i % 2)};
    }
    app.view.snow = true;
    app.view.x = 0.0F;
    app.view.y = 0.0F;
    app.view.cell_pixels = 32.0F;
    write_accumulation_masks(app);
    break;
  }
  case 145:
  case 146: {
    // Drawn into the atlas and named by the one tile, and the second time over the mask it had
    const level::TileSet& ts = app.project->tilesets[app.tileset];
    const image::Image& atlas = app.assets.images[app.tileset];
    const level::TileIndex mask = ts.tiles[1].accumulation_mask;
    if (
      !app.assets.status[app.tileset].ok or mask != app.smoke_tile_count or !ts.tiles[mask].hidden or
      ts.tiles[0].accumulation_mask != level::kNoTileIndex or
      ts.image_height != app.smoke_atlas_height + ts.slice.tile_height + ts.slice.spacing_y)
    {
      report(app, Status::error("the mask was not drawn once, in a new row, for the tile that has one"));
      break;
    }
    const std::uint8_t corner = (step == 145) ? 128 : 64;
    const level::TileRect r = level::tile_rect(ts.slice, atlas.width, atlas.height, mask);
    if (
      level::accumulation_at(atlas.at(r.x, r.y)) != corner or level::accumulation_at(atlas.at(r.x + 1, r.y)) != 255 or
      level::accumulation_at(atlas.at(r.x, r.y + r.height - 1)) != 0)
    {
      report(app, Status::error("the mask in the atlas is not what was painted"));
    }
    if (step == 145)
    {
      app.split.strength = 0.75F;
      paint_split_mask(app, 1, 0, 0, true);
      write_accumulation_masks(app);
      break;
    }
    break;
  }
  case 147: {
    // A frame later, since an atlas is put in place after the map is drawn
    if (!app.assets.snow_ready[app.tileset])
    {
      report(app, Status::error("the map was not drawn under full snow"));
    }
    file_action(app, FileAction::kSaveProjectAs, app.project_path.c_str());
    if (app.project_modified)
    {
      report(app, Status::error("the project with the masks could not be written"));
    }
    // Taking them again finds what was painted
    if (const Status s = take_split_selection(app); !s.ok or app.split.mask[app.split.mask_bytes() / 2] != 64)
    {
      report(app, Status::error("taking a tile with a mask did not bring its mask"));
    }
    // And with all of the snow put back there is none
    clear_split_mask(app);
    write_accumulation_masks(app);
    break;
  }
  case 148:
    if (app.project->tilesets[app.tileset].tiles[1].accumulation_mask != level::kNoTileIndex)
    {
      report(app, Status::error("putting all of the snow back did not take the mask away"));
    }
    set_split_mode(app, SplitMode::kGround);
    clear_split(app);
    app.split.open = false;
    app.view.snow = false;
    level::remove_layer(*app.level, app.layer);
    app.layer = 0;
    app.undo.clear();
    invalidate_view(app);
    break;
  case 149: {
    // A mask for the snow on what a static is drawn from, painted as the window does
    project::Project& pr = *app.project;
    const project::SequenceRef bob = project::find_sequence(pr, "smoke_bob");
    if (!bob.found())
    {
      report(app, Status::error("no animation to paint a snow mask for"));
      break;
    }
    app.sprite.sheet = bob.sheet;
    app.sprite.sequence = bob.sequence;
    open_sprite_mask(app);
    SpriteMask& w = app.sprite_mask;
    // The one frame it repeats, at (16, 16)
    const auto kept = [&w](int x, int y) {
      return static_cast<int>(w.amounts[static_cast<std::size_t>(y) * static_cast<std::size_t>(w.width) + x]);
    };
    if (w.amounts == nullptr or w.sequence != std::string_view{"smoke_bob"} or w.modified or kept(20, 20) != 0)
    {
      report(app, Status::error("a sheet with no snow mask was not taken as one that keeps the snow off"));
      break;
    }
    set_sprite_snow(app, true);
    if (kept(16, 16) != 255 or kept(31, 31) != 255 or kept(15, 16) != 0 or kept(32, 31) != 0 or !w.modified)
    {
      report(app, Status::error("giving an animation snow did not give it to its frames alone"));
    }
    w.picking = false;
    w.brush = 1;
    w.strength = 0.5F;
    // At the frame's corner, so that some of the brush is off it
    paint_sprite_mask(app, 16, 16, true);
    if (kept(16, 16) != 128 or kept(17, 17) != 128 or kept(18, 16) != 255 or kept(15, 15) != 0)
    {
      report(app, Status::error("the brush did not keep to the frame it was used on"));
    }
    paint_sprite_mask(app, 0, 0, true);
    if (kept(0, 0) != 0)
    {
      report(app, Status::error("a pixel that is in no frame of the animation was painted"));
    }
    // By colour: with no limit to how unlike they are, all of the frame and nothing else, and back again
    w.picking = true;
    w.tolerance = 1.0F;
    w.strength = 1.0F;
    for (const bool touching : {true, false})
    {
      w.contiguous = touching;
      paint_sprite_mask(app, 20, 20, true);
      const bool all_off = kept(16, 16) == 0 and kept(31, 31) == 0;
      paint_sprite_mask(app, 20, 20, false);
      if (!all_off or kept(16, 16) != 255 or kept(31, 31) != 255 or kept(32, 31) != 0)
      {
        report(app, Status::error("picking by colour did not paint the frame, and take the paint away again"));
      }
    }
    w.picking = false;
    w.tolerance = 0.12F;
    w.brush = 0;
    w.strength = 0.5F;
    paint_sprite_mask(app, 16, 16, true);
    app.project_modified = false;
    write_sprite_mask(app);
    // Drawn under the job as well, which is when a window that ends itself twice aborts
    ImGui::SetWindowFocus("Sprite snow masks");
    break;
  }
  case 150: {
    project::Project& pr = *app.project;
    SpriteMask& w = app.sprite_mask;
    const std::size_t at = project::find_sprite_sheet(pr, w.sheet.view());
    const ImGuiWindow* window = ImGui::FindWindowByName("Sprite snow masks");
    if (window == nullptr or !window->Active)
    {
      report(app, Status::error("the Sprite snow masks window is not on screen"));
    }
    if (
      at == project::kNoSpriteSheet or w.modified or !app.project_modified or
      pr.sprites[at].accumulation_mask != std::string_view{"assets/atlases/smoke_boxes-snow.png"} or
      !sprite_atlas(app, at)->mask.ok)
    {
      report(app, Status::error("the snow mask was not written into the project and given to its sheet"));
      break;
    }
    // Under full snow the static that plays it has some on it, and is drawn with it for a frame
    const std::size_t tree = project::find_game_object(pr, level::GameObjectKind::kStatic, "smoke_tree_1");
    app.view.snow = true;
    app.looks = LookCache{};
    if (tree == level::kNoGameObject or look_of(app, pr.game_objects[tree]).snow == nullptr)
    {
      report(app, Status::error("no snow is shown on a static whose sheet has a mask for it"));
    }
    center_view_on_object(app, tree);
    // A mask of another size is one the game refuses, which is said
    const Path right = pr.sprites[at].accumulation_mask;
    pr.sprites[at].accumulation_mask.assign("artifacts/demo.layer.png");
    release_sprite_atlases(app);
    if (sprite_atlas(app, at)->mask.ok)
    {
      report(app, Status::error("a snow mask that is not as big as its atlas was not noticed"));
    }
    pr.sprites[at].accumulation_mask = right;
    release_sprite_atlases(app);
    file_action(app, FileAction::kSaveProjectAs, app.project_path.c_str());
    break;
  }
  case 151: {
    // Read back: the sheet's file names it, and what was painted is what is in it
    project::Project& pr = *app.project;
    SpriteMask& w = app.sprite_mask;
    app.view.snow = false;
    file_action(app, FileAction::kLoadSpriteSheet, "smoke_project/sprites/smoke_boxes.sprite.json");
    const std::size_t at = project::find_sprite_sheet(pr, "smoke_boxes");
    take_sprite_mask(app, "smoke_boxes", "smoke_bob");
    const auto width = static_cast<std::size_t>(w.width);
    if (
      pr.sprites[at].accumulation_mask.empty() or w.amounts == nullptr or w.amounts[16 * width + 16] != 128 or
      w.amounts[16 * width + 17] != 255 or w.amounts[0] != 0)
    {
      report(app, Status::error("the snow mask did not come back as it was painted"));
      break;
    }
    // Written again over its own file. The window is drawn here, while the job is running
    paint_sprite_mask(app, 17, 16, true);
    write_sprite_mask(app);
    if (!busy(app) or !ImGui::FindWindowByName("Sprite snow masks")->Active)
    {
      report(app, Status::error("the Sprite snow masks window is not on screen to be drawn while busy"));
      break;
    }
    sprite_mask_window(app);
    break;
  }
  case 152: {
    project::Project& pr = *app.project;
    const std::size_t at = project::find_sprite_sheet(pr, "smoke_boxes");
    if (
      pr.sprites[at].accumulation_mask != std::string_view{"assets/atlases/smoke_boxes-snow.png"} or
      file::exists("smoke_project/assets/atlases/smoke_boxes-2-snow.png"))
    {
      report(app, Status::error("a snow mask painted on again was not written over the one there was"));
    }
    // With no snow left on any of it, the sheet is one without a mask
    set_sprite_snow(app, false);
    write_sprite_mask(app);
    if (!pr.sprites[at].accumulation_mask.empty() or !app.project_modified or app.sprite_mask.modified)
    {
      report(app, Status::error("taking all of the snow away did not take the mask from the sheet"));
    }
    app.sprite_mask.open = false;
    break;
  }
  case 153: {
    // A sound for walking over a material, chosen from outside the project: it is asked about, copied in and
    // stored as the project's own
    project::Project& pr = *app.project;
    const level::MaterialId material = project::intern_material(pr, "smoke_gravel");
    app.project_modified = false;
    app.sound_material = material;
    app.sound_event = level::MaterialEvent::kWalking;
    copy_in_sound(app, FileAction::kMaterialSound, "smoke_step.ogg", "assets/audio/smoke_step.ogg");
    const level::MaterialSound& walking = level::sound_of(pr.materials[material], level::MaterialEvent::kWalking);
    if (
      walking.sound != std::string_view{"assets/audio/smoke_step.ogg"} or !walking.loop or !app.project_modified or
      app.sound_material != level::kNoMaterial)
    {
      report(app, Status::error("the sound chosen for walking over a material was not given to it"));
    }
    // Its row of the catalogs panel, opened down to the sounds, to be drawn in the next frame
    app.panels.catalogs = true;
    if (ImGuiWindow* win = ImGui::FindWindowByName("Catalogs & seasons"); win != nullptr)
    {
      ImGui::SetWindowFocus("Catalogs & seasons");
      win->StateStorage.SetInt(win->GetID("Materials"), 1);
      win->StateStorage.SetInt(material_sounds_id(win->ID, material), 1);
    }
    break;
  }
  case 154:
    // One frame for the dock to bring the panel to the front
    break;
  case 155: {
    const ImGuiWindow* win = ImGui::FindWindowByName("Catalogs & seasons");
    const level::MaterialId material = project::intern_material(*app.project, "smoke_gravel");
    const ImGuiTable* table =
      (win == nullptr) ? nullptr : ImGui::TableFindByID(ImHashStr("sounds", 0, material_sounds_id(win->ID, material)));
    if (table == nullptr or table->LastFrameActive != ImGui::GetFrameCount())
    {
      report(app, Status::error("the sounds of a material are not drawn in the catalogs panel"));
    }
    file_action(app, FileAction::kSaveProjectAs, "smoke_project/project.json");
    break;
  }
  case 156: {
    memory::Scope scope{app.memory.frame};
    char* text = nullptr;
    std::size_t size = 0;
    if (const Status read = file::read("smoke_project/project.json", app.memory.frame, text, size); !read.ok)
    {
      report(app, read);
      break;
    }
    const std::string_view manifest{text, size};
    if (
      manifest.find("\"Walking\"") == std::string_view::npos or
      manifest.find("\"assets/audio/smoke_step.ogg\"") == std::string_view::npos)
    {
      report(app, Status::error("the manifest does not say what walking over the material sounds like"));
    }
    break;
  }
  case 157: {
    // And a sound for the rain, chosen in the Weather window the same way
    project::Project& pr = *app.project;
    const std::size_t rain = project::find_weather_effect(pr, "smoke_rain");
    if (rain == level::kNoWeatherEffect)
    {
      report(app, Status::error("the weather effect to give a sound is gone"));
      break;
    }
    app.weather.effect = rain;
    app.project_modified = false;
    copy_in_sound(app, FileAction::kWeatherSound, "smoke_rain.ogg", "assets/audio/smoke_rain.ogg");
    if (pr.weather_effects[rain].sound != std::string_view{"assets/audio/smoke_rain.ogg"} or !app.project_modified)
    {
      report(app, Status::error("the sound chosen for the rain was not given to it"));
    }
    ImGui::SetWindowFocus("Weather");
    break;
  }
  case 158:
    // One frame for the dock to bring the window to the front
    break;
  case 159: {
    if (const ImGuiWindow* win = ImGui::FindWindowByName("Weather"); win == nullptr or !win->Active)
    {
      report(app, Status::error("the weather window is not on screen with the sound in it"));
    }
    file_action(app, FileAction::kSaveProjectAs, "smoke_project/project.json");
    memory::Scope scope{app.memory.frame};
    char* text = nullptr;
    std::size_t size = 0;
    if (const Status read = file::read("smoke_project/project.json", app.memory.frame, text, size); !read.ok)
    {
      report(app, read);
      break;
    }
    if (std::string_view{text, size}.find("\"assets/audio/smoke_rain.ogg\"") == std::string_view::npos)
    {
      report(app, Status::error("the manifest does not say what the rain sounds like"));
    }
    ImGui::SetWindowFocus("Catalogs & seasons");
    break;
  }
  case 160: {
    // An edit of a catalog has only the manifest to be written to, so it is the project's as well: "Save and quit"
    // writes that only if it has changed. Here it is made by the panel's own button, pressed in the next frame
    app.smoke_check.materials = app.project->materials.size();
    app.modified = false;
    app.project_modified = false;
    if (const ImGuiWindow* win = ImGui::FindWindowByName("Catalogs & seasons"); win != nullptr)
    {
      ImGui::ActivateItemByID(ImHashStr("Add", 0, ImHashStr("Materials", 0, win->ID)));
    }
    break;
  }
  case 161:
    // One frame for the button to be pressed in
    break;
  case 162: {
    if (app.project->materials.size() != app.smoke_check.materials + 1 or !app.modified or !app.project_modified)
    {
      report(app, Status::error("a material added in the catalogs panel is not a change to the project"));
    }
    app.project_modified = false;
    app.pending_delete = PendingDelete{
      .kind = DeleteKind::kMaterial,
      .index = app.project->materials.size() - 1,
      .what = "the added material",
      .confirmed = true};
    break;
  }
  case 163: {
    if (!app.project->materials.back().retired or !app.project_modified)
    {
      report(app, Status::error("a material deleted is not a change to the project"));
    }
    // With no project folder it is the level's file that carries them, and there is no manifest to wait for
    const Path manifest = app.project_path;
    app.project_path.clear();
    app.modified = false;
    app.project_modified = false;
    shared_data_modified(app);
    if (!app.modified or app.project_modified)
    {
      report(app, Status::error("a catalog edited with no project folder is not left to the level's file"));
    }
    app.project_path = manifest;
    app.project_modified = true;
    break;
  }
  case 164: {
    // Frames cut by drawing on the atlas, with the mouse and the keyboard as they come from the window
    const project::SequenceRef bob = project::find_sequence(*app.project, "smoke_bob");
    if (!bob.found())
    {
      report(app, Status::error("no sprite sheet to draw frames on"));
      break;
    }
    app.sprite.sheet = bob.sheet;
    app.sprite.sequence = bob.sequence;
    app.sprite.open = true;
    app.sprite.zoom = 2.0F;
    app.sprite.new_rows = 2;
    app.sprite.new_cols = 3;
    app.sprite.new_sequence.clear();
    ImGui::SetWindowFocus("Sprite sheets");
    break;
  }
  case 165:
    // One frame for the dock to bring the window to the front
    break;
  case 166:
    // Two rows of three frames of 16x16, let go of a pixel short of that
    smoke_drag_on_atlas(app, 10, 20, 56, 51);
    break;
  case 167:
  case 168:
    // The press and the release each take a frame, and the name is asked for in the one after
    break;
  case 169: {
    SpriteWindow& w = app.sprite;
    if (w.drawn != level::PixelRect{10, 20, 47, 32} or w.dragging)
    {
      report(app, Status::error("dragging over the atlas did not draw a rectangle on it"));
    }
    ImGui::GetIO().AddInputCharactersUTF8("smoke_drawn");
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, true);
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, false);
    app.project_modified = false;
    break;
  }
  case 170:
  case 171:
    break;
  case 172: {
    SpriteWindow& w = app.sprite;
    const project::SequenceRef cut = project::find_sequence(*app.project, "smoke_drawn");
    if (!cut.found() or cut.sheet != w.sheet or cut.sequence != w.sequence or !app.project_modified)
    {
      report(app, Status::error("naming what was drawn did not cut a sequence from it"));
      break;
    }
    const level::SpriteSheet& sheet = app.project->sprites[cut.sheet];
    const level::SpriteSequence& sequence = sheet.sequences[cut.sequence];
    level::SpriteFrame last;
    if (
      level::frame_count(sheet, sequence) != 6 or !level::sequence_frame(sheet, sequence, 5, last) or
      last.rect != level::PixelRect{42, 36, 16, 16} or last.aabb != level::PixelRect{0, 0, 16, 16} or !w.drawn.empty())
    {
      report(app, Status::error("what was drawn was not cut into its rows and columns"));
    }
    // And the same group drawn somewhere else, upwards
    redraw_frame_group(app, sequence.first);
    smoke_drag_on_atlas(app, 29, 23, 0, 0);
    break;
  }
  case 173:
  case 174:
    break;
  case 175: {
    SpriteWindow& w = app.sprite;
    const level::SpriteSheet& sheet = app.project->sprites[w.sheet];
    const level::FrameGroup& group = sheet.groups[sheet.sequences[w.sequence].first];
    if (
      group.rect != level::PixelRect{0, 0, 10, 12} or group.aabb != level::PixelRect{0, 0, 10, 12} or group.rows != 2 or
      group.cols != 3 or !w.redrawing.empty() or !w.drawn.empty())
    {
      report(app, Status::error("drawing a frame group again did not move it to what was drawn"));
    }
    // A click draws nothing, and takes away what was drawn
    take_drawn_rect(app, level::PixelRect{4, 4, 8, 8});
    w.ask_name = false;
    smoke_drag_on_atlas(app, 40, 40, 40, 40);
    break;
  }
  case 176:
  case 177:
    break;
  case 178:
    if (!app.sprite.drawn.empty())
    {
      report(app, Status::error("a click on the atlas did not take the drawn rectangle away"));
    }
    app.sprite.open = false;
    break;
  case 179: {
    // The place a portal is come out of at: put in front of it, then dragged on the map
    level::Registry& reg = app.level->registry;
    const level::Entity door =
      level::create_portal(reg, "smoke_arrival", {3, 3}, {2, 2}, level::Portal{.exit = level::Direction::kSouth});
    reg.get<level::Portal>(door).arrival_offset = level::offset_in_front({2, 2}, level::Direction::kSouth);
    // And its door, which is joined to it on the map and stays its door under another name
    app.game_object.prototype = level::make_game_object(level::GameObjectKind::kStatic, "Portal");
    app.game_object.prototype.name = "smoke_way_in";
    const std::size_t leaf = place_game_object(app, 4.0F, 3.0F);
    if (leaf == level::kNoGameObject)
    {
      report(app, Status::error("could not place a door for a portal"));
      break;
    }
    level::Portal& portal = reg.get<level::Portal>(door);
    portal.door.assign("smoke_way_out");
    const bool missing = !portal_problem(app, portal).empty();
    portal.door = app.project->game_objects[leaf].name;
    const bool found = portal_problem(app, portal).empty();
    const Name here = app.project->game_objects[leaf].level;
    app.project->game_objects[leaf].level.assign("elsewhere");
    const bool elsewhere = !portal_problem(app, portal).empty();
    app.project->game_objects[leaf].level = here;
    if (!missing or !found or !elsewhere)
    {
      report(app, Status::error("a portal's door is not told from one that is not there, or not in its level"));
    }
    if (
      !rename_game_object(app, leaf, "smoke_way_through") or portal.door != std::string_view{"smoke_way_through"} or
      !portal_problem(app, portal).empty())
    {
      report(app, Status::error("renaming a static did not take the portal it is the door of along"));
    }
    app.entity = door;
    app.game_object.selected = level::kNoGameObject;
    app.tool = Tool::kSelect;
    app.view.objects = true;
    app.properties_window = true;
    center_view_on(app, door);
    ImGui::SetWindowFocus("Viewport");
    break;
  }
  case 180:
    // One frame for the view to get there
    break;
  case 181: {
    // From the cell in front of it to one further off, past the corner it would be resized by
    const auto post = [&](float x, float y) {
      ImGui::GetIO().AddMousePosEvent(
        app.view.canvas_x + (x - app.view.x) * app.view.cell_pixels,
        app.view.canvas_y + (y - app.view.y) * app.view.cell_pixels);
    };
    app.modified = false;
    post(4.0F, 6.0F);
    ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, true);
    post(6.05F, 6.95F);
    break;
  }
  case 182:
    // The press and the drag each take a frame
    break;
  case 183:
    // Let go of outside the window, which the mouse is nowhere in: what is dragged stays where it got to
    ImGui::GetIO().AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    break;
  case 184: {
    level::Registry& reg = app.level->registry;
    const level::Entity door = level::find_portal(reg, "smoke_arrival");
    if (door == level::kNullEntity)
    {
      report(app, Status::error("the portal to come out of has gone"));
      break;
    }
    const level::Position offset = reg.get<level::Portal>(door).arrival_offset;
    const level::Position at = reg.get<level::Position>(door);
    const level::Extent size = reg.get<level::Extent>(door);
    if (offset.x != 2.0F or offset.y != 3.0F or !app.modified)
    {
      report(
        app,
        Status::error(
          "dragging the place a portal is come out of at put it %.2f, %.2f off its middle", offset.x, offset.y));
    }
    if (at.x != 3.0F or at.y != 3.0F or size.width != 2.0F or size.height != 2.0F)
    {
      report(app, Status::error("dragging the place a portal is come out of at changed the portal itself"));
    }
    if (const ImGuiWindow* window = ImGui::FindWindowByName("###Object properties");
        window == nullptr or !window->Active or app.entity != door)
    {
      report(app, Status::error("the properties window was not drawn for the portal"));
    }
    if (const std::size_t leaf =
          project::find_game_object(*app.project, level::GameObjectKind::kStatic, "smoke_way_through");
        leaf != level::kNoGameObject)
    {
      app.pending_delete =
        PendingDelete{.kind = DeleteKind::kGameObject, .index = leaf, .what = "door", .confirmed = true};
      process_deletes(app);
    }
    if (door_problem(app, reg.get<level::Portal>(door)).empty())
    {
      report(app, Status::error("a portal whose door was deleted says nothing of it"));
    }
    app.pending_delete =
      PendingDelete{.kind = DeleteKind::kObject, .entity = door, .what = "portal", .confirmed = true};
    process_deletes(app);
    break;
  }
  case 185: {
    // Frames all along the bottom of the atlas, too big to see at once: selecting one scrolls to it
    SpriteWindow& w = app.sprite;
    const level::SpriteSheet& sheet = app.project->sprites[w.sheet];
    w.open = true;
    w.zoom = 8.0F;
    w.new_rows = 1;
    w.new_cols = sheet.image_width / 16;
    w.new_sequence.assign("smoke_wide");
    take_drawn_rect(app, level::PixelRect{0, sheet.image_height - 16, sheet.image_width, 16});
    w.ask_name = false;
    cut_sequence(app);
    ImGui::SetWindowFocus("Sprite sheets");
    break;
  }
  case 186:
  case 187:
  case 188:
    // One frame for the dock to bring the window to the front, one to ask for the scrolling and one to do it
    break;
  case 189:
  case 192: {
    SpriteWindow& w = app.sprite;
    const level::SpriteSheet& sheet = app.project->sprites[w.sheet];
    const level::SpriteSequence& sequence = sheet.sequences[w.sequence];
    ImGuiWindow* const atlas = smoke_child("Sprite sheets", "##atlas");
    const std::size_t last = level::frame_count(sheet, sequence) - 1;
    const bool first_time = step == 189;
    level::SpriteFrame frame;
    level::SpriteFrame far_away;
    if (
      atlas == nullptr or !level::sequence_frame(sheet, sequence, w.frame, frame) or
      !level::sequence_frame(sheet, sequence, first_time ? last : 0, far_away))
    {
      report(app, Status::error("no atlas or no frames to scroll to"));
      break;
    }
    if (!smoke_in_view(*atlas, frame.rect, w.zoom) or smoke_in_view(*atlas, far_away.rect, w.zoom))
    {
      report(app, Status::error("the atlas is not scrolled to frame %zu, which was selected", w.frame));
    }
    if (first_time)
    {
      w.frame = last;
      break;
    }
    // Scrolled away from by hand, it stays where it was put
    ImGui::SetScrollX(atlas, 0.0F);
    ImGui::SetScrollY(atlas, 0.0F);
    break;
  }
  case 190:
  case 191:
  case 193:
  case 194:
    break;
  case 195: {
    if (const ImGuiWindow* const atlas = smoke_child("Sprite sheets", "##atlas");
        atlas == nullptr or atlas->Scroll.x != 0.0F or atlas->Scroll.y != 0.0F)
    {
      report(app, Status::error("the atlas cannot be scrolled away from the selected frame"));
    }
    app.sprite.open = false;
    // The palette follows a tile taken from the map the same way
    ImGui::SetWindowFocus("Tilesets");
    break;
  }
  case 196:
    break;
  case 197: {
    ImGuiWindow* const palette = smoke_child("Tilesets", "atlas");
    if (palette == nullptr)
    {
      report(app, Status::error("the palette is not on screen"));
      break;
    }
    ImGui::SetScrollX(palette, 0.0F);
    ImGui::SetScrollY(palette, 0.0F);
    break;
  }
  case 198:
    break;
  case 199:
  case 202: {
    const level::TileSet& ts = app.project->tilesets[app.tileset];
    const Texture& tex = app.assets.textures[app.tileset];
    ImGuiWindow* const palette = smoke_child("Tilesets", "atlas");
    const auto last = static_cast<level::TileIndex>(ts.tiles.size() - 1);
    const level::TileRect r = level::tile_rect(ts.slice, tex.width, tex.height, last);
    const bool picked = step == 202;
    // The zoom it starts out with, which nothing here changes
    if (palette == nullptr or smoke_in_view(*palette, level::PixelRect{r.x, r.y, r.width, r.height}, 2.0F) != picked)
    {
      report(app, Status::error("the palette is %s to its last tile", picked ? "not scrolled" : "already scrolled"));
    }
    if (!picked)
    {
      pick_tile_into_palette(app, level::TileRef{static_cast<level::TileSetId>(app.tileset), last});
    }
    break;
  }
  case 200:
  case 201:
    break;
  case 203:
    // A right click on the map puts any tool down
    app.tool = Tool::kPaint;
    app.modified = false;
    ImGui::SetWindowFocus("Viewport");
    smoke_right_click_map(app);
    break;
  case 204: {
    if (app.tool != Tool::kSelect or app.modified)
    {
      report(app, Status::error("a right click on the map did not go from Paint back to Select, or painted"));
    }
    // But on a path node it is the Node tool's own, which deletes that
    const ImVec2 at = smoke_map_middle(app);
    app.entity = level::create_path_node(app.level->registry, 0, level::Position{at.x, at.y});
    app.tool = Tool::kPathNode;
    break;
  }
  case 205:
  case 207:
    // The click before has been let go of by now
    smoke_right_click_map(app);
    break;
  case 206:
    if (app.tool != Tool::kPathNode or app.entity != level::kNullEntity)
    {
      report(app, Status::error("a right click on a path node did not delete it and keep the Node tool"));
    }
    break;
  case 208:
    if (app.tool != Tool::kSelect)
    {
      report(app, Status::error("a right click beside the path nodes did not put the Node tool down"));
    }
    // Nor while something is being dragged
    app.tool = Tool::kPan;
    break;
  case 209:
    ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, true);
    break;
  case 210:
    smoke_right_click_map(app);
    break;
  case 211:
    if (app.tool != Tool::kPan or !ImGui::IsMouseDown(ImGuiMouseButton_Left))
    {
      report(app, Status::error("a right click in the middle of a drag changed the tool"));
    }
    ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    break;
  case 212:
    break;
  case 213:
    // A song, from an empty window to a file that something names, with the mouse and the keys
    app.view.fit = true;
    request_song(app, SongRequest::kNewSong);
    if (!app.song.open or !app.song.loaded or song_modified(app) or app.song.song.element_count != 3)
    {
      report(app, Status::error("a new song is not a piano roll, an instrument and a speaker, or has changes"));
    }
    ImGui::SetWindowFocus("Songs");
    break;
  case 214:
  case 215:
    break;
  case 216:
    if (!app.song.focused or !app.song.notes_shown)
    {
      report(app, Status::error("the Songs window does not show the notes of the new song"));
    }
    app.modified = false;
    smoke_drag_on_roll(app, 10.0F, 60, 480.0F, 60);
    break;
  case 217:
  case 218:
    // The press and the release each take a frame
    break;
  case 219: {
    const sound::Note n = smoke_only_note(app, "drawing one");
    if (n.start != 0 or n.length != 480 or n.pitch != 60 or !song_modified(app) or app.song.pick.count() != 1)
    {
      report(
        app,
        Status::error("a note drawn over the first beat of C4 is %d ticks at %d, of %d", n.length, n.start, n.pitch));
    }
    // Trying it out is what drawing it does as well
    if (smoke_listen(app) < 0.01F)
    {
      report(app, Status::error("the note that was drawn was not heard"));
    }
    smoke_drag_on_roll(app, 240.0F, 60, 730.0F, 64);
    break;
  }
  case 220:
  case 221:
    break;
  case 222: {
    const sound::Note n = smoke_only_note(app, "moving it");
    if (n.start != 480 or n.length != 480 or n.pitch != 64)
    {
      report(app, Status::error("the note was moved to %d, %d, and not a beat on and to E4", n.start, n.pitch));
    }
    // By its end, to half of what it was
    smoke_drag_on_roll(app, 955.0F, 64, 715.0F, 64);
    break;
  }
  case 223:
  case 224:
    break;
  case 225: {
    const sound::Note n = smoke_only_note(app, "making it shorter");
    if (n.start != 480 or n.length != 240)
    {
      report(app, Status::error("the note is %d ticks long, and not half of what it was", n.length));
    }
    smoke_press(ImGuiKey_D, true);
    break;
  }
  case 226:
  case 227:
  case 228:
    break;
  case 229: {
    const auto notes = sound::notes_of(app.song.song, app.song.scene, app.song.notes);
    if (notes.size() != 2 or notes[1].start != 720 or app.song.pick.count() != 1 or !app.song.pick.test(1))
    {
      report(app, Status::error("Ctrl+D did not put the note after itself, or did not pick the new one"));
    }
    smoke_press(ImGuiKey_Z, true);
    break;
  }
  case 230:
  case 231:
  case 232:
    break;
  case 233:
    // The song's step alone, and nothing of the level's
    if (const sound::Note n = smoke_only_note(app, "undoing"); n.start != 480 or app.modified)
    {
      report(app, Status::error("Ctrl+Z in the Songs window did not undo only what Ctrl+D did"));
    }
    smoke_press(ImGuiKey_Space, false);
    break;
  case 234:
  case 235:
    break;
  case 236: {
    const float peak = smoke_listen(app);
    const audio::SongPosition at = audio::song_position(*app.sound.output);
    if (peak < 0.01F or !at.playing or at.tick < 900.0)
    {
      report(app, Status::error("the song is not heard: it is at tick %.0f, and as loud as %.3f", at.tick, peak));
    }
    // Changed while it plays, and heard so without starting over
    SongWindow& w = app.song;
    w.song.elements[2].params[sound::speaker::kGain] = 0.0F;
    song_changed(app, "Speaker off");
    static_cast<void>(smoke_listen(app));
    if (const float after = smoke_listen(app); after > 0.001F or audio::song_position(*app.sound.output).tick < 2700.0)
    {
      report(app, Status::error("turning the speaker down while the song plays left it as loud as %.3f", after));
    }
    smoke_press(ImGuiKey_Space, false);
    break;
  }
  case 237:
  case 238:
    break;
  case 239:
    if (audio::song_position(*app.sound.output).playing)
    {
      report(app, Status::error("Space did not stop the song"));
    }
    smoke_press(ImGuiKey_Z, true);
    break;
  case 240:
  case 241:
    break;
  case 242:
    // The clip cut to where its one note ends, with the button for it
    for (ImGuiWindow* const child : ImGui::GetCurrentContext()->Windows)
    {
      if (child->Active and std::strstr(child->Name, "##views_") != nullptr)
      {
        const ImGuiID tab = ImHashStr("Notes", 0, child->GetID("##tabs"));
        ImGui::ActivateItemByID(ImHashStr("Fit to notes", 0, tab));
      }
    }
    break;
  case 243:
    if (app.song.song.elements[2].params[sound::speaker::kGain] == 0.0F)
    {
      report(app, Status::error("the speaker is still off after undoing that"));
    }
    if (const std::int32_t length = app.song.song.parts[app.song.scene][app.song.notes].clip.length; length != 720)
    {
      report(app, Status::error("the clip is %d ticks after fitting it to a note that ends at 720", length));
    }
    smoke_press(ImGuiKey_S, true);
    break;
  case 244:
  case 245:
  case 246:
    break;
  case 247: {
    // In the project, under its name, with nothing asked
    if (song_modified(app) or !file::exists("smoke_project/songs/new-song.song.json"))
    {
      report(app, Status::error("Ctrl+S in the Songs window did not save the song into the project"));
    }
    // An effect, to be wired up by hand: the oscillator to it, and it to the speaker
    SongWindow& w = app.song;
    const std::size_t echo = sound::add_element(w.song, sound::ElementType::kDelay);
    if (!sound::disconnect(w.song, 1, 2) or echo != 3)
    {
      report(app, Status::error("the new song's oscillator was not wired to its speaker"));
    }
    w.song.elements[echo].x = 360.0F;
    w.song.elements[echo].y = 150.0F;
    song_changed(app, "Add delay");
    w.show_wires = true;
    break;
  }
  case 248:
  case 249:
    break;
  case 250: {
    if (audio::is_heard(app.song.song, 1))
    {
      report(app, Status::error("the oscillator is said to be heard with nothing leading from it to the speaker"));
    }
    const SongGraph& g = app.song.graph;
    const auto post = [&](std::size_t element, float x) {
      const sound::Element& e = app.song.song.elements[element];
      ImGui::GetIO().AddMousePosEvent(
        g.origin_x + e.x - g.x + x * audio::kElementWidth, g.origin_y + e.y - g.y + audio::kElementHeight * 0.5F);
    };
    post(1, 1.0F);
    ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, true);
    post(3, 0.0F);
    ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    post(3, 1.0F);
    ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, true);
    // Anywhere on the element will do
    post(2, 0.5F);
    ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    break;
  }
  case 251:
  case 252:
  case 253:
  case 254:
  case 255:
    break;
  case 256: {
    const sound::Song& song = app.song.song;
    if (!audio::is_heard(song, 1) or !audio::is_heard(song, 3) or song.wire_count != 3)
    {
      report(app, Status::error("dragging from port to port left %zu wires, and not three", song.wire_count));
    }
    static_cast<void>(save_song(app));
    // Something else, with the song changed: that is asked about first
    song_changed(app, "Nothing");
    app.song.song.bpm = 133.0F;
    request_song(app, SongRequest::kNewSound);
    break;
  }
  case 257:
    if (!ImGui::IsPopupOpen("Unsaved song") or app.song.song.one_shot)
    {
      report(app, Status::error("nothing was asked before a changed song made way for another"));
    }
    smoke_press(ImGuiKey_Enter, false);
    break;
  case 258:
  case 259:
    break;
  case 260: {
    SongWindow& w = app.song;
    if (!w.song.one_shot or song_modified(app) or ImGui::IsPopupOpen("Unsaved song"))
    {
      report(app, Status::error("saving the song did not go on to the new sound"));
    }
    const sound::Note note{.start = 0, .length = 240, .pitch = 69, .velocity = 100};
    if (!sound::set_notes(w.song, 0, 0, std::span{&note, 1}, sound::kTicksPerBeat).ok())
    {
      report(app, Status::error("the new sound has no piano roll"));
    }
    w.song.variants = 2;
    w.song.vary_pitch = 1.0F;
    song_changed(app, "Note");
    static_cast<void>(save_song(app));
    // Where a recording could be
    app.sound_material = 1;
    app.sound_event = level::MaterialEvent::kWalking;
    file_action(app, FileAction::kMaterialSound, "smoke_project/sounds/new-sound.sound.json");
    const auto& step_sound =
      app.project->materials[1].sounds[static_cast<std::size_t>(level::MaterialEvent::kWalking)].sound;
    if (step_sound != std::string_view{"sounds/new-sound.sound.json"})
    {
      report(
        app, Status::error("the material sounds like '%s', and not like the sound made for it", step_sound.c_str()));
    }
    if (!play_file(app, step_sound.view()) or smoke_listen(app) < 0.01F)
    {
      report(app, Status::error("the sound made for the material is not heard"));
    }
    if (!play_file(app, "songs/new-song.song.json") or smoke_listen(app) < 0.01F)
    {
      report(app, Status::error("the song is not heard where it is named"));
    }
    stop_file(app);
    app.sound.files.stale = true;
    refresh_song_files(app);
    if (app.sound.files.count != 2)
    {
      report(app, Status::error("the project has %zu songs and sounds, and not two", app.sound.files.count));
    }
    break;
  }
  case 261: {
    // A MIDI file: a beat of middle C and then one of G, at 96 ticks to the beat
    constexpr std::array<std::uint8_t, 45> kMidi{
      'M',  'T', 'h', 'd',  0,  0,   0,  6,    0,  0, 0, 1,    0,  96,  'M', 'T',  'r', 'k', 0, 0,    0,    23, 0,
      0xC0, 0,   0,   0x90, 60, 100, 96, 0x80, 60, 0, 0, 0x90, 67, 100, 96,  0x80, 67,  0,   0, 0xFF, 0x2F, 0};
    if (!file::write("smoke_tune.mid", kMidi.data(), kMidi.size()).ok)
    {
      report(app, Status::error("the MIDI file was not written"));
    }
    file_action(app, FileAction::kImportMidi, "smoke_tune.mid");
    const SongWindow& w = app.song;
    const auto notes =
      (w.notes < w.song.element_count) ? sound::notes_of(w.song, 0, w.notes) : std::span<const sound::Note>{};
    if (w.song.one_shot or notes.size() != 2 or notes[1].start != 480 or notes[1].pitch != 67 or !song_modified(app))
    {
      report(app, Status::error("the MIDI file's two notes did not make a song that is not saved yet"));
    }
    // A soundfont that is not there is said to be so, where it is chosen, and is no more than silence
    set_soundfont(app, "assets/soundfonts/none.sf2");
    if (soundfont(app) != nullptr or app.sound.font_problem.empty())
    {
      report(app, Status::error("a soundfont that is not there is not reported"));
    }
    set_soundfont(app, {});
    if (soundfont(app) != nullptr or !app.sound.font_problem.empty())
    {
      report(app, Status::error("a soundfont that was taken away is still said not to load"));
    }
    break;
  }
  case 262:
    // Drawn with a job running, which has a window that ends itself twice abort
    app.song.request = SongRequest::kNone;
    save(app);
    songs_window(app);
    break;
  case 263: {
    // The song from before, to be left open with a change for "Save and quit" to write
    song_changed(app, "Nothing");
    request_song(app, SongRequest::kOpen, "smoke_project/songs/new-song.song.json");
    static_cast<void>(save_song(app));
    song_saved(app);
    if (app.song.song.bpm != 133.0F or app.song.song.wire_count != 3)
    {
      report(app, Status::error("the song did not come back from its file as it was saved"));
    }
    app.song.song.bpm = 87.0F;
    song_changed(app, "Tempo");
    app.song.show_notes = true;
    break;
  }
  case 264: {
    // Drums beside it, whose first beat is dragged over
    SongWindow& w = app.song;
    const std::size_t drums = audio::add_lane(w.song, sound::ElementType::kDrums, sound::ElementType::kOscillator);
    if (drums == sound::kNoElement)
    {
      report(app, Status::error("there was no room for drums"));
      break;
    }
    song_changed(app, "Add lane");
    select_element(app, drums);
    // And the material that has the sound, with its play button
    if (ImGuiWindow* win = ImGui::FindWindowByName("Catalogs & seasons"); win != nullptr)
    {
      win->StateStorage.SetInt(material_sounds_id(win->ID, 1), 1);
    }
    break;
  }
  case 265:
  case 266:
    break;
  case 267: {
    const PianoRoll& r = app.song.roll;
    const auto post = [&r](float at, float row) {
      ImGui::GetIO().AddMousePosEvent(r.origin_x + at * r.step_width, r.origin_y + row * r.step_height);
    };
    // The kick is the first row, which is at the bottom
    post(0.5F, 3.5F);
    ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, true);
    post(3.5F, 3.5F);
    ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    break;
  }
  case 268:
  case 269:
    break;
  case 270: {
    const SongWindow& w = app.song;
    const sound::Pattern& pattern = w.song.parts[w.scene][w.notes].pattern;
    if (!pattern.test(0, 0) or !pattern.test(3, 0) or pattern.test(4, 0) or pattern.test(0, 1))
    {
      report(app, Status::error("dragging over the first four steps of the kick did not turn on those"));
    }
    if (smoke_listen(app) < 0.01F)
    {
      report(app, Status::error("the drum was not heard as it was put in"));
    }
    // One of plain tones, which up_down_test.sh makes. It is outside the project, so that is asked about
    if (file::exists("smoke_font.sf2"))
    {
      file_action(app, FileAction::kSoundfont, "smoke_font.sf2");
    }
    else
    {
      LVL_LOG_INFO() << "There is no smoke_font.sf2: playing with a soundfont is not tested";
    }
    break;
  }
  case 271:
    if (app.pending_import.action == FileAction::kSoundfont)
    {
      smoke_press(ImGuiKey_Enter, false);
    }
    break;
  case 272:
  case 273:
    break;
  case 274: {
    if (!file::exists("smoke_font.sf2"))
    {
      break;
    }
    SongWindow& w = app.song;
    const sound::Soundfont* const font = soundfont(app);
    if (font == nullptr or app.project->soundfont != std::string_view{"assets/soundfonts/smoke_font.sf2"})
    {
      report(app, Status::error("the soundfont was not copied into the project and loaded"));
      break;
    }
    const std::size_t roll = audio::add_lane(w.song, sound::ElementType::kPianoRoll, sound::ElementType::kSoundfont);
    const sound::Note note{.start = 0, .length = 480, .pitch = 69, .velocity = 100};
    if (
      roll == sound::kNoElement or
      !sound::set_notes(w.song, w.scene, roll, std::span{&note, 1}, 4 * sound::kTicksPerBeat).ok())
    {
      report(app, Status::error("there was no room for a lane with a soundfont instrument"));
      break;
    }
    w.song.elements[roll + 1].params[sound::soundfont::kProgram] = 5.0F;
    song_changed(app, "Add lane");
    // Its fields have the names of the instruments
    select_element(app, roll + 1);
    hear_note(app, roll, 69, 100, sound::kTicksPerBeat);
    if (smoke_listen(app) < 0.01F)
    {
      report(app, Status::error("a note of the soundfont's was not heard"));
    }
    // A MIDI file is played with all of its instruments, and that is one more to be kept
    std::error_code ec;
    std::filesystem::copy_file("smoke_tune.mid", "smoke_project/assets/audio/smoke_tune.mid", ec);
    if (ec or !play_file(app, "assets/audio/smoke_tune.mid") or smoke_listen(app) < 0.01F)
    {
      report(app, Status::error("the MIDI file was not heard"));
    }
    stop_file(app);
    // A smaller one for the game has what those two play, of which the project goes on to play
    FontTool& t = app.font_tool;
    open_font_tool(app, "smoke_project/assets/soundfonts/smoke_font.sf2", true);
    if (!t.loaded or std::ranges::count(t.picked, 1) != 2)
    {
      report(app, Status::error("what the project plays was not picked from its soundfont"));
      break;
    }
    t.use = true;
    file_action(app, FileAction::kExportSoundfont, "smoke_project/assets/soundfonts/small.sf2");
    break;
  }
  case 275:
    // A frame for the window to have the project play with it
    break;
  case 276: {
    if (!file::exists("smoke_font.sf2"))
    {
      break;
    }
    std::size_t all = 0;
    std::size_t some = 0;
    if (
      !file::size("smoke_font.sf2", all).ok or !file::size("smoke_project/assets/soundfonts/small.sf2", some).ok or
      some >= all)
    {
      report(app, Status::error("the soundfont for the game is %zu bytes, of the %zu that all of it is", some, all));
    }
    const sound::Soundfont* const small = soundfont(app);
    if (
      app.project->soundfont != std::string_view{"assets/soundfonts/small.sf2"} or small == nullptr or
      sound::preset_count(*small) != 2 or sound::preset_name(*small, 0, 5)[0] == '\0' or
      sound::preset_name(*small, 0, 9)[0] != '\0')
    {
      report(app, Status::error("the project does not play with one that has just what it plays"));
    }
    app.font_tool.open = false;
    app.modified = false;
    break;
  }
  case 277:
    // Another scene, which a rule has play while there is danger, when the speaker also fades out. Both are made with
    // the buttons for it.
    ImGui::SetWindowFocus("Songs");
    app.song.show_game = true;
    break;
  case 278:
    if (ImGuiWindow* const win = ImGui::FindWindowByName("Songs"); win != nullptr)
    {
      ImGui::ActivateItemByID(ImHashStr("+", 0, win->GetID("scenes")));
    }
    break;
  case 279:
  case 280:
    break;
  case 281: {
    const SongWindow& w = app.song;
    if (w.song.scene_count != 2 or w.scene != 1)
    {
      report(app, Status::error("the button for another scene did not add one"));
    }
    for (ImGuiWindow* const child : ImGui::GetCurrentContext()->Windows)
    {
      if (child->Active and std::strstr(child->Name, "##game_") != nullptr)
      {
        ImGui::ActivateItemByID(child->GetID("Add a rule"));
      }
    }
    break;
  }
  case 282:
    break;
  case 283: {
    SongWindow& w = app.song;
    const auto elements = w.song.all_elements();
    const auto speaker = static_cast<std::size_t>(
      std::ranges::find(elements, sound::ElementType::kSpeaker, &sound::Element::type) - elements.begin());
    if (speaker == elements.size())
    {
      report(app, Status::error("the song has no speaker"));
      break;
    }
    follow_signal(app, speaker, sound::speaker::kGain, sound::GameSignal::kDanger);
    const sound::Modulation* const m = sound::find_modulation(w.song, speaker, sound::speaker::kGain);
    if (
      w.song.scene_rule_count != 1 or w.song.scene_rules[0].scene != w.song.scene_count - 1 or m == nullptr or
      m->from != w.song.elements[speaker].params[sound::speaker::kGain] or m->to != 0.0F)
    {
      report(app, Status::error("the song does not follow the danger there is"));
    }
    w.scene = 0;
    w.cursor = 0;
    select_element(app, speaker);
    break;
  }
  case 284:
  case 285:
    break;
  case 286:
    if (!app.song.game_shown)
    {
      report(app, Status::error("the Game tab is not on screen"));
    }
    toggle_song(app);
    if (smoke_listen(app) < 0.01F)
    {
      report(app, Status::error("the song is not heard while there is no danger"));
    }
    app.song.signals[static_cast<std::size_t>(sound::GameSignal::kDanger)] = 1.0F;
    break;
  case 287:
  case 289: {
    // It is told in the frame after, and changes scene at the next bar, which is less than three seconds
    const bool follows = step == 287;
    const std::size_t scene = follows ? app.song.song.scene_count - 1 : 0;
    const std::size_t next = audio::song_position(*app.sound.output).queued;
    static_cast<void>(smoke_listen(app));
    static_cast<void>(smoke_listen(app));
    static_cast<void>(smoke_listen(app));
    const float peak = smoke_listen(app);
    const audio::SongPosition at = audio::song_position(*app.sound.output);
    if (!at.playing or next != scene or at.scene != scene or at.ruled != follows or peak > 0.001F)
    {
      report(
        app,
        Status::error(
          "with danger the song is at scene %zu and as loud as %.3f, %s its rules",
          at.scene,
          peak,
          follows ? "by" : "but for"));
    }
    app.song.follow_rules = false;
    break;
  }
  case 288:
    break;
  case 290: {
    SongWindow& w = app.song;
    toggle_song(app);
    w.follow_rules = true;
    w.signals = sound::default_game_signals();
    // What writes notes of its own, whose fields are drawn in turn
    for (const auto type :
         {sound::ElementType::kRandomWalk, sound::ElementType::kEuclidean, sound::ElementType::kDrone})
    {
      if (audio::add_lane(w.song, type, sound::ElementType::kOscillator) == sound::kNoElement)
      {
        report(app, Status::error("there was no room for a '%s'", sound::describe(type).label));
      }
    }
    const std::size_t arpeggiator = sound::add_element(w.song, sound::ElementType::kArpeggiator);
    if (arpeggiator == sound::kNoElement)
    {
      report(app, Status::error("there was no room for an arpeggiator"));
      break;
    }
    follow_signal(app, arpeggiator, sound::arpeggiator::kOctaves, sound::GameSignal::kSpeed);
    song_changed(app, "Add elements");
    select_element(app, arpeggiator);
    break;
  }
  case 291:
  case 292:
  case 293:
    select_element(app, app.song.song.element_count - 1 - 2 * static_cast<std::size_t>(step - 290));
    break;
  case 294: {
    // All that goes to the speaker, through both of the effects on pitch
    sound::Song& song = app.song.song;
    const std::size_t vibrato = sound::add_element(song, sound::ElementType::kVibrato);
    const std::size_t pitch = sound::add_element(song, sound::ElementType::kPitch);
    constexpr std::size_t kSpeaker = 2;
    bool wired = pitch != sound::kNoElement and sound::connect(song, vibrato, pitch).ok();
    for (std::size_t e = 0; e < vibrato and wired; ++e)
    {
      wired = !sound::disconnect(song, e, kSpeaker) or sound::connect(song, e, vibrato).ok();
    }
    if (!wired or !sound::connect(song, pitch, kSpeaker).ok())
    {
      report(app, Status::error("the effects on pitch could not be wired in before the speaker"));
      break;
    }
    song.elements[pitch].params[sound::pitch::kShape] = sound::pitch::kRandom;
    follow_signal(app, pitch, sound::pitch::kShift, sound::GameSignal::kCold);
    song_changed(app, "Add effects");
    select_element(app, vibrato);
    break;
  }
  case 295:
    select_element(app, app.song.song.element_count - 1);
    toggle_song(app);
    break;
  case 296:
    if (const float peak = smoke_listen(app); peak < 0.01F)
    {
      report(app, Status::error("through vibrato and pitch modulation the song is only as loud as %.3f", peak));
    }
    toggle_song(app);
    break;
  case 297:
    // The Songs window would be over the map
    app.song.open = false;
    ImGui::SetWindowFocus("Viewport");
    break;
  case 298: {
    // With the Select tool a right click offers the others: those that suit the selected layer
    level::Level& lv = *app.level;
    app.tool = Tool::kSelect;
    bool suited = true;
    std::size_t tiles = lv.layers.size();
    for (std::size_t i = 0; i < lv.layers.size(); ++i)
    {
      app.layer = i;
      const bool on_tiles = lv.layers[i].kind == level::LayerKind::kTiles;
      tiles = (on_tiles and tiles == lv.layers.size()) ? i : tiles;
      const bool locked = std::exchange(lv.layers[i].locked, false);
      suited = suited and tool_suits_layer(app, Tool::kPaint) and tool_suits_layer(app, Tool::kAutoTile) == on_tiles;
      lv.layers[i].locked = true;
      suited = suited and !tool_suits_layer(app, Tool::kPaint) and !tool_suits_layer(app, Tool::kAutoTile) and
        tool_suits_layer(app, Tool::kPick) and tool_suits_layer(app, Tool::kPortal);
      lv.layers[i].locked = locked;
    }
    app.layer = lv.layers.size();
    suited = suited and !tool_suits_layer(app, Tool::kPick) and tool_suits_layer(app, Tool::kPortal);
    if (!suited or tiles == lv.layers.size())
    {
      report(app, Status::error("the tools offered are not those that suit the selected layer"));
      break;
    }
    app.layer = tiles;
    lv.layers[tiles].locked = false;
    // So that whatever stands there does not have its own menu opened
    app.view.objects = false;
    smoke_right_click_map(app);
    break;
  }
  case 299:
    // A frame for the menu to find its size
    break;
  case 300: {
    const ImGuiContext& g = *ImGui::GetCurrentContext();
    const ImGuiWindow* const menu = g.OpenPopupStack.empty() ? nullptr : g.OpenPopupStack.back().Window;
    const ImVec2 at{app.view.canvas_x + app.view.canvas_w * 0.5F, app.view.canvas_y + app.view.canvas_h * 0.5F};
    if (menu == nullptr or !menu->Active)
    {
      report(app, Status::error("a right click with the Select tool did not open the menu of tools"));
      break;
    }
    ImRect around = menu->Rect();
    around.Expand(8.0F);
    if (!around.Contains(at))
    {
      report(app, Status::error("the menu of tools is not where the map was clicked"));
    }
    // It opens on the first of them, which is Pan, and Paint is the next one down
    ImGui::GetIO().AddKeyEvent(ImGuiKey_DownArrow, true);
    ImGui::GetIO().AddKeyEvent(ImGuiKey_DownArrow, false);
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, true);
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, false);
    break;
  }
  case 301:
  case 302:
  case 303:
  case 304:
  case 305:
    // Each press and release takes a frame
    break;
  case 306:
    if (app.tool != Tool::kPaint or ImGui::IsPopupOpen(0U, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
    {
      report(app, Status::error("choosing Paint in the menu of tools did not take it up and close the menu"));
    }
    app.tool = Tool::kSelect;
    app.view.objects = true;
    app.song.open = true;
    // The Project panel lists the soundfonts there are, each with a button to remove it
    app.panels.project = true;
    ImGui::SetWindowFocus("Project");
    break;
  case 307:
  case 308:
    break;
  case 309:
    if (file::exists("smoke_font.sf2"))
    {
      if (soundfont_files(app).size() != 2)
      {
        report(app, Status::error("the project has %zu soundfonts listed, not 2", soundfont_files(app).size()));
      }
      // One linked in place is not the project's to delete
      const Path used = app.project->soundfont;
      std::error_code ec;
      const Path outside{std::filesystem::absolute("smoke_font.sf2", ec).string()};
      set_soundfont(app, outside.view());
      remove_soundfont(app, outside.view());
      if (!app.project->soundfont.empty() or !file::exists("smoke_font.sf2"))
      {
        report(app, Status::error("removing a soundfont from outside the project did not just let go of it"));
      }
      set_soundfont(app, used.view());
      smoke_remove_soundfont("assets/soundfonts/smoke_font.sf2");
    }
    break;
  case 310:
  case 312:
  case 314:
  case 316:
    // A frame for the button or the key to be taken
    break;
  case 311:
  case 315:
    if (file::exists("smoke_font.sf2"))
    {
      if (!ImGui::IsPopupOpen("Delete?") or app.pending_delete.kind != DeleteKind::kSoundfont)
      {
        report(app, Status::error("the button to remove a soundfont did not ask about it"));
      }
      smoke_press(ImGuiKey_Enter, false);
    }
    break;
  case 313:
    if (file::exists("smoke_font.sf2"))
    {
      // The one that is not in use goes, and the other is still played with
      if (
        file::exists("smoke_project/assets/soundfonts/smoke_font.sf2") or soundfont_files(app).size() != 1 or
        app.project->soundfont != std::string_view{"assets/soundfonts/small.sf2"} or soundfont(app) == nullptr)
      {
        report(app, Status::error("removing a soundfont that is not in use did not remove just that"));
      }
      app.project_modified = false;
      smoke_remove_soundfont("assets/soundfonts/small.sf2");
    }
    break;
  case 317:
    if (
      file::exists("smoke_font.sf2") and
      (file::exists("smoke_project/assets/soundfonts/small.sf2") or !soundfont_files(app).empty() or
       !app.project->soundfont.empty() or soundfont(app) != nullptr or !app.sound.font_problem.empty() or
       !app.project_modified))
    {
      report(app, Status::error("removing the soundfont in use did not leave the project without one"));
    }
    break;
  case 318: {
    // The ground cut out of sprites. An animation of two frames, a still of one of them, and a static that plays
    // the still, on a sheet with a mask for its snow
    project::Project& pr = *app.project;
    const std::size_t at = project::find_sprite_sheet(pr, "smoke_boxes");
    const std::size_t tree = project::find_game_object(pr, level::GameObjectKind::kStatic, "smoke_tree_1");
    if (at == project::kNoSpriteSheet or tree == level::kNoGameObject)
    {
      report(app, Status::error("no sprites to cut the ground out of"));
      break;
    }
    level::SpriteSheet& sheet = pr.sprites[at];
    const level::FrameGroup row{.layout = level::FrameLayout::kGrid, .rect = {16, 16, 16, 16}, .rows = 1, .cols = 2};
    const level::FrameGroup still{.rect = {32, 16, 16, 16}, .flip_x = true};
    app.sprite.sheet = at;
    app.sprite.sequence = level::set_sequence(sheet, "smoke_ground", &row, 1);
    level::set_sequence(sheet, "smoke_ground_still", &still, 1);
    const std::size_t set = project::find_animation_set(pr, pr.game_objects[tree].animations.view());
    fill_static_animations(app, pr.animations[set], "smoke_ground_still");
    take_sprite_mask(app, "smoke_boxes", "smoke_ground");
    set_sprite_snow(app, true);
    write_sprite_mask(app);
    break;
  }
  case 319: {
    project::Project& pr = *app.project;
    SpriteSplit& w = app.sprite_split;
    open_sprite_split(app);
    if (w.amounts == nullptr or w.sequence != std::string_view{"smoke_ground"} or !w.chosen or !app.split.open)
    {
      report(app, Status::error("the split tool did not take the sheet and the animation that were chosen"));
      break;
    }
    const level::SpriteSheet& sheet = pr.sprites[project::find_sprite_sheet(pr, w.sheet.view())];
    w.picking = false;
    w.brush = 0;
    for (int y = 28; y < 32; ++y)
    {
      for (int x = 32; x < 48; ++x)
      {
        paint_sprite(app, w, x, y, true);
      }
    }
    // None of it in a frame of this animation, so not painted
    paint_sprite(app, w, 2, 2, true);
    if (std::count(w.amounts, w.amounts + w.width * w.height, std::uint8_t{0}) != w.width * w.height - 64)
    {
      report(app, Status::error("the brush did not paint the ground it was dragged over"));
    }
    app.smoke_atlas_height = w.height;
    app.smoke_sprite_atlas = sheet.atlas;
    ImGui::SetWindowFocus("Split ground");
    break;
  }
  case 320: {
    SpriteSplit& w = app.sprite_split;
    const ImGuiWindow* window = ImGui::FindWindowByName("Split ground");
    if (window == nullptr or !window->Active)
    {
      report(app, Status::error("the Split ground window is not on screen"));
      break;
    }
    // Counted by the window itself: the animation that was painted, and the still cut from the same pixels
    if (!w.planned or !w.status.ok or w.sequences < 2 or w.atlas_height <= w.height)
    {
      report(app, Status::error("the window does not say what the split would come to"));
    }
    app.project_modified = false;
    split_sprites(app);
    if (!busy(app))
    {
      report(app, Status::error("splitting the sprites did not start"));
      break;
    }
    // Drawn here, while the job is running, which is when a window that ends itself twice aborts
    split_window(app);
    break;
  }
  case 321: {
    project::Project& pr = *app.project;
    const std::size_t at = project::find_sprite_sheet(pr, "smoke_boxes");
    const level::SpriteSheet& sheet = pr.sprites[at];
    const SpriteAtlas* const atlas = sprite_atlas(app, at);
    // The one it had is the split atlas of the tiles as well, which has to stay as it is for them
    if (
      !atlas->status.ok or !atlas->mask.ok or !app.project_modified or
      sheet.atlas != std::string_view{"assets/atlases/lvl_demo_atlas-2-split.png"} or
      sheet.atlas == app.smoke_sprite_atlas or atlas->image.height <= app.smoke_atlas_height)
    {
      report(app, Status::error("the sheet does not draw from a taller atlas beside the one there was"));
      break;
    }
    level::SpriteFrame still;
    level::SpriteFrame second;
    const auto frame = [&sheet](const char* name, std::size_t i, level::SpriteFrame& out) {
      return level::sequence_frame(sheet, sheet.sequences[level::find_sequence(sheet, name)], i, out);
    };
    if (
      !frame("smoke_ground_still", 0, still) or !frame("smoke_ground", 1, second) or still.beneath.empty() or
      still.beneath != second.beneath or still.beneath.y < app.smoke_atlas_height or
      still.rect != (level::PixelRect{32, 16, 16, 16}) or atlas->image.at(40, 30).a != 0 or
      atlas->image.at(still.beneath.x + 8, still.beneath.y + 14).a == 0 or atlas->image.at(40, 20).a == 0)
    {
      report(app, Status::error("the painted ground was not moved to the bottom of the atlas for both animations"));
    }
    // What is on the map has its ground drawn beneath it, in each of the ways to look at it
    const std::size_t tree = project::find_game_object(pr, level::GameObjectKind::kStatic, "smoke_tree_1");
    app.looks = LookCache{};
    const ObjectLook& look = look_of(app, pr.game_objects[tree]);
    if (!look.has_beneath or look.beneath0.x <= look.beneath1.x or look.beneath0.y <= look.uv0.y)
    {
      report(app, Status::error("a static is not drawn with its ground, flipped as it is"));
    }
    // In the level that is open, so that it is drawn for a frame
    pr.game_objects[tree].level = app.level->settings.name;
    center_view_on_object(app, tree);
    app.view.split_parts = SplitParts::kColoured;
    app.view.snow = true;
    app.sprite.open = true;
    file_action(app, FileAction::kSaveProjectAs, app.project_path.c_str());
    break;
  }
  case 322: {
    // Read back, and split once more: that goes where the first did, and in the atlas that the editor made
    project::Project& pr = *app.project;
    app.view.split_parts = SplitParts::kDrawn;
    app.view.snow = false;
    file_action(app, FileAction::kLoadSpriteSheet, "smoke_project/sprites/smoke_boxes.sprite.json");
    const project::SequenceRef still = project::find_sequence(pr, "smoke_ground_still");
    SpriteSplit& w = app.sprite_split;
    if (
      !still.found() or
      !pr.sprites[still.sheet].groups[pr.sprites[still.sheet].sequences[still.sequence].first].has_beneath)
    {
      report(app, Status::error("the sheet's file does not say where its ground is"));
      break;
    }
    take_sprite_split(app, "smoke_boxes", "smoke_ground_still");
    app.smoke_atlas_height = w.height;
    app.smoke_sprite_atlas = pr.sprites[still.sheet].atlas;
    paint_sprite(app, w, 40, 27, true);
    split_sprites(app);
    break;
  }
  case 323: {
    project::Project& pr = *app.project;
    const std::size_t at = project::find_sprite_sheet(pr, "smoke_boxes");
    const SpriteAtlas* const atlas = sprite_atlas(app, at);
    if (
      pr.sprites[at].atlas != app.smoke_sprite_atlas or !atlas->status.ok or !atlas->mask.ok or
      atlas->image.height != app.smoke_atlas_height or atlas->image.at(40, 27).a != 0)
    {
      report(app, Status::error("more ground of the same animation was not put with what there was"));
    }
    app.split.open = false;
    app.sprite.open = false;
    app.sprite_split.chosen = false;
    break;
  }
  case 324: {
    // The speaker's level, which already goes by the danger there is, gets a wave and a curve of the song's own from
    // the same button
    SongWindow& w = app.song;
    w.open = true;
    w.show_notes = true;
    w.scene = 0;
    const auto elements = w.song.all_elements();
    const auto find = [&](sound::ElementType type) {
      return static_cast<std::size_t>(std::ranges::find(elements, type, &sound::Element::type) - elements.begin());
    };
    select_element(app, find(sound::ElementType::kPianoRoll));
    select_element(app, find(sound::ElementType::kSpeaker));
    ImGui::SetWindowFocus("Songs");
    break;
  }
  case 325:
  case 326:
  case 328:
  case 330:
  case 331:
  case 333:
  case 335:
  case 336:
  case 338:
  case 339:
  case 340:
  case 342:
  case 343:
  case 345:
  case 346:
  case 347:
    break;
  case 327:
    for (ImGuiWindow* const child : ImGui::GetCurrentContext()->Windows)
    {
      if (child->Active and std::strstr(child->Name, "##fields_") != nullptr)
      {
        const int param = static_cast<int>(sound::speaker::kGain);
        const ImGuiID row = ImHashData(&param, sizeof(param), child->GetID(static_cast<int>(app.song.element)));
        ImGui::ActivateItemByID(ImHashStr("~##follow", 0, row));
      }
    }
    break;
  case 329:
  case 332: {
    const auto& popups = ImGui::GetCurrentContext()->OpenPopupStack;
    if (popups.empty() or popups.back().Window == nullptr)
    {
      report(app, Status::error("the button before a parameter did not open its pop-up"));
      break;
    }
    ImGuiWindow* const popup = popups.back().Window;
    const float bottom = ImGui::GetMainViewport()->WorkPos.y + ImGui::GetMainViewport()->WorkSize.y;
    if (step == 329)
    {
      // As it is when opened from low on the screen: it grows with what there is to set of a wave
      ImGui::SetWindowPos(popup, ImVec2{popup->Pos.x, bottom - popup->Size.y});
    }
    else if (popup->Pos.y + popup->Size.y > bottom + 1.0F)
    {
      report(app, Status::error("the pop-up of a parameter goes off the screen with a wave in it"));
    }
    const char* const item = (step == 329) ? "A wave" : "Draw a curve";
    ImGui::ActivateItemByID(ImHashStr(item, 0, popup->GetID("song")));
    break;
  }
  case 334: {
    SongWindow& w = app.song;
    const sound::ParamWave* const wave = sound::find_wave(w.song, w.element, sound::speaker::kGain);
    if (
      wave == nullptr or wave->amount <= 0.0F or
      sound::find_modulation(w.song, w.element, sound::speaker::kGain) == nullptr)
    {
      report(app, Status::error("the speaker's level has no wave, or has stopped following the danger"));
    }
    if (
      !w.curve.shown or w.curve.element != w.element or w.curve.param != sound::speaker::kGain or
      w.curve.bottom <= w.curve.top or !ImGui::GetCurrentContext()->OpenPopupStack.empty())
    {
      report(app, Status::error("the lane with the curve is not there to draw in"));
    }
    // The wave would be heard over the curve
    static_cast<void>(sound::remove_wave(w.song, w.element, sound::speaker::kGain));
    song_changed(app, "Remove wave");
    smoke_drag_on_curve(app, ImVec2{2410.0F, 0.0F}, ImVec2{2410.0F, 0.0F}, ImGuiMouseButton_Left);
    break;
  }
  case 337: {
    const auto points = smoke_level_curve(app);
    const float level = param_now(app, app.song.curve.element, sound::speaker::kGain);
    // It would have been a bar, and is two for the point to be in it
    if (
      points.size() != 1 or points[0].tick != 2400 or std::abs(points[0].value + level) > 0.02F * level or
      curve_length(app) != 8 * sound::kTicksPerBeat)
    {
      report(app, Status::error("a click did not put a point there, on the grid and all the way down"));
    }
    toggle_song(app);
    static_cast<void>(smoke_listen(app));
    if (const float peak = smoke_listen(app); peak > 0.001F)
    {
      report(app, Status::error("with a curve that takes its level away, the song is as loud as %.3f", peak));
    }
    toggle_song(app);
    smoke_press(ImGuiKey_Z, true);
    break;
  }
  case 341:
    if (!smoke_level_curve(app).empty())
    {
      report(app, Status::error("Ctrl+Z did not take the point back"));
    }
    toggle_song(app);
    static_cast<void>(smoke_listen(app));
    if (const float peak = smoke_listen(app); peak < 0.01F)
    {
      report(app, Status::error("without the curve, the song is only as loud as %.3f", peak));
    }
    toggle_song(app);
    smoke_drag_on_curve(app, ImVec2{480.0F, 0.2F}, ImVec2{1450.0F, 0.8F}, ImGuiMouseButton_Left);
    break;
  case 344: {
    // Put there and dragged on in one go
    const auto points = smoke_level_curve(app);
    const sound::ParamDesc& desc = sound::describe(sound::ElementType::kSpeaker).params[sound::speaker::kGain];
    const float level = param_now(app, app.song.curve.element, sound::speaker::kGain);
    const float to = std::lerp(desc.min, desc.max, 0.8F) - level;
    if (points.size() != 1 or points[0].tick != 1440 or std::abs(points[0].value - to) > 0.03F * (desc.max - desc.min))
    {
      report(app, Status::error("the point was not dragged to the third beat's end, and to where the mouse was"));
    }
    smoke_drag_on_curve(app, ImVec2{0.0F, 0.1F}, ImVec2{0.0F, 0.1F}, ImGuiMouseButton_Left);
    break;
  }
  case 348: {
    if (smoke_level_curve(app).size() != 2 or smoke_level_curve(app)[0].tick != 0)
    {
      report(app, Status::error("a second point was not put before the first"));
    }
    // The first one is taken out again
    const sound::ParamDesc& desc = sound::describe(sound::ElementType::kSpeaker).params[sound::speaker::kGain];
    const float level = param_now(app, app.song.curve.element, sound::speaker::kGain);
    const float at = smoke_level_curve(app).empty()
      ? 0.0F
      : (level + smoke_level_curve(app)[0].value - desc.min) / (desc.max - desc.min);
    smoke_drag_on_curve(app, ImVec2{0.0F, at}, ImVec2{0.0F, at}, ImGuiMouseButton_Right);
    break;
  }
  case 349:
  case 350:
    break;
  case 351: {
    SongWindow& w = app.song;
    if (smoke_level_curve(app).size() != 1 or smoke_level_curve(app)[0].tick != 1440)
    {
      report(app, Status::error("a right click did not take out the one point that it was on"));
    }
    // Seen over what is longer, a curve of something that is not in view, and under the steps of the drums
    static_cast<void>(sound::set_wave(w.song, audio::usual_wave(w.song, w.curve.element, sound::speaker::kGain)));
    const audio::CurveRef ref{.scene = w.scene, .element = w.curve.element, .param = sound::speaker::kGain};
    std::size_t index = 0;
    report(app, audio::set_curve_length(w.song, ref, 8 * sound::kTicksPerBeat));
    report(app, audio::add_curve_point(w.song, ref, {.tick = 0, .value = -0.3F}, 1, index));
    report(app, audio::add_curve_point(w.song, ref, {.tick = 2880, .value = -0.4F}, 1, index));
    report(app, audio::add_curve_point(w.song, ref, {.tick = 2880, .value = 0.1F}, 1, index));
    song_changed(app, "Curve");
    toggle_song(app);
    if (const float peak = smoke_listen(app); peak < 0.005F)
    {
      report(app, Status::error("with a wave and a curve the song is only as loud as %.3f", peak));
    }
    toggle_song(app);
    break;
  }
  case 352:
  case 353:
    break;
  case 354:
    if (const std::size_t drums =
          audio::add_lane(app.song.song, sound::ElementType::kDrums, sound::ElementType::kOscillator);
        drums != sound::kNoElement)
    {
      song_changed(app, "Add lane");
      select_element(app, drums);
    }
    break;
  case 355:
  case 356:
    break;
  case 357: {
    // A character with something to say, made as their fields do it
    project::Project& pr = *app.project;
    level::GameObject keeper = level::make_game_object(level::GameObjectKind::kObject, "NonPlayer");
    keeper.name = "smoke_keeper";
    const std::size_t index = project::add_game_object(pr, keeper);
    level::DialogueList list{.count = 1};
    report(app, make_dialogue(app, "smoke-talk", list.entries[0].file));
    pr.game_objects[index].dialogues = project::intern_text(pr, level::pack_dialogues(list).view());
    app.project_modified = true;
    Path absolute;
    report(app, project::resolve(pr.root.view(), list.entries[0].file.view(), absolute));
    request_dialogue(app, absolute.view());
    if (Path again; make_dialogue(app, "smoke-talk", again).ok)
    {
      report(app, Status::error("a second dialogue was made over one of the same name"));
    }
    break;
  }
  case 358:
  case 359:
    break;
  case 360: {
    if (!app.dialogue.loaded or app.dialogue.dialogue.node_count != 2 or dialogue_files(app).size() != 1)
    {
      report(app, Status::error("the new dialogue is not open, or not among the project's"));
      break;
    }
    // A wire let go of over nothing asks for the step that it is to lead to
    const ImVec2 port = dialogue_port(app, app.dialogue.dialogue.start, 0);
    smoke_drag_on_canvas(port, ImVec2{port.x + 80.0F, port.y + 180.0F}, ImGuiMouseButton_Left);
    break;
  }
  case 361:
  case 362:
  case 363:
  case 364:
    break;
  case 365:
    if (!ImGui::IsPopupOpen(0U, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
    {
      report(app, Status::error("letting go of a wire over nothing did not ask for a step"));
      break;
    }
    // The second of them is a choice
    smoke_press(ImGuiKey_DownArrow, false);
    smoke_press(ImGuiKey_Enter, false);
    break;
  case 366:
  case 367:
  case 368:
  case 369:
  case 370:
  case 371:
    break;
  case 372: {
    const dialogue::Dialogue& d = app.dialogue.dialogue;
    if (d.node_count != 3 or d.nodes[2].type != dialogue::NodeType::kChoose or d.nodes[d.start].next.node() != 2)
    {
      report(app, Status::error("the step that was asked for is not there, or not where the wire leads"));
      break;
    }
    const ImVec2 from = dialogue_port(app, app.dialogue.dialogue.start, 0);
    const ImVec2 to = dialogue_entry(app, 2);
    const ImVec2 middle{(from.x + to.x) * 0.5F, (from.y + to.y) * 0.5F};
    smoke_drag_on_canvas(middle, middle, ImGuiMouseButton_Right);
    break;
  }
  case 373:
  case 374:
  case 375:
    break;
  case 376:
    if (app.dialogue.dialogue.nodes[app.dialogue.dialogue.start].next.node() != dialogue::kNone)
    {
      report(app, Status::error("a right click on a wire did not take it away"));
    }
    smoke_press(ImGuiKey_Z, true);
    break;
  case 377:
  case 378:
  case 379:
  case 380:
    break;
  case 381: {
    if (
      app.dialogue.dialogue.node_count != 3 or
      app.dialogue.dialogue.nodes[app.dialogue.dialogue.start].next.node() != 2)
    {
      report(app, Status::error("undo did not bring the wire back, and nothing else"));
      break;
    }
    const ImVec2 title = dialogue_entry(app, 2);
    smoke_drag_on_canvas(
      ImVec2{title.x + 60.0F, title.y}, ImVec2{title.x + 100.0F, title.y + 30.0F}, ImGuiMouseButton_Left);
    app.smoke_check.dialogue_x = app.dialogue.dialogue.nodes[2].x;
    break;
  }
  case 382:
  case 383:
  case 384:
  case 385:
    break;
  case 386: {
    DialogueWindow& w = app.dialogue;
    dialogue::Dialogue& d = w.dialogue;
    if (d.nodes[2].x != app.smoke_check.dialogue_x + 40.0F or w.node != 2)
    {
      report(app, Status::error("dragging a step did not take it along and select it"));
    }
    // One of each kind, for all of the fields and boxes to be drawn
    d.nodes[d.start].text = "A placeholder for what is said first, which is long enough to take up a few lines.";
    const std::size_t trust = dialogue::add_fact(d);
    report(app, dialogue::rename_fact(d, trust, "trust"));
    const std::size_t more = add_dialogue_node(app, dialogue::NodeType::kRemember, 660.0F, 120.0F);
    const std::size_t event = add_dialogue_node(app, dialogue::NodeType::kEvent, 660.0F, 240.0F);
    const std::size_t branch = add_dialogue_node(app, dialogue::NodeType::kBranch, 960.0F, 120.0F);
    d.nodes[branch].exits[0].condition = {.subject = dialogue::Subject::kFact, .value = 3};
    d.nodes[branch].exits[0].next = dialogue::Link{event};
    while (d.nodes[2].exit_count < 3)
    {
      static_cast<void>(dialogue::add_exit(d.nodes[2]));
    }
    d.nodes[2].exits[0].text = "First answer";
    d.nodes[2].exits[0].next = dialogue::Link{more};
    d.nodes[2].exits[1].text = "Second answer, only once";
    d.nodes[2].exits[1].once = true;
    d.nodes[2].exits[1].next = dialogue::Link{event};
    d.nodes[2].exits[2].text = "Third answer";
    d.nodes[2].exits[2].condition = {
      .subject = dialogue::Subject::kFact, .index = static_cast<std::uint16_t>(trust), .value = 2};
    // The player gives something, for which they are given something, or are asked again
    const std::size_t end = dialogue::find_node(d, "end");
    const std::size_t give = add_dialogue_node(app, dialogue::NodeType::kGive, 660.0F, 360.0F);
    const std::size_t gift = add_dialogue_node(app, dialogue::NodeType::kGive, 960.0F, 360.0F);
    d.nodes[2].exits[2].next = dialogue::Link{give};
    d.nodes[give].speaker = dialogue::Speaker::kPlayer;
    d.nodes[give].next = dialogue::Link{gift};
    d.nodes[give].otherwise = dialogue::Link{2};
    d.nodes[gift].item = "smoke_lamp_1";
    d.nodes[gift].next = d.nodes[gift].otherwise = dialogue::Link{end};
    d.nodes[more].next = d.nodes[event].next = dialogue::Link{branch};
    d.nodes[event].event = "smoke";
    d.nodes[branch].next = dialogue::Link{2};
    w.node = 2;
    dialogue_changed(app, "Smoke");
    if (!save_dialogue(app) or dialogue_modified(app))
    {
      report(app, Status::error("the dialogue was not saved"));
    }
    // By name, as they come in the order of those
    const Name choice = d.nodes[2].name;
    reread_dialogue(app);
    const std::size_t read = dialogue::find_node(d, choice.view());
    const std::size_t given = dialogue::find_node(d, "give_2");
    if (
      d.node_count != 8 or read == dialogue::kNone or d.nodes[read].exits[2].condition.value != 2 or
      given == dialogue::kNone or d.nodes[given].item.view() != "smoke_lamp_1")
    {
      report(app, Status::error("the dialogue was not read back as it was saved"));
    }
    // And it has changes as the editor is told to quit
    d.nodes[d.start].text = "Changed on the way out, in what is long enough to take up a few lines of its step.";
    w.node = (read == dialogue::kNone) ? d.start : read;
    dialogue_changed(app, "Smoke");
    // The lamp is an item of the project, and the one that is not is said
    const auto unknown_items = [&w] {
      return std::count_if(w.problems.begin(), w.problems.begin() + w.problem_count, [](const dialogue::Problem& p) {
        return p.text.view().ends_with("no such item");
      });
    };
    const auto before = unknown_items();
    if (given != dialogue::kNone)
    {
      d.nodes[given].item = "no_such_thing";
      dialogue_changed(app, "Smoke");
      const auto after = unknown_items();
      d.nodes[given].item = "smoke_lamp_1";
      dialogue_changed(app, "Smoke");
      if (before != 0 or after != 1)
      {
        report(app, Status::error("an item that is not in the project was not told from one that is"));
      }
    }
    break;
  }
  case 387:
    app.dialogue.node = dialogue::find_node(app.dialogue.dialogue, "give_2");
    break;
  case 388:
    break;
  case 389: {
    // What somebody does by themselves, made as their fields do it
    project::Project& pr = *app.project;
    const std::size_t index = project::find_game_object(pr, level::GameObjectKind::kObject, "smoke_keeper");
    Path relative;
    report(app, make_behavior(app, "smoke-guard", relative));
    pr.game_objects[index].behavior = project::intern_text(pr, relative.view());
    app.project_modified = true;
    Path absolute;
    report(app, project::resolve(pr.root.view(), relative.view(), absolute));
    request_behavior(app, absolute.view());
    if (Path again; make_behavior(app, "smoke-guard", again).ok)
    {
      report(app, Status::error("a second behavior was made over one of the same name"));
    }
    break;
  }
  case 390:
  case 391:
    break;
  case 392: {
    const BehaviorWindow& w = app.behavior;
    if (!w.loaded or w.behavior.node_count != 2 or behavior_files(app).size() != 1 or w.problem_count != 0)
    {
      report(app, Status::error("the new behavior is not open, or not among the project's"));
      break;
    }
    if (w.hints.events.count != 1 or w.hints.facts.count != 1 or w.hints.steps.count != 8)
    {
      report(app, Status::error("what the dialogue of whoever has the behavior knows is not offered"));
    }
    // A wire let go of over nothing asks for the step that it is to lead to
    const ImVec2 port = behavior_port(app, w.behavior.root);
    smoke_drag_on_canvas(port, ImVec2{port.x + 200.0F, port.y + 120.0F}, ImGuiMouseButton_Left);
    break;
  }
  case 393:
  case 394:
  case 395:
  case 396:
    break;
  case 397:
    if (!ImGui::IsPopupOpen(0U, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
    {
      report(app, Status::error("letting go of a wire over nothing did not ask for a step"));
      break;
    }
    // The second of them is the first that works
    smoke_press(ImGuiKey_DownArrow, false);
    smoke_press(ImGuiKey_Enter, false);
    break;
  case 398:
  case 399:
  case 400:
  case 401:
  case 402:
  case 403:
    break;
  case 404: {
    const behavior::Behavior& b = app.behavior.behavior;
    if (b.node_count != 3 or b.nodes[2].type != behavior::NodeType::kFirst or b.nodes[2].above() != b.root)
    {
      report(app, Status::error("the step that was asked for is not there, or not under the one the wire is from"));
      break;
    }
    // Where the wire goes across
    const ImVec2 from = behavior_port(app, b.root);
    const ImVec2 to = behavior_entry(app, 2);
    const ImVec2 middle{(from.x + to.x) * 0.5F, from.y + 18.0F * app.behavior.graph.zoom};
    smoke_drag_on_canvas(middle, middle, ImGuiMouseButton_Right);
    break;
  }
  case 405:
  case 406:
  case 407:
    break;
  case 408:
    if (app.behavior.behavior.nodes[2].above() != behavior::kNone)
    {
      report(app, Status::error("a right click on a wire of the tree did not take it away"));
    }
    smoke_press(ImGuiKey_Z, true);
    break;
  case 409:
  case 410:
  case 411:
  case 412:
    break;
  case 413: {
    behavior::Behavior& b = app.behavior.behavior;
    if (b.node_count != 3 or b.nodes[2].above() != b.root)
    {
      report(app, Status::error("undo did not bring the step back to where it was, and nothing else"));
      break;
    }
    // One under it, which comes along with it
    report(app, behavior::put_under(b, behavior::add_node(b, behavior::NodeType::kOn, 250.0F, 260.0F), 2));
    const ImVec2 title = behavior_entry(app, 2);
    const float z = app.behavior.graph.zoom;
    const ImVec2 held{title.x + 40.0F * z, title.y + 12.0F * z};
    smoke_drag_on_canvas(held, ImVec2{held.x - 400.0F * z, held.y + 30.0F * z}, ImGuiMouseButton_Left);
    app.smoke_check.behavior_x = b.nodes[2].x;
    app.smoke_check.behavior_under_x = b.nodes[3].x;
    break;
  }
  case 414:
  case 415:
  case 416:
  case 417:
    break;
  case 418: {
    BehaviorWindow& w = app.behavior;
    behavior::Behavior& b = w.behavior;
    const float moved = b.nodes[2].x - app.smoke_check.behavior_x;
    if (std::abs(moved + 400.0F) > 1.0F or b.nodes[3].x - app.smoke_check.behavior_under_x != moved or w.node != 2)
    {
      report(app, Status::error("dragging a step did not take it along with what is under it, and select it"));
    }
    const behavior::Children order = behavior::children_of(b, b.root);
    if (order.count != 2 or order.nodes[0] != 2)
    {
      report(app, Status::error("a step that was dragged to the left of another does not come before it"));
    }
    // It waits for what the dialogue tells of, and everything else there is is under some step, for all of the fields
    // and boxes to be drawn. The game plays this one in its tests.
    const std::size_t heard = behavior::add_fact(b);
    report(app, behavior::rename_fact(b, heard, "heard"));
    b.nodes[3].event = behavior::Event::kSignal;
    behavior::event_changed(b.nodes[3]);
    b.nodes[3].text = "smoke";
    const auto add = [&](behavior::NodeType type, std::size_t above) {
      const std::size_t under = behavior::children_of(b, above).count;
      const std::size_t added = add_behavior_node(app, type, 10000.0F + static_cast<float>(under), 0.0F);
      put_behavior_node(app, added, above);
      return added;
    };
    const std::size_t row = add(behavior::NodeType::kSequence, 3);
    add(behavior::NodeType::kRemember, row);
    const std::size_t call = add(behavior::NodeType::kSignal, row);
    b.nodes[call].text = "answer";
    const std::size_t trusted = add(behavior::NodeType::kIf, 2);
    b.nodes[trusted].check = behavior::Check::kDialogueFact;
    behavior::check_changed(b.nodes[trusted]);
    b.nodes[trusted].text = "trust";
    b.nodes[trusted].value = 2.0F;
    const std::size_t give = add(behavior::NodeType::kGive, trusted);
    b.nodes[give].text = "smoke_lamp_1";
    const std::size_t rested = add(behavior::NodeType::kCooldown, 2);
    const std::size_t once = add(behavior::NodeType::kOnce, rested);
    const std::size_t any = add(behavior::NodeType::kRandom, once);
    for (std::size_t t = static_cast<std::size_t>(behavior::NodeType::kTarget); t < behavior::kNodeTypeCount; ++t)
    {
      const auto type = static_cast<behavior::NodeType>(t);
      if (type != behavior::NodeType::kSwitch and type != behavior::NodeType::kSignal)
      {
        add(type, any);
      }
    }
    b.nodes[behavior::find_node(b, "give_2")].text = "smoke_lamp_1";
    behavior::arrange(b);
    behavior_changed(app, "Smoke");
    if (w.problem_count != 0)
    {
      report(app, Status::error("there is said to be something wrong: %s", w.problems[0].text.c_str()));
    }
    const std::size_t count = b.node_count;
    if (!save_behavior(app) or behavior_modified(app))
    {
      report(app, Status::error("the behavior was not saved"));
    }
    reread_behavior(app);
    const std::size_t read = behavior::find_node(b, "on");
    if (
      b.node_count != count or read == behavior::kNone or b.nodes[read].text != std::string_view{"smoke"} or
      behavior::children_of(b, behavior::find_node(b, "random")).count != 15)
    {
      report(app, Status::error("the behavior was not read back as it was saved"));
      break;
    }
    // What there is none of is said
    b.nodes[behavior::find_node(b, "give")].text = "no_such_thing";
    b.nodes[behavior::find_node(b, "if")].text = "no_such_fact";
    behavior_changed(app, "Smoke");
    if (w.problem_count != 2)
    {
      report(app, Status::error("names of nothing in the project, or in the dialogue, were not told from others"));
    }
    b.nodes[behavior::find_node(b, "give")].text = "smoke_lamp_1";
    b.nodes[behavior::find_node(b, "if")].text = "trust";
    // And it has changes as the editor is told to quit
    b.nodes[behavior::find_node(b, "wait")].seconds = 7.0F;
    behavior_changed(app, "Smoke");
    w.node = read;
    w.graph.show_all = true;
    break;
  }
  case 419:
  case 420:
    break;
  case 421:
    app.behavior.node = behavior::find_node(app.behavior.behavior, "if");
    break;
  case 422:
  case 424:
  case 426:
  case 428:
  case 430:
    break;
  case 423:
    // Picking from a soundfont that is not the project's, by the window's own controls. The project has none by now
    if (file::exists("smoke_font.sf2"))
    {
      file_action(app, FileAction::kPickFromFont, "smoke_font.sf2");
      if (!app.font_tool.loaded or app.font_tool.picked.size() != 4 or !app.project->soundfont.empty())
      {
        report(app, Status::error("a soundfont was not just opened to be picked from"));
      }
    }
    break;
  case 425:
    if (const ImGuiWindow* const win = ImGui::FindWindowByName("Soundfonts"); win != nullptr and app.font_tool.loaded)
    {
      ImGui::ActivateItemByID(ImHashStr("Tick all", 0, win->ID));
    }
    break;
  case 427:
    if (app.font_tool.loaded)
    {
      if (app.font_tool.count != 4 or app.font_tool.size == 0)
      {
        report(app, Status::error("ticking all came to %zu instruments, and not 4", app.font_tool.count));
      }
      smoke_font_row(1, "##picked");
    }
    break;
  case 429:
    if (app.font_tool.loaded)
    {
      if (app.font_tool.count != 3 or app.font_tool.picked[1] != 0)
      {
        report(app, Status::error("unticking one of four instruments left %zu", app.font_tool.count));
      }
      smoke_font_row(2, "P0:9##name");
    }
    break;
  case 431:
    if (FontTool& t = app.font_tool; t.loaded)
    {
      if (t.selected != 2 or smoke_listen(app) < 0.01F)
      {
        report(app, Status::error("an instrument was not heard when its name was clicked"));
      }
      t.use = false;
      file_action(app, FileAction::kExportSoundfont, "smoke_picked.sf2");
      // While it is written the window has to put up with it
      font_tool_window(app);
    }
    break;
  case 432:
    if (FontTool& t = app.font_tool; t.loaded)
    {
      const std::size_t wanted = t.size;
      std::size_t size = 0;
      if (!file::size("smoke_picked.sf2", size).ok or size != wanted or !app.project->soundfont.empty())
      {
        report(app, Status::error("the picked instruments are a file of %zu bytes, and not %zu", size, wanted));
      }
      open_font_tool(app, "smoke_picked.sf2", false);
      if (!t.loaded or t.font.presets.size() != 3)
      {
        report(app, Status::error("the soundfont of picked instruments does not have just those"));
      }
      t.open = false;
    }
    break;
  case 433: {
    // The speaker's level by a curve that is silent by night, and by another shape of it by day
    SongWindow& w = app.song;
    w.open = true;
    w.scene = 0;
    w.signals = sound::default_game_signals();
    const auto elements = w.song.all_elements();
    const auto speaker = static_cast<std::size_t>(
      std::ranges::find(elements, sound::ElementType::kSpeaker, &sound::Element::type) - elements.begin());
    const auto roll = static_cast<std::size_t>(
      std::ranges::find(elements, sound::ElementType::kPianoRoll, &sound::Element::type) - elements.begin());
    select_element(app, roll);
    select_element(app, speaker);
    show_curve(app, speaker, sound::speaker::kGain);
    static_cast<void>(sound::remove_wave(w.song, speaker, sound::speaker::kGain));
    static_cast<void>(sound::remove_modulation(w.song, speaker, sound::speaker::kGain));
    const sound::CurvePoint silent{.tick = 0, .value = -w.song.elements[speaker].params[sound::speaker::kGain]};
    report(
      app,
      audio::to_status(
        sound::set_curve(w.song, 0, speaker, sound::speaker::kGain, std::span{&silent, 1}, 4 * sound::kTicksPerBeat)));
    reshape_shown_curve(app, sound::GameSignal::kDaylight);
    w.roll.left = 0.0F;
    ImGui::SetWindowFocus("Songs");
    break;
  }
  case 434:
  case 435:
  case 437:
  case 438:
  case 439:
    break;
  case 436:
    smoke_drag_on_curve(app, ImVec2{0.0F, 0.0F}, ImVec2{0.0F, 0.8F}, ImGuiMouseButton_Left);
    break;
  case 440: {
    SongWindow& w = app.song;
    const auto night = smoke_level_curve(app);
    const sound::ParamCurve* const day =
      sound::find_curve(w.song, 0, w.curve.element, sound::speaker::kGain, /*second=*/true);
    if (
      !w.curve.second or day == nullptr or day->count != 1 or night.size() != 1 or
      sound::points_of(w.song, *day)[0].value <= night[0].value + 0.1F)
    {
      report(app, Status::error("the shape that a curve has by day was not the one that was drawn in"));
      break;
    }
    toggle_song(app);
    static_cast<void>(smoke_listen(app));
    if (const float peak = smoke_listen(app); peak < 0.01F)
    {
      report(app, Status::error("by day the song is only as loud as %.3f", peak));
    }
    w.signals[static_cast<std::size_t>(sound::GameSignal::kDaylight)] = 0.0F;
    audio::set_game(*app.sound.output, w.signals, w.follow_rules);
    for (int i = 0; i < 4; ++i)
    {
      // It takes a moment to get there
      static_cast<void>(smoke_listen(app));
    }
    if (const float peak = smoke_listen(app); peak > 0.002F)
    {
      report(app, Status::error("by night, when its curve has it silent, the song is as loud as %.3f", peak));
    }
    toggle_song(app);
    w.signals = sound::default_game_signals();
    // And from its file
    const sound::CurvePoint was = sound::points_of(w.song, *day)[0];
    if (!save_song(app))
    {
      report(app, Status::error("the song with a curve of two shapes was not saved"));
      break;
    }
    report(app, audio::load_song(w.path.c_str(), app.sound.beside, app.memory.frame));
    const sound::ParamCurve* const back =
      sound::find_curve(app.sound.beside, 0, w.curve.element, sound::speaker::kGain, /*second=*/true);
    if (
      back == nullptr or back->signal != sound::GameSignal::kDaylight or
      std::abs(sound::points_of(app.sound.beside, *back)[0].value - was.value) > 1e-4F)
    {
      report(app, Status::error("the second shape of a curve is not in the song's file"));
    }
    // Back to having a wave as well, which quitting saves
    report(
      app,
      audio::to_status(sound::set_wave(w.song, audio::usual_wave(w.song, w.curve.element, sound::speaker::kGain))));
    song_changed(app, "Add wave");
    break;
  }
  default:
    // Finish through "Save and quit": the editor exits once the save succeeds
    LVL_LOG_INFO() << "Smoke test complete";
    app.smoke = false;
    app.modified = true;
    // An edit only the project holds, made after its last save: quitting has to write that too
    // (up_down_test.sh looks for it in the file)
    if (const std::size_t lamp =
          project::find_game_object(*app.project, level::GameObjectKind::kObject, "smoke_lamp_1");
        lamp != level::kNoGameObject)
    {
      app.project->game_objects[lamp].label = "labelled on the way out";
      app.project_modified = true;
    }
    save_and_exit(app);
    break;
  }
}

/// The initial dock layout: viewport in the middle, panels around it
void dock_layout(ImGuiID dockspace)
{
  ImGui::DockBuilderRemoveNode(dockspace);
  ImGui::DockBuilderAddNode(dockspace, ImGuiDockNodeFlags_DockSpace);
  ImGui::DockBuilderSetNodeSize(dockspace, ImGui::GetMainViewport()->WorkSize);
  ImGuiID center = dockspace;
  ImGuiID left = ImGui::DockBuilderSplitNode(center, ImGuiDir_Left, 0.22F, nullptr, &center);
  ImGuiID right = ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, 0.28F, nullptr, &center);
  ImGuiID bottom = ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, 0.22F, nullptr, &center);
  ImGuiID left_bottom = ImGui::DockBuilderSplitNode(left, ImGuiDir_Down, 0.45F, nullptr, &left);
  ImGuiID right_bottom = ImGui::DockBuilderSplitNode(right, ImGuiDir_Down, 0.5F, nullptr, &right);
  ImGui::DockBuilderDockWindow("Viewport", center);
  ImGui::DockBuilderDockWindow("Layers", left);
  ImGui::DockBuilderDockWindow("Mini-preview", left_bottom);
  ImGui::DockBuilderDockWindow("Objects & paths", left_bottom);
  ImGui::DockBuilderDockWindow("Game objects", left_bottom);
  ImGui::DockBuilderDockWindow("Tilesets", right);
  ImGui::DockBuilderDockWindow("Tile groups", right_bottom);
  ImGui::DockBuilderDockWindow("Sprite sheets", right_bottom);
  ImGui::DockBuilderDockWindow("Object animations", right_bottom);
  ImGui::DockBuilderDockWindow("Tile metadata", right_bottom);
  ImGui::DockBuilderDockWindow("Catalogs & seasons", right_bottom);
  ImGui::DockBuilderDockWindow("Generate", right_bottom);
  ImGui::DockBuilderDockWindow("Style", right_bottom);
  ImGui::DockBuilderDockWindow("Log", bottom);
  ImGui::DockBuilderFinish(dockspace);
}

}  // namespace

JobMemory& job_memory(App& app) { return app.job_memory; }

void start_job(App& app)
{
  std::visit(
    overloaded{
      [](std::monostate&) {},
      [](auto& bg) { bg.start(); },
    },
    app.job);
}

std::string_view view_season(const App& app)
{
  return (app.view.season < app.project->seasons.size()) ? app.project->seasons[app.view.season].name.view()
                                                         : std::string_view{};
}

void report(App& app, const Status& status)
{
  if (!status.ok)
  {
    LVL_LOG_ERROR() << status.message;
    app.error = status.message;
    app.show_error = true;
  }
}

void shared_data_modified(App& app)
{
  app.modified = true;
  app.project_modified = app.project_modified or !app.project_path.empty();
}

void invalidate_view(App& app)
{
  app.overlays.all_dirty = true;
  app.minimap_dirty = true;
  app.squash.stale = true;
}

void invalidate_layer(App& app, std::size_t layer)
{
  if (layer < kMaxLayers)
  {
    app.overlays.dirty[layer] = true;
  }
  app.minimap_dirty = true;
  app.squash.stale = true;
}

void new_level(App& app, const level::Settings& settings)
{
  // The new level shares nothing with the old one, so its project starts empty too -- and it is not
  // the project on disk any more. Keeping its manifest named here is what had the next Ctrl+S write
  // this empty project over it, losing its tilesets, catalogs, rules and member index.
  project::reset(*app.project);
  app.project_path.clear();
  app.project_modified = false;
  release_sprite_atlases(app);
  app.sprite.sheet = 0;
  app.sprite.sequence = 0;
  app.animation.set = 0;
  forget_game_objects(app);
  level::create_default(*app.level, settings);
  app.undo.clear();
  app.path.clear();
  app.modified = false;
  app.squash.open = false;
  app.layer = 1;
  app.tileset = 0;
  app.entity = level::kNullEntity;
  app.view.fit = true;
  app.view.season = 0;
  AtlasImages none;
  apply_atlases(app, none, app.assets.current);
  update_title(app);
}

void reload_atlases(App& app)
{
  if (auto* job = prepare_job<ReloadAtlasesJob>(app); job != nullptr)
  {
    job->project = app.project;
    job->assets = &app.memory.assets[1 - app.assets.current];
    start_job(app);
  }
}

Status initialize(App& app, const MemoryConfig& config, const char* path)
{
  app.config = config;
  reserve_memory(app);
  json::install(app.memory.json);
  app.level = new (app.level_storage[0]) level::Level{app.memory.documents[0]};
  app.spare = new (app.level_storage[1]) level::Level{app.memory.documents[1]};
  app.project = new (app.project_storage[0]) project::Project{app.memory.projects[0]};
  app.spare_project = new (app.project_storage[1]) project::Project{app.memory.projects[1]};
  app.undo.initialize(app.memory.undo);
  create_sound(app);
  create_dialogues(app);
  create_behaviors(app);
  app.generators.heightmap.layer_count = 2;
  app.generators.heightmap.layers[1] = procgen::NoiseLayer{
    .kind = procgen::NoiseKind::kRidged,
    .blend = procgen::Blend::kAdd,
    .frequency = 0.04F,
    .amplitude = 0.35F,
    .octaves = 4};
  app.export_options.objects = false;
  // UI style: lvl's preset, overridden by the user's default profile if there is one
  style::apply(style::Preset::kLvl, app.style_reference);
  if (file::exists(style::default_path()))
  {
    if (const Status s = style::load_file(style::default_path(), app.style_reference); !s.ok)
    {
      LVL_LOG_WARN() << "Ignoring default style: " << s.message;
    }
    else
    {
      LVL_LOG_INFO() << "Loaded style '" << style::default_path() << "'";
    }
  }
  style::activate(app.style_reference);
  // Where the windows were docked and which were open, as the last session left them
  load_layout(app);
  new_level(app, level::Settings{});
  if constexpr (web::kAvailable)
  {
    app.dialog.directory.assign(web::kWorkDirectory);
  }
  if (path != nullptr and path[0] != '\0')
  {
    // One positional argument, three things it can be: a project folder, a project manifest, or a
    // level. A project is where its manifest is, so "is this a project?" is one existence check
    // either way, and opening one goes on to load its first member.
    Path manifest;
    if (
      project::is_project_root(std::string_view{path}) and
      project::join(std::string_view{path}, project::kManifestName, manifest).ok)
    {
      file_action(app, FileAction::kOpenProject, manifest.c_str());
    }
    else if (project::file_name(std::string_view{path}) == project::kManifestName)
    {
      file_action(app, FileAction::kOpenProject, path);
    }
    else
    {
      file_action(app, FileAction::kOpenLevel, path);
    }
  }
  else
  {
    // Nothing named on the command line, so ask what to work on (welcome_prompt)
    app.welcome = true;
  }
  return Status::okay();
}

void shutdown(App& app)
{
  // Finish (or cancel) any running job before tearing down memory it uses
  std::visit(
    overloaded{
      [](std::monostate&) {},
      [](auto& bg) {
        bg.progress().cancel();
        bg.join();
      },
    },
    app.job);
  app.job.emplace<std::monostate>();
  for (auto& t : app.assets.snow)
  {
    release(t);
  }
  for (auto& t : app.assets.textures)
  {
    release(t);
  }
  for (auto& t : app.overlays.textures)
  {
    release(t);
  }
  release(app.minimap_texture);
  destroy_sound(app);
  save_file_dialog_places(app);
  // Whatever moved in the last few seconds has not been written yet
  save_layout(app, true);
  app.level->~Level();
  app.spare->~Level();
  app.project->~Project();
  app.spare_project->~Project();
  json::uninstall();
  LVL_LOG_INFO() << app.memory.documents[0];
  LVL_LOG_INFO() << app.memory.jobs;
  memory::destroy(app.memory.root);
}

void frame(App& app)
{
  memory::clear(app.memory.frame);
  // The window's close button (and Alt+F4 etc.) go through the unsaved-changes check
  if (should_close())
  {
    cancel_close();
    request_exit(app);
  }
  // Any of them arms the browser's "leave site?" prompt, as any arms the editor's own
  web::set_unsaved_changes(app.modified or app.project_modified or documents_modified(app));
  if (app.documents_in_title != documents_modified(app))
  {
    app.documents_in_title = !app.documents_in_title;
    update_title(app);
  }
  update_sound(app);
  const ImGuiID dockspace = ImGui::DockSpaceOverViewport(0, nullptr, ImGuiDockNodeFlags_PassthruCentralNode);
  // A layout the last session left (load_layout) already has the dock tree, so it is built only
  // on a first run -- or when View > Reset layout asks for the first run's layout back
  static bool layout_done = false;
  if (!layout_done)
  {
    layout_done = true;
    if (ImGui::DockBuilderGetNode(dockspace) == nullptr or ImGui::DockBuilderGetNode(dockspace)->IsLeafNode())
    {
      dock_layout(dockspace);
    }
  }
  if (app.layout.reset)
  {
    app.layout.reset = false;
    reset_layout_windows(app);
    dock_layout(dockspace);
    LVL_LOG_INFO() << "Reset the UI layout";
  }
  main_menu(app);
  shortcuts(app);

  viewport_window(app);
  if (app.panels.layers)
  {
    layers_panel(app);
  }
  if (app.panels.tilesets)
  {
    tilesets_panel(app);
  }
  if (app.panels.tile_groups)
  {
    tile_groups_panel(app);
  }
  if (app.panels.tile_meta)
  {
    tile_meta_panel(app);
  }
  if (app.panels.catalogs)
  {
    catalogs_panel(app);
  }
  if (app.panels.project)
  {
    project_panel(app);
  }
  if (app.panels.generate)
  {
    generate_panel(app);
  }
  if (app.panels.adjacency)
  {
    adjacency_window(app);
  }
  split_window(app);
  sprite_window(app);
  sprite_mask_window(app);
  animation_window(app);
  boxes_window(app);
  game_objects_window(app);
  weather_window(app);
  songs_window(app);
  font_tool_window(app);
  dialogues_window(app);
  behaviors_window(app);
  version_window(app);
  if (kWfcUi and app.panels.neighbors)
  {
    neighbors_window(app);
  }
  if (app.panels.objects)
  {
    objects_panel(app);
  }
  object_properties_window(app);
  if (app.panels.minimap)
  {
    minimap_panel(app);
  }
  if (app.panels.log)
  {
    log_panel(app);
  }
  if (app.panels.style)
  {
    style_panel(app);
  }
  if (app.panels.demo)
  {
    ImGui::ShowDemoWindow(&app.panels.demo);
  }
  file_dialog(app);
  welcome_prompt(app);
  exit_prompt(app);
  song_prompt(app);
  dialogue_prompt(app);
  behavior_prompt(app);
  import_prompt(app);
  adopt_sprite_mask(app);
  process_deletes(app);
  job_progress(app);
  error_popup(app);
  web::poll(app);
  if (app.smoke)
  {
    smoke(app);
  }
  save_layout(app);
  ++app.frame_count;
  if (app.max_frames > 0 and app.frame_count >= app.max_frames)
  {
    request_exit(app, true);
  }
}

void copy_asset_into_project(App& app, FileAction action, std::string_view path)
{
  // request_import does the asking; this exists so the Project panel can reach it, since the panel
  // is a different translation unit and the prompt's own helpers are file-local
  const Path source{path};
  request_import(app, action, source.c_str());
}

void request_switch(App& app, std::size_t index)
{
  if (!app.modified)
  {
    switch_to_level(app, index);
    return;
  }
  // The same prompt quitting uses: the open document is about to be replaced either way
  app.switch_to = index;
  app.confirm_exit = true;
}

void request_new_level(App& app, const level::Settings& settings)
{
  if (!app.modified)
  {
    create_new_level(app, settings);
    return;
  }
  // The same prompt switching uses: the open document is about to be replaced
  app.new_settings = settings;
  app.new_after_save = true;
  app.confirm_exit = true;
}

void request_exit(App& app, bool force)
{
  if (force or (!app.modified and !app.project_modified and !documents_modified(app)))
  {
    app.exit = true;
    return;
  }
  app.confirm_exit = true;
}

void save_and_switch(App& app)
{
  app.confirm_exit = false;
  app.switch_after_save = true;
  if (app.path.empty())
  {
    // Switches when the dialog's save succeeds; cancelling the dialog cancels switching
    open_file_dialog(app, FileAction::kSaveLevel);
  }
  else
  {
    file_action(app, FileAction::kSaveLevel, app.path.c_str());
  }
}

void save_and_exit(App& app)
{
  app.confirm_exit = false;
  if (song_modified(app))
  {
    // Goes on once a place for it has been chosen; cancelling the dialog cancels quitting
    app.exit_after_song = !song_has_place(app);
    if (!save_song(app))
    {
      return;
    }
  }
  if (dialogue_modified(app) and !save_dialogue(app))
  {
    return;
  }
  if (behavior_modified(app) and !save_behavior(app))
  {
    return;
  }
  if (!app.modified and !app.project_modified)
  {
    app.exit = true;
    return;
  }
  app.exit_after_save = true;
  if (app.path.empty())
  {
    // Exits when the dialog's save succeeds; cancelling the dialog cancels quitting
    open_file_dialog(app, FileAction::kSaveLevel);
  }
  else
  {
    file_action(app, FileAction::kSaveLevel, app.path.c_str());
  }
}

bool color_edit(const char* label, image::Rgba& color)
{
  float c[4] = {color.r / 255.0F, color.g / 255.0F, color.b / 255.0F, color.a / 255.0F};
  if (ImGui::ColorEdit4(label, c, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_AlphaBar))
  {
    color = image::Rgba{
      static_cast<std::uint8_t>(c[0] * 255.0F + 0.5F),
      static_cast<std::uint8_t>(c[1] * 255.0F + 0.5F),
      static_cast<std::uint8_t>(c[2] * 255.0F + 0.5F),
      static_cast<std::uint8_t>(c[3] * 255.0F + 0.5F)};
    return true;
  }
  return false;
}

namespace
{

/// The "?" itself, and the pop-up it opens; the caller has pushed an id and placed the cursor
bool info_popup(const char* text, const ImVec4& background)
{
  ImGui::PushStyleColor(ImGuiCol_Button, background);
  ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
  if (ImGui::SmallButton("?"))
  {
    ImGui::OpenPopup("##info");
  }
  ImGui::PopStyleColor(2);
  const bool open = ImGui::BeginPopup("##info");
  if (open)
  {
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 32.0F);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    ImGui::EndPopup();
  }
  return open;
}

}  // namespace

bool info_button(const char* id, const char* text)
{
  ImGui::PushID(id);
  const bool open = info_popup(text, ImVec4{0, 0, 0, 0});
  ImGui::PopID();
  return open;
}

bool info_header(const char* label, const char* text)
{
  // The button sits over the right end of the separator's line, on a background of the window's
  // own colour so the line does not run through it
  const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
  ImGui::SeparatorText(label);
  const ImGuiStyle& style = ImGui::GetStyle();
  const float width = ImGui::CalcTextSize("?").x + style.FramePadding.x * 2.0F;
  ImGui::SameLine(right - width);
  ImGui::SetCursorPosY(ImGui::GetCursorPosY() + style.SeparatorTextPadding.y);
  // A label whose text changes (a count) names a stable id after "###", as ImGui's own ids do
  const char* const stable = std::strstr(label, "###");
  ImGui::PushID((stable == nullptr) ? label : stable);
  const bool open = info_popup(text, ImGui::GetStyleColorVec4(ImGuiCol_WindowBg));
  ImGui::PopID();
  return open;
}

// -------------------------------------------------------------------------------------------------
// Files
// -------------------------------------------------------------------------------------------------

void file_action(App& app, FileAction action, const char* path)
{
  // Whatever is about to be written is to have what is on the screen in it
  commit_text_edit(app);
  // Small files are handled synchronously; level load/save and exports run as jobs
  JobMemory& jm = job_memory(app);
  // True if it worked, for the callers that go on to start a job only then. A bool rather than the
  // Status, which is [[nodiscard]]: most callers have nothing to do with the outcome but report it.
  const auto small_io = [&](auto&& fn) {
    if (!std::holds_alternative<std::monostate>(app.job))
    {
      report(app, Status::error("another operation is still running"));
      return false;
    }
    partition(app.memory.jobs, jm);
    auto ctx = jm.context(nullptr);
    const Status s = fn(ctx);
    report(app, s);
    memory::clear(app.memory.jobs);
    return s.ok;
  };
  /**
   * @brief Reads a project manifest and makes it the open project
   *
   * Both "Open project" and opening a level that was found inside a project folder need this, and
   * they must not drift apart: in each case the manifest is the authority for the tilesets,
   * catalogs and rules the level about to be loaded names. What each does afterwards differs, so
   * the level load itself stays with the caller.
   */
  const auto read_manifest = [&](const char* manifest) {
    return small_io([&](level::IoContext& ctx) {
      // Into the spare, so a manifest that will not load leaves the open project alone
      Status s = project::load_project(manifest, *app.spare_project, ctx);
      if (!s.ok)
      {
        project::reset(*app.spare_project);
        return s;
      }
      std::swap(app.project, app.spare_project);
      project::reset(*app.spare_project);
      app.project_path.assign(manifest);
      app.project_modified = false;
      app.tileset = 0;
      release_sprite_atlases(app);
      app.sprite.sheet = 0;
      app.sprite.sequence = 0;
      app.animation.set = 0;
      forget_game_objects(app);
      remember_recent_file(app, app.project_path.view());
      invalidate_view(app);
      return s;
    });
  };
  switch (action)
  {
  case FileAction::kNone:
    break;
  case FileAction::kNewProject:
    // Synchronous: a manifest and the files it names are kilobytes, never on a hot path. What needs
    // a job is loading a level, and nothing is loaded here -- a new project has no members.
    small_io([&](level::IoContext& ctx) -> Status {
      const std::string_view folder = project::parent_path(std::string_view{path});
      const Path root{folder.empty() ? std::string_view{"."} : folder};
      LVL_RETURN_IF_ERROR(project::ensure_tree(root.view()));
      // The project the open level already draws on gets a home on disk; it is deliberately not
      // replaced by an empty one (which is what project::create_project does, for a caller that
      // wants that). Making a project out of the level you have open must not throw away its
      // tilesets, its catalogs or its rules: the level's cells name them.
      if (app.project->name.empty() or app.project->name == std::string_view{"untitled"})
      {
        app.project->name.assign(project::file_name(root.view()));
      }
      const Status s = project::save_project(path, *app.project, ctx);
      if (s.ok)
      {
        app.project_path.assign(path);
        app.project_modified = false;
        // A project is what you reopen, so it goes in the recent list beside the levels
        remember_recent_file(app, app.project_path.view());
        // The open level is not a member of it until it is saved into the tree
        app.modified = true;
      }
      return s;
    });
    break;
  case FileAction::kOpenProject:
    if (read_manifest(path))
    {
      // The project's own first member replaces whatever level is open, and brings the new
      // tilesets' atlases in with it -- one job, since only one runs at a time. A project with no
      // members leaves the open level where it is, and then the atlases need a job of their own.
      if (app.project->levels.empty())
      {
        reload_atlases(app);
      }
      else
      {
        // A reopen comes back to the level that was open, if the project still has it
        const std::size_t first = project::find_level(*app.project, app.reopen_level.view());
        switch_to_level(app, (first == project::kNoLevel) ? 0 : first, true);
      }
      app.reopen_level.clear();
    }
    break;
  case FileAction::kSaveProjectAs:
    small_io([&](level::IoContext& ctx) {
      Status s = project::save_project(path, *app.project, ctx);
      if (s.ok)
      {
        app.project_path.assign(path);
        app.project_modified = false;
        // What the Version control window lists as changed has just changed
        app.version.stale = true;
      }
      return s;
    });
    break;
  case FileAction::kAddLevel:
    small_io([&](level::IoContext& ctx) {
      // Read its name and objects without disturbing the open level, then record it as a member.
      // Its file stays where it is: copying levels into the tree is phase 5's business.
      level::reset(*app.spare);
      project::reset(*app.spare_project);
      Status s = level::load_level(path, *app.spare_project, *app.spare, ctx);
      if (!s.ok)
      {
        return s;
      }
      s = add_member(app, app.spare->settings.name.view(), path, *app.spare);
      level::reset(*app.spare);
      project::reset(*app.spare_project);
      return s;
    });
    break;
  case FileAction::kOpenLevel: {
    // A level inside a project folder is a member of it, and a member's file carries none of the
    // shared sections -- no tilesets, no catalogs, no rules, since the manifest is the authority
    // for those. So opening one means opening the project it is in first; reading it into a spare
    // project of its own, as this once did for every level, gives a level whose tilesets are gone.
    Path manifest;
    const bool member = enclosing_project(std::string_view{path}, manifest);
    // Whether the manifest has just been read in, and so whether the tilesets are new objects
    // whose atlases have to be decoded
    bool fresh_project = false;
    if (member and manifest != app.project_path)
    {
      if (!read_manifest(manifest.c_str()))
      {
        break;
      }
      fresh_project = true;
    }
    if (auto* job = prepare_job<LoadLevelJob>(app); job != nullptr)
    {
      // In the tree: read into the open project, which now holds the manifest's shared data. Not in
      // one: the file stands alone and carries its own, so it brings a project with it.
      job->project = member ? app.project : app.spare_project;
      job->keep_project = member;
      // Already the open project, so its atlases are decoded and the tilesets are the same objects.
      // The run decodes anyway if the file turns out to carry its own tilesets.
      job->decode_atlases = !member or fresh_project;
      job->level = app.spare;
      job->assets = &app.memory.assets[1 - app.assets.current];
      job->path.assign(path);
      start_job(app);
    }
    break;
  }
  case FileAction::kSaveLevel:
    if (auto* job = prepare_job<SaveLevelJob>(app); job != nullptr)
    {
      job->project = app.project;
      job->level = app.level;
      job->path.assign(path);
      // A level inside a project is a member of it; one with no project folder stands alone
      job->scope = app.project_path.empty() ? level::LevelScope::kStandalone : level::LevelScope::kProject;
      // A browser hands it over as one download, so there it has to be all there is to the level
      job->cells = web::kAvailable ? level::CellStorage::kInline : level::CellStorage::kDefault;
      start_job(app);
    }
    break;
  case FileAction::kLoadTileSet:
    if (small_io([&](level::IoContext& ctx) {
          level::TileSetId id = level::kNoTileSet;
          Status s = level::load_tileset(path, *app.project, ctx, id);
          if (s.ok)
          {
            app.tileset = id;
            // A tileset belongs to the project, so importing one is a change to the project. The
            // level is modified too: its cells can now name the tiles that just arrived.
            app.modified = true;
            app.project_modified = true;
          }
          return s;
        }))
    {
      // The file said which image it wants; find it rather than leaving the atlas to be imported
      // by hand
      adopt_tileset_atlas(app, path);
    }
    if (app.pending_import.action == FileAction::kNone)
    {
      // Nothing to ask about, so the stored path is the one to decode. With a prompt up there is no
      // point decoding a path that is about to be replaced -- it would only warn about a file that
      // was never going to be the atlas -- and answering it reloads through apply_import.
      reload_atlases(app);
    }
    break;
  case FileAction::kSaveTileSet:
    small_io([&](level::IoContext& ctx) {
      Status s = level::save_tileset(path, *app.project, static_cast<level::TileSetId>(app.tileset), ctx);
      if (s.ok)
      {
        web::offer_download(path);
      }
      return s;
    });
    break;
  case FileAction::kLoadWfc:
    small_io([&](level::IoContext& ctx) {
      shared_data_modified(app);
      // The file names the set it holds, so it may be a new one; the open level switches to it,
      // since importing rules is how you say what this level should tile with
      std::size_t index = project::kNoRules;
      const Status s = level::load_wfc_rules(path, *app.project, ctx, index);
      if (s.ok)
      {
        app.level->rules = app.project->rules[index].wfc.name;
      }
      return s;
    });
    break;
  case FileAction::kSaveWfc:
    small_io([&](level::IoContext& ctx) {
      Status s = level::save_wfc_rules(path, *app.project, project::rules_of(*app.project, *app.level), ctx);
      if (s.ok)
      {
        web::offer_download(path);
      }
      return s;
    });
    break;
  case FileAction::kLoadScatter:
    small_io([&](level::IoContext& ctx) {
      // The file names the profile it holds, so it may be a new one or may replace the project's of
      // that name; either way the Scatter tab switches to it, since importing one is how you say
      // which profile you mean to use
      std::size_t index = project::kNoScatterProfile;
      const Status s = level::load_scatter(path, *app.project, ctx, index);
      if (s.ok)
      {
        app.generators.scatter_profile = index;
        app.project_modified = true;
      }
      return s;
    });
    break;
  case FileAction::kSaveScatter:
    small_io([&](level::IoContext& ctx) {
      if (app.generators.scatter_profile >= app.project->scatter.size())
      {
        return Status::error("no scatter profile to export");
      }
      Status s = level::save_scatter(path, *app.project, app.generators.scatter_profile, ctx);
      if (s.ok)
      {
        web::offer_download(path);
      }
      return s;
    });
    break;
  case FileAction::kLoadSpriteSheet:
    small_io([&](level::IoContext& ctx) {
      // The sheet is named after its file, so reading one twice replaces it; either way the window
      // switches to it, since importing one is how you say which sheet you mean to work on
      std::size_t index = project::kNoSpriteSheet;
      const Status s = level::load_sprite_sheet(path, *app.project, ctx, index);
      if (s.ok)
      {
        app.sprite.sheet = index;
        app.sprite.sequence = 0;
        // The sheet's atlas path is stored relative to the project it was written in; bring the
        // image in as a tileset import does, so an import does not leave half the job undone
        release_sprite_atlases(app);
        adopt_sprite_atlas(app, path);
        app.project_modified = true;
      }
      return s;
    });
    break;
  case FileAction::kSaveSpriteSheet:
    small_io([&](level::IoContext& ctx) {
      if (app.sprite.sheet >= app.project->sprites.size())
      {
        return Status::error("no sprite sheet to export");
      }
      Status s = level::save_sprite_sheet(path, *app.project, app.sprite.sheet, ctx);
      if (s.ok)
      {
        web::offer_download(path);
      }
      return s;
    });
    break;
  case FileAction::kLoadAnimation:
    small_io([&](level::IoContext& ctx) {
      std::size_t index = project::kNoAnimationSet;
      const Status s = level::load_animation_set(path, *app.project, ctx, index);
      if (s.ok)
      {
        app.animation.set = index;
        app.animation.action = 0;
        app.animation.direction = 0;
        // Objects that named the file it came from can now be drawn with it
        project::adopt_animations(*app.project);
        app.project_modified = true;
      }
      return s;
    });
    break;
  case FileAction::kLoadObjects:
    small_io([&](level::IoContext& ctx) {
      project::GameObjectImport imported;
      const Status s = level::load_game_objects(path, *app.project, ctx, imported);
      if (s.ok)
      {
        LVL_LOG_INFO() << "Imported " << imported.added << " object(s), and replaced " << imported.replaced;
        app.game_object.open = true;
        app.project_modified = true;
      }
      return s;
    });
    break;
  case FileAction::kSaveObjects:
    small_io([&](level::IoContext& ctx) {
      Status s = level::save_game_objects(path, *app.project, ctx);
      if (s.ok)
      {
        web::offer_download(path);
      }
      return s;
    });
    break;
  case FileAction::kSaveAnimation:
    small_io([&](level::IoContext& ctx) {
      if (app.animation.set >= app.project->animations.size())
      {
        return Status::error("no animation set to export");
      }
      Status s = level::save_animation_set(path, *app.project, app.animation.set, ctx);
      if (s.ok)
      {
        web::offer_download(path);
      }
      return s;
    });
    break;
  case FileAction::kSpriteAtlas:
    request_import(app, FileAction::kSpriteAtlas, path);
    break;
  case FileAction::kSpriteSnowMask:
    request_import(app, FileAction::kSpriteSnowMask, path);
    break;
  case FileAction::kLoadPaths:
    small_io([&](level::IoContext& ctx) {
      app.entity = level::kNullEntity;
      app.edge_start = level::kNullEntity;
      app.route_from = level::kNullEntity;
      app.modified = true;
      return level::load_paths(path, *app.level, ctx);
    });
    break;
  case FileAction::kSavePaths:
    small_io([&](level::IoContext& ctx) {
      Status s = level::save_paths(path, *app.level, ctx);
      if (s.ok)
      {
        web::offer_download(path);
      }
      return s;
    });
    break;
  case FileAction::kAtlasImage:
  case FileAction::kSeedImage:
  case FileAction::kRegionTrack:
  case FileAction::kMaterialSound:
  case FileAction::kWeatherSound:
  case FileAction::kSoundfont:
    // Everything a project needs should live inside its folder, so a file from outside asks first
    // (see import_prompt). One already inside, or with no project to be inside of, is taken as is.
    request_import(app, action, path);
    break;
  case FileAction::kOpenSong:
    request_song(app, SongRequest::kOpen, std::string_view{path});
    break;
  case FileAction::kImportMidi:
    request_song(app, SongRequest::kImportMidi, std::string_view{path});
    break;
  case FileAction::kSaveSong:
    if (save_song_as(app, std::string_view{path}))
    {
      song_saved(app);
      if (std::exchange(app.exit_after_song, false))
      {
        save_and_exit(app);
      }
    }
    app.exit_after_song = false;
    break;
  case FileAction::kPickFromFont:
    open_font_tool(app, path, false);
    break;
  case FileAction::kExportSoundfont:
    export_soundfont(app, path);
    break;
  case FileAction::kExportPng:
  case FileAction::kExportMinimap:
  case FileAction::kExportLayerImage:
    if (auto* job = prepare_job<ExportJob>(app); job != nullptr)
    {
      job->project = app.project;
      job->level = app.level;
      job->atlases = app.assets.atlases(app.project->tilesets.size());
      job->options = app.export_options;
      job->options.season = view_season(app);
      job->options.tint = app.view.tint;
      job->minimap = (action == FileAction::kExportMinimap);
      if (action == FileAction::kExportLayerImage)
      {
        job->layer = app.layer;
      }
      job->max_size = app.minimap_size;
      job->path.assign(path);
      start_job(app);
    }
    break;
  case FileAction::kSaveStyle:
    if (const Status s = style::save_file(path, style::current()); s.ok)
    {
      app.style_reference = style::current();
      LVL_LOG_INFO() << "Saved style '" << path << "'";
      web::offer_download(path);
    }
    else
    {
      report(app, s);
    }
    break;
  case FileAction::kLoadStyle:
    if (style::Profile profile = style::current(); true)
    {
      if (const Status s = style::load_file(path, profile); s.ok)
      {
        style::activate(profile);
        app.style_reference = profile;
        LVL_LOG_INFO() << "Loaded style '" << path << "'";
      }
      else
      {
        report(app, s);
      }
    }
    break;
  }
  update_title(app);
}


// -------------------------------------------------------------------------------------------------
// Demo level
// -------------------------------------------------------------------------------------------------

void demo_level(App& app)
{
  using namespace level;
  // --demo says what to work on, which is what the start-up prompt would otherwise be asking
  app.welcome = false;
  // A code-generated atlas: 8 columns x 3 rows of 16x16 tiles
  //   row 0: deep water, shallow water, sand, grass, meadow, forest, rock, snow
  //   row 1: the same in winter (ice, frozen shore, snowy sand/grass/meadow/forest/rock, snow)
  //   row 2: road, wall, door, bridge
  constexpr int kTile = 16;
  struct Base
  {
    image::Rgba color;
    int pattern;
  };
  static constexpr Base kSummer[8] = {
    {{30, 60, 140, 255}, 1},
    {{60, 120, 200, 255}, 1},
    {{220, 205, 150, 255}, 2},
    {{90, 160, 70, 255}, 2},
    {{110, 175, 80, 255}, 3},
    {{40, 105, 45, 255}, 4},
    {{125, 118, 110, 255}, 5},
    {{240, 240, 245, 255}, 2},
  };
  static constexpr Base kWinter[8] = {
    {{170, 200, 230, 255}, 5},
    {{190, 215, 235, 255}, 5},
    {{230, 228, 220, 255}, 2},
    {{225, 232, 238, 255}, 2},
    {{220, 230, 236, 255}, 3},
    {{150, 175, 165, 255}, 4},
    {{180, 182, 188, 255}, 5},
    {{250, 250, 255, 255}, 2},
  };
  static constexpr Base kExtra[4] = {
    {{150, 120, 85, 255}, 2},
    {{90, 85, 80, 255}, 6},
    {{120, 75, 40, 255}, 7},
    {{140, 100, 60, 255}, 6},
  };
  memory::Arena& scratch = app.memory.frame;
  memory::Scope scope{scratch};
  image::Image atlas = image::create(scratch, 8 * kTile, 3 * kTile, image::Rgba{0, 0, 0, 0});
  const auto paint = [&](int col, int row, const Base& b) {
    for (int y = 0; y < kTile; ++y)
    {
      for (int x = 0; x < kTile; ++x)
      {
        const auto h = random::hash(static_cast<std::uint64_t>(col * 31 + row * 7 + b.pattern), x, y);
        const int n = static_cast<int>(h % 21) - 10;
        int k = n;
        switch (b.pattern)
        {
        case 1:  // waves
          k += ((x + 2 * (y % 8)) % 16 < 2) ? 25 : 0;
          break;
        case 3:  // flowers
          k += (h % 23 == 0) ? 90 : 0;
          break;
        case 4:  // canopy
          k +=
            static_cast<int>(18.0F * std::sin(static_cast<float>(x) * 0.8F) * std::cos(static_cast<float>(y) * 0.7F));
          break;
        case 5:  // cracks
          k += ((x == y) or (x + y == 15)) ? -30 : 0;
          break;
        case 6:  // bricks
          k += ((y % 4 == 0) or ((x + ((y / 4) % 2) * 4) % 8 == 0)) ? -40 : 0;
          break;
        case 7:  // planks
          k += (x % 5 == 0) ? -35 : 0;
          break;
        default:
          break;
        }
        const auto c = [k](std::uint8_t v) {
          return static_cast<std::uint8_t>(std::clamp(static_cast<int>(v) + k, 0, 255));
        };
        atlas.at(col * kTile + x, row * kTile + y) = image::Rgba{c(b.color.r), c(b.color.g), c(b.color.b), 255};
      }
    }
  };
  for (int i = 0; i < 8; ++i)
  {
    paint(i, 0, kSummer[i]);
    paint(i, 1, kWinter[i]);
  }
  for (int i = 0; i < 4; ++i)
  {
    paint(i, 2, kExtra[i]);
  }
  const char* atlas_path = "lvl_demo_atlas.png";
  memory::Arena encode;
  memory::push(scratch, encode, "encode");
  const Status saved = image::save_png(atlas_path, atlas, encode);
  memory::pop(scratch, encode);
  if (!saved.ok)
  {
    report(app, saved);
    return;
  }

  new_level(app, Settings{.name = "demo", .extents = {96, 64}, .cell_width = kTile, .cell_height = kTile, .seed = 7});
  Level& lv = *app.level;
  project::Project& pr = *app.project;
  pr.seasons[0] = Season{.name = "summer", .duration_days = 90, .temperature = 22.0F, .precipitation = 1.5F};
  pr.seasons.push_back(Season{
    .name = "autumn", .duration_days = 60, .temperature = 10.0F, .precipitation = 4.0F, .tint = {255, 225, 190, 255}});
  pr.seasons.push_back(Season{
    .name = "winter",
    .duration_days = 90,
    .temperature = -6.0F,
    .precipitation = 2.5F,
    .humidity = 0.7F,
    .tint = {215, 230, 255, 255}});
  const char* semantic_names[] = {
    "water", "sand", "grass", "forest", "rock", "snow", "road", "river", "lake", "tunnel"};
  const image::Rgba semantic_colors[] = {
    {40, 90, 200, 255},
    {220, 200, 140, 255},
    {90, 170, 70, 255},
    {30, 100, 40, 255},
    {130, 120, 110, 255},
    {245, 245, 250, 255},
    {160, 120, 80, 255},
    {60, 140, 255, 255},
    {20, 70, 180, 255},
    {120, 60, 160, 255}};
  for (std::size_t i = 0; i < std::size(semantic_names); ++i)
  {
    pr.semantics[project::intern_semantic(pr, semantic_names[i])].color = semantic_colors[i];
  }
  const char* material_names[] = {"water", "sand", "grass", "dirt", "stone", "snow", "ice", "wood"};
  for (const char* m : material_names)
  {
    pr.materials[project::intern_material(pr, m)].color = render::id_color(project::intern_material(pr, m) * 7U);
  }
  pr.materials[project::intern_material(pr, "ice")].friction = 0.15F;
  pr.materials[project::intern_material(pr, "snow")].speed = 0.7F;

  const TileSetId ts_id = project::add_tileset(pr, "demo");
  TileSet& ts = pr.tilesets[ts_id];
  ts.image = atlas_path;
  ts.slice = SliceParams{.tile_width = kTile, .tile_height = kTile};
  ts.image_width = atlas.width;
  ts.image_height = atlas.height;
  reslice(ts);
  const char* tile_names[] = {"deep_water", "shallow_water", "sand", "grass", "meadow", "forest", "rock", "snow"};
  const char* tile_semantics[] = {"water", "water", "sand", "grass", "grass", "forest", "rock", "snow"};
  const char* tile_materials[] = {"water", "water", "sand", "grass", "grass", "dirt", "stone", "snow"};
  for (TileIndex t = 0; t < 8; ++t)
  {
    ts.tiles[t].name.assign(tile_names[t]);
    ts.tiles[t].semantic = project::intern_semantic(pr, tile_semantics[t]);
    ts.tiles[t].material = project::intern_material(pr, tile_materials[t]);
    ts.tiles[8 + t].name.assign(format<64>("%s_winter", tile_names[t]));
    ts.tiles[8 + t].semantic = ts.tiles[t].semantic;
    ts.tiles[8 + t].material = project::intern_material(pr, t < 2 ? "ice" : "snow");
    set_seasonal_variant(
      ts,
      SeasonalVariant{
        .tile = t,
        .season = "winter",
        .alternate = static_cast<TileIndex>(8 + t),
        .material = ts.tiles[8 + t].material});
  }
  ts.tiles[0].collision = collision::kSolid;
  ts.tiles[6].collision = collision::kSolid;
  ts.tiles[16].name.assign("road");
  ts.tiles[16].semantic = project::intern_semantic(pr, "road");
  ts.tiles[16].material = project::intern_material(pr, "dirt");
  ts.tiles[17].name.assign("wall");
  ts.tiles[17].collision = collision::kSolid | collision::kSightBlocker;
  ts.tiles[17].material = project::intern_material(pr, "stone");
  ts.tiles[18].name.assign("door");
  ts.tiles[18].collision = collision::kTrigger;
  ts.tiles[19].name.assign("bridge");
  ts.tiles[19].material = project::intern_material(pr, "wood");
  ts.properties.push_back(TileProperty{.tile = 18, .key = "sound", .value = "door_open"});
  for (TileIndex t = 20; t < ts.tiles.size(); ++t)
  {
    ts.tiles[t].hidden = true;
  }

  // WFC rules: elevation bands; neighbors only one band apart (meadow/grass/forest interchangeable)
  WfcRules& rules = rule_set(app).wfc;
  rules.name.assign("demo terrain");
  const float bands[8][2] = {
    {0.0F, 0.32F},
    {0.26F, 0.4F},
    {0.34F, 0.46F},
    {0.4F, 0.72F},
    {0.4F, 0.66F},
    {0.5F, 0.8F},
    {0.7F, 0.94F},
    {0.86F, 1.0F}};
  const float weights[8] = {4, 2, 2, 6, 2, 4, 3, 2};
  const int order[8] = {0, 1, 2, 3, 3, 3, 4, 5};
  for (TileIndex t = 0; t < 8; ++t)
  {
    const WfcTileId id = add_tile(rules, TileRef{ts_id, t});
    rules.tiles[id].weight = weights[t];
    rules.tiles[id].height_min = bands[t][0];
    rules.tiles[id].height_max = bands[t][1];
  }
  for (WfcTileId a = 0; a < 8; ++a)
  {
    for (WfcTileId b = 0; b < 8; ++b)
    {
      if (std::abs(order[a] - order[b]) <= 1)
      {
        for (const Direction d : kDirections)
        {
          set_allowed(rules, a, b, d, true);
        }
      }
    }
  }

  // Terrain: heightmap, then WFC over it (small enough to run right here)
  add_layer(lv, LayerKind::kWater, "water");
  add_layer(lv, LayerKind::kSemantic, "semantics");
  lv.layers.back().visible = false;
  auto& height = plane<ScalarGrid>(lv.layers[0]);
  app.generators.heightmap.falloff = 0.35F;
  procgen::generate_heightmap(
    app.generators.heightmap, lv.settings.seed, height, nullptr, jobs::hardware_concurrency());
  fit_range(lv.layers[0]);
  memory::Arena work;
  memory::push(scratch, work, "wfc");
  const procgen::WfcConstraints constraints{.height = &height, .height_lo = 0.0F, .height_hi = 1.0F};
  const auto result = procgen::solve(
    rules, constraints, procgen::WfcParams{.seed = lv.settings.seed}, plane<TileGrid>(lv.layers[1]), work);
  memory::pop(scratch, work);
  if (!result.status.ok)
  {
    LVL_LOG_WARN() << "Demo WFC: " << result.status.message;
  }
  // A road graph, a portal and a spawn marker
  const GraphId road = add_graph(lv, "main road", GraphKind::kRoad);
  const Entity a = create_path_node(lv.registry, road, {20, 30});
  const Entity b = create_path_node(lv.registry, road, {48, 26});
  const Entity c = create_path_node(lv.registry, road, {70, 34});
  create_path_edge(lv.registry, a, b);
  create_path_edge(lv.registry, b, c);
  create_portal(
    lv.registry,
    "east_exit",
    {94, 30},
    {2, 4},
    // A level is named, not pathed: this is a destination the project's index would resolve
    Portal{.target_level = "east", .target_portal = "west_entry", .exit = Direction::kWest});
  create_marker(lv.registry, "spawn", "player", {21.0F, 31.0F});
  app.layer = 1;
  app.generators.height_layer = 0;
  reload_atlases(app);
  LVL_LOG_INFO() << "Created demo level (atlas written to '" << atlas_path << "')";
}

}  // namespace lvl::editor
