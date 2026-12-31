/**
 * @copyright 2026-present Brian Cairl
 *
 * @file weather.hpp
 *
 * Full-screen weather: rain, snow, and the splashes they make where they land.
 *
 * gft already simulates weather per world tile -- humidity, wind, storms, and the `rain_shed`
 * that says "it is raining here, this hard, right now". What it reads to *draw* that is a table of
 * tiers per season (`shed_effects_by_season` in its root.json): a `rain_shed` threshold, the
 * sequence drawn over the world, the sequence drawn under it, and the statuses standing in it
 * applies. Until now that table was hand-written beside the game config, naming sprite sequences as
 * bare strings -- and every one of its four `underlay` names names nothing, so the impact splashes
 * have never drawn. That is the failure authoring it here is meant to end.
 *
 * Two things live here, and they are deliberately separate.
 *
 * **A `WeatherEffect` is one drawable sheet of weather**, and it is what makes an effect
 * *full-screen* rather than a sprite placed somewhere: a sequence (`level::SpriteSheet`'s, so these
 * are the animations the editor already cuts), tiled across the view, drifting, at an opacity and a
 * rate. The sequence says what a tile looks like and how big it is; everything else about covering
 * a screen with it is here, because none of it is a property of the art.
 *
 * **A `WeatherPattern` is what the weather does over a season**, as gft reads it: a list of tiers
 * per season, each a threshold and the effects at it. A project holds as many patterns as it likes
 * and a region names the one it follows, exactly as a level names a `RuleSet` -- a world of twenty
 * regions that all rain the same way says so once.
 *
 * A tier names its effects **by name**, as a scatter object names its group and a portal names its
 * level, so a pattern outlives what it was written against and an effect removed does not quietly
 * start drawing something else.
 */

#ifndef LVL_LEVEL_WEATHER_HPP
#define LVL_LEVEL_WEATHER_HPP

// C++ Standard Library
#include <cstdint>
#include <string_view>

// LVL
#include "lvl/core/fixed_string.hpp"
#include "lvl/core/json.hpp"
#include "lvl/core/memory.hpp"

namespace lvl::level
{

/// The most weather effects one project may hold
inline constexpr std::size_t kMaxWeatherEffects = 64;

/// The most patterns one project may hold
inline constexpr std::size_t kMaxWeatherPatterns = 32;

/// The most tiers one project's patterns may hold between them
inline constexpr std::size_t kMaxWeatherTiers = 256;

/**
 * @brief Where an effect is drawn against the world
 *
 * gft draws one pass over everything and one under it, which is what tells falling rain from the
 * splash it makes: the rain is in front of the character, the splash is on the ground behind them.
 */
enum class WeatherLayer : std::uint8_t
{
  /// Over the world and its objects -- the falling rain or snow itself
  kOverlay,
  /// Under them, on the ground -- the impact splash
  kUnderlay,
};

/**
 * @brief How an effect's tile repeats across the view
 *
 * A rain sheet is 32x128 pixels and a screen is not, so covering one means repeating the other.
 * Which way it repeats is the whole difference between rain (both ways, it falls everywhere) and a
 * band of fog or a cloud shadow that spans the width and sits at one height.
 */
enum class WeatherRepeat : std::uint8_t
{
  /// Tiled across and down -- rain, snow, anything that fills the view
  kBoth,
  /// Repeated across the view only, at the drift's own height
  kHorizontal,
  /// Repeated down the view only
  kVertical,
};

/**
 * @brief One drawable sheet of weather
 *
 * @see the file comment for why the drift, opacity and rate are here rather than on the sequence
 */
struct WeatherEffect
{
  /// What a pattern's tiers name this effect by
  Name name;
  /// The sprite sequence drawn, by the name it has in the project's sheets
  Name sequence;
  WeatherLayer layer = WeatherLayer::kOverlay;
  WeatherRepeat repeat = WeatherRepeat::kBoth;
  /// Frames a second the sequence runs at; 0 holds it on frame 0
  float fps = 12.0F;
  /// How fast the tiling slides, in pixels a second. Rain falls by drifting its own tile downward,
  /// so this is what makes a sheet of 8 frames into weather that moves rather than flickers
  float drift_x = 0.0F;
  float drift_y = 0.0F;
  /// Drawn at this opacity, in [0, 1]
  float opacity = 1.0F;
  /// Multiplied into every pixel, 0xAARRGGBB as gft writes a tint
  std::uint32_t tint = 0xFFFFFFFFU;
  /// Gaps left between repeats, in pixels, so a sparse effect need not be a sparse sheet
  int spacing_x = 0;
  int spacing_y = 0;
  /// Whether it is snow: where that falls and it is colder than Season::snow_below it lies on the ground. Anything
  /// else goes straight into it
  bool snow = false;
  /// Project-relative path of the audio played for as long as it falls; empty leaves it to the game
  Path sound;
  /// How loud that is, in [0, 1], as a region's tracks are
  float sound_level = 1.0F;
};

using WeatherEffects = memory::Vector<WeatherEffect>;

/**
 * @brief Whether an effect is called something with "snow" in it, however that is written
 *
 * It is what a new one starts as, and what one is taken for in a project from before 0.25, which could not say.
 */
bool is_named_for_snow(std::string_view name);

/// What standing in a tier's weather does, in gft's own five channels
struct WeatherStatuses
{
  std::int32_t cold = 0;
  std::int32_t wet = 0;
  std::int32_t slowed = 0;
  std::int32_t burning = 0;
  std::int32_t poisoned = 0;

