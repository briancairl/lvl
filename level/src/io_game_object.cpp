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
 *   "statics": {"door_0": {"type": "Portal", "action": "Inactive", ...}},
 *   "light_emitters": {"torch": {"world": "forest", "position": {"x": 38, "y": 40}, "radius": 48, "intensity": 1}}
 * }
 * @endcode
 *
 * These are the sections of gft's root.json, so the same reader brings the objects of an existing
 * game config into a project. There the lights are one level down, under "scene".
 */

// C++ Standard Library
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>

// LVL
#include "io_common.hpp"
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

/// The keys lvl reads for each kind; anything else is kept as it was (GameObject::extra)
constexpr std::array<std::string_view, 16> kObjectKeys = {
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
  ""};
constexpr std::array<std::string_view, 16> kStaticKeys = {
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
  "",
  "",
  "",
  "",
  "",
  ""};
constexpr std::array<std::string_view, 16> kLightKeys =
  {"world", "position", "radius", "intensity", "", "", "", "", "", "", "", "", "", "", "", ""};

const std::array<std::string_view, 16>& keys_of(GameObjectKind kind)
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

void load_object_blocks(json::Reader& r, const Json& j, GameObject& out)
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
  });
  with_block(r, j, "speed_profile", [&](const Json& b) {
    SpeedData& v = out.speed.emplace();
    r.get_optional(b, "slow_speed", v.slow_speed);
    r.get_optional(b, "move_speed", v.move_speed);
    r.get_optional(b, "fast_speed", v.fast_speed);
  });
  if (const auto list = j.find("equipment"); r.ok() and list != j.end() and !list->is_null())
  {
    if (!r.array(*list, "equipment"))
    {
      return;
    }
    for (const Json& element : *list)
    {
      Name child;
      if (!r.convert(element, child, "equipment"))
      {
        return;
      }
      if (!insert_equipment(out, child.view()))
      {
        r.fail("more than %zu things in 'equipment'", kMaxEquipment);
        return;
      }
    }
  }
}

void load_static_blocks(json::Reader& r, const Json& j, GameObject& out)
{
  get_text(r, j, "action", out.action);
  get_text(r, j, "description", out.description);
  with_block(r, j, "status_applied", [&](const Json& b) {
    StatusData& v = out.status_applied.emplace();
    get_count(r, b, "chargeup", v.chargeup);
    with_block(r, b, "effects", [&](const Json& e) { load_amounts(r, e, kStatusNames, v.effects); });
  });
}

bool load_game_object(json::Reader& r, const Json& j, GameObjectKind kind, std::string_view name, GameObject& out)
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
  if (kind == GameObjectKind::kLight)
  {
    LightData& light = out.light.emplace();
    with_block(r, j, "position", [&](const Json& b) {
      r.get_optional(b, "x", out.x);
      r.get_optional(b, "y", out.y);
    });
    r.get_optional(j, "radius", light.radius);
    r.get_optional(j, "intensity", light.intensity);
    return r.ok();
  }
  get_text(r, j, "type", out.type);
  if (const auto animations = j.find("animations"); animations != j.end() and !animations->is_object())
  {
    get_text(r, j, "animations", out.animations);
  }
  get_text(r, j, "label", out.label);
  get_text(r, j, "material", out.material);
  get_text(r, j, "spawn", out.spawn);
  with_block(r, j, "position", [&](const Json& b) { load_motion(r, b, out.x, out.y, out.angle); });
  if (kind == GameObjectKind::kObject)
  {
    load_object_blocks(r, j, out);
  }
  else
  {
    load_static_blocks(r, j, out);
  }
  return r.ok();
}

/// What the file says of this one that lvl does not read, as compact JSON in <code>arena</code>
std::string_view unknown_keys(const Json& j, GameObjectKind kind, memory::Arena& arena)
{
  Json extra = Json::object();
  for (auto itr = j.begin(); itr != j.end(); ++itr)
  {
    if (!is_known(kind, std::string_view{itr.key()}, itr.value()))
    {
      extra[itr.key()] = itr.value();
    }
  }
  if (extra.empty())
  {
    return {};
  }
  const JsonString text = json::dump(extra, -1);
  char* const out = memory::allocate<char>(arena, text.size());
  std::memcpy(out, text.data(), text.size());
  return std::string_view{out, text.size()};
}

