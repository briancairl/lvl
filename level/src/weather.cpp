/**
 * @copyright 2026-present Brian Cairl
 *
 * @file weather.cpp
 */

// C++ Standard Library
#include <algorithm>

// LVL
#include "lvl/core/logging.hpp"
#include "lvl/level/weather.hpp"

namespace lvl::level
{

bool operator==(const WeatherStatuses& lhs, const WeatherStatuses& rhs)
{
  return lhs.cold == rhs.cold and lhs.wet == rhs.wet and lhs.slowed == rhs.slowed and lhs.burning == rhs.burning and
    lhs.poisoned == rhs.poisoned;
}

bool is_named_for_snow(std::string_view name)
{
  constexpr std::string_view kSnow{"snow"};
  return std::search(name.begin(), name.end(), kSnow.begin(), kSnow.end(), [](char a, char b) {
           return ((a >= 'A' and a <= 'Z') ? static_cast<char>(a - 'A' + 'a') : a) == b;
         }) != name.end();
}

std::size_t find_effect(const WeatherEffects& effects, std::string_view name)
{
  for (std::size_t i = 0; i < effects.size(); ++i)
  {
    if (effects[i].name == name)
    {
      return i;
    }
  }
  return kNoWeatherEffect;
}

std::size_t find_pattern(const WeatherPatterns& patterns, std::string_view name)
{
  for (std::size_t i = 0; i < patterns.size(); ++i)
  {
    if (patterns[i].name == name)
    {
      return i;
    }
  }
  return kNoWeatherPattern;
}

void remove_pattern(WeatherPatterns& patterns, memory::Vector<WeatherTier>& table, std::size_t index)
{
  if (index >= patterns.size())
  {
    return;
  }
  const WeatherPattern gone = patterns[index];
  const std::size_t first = std::min<std::size_t>(gone.first, table.size());
  const std::size_t last = std::min<std::size_t>(first + gone.count, table.size());
  table.erase(table.begin() + static_cast<std::ptrdiff_t>(first), table.begin() + static_cast<std::ptrdiff_t>(last));
  patterns.erase(patterns.begin() + static_cast<std::ptrdiff_t>(index));
  // Everything after it in the one flat table has moved down by what went
  const std::uint32_t removed = static_cast<std::uint32_t>(last - first);
  for (WeatherPattern& p : patterns)
  {
    if (p.first >= gone.first + removed)
    {
      p.first -= removed;
    }
  }
}

std::size_t set_pattern(
  WeatherPatterns& patterns,
  memory::Vector<WeatherTier>& table,
  std::string_view name,
  const WeatherTier* tiers,
  std::size_t count)
{
  if (name.empty() or count == 0 or tiers == nullptr)
  {
    return kNoWeatherPattern;
  }
  // Replaced rather than added beside, so a pattern re-cut with fewer tiers strands none
  if (const std::size_t at = find_pattern(patterns, name); at != kNoWeatherPattern)
  {
    remove_pattern(patterns, table, at);
  }
  if (patterns.size() + 1 > kMaxWeatherPatterns or table.size() + count > kMaxWeatherTiers)
  {
    return kNoWeatherPattern;
  }
  WeatherPattern added;
  added.name.assign(name);
  added.first = static_cast<std::uint32_t>(table.size());
  added.count = static_cast<std::uint32_t>(count);
  for (std::size_t i = 0; i < count; ++i)
  {
    table.push_back(tiers[i]);
  }
  // Sorted by level so "the heaviest tier the shed reaches" is a walk from the back
  std::stable_sort(
    table.begin() + static_cast<std::ptrdiff_t>(added.first),
    table.end(),
    [](const WeatherTier& a, const WeatherTier& b) { return a.level < b.level; });
  patterns.push_back(added);
  return patterns.size() - 1;
}

std::size_t validate_patterns(WeatherPatterns& patterns, memory::Vector<WeatherTier>& table)
{
  std::size_t next = 0;
  bool packed = true;
  for (const WeatherPattern& p : patterns)
  {
    if (p.name.empty() or p.count == 0 or p.first != next)
    {
      packed = false;
      break;
    }
    next += p.count;
  }
  if (packed and next == table.size())
  {
    return 0;
  }
  const std::size_t dropped = patterns.size();
  patterns.clear();
  table.clear();
  return dropped;
}

std::size_t tier_at(
  const WeatherPatterns& patterns,
  const memory::Vector<WeatherTier>& table,
  std::size_t pattern,
  std::string_view season,
  std::int32_t shed)
{
  if (pattern >= patterns.size())
  {
    return kNoWeatherTier;
  }
  const WeatherPattern& p = patterns[pattern];
  const std::size_t first = std::min<std::size_t>(p.first, table.size());
  const std::size_t last = std::min<std::size_t>(first + p.count, table.size());
  std::size_t best = kNoWeatherTier;
  bool best_named = false;
  for (std::size_t i = first; i < last; ++i)
  {
    const WeatherTier& t = table[i];
    const bool named = !t.season.empty();
    if (named and t.season != season)
    {
      continue;
    }
    if (t.level > shed)
    {
      continue;
    }
    if (best == kNoWeatherTier)
    {
      best = i;
      best_named = named;
      continue;
    }
    // Heaviest wins; at the same level a tier that names this season beats the all-year one, so
    // "rain all year, snow in winter" is two rows that do not fight
    if (t.level > table[best].level or (t.level == table[best].level and named and !best_named))
    {
      best = i;
      best_named = named;
    }
  }
  return best;
}

}  // namespace lvl::level
