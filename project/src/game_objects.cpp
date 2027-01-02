/**
 * @copyright 2026-present Brian Cairl
 *
 * @file game_objects.cpp
 */

// C++ Standard Library
#include <algorithm>
#include <array>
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

constexpr std::uint32_t kNobody = ~std::uint32_t{0};

/// FNV-1a
std::uint32_t hash_of(std::string_view text, std::uint32_t seed = 0)
{
  std::uint32_t h = 2166136261U ^ (seed * 16777619U);
  for (const char c : text)
  {
    h = (h ^ static_cast<std::uint8_t>(c)) * 16777619U;
  }
  return h;
}

/// Where in the name table <code>kind</code>'s <code>name</code> is, or the free slot it would go in
std::size_t name_slot(const Project& project, GameObjectKind kind, std::string_view name)
{
  const auto& slots = project.game_object_index.slots;
  const std::size_t mask = slots.size() - 1;
  std::size_t at = hash_of(name, static_cast<std::uint32_t>(kind)) & mask;
  while (slots[at] != 0)
  {
    const GameObject& object = project.game_objects[slots[at] - 1];
    if (object.kind == kind and object.name == name)
    {
      break;
    }
    at = (at + 1) & mask;
  }
  return at;
}

/// Rebuilds the name table with room for <code>count</code> objects
void index_names(Project& project, std::size_t count)
{
  auto& slots = project.game_object_index.slots;
  std::size_t size = std::max<std::size_t>(slots.size(), 256);
  // At most half full, so that what is not there is found out in a step or two
  while (size < count * 2)
  {
    size *= 2;
  }
  slots.assign(size, 0);
  for (std::size_t i = 0; i < project.game_objects.size(); ++i)
  {
    const GameObject& object = project.game_objects[i];
    slots[name_slot(project, object.kind, object.name.view())] = static_cast<std::uint32_t>(i + 1);
  }
}

/// Works out who carries what
void index_carrying(Project& project)
{
  GameObjectIndex& index = project.game_object_index;
  index.carrier.assign(project.game_objects.size(), kNobody);
  index.carriers.assign(project.game_objects.size(), 0);
  index.dangling = 0;
  for (std::size_t i = 0; i < project.game_objects.size(); ++i)
  {
    const GameObject& object = project.game_objects[i];
    for (std::size_t s = 0; s < object.equipment_count; ++s)
    {
      const std::size_t child = find_game_object(project, GameObjectKind::kObject, object.equipment[s].view());
      if (child == kNoGameObject)
      {
        ++index.dangling;
        continue;
      }
      // One that names it twice is still one carrier
      if (slot_of(object, object.equipment[s].view()) == s)
      {
        index.carrier[child] = std::min(index.carrier[child], static_cast<std::uint32_t>(i));
        index.carriers[child] = static_cast<std::uint8_t>(std::min(index.carriers[child] + 1, 255));
      }
    }
  }
}

/// Gives the objects a block of <code>room</code> to be in; false if there is no memory for one
bool make_room(Project& project, std::size_t room)
{
  auto& objects = project.game_objects;
  // Beside the objects: the two carrying tables and the names, four slots an object at the very most
  constexpr std::size_t kBytesEach = sizeof(GameObject) + 5 + 4 * sizeof(std::uint32_t);
  if (memory::available(*project.arena) / kBytesEach < room)
  {
    return false;
  }
  objects.reserve(room);
  project.game_object_index.carrier.reserve(room);
  project.game_object_index.carriers.reserve(room);
  return true;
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

/// The slots <code>object</code> has with <code>bonus</code> of them unlocked, which only a character has any use for
std::size_t slots_with(const GameObject& object, std::size_t bonus)
{
  switch (object.kind)
  {
  case GameObjectKind::kObject:
    break;
  case GameObjectKind::kStatic:
    return level::kStaticItemSlots;
  case GameObjectKind::kLight:
    return 0;
  }
  const std::string_view type = object.type.view();
  return std::min(
    level::equipment_base_slots(type) + std::min(level::equipment_bonus_slots(type), bonus), level::kMaxEquipment);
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
  copy.spawn.clear();
  out = add_game_object(project, copy, false);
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
    project.game_objects[out].equipment[i] = intern_text(project, project.game_objects[child_copy].name.view());
  }
  return true;
}

