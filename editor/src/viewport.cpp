/**
 * @copyright 2026-present Brian Cairl
 *
 * @file viewport.cpp
 *
 * The map canvas: navigation (pan with middle mouse / space+drag / pan tool / arrow keys; zoom with
 * the wheel around the cursor), drawing (tiles from atlases when zoomed in, per-layer overlay
 * textures for other kinds and when zoomed out), objects, and the editing tools (including
 * auto-tiled painting, which re-fills the band around what was painted from the adjacency rules).
 */

// C++ Standard Library
#include <algorithm>
#include <cmath>
#include <limits>

// Dear ImGui
#include <imgui.h>
#include <imgui_internal.h>

// LVL
#include "internal.hpp"
#include "lvl/core/logging.hpp"
#include "lvl/level/accumulation.hpp"
#include "lvl/procgen/autotile.hpp"
#include "lvl/render/preview.hpp"

namespace lvl::editor
{

WeatherSpan weather_span(const float origin, const float size, const float tile, const float offset, const bool tiled)
{
  if (tiled)
  {
    // A tiled axis starts a whole tile before the view and is pulled back by the phase, so the
    // sheet slides in from off the edge rather than appearing at it
    return WeatherSpan{origin - offset - tile, origin + size};
  }
  // An axis that does NOT tile is one band, and it has to be anchored inside the view. There is
  // nothing for a phase to wrap against on an axis drawn once, so pulling the band back by one --
  // which is what the tiled case does to slide -- put it a whole tile above (or left of) the
  // canvas, where it drew nothing at all. `to` only has to clear `from` for the loop to run once.
  return WeatherSpan{origin, origin + 1.0F};
}

namespace
{

using namespace level;

/// Per-frame viewport geometry
struct Canvas
{
  ImVec2 origin;
  ImVec2 size;
  float scale;
  ImDrawList* draw;

  [[nodiscard]] ImVec2 to_screen(const View& v, float cx, float cy) const
  {
    return ImVec2{origin.x + (cx - v.x) * scale, origin.y + (cy - v.y) * scale};
  }

