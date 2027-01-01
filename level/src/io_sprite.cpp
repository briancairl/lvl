/**
 * @copyright 2026-present Brian Cairl
 *
 * @file io_sprite.cpp
 *
 * gft's sprite-sheet and animation files, read and written as gft itself has them.
 *
 * These are the one pair of files lvl writes that are not lvl's own format, so neither carries a
 * "format" or "version" key and lvl adds nothing to them: a file this writes is byte-for-byte the
 * kind of file a person wrote by hand, and one gft already has reads here unchanged. They are told
 * apart by what they contain -- a sheet has "sequences", a set has "animations" -- and the part's
 * name comes from its file name rather than from a field, since gft's format has none.
 *
 * Layout of a sprite sheet (gft/game/src/data/sprite_data.cpp):
 *
 * @code
 * {
 *   "atlas": "assets/atlases/red.png",
 *   "accumulation_mask": "assets/atlases/red-snow.png",   // only if it has one
 *   "sequences": {
 *     "red_walk_down": [
 *       {"type": "grid", "layout": {"rows": 1, "cols": 6},
 *        "data": {"rect": {...}, "aabb": {...}, "flags": {...}}, "speeds": [...]},
 *       {"rect": {...}, "aabb": {...}, "flags": {...}},
 *       {"type": "repeat", "data": {"rect": {...}, "aabb": {...}, "flags": {...}},
 *        "offsets": [{"x": 0, "y": 0}, {"x": 0, "y": -2}, ...]}
 *     ]
 *   }
 * }
 * @endcode
 *
 * Beside a "rect" there may be a "beneath": {"x": ..., "y": ...}, which is where on the atlas the ground that was
 * cut out of the frame is, as big as the frame (FrameGroup::beneath_x). It is only there if some was.
 *
 * Layout of an animation set (gft/game/src/data/animation_data.cpp):
 *
 * @code
 * {
 *   "preview": "red_idle_down",
 *   "animations": {"Move": {"Down": "red_walk_down", "Up": {"frames": "red_walk_up", "reversed": true}}},
 *   "seasons": {"winter": {"Move": {"Down": "red_trudge_down"}}}
 * }
 * @endcode
 *
 * "seasons" is what is played instead during each one, in the shape "animations" is, and is only there when
 * some season has something of its own.
 */

// C++ Standard Library
#include <algorithm>
#include <charconv>
#include <cstdint>
#include <cstdio>

// LVL
#include "io_common.hpp"
#include "lvl/core/logging.hpp"
#include "lvl/level/sprite.hpp"
#include "lvl/project/paths.hpp"
#include "lvl/project/project.hpp"