/// Removes every object <code>doomed(index)</code> is true of, as <code>remove_game_object</code> says
template <typename Fn> std::size_t remove_where(Project& project, Fn&& doomed)
{
  auto& objects = project.game_objects;
  // Both of these ask where things are, so they come before anything has moved
  for (std::size_t i = 0; i < objects.size(); ++i)
  {
    if (!doomed(i) or objects[i].equipment_count == 0)
    {
      continue;
    }
    const GameObject at = objects[root_of(project, i)];
    for (std::size_t s = 0; s < objects[i].equipment_count; ++s)
    {
      const std::size_t child = find_game_object(project, GameObjectKind::kObject, objects[i].equipment[s].view());
      if (child != kNoGameObject)
      {
        place_at(objects[child], at);
      }
    }
  }
  for (std::size_t i = 0; i < objects.size(); ++i)
  {
    for (std::size_t s = objects[i].equipment_count; s > 0 and !doomed(i); --s)
    {
      const std::size_t child = find_game_object(project, GameObjectKind::kObject, objects[i].equipment[s - 1].view());
      if (child != kNoGameObject and doomed(child))
      {
        level::erase_equipment(objects[i], s - 1);
      }
    }
  }
  std::size_t kept = 0;
  for (std::size_t i = 0; i < objects.size(); ++i)
  {
    if (!doomed(i))
    {
      if (kept != i)
      {
        objects[kept] = objects[i];
      }
      ++kept;
    }
  }
  const std::size_t removed = objects.size() - kept;
  objects.resize(kept);
  if (removed > 0)
  {
    index_game_objects(project);
  }
  return removed;
}

/// The sequence <code>entry</code> plays, if the project has it
bool resolve_entry(const Project& project, const level::AnimationEntry& entry, RestSprite& out)
{
  out.sequence = find_sequence(project, entry.frames.view());
  out.entry = entry;
  return out.sequence.found();
}

}  // namespace

Text intern_text(Project& project, std::string_view text)
{
  if (text.empty())
  {
    return {};
  }
  TextTable& table = project.texts;
  const auto slot = [&table](std::string_view s) {
    const std::size_t mask = table.slots.size() - 1;
    std::size_t at = hash_of(s) & mask;
    while (table.slots[at] != nullptr and s != table.slots[at])
    {
      at = (at + 1) & mask;
    }
    return at;
  };
  if (table.slots.size() < (table.count + 1) * 2)
  {
    const auto was = table.slots;
    table.slots.assign(std::max<std::size_t>(was.size() * 2, 256), nullptr);
    for (const char* const s : was)
    {
      if (s != nullptr)
      {
        table.slots[slot(s)] = s;
      }
    }
  }
  const std::size_t at = slot(text);
  if (table.slots[at] == nullptr)
  {
    char* const copy = memory::allocate<char>(*project.arena, text.size() + 1);
    std::copy(text.begin(), text.end(), copy);
    copy[text.size()] = '\0';
    table.slots[at] = copy;
    ++table.count;
  }
  return Text::stored(table.slots[at]);
}

bool can_intern_text(const Project& project, std::size_t size)
{
  // The text and, should the table be due to grow, the one it grows into
  const std::size_t table = std::max<std::size_t>(project.texts.slots.size() * 2, 256) * sizeof(const char*);
  return memory::available(*project.arena) >= size + 1 + table + alignof(std::max_align_t);
}

void index_game_objects(Project& project)
{
  index_names(project, project.game_objects.size());
  index_carrying(project);
}

