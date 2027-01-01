/**
 * @copyright 2026-present Brian Cairl
 *
 * @file objects.cpp
 */

// C++ Standard Library
#include <algorithm>
#include <cmath>
#include <limits>

// LVL
#include "lvl/level/objects.hpp"

namespace lvl::level
{

Entity create_portal(Registry& registry, std::string_view name, Position position, Extent extent, const Portal& portal)
{
  const Entity e = registry.create();
  registry.emplace<Position>(e, position);
  registry.emplace<Extent>(e, extent);
  registry.emplace<Label>(e, Label{Name{name}});
  registry.emplace<Portal>(e, portal);
  return e;
}

Entity create_region(Registry& registry, std::string_view name, Position position, Extent extent, const Region& region)
{
  const Entity e = registry.create();
  registry.emplace<Position>(e, position);
  registry.emplace<Extent>(e, extent);
  registry.emplace<Label>(e, Label{Name{name}});
  registry.emplace<Region>(e, region);
  return e;
}

Entity create_region_track(Registry& registry, Entity region, const RegionTrack& track)
{
  LVL_ASSERT(registry.valid(region) and registry.all_of<Region>(region)) << "a track must belong to a region";
  const Entity e = registry.create();
  RegionTrack value = track;
  value.region = region;
  registry.emplace<RegionTrack>(e, value);
  return e;
}

Entity create_region_weather(
  Registry& registry,
  const Entity region,
  const std::string_view season,
  const std::string_view pattern)
{
  LVL_ASSERT(registry.valid(region) and registry.all_of<Region>(region))
    << "a season's weather must belong to a region";
  // Replace the row that season already has rather than adding a second: two rows naming one season
  // is a coin toss over which the region follows, which is the fault the lookup cannot resolve
  if (const Entity had = find_region_weather(registry, region, season); had != kNullEntity)
  {
    RegionWeather& value = registry.get<RegionWeather>(had);
    value.pattern.assign(pattern);
    return had;
  }
  const Entity e = registry.create();
  RegionWeather value;
  value.region = region;
  value.season.assign(season);
  value.pattern.assign(pattern);
  registry.emplace<RegionWeather>(e, value);
  return e;
}

void destroy_region(Registry& registry, Entity region)
{
  // Collect first: destroying while iterating a view of the same storage is not allowed
  constexpr std::size_t kMaxBatch = 256;
  Entity doomed[kMaxBatch];
  for (bool more = true; more;)
  {
    std::size_t n = 0;
    more = false;
    for (auto [e, track] : registry.view<RegionTrack>().each())
    {
      if (track.region == region)
      {
        if (n == kMaxBatch)
        {
          more = true;
          break;
        }
        doomed[n++] = e;
      }
    }
    registry.destroy(doomed, doomed + n);
  }
  // And its per-season weather rows, for the same reason: they reference a region that is going
  for (bool more = true; more;)
  {
    std::size_t n = 0;
    more = false;
    for (auto [e, weather] : registry.view<RegionWeather>().each())
    {
      if (weather.region == region)
      {
        if (n == kMaxBatch)
        {
          more = true;
          break;
        }
        doomed[n++] = e;
      }
    }
    registry.destroy(doomed, doomed + n);
  }
  registry.destroy(region);
}

Entity find_region_weather(const Registry& registry, const Entity region, const std::string_view season)
{
  if (season.empty())
  {
    return kNullEntity;
  }
  for (auto [e, weather] : registry.view<RegionWeather>().each())
  {
    if (weather.region == region and weather.season == season)
    {
      return e;
    }
  }
  return kNullEntity;
}

Name region_pattern(const Registry& registry, const Entity region, const std::string_view season)
{
  if (const Entity row = find_region_weather(registry, region, season); row != kNullEntity)
  {
    return registry.get<RegionWeather>(row).pattern;
  }
  // The region's own field is what every season follows, and is the answer wherever no season has
  // been given one of its own
  const auto* own = registry.try_get<Region>(region);
  return (own == nullptr) ? Name{} : own->weather;
}

Entity find_region(const Registry& registry, std::string_view name)
{
  for (auto [e, label, region] : registry.view<Label, Region>().each())
  {
    if (label.name == name)
    {
      return e;
    }
  }
  return kNullEntity;
}

Entity create_path_node(Registry& registry, GraphId graph, Position position)
{
  const Entity e = registry.create();
  registry.emplace<Position>(e, position);
  registry.emplace<PathNode>(e, PathNode{.graph = graph});
  return e;
}

Entity create_path_edge(Registry& registry, Entity from, Entity to, float cost, bool bidirectional)
{
  LVL_ASSERT(registry.all_of<PathNode>(from) and registry.all_of<PathNode>(to)) << "edge endpoints must be path nodes";
  LVL_ASSERT_EQ(registry.get<PathNode>(from).graph, registry.get<PathNode>(to).graph)
    << "edge endpoints must belong to the same graph";
  const Entity e = registry.create();
  registry.emplace<PathEdge>(e, PathEdge{.from = from, .to = to, .cost = cost, .bidirectional = bidirectional});
  return e;
}

Entity create_marker(Registry& registry, std::string_view name, std::string_view type, Position position)
{
  const Entity e = registry.create();
  registry.emplace<Position>(e, position);
  registry.emplace<Label>(e, Label{Name{name}});
  registry.emplace<Marker>(e, Marker{Name{type}});
  return e;
}

void destroy_path_node(Registry& registry, Entity node)
{
  // Collect first: destroying while iterating a view of the same storage is not allowed
  constexpr std::size_t kMaxBatch = 256;
  Entity doomed[kMaxBatch];
  for (bool more = true; more;)
  {
    std::size_t n = 0;
    more = false;
    for (auto [e, edge] : registry.view<PathEdge>().each())
    {
      if (edge.from == node or edge.to == node)
      {
        if (n == kMaxBatch)
        {
          more = true;
          break;
        }
        doomed[n++] = e;
      }
    }
    registry.destroy(doomed, doomed + n);
  }
  registry.destroy(node);
}

void destroy_path_graph(Registry& registry, GraphId graph)
{
  constexpr std::size_t kMaxBatch = 256;
  Entity doomed[kMaxBatch];
  for (bool more = true; more;)
  {
    std::size_t n = 0;
    more = false;
    for (auto [e, node] : registry.view<PathNode>().each())
    {
      if (node.graph == graph)
      {
        if (n == kMaxBatch)
        {
          more = true;
          break;
        }
        doomed[n++] = e;
      }
    }
    for (std::size_t i = 0; i < n; ++i)
    {
      destroy_path_node(registry, doomed[i]);
    }
  }
  for (auto [e, node] : registry.view<PathNode>().each())
  {
    if (node.graph > graph)
    {
      --node.graph;
    }
  }
}

Entity find_portal(const Registry& registry, std::string_view name)
{
  for (auto [e, label, portal] : registry.view<Label, Portal>().each())
  {
    if (label.name == name)
    {
      return e;
    }
  }
  return kNullEntity;
}

Entity pick(const Registry& registry, Position p, float radius)
{
  Entity best = kNullEntity;
  float best_d2 = radius * radius;
  // Area objects: inside their extent counts as distance 0. Regions are left out -- a catch-all
  // region covering the whole map would otherwise swallow every portal and marker standing in it;
  // pick_region is how one is taken.
  for (auto [e, pos, ext] : registry.view<Position, Extent>().each())
  {
    if (registry.all_of<Region>(e))
    {
      continue;
    }
    if (p.x >= pos.x and p.y >= pos.y and p.x <= pos.x + ext.width and p.y <= pos.y + ext.height)
    {
      return e;
    }
  }
  for (auto [e, pos] : registry.view<Position>().each())
  {
    if (registry.all_of<Region>(e))
    {
      continue;
    }
    const float dx = pos.x - p.x;
    const float dy = pos.y - p.y;
    if (const float d2 = dx * dx + dy * dy; d2 <= best_d2)
    {
      best_d2 = d2;
      best = e;
    }
  }
  return best;
}

bool is_off_map(Extents map, Position position, Extent extent)
{
  return !(
    position.x < static_cast<float>(map.width) and position.y < static_cast<float>(map.height) and
    position.x + extent.width > 0.0F and position.y + extent.height > 0.0F);
}

Entity pick_region(const Registry& registry, Position p)
{
  Entity best = kNullEntity;
  float best_area = std::numeric_limits<float>::infinity();
  for (auto [e, pos, ext, region] : registry.view<Position, Extent, Region>().each())
  {
    if (p.x < pos.x or p.y < pos.y or p.x > pos.x + ext.width or p.y > pos.y + ext.height)
    {
      continue;
    }
    // The smallest containing region, so a box nested inside the catch-all is still reachable
    if (const float area = ext.width * ext.height; area < best_area)
    {
      best_area = area;
      best = e;
    }
  }
  return best;
}

void shortest_path(const Registry& registry, Entity from, Entity to, memory::Vector<Entity>& out)
{
  out.clear();
  if (
    !registry.valid(from) or !registry.valid(to) or !registry.all_of<PathNode>(from) or !registry.all_of<PathNode>(to))
  {
    return;
  }
  // Dense indices for the graph's nodes
  const GraphId graph = registry.get<PathNode>(from).graph;
  memory::Vector<Entity> nodes{out.get_allocator()};
  for (auto [e, node] : registry.view<PathNode>().each())
  {
    if (node.graph == graph)
    {
      nodes.push_back(e);
    }
  }
  const auto index_of = [&nodes](Entity e) {
    return static_cast<std::size_t>(std::find(nodes.begin(), nodes.end(), e) - nodes.begin());
  };
  const std::size_t n = nodes.size();
  memory::Vector<float> dist(
    n, std::numeric_limits<float>::infinity(), memory::ArenaAllocator<float>{out.get_allocator()});
  memory::Vector<std::size_t> prev(n, n, memory::ArenaAllocator<std::size_t>{out.get_allocator()});
  memory::Vector<bool> done(n, false, memory::ArenaAllocator<bool>{out.get_allocator()});
  const std::size_t source = index_of(from);
  const std::size_t target = index_of(to);
  dist[source] = 0.0F;
  // O(n^2) Dijkstra: graphs are editor-sized (hundreds of nodes)
  for (std::size_t iter = 0; iter < n; ++iter)
  {
    std::size_t u = n;
    for (std::size_t i = 0; i < n; ++i)
    {
      if (!done[i] and (u == n or dist[i] < dist[u]))
      {
        u = i;
      }
    }
    if (u == n or std::isinf(dist[u]) or u == target)
    {
      break;
    }
    done[u] = true;
    for (auto [e, edge] : registry.view<PathEdge>().each())
    {
      std::size_t v = n;
      if (edge.from == nodes[u])
      {
        v = index_of(edge.to);
      }
      else if (edge.bidirectional and edge.to == nodes[u])
      {
        v = index_of(edge.from);
      }
      if (v >= n or done[v])
      {
        continue;
      }
      const auto& a = registry.get<Position>(nodes[u]);
      const auto& b = registry.get<Position>(nodes[v]);
      const float length = std::hypot(a.x - b.x, a.y - b.y) * edge.cost;
      if (dist[u] + length < dist[v])
      {
        dist[v] = dist[u] + length;
        prev[v] = u;
      }
    }
  }
  if (std::isinf(dist[target]))
  {
    return;
  }
  for (std::size_t i = target; i != n; i = prev[i])
  {
    out.push_back(nodes[i]);
  }
  std::reverse(out.begin(), out.end());
}

PathShape path_shape(const Registry& registry, GraphId graph)
{
  PathShape shape;
  const auto edges = registry.view<PathEdge>();
  // An end of it if there is one, or else any node will do: a loop has none
  Entity start = kNullEntity;
  bool from_end = false;
  for (auto [e, node] : registry.view<PathNode>().each())
  {
    if (node.graph != graph)
    {
      continue;
    }
    std::size_t touching = 0;
    for (auto [edge_e, edge] : edges.each())
    {
      touching += (edge.from != edge.to and (edge.from == e or edge.to == e)) ? 1 : 0;
    }
    ++shape.nodes;
    shape.forks = shape.forks or touching > 2;
    if (start == kNullEntity or (touching < 2 and !from_end))
    {
      start = e;
      from_end = touching < 2;
    }
  }
  if (shape.nodes == 0 or shape.forks)
  {
    return shape;
  }
  // With no more than two edges to a node there is one way to go, which is the edge it did not come by
  std::size_t walked = 1;
  Entity at = start;
  Entity came_by = kNullEntity;
  for (bool more = true; more;)
  {
    more = false;
    for (auto [edge_e, edge] : edges.each())
    {
      if (edge_e == came_by or edge.from == edge.to or (edge.from != at and edge.to != at))
      {
        continue;
      }
      at = (edge.from == at) ? edge.to : edge.from;
      came_by = edge_e;
      shape.closed = at == start;
      more = !shape.closed;
      walked += more ? 1 : 0;
      break;
    }
  }
  shape.in_pieces = walked < shape.nodes;
  return shape;
}

}  // namespace lvl::level