  [[nodiscard]] bool any() const { return cold != 0 or wet != 0 or slowed != 0 or burning != 0 or poisoned != 0; }
};

bool operator==(const WeatherStatuses& lhs, const WeatherStatuses& rhs);
inline bool operator!=(const WeatherStatuses& lhs, const WeatherStatuses& rhs) { return !(lhs == rhs); }

/**
 * @brief One step of a pattern: what is drawn once the weather is at least this heavy
 *
 * The heaviest tier whose threshold the cell's <code>rain_shed</code> reaches is the one that
 * draws, so "a drizzle at 3, a downpour at 20" is two rows rather than a range to keep in step.
 *
 * An empty <code>season</code> means **every** season, the same rule a region's ambient track
 * keeps and for the same reason: a pattern that rains the same way all year says so in one row
 * rather than four that have to be kept identical.
 */
struct WeatherTier
{
  /// The season this tier applies in; empty = every season
  Name season;
  /// The `rain_shed` at or above which this tier draws
  std::int32_t level = 0;
  /// The effect drawn over the world; empty draws none
  Name overlay;
  /// The effect drawn under it -- the impact splash; empty draws none
  Name underlay;
  WeatherStatuses statuses;
};

/**
 * @brief What the weather does, for every region that names this pattern
 *
 * Its tiers are <code>count</code> entries of the project's one flat tier table starting at
 * <code>first</code> -- the same shape a tileset's groups and a scatter profile's objects use:
 * always packed, in the order the patterns are listed, with <code>validate_patterns</code> the
 * backstop that drops all of them rather than let one pattern read another's tiers.
 */
struct WeatherPattern
{
  /// What a region names this pattern by
  Name name;
  std::uint32_t first = 0;
  std::uint32_t count = 0;
};

using WeatherPatterns = memory::Vector<WeatherPattern>;

/// No such tier / no such pattern
inline constexpr std::size_t kNoWeatherTier = static_cast<std::size_t>(-1);
inline constexpr std::size_t kNoWeatherPattern = static_cast<std::size_t>(-1);

/// The pattern of that name, or `kNoWeatherPattern`
std::size_t find_pattern(const WeatherPatterns& patterns, std::string_view name);

/**
 * @brief Replaces (or adds) the pattern of <code>name</code> with these tiers
 *
 * Removes an existing pattern of that name first, so a pattern re-cut with fewer tiers does not
 * strand the old ones, and returns its index or `kNoWeatherPattern` if a capacity is reached.
 */
std::size_t set_pattern(
  WeatherPatterns& patterns,
  memory::Vector<WeatherTier>& table,
  std::string_view name,
  const WeatherTier* tiers,
  std::size_t count);

/// Drops a pattern, compacting the tier table the later patterns span
void remove_pattern(WeatherPatterns& patterns, memory::Vector<WeatherTier>& table, std::size_t index);

/**
 * @brief Drops every pattern whose tiers do not pack the table exactly
 *
 * A file whose patterns do not span the table cannot say which tiers are whose, and a pattern
 * reading another's tiers is worse than a project with no weather, so all of them go. Returns how
 * many were dropped.
 */
std::size_t validate_patterns(WeatherPatterns& patterns, memory::Vector<WeatherTier>& table);

/**
 * @brief The tier that draws in <code>season</code> at <code>shed</code>, or `kNoWeatherTier`
 *
 * The heaviest tier whose <code>level</code> the shed reaches, counting a tier with no season as
 * applying in every one -- but preferring a tier that names this season at the same level, so a
 * pattern can say "rain all year, except snow in winter" without the two fighting.
 */
std::size_t tier_at(
  const WeatherPatterns& patterns,
  const memory::Vector<WeatherTier>& table,
  std::size_t pattern,
  std::string_view season,
  std::int32_t shed);

/// The effect of that name, or `kNoWeatherEffect`
inline constexpr std::size_t kNoWeatherEffect = static_cast<std::size_t>(-1);
std::size_t find_effect(const WeatherEffects& effects, std::string_view name);

}  // namespace lvl::level

namespace lvl
{

template <> struct EnumNames<level::WeatherLayer>
{
  static constexpr std::array<std::string_view, 2> kNames = {"overlay", "underlay"};
};

template <> struct EnumNames<level::WeatherRepeat>
{
  static constexpr std::array<std::string_view, 3> kNames = {"both", "horizontal", "vertical"};
};

}  // namespace lvl

#endif  // LVL_LEVEL_WEATHER_HPP
