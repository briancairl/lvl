/**
 * @copyright 2026-present Brian Cairl
 *
 * @file io_game_object.cpp
 *
 * A project's game objects, read and written as gft's own config has them.
 *
 * Like the sprite sheets and animation sets (io_sprite.cpp) this is gft's format and not an lvl one:
 * no "format" key, and no binary counterpart, since gft reads only JSON.
 *
 * @code
 * {
 *   "objects": {
 *     "player": {"type": "Player", "world": "forest", "animations": "red",
 *                "position": {"linear": {"x": 144, "y": 72}, "angular": 0}, "equipment": ["lamp"], ...}
 *   },
 *   "statics": {"chest_0": {"type": "Chest", "action": "Inactive", "items": ["potion"], ...}},
 *   "light_emitters": {"torch": {"world": "forest", "position": {"x": 38, "y": 40}, "radius": 48, "intensity": 1}}
 * }
 * @endcode
 *
 * These are the sections of gft's root.json, so the same reader brings the objects of an existing
 * game config into a project. There the lights are one level down, under "scene".
 *
 * There may be thousands of them (a forest is a static for every tree), so they are read and written one
 * at a time: neither ever has the whole file as a DOM. Statics and lights are written a line each, which
 * keeps a forest's file and its diffs to a line a tree. "group" is lvl's own, the folder the editor lists
 * one in; the game ignores it.
 */

// C++ Standard Library
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numeric>
#include <string_view>

// LVL
#include "io_common.hpp"
#include "lvl/core/file.hpp"
#include "lvl/core/logging.hpp"
#include "lvl/level/game_object.hpp"
#include "lvl/project/game_objects.hpp"
#include "lvl/project/project.hpp"