  [[nodiscard]] ImVec2 to_cells(const View& v, ImVec2 p) const
  {
    return ImVec2{v.x + (p.x - origin.x) / scale, v.y + (p.y - origin.y) / scale};
  }
};

ImU32 to_u32(image::Rgba c, float alpha = 1.0F)
{
  return IM_COL32(c.r, c.g, c.b, static_cast<int>(static_cast<float>(c.a) * alpha));
}

/// Stroke state across frames
struct Stroke
{
  bool active = false;
  Cell last = {-1, -1};
  /// Rect / select tool drag start
  Cell anchor = {0, 0};
  bool dragging_rect = false;
  /// Select tool: dragging an object
  bool moving = false;
  /// Select tool: dragging the selected area object's bottom-right corner
  bool resizing = false;
  /// Select tool: dragging the point that the selected portal is come out of at
  bool moving_arrival = false;
  ImVec2 grab_offset = {0, 0};
  /// Select tool: a game object is held, and whether the mouse has gone far enough to be dragging it
  bool moving_object = false;
  bool dragged_object = false;
  /// Where on the screen it was taken hold of
  ImVec2 grab_at = {0, 0};
};

/// How near the bottom-right corner of an area object counts as grabbing its resize handle, in px
constexpr float kHandlePixels = 10.0F;

/// How near the point a portal is come out of at counts as grabbing it, in px
constexpr float kArrivalPixels = 8.0F;

/// Whether a portal is come out of anywhere but in its middle, where there is no telling the point from the portal
bool has_arrival_offset(const Portal& portal)
{
  return portal.arrival_offset.x != 0.0F or portal.arrival_offset.y != 0.0F;
}

Stroke stroke;

image::Rgba tint_of(const App& app)
{
  if (app.view.tint and app.view.season < app.project->seasons.size())
  {
    return app.project->seasons[app.view.season].tint;
  }
  return image::Rgba{255, 255, 255, 255};
}

ImU32 modulate(image::Rgba tint, float alpha)
{
  return IM_COL32(tint.r, tint.g, tint.b, static_cast<int>(255.0F * alpha));
}

/// Rebuilds dirty overlay textures (one texel per cell)
void update_overlays(App& app)
{
  const project::Project& pr = *app.project;
  const Level& lv = *app.level;
  const Extents e = lv.settings.extents;
  const auto atlases = app.assets.atlases(pr.tilesets.size());
  for (std::size_t i = 0; i < lv.layers.size() and i < kMaxLayers; ++i)
  {
    if (!app.overlays.all_dirty and !app.overlays.dirty[i])
    {
      continue;
    }
    memory::Scope scope{app.memory.frame};
    image::Image img = image::create(app.memory.frame, e.width, e.height);
    render::colorize(*app.project, lv.layers[i], img, &atlases, view_season(app));
    upload(app.overlays.textures[i], img);
    app.overlays.dirty[i] = false;
  }
  app.overlays.all_dirty = false;
}

/// Applies the brush to one cell of the current layer
void apply_cell(App& app, Layer& layer, Cell c, bool erase, float weight)
{
  const Extents e = extents(layer);
  if (!e.contains(c))
  {
    return;
  }
  switch (layer.kind)
  {
  case LayerKind::kTiles: {
    auto& g = plane<TileGrid>(layer);
    g.at(c) = erase ? kEmptyTile : app.paint.tile;
    break;
  }
  case LayerKind::kSemantic:
    plane<IdGrid>(layer).at(c) = erase ? 0 : app.paint.semantic;
    break;
  case LayerKind::kMaterial:
    plane<IdGrid>(layer).at(c) = erase ? 0 : app.paint.material;
    break;
  case LayerKind::kCollision:
    plane<MaskGrid>(layer).at(c) = erase ? 0 : app.paint.collision;
    break;
  case LayerKind::kLevel:
    // A whole level, like an id rather than a height: the terraces are discrete, so a brush that
    // raised them by its falloff would have nothing to round to
    plane<IdGrid>(layer).at(c) = erase ? 0 : app.paint.level;
    break;
  case LayerKind::kHeight:
  case LayerKind::kWater:
  case LayerKind::kHumidity:
  case LayerKind::kAccumulation:
  case LayerKind::kMoisture: {
    auto& g = plane<ScalarGrid>(layer);
    float& v = g.at(c);
    const float s = app.brush.strength * weight;
    if (erase)
    {
      v = 0.0F;
      break;
    }
    switch (app.brush.scalar_mode)
    {
    case ScalarMode::kSet:
      v = app.brush.value;
      break;
    case ScalarMode::kRaise:
      v += s;
      break;
    case ScalarMode::kLower:
      v -= s;
      break;
    case ScalarMode::kSmooth:
      // The same averaging "Smooth heights" does, from the same function, so a stroke and a pass
      // over the whole map cannot drift apart
      v += (procgen::blurred_at(g, c, app.brush.smooth_radius) - v) * std::min(1.0F, s * 10.0F);
      break;
    case ScalarMode::kFlatten:
      v += (app.brush.value - v) * std::min(1.0F, s * 10.0F);
      break;
    }
    if (is_starting_moisture(layer.kind))
    {
      // There is no less than none of it
      v = std::max(v, 0.0F);
    }
    break;
  }
  }
}

/// Applies the brush: a tile stamp with its top-left corner at the cell, or the radius brush
/// (<code>touched</code>, if given, collects the cells written, for auto-tiling)
void apply_brush(
  App& app,
  Cell center,
  bool erase,
  const Grid<TileRef>* stamp = nullptr,
  memory::Vector<Cell>* touched = nullptr)
{
  Layer& layer = app.level->layers[app.layer];
  if (layer.kind == LayerKind::kTiles and !erase and stamp != nullptr and stamp->size() > 1)
  {
    // Stamp the tiles as the palette lays them out, keeping their relative positions; a cell the
    // stamp leaves empty (a hole in the palette selection) keeps what is under it
    auto& g = plane<TileGrid>(layer);
    for (int dy = 0; dy < stamp->height(); ++dy)
    {
      for (int dx = 0; dx < stamp->width(); ++dx)
      {
        const TileRef tile = stamp->at(dx, dy);
        const Cell c{center.x + dx, center.y + dy};
        if (!tile.empty() and g.extents.contains(c))
        {
          g.at(c) = tile;
          if (touched != nullptr)
          {
            touched->push_back(c);
          }
        }
      }
    }
    return;
  }
  const int r = app.brush.radius;
  for (int dy = -r; dy <= r; ++dy)
  {
    for (int dx = -r; dx <= r; ++dx)
    {
      const float d = std::sqrt(static_cast<float>(dx * dx + dy * dy));
      if (d > static_cast<float>(r) + 0.5F)
      {
        continue;
      }
      // Scalar brushes fall off towards the rim
      const float weight = (r == 0) ? 1.0F : std::clamp(1.0F - d / (static_cast<float>(r) + 1.0F), 0.0F, 1.0F);
      const Cell c{center.x + dx, center.y + dy};
      apply_cell(app, layer, c, erase, weight);
      if (touched != nullptr and extents(layer).contains(c))
      {
        touched->push_back(c);
      }
    }
  }
}

/// Applies the brush along the line from a to b (so fast strokes leave no gaps)
void apply_line(
  App& app,
  Cell a,
  Cell b,
  bool erase,
  const Grid<TileRef>* stamp = nullptr,
  memory::Vector<Cell>* touched = nullptr)
{
  const int steps = std::max(std::abs(b.x - a.x), std::abs(b.y - a.y));
  for (int i = (a == b) ? 0 : 1; i <= steps; ++i)
  {
    const float t = (steps == 0) ? 0.0F : static_cast<float>(i) / static_cast<float>(steps);
    apply_brush(
      app,
      Cell{static_cast<int>(std::lround(a.x + (b.x - a.x) * t)), static_cast<int>(std::lround(a.y + (b.y - a.y) * t))},
      erase,
      stamp,
      touched);
  }
}

/// Generic cell equality for flood fill
bool same_value(const Layer& layer, std::size_t a, std::size_t b)
{
  return std::visit([a, b](const auto& g) { return g.values[a] == g.values[b]; }, layer.data);
}

void flood_fill(App& app, Cell start)
{
  Layer& layer = app.level->layers[app.layer];
  const Extents e = extents(layer);
  if (!e.contains(start))
  {
    return;
  }
  memory::Scope scope{app.memory.frame};
  auto visited = memory::make_vector<std::uint8_t>(app.memory.frame, e.count(), std::uint8_t{0});
  auto stack = memory::make_vector<std::uint32_t>(app.memory.frame);
  auto region = memory::make_vector<std::uint32_t>(app.memory.frame);
  const std::size_t seed = e.index(start);
  stack.push_back(static_cast<std::uint32_t>(seed));
  visited[seed] = 1;
  while (!stack.empty())
  {
    const std::uint32_t i = stack.back();
    stack.pop_back();
    region.push_back(i);
    const Cell c = e.cell(i);
    for (const Direction d : kDirections)
    {
      const Cell n = step(c, d);
      if (e.contains(n) and visited[e.index(n)] == 0 and same_value(layer, seed, e.index(n)))
      {
        visited[e.index(n)] = 1;
        stack.push_back(static_cast<std::uint32_t>(e.index(n)));
      }
    }
  }
  const int saved_radius = app.brush.radius;
  const ScalarMode saved_mode = app.brush.scalar_mode;
  app.brush.radius = 0;
  if (is_scalar(layer.kind))
  {
    app.brush.scalar_mode = ScalarMode::kSet;
  }
  for (const std::uint32_t i : region)
  {
    apply_cell(app, layer, e.cell(i), false, 1.0F);
  }
  app.brush.radius = saved_radius;
  app.brush.scalar_mode = saved_mode;
}

void fill_rect(App& app, Cell a, Cell b, bool erase)
{
  Layer& layer = app.level->layers[app.layer];
  const ScalarMode saved_mode = app.brush.scalar_mode;
  if (is_scalar(layer.kind))
  {
    app.brush.scalar_mode = ScalarMode::kSet;
  }
  for (int y = std::min(a.y, b.y); y <= std::max(a.y, b.y); ++y)
  {
    for (int x = std::min(a.x, b.x); x <= std::max(a.x, b.x); ++x)
    {
      apply_cell(app, layer, Cell{x, y}, erase, 1.0F);
    }
  }
  app.brush.scalar_mode = saved_mode;
}


void eyedrop(App& app, Cell c)
{
  const Layer& layer = app.level->layers[app.layer];
  if (!extents(layer).contains(c))
  {
    return;
  }
  switch (layer.kind)
  {
  case LayerKind::kTiles: {
    pick_tile_into_palette(app, plane<TileGrid>(layer).at(c));
    break;
  }
  case LayerKind::kSemantic:
    app.paint.semantic = plane<IdGrid>(layer).at(c);
    break;
  case LayerKind::kMaterial:
    app.paint.material = plane<IdGrid>(layer).at(c);
    break;
  case LayerKind::kCollision:
    app.paint.collision = plane<MaskGrid>(layer).at(c);
    break;
  case LayerKind::kLevel:
    app.paint.level = plane<IdGrid>(layer).at(c);
    break;
  case LayerKind::kHeight:
  case LayerKind::kWater:
  case LayerKind::kHumidity:
  case LayerKind::kAccumulation:
  case LayerKind::kMoisture:
    app.brush.value = plane<ScalarGrid>(layer).at(c);
    break;
  }
}

/// Value under the cursor, for the status line
const char* describe(const App& app, Cell c)
{
  const Layer& layer = app.level->layers[app.layer];
  if (!extents(layer).contains(c))
  {
    return "";
  }
  switch (layer.kind)
  {
  case LayerKind::kTiles: {
    const TileRef t = plane<TileGrid>(layer).at(c);
    if (t.empty())
    {
      return "empty";
    }
    const char* name =
      (t.tileset < app.project->tilesets.size() and t.tile < app.project->tilesets[t.tileset].tiles.size())
      ? app.project->tilesets[t.tileset].tiles[t.tile].name.c_str()
      : "";
    return format<160>("tile %u:%u %s", t.tileset, t.tile, name);
  }
  case LayerKind::kSemantic: {
    const auto id = plane<IdGrid>(layer).at(c);
    return format<160>("%s", id < app.project->semantics.size() ? app.project->semantics[id].name.c_str() : "?");
  }
  case LayerKind::kMaterial: {
    const auto id = plane<IdGrid>(layer).at(c);
    return format<160>("%s", id < app.project->materials.size() ? app.project->materials[id].name.c_str() : "?");
  }
  case LayerKind::kCollision:
    return format<160>("mask 0x%02x", plane<MaskGrid>(layer).at(c));
  case LayerKind::kLevel:
    return format<160>("level %u", static_cast<unsigned>(plane<IdGrid>(layer).at(c)));
  case LayerKind::kHeight:
  case LayerKind::kWater:
  case LayerKind::kHumidity:
  case LayerKind::kAccumulation:
  case LayerKind::kMoisture: {
    const float v = plane<ScalarGrid>(layer).at(c);
    const char* note = "";
    if (is_starting_moisture(layer.kind))
    {
      note = (v <= 0.0F)                                    ? " (left to the weather)"
        : (layer.kind == LayerKind::kHumidity and v > 1.0F) ? " (falls as the game starts)"
                                                            : "";
    }
    return format<160>("%.4f%s", static_cast<double>(v), note);
  }
  }
  return "";
}

/// The texture of a tileset's atlas read as masks, made the first time; nullptr if it cannot be
const Texture* snow_texture(App& app, std::size_t tileset)
{
  Texture& texture = app.assets.snow[tileset];
  if (!app.assets.snow_ready[tileset])
  {
    const image::Image& atlas = app.assets.images[tileset];
    const auto count = static_cast<std::size_t>(atlas.width) * static_cast<std::size_t>(atlas.height);
    if (atlas.empty() or memory::available(app.memory.frame) < count * sizeof(image::Rgba) + 64)
    {
      return nullptr;
    }
    const memory::Scope scope{app.memory.frame};
    image::Image snow = atlas;
    snow.pixels = memory::allocate<image::Rgba>(app.memory.frame, count);
    std::transform(atlas.pixels, atlas.pixels + count, snow.pixels, [](const image::Rgba& p) {
      return accumulation_pixel(accumulation_at(p));
    });
    upload(texture, snow);
    app.assets.snow_ready[tileset] = true;
  }
  return texture.valid() ? &texture : nullptr;
}

/**
 * @brief A tileset's atlas with the snow that lies on its tiles in the place of each, going by the mask it has
 *
 * That is for the tiles that stand among the objects, which have snow on themselves rather than on the ground
 * under them. nullptr if none of them has a mask, or it cannot be made. Good for the frame.
 */
const Texture* standing_snow_texture(App& app, std::size_t tileset)
{
  const TileSet& ts = app.project->tilesets[tileset];
  const image::Image& atlas = app.assets.images[tileset];
  std::uint64_t key = 0;
  for (std::size_t t = 0; t < ts.tiles.size(); ++t)
  {
    if (ts.tiles[t].accumulation_mask < ts.tiles.size())
    {
      key = (key ^ (t << 32U) ^ ts.tiles[t].accumulation_mask) * 0x9E3779B97F4A7C15ULL;
      key = (key ^ (key >> 29U)) | 1U;
    }
  }
  if (key == 0 or atlas.empty())
  {
    return nullptr;
  }
  Texture& texture = app.assets.standing_snow[tileset];
  if (app.assets.standing_snow_key[tileset] != key)
  {
    if (memory::available(app.memory.frame) < atlas.size() * sizeof(image::Rgba) + 64)
    {
      return nullptr;
    }
    const memory::Scope scope{app.memory.frame};
    image::Image snow = image::create(app.memory.frame, atlas.width, atlas.height);
    for (std::size_t t = 0; t < ts.tiles.size(); ++t)
    {
      const TileIndex mask = ts.tiles[t].accumulation_mask;
      if (mask >= ts.tiles.size())
      {
        continue;
      }
      const TileRect to = tile_rect(ts.slice, atlas.width, atlas.height, static_cast<TileIndex>(t));
      const TileRect from = tile_rect(ts.slice, atlas.width, atlas.height, mask);
      for (int y = 0; y < std::min(to.height, from.height); ++y)
      {
        for (int x = 0; x < std::min(to.width, from.width); ++x)
        {
          snow.at(to.x + x, to.y + y) =
            accumulation_pixel(accumulation_on(atlas.at(to.x + x, to.y + y), atlas.at(from.x + x, from.y + y)));
        }
      }
    }
    upload(texture, snow);
    app.assets.standing_snow_key[tileset] = key;
  }
  return texture.valid() ? &texture : nullptr;
}

/// Lays snow over the cells [x0, x1) by [y0, y1), as deep as it can be: all over, or by the mask that counts
void draw_full_snow(App& app, const Canvas& cv, int x0, int y0, int x1, int y1)
{
  const Level& lv = *app.level;
  const View& v = app.view;
  // The bare cells first, so that the masked ones can go in one draw after them
  for (const bool masked : {false, true})
  {
    for (int y = y0; y < y1; ++y)
    {
      for (int x = x0; x < x1; ++x)
      {
        const std::size_t cell = static_cast<std::size_t>(y) * static_cast<std::size_t>(lv.settings.extents.width) +
          static_cast<std::size_t>(x);
        const Accumulation at = accumulation_of(app.project->tilesets, lv, cell, view_season(app));
        if (!at.ground or at.mask.empty() == masked)
        {
          continue;
        }
        const ImVec2 p0 = cv.to_screen(v, static_cast<float>(x), static_cast<float>(y));
        const ImVec2 p1{p0.x + cv.scale, p0.y + cv.scale};
        if (!masked)
        {
          cv.draw->AddRectFilled(p0, p1, kFullSnow);
          continue;
        }
        const Texture* tex = snow_texture(app, at.mask.tileset);
        if (tex == nullptr)
        {
          continue;
        }
        const TileRect r =
          tile_rect(app.project->tilesets[at.mask.tileset].slice, tex->width, tex->height, at.mask.tile);
        const ImVec2 uv0{static_cast<float>(r.x) / tex->width, static_cast<float>(r.y) / tex->height};
        const ImVec2 uv1{
          static_cast<float>(r.x + r.width) / tex->width, static_cast<float>(r.y + r.height) / tex->height};
        cv.draw->AddImage(texture_id(*tex), p0, p1, uv0, uv1, kFullSnow);
      }
    }
  }
}

void draw_layers(App& app, const Canvas& cv)
{
  const project::Project& pr = *app.project;
  const Level& lv = *app.level;
  const View& v = app.view;
  const Extents e = lv.settings.extents;
  const image::Rgba tint = tint_of(app);
  const ImVec2 map_min = cv.to_screen(v, 0, 0);
  const ImVec2 map_max = cv.to_screen(v, static_cast<float>(e.width), static_cast<float>(e.height));
  cv.draw->AddRectFilled(map_min, map_max, IM_COL32(24, 24, 28, 255));

  // Visible cell range
  const int x0 = std::max(0, static_cast<int>(std::floor(v.x)));
  const int y0 = std::max(0, static_cast<int>(std::floor(v.y)));
  const int x1 = std::min(e.width, static_cast<int>(std::ceil(v.x + cv.size.x / cv.scale)) + 1);
  const int y1 = std::min(e.height, static_cast<int>(std::ceil(v.y + cv.size.y / cv.scale)) + 1);
  const bool detailed =
    cv.scale >= 6.0F and static_cast<std::size_t>(x1 - x0) * static_cast<std::size_t>(y1 - y0) <= 60000;

  // Seasonal tile lookups for this frame
  memory::Vector<TileIndex>* seasonal =
    memory::allocate<memory::Vector<TileIndex>>(app.memory.frame, pr.tilesets.size());
  for (std::size_t t = 0; t < pr.tilesets.size(); ++t)
  {
    new (&seasonal[t]) memory::Vector<TileIndex>{memory::ArenaAllocator<TileIndex>{app.memory.frame}};
    resolve_season(pr.tilesets[t], view_season(app), seasonal[t]);
  }

  // What lies on the tiles that stand, as their textures are laid out
  const Texture** standing = memory::allocate<const Texture*>(app.memory.frame, pr.tilesets.size());
  for (std::size_t t = 0; t < pr.tilesets.size(); ++t)
  {
    standing[t] = (v.snow and detailed) ? standing_snow_texture(app, t) : nullptr;
  }

  // Snow lies over the flat tiles and under those that stand among the objects
  std::size_t snow_over = lv.layers.size();
  if (v.snow and detailed)
  {
    for (std::size_t i = 0; i < lv.layers.size(); ++i)
    {
      const Layer& layer = lv.layers[i];
      const bool drawn = layer.visible and layer.kind == LayerKind::kTiles;
      snow_over = (drawn and (snow_over == lv.layers.size() or !layer.z_sorted)) ? i : snow_over;
    }
  }

  for (std::size_t i = 0; i < lv.layers.size() and i < kMaxLayers; ++i)
  {
    if (i > 0 and i - 1 == snow_over)
    {
      draw_full_snow(app, cv, x0, y0, x1, y1);
    }
    const Layer& layer = lv.layers[i];
    if (!layer.visible)
    {
      continue;
    }
    if (layer.kind == LayerKind::kTiles and detailed)
    {
      const auto& g = plane<TileGrid>(layer);
      const ImU32 col = modulate(tint, layer.opacity);
      // View > Animate is what plays the cycles here. Off (the default) every cell shows frame 0,
      // which is what its cells hold -- a game reads the rate either way, so this is a way of
      // seeing the design rather than part of it.
      const std::size_t frame_of_layer = (app.view.animate and layer.animation_fps > 0.0F)
        ? static_cast<std::size_t>(std::max(0.0, ImGui::GetTime() * layer.animation_fps))
        : 0U;
      for (int y = y0; y < y1; ++y)
      {
        for (int x = x0; x < x1; ++x)
        {
          const TileRef t = g.at(x, y);
          if (t.empty() or t.tileset >= pr.tilesets.size())
          {
            continue;
          }
          const Texture& tex = app.assets.textures[t.tileset];
          const ImVec2 p0 = cv.to_screen(v, static_cast<float>(x), static_cast<float>(y));
          const ImVec2 p1{p0.x + cv.scale, p0.y + cv.scale};
          TileIndex drawn = (t.tile < seasonal[t.tileset].size()) ? seasonal[t.tileset][t.tile] : t.tile;
          // The season picks the tile and the animation then runs THAT tile's cycle, so a tile
          // with a winter alternate animates through the winter frames rather than the summer
          // ones. The frame index is the layer's, so the whole layer is in step.
          if (frame_of_layer != 0)
          {
            drawn = animation_frame(pr.tilesets[t.tileset], drawn, frame_of_layer);
          }
          if (!tex.valid())
          {
            cv.draw->AddRectFilled(p0, p1, to_u32(render::id_color(t.tileset * 65536U + drawn), layer.opacity));
            continue;
          }
          const TileSet& ts = pr.tilesets[t.tileset];
          const auto blit = [&](const Texture& from, const TileIndex which, const ImU32 tint_col) {
            const TileRect r = tile_rect(ts.slice, tex.width, tex.height, which);
            const ImVec2 uv0{static_cast<float>(r.x) / tex.width, static_cast<float>(r.y) / tex.height};
            const ImVec2 uv1{
              static_cast<float>(r.x + r.width) / tex.width, static_cast<float>(r.y + r.height) / tex.height};
            cv.draw->AddImage(texture_id(from), p0, p1, uv0, uv1, tint_col);
          };
          // The ground part split out of this tile (TileInfo::beneath_tile) goes down first, so the
          // editor shows the tile whole -- a game draws the two at different depths, but here they
          // are simply the same sixteen pixels and the standing half belongs on top
          if (
            drawn < ts.tiles.size() and ts.tiles[drawn].beneath_tile != kNoTileIndex and
            app.view.split_parts != SplitParts::kHidden)
          {
            blit(
              tex,
              ts.tiles[drawn].beneath_tile,
              (app.view.split_parts == SplitParts::kColoured) ? kSplitPartTint : col);
          }
          blit(tex, drawn, col);
          if (standing[t.tileset] != nullptr and drawn < ts.tiles.size() and stands(layer, ts.tiles[drawn]))
          {
            blit(*standing[t.tileset], drawn, kFullSnow);
          }
        }
      }
      continue;
    }
    // Overlay texture: one texel per cell
    const Texture& tex = app.overlays.textures[i];
    if (tex.valid())
    {
      cv.draw->AddImage(texture_id(tex), map_min, map_max, ImVec2{0, 0}, ImVec2{1, 1}, modulate(tint, layer.opacity));
    }
  }

  if (snow_over + 1 == lv.layers.size())
  {
    draw_full_snow(app, cv, x0, y0, x1, y1);
  }

  if (v.grid and cv.scale >= 8.0F)
  {
    const ImU32 grid = IM_COL32(255, 255, 255, 28);
    // Lines snapped to pixel centers, so they all look alike (no anti-aliasing smear)
    const auto snap = [](float p) { return std::floor(p) + 0.5F; };
    for (int x = x0; x <= x1; ++x)
    {
      const ImVec2 a = cv.to_screen(v, static_cast<float>(x), static_cast<float>(y0));
      cv.draw->AddLine(ImVec2{snap(a.x), a.y}, ImVec2{snap(a.x), cv.to_screen(v, 0, static_cast<float>(y1)).y}, grid);
    }
    for (int y = y0; y <= y1; ++y)
    {
      const ImVec2 a = cv.to_screen(v, static_cast<float>(x0), static_cast<float>(y));
      cv.draw->AddLine(ImVec2{a.x, snap(a.y)}, ImVec2{cv.to_screen(v, static_cast<float>(x1), 0).x, snap(a.y)}, grid);
    }
  }
  cv.draw->AddRect(map_min, map_max, IM_COL32(255, 255, 255, 90));
}

/**
 * @brief Tiles the chosen weather effect across the viewport, drifting
 *
 * This is the "screen repeat" the whole feature turns on, and it is drawn here rather than in the
 * Weather window because a 32x128 sheet repeated over a screen is nothing like a 32x128 sheet shown
 * at its own size: the gaps, the drift and the opacity only mean anything at the scale they will be
 * seen at. gft draws its weather in screen space, over everything, so this does too -- the tiling
 * does not scroll with the map and is not scaled by the zoom, which is what makes it look like
 * weather in front of the world rather than texture painted onto it.
 *
 * The frame comes from `sequence_frame`, the one function every consumer of a sheet goes through,
 * so what falls here cannot drift from what gft loads.
 */
void draw_weather(App& app, const Canvas& cv)
{
  const WeatherWindow& w = app.weather;
  project::Project& p = *app.project;
  if (!w.preview or w.effect >= p.weather_effects.size())
  {
    return;
  }
  const level::WeatherEffect& e = p.weather_effects[w.effect];
  const project::SequenceRef ref = project::find_sequence(p, e.sequence.view());
  if (!ref.found())
  {
    return;
  }
  SpriteAtlas* atlas = sprite_atlas(app, ref.sheet);
  if (atlas == nullptr or atlas->texture.id == 0)
  {
    return;
  }
  const level::SpriteSheet& sheet = p.sprites[ref.sheet];
  if (ref.sequence >= sheet.sequences.size())
  {
    return;
  }
  const level::SpriteSequence& sequence = sheet.sequences[ref.sequence];
  const std::size_t frames = level::frame_count(sheet, sequence);
  if (frames == 0)
  {
    return;
  }
  // 0 fps holds it on frame 0, which is the still the sequence starts from
  const double now = ImGui::GetTime();
  const std::size_t at = (e.fps <= 0.0F) ? 0 : static_cast<std::size_t>(now * static_cast<double>(e.fps)) % frames;
  level::SpriteFrame frame;
  if (!level::sequence_frame(sheet, sequence, at, frame))
  {
    return;
  }
  const float tw = static_cast<float>(frame.rect.w) + static_cast<float>(e.spacing_x);
  const float th = static_cast<float>(frame.rect.h) + static_cast<float>(e.spacing_y);
  if (tw <= 0.0F or th <= 0.0F)
  {
    return;
  }
  // The drift is a phase, so the tiling slides rather than the tiles jumping a whole step
  const auto phase = [](double t, float speed, float period) {
    if (period <= 0.0F)
    {
      return 0.0F;
    }
    const float x = static_cast<float>(std::fmod(t * static_cast<double>(speed), static_cast<double>(period)));
    return (x < 0.0F) ? (x + period) : x;
  };
  const float ox = phase(now, e.drift_x, tw);
  const float oy = phase(now, e.drift_y, th);

  const float iw = static_cast<float>(atlas->image.width);
  const float ih = static_cast<float>(atlas->image.height);
  if (iw <= 0.0F or ih <= 0.0F)
  {
    return;
  }
  const ImVec2 uv0{static_cast<float>(frame.rect.x) / iw, static_cast<float>(frame.rect.y) / ih};
  const ImVec2 uv1{
    static_cast<float>(frame.rect.x + frame.rect.w) / iw, static_cast<float>(frame.rect.y + frame.rect.h) / ih};
  const auto alpha = static_cast<std::uint32_t>(std::clamp(e.opacity, 0.0F, 1.0F) * 255.0F + 0.5F);
  const ImU32 tint = (e.tint & 0x00FFFFFFU) | (alpha << 24);
  if (alpha == 0)
  {
    return;
  }

  // A horizontal-only effect repeats across the view, a vertical-only one down it; either way the
  // other axis is one band rather than a field, which is the difference between rain and fog
  const bool across = (e.repeat != level::WeatherRepeat::kVertical);
  const bool down = (e.repeat != level::WeatherRepeat::kHorizontal);
  const WeatherSpan xs = weather_span(cv.origin.x, cv.size.x, tw, ox, across);
  const WeatherSpan ys = weather_span(cv.origin.y, cv.size.y, th, oy, down);
  const ImTextureID tex = texture_id(atlas->texture);
  for (float y = ys.from; y < ys.to; y += th)
  {
    for (float x = xs.from; x < xs.to; x += tw)
    {
      cv.draw->AddImage(
        tex,
        ImVec2{x, y},
        ImVec2{x + static_cast<float>(frame.rect.w), y + static_cast<float>(frame.rect.h)},
        uv0,
        uv1,
        tint);
    }
  }
}

/// Screen pixels per world pixel, which is what a sprite is measured in
ImVec2 world_scale(const App& app, const Canvas& cv)
{
  const Settings& s = app.level->settings;
  return ImVec2{cv.scale / static_cast<float>(s.cell_width), cv.scale / static_cast<float>(s.cell_height)};
}

/// The game objects standing in the level, as the game first draws them
void draw_placed(App& app, const Canvas& cv)
{
  const Settings& s = app.level->settings;
  const std::size_t selected = selected_game_object(app);
  const Name here = open_level_name(app);
  const ImVec2 scale = world_scale(app, cv);
  const ImVec2 lo = cv.to_cells(app.view, cv.origin);
  const ImVec2 hi = cv.to_cells(app.view, ImVec2{cv.origin.x + cv.size.x, cv.origin.y + cv.size.y});
  const auto place = [&](const GameObject& object) {
    return cv.to_screen(
      app.view, object.x / static_cast<float>(s.cell_width), object.y / static_cast<float>(s.cell_height));
  };
  memory::Scope scope{app.memory.frame};
  const memory::Vector<std::size_t> order = game_object_draw_order(app, app.memory.frame, lo, hi);
  // The ground of all of them first: one standing on another's is not to be drawn under it
  for (const std::size_t index : order)
  {
    const GameObject& object = app.project->game_objects[index];
    draw_game_object_ground(app, object, cv.draw, place(object), scale, 1.0F);
  }
  for (const std::size_t index : order)
  {
    const GameObject& object = app.project->game_objects[index];
    const ImVec2 p = place(object);
    // It is in this level, so for something that carries nothing that leaves its type, its animations and its text
    const bool simple = object.kind != GameObjectKind::kObject and object.equipment_count == 0;
    const bool wrong = simple ? !look_of(app, object).well_formed or
        (object.kind == GameObjectKind::kStatic and
         find_undrawable(object.description.view()) != std::string_view::npos)
                              : !game_object_problem(app, index, here).empty();
    const ImU32 outline = (index == selected) ? IM_COL32(255, 255, 255, 255) : wrong ? IM_COL32(245, 115, 100, 255) : 0;
    draw_game_object(app, object, cv.draw, p, scale, 1.0F, outline);
    if (index == selected)
    {
      cv.draw->AddText(ImVec2{p.x + 8, p.y - 14}, IM_COL32(255, 255, 255, 255), object.name.c_str());
    }
  }
  // Over everything that stands there, as the game has it
  if (const std::string_view text = floating_text_of(app, selected);
      !text.empty() and stands_in(*app.project, selected, here))
  {
    const GameObject& object = app.project->game_objects[selected];
    draw_floating_text(
      text,
      cv.draw,
      cv.to_screen(app.view, object.x / static_cast<float>(s.cell_width), object.y / static_cast<float>(s.cell_height)),
      scale);
  }
}

/// From the selected object to where it starts on the path it goes along, which is the nearest node
void draw_way_to_path(const App& app, const Canvas& cv)
{
  const std::size_t selected = selected_game_object(app);
  if (selected == kNoGameObject)
  {
    return;
  }
  const GameObject& object = app.project->game_objects[selected];
  const GraphId graph = path_of(app, object, open_level_name(app));
  const Settings& s = app.level->settings;
  const Position at{object.x / static_cast<float>(s.cell_width), object.y / static_cast<float>(s.cell_height)};
  const Position* nearest = nullptr;
  float best = std::numeric_limits<float>::max();
  for (auto [e, pos, node] : app.level->registry.view<Position, PathNode>().each())
  {
    const float d2 = (pos.x - at.x) * (pos.x - at.x) + (pos.y - at.y) * (pos.y - at.y);
    if (node.graph == graph and d2 < best)
    {
      best = d2;
      nearest = &pos;
    }
  }
  if (nearest != nullptr)
  {
    const ImVec2 p = cv.to_screen(app.view, nearest->x, nearest->y);
    cv.draw->AddLine(cv.to_screen(app.view, at.x, at.y), p, IM_COL32(255, 200, 90, 255), 1.0F);
    cv.draw->AddCircle(p, 12.0F, IM_COL32(255, 200, 90, 255), 0, 2.0F);
  }
}

void draw_objects(App& app, const Canvas& cv)
{
  const Level& lv = *app.level;
  const Registry& reg = lv.registry;
  const View& v = app.view;
  const float node_radius = std::clamp(cv.scale * 0.25F, 3.0F, 9.0F);

  // Route preview between route_from and the selected node
  memory::Vector<Entity> route = memory::make_vector<Entity>(app.memory.frame);
  if (reg.valid(app.route_from) and reg.valid(app.entity) and reg.all_of<PathNode>(app.entity))
  {
    shortest_path(reg, app.route_from, app.entity, route);
  }
  for (auto [e, edge] : reg.view<PathEdge>().each())
  {
    if (!reg.valid(edge.from) or !reg.valid(edge.to))
    {
      continue;
    }
    const GraphId g = reg.get<PathNode>(edge.from).graph;
    if (g >= lv.graphs.size() or !lv.graphs[g].visible)
    {
      continue;
    }
    const auto& a = reg.get<Position>(edge.from);
    const auto& b = reg.get<Position>(edge.to);
    const ImVec2 pa = cv.to_screen(v, a.x, a.y);
    const ImVec2 pb = cv.to_screen(v, b.x, b.y);
    bool on_route = false;
    for (std::size_t k = 1; k < route.size(); ++k)
    {
      on_route = on_route or (route[k - 1] == edge.from and route[k] == edge.to) or
        (route[k - 1] == edge.to and route[k] == edge.from);
    }
    const float thickness = (on_route ? 4.0F : 2.0F) * (edge.cost > 1.0F ? 0.6F : 1.0F);
    cv.draw->AddLine(pa, pb, on_route ? IM_COL32(255, 255, 255, 255) : to_u32(lv.graphs[g].color), thickness);
    if (!edge.bidirectional)
    {
      // Arrow head at the midpoint
      const ImVec2 m{(pa.x + pb.x) * 0.5F, (pa.y + pb.y) * 0.5F};
      const float dx = pb.x - pa.x;
      const float dy = pb.y - pa.y;
      const float len = std::max(std::sqrt(dx * dx + dy * dy), 1e-3F);
      const ImVec2 d{dx / len * 8.0F, dy / len * 8.0F};
      cv.draw->AddTriangleFilled(
        ImVec2{m.x + d.x, m.y + d.y},
        ImVec2{m.x - d.y * 0.6F, m.y + d.x * 0.6F},
        ImVec2{m.x + d.y * 0.6F, m.y - d.x * 0.6F},
        to_u32(lv.graphs[g].color));
    }
  }
  for (auto [e, pos, node] : reg.view<Position, PathNode>().each())
  {
    if (node.graph >= lv.graphs.size() or !lv.graphs[node.graph].visible)
    {
      continue;
    }
    const ImVec2 p = cv.to_screen(v, pos.x, pos.y);
    cv.draw->AddCircleFilled(p, node_radius, to_u32(lv.graphs[node.graph].color));
    if (e == app.entity or e == app.edge_start)
    {
      cv.draw->AddCircle(p, node_radius + 3.0F, IM_COL32(255, 255, 255, 255), 0, 2.0F);
    }
    if (e == app.route_from)
    {
      cv.draw->AddCircle(p, node_radius + 6.0F, IM_COL32(255, 255, 255, 160), 0, 1.0F);
    }
    if (node.wait > 0.0F)
    {
      cv.draw->AddText(
        ImVec2{p.x + node_radius + 3.0F, p.y - ImGui::GetTextLineHeight() * 0.5F},
        IM_COL32(255, 255, 255, 220),
        format<32>("%.3g s", static_cast<double>(node.wait)));
    }
  }
  // Regions first, so the portals and markers standing inside one draw over it. They overlap on
  // purpose, so each is an outline and a wash rather than a fill that would hide the others.
  for (auto [e, pos, ext, label, region] : reg.view<Position, Extent, Label, Region>().each())
  {
    const ImVec2 p0 = cv.to_screen(v, pos.x, pos.y);
    const ImVec2 p1 = cv.to_screen(v, pos.x + ext.width, pos.y + ext.height);
    const bool selected = e == app.entity;
    cv.draw->AddRectFilled(p0, p1, IM_COL32(150, 255, 170, selected ? 28 : 14));
    cv.draw->AddRect(p0, p1, selected ? IM_COL32(255, 255, 255, 255) : IM_COL32(120, 230, 150, 200), 0, 0, 2.0F);
    cv.draw->AddText(
      ImVec2{p0.x + 4, p0.y + 2},
      IM_COL32(190, 255, 205, 255),
      region.biome.empty() ? label.name.c_str() : format<160>("%s [%s]", label.name.c_str(), region.biome.c_str()));
    if (selected)
    {
      // The handle the select tool resizes by, drawn only for the selected one so the canvas is not
      // littered with them
      cv.draw->AddRectFilled(ImVec2{p1.x - kHandlePixels, p1.y - kHandlePixels}, p1, IM_COL32(255, 255, 255, 220));
    }
  }
  draw_placed(app, cv);
  draw_way_to_path(app, cv);
  for (auto [e, pos, ext, label, portal] : reg.view<Position, Extent, Label, Portal>().each())
  {
    const ImVec2 p0 = cv.to_screen(v, pos.x, pos.y);
    const ImVec2 p1 = cv.to_screen(v, pos.x + ext.width, pos.y + ext.height);
    // A destination the project cannot follow, or a door that is not one, is drawn red here as well as in the
    // objects list, so it is visible where the level is being edited
    const bool dangling = !portal_problem(app, portal).empty();
    const ImU32 edge = dangling ? IM_COL32(245, 115, 100, 255) : IM_COL32(80, 220, 255, 255);
    const ImU32 text = dangling ? IM_COL32(255, 180, 170, 255) : IM_COL32(200, 245, 255, 255);
    cv.draw->AddRectFilled(p0, p1, dangling ? IM_COL32(245, 115, 100, 40) : IM_COL32(80, 220, 255, 50));
    cv.draw->AddRect(p0, p1, e == app.entity ? IM_COL32(255, 255, 255, 255) : edge, 0, 0, 2.0F);
    cv.draw->AddText(ImVec2{p0.x + 2, p0.y - 16}, text, label.name.c_str());
    if (e == app.entity and !portal.door.empty())
    {
      // Which of the doors about it is its own
      const std::size_t door =
        project::find_game_object(*app.project, level::GameObjectKind::kStatic, portal.door.view());
      if (door != kNoGameObject and app.project->game_objects[door].level == app.level->settings.name)
      {
        const GameObject& at = app.project->game_objects[door];
        const Settings& s = app.level->settings;
        const ImVec2 p =
          cv.to_screen(v, at.x / static_cast<float>(s.cell_width), at.y / static_cast<float>(s.cell_height));
        cv.draw->AddLine(ImVec2{(p0.x + p1.x) * 0.5F, (p0.y + p1.y) * 0.5F}, p, IM_COL32(255, 200, 90, 255), 1.0F);
        cv.draw->AddCircle(p, 6.0F, IM_COL32(255, 200, 90, 255), 0, 2.0F);
      }
    }
    // Where whoever comes out of it is put, with a tick the way they face
    const Position arrival = level::arrival_of(pos, ext, portal);
    const ImVec2 c = cv.to_screen(v, arrival.x, arrival.y);
    if (has_arrival_offset(portal))
    {
      cv.draw->AddLine(ImVec2{(p0.x + p1.x) * 0.5F, (p0.y + p1.y) * 0.5F}, c, edge, 1.0F);
      cv.draw->AddCircleFilled(c, 4.0F, edge);
      if (e == app.entity)
      {
        // Which can be taken hold of
        cv.draw->AddCircle(c, kArrivalPixels, IM_COL32(255, 255, 255, 255), 0, 2.0F);
      }
    }
    const Cell d = step(Cell{0, 0}, portal.exit);
    cv.draw->AddLine(c, ImVec2{c.x + d.x * 12.0F, c.y + d.y * 12.0F}, text, 2.0F);
    if (e == app.entity)
    {
      cv.draw->AddRectFilled(ImVec2{p1.x - kHandlePixels, p1.y - kHandlePixels}, p1, IM_COL32(255, 255, 255, 220));
    }
  }
  for (auto [e, pos, label, marker] : reg.view<Position, Label, Marker>().each())
  {
    const ImVec2 p = cv.to_screen(v, pos.x, pos.y);
    cv.draw->AddTriangleFilled(
      ImVec2{p.x, p.y + 2}, ImVec2{p.x - 6, p.y - 10}, ImVec2{p.x + 6, p.y - 10}, IM_COL32(255, 120, 200, 255));
    if (e == app.entity)
    {
      cv.draw->AddCircle(ImVec2{p.x, p.y - 5}, 10.0F, IM_COL32(255, 255, 255, 255), 0, 2.0F);
    }
    cv.draw->AddText(ImVec2{p.x + 8, p.y - 14}, IM_COL32(255, 200, 235, 255), label.name.c_str());
  }
}

/// Whether <code>cells</code> is on the bottom-right resize handle of area object <code>e</code>
bool near_resize_handle(const Registry& reg, Entity e, ImVec2 cells, float scale)
{
  const auto& pos = reg.get<Position>(e);
  const auto& ext = reg.get<Extent>(e);
  const float reach = kHandlePixels / scale;
  const float x1 = pos.x + ext.width;
  const float y1 = pos.y + ext.height;
  return cells.x >= x1 - reach and cells.x <= x1 + reach and cells.y >= y1 - reach and cells.y <= y1 + reach;
}

/// Whether <code>cells</code> is on the point that <code>e</code>, if it is a portal, is come out of at
bool near_arrival(const Registry& reg, Entity e, ImVec2 cells, float scale)
{
  if (!reg.valid(e) or !reg.all_of<Position, Extent, Portal>(e) or !has_arrival_offset(reg.get<Portal>(e)))
  {
    return false;
  }
  const Position at = level::arrival_of(reg.get<Position>(e), reg.get<Extent>(e), reg.get<Portal>(e));
  return std::hypot(cells.x - at.x, cells.y - at.y) * scale <= kArrivalPixels;
}

/// The node nearest a point (within a few screen pixels), or null
Entity node_at(const App& app, const Canvas& cv, ImVec2 cells)
{
  Entity best = kNullEntity;
  float best_d = 10.0F / cv.scale;
  for (auto [e, pos, node] : app.level->registry.view<Position, PathNode>().each())
  {
    const float d = std::hypot(pos.x - cells.x, pos.y - cells.y);
    if (d < best_d)
    {
      best_d = d;
      best = e;
    }
  }
  return best;
}

/**
 * @brief Whatever the tool, a right click on the map puts it down, back to Select
 *
 * Not while the left button is held, since what is being drawn would be finished by another tool, nor with Alt,
 * which is the viewport's "select the layer under the cursor". On a node, the Node tool's right click deletes it.
 */
void put_tool_down(App& app, const Canvas& cv, ImVec2 mouse_cells)
{
  if (
    app.tool == Tool::kSelect or !ImGui::IsMouseClicked(ImGuiMouseButton_Right) or ImGui::GetIO().KeyAlt or
    ImGui::IsMouseDown(ImGuiMouseButton_Left) or
    (app.tool == Tool::kPathNode and node_at(app, cv, mouse_cells) != kNullEntity))
  {
    return;
  }
  app.tool = Tool::kSelect;
  // What was half done with it is not waiting when it is next picked up
  app.region_redraw = kNullEntity;
  app.edge_start = kNullEntity;
}

void handle_tools(App& app, const Canvas& cv, bool hovered)
{
  ImGuiIO& io = ImGui::GetIO();
  Level& lv = *app.level;
  const ImVec2 mouse_cells = cv.to_cells(app.view, io.MousePos);
  const Cell cell{static_cast<int>(std::floor(mouse_cells.x)), static_cast<int>(std::floor(mouse_cells.y))};
  const bool layer_ok = app.layer < lv.layers.size();
  const bool editable = layer_ok and !lv.layers[app.layer].locked;
  const bool pressed = hovered and ImGui::IsMouseClicked(ImGuiMouseButton_Left);
  const bool down = ImGui::IsMouseDown(ImGuiMouseButton_Left);
  const bool released = ImGui::IsMouseReleased(ImGuiMouseButton_Left);
  Tool tool = app.tool;
  if (ImGui::IsKeyDown(ImGuiKey_Space) or ImGui::IsMouseDown(ImGuiMouseButton_Middle))
  {
    tool = Tool::kPan;
  }
  if (hovered)
  {
    // From the next frame on, so that the click which goes back to Select is not also one made with it
    put_tool_down(app, cv, mouse_cells);
  }

  // Snapped to half cells, where markers and portals land too, unless Shift is held
  const auto snapped = [&io](float v) { return io.KeyShift ? v : std::round(v * 2.0F) * 0.5F; };

  switch (tool)
  {
  case Tool::kPan:
    if (
      (hovered or stroke.active) and
      (ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0F) or ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 0.0F)))
    {
      app.view.x -= io.MouseDelta.x / cv.scale;
      app.view.y -= io.MouseDelta.y / cv.scale;
    }
    break;
  case Tool::kPaint:
  case Tool::kAutoTile:
  case Tool::kErase: {
    const bool erase = (tool == Tool::kErase);
    const bool on_tiles = layer_ok and lv.layers[app.layer].kind == LayerKind::kTiles;
    // Auto-tiling needs the cells the stroke wrote, to re-fill the band around them
    const bool refill = (tool == Tool::kAutoTile) and on_tiles;
    // Which rules the Auto tool paints with: the terrain the tile belongs to, or else the WFC
    // fallback. The toolbar says which, and the status line reports what the stroke did
    const TerrainId terrain = refill ? auto_tile_terrain(app) : kNoTerrain;
    // The tiles a stamp writes (the palette selection's layout, or the paint stamp), built once.
    // A terrain lays down its own tiles, so there the stroke only marks the cells it covers --
    // stamping the selection (the terrain's own tiles, as often as not) would fight it
    memory::Scope paint_scope{app.memory.frame};
    Grid<TileRef> stamp{app.memory.frame};
    const Grid<TileRef>* tiles = nullptr;
    if (!erase and on_tiles and terrain == kNoTerrain and (pressed or stroke.active))
    {
      tiles = paint_stamp(app, stamp) ? &stamp : nullptr;
    }
    auto painted = memory::make_vector<Cell>(app.memory.frame);
    memory::Vector<Cell>* touched = refill ? &painted : nullptr;
    if (pressed and editable)
    {
      static constexpr const char* kLabels[] = {"Paint", "Auto-tile", "Erase"};
      app.undo.snapshot(lv, app.layer, kLabels[erase ? 2 : (refill ? 1 : 0)]);
      stroke.active = true;
      stroke.last = cell;
      apply_line(app, cell, cell, erase, tiles, touched);
      invalidate_layer(app, app.layer);
      app.modified = true;
    }
    else if (stroke.active and down and cell != stroke.last)
    {
      apply_line(app, stroke.last, cell, erase, tiles, touched);
      stroke.last = cell;
      invalidate_layer(app, app.layer);
    }
    else if (stroke.active and down and is_scalar(lv.layers[app.layer].kind))
    {
      // Scalar brushes keep applying while held still
      apply_brush(app, cell, erase);
      invalidate_layer(app, app.layer);
    }
    if (!painted.empty())
    {
      auto_tile_stroke(app, app.layer, painted.data(), painted.size());
    }
    break;
  }
  case Tool::kFill:
    if (pressed and editable)
    {
      app.undo.snapshot(lv, app.layer, "Fill");
      flood_fill(app, cell);
      invalidate_layer(app, app.layer);
      app.modified = true;
      levels_edited(app, app.layer);
    }
    break;
  case Tool::kRect:
  case Tool::kSelect: {
    if (tool == Tool::kSelect and hovered and !down and !io.KeyAlt and ImGui::IsMouseClicked(ImGuiMouseButton_Right))
    {
      const std::size_t object = app.view.objects ? game_object_at(app, mouse_cells.x, mouse_cells.y) : kNoGameObject;
      if (object != kNoGameObject)
      {
        select_game_object(app, object);
      }
      // An object's own menu has the tools in it too
      ImGui::OpenPopup(object != kNoGameObject ? kMapMenu : kToolMenu);
    }
    if (tool == Tool::kSelect and pressed)
    {
      // The point the selected portal is come out of at is over anything else, being drawn over it
      if (app.view.objects and near_arrival(lv.registry, app.entity, mouse_cells, cv.scale))
      {
        const Position at = level::arrival_of(
          lv.registry.get<Position>(app.entity),
          lv.registry.get<Extent>(app.entity),
          lv.registry.get<Portal>(app.entity));
        stroke.moving_arrival = true;
        stroke.grab_offset = ImVec2{at.x - mouse_cells.x, at.y - mouse_cells.y};
        break;
      }
      // The selected area object's own bottom-right handle comes first, because it sits inside the
      // object and would otherwise only ever start a move
      if (
        lv.registry.valid(app.entity) and lv.registry.all_of<Position, Extent>(app.entity) and
        near_resize_handle(lv.registry, app.entity, mouse_cells, cv.scale))
      {
        const auto& ext = lv.registry.get<Extent>(app.entity);
        stroke.resizing = true;
        stroke.grab_offset = ImVec2{ext.width - mouse_cells.x, ext.height - mouse_cells.y};
        break;
      }
      Entity hit = pick(lv.registry, Position{mouse_cells.x, mouse_cells.y}, 8.0F / cv.scale);
      // Something with a point of its own is over the sprites, and a portal's area is under them:
      // a door stands on the portal it is the door of
      if (app.view.objects and (hit == kNullEntity or lv.registry.all_of<Portal>(hit)))
      {
        if (const std::size_t object = game_object_at(app, mouse_cells.x, mouse_cells.y); object != kNoGameObject)
        {
          select_game_object(app, object);
          const GameObject& at = app.project->game_objects[object];
          stroke.moving_object = true;
          stroke.grab_offset = ImVec2{
            at.x / static_cast<float>(lv.settings.cell_width) - mouse_cells.x,
            at.y / static_cast<float>(lv.settings.cell_height) - mouse_cells.y};
          stroke.grab_at = io.MousePos;
          break;
        }
      }
      app.game_object.selected = kNoGameObject;
      if (hit == kNullEntity)
      {
        // A region is only reached once nothing else is: a catch-all covering the whole map would
        // otherwise make every portal and marker in it unselectable
        hit = pick_region(lv.registry, Position{mouse_cells.x, mouse_cells.y});
      }
      app.entity = hit;
      if (hit != kNullEntity and lv.registry.all_of<Position>(hit))
      {
        const auto& p = lv.registry.get<Position>(hit);
        stroke.moving = true;
        stroke.grab_offset = ImVec2{p.x - mouse_cells.x, p.y - mouse_cells.y};
        break;
      }
    }
    if (stroke.moving_object)
    {
      const std::size_t index = selected_game_object(app);
      // A click is not a drag: a hand that shakes a pixel must not snap what it only meant to select
      const bool moved = std::hypot(io.MousePos.x - stroke.grab_at.x, io.MousePos.y - stroke.grab_at.y) > 3.0F;
      stroke.dragged_object = stroke.dragged_object or moved;
      if (down and index != kNoGameObject and stroke.dragged_object)
      {
        GameObject& object = app.project->game_objects[index];
        const float x = snapped(mouse_cells.x + stroke.grab_offset.x) * static_cast<float>(lv.settings.cell_width);
        const float y = snapped(mouse_cells.y + stroke.grab_offset.y) * static_cast<float>(lv.settings.cell_height);
        if (x != object.x or y != object.y)
        {
          object.x = x;
          object.y = y;
          app.project_modified = true;
        }
      }
      if (!down)
      {
        stroke.moving_object = false;
        stroke.dragged_object = false;
      }
      break;
    }
    if (stroke.moving_arrival)
    {
      if (
        (down or released) and lv.registry.valid(app.entity) and
        lv.registry.all_of<Position, Extent, Portal>(app.entity))
      {
        // On the map, since there is nowhere to stand off it
        const Extents map = lv.settings.extents;
        const float x = std::clamp(snapped(mouse_cells.x + stroke.grab_offset.x), 0.0F, static_cast<float>(map.width));
        const float y = std::clamp(snapped(mouse_cells.y + stroke.grab_offset.y), 0.0F, static_cast<float>(map.height));
        const Position middle =
          level::arrival_of(lv.registry.get<Position>(app.entity), lv.registry.get<Extent>(app.entity), Portal{});
        Position& offset = lv.registry.get<Portal>(app.entity).arrival_offset;
        if (x - middle.x != offset.x or y - middle.y != offset.y)
        {
          offset = Position{x - middle.x, y - middle.y};
          app.modified = true;
        }
      }
      stroke.moving_arrival = down;
      break;
    }
    if (stroke.resizing)
    {
      if (down and lv.registry.valid(app.entity) and lv.registry.all_of<Extent>(app.entity))
      {
        auto& ext = lv.registry.get<Extent>(app.entity);
        const float snap = io.KeyShift ? 0.0F : 0.5F;
        float w = mouse_cells.x + stroke.grab_offset.x;
        float h = mouse_cells.y + stroke.grab_offset.y;
        if (snap > 0.0F)
        {
          w = std::round(w / snap) * snap;
          h = std::round(h / snap) * snap;
        }
        w = std::max(w, 0.5F);
        h = std::max(h, 0.5F);
        if (w != ext.width or h != ext.height)
        {
          ext = Extent{w, h};
          app.modified = true;
        }
      }
      if (released)
      {
        stroke.resizing = false;
      }
      break;
    }
    if (stroke.moving)
    {
      if (down and lv.registry.valid(app.entity))
      {
        auto& p = lv.registry.get<Position>(app.entity);
        // Snap to half cells unless Shift
        const float snap = io.KeyShift ? 0.0F : 0.5F;
        float nx = mouse_cells.x + stroke.grab_offset.x;
        float ny = mouse_cells.y + stroke.grab_offset.y;
        if (snap > 0.0F)
        {
          nx = std::round(nx / snap) * snap;
          ny = std::round(ny / snap) * snap;
        }
        if (nx != p.x or ny != p.y)
        {
          p = Position{nx, ny};
          app.modified = true;
        }
      }
      if (released)
      {
        stroke.moving = false;
      }
      break;
    }
    if (pressed and (tool == Tool::kSelect or editable))
    {
      stroke.dragging_rect = true;
      stroke.anchor = cell;
    }
    if (stroke.dragging_rect)
    {
      const ImVec2 a = cv.to_screen(
        app.view,
        static_cast<float>(std::min(stroke.anchor.x, cell.x)),
        static_cast<float>(std::min(stroke.anchor.y, cell.y)));
      const ImVec2 b = cv.to_screen(
        app.view,
        static_cast<float>(std::max(stroke.anchor.x, cell.x) + 1),
        static_cast<float>(std::max(stroke.anchor.y, cell.y) + 1));
      cv.draw->AddRect(
        a, b, tool == Tool::kSelect ? IM_COL32(255, 230, 60, 255) : IM_COL32(255, 255, 255, 255), 0, 0, 2.0F);
      if (released)
      {
        stroke.dragging_rect = false;
        if (tool == Tool::kRect)
        {
          paint_rect(app, stroke.anchor, cell, io.KeyAlt);
        }
        else
        {
          // Region for WFC generation
          const Extents e = lv.settings.extents;
          const int rx0 = std::clamp(std::min(stroke.anchor.x, cell.x), 0, e.width);
          const int ry0 = std::clamp(std::min(stroke.anchor.y, cell.y), 0, e.height);
          const int rx1 = std::clamp(std::max(stroke.anchor.x, cell.x) + 1, 0, e.width);
          const int ry1 = std::clamp(std::max(stroke.anchor.y, cell.y) + 1, 0, e.height);
          app.generators.region_x = rx0;
          app.generators.region_y = ry0;
          app.generators.region_w = (rx1 - rx0 > 1 or ry1 - ry0 > 1) ? rx1 - rx0 : 0;
          app.generators.region_h = (rx1 - rx0 > 1 or ry1 - ry0 > 1) ? ry1 - ry0 : 0;
        }
      }
    }
    break;
  }
  case Tool::kRegion:
    if (ImGui::IsKeyPressed(ImGuiKey_Escape))
    {
      app.region_redraw = kNullEntity;
    }
    if (pressed)
    {
      stroke.dragging_rect = true;
      stroke.anchor = cell;
    }
    if (stroke.dragging_rect)
    {
      const ImVec2 a = cv.to_screen(
        app.view,
        static_cast<float>(std::min(stroke.anchor.x, cell.x)),
        static_cast<float>(std::min(stroke.anchor.y, cell.y)));
      const ImVec2 b = cv.to_screen(
        app.view,
        static_cast<float>(std::max(stroke.anchor.x, cell.x) + 1),
        static_cast<float>(std::max(stroke.anchor.y, cell.y) + 1));
      cv.draw->AddRectFilled(a, b, IM_COL32(120, 200, 255, 40));
      cv.draw->AddRect(a, b, IM_COL32(120, 200, 255, 255), 0, 0, 2.0F);
      ImGui::SetTooltip("%d x %d", std::abs(cell.x - stroke.anchor.x) + 1, std::abs(cell.y - stroke.anchor.y) + 1);
      if (released)
      {
        stroke.dragging_rect = false;
        const bool redraw = lv.registry.valid(app.region_redraw);
        if (commit_region_rect(app, stroke.anchor, cell) != kNullEntity and redraw)
        {
          // A redraw is a one-off: back to the tool that moves and resizes what is there
          app.tool = Tool::kSelect;
        }
      }
    }
    break;
  case Tool::kPick:
    if (pressed and layer_ok)
    {
      eyedrop(app, cell);
    }
    break;
  case Tool::kPortal:
    if (pressed and lv.settings.extents.contains(cell))
    {
      const auto count = lv.registry.view<Portal>().size();
      app.entity = create_portal(
        lv.registry,
        format<64>("portal_%zu", count + 1),
        Position{static_cast<float>(cell.x), static_cast<float>(cell.y)},
        Extent{1, 1},
        Portal{});
      app.modified = true;
      app.panels.objects = true;
    }
    break;
  case Tool::kMarker:
    if (pressed and lv.settings.extents.contains(cell))
    {
      const auto count = lv.registry.view<Marker>().size();
      app.entity = create_marker(
        lv.registry,
        format<64>("marker_%zu", count + 1),
        "spawn",
        Position{static_cast<float>(cell.x) + 0.5F, static_cast<float>(cell.y) + 0.5F});
      app.modified = true;
      app.panels.objects = true;
    }
    break;
  case Tool::kObject: {
    if (!hovered or !lv.settings.extents.contains(cell))
    {
      break;
    }
    const float x = snapped(mouse_cells.x);
    const float y = snapped(mouse_cells.y);
    // What a click would put here, as it would look
    const GameObject& prototype = app.game_object.prototype;
    draw_game_object_ground(app, prototype, cv.draw, cv.to_screen(app.view, x, y), world_scale(app, cv), 0.6F);
    draw_game_object(app, prototype, cv.draw, cv.to_screen(app.view, x, y), world_scale(app, cv), 0.6F, 0);
    if (pressed)
    {
      place_game_object(app, x, y);
    }
    break;
  }
  case Tool::kPathNode:
    if (pressed)
    {
      if (const Entity hit = node_at(app, cv, mouse_cells); hit != kNullEntity)
      {
        app.entity = hit;
        app.graph = lv.registry.get<PathNode>(hit).graph;
        break;
      }
      if (!lv.settings.extents.contains(cell))
      {
        break;
      }
      if (lv.graphs.empty())
      {
        app.graph = add_graph(lv, "route", GraphKind::kRoad);
      }
      app.graph = std::min<GraphId>(app.graph, static_cast<GraphId>(lv.graphs.size() - 1));
      const float snap = io.KeyShift ? 0.0F : 0.5F;
      const Position p{
        snap > 0.0F ? std::round(mouse_cells.x / snap) * snap : mouse_cells.x,
        snap > 0.0F ? std::round(mouse_cells.y / snap) * snap : mouse_cells.y};
      const Entity node = create_path_node(lv.registry, app.graph, p);
      // Chain from the selected node of the same graph (hold Alt to start a new chain)
      if (
        !io.KeyAlt and lv.registry.valid(app.entity) and lv.registry.all_of<PathNode>(app.entity) and
        lv.registry.get<PathNode>(app.entity).graph == app.graph)
      {
        create_path_edge(lv.registry, app.entity, node);
      }
      app.entity = node;
      app.modified = true;
    }
    // Alt+right-click is the viewport's "select the layer under the cursor", whatever the tool
    if (hovered and ImGui::IsMouseClicked(ImGuiMouseButton_Right) and !io.KeyAlt)
    {
      if (const Entity hit = node_at(app, cv, mouse_cells); hit != kNullEntity)
      {
        destroy_path_node(lv.registry, hit);
        app.entity = (app.entity == hit) ? kNullEntity : app.entity;
        app.route_from = (app.route_from == hit) ? kNullEntity : app.route_from;
        app.modified = true;
      }
    }
    break;
  case Tool::kPathEdge:
    if (pressed)
    {
      const Entity hit = node_at(app, cv, mouse_cells);
      if (hit == kNullEntity)
      {
        app.edge_start = kNullEntity;
      }
      else if (app.edge_start == kNullEntity or !lv.registry.valid(app.edge_start))
      {
        app.edge_start = hit;
      }
      else if (
        hit != app.edge_start and
        lv.registry.get<PathNode>(hit).graph == lv.registry.get<PathNode>(app.edge_start).graph)
      {
        // Toggle the edge
        Entity existing = kNullEntity;
        for (auto [e, edge] : lv.registry.view<PathEdge>().each())
        {
          if ((edge.from == app.edge_start and edge.to == hit) or (edge.from == hit and edge.to == app.edge_start))
          {
            existing = e;
          }
        }
        if (existing != kNullEntity)
        {
          lv.registry.destroy(existing);
        }
        else
        {
          create_path_edge(lv.registry, app.edge_start, hit, 1.0F, !io.KeyShift);
        }
        app.edge_start = io.KeyCtrl ? hit : kNullEntity;
        app.modified = true;
      }
    }
    break;
  }
  if (released)
  {
    // A stroke on the levels is redrawn once it is done rather than on every cell it crosses: the
    // step tiles of a cell follow from all eight of its neighbors, so a half-painted stroke would
    // only draw cliffs that the next cell takes away again
    if (stroke.active and layer_ok)
    {
      levels_edited(app, app.layer);
    }
    stroke.active = false;
  }

