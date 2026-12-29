/**
 * @copyright 2026-present Brian Cairl
 *
 * @file game_object.cpp
 */

// C++ Standard Library
#include <algorithm>

// LVL
#include "lvl/core/logging.hpp"
#include "lvl/level/game_object.hpp"

namespace lvl::level
{

std::size_t equipment_base_slots(std::string_view type)
{
  if (type == "Player" or type == "NonPlayer")
  {
    return 8;
  }
  if (type == "RangedWeapon1" or type == "RangedWeapon1Ammo" or type == "MeleeWeapon1")
  {
    return 3;
  }
  return 0;
}

std::size_t equipment_bonus_slots(std::string_view type) { return (type == "Player" or type == "NonPlayer") ? 4 : 0; }

bool known_type(GameObjectKind kind, std::string_view type)
{
  switch (kind)
  {
  case GameObjectKind::kObject:
    return std::find(kObjectTypeNames.begin(), kObjectTypeNames.end(), type) != kObjectTypeNames.end();
  case GameObjectKind::kStatic:
    return std::find(kStaticTypeNames.begin(), kStaticTypeNames.end(), type) != kStaticTypeNames.end();
  case GameObjectKind::kLight:
    break;
  }
  return true;
}

namespace
{

/// The entry of a table of type names that says <code>type</code>, or its <code>fallback</code>th for none
template <std::size_t N>
Text type_of(const std::array<std::string_view, N>& names, std::string_view type, std::size_t fallback)
{
  const auto at =
    type.empty() ? names.begin() + static_cast<std::ptrdiff_t>(fallback) : std::find(names.begin(), names.end(), type);
  LVL_ASSERT_TRUE(at != names.end()) << "gft has no type '" << type << "'";
  // The tables are of string literals, which end in a NUL and are never gone
  return Text::stored(at->data());
}

}  // namespace

GameObject make_game_object(GameObjectKind kind, std::string_view type)
{
  GameObject out;
  out.kind = kind;
  switch (kind)
  {
  case GameObjectKind::kObject:
    out.type = type_of(kObjectTypeNames, type, kObjectTypeNames.size() - 1);
    break;
  case GameObjectKind::kStatic:
    out.type = type_of(kStaticTypeNames, type, 0);
    break;
  case GameObjectKind::kLight:
    out.light = LightData{};
    break;
  }
  return out;
}

bool insert_equipment(GameObject& object, Text child, std::size_t slot)
{
  if (object.equipment_count >= kMaxEquipment)
  {
    return false;
  }
  slot = std::min<std::size_t>(slot, object.equipment_count);
  const auto begin = object.equipment.begin();
  std::copy_backward(begin + slot, begin + object.equipment_count, begin + object.equipment_count + 1);
  object.equipment[slot] = child;
  ++object.equipment_count;
  return true;
}

void erase_equipment(GameObject& object, std::size_t slot)
{
  if (slot >= object.equipment_count)
  {
    return;
  }
  const auto begin = object.equipment.begin();
  std::copy(begin + slot + 1, begin + object.equipment_count, begin + slot);
  --object.equipment_count;
  object.equipment[object.equipment_count].clear();
}

}  // namespace lvl::level
