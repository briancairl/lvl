/**
 * @copyright 2026-present Brian Cairl
 *
 * @file types.hpp
 *
 * Small value types shared by every part of a level: tile references, collision masks and the
 * catalogs (semantic types, materials, seasons) that per-cell ids refer to.
 */
#pragma once

// C++ Standard Library
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string_view>

// LVL
#include "lvl/core/binary.hpp"
#include "lvl/core/fixed_string.hpp"
#include "lvl/core/image.hpp"
#include "lvl/core/json.hpp"
#include "lvl/level/grid.hpp"

namespace lvl::image
{

/// JSON: "#rrggbbaa" (or "#rrggbb", opaque)
bool load(json::Reader& r, const Json& j, Rgba& c);
void save(Json& j, const Rgba& c);

template <typename S> void serialize(S& s, Rgba& c)
{
  s.value1b(c.r);
  s.value1b(c.g);
  s.value1b(c.b);
  s.value1b(c.a);
}

}  // namespace lvl::image

namespace lvl::level
{

using Color = image::Rgba;

/// Index of a tileset within a level
using TileSetId = std::uint16_t;

/// Index of a tile within a tileset
using TileIndex = std::uint16_t;

/// Index into a level's semantic-type catalog (0 = none)
using SemanticId = std::uint16_t;

/// Index into a level's material catalog (0 = none)
using MaterialId = std::uint16_t;

/// Index into a level's season list
using SeasonId = std::uint8_t;

inline constexpr TileSetId kNoTileSet = std::numeric_limits<TileSetId>::max();
inline constexpr SemanticId kNoSemantic = 0;
inline constexpr MaterialId kNoMaterial = 0;

/// A tile from one of a level's tilesets (or empty)
struct TileRef
{
  TileSetId tileset = kNoTileSet;
  TileIndex tile = 0;

  [[nodiscard]] constexpr bool empty() const { return tileset == kNoTileSet; }

