/**
 * @copyright 2026-present Brian Cairl
 *
 * @file game_object.hpp
 *
 * The things that live in the world, as gft configures them: characters, weapons and items
 * ("objects"), trees, doors and caches ("statics"), and lights that belong to no object
 * ("light_emitters").
 *
 * These are called <b>game objects</b> here because "object" already means something else in lvl: a
 * portal, marker or region, which is an entity of one level (see objects.hpp). A game object is not
 * part of a level. It belongs to the project and is <i>assigned</i> to a level, because that is what
 * it is in the game: a sword carried from the forest into the cave is the same sword, and it does
 * not stop existing because nobody is standing in the level it was left in. The assignment says
 * where it starts, and only what is in the level the player is in is drawn or simulated.
 *
 * <b>The names, fields and defaults are gft's</b> (game/src/objects.cpp and game/include/gft/game/data),
 * since what lvl writes is what gft reads. A field lvl does not carry would be a field a save
 * deletes, so anything in a file this build does not know is kept as it was (<code>extra</code>), a
 * block the file left out stays left out (<code>std::optional</code>), and a type, level or animation
 * that names nothing is kept and shown rather than refused.
 */
#pragma once

// C++ Standard Library
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

// LVL
#include "lvl/core/fixed_string.hpp"
#include "lvl/core/json.hpp"
#include "lvl/core/memory.hpp"
#include "lvl/core/text.hpp"

namespace lvl::level
{

/// Most game objects of every kind one project may hold: a few levels' worth of scattered trees
inline constexpr std::size_t kMaxGameObjects = 16384;

/// Most things one object may carry: gft's largest base capacity plus its largest bonus, and room to spare
inline constexpr std::size_t kMaxEquipment = 16;

/// How many things a static holds, whatever its type (gft's kStaticItemCapacity)
inline constexpr std::size_t kStaticItemSlots = 4;

inline constexpr std::size_t kNoGameObject = static_cast<std::size_t>(-1);

/**
 * @name Longest each piece of text an object has may be, in characters
 *
 * Held to on the way in rather than by the type, since a <code>Text</code> is a pointer.
 * @{
 */
/// A type, material, spawn, action or group
inline constexpr std::size_t kMaxObjectWord = 63;
inline constexpr std::size_t kMaxObjectLabel = 127;
inline constexpr std::size_t kMaxObjectAnimations = 511;
inline constexpr std::size_t kMaxObjectDescription = 1023;
/** @} */

/// Most others that one character may have a dialogue with
inline constexpr std::size_t kMaxObjectDialogues = 8;

/// Which of gft's three tables a game object belongs to
enum class GameObjectKind : std::uint8_t
{
  /// Something that moves, is carried or acts: a character, a weapon, an item
  kObject,
  /// Something fixed in place: a tree, a door, a chest
  kStatic,
  /// A light with nothing holding it
  kLight,
};

/// gft's ObjectTypeCode names, without its "Invalid"
inline constexpr std::array<std::string_view, 6> kObjectTypeNames =
  {"Player", "NonPlayer", "RangedWeapon1", "RangedWeapon1Ammo", "MeleeWeapon1", "Item"};

/// gft's StaticTypeCode names, without its "Invalid"
///
/// Any of them may hold things, and two give them up: a "Cache" drops all it has when it is interacted
/// with, as a tree does when shaken, and a "Chest" opens a menu to take from and put in.
inline constexpr std::array<std::string_view, 4> kStaticTypeNames = {"Basic", "Portal", "Cache", "Chest"};

/// gft's data::Health
struct HealthData
{
  std::uint32_t value = 100;
  std::uint32_t total = 100;
};

/// gft's data::Stamina
struct StaminaData
{
  std::uint32_t used = 0;
  std::uint32_t total = 1000;
  std::uint32_t cooling = 0;
  std::uint32_t use_rate = 10;
  std::uint32_t cooling_rate = 5;
};

/// gft's data::Properties
struct PhysicalData
{
  std::uint32_t mass = 1;
  std::uint32_t inertia = 1;
};

/// gft's data::SpeedProfile, in world pixels a second
struct SpeedData
{
  float slow_speed = 10.0F;
  float move_speed = 25.0F;
  float fast_speed = 50.0F;
};

/// gft's data::Velocity
struct VelocityData
{
  float x = 0.0F;
  float y = 0.0F;
  float angular = 0.0F;
};

/// gft's data::LightEmitterProperties; the radius is in world pixels
struct LightData
{
  float radius = 64.0F;
  float intensity = 1.0F;
  /// How much of its intensity flickering takes away at most, 0 (a steady light) to 1 (it gutters right out)
  float flicker = 0.0F;
};

/// The statuses gft tracks, in its order; a resistance has one more ("damage")
inline constexpr std::array<std::string_view, 6> kStatusNames =
  {"cold", "wet", "slowed", "burning", "poisoned", "overheat"};
inline constexpr std::array<std::string_view, 7> kResistanceNames =
  {"cold", "wet", "slowed", "burning", "poisoned", "overheat", "damage"};

/// gft's data::Attributes: what an object is like, and what it lends to whoever carries it
struct AttributeData
{
  /// Parallel to <code>kResistanceNames</code>; 255 is immune
  std::array<std::uint8_t, kResistanceNames.size()> resistances = {};
  /// Fraction added to the wearer's speed (0.1 is a tenth faster)
  float speed_bonus = 0.0F;
  /// Equipment slots this unlocks beyond the wearer's own
  std::uint8_t bonus_equipment_slots = 0;
};

/// gft's data::Statuses, as a static object applies them to whoever touches it
struct StatusData
{
  std::uint32_t chargeup = 0;
  /// Parallel to <code>kStatusNames</code>
  std::array<std::uint8_t, kStatusNames.size()> effects = {};
};

/**
 * @brief One object, static or light
 *
 * Which fields mean anything follows from the kind; gft reads <code>equipment</code>, <code>path</code>, the
 * <code>health</code>..<code>light</code> blocks and <code>velocity</code> on an object, <code>action</code>,
 * <code>description</code> and <code>status_applied</code> on a static, and nothing but the light on a light.
 * What a static holds is in <code>equipment</code> too, and is "items" in the file as gft has it.
 *
 * <b>Its text is shared.</b> A project may hold ten thousand trees, and they say the same few things:
 * so each string but the two that tell objects apart is a <code>Text</code>, kept once by the project
 * (<code>project::intern_text</code>). Assigning one that is not a literal goes through that.
 */
struct GameObject
{
  /// What everything addresses it by; unique among its kind
  Name name;
  GameObjectKind kind = GameObjectKind::kObject;
  /// Whether it goes on going along <code>path</code>: around a loop, or back and forth along a line, rather than once
  bool path_repeat = true;
  /// How many of <code>equipment</code> are used. Here and not beside it, where it would take up eight bytes
  std::uint8_t equipment_count = 0;
  /// One of <code>kObjectTypeNames</code> or <code>kStaticTypeNames</code>, or whatever the file said
  Text type;
  /// The folder the editor lists it in, empty for none; written to the file, and nothing to the game
  Text group;
  /// The level it is assigned to, by name (gft's "world"). What something carries is wherever its carrier is
  Name level;
  /// Where it stands, in world pixels: cells times the level's cell size, as gft measures the world
  float x = 0.0F;
  float y = 0.0F;
  /// Radians
  float angle = 0.0F;
  /// The project's animation set of that name, or a path of the game's own (gft's "animations")
  Text animations;
  /// What the player is shown; empty to use <code>name</code>
  Text label;
  Text material;
  /// A marker name or type it is moved to when the game starts, in place of its own position
  Text spawn;
  /// A character's: the path graph of its level that it goes along, by name; empty for none
  Text path;
  /// A character's: what it has to say, and to whom (see <code>read_dialogues</code>); empty for nothing
  Text dialogues;
  /// What an object does by itself: a behavior, by its path from the project's root; empty for none
  Text behavior;
  /// A static's floating text, shown above it while the player is near; empty for none
  Text description;
  /// A static's starting activity, one of <code>kActivityNames</code>; empty for gft's own default
  Text action;