  // Hover feedback: brush footprint
  if (
    hovered and lv.settings.extents.contains(cell) and
    (tool == Tool::kPaint or tool == Tool::kAutoTile or tool == Tool::kErase))
  {
    const bool stamping =
      layer_ok and lv.layers[app.layer].kind == LayerKind::kTiles and (tool == Tool::kPaint or tool == Tool::kAutoTile);
    const int r = stamping ? 0 : app.brush.radius;
    const Extents footprint = stamping ? stamp_extents(app) : Extents{1, 1};
    const ImU32 color = editable ? IM_COL32(255, 255, 255, 200) : IM_COL32(255, 80, 80, 200);
    const ImVec2 a = cv.to_screen(app.view, static_cast<float>(cell.x - r), static_cast<float>(cell.y - r));
    const ImVec2 b = cv.to_screen(
      app.view, static_cast<float>(cell.x + r + footprint.width), static_cast<float>(cell.y + r + footprint.height));
    cv.draw->AddRect(a, b, color, 0, 0, 1.5F);
    // A multi-tile stamp can have holes (a tile group's, or the palette selection's), which keep
    // what is under them: outline the cells it actually writes
    memory::Scope hover_scope{app.memory.frame};
    Grid<TileRef> hover{app.memory.frame};
    if (stamping and footprint != Extents{1, 1} and paint_stamp(app, hover))
    {
      for (int y = 0; y < hover.extents.height; ++y)
      {
        for (int x = 0; x < hover.extents.width; ++x)
        {
          if (!hover.at(x, y).empty())
          {
            cv.draw->AddRect(
              cv.to_screen(app.view, static_cast<float>(cell.x + x), static_cast<float>(cell.y + y)),
              cv.to_screen(app.view, static_cast<float>(cell.x + x + 1), static_cast<float>(cell.y + y + 1)),
              color,
              0,
              0,
              1.0F);
          }
        }
      }
    }
  }
}