namespace lvl::level::io
{
namespace
{

/// The section of the file each kind is in, by kind
constexpr std::array<std::string_view, 3> kSections = {"objects", "statics", "light_emitters"};

/// As many as the kind with the most of them has; the others' lists end in empty ones
constexpr std::size_t kMostKeys = 19;

/// The keys lvl reads for each kind; anything else is kept as it was (GameObject::extra)
constexpr std::array<std::string_view, kMostKeys> kObjectKeys = {
  "type",
  "world",
  "animations",
  "label",
  "material",
  "spawn",
  "position",
  "velocity",
  "health",
  "stamina",
  "properties",
  "attributes",
  "light_emitter",
  "speed_profile",
  "equipment",
  "path",
  "dialogue",
  "behavior",
  "group"};
constexpr std::array<std::string_view, kMostKeys> kStaticKeys = {
  "type",
  "world",
  "animations",
  "label",
  "material",
  "spawn",
  "position",
  "action",
  "description",
  "status_applied",
  "items",
  "group"};
constexpr std::array<std::string_view, kMostKeys> kLightKeys =
  {"world", "position", "radius", "intensity", "flicker", "group"};

const std::array<std::string_view, kMostKeys>& keys_of(GameObjectKind kind)
{
  switch (kind)
  {
  case GameObjectKind::kObject:
    break;
  case GameObjectKind::kStatic:
    return kStaticKeys;
  case GameObjectKind::kLight:
    return kLightKeys;
  }
  return kObjectKeys;
}

// -------------------------------------------------------------------------------------------------
// Reading
// -------------------------------------------------------------------------------------------------

/**
 * @brief Reads a count that gft holds as an integer but a person may have written as "30.0"
 *
 * gft's own config does, and its JSON library truncates one into the integer, so this does too.
 */
template <typename T> void get_count(json::Reader& r, const Json& j, std::string_view key, T& out)
{
  const auto itr = j.find(key);
  if (!r.ok() or itr == j.end())
  {
    return;
  }
  if (!itr->is_number_float())
  {
    r.convert(*itr, out, key);
    return;
  }
  const double value = itr->template get<double>();
  if (!(value >= 0.0 and value <= static_cast<double>(std::numeric_limits<T>::max())))
  {
    r.fail("'%.*s' is out of range", static_cast<int>(key.size()), key.data());
    return;
  }
  out = static_cast<T>(value);
}

/// Calls <code>fn(const Json&)</code> with member <code>key</code>, if there is one and it is an object
template <typename Fn> void with_block(json::Reader& r, const Json& j, std::string_view key, Fn&& fn)
{
  const auto itr = j.find(key);
  if (r.ok() and itr != j.end() and !itr->is_null() and r.object(*itr, key))
  {
    fn(*itr);
  }
}

/// A string the object shares with others, kept by <code>project</code> (see project::intern_text)
bool keep_text(json::Reader& r, project::Project& project, std::string_view text, Text& out)
{
  // How much text a file has is the user's to say, so running out of room for it is no assert
  if (!project::can_intern_text(project, text.size()))
  {
    return r.fail("the project has no memory left for its text");
  }
  out = project::intern_text(project, text);
  return true;
}

bool convert_text(
  json::Reader& r,
  const Json& value,
  std::string_view key,
  std::size_t longest,
  project::Project& project,
  Text& out)
{
  if (!value.is_string())
  {
    return r.fail("'%.*s': expected a string", static_cast<int>(key.size()), key.data());
  }
  const std::string_view text{value.get_ref<const JsonString&>()};
  if (text.size() > longest or text.find('\0') != std::string_view::npos)
  {
    return r.fail("'%.*s' is more than %zu characters", static_cast<int>(key.size()), key.data(), longest);
  }
  return keep_text(r, project, text, out);
}

/// A shared string that may also be missing or null
void get_text(
  json::Reader& r,
  const Json& j,
  std::string_view key,
  std::size_t longest,
  project::Project& project,
  Text& out)
{
  if (const auto itr = j.find(key); r.ok() and itr != j.end() and !itr->is_null())
  {
    convert_text(r, *itr, key, longest, project, out);
  }
}

/// A string member that may also be missing or null
template <std::size_t N> void get_text(json::Reader& r, const Json& j, std::string_view key, FixedString<N>& out)
{
  if (const auto itr = j.find(key); r.ok() and itr != j.end() and !itr->is_null())
  {
    r.convert(*itr, out, key);
  }
}

/// gft's Position and Velocity: a linear part and an angular one
void load_motion(json::Reader& r, const Json& j, float& x, float& y, float& angular)
{
  with_block(r, j, "linear", [&](const Json& linear) {
    r.get_optional(linear, "x", x);
    r.get_optional(linear, "y", y);
  });
  r.get_optional(j, "angular", angular);
}

template <std::size_t N>
void load_amounts(
  json::Reader& r,
  const Json& j,
  const std::array<std::string_view, N>& names,
  std::array<std::uint8_t, N>& out)
{
  for (std::size_t i = 0; i < N; ++i)
  {
    get_count(r, j, names[i], out[i]);
  }
}

/// True for a key the model holds; an inline "animations" is not one, since the model holds a name
bool is_known(GameObjectKind kind, std::string_view key, const Json& value)
{
  const auto& keys = keys_of(kind);
  return !key.empty() and std::find(keys.begin(), keys.end(), key) != keys.end() and
    !(key == "animations" and value.is_object());
}

/// The names under <code>key</code> of what an object carries or a static holds
///
/// More than it has slots for is kept, and is for check_game_object to say.
void load_carried(json::Reader& r, const Json& j, const char* key, project::Project& project, GameObject& out)
{
  const auto list = j.find(key);
  if (!r.ok() or list == j.end() or list->is_null() or !r.array(*list, key))
  {
    return;
  }
  for (const Json& element : *list)
  {
    Text child;
    if (!convert_text(r, element, key, Name::kMaxLength, project, child))
    {
      return;
    }
    if (!insert_equipment(out, child))
    {
      r.fail("more than %zu things in '%s'", kMaxEquipment, key);
      return;
    }
  }
}

/// One dialogue, which is with whoever the player plays, or one by the name of each that it is with
void load_dialogues(json::Reader& r, const Json& j, project::Project& project, GameObject& out)
{
  const auto itr = j.find("dialogue");
  if (!r.ok() or itr == j.end() or itr->is_null())
  {
    return;
  }
  DialogueList list;
  const auto add = [&](std::string_view with, const Json& file) {
    // What they are put together with cannot be part of a name
    if (!file.is_string() or with.find_first_of("\t\n") != std::string_view::npos)
    {
      return r.fail("'dialogue' is a file, or a file by the name of each it is with");
    }
    if (list.count == kMaxObjectDialogues)
    {
      return r.fail("more than %zu in 'dialogue'", kMaxObjectDialogues);
    }
    DialogueList::Entry& entry = list.entries[list.count++];
    return (entry.with.assign(with) and entry.file.assign(std::string_view{file.get_ref<const JsonString&>()})) or
      r.fail("'dialogue' has a name or a path that is too long");
  };
  if (itr->is_object())
  {
    for (auto each = itr->begin(); each != itr->end(); ++each)
    {
      if (!add(std::string_view{each.key()}, each.value()))
      {
        return;
      }
    }
  }
  else if (!add({}, *itr))
  {
    return;
  }
  keep_text(r, project, pack_dialogues(list).view(), out.dialogues);
}

void load_object_blocks(json::Reader& r, const Json& j, project::Project& project, GameObject& out)
{
  with_block(r, j, "velocity", [&](const Json& b) {
    VelocityData& v = out.velocity.emplace();
    load_motion(r, b, v.x, v.y, v.angular);
  });
  with_block(r, j, "health", [&](const Json& b) {
    HealthData& v = out.health.emplace();
    get_count(r, b, "value", v.value);
    get_count(r, b, "total", v.total);
  });
  with_block(r, j, "stamina", [&](const Json& b) {
    StaminaData& v = out.stamina.emplace();
    get_count(r, b, "used", v.used);
    get_count(r, b, "total", v.total);
    get_count(r, b, "cooling", v.cooling);
    get_count(r, b, "use_rate", v.use_rate);
    get_count(r, b, "cooling_rate", v.cooling_rate);
  });
  with_block(r, j, "properties", [&](const Json& b) {
    PhysicalData& v = out.physical.emplace();
    get_count(r, b, "mass", v.mass);
    get_count(r, b, "inertia", v.inertia);
  });
  with_block(r, j, "attributes", [&](const Json& b) {
    AttributeData& v = out.attributes.emplace();
    with_block(r, b, "resistances", [&](const Json& rs) { load_amounts(r, rs, kResistanceNames, v.resistances); });
    r.get_optional(b, "speed_bonus", v.speed_bonus);
    get_count(r, b, "bonus_equipment_slots", v.bonus_equipment_slots);
  });
  with_block(r, j, "light_emitter", [&](const Json& b) {
    // gft's defaults for a block that leaves one out, which are not a new light's
    LightData& v = out.light.emplace(LightData{.radius = 0.0F, .intensity = 1.0F});
    r.get_optional(b, "radius", v.radius);
    r.get_optional(b, "intensity", v.intensity);
    r.get_optional(b, "flicker", v.flicker);
  });
  with_block(r, j, "speed_profile", [&](const Json& b) {
    SpeedData& v = out.speed.emplace();
    r.get_optional(b, "slow_speed", v.slow_speed);
    r.get_optional(b, "move_speed", v.move_speed);
    r.get_optional(b, "fast_speed", v.fast_speed);
  });
  with_block(r, j, "path", [&](const Json& b) {
    get_text(r, b, "name", Name::kMaxLength, project, out.path);
    r.get_optional(b, "repeat", out.path_repeat);
  });
  load_dialogues(r, j, project, out);
  get_text(r, j, "behavior", Path::kMaxLength, project, out.behavior);
  load_carried(r, j, "equipment", project, out);
}

void load_static_blocks(json::Reader& r, const Json& j, project::Project& project, GameObject& out)
{
  get_text(r, j, "action", kMaxObjectWord, project, out.action);
  get_text(r, j, "description", kMaxObjectDescription, project, out.description);
  with_block(r, j, "status_applied", [&](const Json& b) {
    StatusData& v = out.status_applied.emplace();
    get_count(r, b, "chargeup", v.chargeup);
    with_block(r, b, "effects", [&](const Json& e) { load_amounts(r, e, kStatusNames, v.effects); });
  });
  load_carried(r, j, "items", project, out);
}

/// Keeps what the file says of this one that lvl does not read, as compact JSON
void keep_unknown(json::Reader& r, const Json& j, GameObjectKind kind, project::Project& project, Text& out)
{
  Json extra = Json::object();
  for (auto itr = j.begin(); itr != j.end(); ++itr)
  {
    if (!is_known(kind, std::string_view{itr.key()}, itr.value()))
    {
      extra[itr.key()] = itr.value();
    }
  }
  if (r.ok() and !extra.empty())
  {
    const JsonString text = json::dump(extra, -1);
    keep_text(r, project, std::string_view{text.data(), text.size()}, out);
  }
}

bool load_game_object(
  json::Reader& r,
  const Json& j,
  GameObjectKind kind,
  std::string_view name,
  project::Project& project,
  GameObject& out)
{
  out = GameObject{};
  out.kind = kind;
  if (name.empty())
  {
    return r.fail("an entry with no name");
  }
  if (!out.name.assign(name))
  {
    return r.fail("a name longer than %zu characters", Name::kMaxLength);
  }
  if (!r.object(j, name))
  {
    return false;
  }
  get_text(r, j, "world", out.level);
  get_text(r, j, "group", kMaxObjectWord, project, out.group);
  keep_unknown(r, j, kind, project, out.extra);
  if (kind == GameObjectKind::kLight)
  {
    LightData& light = out.light.emplace();
    with_block(r, j, "position", [&](const Json& b) {
      r.get_optional(b, "x", out.x);
      r.get_optional(b, "y", out.y);
    });
    r.get_optional(j, "radius", light.radius);
    r.get_optional(j, "intensity", light.intensity);
    r.get_optional(j, "flicker", light.flicker);
    return r.ok();
  }
  get_text(r, j, "type", kMaxObjectWord, project, out.type);
  if (const auto animations = j.find("animations"); animations != j.end() and !animations->is_object())
  {
    get_text(r, j, "animations", kMaxObjectAnimations, project, out.animations);
  }
  get_text(r, j, "label", kMaxObjectLabel, project, out.label);
  get_text(r, j, "material", kMaxObjectWord, project, out.material);
  get_text(r, j, "spawn", kMaxObjectWord, project, out.spawn);
  with_block(r, j, "position", [&](const Json& b) { load_motion(r, b, out.x, out.y, out.angle); });
  if (kind == GameObjectKind::kObject)
  {
    load_object_blocks(r, j, project, out);
  }
  else
  {
    load_static_blocks(r, j, project, out);
  }
  return r.ok();
}

/**
 * @brief Walks the members of a JSON object's text without building it
 *
 * A project may have thousands of objects, and a DOM of them all at once would be many times their
 * text. So the file is split up here, and each object is then parsed on its own.
 */
class Members
{
public:
  explicit Members(std::string_view object) : text_{object} {}