  std::optional<HealthData> health;
  std::optional<StaminaData> stamina;
  std::optional<PhysicalData> physical;
  std::optional<SpeedData> speed;
  std::optional<VelocityData> velocity;
  std::optional<AttributeData> attributes;
  std::optional<StatusData> status_applied;
  /// The light an object gives off; always set on a kLight
  std::optional<LightData> light;

  /// What it carries or, for a static, holds, by name, in slot order; the first <code>equipment_count</code> are used
  std::array<Text, kMaxEquipment> equipment = {};

  /// Keys this build does not know, as compact JSON text; empty for none
  Text extra;
};

// Every one of them is walked each frame its level is drawn, and they are reserved for in advance
static_assert(sizeof(GameObject) <= 512);

/// A project's game objects, every kind together, in the order they were added
using GameObjects = memory::Vector<GameObject>;

/**
 * @brief Equipment slots an object of <code>type</code> has of its own (gft's getObjectEquipmentCapacity)
 *
 * 0 for a type this build does not know, since gft would refuse it.
 */
[[nodiscard]] std::size_t equipment_base_slots(std::string_view type);

/// The most slots <code>bonus_equipment_slots</code> can add to that (gft's getObjectEquipmentMaxBonusSlots)
[[nodiscard]] std::size_t equipment_bonus_slots(std::string_view type);

/// The <code>action</code> something new of <code>type</code> starts with: a chest is shut, and the rest have
/// gft's default (empty)
[[nodiscard]] Text starting_action(GameObjectKind kind, std::string_view type);

/// True when <code>type</code> is one gft knows for that kind (a light has none, and needs none)
[[nodiscard]] bool known_type(GameObjectKind kind, std::string_view type);

/// True for the types of object that walk, which are what can be given a path to go along
[[nodiscard]] bool can_walk(GameObjectKind kind, std::string_view type);

/// True for the types of object that can be talked to
[[nodiscard]] bool can_talk(GameObjectKind kind, std::string_view type);

/**
 * @brief The dialogues that a character has, each with somebody
 *
 * Most objects have none and the rest nearly always one, so an object holds them as one shared text,
 * <code>GameObject::dialogues</code>, which is taken apart into this and put together again.
 */
struct DialogueList
{
  struct Entry
  {
    /// The object it is with, by name; empty for whoever the player plays
    Name with;
    /// The file, relative to the project
    Path file;
  };
  std::array<Entry, kMaxObjectDialogues> entries = {};
  std::size_t count = 0;