/// A tool as the toolbar and the menu of a right click offer it
struct ToolButton
{
  Tool tool;
  const char* label;
  /// The key it is also chosen with (see shortcuts)
  const char* key;
  const char* tip;
};
constexpr ToolButton kTools[] = {
  {Tool::kPan, "Pan", "H", "Pan (H; or middle mouse / Space+drag)"},
  {Tool::kPaint, "Paint", "B", "Paint (B)"},
  {Tool::kAutoTile,
   "Auto",
   "T",
   "Auto-tile (T): paints the tile as a shape's center; the tile adjacency rules fill in the edges "
   "and corners around it (water gets its shore, a path its sides), and painting more centers "
   "re-fills around the larger shape"},
  {Tool::kErase, "Erase", "E", "Erase (E)"},
  {Tool::kFill, "Fill", "G", "Flood fill (G)"},
  {Tool::kRect, "Rect", "R", "Rectangle fill (R; Alt to erase)"},
  {Tool::kPick, "Pick", "I", "Eyedropper (I)"},
  {Tool::kSelect,
   "Select",
   "V",
   "Select/move objects; drag a region for WFC (V, or a right click on the map with any other tool). A right click "
   "with this one offers the others"},
  {Tool::kPortal, "Portal", "P", "Place portal (P)"},
  {Tool::kMarker, "Marker", "M", "Place marker (M)"},
  {Tool::kRegion,
   "Region",
   "W",
   "Draw a region (W): drag a rectangle over the map. A region's right-click menu in the Objects "
   "panel redraws one"},
  {Tool::kObject,
   "Object",
   "O",
   "Place a game object (O): a character, an item, a tree, a light. What, the Game objects window says; Shift "
   "places it off the half-cell grid. Escape or a right click stops"},
  {Tool::kPathNode,
   "Node",
   "N",
   "Path nodes (N): click to add (chains from selected; Alt starts a new chain), right-click deletes one"},
  {Tool::kPathEdge,
   "Edge",
   "K",
   "Path edges (K): click two nodes to toggle an edge (Shift: one-way, Ctrl: keep chaining)"},
};

