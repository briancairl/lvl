/**
 * @copyright 2026-present Brian Cairl
 *
 * @file io.cpp
 *
 * The manifest, which looks like this:
 *
 * <pre>
 * {
 *   "format": "lvl-project", "version": 100,
 *   "name": "shoreline",
 *   "semantics": [...], "materials": [...], "seasons": [...], "marker_types": [...],
 *   "weather_effects": [...], "weather_patterns": [{"name": ..., "tiers": [...]}],
 *   "tilesets": ["tilesets/forest.tileset.json"],
 *   "rules": ["rules/forest.rules.json"],
 *   "sprites": [...], "animations": [...], "soundfont": "assets/soundfonts/orchestra.sf2",
 *   "scatter": [
 *     {"name": "forest", "count": 40, "spacing": 1, "attempts": 64, "low": 0.3, "high": 0.6,
 *      "semantic": "grass", "blocked": ["nw", "ne", "sw", "se"], "only_empty": true,
 *      "region": true, "objects": [{"tileset": "forest", "group": "oak", "weight": 3.0}]}
 *   ],
 *   "levels": [
 *     {"name": "overworld", "file": "levels/overworld.json", "size": [256, 256],
 *      "portals": ["west_gate"], "markers": ["spawn"]}
 *   ]
 * }
 * </pre>
 *
 * As in the level files, catalog entries are written from index 1 (the reserved "none" is implied)
 * and are interned by name on load, so a manifest can be merged into a project that already has
 * entries of those names.
 *
 * The tilesets and rule sets are files of their own, named here and written and read through
 * <code>level::save_tileset</code>/<code>save_wfc_rules</code> in the standalone formats. They are
 * read in the order the manifest lists them, because each one appends and so takes the next id --
 * the ids the member levels' cells hold. A tileset file that will not load therefore fails the whole
 * project rather than being skipped: skipping it would shift every id after it.
 */

// C++ Standard Library
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

// LVL
#include "lvl/core/build.hpp"
#include "lvl/core/file.hpp"
#include "lvl/core/json.hpp"
#include "lvl/core/logging.hpp"
#include "lvl/core/memory.hpp"
#include "lvl/project/io.hpp"
#include "lvl/project/paths.hpp"