std::size_t find_game_object(const Project& project, GameObjectKind kind, std::string_view name)
{
  const auto& slots = project.game_object_index.slots;
  if (slots.empty())
  {
    return kNoGameObject;
  }
  const std::uint32_t found = slots[name_slot(project, kind, name)];
  return (found == 0) ? kNoGameObject : found - 1;
}

Name unique_game_object_name(const Project& project, GameObjectKind kind, std::string_view base, std::size_t* hint)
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
  // Room for "_16384", so that a long name is shortened rather than made the same as another
  prefix.assign(std::string_view{prefix.view()}.substr(0, Name::kMaxLength - 6));
  // More tries than there can be objects, from wherever the counting starts
  const std::size_t first = (hint == nullptr) ? 1 : std::max<std::size_t>(*hint, 1);
  for (std::size_t n = first; n <= first + level::kMaxGameObjects; ++n)
  {
    name.assign(format<Name::capacity() + 8>("%s_%zu", prefix.c_str(), n));
    if (find_game_object(project, kind, name.view()) == kNoGameObject)
    {
      if (hint != nullptr)
      {
        *hint = n + 1;
      }
      break;
    }
  }
  return name;
}

std::size_t add_game_object(Project& project, const GameObject& object, bool index_carrying)
{
  if (
    object.name.empty() or project.game_objects.size() >= level::kMaxGameObjects or
    find_game_object(project, object.kind, object.name.view()) != kNoGameObject)
  {
    return kNoGameObject;
  }
  // By value, since it may be one of those about to move
  const GameObject added = object;
  // What a vector grows out of is not given back to the arena, so it doubles
  if (const std::size_t room = project.game_objects.capacity(); project.game_objects.size() == room and
      !make_room(project, std::min<std::size_t>(std::max<std::size_t>(room * 2, 256), level::kMaxGameObjects)))
  {
    return kNoGameObject;
  }
  project.game_objects.push_back(added);
  const std::size_t at = project.game_objects.size() - 1;
  GameObjectIndex& index = project.game_object_index;
  if (index.slots.size() < project.game_objects.size() * 2)
  {
    index_names(project, project.game_objects.size());
  }
  else
  {
    index.slots[name_slot(project, added.kind, added.name.view())] = static_cast<std::uint32_t>(at + 1);
  }
  index.carrier.push_back(kNobody);
  index.carriers.push_back(0);
  // Nothing to work out for one that carries nothing, unless it is what some slot has been naming
  if (index_carrying and (added.equipment_count > 0 or (added.kind == GameObjectKind::kObject and index.dangling > 0)))
  {
    project::index_carrying(project);
  }
  return at;
}

bool reserve_game_objects(Project& project, std::size_t count)
{
  const std::size_t wanted = project.game_objects.size() + count;
  if (wanted > level::kMaxGameObjects)
  {
    return false;
  }
  if (wanted <= project.game_objects.capacity())
  {
    return true;
  }
  // A quarter over, so that placing the next one does not move them all again
  return make_room(project, std::min(std::max<std::size_t>(wanted + wanted / 4, 256), level::kMaxGameObjects)) or
    make_room(project, wanted);
}

void remove_game_object(Project& project, std::size_t index)
{
  if (index < project.game_objects.size())
  {
    remove_where(project, [index](std::size_t i) { return i == index; });
  }
}