  friend constexpr bool operator==(const TileRef& lhs, const TileRef& rhs)
  {
    return lhs.tileset == rhs.tileset and lhs.tile == rhs.tile;
  }
  friend constexpr bool operator!=(const TileRef& lhs, const TileRef& rhs) { return !(lhs == rhs); }
};

inline constexpr TileRef kEmptyTile = TileRef{};

/// Per-cell collision flags. The low four bits mark solid quadrants of a cell.
namespace collision
{
inline constexpr std::uint8_t kNone = 0;
inline constexpr std::uint8_t kNorthWest = 1U << 0U;
inline constexpr std::uint8_t kNorthEast = 1U << 1U;
inline constexpr std::uint8_t kSouthWest = 1U << 2U;
inline constexpr std::uint8_t kSouthEast = 1U << 3U;
inline constexpr std::uint8_t kSolid = kNorthWest | kNorthEast | kSouthWest | kSouthEast;
/// Passable from below/one side only
inline constexpr std::uint8_t kPlatform = 1U << 4U;
/// Not solid, but raises an event when entered
inline constexpr std::uint8_t kTrigger = 1U << 5U;
/// Blocks projectiles/sight only
inline constexpr std::uint8_t kSightBlocker = 1U << 6U;

inline constexpr std::array<std::string_view, 7> kFlagNames =
  {"nw", "ne", "sw", "se", "platform", "trigger", "sight_blocker"};
}  // namespace collision

/// An entry of the semantic-type catalog ("grass", "road", "cliff", ...)
struct SemanticType
{
  Name name;
  Color color = {200, 200, 200, 255};
  /**
   * @brief Removed, but its id is still reserved (see project::remove_semantic)
   *
   * Catalog ids are stored in millions of layer cells across a project's levels, only one of which
   * is resident, so removing an entry cannot renumber the ones after it. A retired entry keeps its
   * place and reads as "none" everywhere, until "Compact catalogs" renumbers every level at once.
   *
   * Project bookkeeping, not part of the entry as a file carries it: it is written and read by the
   * manifest alone (<code>project::save_project</code>), never by the shared JSON or binary
   * serializers below. A standalone level, tileset or rules file is a self-contained snapshot whose
   * entries are interned by name into whatever project reads it, so whether that project has an
   * entry of that name retired is the project's business and not the file's -- which is why
   * <code>project::intern_semantic</code> gives such a file the retired entry's id without bringing
   * the entry back. Keeping it out of those serializers is also what leaves every existing file
   * readable: the binary ones are positional, so a new field in them would move every byte after
   * it.
   */
  bool retired = false;
};

/// What can happen on a material that it has a sound for, in gft's own names (see EnumNames below)
enum class MaterialEvent : std::uint8_t
{
  /// Something ran into it at speed
  kCollisionHard,
  /// Something ran into it slowly
  kCollisionSoft,
  /// Something moving fast on it came to a stop
  kStoppingHard,
  /// Something is walking over it
  kWalking,
  /// Something is running over it
  kRunning,
  /// A door, or anything else that is opened, is opened. The material is the door's own
  kOpenPortal,
  /// And is closed again
  kClosePortal,
  /// An arrow is put to a bow by something standing on it, as is so of all that follow
  kEquipAmmo,
  /// A bow is drawn
  kLoadingRangedWeapon1,
  /// An arrow hits. gft has a sound for it, and nothing yet that plays it
  kRangedWeapon1ProjectileHit,
  /// Someone runs out of breath
  kPlayerStaminaDepleted,
  /// A sword is made ready
  kMeleeWeapon1Prepare,
  /// A sword is swung: the game takes this and the next in turn
  kMeleeWeapon1Swing1,
  kMeleeWeapon1Swing2,
};

inline constexpr std::size_t kMaterialEventCount = 14;

/// How many of them a binary file from before 0.23 has: up to kRunning
inline constexpr std::size_t kMaterialContactEventCount = 5;

/// The loudest a material's sound can be, which is how gft counts it: 0 to 100
inline constexpr float kMaxSoundVolume = 100.0F;

/// The sound that one MaterialEvent makes on a material
struct MaterialSound
{
  /// Project-relative path of the audio file; empty leaves the event to the game
  Path sound;
  /// 0 to kMaxSoundVolume
  float volume = kMaxSoundVolume;
  /// How fast it is played: 1 is as recorded, and higher is both quicker and higher
  float pitch = 1.0F;
  /// Played over and over until what is making it stops, as footsteps are
  bool loop = false;
};

/// An entry of the material catalog ("dirt", "stone", "snow", ...)
struct Material
{
  Name name;
  Color color = {150, 120, 90, 255};
  /// Movement friction multiplier
  float friction = 1.0F;
  /// Movement speed multiplier
  float speed = 1.0F;
  /// The game's own material that this one is, where it goes by another name there
  Name sound;
  /// Removed, but its id is still reserved; see SemanticType::retired
  bool retired = false;
  /// What it sounds like, one for each MaterialEvent
  std::array<MaterialSound, kMaterialEventCount> sounds = {};
};

/// What <code>event</code> sounds like on <code>material</code>
inline MaterialSound& sound_of(Material& material, MaterialEvent event)
{
  return material.sounds[static_cast<std::size_t>(event)];
}
inline const MaterialSound& sound_of(const Material& material, MaterialEvent event)
{
  return material.sounds[static_cast<std::size_t>(event)];
}

/**
 * @brief Gives an event of a material the audio file <code>path</code>, or with an empty one none
 *
 * One that had no sound starts from the defaults for that event: footsteps loop, since the game starts them
 * once and stops them when the walking stops, and an impact is played once. Changing the file of one that
 * had a sound keeps how loud and how fast it was set to be.
 */
void set_material_sound(Material& material, MaterialEvent event, std::string_view path);

/**
 * @brief One season of a project's year, and its climate
 *
 * A project has one or more seasons, cycled in order, and every level of it follows them. Tilesets
 * can provide per-season alternate tiles (and materials) keyed by season name.
 */
struct Season
{
  Name name;
  /// Length of the season, in game days
  std::uint32_t duration_days = 30;
  /// Mean temperature, degrees C
  float temperature = 15.0F;
  /// Mean precipitation, mm/day
  float precipitation = 2.0F;
  /// Relative humidity [0, 1]
  float humidity = 0.5F;
  /// Mean wind speed, m/s
  float wind = 3.0F;
  /// Snow that falls lies on the ground below this temperature, degrees C. Above it, it goes into it as rain does
  float snow_below = 0.0F;
  /// Snow on the ground melts as fast as it ever does from this temperature up, and slower the colder it is, down to
  /// <code>snow_below</code>
  float thaw_above = 12.0F;
  /// Color tint multiplied over the map when previewing this season
  Color tint = {255, 255, 255, 255};
};

// JSON (de)serialization of the above (see lvl/core/json.hpp for the conventions)
bool load(json::Reader& r, const Json& j, Extents& e);
void save(Json& j, const Extents& e);
bool load(json::Reader& r, const Json& j, SemanticType& v);
void save(Json& j, const SemanticType& v);
bool load(json::Reader& r, const Json& j, Material& v);
void save(Json& j, const Material& v);
bool load(json::Reader& r, const Json& j, Season& v);
void save(Json& j, const Season& v);

// Binary serialization
template <typename S> void serialize(S& s, Extents& e)
{
  s.value4b(e.width);
  s.value4b(e.height);
}

template <typename S> void serialize(S& s, TileRef& t)
{
  s.value2b(t.tileset);
  s.value2b(t.tile);
}

template <typename S> void serialize(S& s, SemanticType& v)
{
  s.object(v.name);
  s.object(v.color);
}

template <typename S> void serialize(S& s, MaterialSound& v)
{
  s.object(v.sound);
  s.value4b(v.volume);
  s.value4b(v.pitch);
  s.value1b(v.loop);
}

template <typename S> void serialize(S& s, Material& v)
{
  s.object(v.name);
  s.object(v.color);
  s.value4b(v.friction);
  s.value4b(v.speed);
  s.object(v.sound);
  if (binary::has_version(s, 2100))
  {
    const std::size_t count = binary::has_version(s, 2300) ? kMaterialEventCount : kMaterialContactEventCount;
    for (std::size_t i = 0; i < count; ++i)
    {
      s.object(v.sounds[i]);
    }
  }
}

template <typename S> void serialize(S& s, Season& v)
{
  s.object(v.name);
  s.value4b(v.duration_days);
  s.value4b(v.temperature);
  s.value4b(v.precipitation);
  s.value4b(v.humidity);
  s.value4b(v.wind);
  s.value4b(v.snow_below);
  s.object(v.tint);
  // Appended in 0.25: before it, it was up to the game, which had it be the same
  if (binary::has_version(s, 2500))
  {
    s.value4b(v.thaw_above);
  }
}

}  // namespace lvl::level

template <> struct lvl::EnumNames<lvl::level::Direction>
{
  static constexpr std::array<std::string_view, 8> kNames =
    {"north", "east", "south", "west", "north_east", "south_east", "south_west", "north_west"};
};

template <> struct lvl::EnumNames<lvl::level::MaterialEvent>
{
  static constexpr std::array<std::string_view, lvl::level::kMaterialEventCount> kNames = {
    "CollisionHard",
    "CollisionSoft",
    "StoppingHard",
    "Walking",
    "Running",
    "OpenPortal",
    "ClosePortal",
    "EquipAmmo",
    "LoadingRangedWeapon1",
    "RangedWeapon1ProjectileHit",
    "PlayerStaminaDepleted",
    "MeleeWeapon1Prepare",
    "MeleeWeapon1Swing1",
    "MeleeWeapon1Swing2"};
};