/// The section of <code>j</code> holding <code>kind</code>, or nullptr
const Json* find_section(const Json& j, GameObjectKind kind)
{
  const std::string_view key = kSections[static_cast<std::size_t>(kind)];
  if (const auto itr = j.find(key); itr != j.end())
  {
    return &*itr;
  }
  if (kind == GameObjectKind::kLight)
  {
    // gft's root.json keeps its lights with the scene
    if (const auto scene = j.find("scene"); scene != j.end() and scene->is_object())
    {
      if (const auto itr = scene->find(key); itr != scene->end())
      {
        return &*itr;
      }
    }
  }
  return nullptr;
}

// -------------------------------------------------------------------------------------------------
// Writing
// -------------------------------------------------------------------------------------------------

template <std::size_t N> void save_text(Json& j, std::string_view key, const FixedString<N>& value)
{
  if (!value.empty())
  {
    json::write(j, key, value);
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
    json::write(b, "radius", object.light->radius);
    json::write(b, "intensity", object.light->intensity);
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
  if (object.equipment_count > 0)
  {
    Json list = Json::array();
    for (std::size_t i = 0; i < object.equipment_count; ++i)
    {
      list.push_back(Json(JsonString{object.equipment[i].view()}));
    }
    j["equipment"] = std::move(list);
  }
}

void save_game_object(Json& j, const project::Project& project, std::size_t index)
{
  const GameObject& object = project.game_objects[index];
  j = Json::object();
  if (!object.extra.empty())
  {
    // Parsed when it was read, so it parses now
    const Status s = json::parse(object.extra, j);
    LVL_ASSERT_TRUE(s.ok) << s.message;
  }
  // What something carries is wherever its carrier is, whatever level it was last put down in
  const Name& level = project.game_objects[project::root_of(project, index)].level;
  save_text(j, "world", level);
  if (object.kind == GameObjectKind::kLight)
  {
    const LightData light = object.light.value_or(LightData{});
    Json position = Json::object();
    json::write(position, "x", object.x);
    json::write(position, "y", object.y);
    j["position"] = std::move(position);
    json::write(j, "radius", light.radius);
    json::write(j, "intensity", light.intensity);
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
}

}  // namespace

Status save_game_objects_json(const char* path, const project::Project& project, IoContext& ctx)
{
  return write_document(path, ctx, [&](Json& j) {
    j = Json::object();
    for (const std::string_view section : kSections)
    {
      j[JsonString{section}] = Json::object();
    }
    for (std::size_t i = 0; i < project.game_objects.size(); ++i)
    {
      const GameObject& object = project.game_objects[i];
      Json element;
      save_game_object(element, project, i);
      j[JsonString{kSections[static_cast<std::size_t>(object.kind)]}][JsonString{object.name.view()}] =
        std::move(element);
    }
  });
}

Status
load_game_objects_json(const char* path, project::Project& project, IoContext& ctx, project::GameObjectImport& imported)
{
  imported = project::GameObjectImport{};
  const Status status = read_document(path, ctx, [&](json::Reader& r, const Json& j) {
    if (!r.object(j, "game objects"))
    {
      return;
    }
    // Read through once before anything is put in the project, which may be the open one: a file that
    // is wrong half-way down must leave it as it was
    std::size_t found = 0;
    std::size_t added = 0;
    for (const bool commit : {false, true})
    {
      for (std::size_t k = 0; k < kSections.size() and r.ok(); ++k)
      {
        const auto kind = static_cast<GameObjectKind>(k);
        const Json* const section = find_section(j, kind);
        if (section == nullptr or !r.object(*section, kSections[k]))
        {
          continue;
        }
        ++found;
        for (auto itr = section->begin(); itr != section->end() and r.ok(); ++itr)
        {
          const std::string_view name{itr.key()};
          GameObject object;
          if (!load_game_object(r, itr.value(), kind, name, object))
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
            continue;
          }
          object.extra = unknown_keys(itr.value(), kind, *project.arena);
          if (existing != kNoGameObject)
          {
            project.game_objects[existing] = object;
            ++imported.replaced;
            continue;
          }
          const std::size_t at = project::add_game_object(project, object);
          LVL_ASSERT_NE(at, kNoGameObject) << "counted before anything was added";
          ++imported.added;
        }
      }
      if (r.ok() and found == 0)
      {
        r.fail("no 'objects', 'statics' or 'light_emitters' in it");
      }
      if (r.ok() and project.game_objects.size() + added > kMaxGameObjects)
      {
        r.fail("a project holds at most %zu objects", kMaxGameObjects);
      }
      if (!r.ok())
      {
        return;
      }
      added = 0;
    }
  });
  if (status.ok)
  {
    project::adopt_animations(project);
  }
  return status;
}

}  // namespace lvl::level::io