std::size_t remove_game_objects(Project& project, const memory::Vector<std::uint8_t>& doomed)
{
  LVL_ASSERT_EQ(doomed.size(), project.game_objects.size());
  return remove_where(project, [&doomed](std::size_t i) { return doomed[i] != 0; });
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
  const bool copied = duplicate_tree(project, index, out, 0);
  if (!copied)
  {
    // Half a copy is no use to anyone; the originals are all below these
    project.game_objects.erase(
      project.game_objects.begin() + static_cast<std::ptrdiff_t>(before), project.game_objects.end());
    index_game_objects(project);
    return kNoGameObject;
  }
  if (const GameObject& copy = project.game_objects[out];
      copy.kind == GameObjectKind::kObject or copy.equipment_count > 0)
  {
    // The copies were joined up after they were added
    index_carrying(project);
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
        if (object.equipment[i] == old.view())
        {
          object.equipment[i] = intern_text(project, name);
        }
      }
      if (object.dialogues.view().find(old.view()) == std::string_view::npos)
      {
        continue;
      }
      level::DialogueList list = level::read_dialogues(object.dialogues.view());
      for (std::size_t i = 0; i < list.count; ++i)
      {
        if (list.entries[i].with == old)
        {
          list.entries[i].with.assign(name);
        }
      }
      object.dialogues = intern_text(project, level::pack_dialogues(list).view());
    }
  }
  project.game_objects[index].name.assign(name);
  index_game_objects(project);
  // A scatter profile names what it makes copies of, so a rename it did not follow would be a delete
  for (ScatterObject& entry : project.scatter_objects)
  {
    if (entry.object == old and entry.kind == kind)
    {
      entry.object.assign(name);
    }
  }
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

std::size_t rename_object_path(Project& project, std::string_view level, std::string_view from, std::string_view to)
{
  if (from.empty() or to.empty() or count_on_path(project, level, from) == 0)
  {
    return 0;
  }
  const Text renamed = intern_text(project, to);
  std::size_t count = 0;
  for (GameObject& object : project.game_objects)
  {
    if (object.level == level and object.path == from)
    {
      object.path = renamed;
      ++count;
    }
  }
  return count;
}

std::size_t count_on_path(const Project& project, std::string_view level, std::string_view path)
{
  return static_cast<std::size_t>(
    std::count_if(project.game_objects.begin(), project.game_objects.end(), [&](const GameObject& object) {
      return !object.path.empty() and object.level == level and object.path == path;
    }));
}

std::size_t carrier_of(const Project& project, std::size_t index)
{
  if (index >= project.game_objects.size() or project.game_objects[index].kind != GameObjectKind::kObject)
  {
    return kNoGameObject;
  }
  const std::uint32_t carrier = project.game_object_index.carrier[index];
  return (carrier == kNobody) ? kNoGameObject : carrier;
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
  return slots_with(project.game_objects[index], bonus_slots(project, index));
}