namespace lvl::project
{
namespace
{

/// Runs <code>fn</code> with a JSON arena installed, as the level I/O does for its workers
template <typename Fn> decltype(auto) with_json(level::IoContext& ctx, Fn&& fn)
{
  LVL_ASSERT_NON_NULL(ctx.workers) << "an IoContext needs at least one worker";
  LVL_ASSERT_GT(ctx.worker_count, 0UL);
  if (json::is_installed())
  {
    return fn();
  }
  json::Installation installation{ctx.workers[0].json};
  return fn();
}

void write_format(Json& j)
{
  json::write(j, "format", Name{kProjectFormat});
  json::write(j, "version", kVersion);
}

bool check_format(json::Reader& r, const Json& j)
{
  Name format;
  int version = 0;
  r.get(j, "format", format);
  r.get(j, "version", version);
  if (!r.ok())
  {
    return false;
  }
  if (format != kProjectFormat)
  {
    return r.fail(
      "file holds '%s', expected '%.*s'",
      format.c_str(),
      static_cast<int>(kProjectFormat.size()),
      kProjectFormat.data());
  }
  if (version > kVersion)
  {
    return r.fail("project written by a newer editor (version %d)", version);
  }
  return true;
}

/// Writes <code>values</code> from index <code>first</code> as an array under <code>key</code>
template <typename T>
void save_list(Json& j, std::string_view key, const memory::Vector<T>& values, std::size_t first = 0)
{
  Json array = Json::array();
  for (std::size_t i = first; i < values.size(); ++i)
  {
    Json element;
    json::write(element, values[i]);
    array.push_back(std::move(element));
  }
  j[JsonString{key}] = std::move(array);
}

/**
 * @brief Writes the project's weather: the effects, then the patterns with their tiers nested
 *
 * The tiers are nested under their pattern rather than listed flat with indices into the patterns,
 * exactly as a region's ambient tracks are nested under it and for the same reason: the one flat
 * table is an in-memory detail, and writing the indices would let a renumbering on save hand the
 * wrong pattern's weather over.
 *
 * Every optional field is omitted at its default, so a drizzle that only names an overlay is one
 * short object rather than a dozen zeroes -- and a manifest whose world never rains gains neither
 * key, so one written before 0.12 reads back unchanged.
 */
void save_weather(Json& j, const Project& project)
{
  if (!project.weather_effects.empty())
  {
    Json effects = Json::array();
    for (const level::WeatherEffect& e : project.weather_effects)
    {
      Json o = Json::object();
      json::write(o, "name", e.name);
      if (!e.sequence.empty())
      {
        json::write(o, "sequence", e.sequence);
      }
      o["layer"] = Json(enum_name(e.layer));
      o["repeat"] = Json(enum_name(e.repeat));
      if (e.fps != 12.0F)
      {
        json::write(o, "fps", e.fps);
      }
      if (e.drift_x != 0.0F or e.drift_y != 0.0F)
      {
        json::write(o, "drift_x", e.drift_x);
        json::write(o, "drift_y", e.drift_y);
      }
      if (e.opacity != 1.0F)
      {
        json::write(o, "opacity", e.opacity);
      }
      if (e.tint != 0xFFFFFFFFU)
      {
        o["tint"] = Json(e.tint);
      }
      if (e.spacing_x != 0 or e.spacing_y != 0)
      {
        o["spacing_x"] = Json(e.spacing_x);
        o["spacing_y"] = Json(e.spacing_y);
      }
      if (e.snow)
      {
        json::write(o, "snow", e.snow);
      }
      if (!e.sound.empty())
      {
        // As gft has it in its own overlays, one of which an effect becomes
        Json track = Json::object();
        json::write(track, "track", e.sound);
        json::write(track, "level", e.sound_level);
        o["sound_track"] = std::move(track);
      }
      effects.push_back(std::move(o));
    }
    j["weather_effects"] = std::move(effects);
  }
  if (project.weather_patterns.empty())
  {
    return;
  }
  Json patterns = Json::array();
  for (const level::WeatherPattern& p : project.weather_patterns)
  {
    Json o = Json::object();
    json::write(o, "name", p.name);
    Json tiers = Json::array();
    const std::size_t first = std::min<std::size_t>(p.first, project.weather_tiers.size());
    const std::size_t last = std::min<std::size_t>(first + p.count, project.weather_tiers.size());
    for (std::size_t i = first; i < last; ++i)
    {
      const level::WeatherTier& t = project.weather_tiers[i];
      Json e = Json::object();
      // An empty season means every season and an empty slot draws nothing, so both are omitted
      // rather than written as "" -- the absence is the value
      if (!t.season.empty())
      {
        json::write(e, "season", t.season);
      }
      e["level"] = Json(t.level);
      if (!t.overlay.empty())
      {
        json::write(e, "overlay", t.overlay);
      }
      if (!t.underlay.empty())
      {
        json::write(e, "underlay", t.underlay);
      }
      if (t.statuses.any())
      {
        Json st = Json::object();
        st["cold"] = Json(t.statuses.cold);
        st["wet"] = Json(t.statuses.wet);
        st["slowed"] = Json(t.statuses.slowed);
        st["burning"] = Json(t.statuses.burning);
        st["poisoned"] = Json(t.statuses.poisoned);
        e["applied_statuses"] = std::move(st);
      }
      tiers.push_back(std::move(e));
    }
    o["tiers"] = std::move(tiers);
    patterns.push_back(std::move(o));
  }
  j["weather_patterns"] = std::move(patterns);
}

/// Reads one weather effect; every field but the name is optional. One that is snow says so, if it could: see
/// level::is_named_for_snow
bool load_weather_effect(json::Reader& r, const Json& o, int version, level::WeatherEffect& e)
{
  if (!r.object(o, "weather effect") or !r.get(o, "name", e.name))
  {
    return false;
  }
  e.snow = version < 2500 and level::is_named_for_snow(e.name.view());
  r.get_optional(o, "snow", e.snow);
  r.get_optional(o, "sequence", e.sequence);
  if (const auto it = o.find("layer"); it != o.end() and !r.convert(*it, e.layer, "weather effect layer"))
  {
    return false;
  }
  if (const auto it = o.find("repeat"); it != o.end() and !r.convert(*it, e.repeat, "weather effect repeat"))
  {
    return false;
  }
  r.get_optional(o, "fps", e.fps);
  r.get_optional(o, "drift_x", e.drift_x);
  r.get_optional(o, "drift_y", e.drift_y);
  r.get_optional(o, "opacity", e.opacity);
  r.get_optional(o, "tint", e.tint);
  r.get_optional(o, "spacing_x", e.spacing_x);
  r.get_optional(o, "spacing_y", e.spacing_y);
  if (const auto track = o.find("sound_track"); r.ok() and track != o.end())
  {
    if (!r.object(*track, "sound_track") or !r.get(*track, "track", e.sound))
    {
      return false;
    }
    r.get_optional(*track, "level", e.sound_level);
    if (r.ok() and !(e.sound_level >= 0.0F and e.sound_level <= 1.0F))
    {
      return r.fail(
        "the sound of weather effect '%s' has a level of %g, which must be from 0 to 1", e.name.c_str(), e.sound_level);
    }
  }
  return r.ok();
}

/// Reads one tier of a pattern
bool load_weather_tier(json::Reader& r, const Json& o, level::WeatherTier& t)
{
  if (!r.object(o, "weather tier"))
  {
    return false;
  }
  r.get_optional(o, "season", t.season);
  r.get_optional(o, "level", t.level);
  r.get_optional(o, "overlay", t.overlay);
  r.get_optional(o, "underlay", t.underlay);
  if (const auto st = o.find("applied_statuses"); st != o.end() and r.object(*st, "applied_statuses"))
  {
    r.get_optional(*st, "cold", t.statuses.cold);
    r.get_optional(*st, "wet", t.statuses.wet);
    r.get_optional(*st, "slowed", t.statuses.slowed);
    r.get_optional(*st, "burning", t.statuses.burning);
    r.get_optional(*st, "poisoned", t.statuses.poisoned);
  }
  return r.ok();
}

/**
 * @brief Reads the project's weather back
 *
 * Both keys are optional, so a manifest written before 0.12 reads unchanged. The tiers go in
 * through <code>add_weather_tier</code>, so the flat table is packed and sorted by the same code
 * that builds it in the editor rather than by the file's say-so: a file cannot hand one pattern
 * another's tiers.
 */
bool load_weather(json::Reader& r, const Json& j, int version, Project& project)
{
  project.weather_effects.clear();
  project.weather_patterns.clear();
  project.weather_tiers.clear();
  if (const auto effects = j.find("weather_effects"); effects != j.end() and r.array(*effects, "weather_effects"))
  {
    for (const Json& o : *effects)
    {
      level::WeatherEffect e;
      if (!load_weather_effect(r, o, version, e))
      {
        return false;
      }
      if (add_weather_effect(project, e.name.view()) == level::kNoWeatherEffect)
      {
        return r.fail("two weather effects are called '%s'", e.name.c_str());
      }
      const Name kept = e.name;
      project.weather_effects.back() = e;
      project.weather_effects.back().name = kept;
    }
  }
  if (const auto patterns = j.find("weather_patterns"); patterns != j.end() and r.array(*patterns, "weather_patterns"))
  {
    for (const Json& o : *patterns)
    {
      Name name;
      if (!r.object(o, "weather pattern") or !r.get(o, "name", name))
      {
        return false;
      }
      const std::size_t at = add_weather_pattern(project, name.view());
      if (at == level::kNoWeatherPattern)
      {
        return r.fail("two weather patterns are called '%s'", name.c_str());
      }
      if (const auto tiers = o.find("tiers"); tiers != o.end() and r.array(*tiers, "tiers"))
      {
        for (const Json& e : *tiers)
        {
          level::WeatherTier t;
          if (!load_weather_tier(r, e, t))
          {
            return false;
          }
          add_weather_tier(project, at, t);
        }
      }
    }
  }
  return r.ok();
}

/**
 * @brief Writes a catalog from index 1, with the manifest-only "retired" flag
 *
 * Retirement is the project's bookkeeping about an id space it owns, so it is written here and
 * nowhere else -- see <code>level::SemanticType::retired</code> for why it stays out of the shared
 * serializers. Omitted when false, so a project with nothing retired writes what it always did.
 */
template <typename T> void save_catalog(Json& j, std::string_view key, const memory::Vector<T>& values)
{
  Json array = Json::array();
  for (std::size_t i = 1; i < values.size(); ++i)
  {
    Json element;
    json::write(element, values[i]);
    if (values[i].retired)
    {
      json::write(element, "retired", true);
    }
    array.push_back(std::move(element));
  }
  j[JsonString{key}] = std::move(array);
}

/// Reads catalog entries, interning them by name (a new entry takes its properties from the file)
template <typename T, typename InternFn>
bool load_catalog(json::Reader& r, const Json& j, std::string_view key, memory::Vector<T>& catalog, InternFn&& intern)
{
  const auto itr = j.find(key);
  if (itr == j.end())
  {
    return r.ok();
  }
  if (!r.array(*itr, key))
  {
    return false;
  }
  for (const auto& element : *itr)
  {
    T entry;
    if (!r.convert(element, entry, key))
    {
      return false;
    }
    r.get_optional(element, "retired", entry.retired);
    if (!r.ok())
    {
      return false;
    }
    const std::size_t before = catalog.size();
    const auto id = intern(entry.name.view());
    if (catalog.size() > before)
    {
      catalog[id] = entry;
    }
  }
  return r.ok();
}

/// Writes the root-relative file list under <code>key</code>
void save_files(Json& j, std::string_view key, const memory::Vector<Path>& files)
{
  Json array = Json::array();
  for (const Path& file : files)
  {
    Json element;
    json::write(element, file);
    array.push_back(std::move(element));
  }
  j[JsonString{key}] = std::move(array);
}

bool load_files(json::Reader& r, const Json& j, std::string_view key, memory::Vector<Path>& files)
{
  files.clear();
  const auto itr = j.find(key);
  if (itr == j.end())
  {
    return r.ok();
  }
  if (!r.array(*itr, key))
  {
    return false;
  }
  for (const auto& element : *itr)
  {
    Path file;
    if (!r.convert(element, file, key))
    {
      return false;
    }
    files.push_back(file);
  }
  return r.ok();
}

void save_names(Json& j, std::string_view key, const Name* names, std::size_t count)
{
  Json array = Json::array();
  for (std::size_t i = 0; i < count; ++i)
  {
    Json element;
    json::write(element, names[i]);
    array.push_back(std::move(element));
  }
  j[JsonString{key}] = std::move(array);
}

void save_levels(Json& j, const Project& project)
{
  Json array = Json::array();
  for (const LevelEntry& entry : project.levels)
  {
    Json element = Json::object();
    json::write(element, "name", entry.name);
    json::write(element, "file", entry.file);
    if (!entry.sectors.empty())
    {
      json::write(element, "sectors", entry.sectors);
    }
    // A member that has never been saved has no size yet, and a grid of 0x0 is not a valid one, so
    // it is left out rather than written as something that would not read back
    if (entry.extents.width > 0 and entry.extents.height > 0)
    {
      json::write(element, "size", entry.extents);
    }
    save_names(element, "portals", portals_of(project, entry), entry.portal_count);
    save_names(element, "markers", markers_of(project, entry), entry.marker_count);
    array.push_back(std::move(element));
  }
  j[JsonString{"levels"}] = std::move(array);
}

/// Reads one member level's names straight onto the end of the table, and returns the span
bool load_names(
  json::Reader& r,
  const Json& j,
  std::string_view key,
  memory::Vector<Name>& table,
  std::uint32_t& begin,
  std::uint32_t& count)
{
  begin = static_cast<std::uint32_t>(table.size());
  count = 0;
  const auto itr = j.find(key);
  if (itr == j.end())
  {
    return r.ok();
  }
  if (!r.array(*itr, key))
  {
    return false;
  }
  for (const auto& element : *itr)
  {
    Name name;
    if (!r.convert(element, name, key))
    {
      return false;
    }
    if (table.size() >= kMaxObjectNames)
    {
      return r.fail("more than %zu portals and markers across the project's levels", kMaxObjectNames);
    }
    table.push_back(name);
    ++count;
  }
  return r.ok();
}

bool load_levels(json::Reader& r, const Json& j, Project& project)
{
  project.levels.clear();
  project.object_names.clear();
  const auto itr = j.find("levels");
  if (itr == j.end())
  {
    return r.ok();
  }
  if (!r.array(*itr, "levels"))
  {
    return false;
  }
  for (const auto& element : *itr)
  {
    if (!r.object(element, "levels"))
    {
      return false;
    }
    LevelEntry entry;
    r.get(element, "name", entry.name);
    r.get(element, "file", entry.file);
    r.get_optional(element, "sectors", entry.sectors);
    r.get_optional(element, "size", entry.extents);
    if (!r.ok())
    {
      return false;
    }
    if (entry.name.empty())
    {
      return r.fail("a level has no name");
    }
    if (find_level(project, entry.name.view()) != kNoLevel)
    {
      // Portals address levels by name, so two members of one name would be ambiguous
      return r.fail("two levels are both named '%s'", entry.name.c_str());
    }
    if (project.levels.size() >= kMaxLevels)
    {
      return r.fail("a project holds at most %zu levels", kMaxLevels);
    }
    // The names go on the end of the shared table, in the order the members are read, so each
    // member's spans are contiguous and no rebuild is needed here
    if (!load_names(r, element, "portals", project.object_names, entry.portals_begin, entry.portal_count))
    {
      return false;
    }
    if (!load_names(r, element, "markers", project.object_names, entry.markers_begin, entry.marker_count))
    {
      return false;
    }
    project.levels.push_back(entry);
  }
  return r.ok();
}

}  // namespace

Status export_sectors(
  const Project& project,
  const level::Level& level,
  std::string_view level_file,
  level::IoContext& ctx,
  Path& index,
  level::CellStorage cells)
{
  // Named after the level's file rather than the level: files of one folder are already distinct,
  // where two names may come to the same thing once made fit for a file system
  Path folder;
  LVL_RETURN_IF_ERROR(project_file(Folder::kSectors, stem(level_file), "", folder));
  Path relative;
  LVL_RETURN_IF_ERROR(join(folder.view(), level::kSectorIndexName, relative));
  for (const LevelEntry& entry : project.levels)
  {
    if (entry.sectors == relative and entry.file != level_file)
    {
      return Status::error(
        "'%s' and '%.*s' would both export their sectors to '%s'; rename one of the files",
        entry.file.c_str(),
        static_cast<int>(level_file.size()),
        level_file.data(),
        folder.c_str());
    }
  }
  Path absolute;
  LVL_RETURN_IF_ERROR(resolve(project.root.view(), folder.view(), absolute));
  LVL_RETURN_IF_ERROR(level::save_sectors(absolute.c_str(), project, level, project.sector_size, ctx, cells));
  index = relative;
  return Status::okay();
}

Status tileset_file(const Project& project, level::TileSetId id, Path& out)
{
  LVL_ASSERT_LT(id, project.tilesets.size());
  if (id < project.tileset_files.size() and !project.tileset_files[id].empty())
  {
    out = project.tileset_files[id];
    return Status::okay();
  }
  return project_file(Folder::kTileSets, project.tilesets[id].name.view(), kTileSetSuffix, out);
}

Status rule_set_file(const Project& project, std::size_t index, Path& out)
{
  LVL_ASSERT_LT(index, project.rules.size());
  if (index < project.rule_files.size() and !project.rule_files[index].empty())
  {
    out = project.rule_files[index];
    return Status::okay();
  }
  // A rule set's name is its WFC rules' name; one that was never named falls back to the project's
  const Name& named = project.rules[index].wfc.name;
  const std::string_view name = named.empty() ? project.name.view() : named.view();
  return project_file(Folder::kRules, name, kRuleSetSuffix, out);
}

Status scatter_profile_file(const Project& project, std::size_t index, Path& out)
{
  LVL_ASSERT_LT(index, project.scatter.size());
  if (index < project.scatter_files.size() and !project.scatter_files[index].empty())
  {
    out = project.scatter_files[index];
    return Status::okay();
  }
  const Name& named = project.scatter[index].name;
  const std::string_view name = named.empty() ? project.name.view() : named.view();
  return project_file(Folder::kScatter, name, kScatterSuffix, out);
}

Status sprite_sheet_file(const Project& project, std::size_t index, Path& out)
{
  LVL_ASSERT_LT(index, project.sprites.size());
  if (index < project.sprite_files.size() and !project.sprite_files[index].empty())
  {
    out = project.sprite_files[index];
    return Status::okay();
  }
  const Name& named = project.sprites[index].name;
  const std::string_view name = named.empty() ? project.name.view() : named.view();
  return project_file(Folder::kSprites, name, kSpriteSheetSuffix, out);
}

Status animation_set_file(const Project& project, std::size_t index, Path& out)
{
  LVL_ASSERT_LT(index, project.animations.size());
  if (index < project.animation_files.size() and !project.animation_files[index].empty())
  {
    out = project.animation_files[index];
    return Status::okay();
  }
  const Name& named = project.animations[index].name;
  const std::string_view name = named.empty() ? project.name.view() : named.view();
  return project_file(Folder::kAnimations, name, kAnimationSuffix, out);
}

Status save_project(const char* path, Project& project, level::IoContext& ctx)
{
  if (level::format_of(path) == level::FileFormat::kBinary)
  {
    return Status::error("a project manifest is always JSON; '%s' names a binary file", path);
  }
  // A project is where its manifest is, on the way out as on the way in: writing the manifest
  // somewhere else moves the project there, and its parts are written beside it
  const std::string_view folder = parent_path(std::string_view{path});
  project.root.assign(folder.empty() ? std::string_view{"."} : folder);
  LVL_RETURN_IF_ERROR(ensure_tree(project.root.view()));

  // Each part to its own file, and the paths chosen recorded, so the manifest names what was really
  // written and the next save reuses the same files
  project.tileset_files.resize(project.tilesets.size());
  for (std::size_t i = 0; i < project.tilesets.size(); ++i)
  {
    const auto id = static_cast<level::TileSetId>(i);
    Path file;
    LVL_RETURN_IF_ERROR(tileset_file(project, id, file));
    Path absolute;
    LVL_RETURN_IF_ERROR(resolve(project.root.view(), file.view(), absolute));
    LVL_RETURN_IF_ERROR(level::save_tileset(absolute.c_str(), project, id, ctx));
    project.tileset_files[i] = file;
  }
  project.rule_files.resize(project.rules.size());
  for (std::size_t i = 0; i < project.rules.size(); ++i)
  {
    Path file;
    LVL_RETURN_IF_ERROR(rule_set_file(project, i, file));
    Path absolute;
    LVL_RETURN_IF_ERROR(resolve(project.root.view(), file.view(), absolute));
    LVL_RETURN_IF_ERROR(level::save_wfc_rules(absolute.c_str(), project, i, ctx));
    project.rule_files[i] = file;
  }

  project.scatter_files.resize(project.scatter.size());
  for (std::size_t i = 0; i < project.scatter.size(); ++i)
  {
    Path file;
    LVL_RETURN_IF_ERROR(scatter_profile_file(project, i, file));
    Path absolute;
    LVL_RETURN_IF_ERROR(resolve(project.root.view(), file.view(), absolute));
    LVL_RETURN_IF_ERROR(level::save_scatter(absolute.c_str(), project, i, ctx));
    project.scatter_files[i] = file;
  }

  // The sprite sheets and animation sets, in gft's own format rather than an lvl one
  project.sprite_files.resize(project.sprites.size());
  for (std::size_t i = 0; i < project.sprites.size(); ++i)
  {
    Path file;
    LVL_RETURN_IF_ERROR(sprite_sheet_file(project, i, file));
    Path absolute;
    LVL_RETURN_IF_ERROR(resolve(project.root.view(), file.view(), absolute));
    LVL_RETURN_IF_ERROR(level::save_sprite_sheet(absolute.c_str(), project, i, ctx));
    project.sprite_files[i] = file;
  }
  project.animation_files.resize(project.animations.size());
  for (std::size_t i = 0; i < project.animations.size(); ++i)
  {
    Path file;
    LVL_RETURN_IF_ERROR(animation_set_file(project, i, file));
    Path absolute;
    LVL_RETURN_IF_ERROR(resolve(project.root.view(), file.view(), absolute));
    LVL_RETURN_IF_ERROR(level::save_animation_set(absolute.c_str(), project, i, ctx));
    project.animation_files[i] = file;
  }

  // Every game object in the one file. A project that has never had any has no file and no key, so its
  // manifest reads as it always did; one that has lost its last object keeps an empty file
  if (project.game_objects_file.empty() and !project.game_objects.empty())
  {
    LVL_RETURN_IF_ERROR(join(folder_path(Folder::kObjects), kGameObjectsName, project.game_objects_file));
  }
  if (!project.game_objects_file.empty())
  {
    Path absolute;
    LVL_RETURN_IF_ERROR(resolve(project.root.view(), project.game_objects_file.view(), absolute));
    LVL_RETURN_IF_ERROR(level::save_game_objects(absolute.c_str(), project, ctx));
  }

  LVL_RETURN_IF_ERROR(with_json(ctx, [&] {
    return json::write_file(
      path,
      [&](Json& j) {
        j = Json::object();
        write_format(j);
        json::write(j, "name", project.name);
        save_catalog(j, "semantics", project.semantics);
        save_catalog(j, "materials", project.materials);
        save_list(j, "seasons", project.seasons);
        // Written only when the project has decided it uses some, so a manifest from before this
        // existed reads back unchanged and one that never names a marker type gains no key
        if (!project.marker_types.empty())
        {
          Json types = Json::array();
          for (const Name& type : project.marker_types)
          {
            types.push_back(Json(type.view()));
          }
          j["marker_types"] = std::move(types);
        }
        save_files(j, "tilesets", project.tileset_files);
        save_files(j, "rules", project.rule_files);
        save_files(j, "scatter", project.scatter_files);
        save_files(j, "sprites", project.sprite_files);
        save_files(j, "animations", project.animation_files);
        if (!project.game_objects_file.empty())
        {
          json::write(j, "objects", project.game_objects_file);
        }
        save_weather(j, project);
        if (project.sector_size > 0)
        {
          json::write(j, "sector_size", project.sector_size);
        }
        if (!project.soundfont.empty())
        {
          json::write(j, "soundfont", project.soundfont);
        }
        save_levels(j, project);
      },
      2);
  }));
  LVL_LOG_INFO() << "Saved project '" << path << "'";
  return Status::okay();
}

Status load_project(const char* path, Project& project, level::IoContext& ctx)
{
  reset(project);
  // The project's location is where its manifest is, never what the manifest says
  const std::string_view folder = parent_path(std::string_view{path});
  project.root.assign(folder.empty() ? std::string_view{"."} : folder);
  // Named after its folder unless the manifest says otherwise
  const std::string_view derived = file_name(project.root.view());
  project.name.assign((derived.empty() or derived == ".") ? std::string_view{"untitled"} : derived);

  const Status status = with_json(ctx, [&] {
    return json::read_file(path, [&](const Json& j) {
      json::Reader r;
      if (!r.object(j, "project") or !check_format(r, j))
      {
        return r.status;
      }
      r.get_optional(j, "name", project.name);
      load_catalog(
        r, j, "semantics", project.semantics, [&project](std::string_view n) { return intern_semantic(project, n); });
      load_catalog(
        r, j, "materials", project.materials, [&project](std::string_view n) { return intern_material(project, n); });
      if (const auto seasons = j.find("seasons"); r.ok() and seasons != j.end() and r.array(*seasons, "seasons"))
      {
        // Seasons are an ordered cycle, not a set addressed by id, so a file replaces them
        project.seasons.clear();
        for (const auto& element : *seasons)
        {
          level::Season season;
          if (!r.convert(element, season, "seasons"))
          {
            break;
          }
          project.seasons.push_back(season);
        }
        if (project.seasons.empty())
        {
          project.seasons.push_back(level::Season{.name = "default"});
        }
      }
      if (const auto types = j.find("marker_types"); r.ok() and types != j.end() and r.array(*types, "marker_types"))
      {
        // A list of names the project uses, so a file replaces it outright
        project.marker_types.clear();
        for (const auto& element : *types)
        {
          Name type;
          if (!r.convert(element, type, "marker_types"))
          {
            break;
          }
          add_marker_type(project, type.view());
        }
      }
      if (r.ok())
      {
        load_files(r, j, "tilesets", project.tileset_files);
      }
      if (r.ok())
      {
        load_files(r, j, "rules", project.rule_files);
      }
      if (r.ok())
      {
        load_files(r, j, "scatter", project.scatter_files);
        load_files(r, j, "sprites", project.sprite_files);
        load_files(r, j, "animations", project.animation_files);
      }
      if (r.ok())
      {
        r.get_optional(j, "objects", project.game_objects_file);
        int version = 0;
        r.get(j, "version", version);
        load_weather(r, j, version, project);
      }
      if (r.ok())
      {
        if (r.get_optional(j, "sector_size", project.sector_size); r.ok() and project.sector_size < 0)
        {
          r.fail("\"sector_size\" is %d, but a sector cannot be smaller than nothing", project.sector_size);
        }
      }
      if (r.ok())
      {
        project.soundfont.clear();
        r.get_optional(j, "soundfont", project.soundfont);
      }
      if (r.ok())
      {
        load_levels(r, j, project);
      }
      return r.status;
    });
  });
  if (!status.ok)
  {
    return status;
  }

  // The parts, in the order the manifest lists them: each tileset appends, so its position in the
  // list is the id the levels' cells hold. One that will not load fails the project.
  for (std::size_t i = 0; i < project.tileset_files.size(); ++i)
  {
    Path absolute;
    LVL_RETURN_IF_ERROR(resolve(project.root.view(), project.tileset_files[i].view(), absolute));
    level::TileSetId id = level::kNoTileSet;
    LVL_RETURN_IF_ERROR(level::load_tileset(absolute.c_str(), project, ctx, id));
    if (id != static_cast<level::TileSetId>(i))
    {
      return Status::error(
        "'%s' is the project's tileset %zu but read back as %u", absolute.c_str(), i, static_cast<unsigned>(id));
    }
  }
  // The rule sets, each in the file that holds it. A manifest that names none leaves the project
  // with the blank set it is created with, which is what a level naming nothing resolves to.
  if (!project.rule_files.empty())
  {
    // Each file names its set, and intern_rules decides where that set goes, so the list is rebuilt
    // from where the sets actually landed rather than assumed to come back in order. Copying it
    // first costs a few hundred bytes of the project arena, which was just reset.
    memory::Vector<Path> listed = memory::make_vector<Path>(*project.arena);
    listed.assign(project.rule_files.begin(), project.rule_files.end());
    project.rules.clear();
    project.rule_files.clear();
    project.rule_files.resize(listed.size());
    for (std::size_t i = 0; i < listed.size(); ++i)
    {
      Path absolute;
      LVL_RETURN_IF_ERROR(resolve(project.root.view(), listed[i].view(), absolute));
      std::size_t index = kNoRules;
      LVL_RETURN_IF_ERROR(level::load_wfc_rules(absolute.c_str(), project, ctx, index));
      LVL_ASSERT_LT(index, project.rules.size());
      project.rule_files[index] = listed[i];
    }
    if (project.rules.size() != listed.size())
    {
      // Two of the files hold a set of the same name, so one has replaced the other and the
      // manifest's list no longer says where each set lives
      return Status::error(
        "'%s' names %zu rule files but they hold only %zu sets; two of them have the same name",
        path,
        listed.size(),
        project.rules.size());
    }
  }

  // The scatter profiles, each in the file that holds it. As with the rule sets, each file names
  // its profile and intern_scatter decides where it goes, so the list is rebuilt from where they
  // actually landed rather than assumed to come back in order
  if (!project.scatter_files.empty())
  {
    memory::Vector<Path> listed = memory::make_vector<Path>(*project.arena);
    listed.assign(project.scatter_files.begin(), project.scatter_files.end());
    project.scatter.clear();
    project.scatter_objects.clear();
    project.scatter_files.clear();
    project.scatter_files.resize(listed.size());
    for (std::size_t i = 0; i < listed.size(); ++i)
    {
      Path absolute;
      LVL_RETURN_IF_ERROR(resolve(project.root.view(), listed[i].view(), absolute));
      std::size_t index = kNoScatterProfile;
      LVL_RETURN_IF_ERROR(level::load_scatter(absolute.c_str(), project, ctx, index));
      LVL_ASSERT_LT(index, project.scatter.size());
      project.scatter_files[index] = listed[i];
    }
    if (project.scatter.size() != listed.size())
    {
      return Status::error(
        "'%s' names %zu scatter files but they hold only %zu profiles; two of them have the same name",
        path,
        listed.size(),
        project.scatter.size());
    }
  }

  // The sprite sheets and animation sets, each named after its own file, so -- as with the rule
  // sets -- the list is rebuilt from where they actually landed rather than assumed to come back in
  // the order the manifest lists them
  if (!project.sprite_files.empty())
  {
    memory::Vector<Path> listed = memory::make_vector<Path>(*project.arena);
    listed.assign(project.sprite_files.begin(), project.sprite_files.end());
    project.sprites.clear();
    project.sprite_files.clear();
    project.sprite_files.resize(listed.size());
    for (std::size_t i = 0; i < listed.size(); ++i)
    {
      Path absolute;
      LVL_RETURN_IF_ERROR(resolve(project.root.view(), listed[i].view(), absolute));
      std::size_t index = kNoSpriteSheet;
      LVL_RETURN_IF_ERROR(level::load_sprite_sheet(absolute.c_str(), project, ctx, index));
      LVL_ASSERT_LT(index, project.sprites.size());
      project.sprite_files[index] = listed[i];
    }
    if (project.sprites.size() != listed.size())
    {
      return Status::error(
        "'%s' names %zu sprite files but they hold only %zu sheets; two of them have the same name",
        path,
        listed.size(),
        project.sprites.size());
    }
  }
  if (!project.animation_files.empty())
  {
    memory::Vector<Path> listed = memory::make_vector<Path>(*project.arena);
    listed.assign(project.animation_files.begin(), project.animation_files.end());
    project.animations.clear();
    project.animation_files.clear();
    project.animation_files.resize(listed.size());
    for (std::size_t i = 0; i < listed.size(); ++i)
    {
      Path absolute;
      LVL_RETURN_IF_ERROR(resolve(project.root.view(), listed[i].view(), absolute));
      std::size_t index = kNoAnimationSet;
      LVL_RETURN_IF_ERROR(level::load_animation_set(absolute.c_str(), project, ctx, index));
      LVL_ASSERT_LT(index, project.animations.size());
      project.animation_files[index] = listed[i];
    }
    if (project.animations.size() != listed.size())
    {
      return Status::error(
        "'%s' names %zu animation files but they hold only %zu sets; two of them have the same name",
        path,
        listed.size(),
        project.animations.size());
    }
  }
  // After the animation sets, since that is what an object's animations name
  if (!project.game_objects_file.empty())
  {
    Path absolute;
    LVL_RETURN_IF_ERROR(resolve(project.root.view(), project.game_objects_file.view(), absolute));
    GameObjectImport read;
    LVL_RETURN_IF_ERROR(level::load_game_objects(absolute.c_str(), project, ctx, read));
  }
  // A sequence's name is global to the game, so two sheets claiming one is an assert there
  if (std::size_t second = kNoSpriteSheet; !duplicate_sequence(project, &second).empty())
  {
    LVL_LOG_WARN() << path << ": '" << duplicate_sequence(project).c_str() << "' is defined by two sprite sheets ('"
                   << project.sprites[second].name.c_str() << "' repeats it); the game will refuse to load them";
  }

  check_level_files(project);
  return Status::okay();
}

Status open_project(const char* root, Project& project, level::IoContext& ctx)
{
  Path manifest;
  LVL_RETURN_IF_ERROR(join(std::string_view{root}, kManifestName, manifest));
  if (!file::exists(manifest.c_str()))
  {
    return Status::error(
      "'%s' is not a project folder (no %.*s)", root, static_cast<int>(kManifestName.size()), kManifestName.data());
  }
  return load_project(manifest.c_str(), project, ctx);
}

Status create_project(const char* root, std::string_view name, Project& project, level::IoContext& ctx)
{
  LVL_RETURN_IF_ERROR(ensure_tree(std::string_view{root}));
  create_default(project, name, std::string_view{root});
  Path manifest;
  LVL_RETURN_IF_ERROR(join(std::string_view{root}, kManifestName, manifest));
  return save_project(manifest.c_str(), project, ctx);
}

}  // namespace lvl::project