void toolbar(App& app)
{
  for (const auto& b : kTools)
  {
    const bool active = (app.tool == b.tool);
    if (active)
    {
      ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
    }
    if (ImGui::SmallButton(b.label))
    {
      app.tool = b.tool;
    }
    if (active)
    {
      ImGui::PopStyleColor();
    }
    if (ImGui::IsItemHovered())
    {
      ImGui::SetTooltip("%s", b.tip);
    }
    ImGui::SameLine();
  }
  ImGui::SetNextItemWidth(80.0F);
  ImGui::SliderInt("Radius", &app.brush.radius, 0, 32);
  const Level& lv = *app.level;
  if (
    app.tool == Tool::kRegion and lv.registry.valid(app.region_redraw) and lv.registry.all_of<Label>(app.region_redraw))
  {
    ImGui::SameLine();
    ImGui::Text("redrawing region '%s'", lv.registry.get<Label>(app.region_redraw).name.c_str());
    ImGui::SetItemTooltip("The next rectangle dragged replaces this region's. Escape draws a new region instead.");
  }
  // What a stamp writes is not visible on the canvas until it is painted, so the toolbar says when
  // it is a named group rather than the tile in the palette
  if (const TileGroup* group = chosen_group(app); group != nullptr and app.tool == Tool::kPaint)
  {
    ImGui::SameLine();
    ImGui::Text("group '%s' (%d x %d)", group->name.c_str(), group->size.width, group->size.height);
    if (ImGui::IsItemHovered())
    {
      ImGui::SetTooltip("Painting stamps this tile group as one thing. Choose another, or the same one again to stop, "
                        "in Tilesets > Tile groups; Ctrl+Shift+A also stops.");
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Stop##group"))
    {
      app.group.clear();
    }
  }
  if (app.tool == Tool::kAutoTile)
  {
    // Which of the two kinds of rules this tile paints with, so it is plain which tab to edit
    const TerrainId terrain = terrain_of(rule_set(app).auto_tiles, app.paint.tile);
    ImGui::SameLine();
    if (terrain != kNoTerrain)
    {
      ImGui::Text("terrain '%s'", rule_set(app).auto_tiles.terrains[terrain].name.c_str());
      if (ImGui::IsItemHovered())
      {
        ImGui::SetTooltip("This tile belongs to an auto-tiling terrain, so painting lays down its middle and tiles "
                          "the border around it -- edges and inner/outer corners. Edit it in View > Tile adjacency "
                          "rules > Auto-tiling.");
      }
    }
    else if (kWfcUi)
    {
      ImGui::SetNextItemWidth(80.0F);
      ImGui::SliderInt("Refill", &app.auto_tile.radius, 1, 8);
      if (ImGui::IsItemHovered())
      {
        ImGui::SetTooltip("How many cells around what is painted the WFC adjacency rules may re-fill");
      }
      // Auto-tiling has nothing to go on unless the tile being painted is in the rules
      const bool known = find_tile(rule_set(app).wfc, app.paint.tile) < rule_set(app).wfc.tiles.size();
      ImGui::SameLine();
      if (!known)
      {
        ImGui::TextColored(ImVec4{1.0F, 0.6F, 0.3F, 1.0F}, "no rules for this tile");
        if (ImGui::IsItemHovered())
        {
          ImGui::SetTooltip("The tile being painted is in neither kind of tile adjacency rules, so nothing can be "
                            "filled in around it. Add it in View > Tile adjacency rules.");
        }
      }
      else
      {
        ImGui::TextDisabled("WFC rules");
        if (ImGui::IsItemHovered())
        {
          ImGui::SetTooltip("This tile has no auto-tiling terrain, so the WFC adjacency rules are scored against its "
                            "neighbors instead. Those rules cannot prescribe inner and outer corners: give the tile a "
                            "terrain under View > Tile adjacency rules > Auto-tiling for that.");
        }
      }
    }
    else
    {
      // With WFC held back (kWfcUi) a terrain is the only thing the tool can paint with, so a tile
      // that has none says so rather than offering the fallback's settings
      ImGui::TextColored(ImVec4{1.0F, 0.6F, 0.3F, 1.0F}, "no terrain for this tile");
      if (ImGui::IsItemHovered())
      {
        ImGui::SetTooltip("The tile being painted belongs to no auto-tiling terrain, so nothing can be tiled around "
                          "it. Give it one under View > Tile adjacency rules > Auto-tiling.");
      }
    }
  }
  if (app.layer < lv.layers.size() and is_scalar(lv.layers[app.layer].kind))
  {
    static constexpr const char* kModes[] = {"Set", "Raise", "Lower", "Smooth", "Flatten"};
    ImGui::SameLine();
    ImGui::SetNextItemWidth(80.0F);
    int mode = static_cast<int>(app.brush.scalar_mode);
    if (ImGui::Combo("##mode", &mode, kModes, IM_ARRAYSIZE(kModes)))
    {
      app.brush.scalar_mode = static_cast<ScalarMode>(mode);
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(70.0F);
    ImGui::DragFloat("Strength", &app.brush.strength, 0.001F, 0.0F, 1.0F, "%.3f");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(70.0F);
    ImGui::DragFloat("Value", &app.brush.value, 0.005F);
    if (app.brush.scalar_mode == ScalarMode::kSmooth)
    {
      ImGui::SameLine();
      ImGui::SetNextItemWidth(70.0F);
      ImGui::DragInt("Kernel", &app.brush.smooth_radius, 0.1F, 1, 8, "%d cell(s)");
      if (ImGui::IsItemHovered())
      {
        ImGui::SetTooltip("How far each cell under the brush is averaged over. The Layers panel's \"Smooth heights\" "
                          "does the same over the whole map or the selected region.");
      }
    }
  }
  ImGui::SameLine();
  ImGui::SetNextItemWidth(90.0F);
  float zoom = app.view.cell_pixels;
  if (ImGui::SliderFloat("Zoom", &zoom, 1.0F, 128.0F, "%.0f px", ImGuiSliderFlags_Logarithmic))
  {
    app.view.cell_pixels = zoom;
  }
}

}  // namespace

int tile_coverage(const App& app, TileRef t, bool with_ground)
{
  if (t.tileset >= app.project->tilesets.size() or t.tileset >= kMaxTileSets)
  {
    return 0;
  }
  const TileSet& ts = app.project->tilesets[t.tileset];
  const TileIndex drawn = seasonal_tile(ts, t.tile, view_season(app));
  // No colors yet (the atlas has not loaded) says nothing about coverage, so the tile counts
  const auto& colors = app.assets.tile_colors[t.tileset];
  const auto coverage = [&colors](TileIndex i) -> int { return i < colors.size() ? colors[i].a : 255; };
  int a = coverage(drawn);
  if (with_ground and drawn < ts.tiles.size() and ts.tiles[drawn].beneath_tile != kNoTileIndex)
  {
    // The two halves share out one tile's pixels, so between them they cover what it did
    a = std::min(255, a + coverage(ts.tiles[drawn].beneath_tile));
  }
  return a;
}

std::size_t top_tile_layer(const App& app, Cell c)
{
  const Level& lv = *app.level;
  const bool with_ground = app.view.split_parts != SplitParts::kHidden;
  for (std::size_t n = lv.layers.size(); n-- > 0;)
  {
    const Layer& layer = lv.layers[n];
    if (layer.kind != LayerKind::kTiles or !layer.visible or layer.opacity <= 0.0F or !extents(layer).contains(c))
    {
      continue;
    }
    const TileRef t = plane<TileGrid>(layer).at(c);
    if (t.empty() or tile_coverage(app, t, with_ground) < kBareCoverage)
    {
      continue;
    }
    return n;
  }
  return lv.layers.size();
}

Entity commit_region_rect(App& app, Cell a, Cell b)
{
  Level& lv = *app.level;
  Registry& reg = lv.registry;
  const Extents e = lv.settings.extents;
  const int x0 = std::clamp(std::min(a.x, b.x), 0, e.width);
  const int y0 = std::clamp(std::min(a.y, b.y), 0, e.height);
  const int x1 = std::clamp(std::max(a.x, b.x) + 1, 0, e.width);
  const int y1 = std::clamp(std::max(a.y, b.y) + 1, 0, e.height);
  if (x1 <= x0 or y1 <= y0)
  {
    return kNullEntity;
  }
  const Position position{static_cast<float>(x0), static_cast<float>(y0)};
  const Extent extent{static_cast<float>(x1 - x0), static_cast<float>(y1 - y0)};
  Entity region = app.region_redraw;
  app.region_redraw = kNullEntity;
  if (reg.valid(region) and reg.all_of<Region, Position, Extent>(region))
  {
    reg.get<Position>(region) = position;
    reg.get<Extent>(region) = extent;
  }
  else
  {
    const auto count = reg.view<Region>().size();
    region = create_region(reg, format<64>("region_%zu", count + 1), position, extent, Region{});
  }
  app.entity = region;
  app.modified = true;
  app.panels.objects = true;
  return region;
}

namespace
{

/**
 * @brief Alt held over the map: names the tile layer drawn on top at the cursor, outlines the cell,
 * and selects that layer on a right-click
 *
 * Alt is claimed while it is held here, since a lone Alt press and release is otherwise ImGui's
 * "move keyboard focus to the menu bar", which would steal focus every time a layer was peeked at.
 */
void layer_peek(App& app, const Canvas& cv, Cell cell)
{
  const Level& lv = *app.level;
  if (!lv.settings.extents.contains(cell))
  {
    return;
  }
  ImGui::SetKeyOwner(ImGuiMod_Alt, ImGui::GetID("##layer_peek"));
  const ImVec2 p0 = cv.to_screen(app.view, static_cast<float>(cell.x), static_cast<float>(cell.y));
  cv.draw->AddRect(p0, ImVec2{p0.x + cv.scale, p0.y + cv.scale}, IM_COL32(255, 255, 255, 220), 0, 0, 2.0F);
  const std::size_t n = top_tile_layer(app, cell);
  if (n >= lv.layers.size())
  {
    ImGui::SetTooltip("No tile drawn here");
    return;
  }
  const Layer& layer = lv.layers[n];
  const TileRef t = plane<TileGrid>(layer).at(cell);
  const TileSet& ts = app.project->tilesets[t.tileset];
  const char* tile_name = t.tile < ts.tiles.size() ? ts.tiles[t.tile].name.c_str() : "";
  const bool selected = (n == app.layer);
  ImGui::SetTooltip(
    "Layer '%s'%s\ntile %u:%u %s%s",
    layer.name.c_str(),
    selected ? " (selected)" : "",
    t.tileset,
    t.tile,
    tile_name,
    selected ? "" : "\nAlt+right-click to select it and take its tile");
  // Both halves of the one question: which layer draws this cell, and which tile it draws it
  // with. Looking the layer up and then having to eyedrop the same cell to paint with it was the
  // two halves of one answer asked for twice.
  if (ImGui::IsMouseClicked(ImGuiMouseButton_Right))
  {
    app.layer = n;
    pick_tile_into_palette(app, t);
  }
}

}  // namespace

/**
 * @brief Makes <code>t</code> the palette's chosen tile and the paint stamp
 *
 * Shared by the eyedropper and by Alt+right-click, which both answer "what is this cell drawn
 * with?" and must not drift: one of them picking the tile while the other only looked at it is
 * the kind of difference nobody remembers which way round.
 */
void pick_tile_into_palette(App& app, const TileRef t)
{
  if (t.empty() or t.tileset >= app.project->tilesets.size())
  {
    return;
  }
  app.paint.tile = t;
  app.paint.stamp_width = 1;
  app.paint.stamp_height = 1;
  app.tileset = t.tileset;
  app.tile = t.tile;
  // Even if it is the tile that was chosen already, since the palette may have been scrolled away from it
  app.palette_shown = kEmptyTile;
  // A multi-tile selection would otherwise keep being what painting writes
  app.selection.clear();
  app.selection.retarget(t.tileset);
  // A chosen group is the other answer to "what does a stamp write?", so taking a tile clears it
  app.group = GroupSelection{};
}

bool tool_suits_layer(const App& app, Tool tool)
{
  const Level& lv = *app.level;
  const Layer* const layer = app.layer < lv.layers.size() ? &lv.layers[app.layer] : nullptr;
  switch (tool)
  {
  case Tool::kPaint:
  case Tool::kErase:
  case Tool::kFill:
  case Tool::kRect:
    return layer != nullptr and !layer->locked;
  case Tool::kAutoTile:
    return layer != nullptr and !layer->locked and layer->kind == LayerKind::kTiles;
  case Tool::kPick:
    // Which only reads it
    return layer != nullptr;
  case Tool::kPan:
  case Tool::kSelect:
  case Tool::kPortal:
  case Tool::kMarker:
  case Tool::kPathNode:
  case Tool::kPathEdge:
  case Tool::kRegion:
  case Tool::kObject:
    return true;
  }
  return false;
}

void tool_menu_items(App& app)
{
  const Level& lv = *app.level;
  if (app.layer < lv.layers.size())
  {
    const Layer& layer = lv.layers[app.layer];
    ImGui::TextDisabled(
      "Layer '%s' (%s)%s", layer.name.c_str(), enum_name(layer.kind).data(), layer.locked ? " [locked]" : "");
  }
  else
  {
    ImGui::TextDisabled("No layer selected");
  }
  ImGui::Separator();
  for (const ToolButton& b : kTools)
  {
    if (b.tool == app.tool or !tool_suits_layer(app, b.tool))
    {
      continue;
    }
    if (ImGui::MenuItem(b.label, b.key))
    {
      app.tool = b.tool;
    }
    ImGui::SetItemTooltip("%s", b.tip);
  }
}

void paint_rect(App& app, Cell a, Cell b, bool erase)
{
  Level& lv = *app.level;
  if (app.layer >= lv.layers.size() or lv.layers[app.layer].locked)
  {
    return;
  }
  app.undo.snapshot(lv, app.layer, "Rectangle");
  fill_rect(app, a, b, erase);
  invalidate_layer(app, app.layer);
  app.modified = true;
  levels_edited(app, app.layer);
}

TerrainId auto_tile_terrain(const App& app) { return terrain_of(rule_set(app).auto_tiles, app.paint.tile); }

void auto_tile_stroke(App& app, std::size_t layer, const Cell* painted, std::size_t count)
{
  Level& lv = *app.level;
  LVL_ASSERT_LT(layer, lv.layers.size());
  auto& grid = plane<TileGrid>(lv.layers[layer]);
  const TerrainId terrain = auto_tile_terrain(app);
  AutoTileStatus status;
  if (terrain != kNoTerrain)
  {
    // The terrain prescribes the tile of every cell it covers, edges and inner/outer corners
    const auto result =
      procgen::paint_terrain(rule_set(app).auto_tiles, terrain, painted, count, grid, app.memory.frame);
    status.terrain = true;
    status.name = rule_set(app).auto_tiles.terrains[terrain].name.view();
    status.cells = result.covered;
    status.changed = result.changed;
    status.trouble = result.missing;
  }
  else if (!kWfcUi)
  {
    // With WFC held back (kWfcUi) the fallback is not offered, so a tile with no terrain paints
    // nothing and the toolbar says why
    status.terrain = false;
    status.name = "no terrain";
    app.auto_tile_status = status;
    return;
  }
  else
  {
    // No terrain: the WFC rules can still tidy the band against hard constraints
    const auto result = procgen::autotile(
      rule_set(app).wfc,
      painted,
      count,
      procgen::AutoTileParams{.radius = app.auto_tile.radius, .iterations = app.auto_tile.iterations},
      grid,
      app.memory.frame);
    status.terrain = false;
    status.name = "WFC rules";
    status.cells = result.considered;
    status.changed = result.changed;
    status.trouble = result.unresolved;
  }
  app.auto_tile_status = status;
  invalidate_layer(app, layer);
}

void viewport_window(App& app)
{
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2{4, 4});
  const bool visible =
    ImGui::Begin("Viewport", nullptr, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
  ImGui::PopStyleVar();
  if (!visible)
  {
    ImGui::End();
    return;
  }
  toolbar(app);
  update_overlays(app);

  Canvas cv;
  cv.origin = ImGui::GetCursorScreenPos();
  cv.size = ImGui::GetContentRegionAvail();
  cv.size.y -= ImGui::GetTextLineHeightWithSpacing();
  cv.size.x = std::max(cv.size.x, 16.0F);
  cv.size.y = std::max(cv.size.y, 16.0F);
  const Extents e = app.level->settings.extents;
  View& v = app.view;
  if (v.fit)
  {
    v.cell_pixels = std::clamp(
      std::min(cv.size.x / static_cast<float>(e.width), cv.size.y / static_cast<float>(e.height)) * 0.95F,
      1.0F,
      128.0F);
    v.x = (static_cast<float>(e.width) - cv.size.x / v.cell_pixels) * 0.5F;
    v.y = (static_cast<float>(e.height) - cv.size.y / v.cell_pixels) * 0.5F;
    // The dock layout settles over the first frames: keep fitting until then
    v.fit = (app.frame_count < 3);
  }
  if (v.center)
  {
    v.x = v.center_x - cv.size.x / v.cell_pixels * 0.5F;
    v.y = v.center_y - cv.size.y / v.cell_pixels * 0.5F;
    v.center = false;
  }
  v.canvas_x = cv.origin.x;
  v.canvas_y = cv.origin.y;
  v.canvas_w = cv.size.x;
  v.canvas_h = cv.size.y;
  cv.scale = v.cell_pixels;
  ImGui::InvisibleButton(
    "canvas",
    cv.size,
    ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle | ImGuiButtonFlags_MouseButtonRight);
  const bool hovered = ImGui::IsItemHovered();
  ImGuiIO& io = ImGui::GetIO();

  // Zoom around the cursor
  if (hovered and io.MouseWheel != 0.0F)
  {
    const ImVec2 before = cv.to_cells(v, io.MousePos);
    v.cell_pixels = std::clamp(v.cell_pixels * std::pow(1.15F, io.MouseWheel), 1.0F, 128.0F);
    cv.scale = v.cell_pixels;
    const ImVec2 after = cv.to_cells(v, io.MousePos);
    v.x += before.x - after.x;
    v.y += before.y - after.y;
  }
  // Keyboard scrolling
  if ((hovered or ImGui::IsWindowFocused()) and !io.WantTextInput and !io.KeyCtrl)
  {
    const float speed = 600.0F * io.DeltaTime / cv.scale;
    if (ImGui::IsKeyDown(ImGuiKey_LeftArrow) or ImGui::IsKeyDown(ImGuiKey_A))
    {
      v.x -= speed;
    }
    if (ImGui::IsKeyDown(ImGuiKey_RightArrow) or ImGui::IsKeyDown(ImGuiKey_D))
    {
      v.x += speed;
    }
    if (ImGui::IsKeyDown(ImGuiKey_UpArrow) or ImGui::IsKeyDown(ImGuiKey_W))
    {
      v.y -= speed;
    }
    if (ImGui::IsKeyDown(ImGuiKey_DownArrow) or ImGui::IsKeyDown(ImGuiKey_S))
    {
      v.y += speed;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_F))
    {
      v.fit = true;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Delete) and !busy(app) and app.level->registry.valid(app.entity))
    {
      if (app.level->registry.all_of<PathNode>(app.entity))
      {
        destroy_path_node(app.level->registry, app.entity);
      }
      else
      {
        app.level->registry.destroy(app.entity);
      }
      app.entity = kNullEntity;
      app.modified = true;
    }
    else if (ImGui::IsKeyPressed(ImGuiKey_Delete) and !busy(app) and selected_game_object(app) != kNoGameObject)
    {
      request_delete_game_object(app, selected_game_object(app));
    }
  }

  cv.draw = ImGui::GetWindowDrawList();
  cv.draw->PushClipRect(cv.origin, ImVec2{cv.origin.x + cv.size.x, cv.origin.y + cv.size.y}, true);
  draw_layers(app, cv);
  if (v.objects)
  {
    draw_objects(app, cv);
  }
  // Over the world and its objects, as gft draws its own overlay pass
  draw_weather(app, cv);
  game_object_map_menu(app);
  if (ImGui::BeginPopup(kToolMenu))
  {
    tool_menu_items(app);
    ImGui::EndPopup();
  }
  const Generators& g = app.generators;
  if (g.region_w > 0 and g.region_h > 0)
  {
    cv.draw->AddRect(
      cv.to_screen(v, static_cast<float>(g.region_x), static_cast<float>(g.region_y)),
      cv.to_screen(v, static_cast<float>(g.region_x + g.region_w), static_cast<float>(g.region_y + g.region_h)),
      IM_COL32(255, 230, 60, 200),
      0,
      0,
      2.0F);
  }
  if (std::holds_alternative<std::monostate>(app.job))
  {
    handle_tools(app, cv, hovered);
    // Alt alone, so Ctrl/Shift combinations keep meaning what they did
    if (hovered and io.KeyAlt and !io.KeyCtrl and !io.KeyShift)
    {
      const ImVec2 at = cv.to_cells(v, io.MousePos);
      layer_peek(app, cv, Cell{static_cast<int>(std::floor(at.x)), static_cast<int>(std::floor(at.y))});
    }
  }
  cv.draw->PopClipRect();

  // Status line
  const ImVec2 mouse = cv.to_cells(v, io.MousePos);
  const Cell cell{static_cast<int>(std::floor(mouse.x)), static_cast<int>(std::floor(mouse.y))};
  if (app.layer < app.level->layers.size())
  {
    const Layer& layer = app.level->layers[app.layer];
    // Cursor cell only while the mouse is over the canvas (elsewhere its position may be undefined)
    if (hovered)
    {
      ImGui::Text("(%d, %d)  %s  |", cell.x, cell.y, describe(app, cell));
      ImGui::SameLine();
    }
    ImGui::Text("layer '%s' (%s)%s", layer.name.c_str(), enum_name(layer.kind).data(), layer.locked ? " [locked]" : "");
    const AutoTileStatus& status = app.auto_tile_status;
    if (app.tool == Tool::kAutoTile and (status.cells > 0 or status.trouble > 0))
    {
      ImGui::SameLine();
      if (status.trouble > 0)
      {
        ImGui::TextDisabled(
          "| %s: %zu of %zu cells tiled, %zu the rules cannot fill",
          status.name.c_str(),
          status.changed,
          status.cells,
          status.trouble);
      }
      else
      {
        ImGui::TextDisabled("| %s: %zu of %zu cells tiled", status.name.c_str(), status.changed, status.cells);
      }
    }
  }
  ImGui::End();
}

}  // namespace lvl::editor
