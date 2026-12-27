/**
 * @copyright 2026-present Brian Cairl
 *
 * @file game_objects.cpp
 */

// C++ Standard Library
#include <algorithm>
#include <cstdint>

// LVL
#include "lvl/core/format.hpp"
#include "lvl/core/logging.hpp"
#include "lvl/project/game_objects.hpp"
#include "lvl/project/paths.hpp"

namespace lvl::project
{
namespace
{

using level::GameObject;
using level::GameObjectKind;
using level::kNoGameObject;

/// Slot of <code>carrier</code> naming <code>child</code>, or <code>carrier.equipment_count</code>
std::size_t slot_of(const GameObject& carrier, std::string_view child)
{
  const auto begin = carrier.equipment.begin();
  return static_cast<std::size_t>(std::find(begin, begin + carrier.equipment_count, child) - begin);
}

/// Bonus slots the attributes of <code>index</code> and of everything it carries unlock between them
///
/// <code>budget</code> bounds the walk, since a hand-written file may have two objects carrying each other.
std::size_t bonus_slots(const Project& project, std::size_t index, std::size_t& budget)
{
  const GameObject& object = project.game_objects[index];
  std::size_t total = object.attributes.has_value() ? object.attributes->bonus_equipment_slots : 0;
  for (std::size_t i = 0; i < object.equipment_count and budget > 0; ++i)
  {
    // Spent before going down rather than after, or a cycle would never get to spend it
    --budget;
    const std::size_t child = find_game_object(project, GameObjectKind::kObject, object.equipment[i].view());
    if (child != kNoGameObject)
    {
      total += bonus_slots(project, child, budget);
    }
  }
  return total;
}

std::size_t bonus_slots(const Project& project, std::size_t index)
{
  std::size_t budget = level::kMaxGameObjects;
  return bonus_slots(project, index, budget);
}

/// Copies where <code>from</code> stands onto <code>to</code>
void place_at(GameObject& to, const GameObject& from)
{
  to.level = from.level;
  to.x = from.x;
  to.y = from.y;
}

/// Copies <code>index</code> and what it carries; false (having added some of them) if there is no room
bool duplicate_tree(Project& project, std::size_t index, std::size_t& out, std::size_t depth)
{
  GameObject copy = project.game_objects[index];
  copy.name = unique_game_object_name(project, copy.kind, copy.name.view());
  out = add_game_object(project, copy);
  if (out == kNoGameObject)
  {
    return false;
  }
  if (depth >= level::kMaxEquipment)
  {
    return true;
  }
  for (std::size_t i = 0; i < copy.equipment_count; ++i)
  {
    const std::size_t child = find_game_object(project, GameObjectKind::kObject, copy.equipment[i].view());
    if (child == kNoGameObject)
    {
      // Naming nothing, it stays as it is, on the copy as on the original
      continue;
    }
    std::size_t child_copy = kNoGameObject;
    if (!duplicate_tree(project, child, child_copy, depth + 1))
    {
      return false;
    }
    project.game_objects[out].equipment[i] = project.game_objects[child_copy].name;
  }
  return true;
}

/// The sequence <code>entry</code> plays, if the project has it
bool resolve_entry(const Project& project, const level::AnimationEntry& entry, RestSprite& out)
{
  out.sequence = find_sequence(project, entry.frames.view());
  out.entry = entry;
  return out.sequence.found();
}

}  // namespace

std::size_t find_game_object(const Project& project, GameObjectKind kind, std::string_view name)
{
  for (std::size_t i = 0; i < project.game_objects.size(); ++i)
  {
    if (project.game_objects[i].kind == kind and project.game_objects[i].name == name)
    {
      return i;
    }
  }
  return kNoGameObject;
}

Name unique_game_object_name(const Project& project, GameObjectKind kind, std::string_view base)
{
  Name name;
  name.assign(base.empty() ? enum_name(kind) : base);
  if (find_game_object(project, kind, name.view()) == kNoGameObject)
  {
    return name;
  }
  // Count on from a number that is already there: another "arrow_0" is "arrow_1", not "arrow_0_1"
  std::string_view stem = name.view();
  while (!stem.empty() and stem.back() >= '0' and stem.back() <= '9')
  {
    stem.remove_suffix(1);
  }
  const bool numbered = stem.size() < name.size() and !stem.empty() and stem.back() == '_';
  Name prefix;
  prefix.assign(numbered ? stem.substr(0, stem.size() - 1) : name.view());
  // Room for "_1024", so that a long name is shortened rather than made the same as another
  prefix.assign(std::string_view{prefix.view()}.substr(0, Name::kMaxLength - 5));
  for (std::size_t n = 1; n <= level::kMaxGameObjects + 1; ++n)
  {
    name.assign(format<Name::capacity() + 8>("%s_%zu", prefix.c_str(), n));
    if (find_game_object(project, kind, name.view()) == kNoGameObject)
    {
      break;
    }
  }
  return name;
}

std::size_t add_game_object(Project& project, const GameObject& object)
{
  if (
    object.name.empty() or project.game_objects.size() >= level::kMaxGameObjects or
    find_game_object(project, object.kind, object.name.view()) != kNoGameObject)
  {
    return kNoGameObject;
  }
  project.game_objects.push_back(object);
  return project.game_objects.size() - 1;
}

void remove_game_object(Project& project, std::size_t index)
{
  if (index >= project.game_objects.size())
  {
    return;
  }
  // By value, since the entry is about to go
  const GameObject gone = project.game_objects[index];
  if (gone.kind == GameObjectKind::kObject)
  {
    const GameObject at = project.game_objects[root_of(project, index)];
    for (std::size_t i = 0; i < gone.equipment_count; ++i)
    {
      if (const std::size_t child = find_game_object(project, GameObjectKind::kObject, gone.equipment[i].view());
          child != kNoGameObject)
      {
        place_at(project.game_objects[child], at);
      }
    }
    for (GameObject& object : project.game_objects)
    {
      if (const std::size_t slot = slot_of(object, gone.name.view());
          object.kind == GameObjectKind::kObject and slot < object.equipment_count)
      {
        level::erase_equipment(object, slot);
      }
    }
  }
  project.game_objects.erase(project.game_objects.begin() + static_cast<std::ptrdiff_t>(index));
}

std::size_t duplicate_game_object(Project& project, std::size_t index)
{
  if (index >= project.game_objects.size())
  {
    return kNoGameObject;
  }
  const std::size_t before = project.game_objects.size();
  const GameObject at = project.game_objects[root_of(project, index)];
  std::size_t out = kNoGameObject;
  if (!duplicate_tree(project, index, out, 0))
  {
    // Half a copy is no use to anyone; the originals are all below these
    project.game_objects.erase(
      project.game_objects.begin() + static_cast<std::ptrdiff_t>(before), project.game_objects.end());
    return kNoGameObject;
  }
  place_at(project.game_objects[out], at);
  return out;
}

Status rename_game_object(Project& project, std::size_t index, std::string_view name)
{
  LVL_ASSERT_LT(index, project.game_objects.size());
  if (name.empty())
  {
    return Status::error("an object needs a name");
  }
  if (name.size() > Name::kMaxLength)
  {
    return Status::error("an object's name is at most %zu characters", Name::kMaxLength);
  }
  const Name old = project.game_objects[index].name;
  if (old == name)
  {
    return Status::okay();
  }
  const GameObjectKind kind = project.game_objects[index].kind;
  if (find_game_object(project, kind, name) != kNoGameObject)
  {
    return Status::error(
      "there is already %s %s named '%.*s'",
      (kind == GameObjectKind::kObject) ? "an" : "a",
      enum_name(kind).data(),
      static_cast<int>(name.size()),
      name.data());
  }
  if (kind == GameObjectKind::kObject)
  {
    for (GameObject& object : project.game_objects)
    {
      for (std::size_t i = 0; i < object.equipment_count; ++i)
      {
        if (object.equipment[i] == old)
        {
          object.equipment[i].assign(name);
        }
      }
    }
  }
  project.game_objects[index].name.assign(name);
  return Status::okay();
}

std::size_t rename_object_level(Project& project, std::string_view from, std::string_view to)
{
  std::size_t moved = 0;
  for (GameObject& object : project.game_objects)
  {
    if (!from.empty() and object.level == from)
    {
      object.level.assign(to);
      ++moved;
    }
  }
  return moved;
}

std::size_t carrier_of(const Project& project, std::size_t index)
{
  if (index >= project.game_objects.size() or project.game_objects[index].kind != GameObjectKind::kObject)
  {
    return kNoGameObject;
  }
  const Name& name = project.game_objects[index].name;
  for (std::size_t i = 0; i < project.game_objects.size(); ++i)
  {
    const GameObject& object = project.game_objects[i];
    if (object.kind == GameObjectKind::kObject and slot_of(object, name.view()) < object.equipment_count)
    {
      return i;
    }
  }
  return kNoGameObject;
}

std::size_t root_of(const Project& project, std::size_t index)
{
  std::size_t at = index;
  // Bounded, since a hand-written file may have two objects carrying each other
  for (std::size_t steps = 0; steps < project.game_objects.size(); ++steps)
  {
    const std::size_t carrier = carrier_of(project, at);
    if (carrier == kNoGameObject)
    {
      return at;
    }
    at = carrier;
  }
  return index;
}

std::size_t equipment_slots(const Project& project, std::size_t index)
{
  LVL_ASSERT_LT(index, project.game_objects.size());
  const GameObject& object = project.game_objects[index];
  if (object.kind != GameObjectKind::kObject)
  {
    return 0;
  }
  const std::size_t slots = level::equipment_base_slots(object.type.view()) +
    std::min(level::equipment_bonus_slots(object.type.view()), bonus_slots(project, index));
  return std::min(slots, level::kMaxEquipment);
}

Status can_equip(const Project& project, std::size_t carrier, std::size_t child)
{
  if (carrier >= project.game_objects.size() or child >= project.game_objects.size())
  {
    return Status::error("no such object");
  }
  const GameObject& to = project.game_objects[carrier];
  const GameObject& thing = project.game_objects[child];
  if (to.kind != GameObjectKind::kObject or thing.kind != GameObjectKind::kObject)
  {
    return Status::error("only objects carry things, and only objects are carried");
  }
  if (const std::string_view type = thing.type.view(); type == "Player" or type == "NonPlayer")
  {
    return Status::error("'%s' is a character, and characters are not carried", thing.name.c_str());
  }
  std::size_t at = carrier;
  for (std::size_t steps = 0; at != kNoGameObject and steps <= project.game_objects.size(); ++steps)
  {
    if (at == child)
    {
      return Status::error("'%s' cannot carry itself", thing.name.c_str());
    }
    at = carrier_of(project, at);
  }
  if (slot_of(to, thing.name.view()) < to.equipment_count)
  {
    return Status::okay();
  }
  // What the child itself unlocks counts: a pack that adds two slots needs only the one it takes
  const std::size_t base = level::equipment_base_slots(to.type.view());
  const std::size_t bonus = bonus_slots(project, carrier) + bonus_slots(project, child);
  const std::size_t slots =
    std::min(base + std::min(level::equipment_bonus_slots(to.type.view()), bonus), std::size_t{level::kMaxEquipment});
  if (to.equipment_count >= slots)
  {
    return (slots == 0) ? Status::error("'%s' (%s) carries nothing", to.name.c_str(), to.type.c_str())
                        : Status::error("'%s' has no slot free: it has %zu", to.name.c_str(), slots);
  }
  return Status::okay();
}

Status equip(Project& project, std::size_t carrier, std::size_t child, std::size_t slot)
{
  LVL_RETURN_IF_ERROR(can_equip(project, carrier, child));
  const Name name = project.game_objects[child].name;
  if (const std::size_t from = carrier_of(project, child); from != kNoGameObject)
  {
    GameObject& holder = project.game_objects[from];
    const std::size_t was = slot_of(holder, name.view());
    level::erase_equipment(holder, was);
    // Slots after the one it left have closed up
    if (from == carrier and was < slot and slot < level::kMaxEquipment)
    {
      --slot;
    }
  }
  const bool put = level::insert_equipment(project.game_objects[carrier], name.view(), slot);
  LVL_ASSERT_TRUE(put) << "can_equip said there was room";
  return Status::okay();
}

void unequip(Project& project, std::size_t child)
{
  const std::size_t from = carrier_of(project, child);
  if (from == kNoGameObject)
  {
    return;
  }
  place_at(project.game_objects[child], project.game_objects[root_of(project, from)]);
  GameObject& holder = project.game_objects[from];
  level::erase_equipment(holder, slot_of(holder, project.game_objects[child].name.view()));
}

RestSprite rest_sprite(const Project& project, const GameObject& object)
{
  RestSprite out;
  const std::size_t index = find_animation_set(project, object.animations.view());
  if (object.animations.empty() or index == kNoAnimationSet)
  {
    return out;
  }
  const level::AnimationSet& set = project.animations[index];
  const bool is_static = object.kind == GameObjectKind::kStatic;
  const std::string_view rest =
    is_static ? (object.action.empty() ? std::string_view{"Active"} : object.action.view()) : std::string_view{"Idle"};
  if (const std::size_t at = level::find_binding(set, rest, is_static ? std::string_view{} : std::string_view{"Down"});
      at != level::kNoBinding and resolve_entry(project, set.bindings[at].entry, out))
  {
    return out;
  }
  for (const level::AnimationBinding& binding : set.bindings)
  {
    if (binding.action == rest and resolve_entry(project, binding.entry, out))
    {
      return out;
    }
  }
  if (set.has_preview and resolve_entry(project, set.preview, out))
  {
    return out;
  }
  for (const level::AnimationBinding& binding : set.bindings)
  {
    if (resolve_entry(project, binding.entry, out))
    {
      return out;
    }
  }
  return RestSprite{};
}

std::size_t adopt_animations(Project& project)
{
  std::size_t adopted = 0;
  for (GameObject& object : project.game_objects)
  {
    if (object.animations.view().find('/') == std::string_view::npos)
    {
      continue;
    }
    std::string_view name = stem(file_name(object.animations.view()));
    for (std::string_view shorter = stem(name); shorter.size() < name.size(); shorter = stem(name))
    {
      name = shorter;
    }
    if (const std::size_t set = find_animation_set(project, name); set != kNoAnimationSet)
    {
      object.animations.assign(project.animations[set].name.view());
      ++adopted;
    }
  }
  return adopted;
}

FixedString<192> check_game_object(const Project& project, std::size_t index, std::string_view unsaved_level)
{
  LVL_ASSERT_LT(index, project.game_objects.size());
  const GameObject& object = project.game_objects[index];
  FixedString<192> out;
  if (!level::known_type(object.kind, object.type.view()))
  {
    out.assign(format<192>("The game has no type '%s' for this kind.", object.type.c_str()));
    return out;
  }
  // Where something carried is, is its carrier's business
  const bool placed =
    !object.level.empty() and (object.level == unsaved_level or find_level(project, object.level.view()) != kNoLevel);
  if (!placed and carrier_of(project, index) == kNoGameObject)
  {
    out.assign(
      object.level.empty() ? "It is assigned to no level."
                           : format<192>("This project has no level named '%s'.", object.level.c_str()));
    return out;
  }
  // A path is one of the game's own files, which lvl cannot see; a bare name can only be a set
  if (
    !object.animations.empty() and find_animation_set(project, object.animations.view()) == kNoAnimationSet and
    object.animations.view().find('/') == std::string_view::npos)
  {
    out.assign(format<192>("This project has no animation set named '%s'.", object.animations.c_str()));
    return out;
  }
  std::size_t carriers = 0;
  for (const GameObject& other : project.game_objects)
  {
    carriers += static_cast<std::size_t>(
      object.kind == GameObjectKind::kObject and other.kind == GameObjectKind::kObject and
      slot_of(other, object.name.view()) < other.equipment_count);
  }
  if (carriers > 1)
  {
    out.assign(format<192>("%zu objects carry it, and only one can.", carriers));
    return out;
  }
  for (std::size_t i = 0; i < object.equipment_count; ++i)
  {
    if (find_game_object(project, GameObjectKind::kObject, object.equipment[i].view()) == kNoGameObject)
    {
      out.assign(format<192>("It carries '%s', which is no object of this project.", object.equipment[i].c_str()));
      return out;
    }
  }
  if (const std::size_t slots = equipment_slots(project, index); object.equipment_count > slots)
  {
    out.assign(
      format<192>("It carries %u things and has slots for %zu.", static_cast<unsigned>(object.equipment_count), slots));
  }
  return out;
}

}  // namespace lvl::project