  [[nodiscard]] auto begin() const { return entries.begin(); }
  [[nodiscard]] auto end() const { return entries.begin() + static_cast<std::ptrdiff_t>(count); }
};

/// Room for all that a list may have in it
using PackedDialogues = FixedString<kMaxObjectDialogues * (64 + 512) + 1>;

[[nodiscard]] DialogueList read_dialogues(std::string_view packed);
[[nodiscard]] PackedDialogues pack_dialogues(const DialogueList& list);

/// An object of <code>kind</code> with the fields a new one starts with: its first type, and a light if it is one
///
/// <code>type</code> is one gft knows for that kind, or empty.
[[nodiscard]] GameObject make_game_object(GameObjectKind kind, std::string_view type = {});

/**
 * @brief What share of its intensity a light burns at <code>seconds</code> in: 1 - flicker to 1
 *
 * Always 1 with no flicker. A function of the time alone, so nothing has to be kept for each light;
 * <code>seed</code> is what sets lights apart, or a row of torches would flicker as one. This is what the
 * viewport shows, so a game drawing the same light has to work it out the same way to look the same.
 */
[[nodiscard]] float light_flicker(float flicker, std::uint32_t seed, double seconds);

/**
 * @name The floating text of a static
 *
 * What <code>GameObject::description</code> says is shown by gft in a box that floats above the static
 * while the player is beside it and facing it. The player scrolls it a line at a time. The text is all there is to
 * configure: the rest is the game's own (HandleHoveringDescriptions and AddTextBox in its system/ui.cpp),
 * and is here so that the map can show the same box. All of it is in world pixels.
 * @{
 */
inline constexpr float kFloatingTextWidth = 64.0F;
inline constexpr float kFloatingTextHeight = 32.0F;
/// From where the static stands up to the bottom of the box
inline constexpr float kFloatingTextRise = 16.0F;
/// The zoom the game starts at. Its letters are as big on the screen at any, so this is what sizes them here
inline constexpr float kFloatingTextZoom = 4.0F;
/// From one line to the next: letters 20 high and 1 between lines
inline constexpr float kFloatingTextLine = 21.0F / kFloatingTextZoom;
/// From one letter to the next, which is the same for all: 40 of the 84 a letter is high in the font's sheet
inline constexpr float kFloatingTextAdvance = 20.0F * 40.0F / 84.0F / kFloatingTextZoom;
/** @} */

/**
 * @brief Where the first character is that the game has no letter for, or npos if it can draw them all
 *
 * Its font is printable ASCII, and it looks a letter up without checking there is one: anything else but a
 * line break has it read what is not there.
 */
[[nodiscard]] std::size_t find_undrawable(std::string_view text);

/**
 * @brief Calls <code>place(word, x, y)</code> for each word of a floating text, broken into lines as the game does
 *
 * <code>x</code> and <code>y</code> are the word's top left corner, from that of the box. Lines past the bottom of the
 * box are placed too, since the game draws them.
 */
template <typename PlaceT> void lay_out_floating_text(std::string_view text, PlaceT&& place)
{
  constexpr float kLeft = 1.0F / kFloatingTextZoom;
  float x = kLeft;
  float y = 0.0F;
  for (std::size_t at = 0; at <= text.size();)
  {
    const std::size_t end = std::min(text.find_first_of(" \n", at), text.size());
    const std::string_view word = text.substr(at, end - at);
    const float width = static_cast<float>(word.size()) * kFloatingTextAdvance;
    if (at > 0 and x + width > kFloatingTextWidth)
    {
      x = kLeft;
      y += kFloatingTextLine;
    }
    if (!word.empty())
    {
      place(word, x, y);
    }
    x += width + kFloatingTextAdvance;
    if (end < text.size() and text[end] == '\n')
    {
      x = kLeft;
      y += kFloatingTextLine;
    }
    at = end + 1;
  }
}

/// Puts <code>child</code> in slot <code>slot</code> of <code>object</code>, moving later ones along (past the end
/// appends); false if there is no room
bool insert_equipment(GameObject& object, Text child, std::size_t slot = kMaxEquipment);

/// Takes slot <code>slot</code> out of <code>object</code>, closing the gap
void erase_equipment(GameObject& object, std::size_t slot);

}  // namespace lvl::level

namespace lvl
{

/// The names gft's config calls the three tables by
template <> struct EnumNames<level::GameObjectKind>
{
  static constexpr std::array<std::string_view, 3> kNames = {"object", "static", "light"};
};

}  // namespace lvl