namespace lvl::level::io
{
namespace
{

// -------------------------------------------------------------------------------------------------
// Pieces of a frame
// -------------------------------------------------------------------------------------------------

bool load_rect(json::Reader& r, const Json& j, std::string_view key, PixelRect& out)
{
  const auto itr = j.find(key);
  if (itr == j.end())
  {
    return r.ok();
  }
  if (!r.object(*itr, key))
  {
    return false;
  }
  r.get_optional(*itr, "x", out.x);
  r.get_optional(*itr, "y", out.y);
  r.get_optional(*itr, "w", out.w);
  r.get_optional(*itr, "h", out.h);
  return r.ok();
}

void save_rect(Json& j, std::string_view key, const PixelRect& rect)
{
  Json out = Json::object();
  json::write(out, "x", rect.x);
  json::write(out, "y", rect.y);
  json::write(out, "w", rect.w);
  json::write(out, "h", rect.h);
  j[JsonString{key}] = std::move(out);
}

bool load_sorting(json::Reader& r, const Json& j, FrameGroup& group)
{
  const auto itr = j.find("sorting");
  if (itr == j.end())
  {
    return r.ok();
  }
  if (!r.object(*itr, "sorting"))
  {
    return false;
  }
  r.get_optional(*itr, "x_offset_min", group.sorting.x_offset_min);
  r.get_optional(*itr, "x_offset_max", group.sorting.x_offset_max);
  r.get_optional(*itr, "y_offset_min", group.sorting.y_offset_min);
  r.get_optional(*itr, "y_offset_max", group.sorting.y_offset_max);
  group.has_sorting = r.ok();
  return r.ok();
}

void save_sorting(Json& j, const FrameSorting& sorting)
{
  Json out = Json::object();
  json::write(out, "x_offset_min", sorting.x_offset_min);
  json::write(out, "x_offset_max", sorting.x_offset_max);
  json::write(out, "y_offset_min", sorting.y_offset_min);
  json::write(out, "y_offset_max", sorting.y_offset_max);
  j["sorting"] = std::move(out);
}

bool load_flags(json::Reader& r, const Json& j, FrameGroup& group)
{
  const auto itr = j.find("flags");
  if (itr == j.end())
  {
    return r.ok();
  }
  if (!r.object(*itr, "flags"))
  {
    return false;
  }
  r.get_optional(*itr, "flip_x", group.flip_x);
  r.get_optional(*itr, "flip_y", group.flip_y);
  return r.ok();
}

void save_flags(Json& j, const FrameGroup& group)
{
  Json out = Json::object();
  json::write(out, "flip_x", group.flip_x);
  json::write(out, "flip_y", group.flip_y);
  j["flags"] = std::move(out);
}

bool load_beneath(json::Reader& r, const Json& j, FrameGroup& group)
{
  const auto itr = j.find("beneath");
  if (itr == j.end())
  {
    return r.ok();
  }
  if (!r.object(*itr, "beneath"))
  {
    return false;
  }
  r.get(*itr, "x", group.beneath_x);
  r.get(*itr, "y", group.beneath_y);
  group.has_beneath = r.ok();
  return r.ok();
}

void save_beneath(Json& j, const FrameGroup& group)
{
  Json out = Json::object();
  json::write(out, "x", group.beneath_x);
  json::write(out, "y", group.beneath_y);
  j["beneath"] = std::move(out);
}

/// The part of a group that describes its frames -- the group itself when single, "data" when grid
bool load_frame_fields(json::Reader& r, const Json& j, FrameGroup& group)
{
  load_rect(r, j, "rect", group.rect);
  load_rect(r, j, "aabb", group.aabb);
  load_flags(r, j, group);
  load_sorting(r, j, group);
  load_beneath(r, j, group);
  if (const auto speed = j.find("speed"); r.ok() and speed != j.end())
  {
    group.has_speed = r.convert(*speed, group.speed, "speed");
  }
  return r.ok();
}

void save_frame_fields(Json& j, const FrameGroup& group)
{
  save_rect(j, "rect", group.rect);
  save_rect(j, "aabb", group.aabb);
  save_flags(j, group);
  if (group.has_sorting)
  {
    save_sorting(j, group.sorting);
  }
  if (group.has_beneath)
  {
    save_beneath(j, group);
  }
  if (group.has_speed)
  {
    json::write(j, "speed", group.speed);
  }
}

// -------------------------------------------------------------------------------------------------
// Frame groups
// -------------------------------------------------------------------------------------------------

/// Reads a "repeat" group: the frame under "data", and an offset for each time it is shown
bool load_repeat(json::Reader& r, const Json& j, FrameGroup& group, memory::Vector<FrameOffset>& offsets)
{
  group.layout = FrameLayout::kRepeat;
  const auto data = j.find("data");
  if (data == j.end() or !r.object(*data, "data"))
  {
    return r.ok() ? r.fail("a repeated frame needs a 'data'") : false;
  }
  if (!load_frame_fields(r, *data, group))
  {
    return false;
  }
  const auto list = j.find("offsets");
  if (list == j.end() or !r.array(*list, "offsets"))
  {
    return r.ok() ? r.fail("a repeated frame needs its 'offsets'") : false;
  }
  if (list->empty())
  {
    return r.fail("a repeated frame needs an offset for each time it is shown, and has none");
  }
  if (offsets.size() + list->size() > kMaxFrameOffsets)
  {
    return r.fail("a sprite sheet names more than %zu frame offsets", kMaxFrameOffsets);
  }
  group.offsets_first = static_cast<std::uint32_t>(offsets.size());
  group.offsets_count = static_cast<std::uint32_t>(list->size());
  for (const auto& element : *list)
  {
    FrameOffset offset;
    if (!r.object(element, "offsets"))
    {
      return false;
    }
    r.get_optional(element, "x", offset.x);
    r.get_optional(element, "y", offset.y);
    offsets.push_back(offset);
  }
  return r.ok();
}

/**
 * @brief Reads one frame group, appending any per-frame speeds and offsets to the sheet's tables
 *
 * A group with no "type", or "single", is one frame described by the group itself; "grid" is a
 * lattice described by "layout" with its frames' fields under "data"; "repeat" is the frame under
 * "data" once for each of "offsets". Anything else is refused, since a type lvl does not know is
 * frames it would silently drop.
 */
bool load_group(json::Reader& r, const Json& j, FrameGroup& group, SpriteSheet& sheet)
{
  memory::Vector<float>& speeds = sheet.speeds;
  if (!r.object(j, "frame group"))
  {
    return false;
  }
  Name type;
  r.get_optional(j, "type", type);
  if (type.empty() or type.view() == "single")
  {
    group.layout = FrameLayout::kSingle;
    return load_frame_fields(r, j, group);
  }
  if (type.view() == "repeat")
  {
    return load_repeat(r, j, group, sheet.offsets);
  }
  if (type.view() != "grid")
  {
    return r.fail("frame group holds an unknown type '%s'", type.c_str());
  }
  group.layout = FrameLayout::kGrid;
  const auto layout = j.find("layout");
  if (layout == j.end() or !r.object(*layout, "layout"))
  {
    return r.ok() ? r.fail("a grid frame group needs a 'layout'") : false;
  }
  r.get(*layout, "rows", group.rows);
  r.get(*layout, "cols", group.cols);
  r.get_optional(*layout, "start", group.start);
  r.get_optional(*layout, "stop", group.stop);
  const auto data = j.find("data");
  if (data == j.end() or !r.object(*data, "data"))
  {
    return r.ok() ? r.fail("a grid frame group needs a 'data'") : false;
  }
  if (!load_frame_fields(r, *data, group))
  {
    return false;
  }
  // "speeds" sits at the group's own level, not under "data", which is where gft reads it
  if (const auto list = j.find("speeds"); r.ok() and list != j.end())
  {
    if (!r.array(*list, "speeds"))
    {
      return false;
    }
    group.speeds_first = static_cast<std::uint32_t>(speeds.size());
    for (const auto& element : *list)
    {
      if (speeds.size() >= kMaxFrameSpeeds)
      {
        return r.fail("a sprite sheet names more than %zu frame speeds", kMaxFrameSpeeds);
      }
      float speed = 0.0F;
      if (!r.convert(element, speed, "speeds"))
      {
        return false;
      }
      speeds.push_back(speed);
    }
    group.speeds_count = static_cast<std::uint32_t>(speeds.size()) - group.speeds_first;
  }
  return r.ok();
}

void save_group(Json& j, const FrameGroup& group, const SpriteSheet& sheet)
{
  const memory::Vector<float>& speeds = sheet.speeds;
  j = Json::object();
  if (group.layout == FrameLayout::kSingle)
  {
    // No "type" key, which is what every single-frame group in gft's own assets looks like
    save_frame_fields(j, group);
    return;
  }
  if (group.layout == FrameLayout::kRepeat)
  {
    json::write(j, "type", Name{"repeat"});
    Json data = Json::object();
    save_frame_fields(data, group);
    j["data"] = std::move(data);
    Json list = Json::array();
    const std::size_t last = std::min<std::size_t>(group.offsets_first + group.offsets_count, sheet.offsets.size());
    for (std::size_t i = group.offsets_first; i < last; ++i)
    {
      Json element = Json::object();
      json::write(element, "x", sheet.offsets[i].x);
      json::write(element, "y", sheet.offsets[i].y);
      list.push_back(std::move(element));
    }
    j["offsets"] = std::move(list);
    return;
  }
  json::write(j, "type", Name{"grid"});
  Json layout = Json::object();
  json::write(layout, "rows", group.rows);
  json::write(layout, "cols", group.cols);
  if (group.start != 0)
  {
    json::write(layout, "start", group.start);
  }
  if (group.stop != 0)
  {
    json::write(layout, "stop", group.stop);
  }
  j["layout"] = std::move(layout);
  Json data = Json::object();
  save_frame_fields(data, group);
  j["data"] = std::move(data);
  if (group.speeds_count > 0 and group.speeds_first + group.speeds_count <= speeds.size())
  {
    Json list = Json::array();
    for (std::size_t i = 0; i < group.speeds_count; ++i)
    {
      Json element;
      json::write(element, speeds[group.speeds_first + i]);
      list.push_back(std::move(element));
    }
    j["speeds"] = std::move(list);
  }
}

// -------------------------------------------------------------------------------------------------
// Animation entries
// -------------------------------------------------------------------------------------------------

/// One bound animation: a bare sequence name, or an object carrying how it plays
/// gft takes a tint as eight hex digits, which is how its files have it, or as the number they spell
void get_tint(json::Reader& r, const Json& j, std::uint32_t& out)
{
  const auto itr = j.find("frame_tint");
  if (itr == j.end() or !itr->is_string())
  {
    r.get_optional(j, "frame_tint", out);
    return;
  }
  FixedString<16> text;
  if (!r.convert(*itr, text, "frame_tint"))
  {
    return;
  }
  const char* const end = text.c_str() + text.size();
  const auto [at, error] = std::from_chars(text.c_str(), end, out, 16);
  if (error != std::errc{} or at != end)
  {
    r.fail("'frame_tint' is not eight hex digits: '%s'", text.c_str());
  }
}

bool load_entry(json::Reader& r, const Json& j, AnimationEntry& out, std::string_view what)
{
  out = AnimationEntry{};
  if (j.is_null())
  {
    return r.ok();
  }
  if (j.is_string())
  {
    return r.convert(j, out.frames, what);
  }
  if (!r.object(j, what))
  {
    return false;
  }
  r.get_optional(j, "frames", out.frames);
  r.get_optional(j, "reversed", out.reversed);
  r.get_optional(j, "frame_scaling", out.frame_scaling);
  r.get_optional(j, "frame_multiplier", out.frame_multiplier);
  get_tint(r, j, out.frame_tint);
  return r.ok();
}

void save_entry(Json& j, const AnimationEntry& entry)
{
  // Nothing but the sequence name is a bare string, as most of gft's own files are, so a file lvl
  // rewrites diffs small against the one a person wrote
  if (entry.terse())
  {
    json::write(j, entry.frames);
    return;
  }
  j = Json::object();
  json::write(j, "frames", entry.frames);
  json::write(j, "reversed", entry.reversed);
  json::write(j, "frame_scaling", entry.frame_scaling);
  json::write(j, "frame_multiplier", entry.frame_multiplier);
  char tint[9] = {};
  std::snprintf(tint, sizeof(tint), "%08X", entry.frame_tint);
  j["frame_tint"] = tint;
}

/**
 * @brief Whether an animation file's keys are activity states rather than actions
 *
 * The two shapes differ in depth -- an object's actions hold a direction each, a static object's
 * activities hold an entry -- so which one a file is cannot be asked of the file as a whole. The
 * keys say it: they come from one of two closed vocabularies. A file naming nothing lvl knows falls
 * back to the depth, since an entry is a string or carries "frames" and a direction map does not.
 */
bool is_static_file(const Json& animations)
{
  for (auto itr = animations.begin(); itr != animations.end(); ++itr)
  {
    const std::string_view key{itr.key()};
    if (name_index(kActivityNames, key) < kActivityNames.size())
    {
      return true;
    }
    if (name_index(kActionNames, key) < kActionNames.size())
    {
      return false;
    }
  }
  for (auto itr = animations.begin(); itr != animations.end(); ++itr)
  {
    const Json& value = itr.value();
    if (value.is_string() or (value.is_object() and value.find("frames") != value.end()))
    {
      return true;
    }
  }
  return false;
}

/// Whether a set is a static object's, by the first of what it plays that says: all year, and then by season
bool is_static_file(const Json& animations, const Json* seasons)
{
  if (!animations.empty() or seasons == nullptr)
  {
    return is_static_file(animations);
  }
  const auto says =
    std::find_if(seasons->begin(), seasons->end(), [](const Json& own) { return own.is_object() and !own.empty(); });
  return says != seasons->end() and is_static_file(*says);
}

/// The bindings of <code>set</code> for one season, or for all year, in the shape gft has them in
Json save_bindings(const AnimationSet& set, const Name& season)
{
  Json animations = Json::object();
  for (const AnimationBinding& binding : set.bindings)
  {
    if (binding.season != season)
    {
      continue;
    }
    const JsonString action{binding.action.view()};
    if (set.kind == AnimationKind::kStatic)
    {
      save_entry(animations[action], binding.entry);
      continue;
    }
    // One object per action, however many directions it binds -- including an action lvl does not
    // know, which is kept as the file had it
    if (animations.find(action) == animations.end())
    {
      animations[action] = Json::object();
    }
    save_entry(animations[action][JsonString{binding.direction.view()}], binding.entry);
  }
  return animations;
}

void load_bindings(json::Reader& r, const Json& animations, AnimationSet& set, std::string_view season)
{
  const auto bind = [&](std::string_view action, std::string_view direction, const Json& value) {
    AnimationEntry entry;
    if (
      load_entry(r, value, entry, direction.empty() ? action : direction) and
      !set_binding(set, action, direction, entry, season))
    {
      r.fail("the set holds more than %zu bindings, or one with no action", kMaxAnimationBindings);
    }
  };
  for (auto itr = animations.begin(); itr != animations.end() and r.ok(); ++itr)
  {
    const std::string_view action{itr.key()};
    const Json& value = itr.value();
    if (value.is_null())
    {
      continue;
    }
    if (set.kind == AnimationKind::kStatic)
    {
      bind(action, {}, value);
      continue;
    }
    if (!r.object(value, action))
    {
      return;
    }
    for (auto dir = value.begin(); dir != value.end() and r.ok(); ++dir)
    {
      if (!dir.value().is_null())
      {
        bind(action, std::string_view{dir.key()}, dir.value());
      }
    }
  }
}

/**
 * @brief The part's name: its file name with every extension taken off
 *
 * gft's format carries no name, so the file is where one comes from -- "red.sprite.json" and gft's
 * own "front_movement.json" both give what the project lists. That is also what makes reading a
 * file twice replace the part rather than leave two of it.
 */
Name name_from_file(const char* path)
{
  std::string_view name = project::stem(path);
  while (true)
  {
    const std::string_view shorter = project::stem(name);
    if (shorter.size() == name.size())
    {
      return Name{name};
    }
    name = shorter;
  }
}

}  // namespace

// -------------------------------------------------------------------------------------------------
// Sprite sheets
// -------------------------------------------------------------------------------------------------

Status save_sprite_sheet_json(const char* path, const project::Project& project, std::size_t index, IoContext& ctx)
{
  const SpriteSheet& sheet = project.sprites[index];
  return write_document(path, ctx, [&](Json& j) {
    j = Json::object();
    json::write(j, "atlas", sheet.atlas);
    if (!sheet.accumulation_mask.empty())
    {
      json::write(j, "accumulation_mask", sheet.accumulation_mask);
    }
    // The one key lvl adds to gft's format; gft reads only "atlas" and the items of "sequences",
    // so it is invisible to the game (see kSpriteSheetVersion)
    j["version"] = kSpriteSheetVersion;
    Json sequences = Json::object();
    for (const SpriteSequence& sequence : sheet.sequences)
    {
      Json groups = Json::array();
      const std::size_t last = std::min<std::size_t>(sequence.first + sequence.count, sheet.groups.size());
      for (std::size_t g = std::min<std::size_t>(sequence.first, sheet.groups.size()); g < last; ++g)
      {
        Json group;
        save_group(group, sheet.groups[g], sheet);
        groups.push_back(std::move(group));
      }
      sequences[JsonString{sequence.name.view()}] = std::move(groups);
    }
    j["sequences"] = std::move(sequences);
  });
}

Status load_sprite_sheet_json(const char* path, project::Project& project, IoContext& ctx, std::size_t& index)
{
  index = project::kNoSpriteSheet;
  // gft's format carries no name, so the file's own name is the sheet's: reading one twice replaces
  // it rather than leaving two, exactly as a rule-set or scatter file does
  const Name name = name_from_file(path);
  std::size_t at = project::kNoSpriteSheet;
  Status status = read_document(path, ctx, [&](json::Reader& r, const Json& j) {
    if (!r.object(j, "sprite sheet"))
    {
      return;
    }
    const auto sequences = j.find("sequences");
    if (sequences == j.end() or !r.object(*sequences, "sequences"))
    {
      if (r.ok())
      {
        r.fail("not a sprite sheet: no 'sequences'");
      }
      return;
    }
    at = project::intern_sprite_sheet(project, name.view());
    if (at == project::kNoSpriteSheet)
    {
      r.fail("the project already holds %zu sprite sheets", project::kMaxSpriteSheets);
      return;
    }
    SpriteSheet& sheet = project.sprites[at];
    r.get(j, "atlas", sheet.atlas);
    r.get_optional(j, "accumulation_mask", sheet.accumulation_mask);
    // No "version" is version 0 -- one of gft's own sheets, or one a person wrote
    sheet.version = kUnversionedSpriteSheet;
    r.get_optional(j, "version", sheet.version);
    if (sheet.version > kSpriteSheetVersion)
    {
      // Read as best this build can rather than refused: the sequences are what matter and a later
      // shape is far more likely to have appended something than to have moved what is here
      LVL_LOG_WARN() << "'" << path << "' was written by a later lvl (sprite sheet version " << sheet.version
                     << ", this build writes " << kSpriteSheetVersion
                     << "); reading it as far as this build understands it";
    }
    for (auto itr = sequences->begin(); itr != sequences->end() and r.ok(); ++itr)
    {
      const std::string_view key{itr.key()};
      if (!r.array(itr.value(), key))
      {
        return;
      }
      if (sheet.sequences.size() >= kMaxSpriteSequences)
      {
        r.fail("'%s' holds more than %zu sequences", path, kMaxSpriteSequences);
        return;
      }
      SpriteSequence sequence;
      sequence.name.assign(key);
      sequence.first = static_cast<std::uint32_t>(sheet.groups.size());
      for (const auto& element : itr.value())
      {
        if (sheet.groups.size() >= kMaxFrameGroups)
        {
          r.fail("'%s' holds more than %zu frame groups", path, kMaxFrameGroups);
          return;
        }
        FrameGroup group;
        if (!load_group(r, element, group, sheet))
        {
          return;
        }
        sheet.groups.push_back(group);
      }
      sequence.count = static_cast<std::uint32_t>(sheet.groups.size()) - sequence.first;
      if (sequence.count == 0)
      {
        r.fail("sequence '%.*s' holds no frames", static_cast<int>(key.size()), key.data());
        return;
      }
      sheet.sequences.push_back(sequence);
    }
  });
  if (!status.ok)
  {
    return status;
  }
  // The tables are written packed; the backstop is for a file that says otherwise
  if (const std::size_t dropped = validate_sequences(project.sprites[at]); dropped > 0)
  {
    LVL_LOG_WARN() << path << ": the sequences do not pack the sheet's frame table; all " << dropped << " dropped";
  }
  // Brought up to the current shape AFTER validation, so a migration step only ever sees a sheet
  // whose tables already pack. Nothing moves today; the hook is what a later shape change goes in.
  if (migrate_sprite_sheet(project.sprites[at]))
  {
    LVL_LOG_INFO() << path << ": migrated to sprite sheet version " << kSpriteSheetVersion
                   << "; saving it will write the new shape";
  }
  index = at;
  return Status::okay();
}

// -------------------------------------------------------------------------------------------------
// Animation sets
// -------------------------------------------------------------------------------------------------

Status save_animation_set_json(const char* path, const project::Project& project, std::size_t index, IoContext& ctx)
{
  const AnimationSet& set = project.animations[index];
  return write_document(path, ctx, [&](Json& j) {
    j = Json::object();
    if (set.has_preview)
    {
      save_entry(j["preview"], set.preview);
    }
    j["animations"] = save_bindings(set, Name{});
    for (const AnimationBinding& binding : set.bindings)
    {
      if (binding.season.empty())
      {
        continue;
      }
      // Written with the first binding of each season, all of its others with it
      Json& seasons = j["seasons"];
      if (const JsonString season{binding.season.view()}; seasons.find(season) == seasons.end())
      {
        seasons[season] = save_bindings(set, binding.season);
      }
    }
  });
}

Status load_animation_set_json(const char* path, project::Project& project, IoContext& ctx, std::size_t& index)
{
  index = project::kNoAnimationSet;
  const Name name = name_from_file(path);
  std::size_t at = project::kNoAnimationSet;
  Status status = read_document(path, ctx, [&](json::Reader& r, const Json& j) {
    if (!r.object(j, "animation set"))
    {
      return;
    }
    const auto animations = j.find("animations");
    if (animations == j.end() or !r.object(*animations, "animations"))
    {
      if (r.ok())
      {
        r.fail("not an animation set: no 'animations'");
      }
      return;
    }
    const auto seasons = j.find("seasons");
    if (seasons != j.end() and !r.object(*seasons, "seasons"))
    {
      return;
    }
    at = project::intern_animation_set(project, name.view());
    if (at == project::kNoAnimationSet)
    {
      r.fail("the project already holds %zu animation sets", project::kMaxAnimationSets);
      return;
    }
    AnimationSet& set = project.animations[at];
    set.kind = is_static_file(*animations, seasons == j.end() ? nullptr : &*seasons) ? AnimationKind::kStatic
                                                                                     : AnimationKind::kObject;
    if (const auto preview = j.find("preview"); preview != j.end())
    {
      set.has_preview = load_entry(r, *preview, set.preview, "preview");
    }
    load_bindings(r, *animations, set, {});
    if (seasons == j.end())
    {
      return;
    }
    for (auto itr = seasons->begin(); itr != seasons->end() and r.ok(); ++itr)
    {
      const std::string_view season{itr.key()};
      if (season.empty() or season.size() > Name::capacity())
      {
        r.fail("'seasons' has one whose name is empty or too long");
      }
      else if (r.object(itr.value(), season))
      {
        load_bindings(r, itr.value(), set, season);
      }
    }
  });
  if (!status.ok)
  {
    return status;
  }
  index = at;
  return Status::okay();
}

}  // namespace lvl::level::io