Status can_equip(const Project& project, std::size_t carrier, std::size_t child)
{
  if (carrier >= project.game_objects.size() or child >= project.game_objects.size())
  {
    return Status::error("no such object");
  }
  const GameObject& to = project.game_objects[carrier];
  const GameObject& thing = project.game_objects[child];
  if (to.kind == GameObjectKind::kLight or thing.kind != GameObjectKind::kObject)
  {
    return Status::error("only objects are carried, by another object or in a static");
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
  const std::size_t slots = slots_with(to, bonus_slots(project, carrier) + bonus_slots(project, child));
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
  const Text name = intern_text(project, project.game_objects[child].name.view());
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
  const bool put = level::insert_equipment(project.game_objects[carrier], name, slot);
  LVL_ASSERT_TRUE(put) << "can_equip said there was room";
  index_carrying(project);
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
  index_carrying(project);
}

void clear_equipment_slot(Project& project, std::size_t carrier, std::size_t slot)
{
  if (carrier < project.game_objects.size())
  {
    level::erase_equipment(project.game_objects[carrier], slot);
    index_carrying(project);
  }
}

RestSprite rest_sprite(const Project& project, const GameObject& object, std::string_view season)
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
  const std::string_view facing = is_static ? std::string_view{} : std::string_view{"Down"};
  const std::array<std::string_view, 2> seasons = {season, std::string_view{}};
  const auto exact = [&](std::string_view of) {
    const std::size_t at = level::find_binding(set, rest, facing, of);
    return at != level::kNoBinding and resolve_entry(project, set.bindings[at].entry, out);
  };
  const auto first = [&](std::string_view of, bool at_rest) {
    return std::any_of(set.bindings.begin(), set.bindings.end(), [&](const level::AnimationBinding& binding) {
      return binding.season == of and (!at_rest or binding.action == rest) and
        resolve_entry(project, binding.entry, out);
    });
  };
  if (
    std::any_of(seasons.begin(), seasons.end(), exact) or
    std::any_of(seasons.begin(), seasons.end(), [&](std::string_view of) { return first(of, true); }) or
    (set.has_preview and resolve_entry(project, set.preview, out)) or
    std::any_of(seasons.begin(), seasons.end(), [&](std::string_view of) { return first(of, false); }) or
    std::any_of(set.bindings.begin(), set.bindings.end(), [&](const level::AnimationBinding& binding) {
      return resolve_entry(project, binding.entry, out);
    }))
  {
    return out;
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
      object.animations = intern_text(project, project.animations[set].name.view());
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
  if (const unsigned carriers = project.game_object_index.carriers[index]; carriers > 1)
  {
    out.assign(format<192>("%u things have it, and only one can.", carriers));
    return out;
  }
  if (!object.path.empty() and !level::can_walk(object.kind, object.type.view()))
  {
    out.assign(format<192>("It is to go along path '%s', and only a character can.", object.path.c_str()));
    return out;
  }
  if (!object.path.empty() and object.behavior.empty())
  {
    // What a behavior has in it is only known once it is open, but with none there is nothing to have it walk
    out.assign(format<192>(
      "It has path '%s', and no behavior with a Patrol step to go along it: it stays where it is.",
      object.path.c_str()));
    return out;
  }
  if (!object.dialogues.empty())
  {
    if (!level::can_talk(object.kind, object.type.view()))
    {
      out.assign("It has a dialogue, and only a character can.");
      return out;
    }
    const level::DialogueList list = level::read_dialogues(object.dialogues.view());
    // One that is with a player by name is the same as one with whoever plays, and the game refuses to start on two
    const auto with_player = [&project](const level::DialogueList::Entry& entry) {
      const std::size_t with = find_game_object(project, GameObjectKind::kObject, entry.with.view());
      return entry.with.empty() or (with != kNoGameObject and project.game_objects[with].type == "Player");
    };
    for (std::size_t i = 0; i < list.count; ++i)
    {
      const level::DialogueList::Entry& entry = list.entries[i];
      if (entry.file.empty())
      {
        out.assign("One of its dialogues has no file.");
        return out;
      }
      const std::size_t with = find_game_object(project, GameObjectKind::kObject, entry.with.view());
      if (
        !entry.with.empty() and
        (with == kNoGameObject or with == index or
         !level::can_talk(GameObjectKind::kObject, project.game_objects[with].type.view())))
      {
        out.assign(format<192>("It has a dialogue with '%s', which is nobody it can talk to.", entry.with.c_str()));
        return out;
      }
      for (std::size_t other = 0; other < i; ++other)
      {
        if (
          list.entries[other].with == entry.with or
          ((entry.with.empty() or list.entries[other].with.empty()) and with_player(entry) and
           with_player(list.entries[other])))
        {
          out.assign(format<192>(
            "It has two dialogues with %s, and can have one.", with_player(entry) ? "the player" : entry.with.c_str()));
          return out;
        }
      }
    }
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
    return out;
  }
  if (object.kind == GameObjectKind::kStatic)
  {
    const std::string_view text = object.description.view();
    if (const std::size_t at = level::find_undrawable(text); at != std::string_view::npos)
    {
      // All of a letter that takes several bytes, or there is nothing to show of it
      std::size_t end = at + 1;
      while (end < text.size() and (static_cast<unsigned char>(text[end]) & 0xC0U) == 0x80U)
      {
        ++end;
      }
      const bool control = static_cast<unsigned char>(text[at]) < 0x80U;
      out.assign(
        control ? "Its floating text has a tab or the like in it, which the game cannot draw."
                : format<192>(
                    "Its floating text has '%.*s' in it, which the game's font has no letter for.",
                    static_cast<int>(end - at),
                    text.data() + at));
    }
  }
  return out;
}

}  // namespace lvl::project
