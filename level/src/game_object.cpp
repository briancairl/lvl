/**
 * @copyright 2026-present Brian Cairl
 *
 * @file game_object.cpp
 */

// C++ Standard Library
#include <algorithm>
#include <cmath>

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

Text starting_action(GameObjectKind kind, std::string_view type)
{
  return (kind == GameObjectKind::kStatic and type == "Chest") ? Text{"Inactive"} : Text{};
}

bool can_walk(GameObjectKind kind, std::string_view type)
{
  return kind == GameObjectKind::kObject and (type == "Player" or type == "NonPlayer");
}

bool can_talk(GameObjectKind kind, std::string_view type) { return can_walk(kind, type); }

DialogueList read_dialogues(std::string_view packed)
{
  DialogueList list;
  while (!packed.empty() and list.count < kMaxObjectDialogues)
  {
    const std::size_t end = std::min(packed.find('\n'), packed.size());
    const std::string_view line = packed.substr(0, end);
    const std::size_t split = line.find('\t');
    LVL_ASSERT_LT(split, line.size()) << "this was not put together by pack_dialogues";
    DialogueList::Entry& entry = list.entries[list.count++];
    entry.with.assign(line.substr(0, split));
    entry.file.assign(line.substr(split + 1));
    packed.remove_prefix(std::min(end + 1, packed.size()));
  }
  return list;
}

PackedDialogues pack_dialogues(const DialogueList& list)
{
  PackedDialogues out;
  std::size_t at = 0;
  const auto put = [&](std::string_view text) {
    std::copy(text.begin(), text.end(), out.data + at);
    at += text.size();
  };
  for (const DialogueList::Entry& entry : list)
  {
    put(entry.with.view());
    put("\t");
    // A file yet to be chosen is a tab and nothing after it, which is read back as it is
    put(entry.file.view());
    put("\n");
  }
  return out;
}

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
    out.action = starting_action(kind, out.type.view());
    break;
  case GameObjectKind::kLight:
    out.light = LightData{};
    break;
  }
  return out;
}

float light_flicker(float flicker, std::uint32_t seed, double seconds)
{
  const float depth = std::clamp(flicker, 0.0F, 1.0F);
  if (depth <= 0.0F)
  {
    return 1.0F;
  }
  // Three waves whose rates share no short period, so it never looks like it repeats. In double, as the
  // seconds of a long session are too many for a float to turn into a smooth wave
  constexpr double kTurn = 6.283185307179586;
  const double phase = kTurn * static_cast<double>(seed % 4096U) / 4096.0;
  const double wave = 0.5 * std::sin(8.3 * seconds + phase) + 0.3 * std::sin(19.1 * seconds + 2.0 * phase) +
    0.2 * std::sin(33.7 * seconds + 5.0 * phase);
  return 1.0F - depth * static_cast<float>(0.5 + 0.5 * wave);
}

std::size_t find_undrawable(std::string_view text)
{
  const auto at = std::find_if(text.begin(), text.end(), [](char c) { return c != '\n' and (c < ' ' or c > '~'); });
  return at == text.end() ? std::string_view::npos : static_cast<std::size_t>(at - text.begin());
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
