/**
 * @copyright 2026-present Brian Cairl
 *
 * @file objects.hpp
 *
 * Level objects live in an EnTT registry (whose storage is in the level's arena). Each kind of
 * object is a set of plain-data components:
 *
 * - portal:     Position + Extent + Label + Portal
 * - region:     Position + Extent + Label + Region (an area with a biome and ambient audio)
 * - region track: RegionTrack (references its region entity, the way PathEdge references its nodes)
 * - path node:  Position + PathNode
 * - path edge:  PathEdge (references two path-node entities)
 * - marker:     Position + Label + Marker (spawn points, item drops, ...)
 *
 * Systems (editing tools, serializers, renderers) are free functions over registry views.
 */
#pragma once

// C++ Standard Library
#include <array>
#include <cstdint>
#include <string_view>

// EnTT
#include <entt/entt.hpp>

// LVL
#include "lvl/core/fixed_string.hpp"
#include "lvl/core/memory.hpp"
#include "lvl/level/grid.hpp"
#include "lvl/level/types.hpp"

namespace lvl::level
{

/// Entity registry with arena-backed storage
using Registry = entt::basic_registry<entt::entity, memory::ArenaAllocator<entt::entity>>;

using Entity = entt::entity;

inline constexpr Entity kNullEntity = entt::null;

/// Position in cell units (fractional: objects need not snap to cells)
struct Position
{
  float x = 0.0F;
  float y = 0.0F;
};

/// Size in cell units
struct Extent
{
  float width = 1.0F;
  float height = 1.0F;
};

/// Display / lookup name
struct Label
{
  Name name;
};

/**
 * @brief A transition to another level (or another place in this one)
 *
 * The game moves the player stepping into this portal's area to portal <code>target_portal</code> of
 * level <code>target_level</code>. Where they are put there, and the way they face, is the business of the
 * portal they come out of: its <code>arrival_offset</code> and its <code>exit</code>.
 */
struct Portal
{
  /**
   * @brief Name of the destination level, as its project's index knows it (empty = this level)
   *
   * A name, not a path, because names are the project's reference currency and a name survives the
   * level's file being moved or renamed within <code>levels/</code>. It was a path before projects;
   * the loaders migrate one by matching the file it names to a member
   * (<code>project::migrate_portal_targets</code>), which is why a file still carries a
   * <code>Path</code>-wide field.
   */
  Name target_level;
  /// Name of the destination portal in that level
  Name target_portal;
  /// Direction the player faces when arriving through this portal
  Direction exit = Direction::kSouth;
  /// Requires an interaction (e.g. a door) rather than triggering on overlap
  bool interact = false;
  /**
   * @brief Where whoever comes out of this portal is put, in cells from the middle of its area
   *
   * From the middle rather than a place on the map, so that it goes along when the portal is moved.
   */
  Position arrival_offset;
  /**
   * @brief Name of the static that is this portal's door, or empty for one that is always open
   *
   * The game lets nobody in while it is anything but Active, and shuts it behind whoever comes out.
   */
  Name door;
};

/// Where on the map whoever comes out of a portal is put, in cells
[[nodiscard]] constexpr Position arrival_of(Position position, Extent extent, const Portal& portal)
{
  return Position{
    position.x + extent.width * 0.5F + portal.arrival_offset.x,
    position.y + extent.height * 0.5F + portal.arrival_offset.y};
}

/// The arrival offset that is a cell clear of a portal of size <code>extent</code>, on the side <code>exit</code> faces
[[nodiscard]] constexpr Position offset_in_front(Extent extent, Direction exit)
{
  const Cell d = step(Cell{0, 0}, exit);
  return Position{
    static_cast<float>(d.x) * (extent.width * 0.5F + 1.0F), static_cast<float>(d.y) * (extent.height * 0.5F + 1.0F)};
}

/// Feedback delay-line parameters (mirrors gft's data::DelayParams). wet == 0 disables the stage.
struct DelayParams
{
  /// Mix of delayed signal blended back into the output, in [0, 1]
  float wet = 0.0F;
  /// Delay time, in seconds
  float time_s = 0.0F;
  /// Feedback gain fed back into the delay line, in [0, 1)
  float feedback = 0.0F;
};

/// Schroeder-style reverb parameters (mirrors gft's data::ReverbParams). wet == 0 disables it.
struct ReverbParams
{
  /// Mix of reverberated signal blended back into the output, in [0, 1]
  float wet = 0.0F;
  /// Perceived room size, in [0, 1]
  float room_size = 0.0F;
  /// High-frequency damping applied to the reverb tail, in [0, 1]
  float damping = 0.0F;
};

/// Half of the day/night cycle a thing applies to
enum class DayNight : std::uint8_t
{
  kDay,
  kNight,
};

/**
 * @brief A rectangular area of the level with a climate identity and an acoustic character
 *
 * This is what the game reads to decide what a place *is*: which biome it follows and what it
 * sounds like. It is deliberately a rectangle and deliberately an entity rather than an entry in a
 * vector -- it has an area the user drags and resizes in the viewport, exactly as a portal does, so
 * it is the same <code>Position + Extent + Label</code> composition.
 *
 * It is not the semantic layer. Regions overlap on purpose -- a catch-all covering the whole map
 * with a temple and a tundra box inside it -- and the game mixes the overlapping ones by proximity
 * rather than choosing one. Per-cell semantics are exclusive and so cannot express that.
 */
struct Region
{
  /// Names a game-side biome ("tundra", "temple"); empty = none, so the region follows the world
  Name biome;
  /**
   * @brief The weather pattern this region follows in **every** season, by name; empty = none
   *
   * Named rather than indexed, as a portal names its level, so a pattern removed or reordered does
   * not quietly start raining something else. There is deliberately no fallback to the project's
   * first pattern: a region with no weather has none, which is the ordinary case.
   *
   * A season that wants a different pattern says so with a <code>RegionWeather</code> row, which
   * beats this -- the same rule a pattern's own tiers keep. This stays a plain field because one
   * pattern all year is the ordinary case and should cost one combo, not a list.
   */
  Name weather;
  DelayParams delay;
  ReverbParams reverb;
};

/**
 * @brief One ambient track slot of a region
 *
 * Its own entity referencing its region, the way <code>PathEdge</code> references its endpoints and
 * <code>PathNode</code> its graph: a region has any number of tracks and they are added and deleted
 * one at a time.
 *
 * An empty <code>season</code> means **every** season, which is deliberate rather than a shortcut.
 * The game's per-season track table requires a track to be listed in every slot it should play in,
 * and it sums volumes per *track*, so one present in several slots holds a constant volume across a
 * season transition instead of fading. So one row here expanding into every slot it covers is how
 * "always-on ambience" is said once, and said correctly.
 */
struct RegionTrack
{
  /// The region this track belongs to
  Entity region = kNullEntity;
  /// Project-relative path of the audio asset
  Path track;
  /// Name of the season this plays in; empty = every season
  Name season;
  DayNight day_night = DayNight::kDay;
  /// Volume, in [0, 1]
  float level = 1.0F;
};

/**
 * @brief One season's weather pattern for a region, where it differs from the region's own
 *
 * Its own entity referencing its region, exactly as <code>RegionTrack</code> is and for the same
 * reason: a region has any number of these and they are added and deleted one at a time.
 *
 * <code>Region::weather</code> is what a region follows in every season, and a row here **overrides
 * it for the season it names** -- so "rain all year, arctic in winter" is one field and one row
 * rather than a pattern per season. That is the rule a pattern's own tiers already keep, where a
 * tier naming the season beats the all-year one; keeping the two the same means there is one thing
 * to know about seasons and weather rather than two.
 *
 * It exists because a region could otherwise only follow one pattern, and making it follow two
 * meant merging their tiers into a third -- which defeats patterns being shared between regions in
 * the first place. The pattern is NAMED, as the region's own is, so one removed does not quietly
 * start raining something else.
 *
 * A row with an empty season names no season and is therefore ignored; the region's own field is
 * what "every season" means. That asymmetry with <code>RegionTrack</code> is deliberate: a track
 * list has no single all-season slot to fall back to, and this does.
 */
struct RegionWeather
{
  /// The region this applies to
  Entity region = kNullEntity;
  /// Name of the season it applies in; a row naming none is ignored
  Name season;
  /// The weather pattern that season follows, by name; empty = no weather that season
  Name pattern;
};

/// Index of a path graph within a level
using GraphId = std::uint16_t;

/// A node of path graph <code>graph</code>
struct PathNode
{
  GraphId graph = 0;
  /// How long whoever comes to this node stands there before going on, in seconds
  float wait = 0.0F;
};

/// An edge between two path nodes (of the same graph)
struct PathEdge
{
  Entity from = kNullEntity;
  Entity to = kNullEntity;
  /// Traversal cost multiplier
  float cost = 1.0F;
  /// Traversable in both directions
  bool bidirectional = true;
};

/// What a path graph describes
enum class GraphKind : std::uint8_t
{
  kRoad,
  kPatrol,
  kRiver,
  kNavigation,
};

/// Metadata of one path graph (its nodes/edges are entities)
struct PathGraph
{
  Name name;
  GraphKind kind = GraphKind::kRoad;
  Color color = {255, 210, 60, 255};
  bool visible = true;
};

/// A generic point of interest (spawn point, item, light, ...)
struct Marker
{
  /// Game-defined type ("spawn", "chest", ...)
  Name type;
};

/// Editor-only tag: the entity is selected
struct Selected
{};

/// Creates a portal entity
Entity create_portal(Registry& registry, std::string_view name, Position position, Extent extent, const Portal& portal);

/// Creates a region entity
Entity create_region(Registry& registry, std::string_view name, Position position, Extent extent, const Region& region);

/// Creates an ambient-track entity belonging to <code>region</code> (asserts it is one)
Entity create_region_track(Registry& registry, Entity region, const RegionTrack& track);

/**
 * @brief Gives <code>season</code> its own weather pattern in <code>region</code>
 *
 * Replaces the row that season already has rather than adding a second, since two rows naming one
 * season is a coin toss over which the region follows. Returns the row's entity.
 */
Entity create_region_weather(Registry& registry, Entity region, std::string_view season, std::string_view pattern);

/// Destroys a region and every track belonging to it
void destroy_region(Registry& registry, Entity region);

/**
 * @brief The weather pattern <code>region</code> follows in <code>season</code>, by name
 *
 * The row naming that season if there is one, and the region's own <code>weather</code> otherwise.
 * One function so that every consumer -- the panel, the viewport, a game reading the level -- asks
 * the question the same way, and an empty answer means "no weather here" rather than "look
 * elsewhere".
 *
 * A row whose season is empty is skipped: the region's own field is already what every season
 * means, and a row claiming to be a second one would be a quieter way of saying the same thing.
 */
[[nodiscard]] Name region_pattern(const Registry& registry, Entity region, std::string_view season);

/// Index of the row giving <code>region</code> its pattern in <code>season</code>, or kNullEntity
[[nodiscard]] Entity find_region_weather(const Registry& registry, Entity region, std::string_view season);

/// The region named <code>name</code>, or kNullEntity
Entity find_region(const Registry& registry, std::string_view name);

/// Creates a path node entity
Entity create_path_node(Registry& registry, GraphId graph, Position position);

/// Creates a path edge entity between two nodes (asserts both are nodes of the same graph)
Entity create_path_edge(Registry& registry, Entity from, Entity to, float cost = 1.0F, bool bidirectional = true);

/// Creates a marker entity
Entity create_marker(Registry& registry, std::string_view name, std::string_view type, Position position);

/// Destroys a path node and every edge touching it
void destroy_path_node(Registry& registry, Entity node);

/// Destroys every node/edge of <code>graph</code>, and renumbers nodes of graphs after it
void destroy_path_graph(Registry& registry, GraphId graph);

/// The portal named <code>name</code>, or kNullEntity
Entity find_portal(const Registry& registry, std::string_view name);

/// The entity whose area (portal/marker) or node position is nearest <code>p</code> within
/// <code>radius</code> cells, or kNullEntity
Entity pick(const Registry& registry, Position p, float radius);

/**
 * @brief The entity whose area contains <code>p</code>, or whose position is nearest it, among
 *        regions alone
 *
 * Regions are picked separately from everything else because a region is usually the largest area
 * on the map -- a catch-all covering all of it is the ordinary case -- so letting one compete with
 * the portals and markers standing inside it would make them unselectable. The smallest containing
 * region wins, so a box nested in the catch-all can still be taken.
 */
Entity pick_region(const Registry& registry, Position p);

/// Whether nothing of an area is on the map, and so nobody ever gets to it
bool is_off_map(Extents map, Position position, Extent extent);

/**
 * @brief Shortest path between two nodes of one graph (Dijkstra over edge length * cost)
 *
 * Writes the node sequence into <code>out</code> (empty if unreachable). Used to preview routes.
 */
void shortest_path(const Registry& registry, Entity from, Entity to, memory::Vector<Entity>& out);

/// What a path graph is like to go along from one end to the other
struct PathShape
{
  std::size_t nodes = 0;
  /// Its ends meet
  bool closed = false;
  /// There is a node with more than one way on, so some of it is never come to
  bool forks = false;
  /// It is in several pieces, and only one is ever gone along
  bool in_pieces = false;
};

/// The shape of path graph <code>graph</code>, whichever way its edges go
[[nodiscard]] PathShape path_shape(const Registry& registry, GraphId graph);

}  // namespace lvl::level

template <> struct lvl::EnumNames<lvl::level::GraphKind>
{
  static constexpr std::array<std::string_view, 4> kNames = {"road", "patrol", "river", "navigation"};
};

template <> struct lvl::EnumNames<lvl::level::DayNight>
{
  static constexpr std::array<std::string_view, 2> kNames = {"day", "night"};
};