  /// The next member, its key with the quotes still on; false at the end, or where the text is wrong
  bool next(std::string_view& key, std::string_view& value)
  {
    skip_space();
    if (at_ == 0 or !open_)
    {
      if (!take('{'))
      {
        return false;
      }
      open_ = true;
      skip_space();
      if (take('}'))
      {
        return finish();
      }
    }
    else if (take('}'))
    {
      return finish();
    }
    else if (!take(','))
    {
      return false;
    }
    skip_space();
    const std::size_t key_begin = at_;
    if (at_ >= text_.size() or text_[at_] != '"' or !skip_value())
    {
      return false;
    }
    key = text_.substr(key_begin, at_ - key_begin);
    skip_space();
    if (!take(':'))
    {
      return false;
    }
    skip_space();
    const std::size_t value_begin = at_;
    if (!skip_value())
    {
      return false;
    }
    value = text_.substr(value_begin, at_ - value_begin);
    return !value.empty();
  }

  /// Whether it was walked to its end, with nothing but space after it
  [[nodiscard]] bool finished() const { return finished_; }

private:
  void skip_space()
  {
    const std::size_t to = text_.find_first_not_of(" \n\r\t", at_);
    at_ = (to == std::string_view::npos) ? text_.size() : to;
  }

  bool take(char c)
  {
    if (at_ < text_.size() and text_[at_] == c)
    {
      ++at_;
      return true;
    }
    return false;
  }

  bool finish()
  {
    skip_space();
    finished_ = at_ == text_.size();
    return false;
  }

  /// Past the value at the cursor, going by strings and brackets alone; the parser judges the rest
  bool skip_value()
  {
    int depth = 0;
    for (; at_ < text_.size(); ++at_)
    {
      const char c = text_[at_];
      if (c == '"')
      {
        for (++at_; at_ < text_.size() and text_[at_] != '"'; ++at_)
        {
          at_ += static_cast<std::size_t>(text_[at_] == '\\');
        }
        if (at_ >= text_.size())
        {
          return false;
        }
      }
      else if (c == '{' or c == '[')
      {
        ++depth;
        continue;
      }
      else if (depth == 0 and (c == ',' or c == '}' or c == ']' or c == ':'))
      {
        return true;
      }
      else if (c == '}' or c == ']')
      {
        --depth;
      }
      if (depth == 0 and (c == '"' or c == '}' or c == ']'))
      {
        ++at_;
        return true;
      }
    }
    return depth == 0;
  }

  std::string_view text_;
  std::size_t at_ = 0;
  bool open_ = false;
  bool finished_ = false;
};

/// The text of each kind's section in <code>file</code>, empty where it has none
Status find_sections(std::string_view file, std::array<std::string_view, 3>& out)
{
  std::string_view scene;
  const auto collect = [&out](std::string_view text, std::string_view* nested) {
    std::string_view key;
    std::string_view value;
    Members members{text};
    while (members.next(key, value))
    {
      key = key.substr(1, key.size() - 2);
      const auto section = std::find(kSections.begin(), kSections.end(), key);
      if (section != kSections.end() and (nested != nullptr or key == kSections.back()))
      {
        out[static_cast<std::size_t>(section - kSections.begin())] = value;
      }
      else if (nested != nullptr and key == "scene")
      {
        *nested = value;
      }
    }
    return members.finished();
  };
  if (!collect(file, &scene))
  {
    return Status::error("not a JSON object of game objects");
  }
  // gft's root.json keeps its lights with the scene
  if (out.back().empty() and !scene.empty() and scene.front() == '{' and !collect(scene, nullptr))
  {
    return Status::error("invalid JSON in 'scene'");
  }
  return Status::okay();
}

/// Calls <code>fn(name, const Json&)</code> for each object of a section, parsing one at a time
template <typename Fn> void for_each_entry(json::Reader& r, std::string_view section, Fn&& fn)
{
  std::string_view key;
  std::string_view value;
  Members members{section};
  while (r.ok() and members.next(key, value))
  {
    json::Scope scope;
    Json name;
    Json j;
    Status parsed = json::parse(key, name);
    parsed = parsed.ok ? json::parse(value, j) : parsed;
    if (!parsed.ok)
    {
      r.fail("%.*s: %s", static_cast<int>(std::min<std::size_t>(key.size(), 80)), key.data(), parsed.message.c_str());
      return;
    }
    fn(std::string_view{name.get_ref<const JsonString&>()}, j);
  }
  if (r.ok() and !members.finished())
  {
    r.fail("invalid JSON");
  }
}

// -------------------------------------------------------------------------------------------------
// Writing
// -------------------------------------------------------------------------------------------------

void save_text(Json& j, std::string_view key, std::string_view value)
{
  if (!value.empty())
  {
    j[JsonString{key}] = JsonString{value};
  }
}

Json motion(float x, float y, float angular)
{
  Json linear = Json::object();
  json::write(linear, "x", x);
  json::write(linear, "y", y);
  Json out = Json::object();
  out["linear"] = std::move(linear);
  json::write(out, "angular", angular);
  return out;
}

template <std::size_t N>
Json amounts(const std::array<std::string_view, N>& names, const std::array<std::uint8_t, N>& values)
{
  Json out = Json::object();
  for (std::size_t i = 0; i < N; ++i)
  {
    json::write(out, names[i], values[i]);
  }
  return out;
}

/// A light's fields, the same on its own as on an object; a steady one says nothing of flickering
void save_light(Json& j, const LightData& light)
{
  json::write(j, "radius", light.radius);
  json::write(j, "intensity", light.intensity);
  if (light.flicker != 0.0F)
  {
    json::write(j, "flicker", light.flicker);
  }
}

/// What an object carries or a static holds, left out where that is nothing
void save_carried(Json& j, std::string_view key, const GameObject& object)
{
  if (object.equipment_count == 0)
  {
    return;
  }
  Json list = Json::array();
  for (std::size_t i = 0; i < object.equipment_count; ++i)
  {
    list.push_back(Json(JsonString{object.equipment[i].view()}));
  }
  j[JsonString{key}] = std::move(list);
}

void save_object_blocks(Json& j, const GameObject& object)
{
  if (object.velocity.has_value())
  {
    j["velocity"] = motion(object.velocity->x, object.velocity->y, object.velocity->angular);
  }
  if (object.health.has_value())
  {
    Json b = Json::object();
    json::write(b, "value", object.health->value);
    json::write(b, "total", object.health->total);
    j["health"] = std::move(b);
  }
  if (object.stamina.has_value())
  {
    Json b = Json::object();
    json::write(b, "used", object.stamina->used);
    json::write(b, "total", object.stamina->total);
    json::write(b, "cooling", object.stamina->cooling);
    json::write(b, "use_rate", object.stamina->use_rate);
    json::write(b, "cooling_rate", object.stamina->cooling_rate);
    j["stamina"] = std::move(b);
  }
  if (object.physical.has_value())
  {
    Json b = Json::object();
    json::write(b, "mass", object.physical->mass);
    json::write(b, "inertia", object.physical->inertia);
    j["properties"] = std::move(b);
  }
  if (object.attributes.has_value())
  {
    Json b = Json::object();
    b["resistances"] = amounts(kResistanceNames, object.attributes->resistances);
    json::write(b, "speed_bonus", object.attributes->speed_bonus);
    json::write(b, "bonus_equipment_slots", object.attributes->bonus_equipment_slots);
    j["attributes"] = std::move(b);
  }
  if (object.light.has_value())
  {
    Json b = Json::object();
    save_light(b, *object.light);
    j["light_emitter"] = std::move(b);
  }
  if (object.speed.has_value())
  {
    Json b = Json::object();
    json::write(b, "slow_speed", object.speed->slow_speed);
    json::write(b, "move_speed", object.speed->move_speed);
    json::write(b, "fast_speed", object.speed->fast_speed);
    j["speed_profile"] = std::move(b);
  }
  if (!object.path.empty())
  {
    Json b = Json::object();
    save_text(b, "name", object.path);
    json::write(b, "repeat", object.path_repeat);
    j["path"] = std::move(b);
  }
  if (const DialogueList list = read_dialogues(object.dialogues.view()); list.count > 0)
  {
    if (list.count == 1 and list.entries[0].with.empty())
    {
      json::write(j, "dialogue", list.entries[0].file);
    }
    else
    {
      Json b = Json::object();
      for (const DialogueList::Entry& entry : list)
      {
        json::write(b, entry.with.view(), entry.file);
      }
      j["dialogue"] = std::move(b);
    }
  }
  save_text(j, "behavior", object.behavior);
  save_carried(j, "equipment", object);
}

void save_game_object(Json& j, const project::Project& project, std::size_t index)
{
  const GameObject& object = project.game_objects[index];
  j = Json::object();
  if (!object.extra.empty())
  {
    // Parsed when it was read, so it parses now
    const Status s = json::parse(object.extra.view(), j);
    LVL_ASSERT_TRUE(s.ok) << s.message;
  }
  // What something carries is wherever its carrier is, whatever level it was last put down in
  const Name& level = project.game_objects[project::root_of(project, index)].level;
  save_text(j, "world", level);
  save_text(j, "group", object.group);
  if (object.kind == GameObjectKind::kLight)
  {
    const LightData light = object.light.value_or(LightData{});
    Json position = Json::object();
    json::write(position, "x", object.x);
    json::write(position, "y", object.y);
    j["position"] = std::move(position);
    save_light(j, light);
    return;
  }
  save_text(j, "type", object.type);
  save_text(j, "animations", object.animations);
  save_text(j, "label", object.label);
  save_text(j, "material", object.material);
  save_text(j, "spawn", object.spawn);
  j["position"] = motion(object.x, object.y, object.angle);
  if (object.kind == GameObjectKind::kObject)
  {
    save_object_blocks(j, object);
    return;
  }
  save_text(j, "action", object.action);
  save_text(j, "description", object.description);
  if (object.status_applied.has_value())
  {
    Json b = Json::object();
    json::write(b, "chargeup", object.status_applied->chargeup);
    b["effects"] = amounts(kStatusNames, object.status_applied->effects);
    j["status_applied"] = std::move(b);
  }
  save_carried(j, "items", object);
}

}  // namespace

Status save_game_objects_json(const char* path, const project::Project& project, IoContext& ctx)
{
  return with_json(ctx.workers[0], [&](IoWorker&) {
    memory::Arena& arena = shared_arena(ctx);
    memory::Scope scratch{arena};
    const GameObjects& objects = project.game_objects;
    if (memory::available(arena) / sizeof(std::uint32_t) <= objects.size())
    {
      return Status::error("%s: not enough memory to sort %zu objects", path, objects.size());
    }
    // By name, so that where one is in the file does not depend on when it was added
    auto order = memory::make_vector<std::uint32_t>(arena);
    order.resize(objects.size());
    std::iota(order.begin(), order.end(), 0U);
    std::sort(order.begin(), order.end(), [&objects](std::uint32_t a, std::uint32_t b) {
      return objects[a].name < objects[b].name;
    });

    file::Writer out;
    LVL_RETURN_IF_ERROR(out.open(path));
    out.write("{");
    for (const GameObjectKind kind : {GameObjectKind::kLight, GameObjectKind::kObject, GameObjectKind::kStatic})
    {
      out.write((kind == GameObjectKind::kLight) ? "\n  \"" : ",\n  \"");
      out.write(kSections[static_cast<std::size_t>(kind)]);
      out.write("\": {");
      bool any = false;
      for (const std::uint32_t index : order)
      {
        if (objects[index].kind != kind)
        {
          continue;
        }
        // One at a time: a DOM of thousands of trees is many times what they come to as text
        json::Scope scope;
        Json j;
        save_game_object(j, project, index);
        out.write(any ? ",\n    " : "\n    ");
        any = true;
        const JsonString name = json::dump(Json(JsonString{objects[index].name.view()}), -1);
        out.write(std::string_view{name.data(), name.size()});
        out.write(": ");
        // A character is worth reading over many lines; ten thousand trees are not
        const JsonString text = json::dump(j, (kind == GameObjectKind::kObject) ? 2 : -1);
        std::string_view rest{text.data(), text.size()};
        for (std::size_t end = rest.find('\n'); end != std::string_view::npos; end = rest.find('\n'))
        {
          out.write(rest.substr(0, end + 1));
          out.write("    ");
          rest.remove_prefix(end + 1);
        }
        out.write(rest);
      }
      out.write(any ? "\n  }" : "}");
    }
    out.write("\n}");
    return out.commit();
  });
}

Status
load_game_objects_json(const char* path, project::Project& project, IoContext& ctx, project::GameObjectImport& imported)
{
  imported = project::GameObjectImport{};
  return with_json(ctx.workers[0], [&](IoWorker&) {
    memory::Arena& arena = shared_arena(ctx);
    memory::Scope scratch{arena};
    char* data = nullptr;
    std::size_t size = 0;
    LVL_RETURN_IF_ERROR(file::read(path, arena, data, size));
    std::string_view file{data, size};
    if (file.starts_with("\xEF\xBB\xBF"))
    {
      file.remove_prefix(3);
    }
    std::array<std::string_view, 3> sections;
    if (const Status s = find_sections(file, sections); !s.ok)
    {
      return Status::error("%s: %s", path, s.message.c_str());
    }

    json::Reader r;
    // Read through once before anything is put in the project, which may be the open one: a file that
    // is wrong half-way down must leave it as it was
    std::size_t found = 0;
    std::size_t added = 0;
    for (const bool commit : {false, true})
    {
      for (std::size_t k = 0; k < kSections.size() and r.ok(); ++k)
      {
        const auto kind = static_cast<GameObjectKind>(k);
        if (sections[k].empty())
        {
          continue;
        }
        if (sections[k].front() != '{')
        {
          r.fail("'%s' must be an object", kSections[k].data());
          break;
        }
        ++found;
        for_each_entry(r, sections[k], [&](std::string_view name, const Json& j) {
          GameObject object;
          if (!load_game_object(r, j, kind, name, project, object))
          {
            const FixedString<512> why = r.status.message;
            r.status = Status::error(
              "%s '%.*s': %s", enum_name(kind).data(), static_cast<int>(name.size()), name.data(), why.c_str());
            return;
          }
          const std::size_t existing = project::find_game_object(project, kind, name);
          if (!commit)
          {
            added += static_cast<std::size_t>(existing == kNoGameObject);
            return;
          }
          if (existing != kNoGameObject)
          {
            project.game_objects[existing] = object;
            ++imported.replaced;
            return;
          }
          const std::size_t at = project::add_game_object(project, object, false);
          LVL_ASSERT_NE(at, kNoGameObject) << "room was made before anything was added";
          ++imported.added;
        });
      }
      if (r.ok() and found == 0)
      {
        r.fail("no 'objects', 'statics' or 'light_emitters' in it");
      }
      if (r.ok() and !commit)
      {
        if (project.game_objects.size() + added > kMaxGameObjects)
        {
          r.fail("a project holds at most %zu objects", kMaxGameObjects);
        }
        else if (!project::reserve_game_objects(project, added))
        {
          r.fail("not enough memory for %zu objects", added);
        }
      }
      if (!r.ok())
      {
        return Status::error("%s: %s", path, r.status.message.c_str());
      }
    }
    project::index_game_objects(project);
    project::adopt_animations(project);
    return Status::okay();
  });
}

}  // namespace lvl::level::io
