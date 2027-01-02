/**
 * @copyright 2026-present Brian Cairl
 *
 * @file panels.cpp
 *
 * Layers, tilesets (slicer + palette), tile metadata, catalogs & seasons, objects & paths,
 * mini-preview and log panels.
 */

// C++ Standard Library
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

// Dear ImGui
#include <imgui.h>
#include <imgui_internal.h>

// LVL
#include "internal.hpp"
#include "lvl/core/logging.hpp"
#include "lvl/project/game_objects.hpp"
#include "lvl/render/compose.hpp"

namespace lvl::editor
{
namespace
{

using namespace level;

/**
 * @brief Collision mask editor: four quadrant toggles plus flags
 *
 * Its items are labelled once and for all ("##nw", "Platform", "Solid", ...), so it has to be told
 * who is drawing it: the Tile metadata panel draws one for the tile and another for the batch edit,
 * and two items of one ID in one window is what ImGui raises its "programmer error" popup over --
 * besides making the two buttons share the one activation state.
 */
bool collision_edit(const char* id, std::uint8_t& mask)
{
  ImGui::PushID(id);
  bool changed = false;
  ImGui::TextUnformatted("Collision");
  const auto quadrant = [&](const char* id, std::uint8_t bit) {
    const bool on = (mask & bit) != 0;
    ImGui::PushStyleColor(ImGuiCol_Button, on ? ImVec4{0.85F, 0.25F, 0.25F, 1.0F} : ImVec4{0.25F, 0.25F, 0.28F, 1.0F});
    if (ImGui::Button(id, ImVec2{22, 22}))
    {
      mask ^= bit;
      changed = true;
    }
    ImGui::PopStyleColor();
  };
  ImGui::BeginGroup();
  quadrant("##nw", collision::kNorthWest);
  ImGui::SameLine(0, 2);
  quadrant("##ne", collision::kNorthEast);
  quadrant("##sw", collision::kSouthWest);
  ImGui::SameLine(0, 2);
  quadrant("##se", collision::kSouthEast);
  ImGui::EndGroup();
  ImGui::SameLine();
  ImGui::BeginGroup();
  const auto flag = [&](const char* label, std::uint8_t bit) {
    bool on = (mask & bit) != 0;
    if (ImGui::Checkbox(label, &on))
    {
      mask = static_cast<std::uint8_t>(on ? (mask | bit) : (mask & ~bit));
      changed = true;
    }
  };
  flag("Platform", collision::kPlatform);
  flag("Trigger", collision::kTrigger);
  flag("Blocks sight", collision::kSightBlocker);
  if (ImGui::SmallButton("Solid"))
  {
    mask |= collision::kSolid;
    changed = true;
  }
  ImGui::SameLine();
  if (ImGui::SmallButton("None"))
  {
    mask = 0;
    changed = true;
  }
  ImGui::EndGroup();
  ImGui::PopID();
  return changed;
}

}  // namespace

bool tile_uv(const App& app, TileRef tile, ImTextureID& texture, ImVec2& uv0, ImVec2& uv1)
{
  const project::Project& pr = *app.project;
  if (tile.empty() or tile.tileset >= pr.tilesets.size() or !app.assets.textures[tile.tileset].valid())
  {
    return false;
  }
  const Texture& tex = app.assets.textures[tile.tileset];
  const TileRect r = tile_rect(pr.tilesets[tile.tileset].slice, tex.width, tex.height, tile.tile);
  texture = texture_id(tex);
  uv0 = ImVec2{static_cast<float>(r.x) / tex.width, static_cast<float>(r.y) / tex.height};
  uv1 = ImVec2{static_cast<float>(r.x + r.width) / tex.width, static_cast<float>(r.y + r.height) / tex.height};
  return true;
}

bool scroll_into_view(const ImVec2& from, const ImVec2& to)
{
  ImGuiWindow* const window = ImGui::GetCurrentWindow();
  if (window->SkipItems)
  {
    return false;
  }
  ImGui::ScrollToRect(
    window,
    ImRect{from, to},
    ImGuiScrollFlags_KeepVisibleCenterX | ImGuiScrollFlags_KeepVisibleCenterY | ImGuiScrollFlags_NoScrollParent);
  return true;
}

void tile_image(const App& app, TileRef tile, float size)
{
  ImTextureID texture{};
  ImVec2 uv0;
  ImVec2 uv1;
  if (!tile_uv(app, tile, texture, uv0, uv1))
  {
    ImGui::Dummy(ImVec2{size, size});
    return;
  }
  ImGui::Image(texture, ImVec2{size, size}, uv0, uv1);
}

bool group_image(const App& app, std::size_t tileset, const TileGroup& group, float max_extent, float max_cell)
{
  const project::Project& pr = *app.project;
  if (
    tileset >= pr.tilesets.size() or !app.assets.textures[tileset].valid() or group.size.width <= 0 or
    group.size.height <= 0)
  {
    return false;
  }
  const TileSet& ts = pr.tilesets[tileset];
  // At the tiles' own aspect, so a tileset of tall tiles does not come out squashed
  const float tw = static_cast<float>(std::max(ts.slice.tile_width, 1));
  const float th = static_cast<float>(std::max(ts.slice.tile_height, 1));
  const float scale = std::min(
    {max_extent / (tw * static_cast<float>(group.size.width)),
     max_extent / (th * static_cast<float>(group.size.height)),
     max_cell / std::max(tw, th)});
  const ImVec2 cell{tw * scale, th * scale};
  const ImVec2 origin = ImGui::GetCursorScreenPos();
  ImGui::Dummy(ImVec2{cell.x * static_cast<float>(group.size.width), cell.y * static_cast<float>(group.size.height)});
  ImDrawList* draw = ImGui::GetWindowDrawList();
  const auto blit = [&](TileIndex tile, ImVec2 at) {
    ImTextureID texture{};
    ImVec2 uv0;
    ImVec2 uv1;
    if (tile_uv(app, TileRef{static_cast<TileSetId>(tileset), tile}, texture, uv0, uv1))
    {
      draw->AddImage(texture, at, ImVec2{at.x + cell.x, at.y + cell.y}, uv0, uv1);
    }
  };
  for (int y = 0; y < group.size.height; ++y)
  {
    for (int x = 0; x < group.size.width; ++x)
    {
      const TileIndex tile = group_cell(ts, group, x, y);
      if (tile == kNoTileIndex)
      {
        continue;
      }
      const ImVec2 at{origin.x + cell.x * static_cast<float>(x), origin.y + cell.y * static_cast<float>(y)};
      // The ground part goes down first, as the viewport draws it, so a split tile looks whole
      if (tile < ts.tiles.size() and ts.tiles[tile].beneath_tile != kNoTileIndex)
      {
        blit(ts.tiles[tile].beneath_tile, at);
      }
      blit(tile, at);
    }
  }
  return true;
}

// -------------------------------------------------------------------------------------------------
// Layers
// -------------------------------------------------------------------------------------------------

/**
 * @brief Shaping a heightmap by hand: a mound stamped over it, and a smoothing pass
 *
 * Drawn only while the selected layer is a heightmap, because that is the layer both act on -- the
 * controls would mean nothing beside a tile or a semantic layer, and both write scalar heights.
 * They sit here rather than in the Generate panel for the same reason: the Generate panel's
 * heightmap tab makes a heightmap out of noise, while these two are what the user reaches for with
 * one already in front of them.
 */
void height_tools_section(App& app, std::size_t layer)
{
  Generators& g = app.generators;
  ImGui::SeparatorText("Heightmap tools");
  const bool has_region = g.region_w > 0 and g.region_h > 0;
  if (has_region)
  {
    ImGui::Checkbox("Only the selected region", &g.shape_region);
    if (ImGui::IsItemHovered())
    {
      ImGui::SetTooltip(
        "The select tool's rectangle is %d x %d cells. Off, both tools act on the whole map.", g.region_w, g.region_h);
    }
  }
  else
  {
    ImGui::TextDisabled("Whole map");
    ImGui::SetItemTooltip("Drag a region with the Select tool to shape part of it");
  }
  if (ImGui::TreeNodeEx("pyramid", ImGuiTreeNodeFlags_DefaultOpen, "Pyramid"))
  {
    procgen::PyramidParams& p = g.pyramid;
    ImGui::SetNextItemWidth(120.0F);
    enum_combo("Shape", p.kind);
    if (ImGui::IsItemHovered())
    {
      ImGui::SetTooltip("A pyramid is square, so every terrace cut out of it is a square ring the step tiles have a "
                        "corner for. A cone or a diamond is a shape to look at rather than one to tile.");
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(120.0F);
    enum_combo("Combine", p.blend);
    if (ImGui::IsItemHovered())
    {
      ImGui::SetTooltip("How the mound meets the heights already there: it replaces them, adds to them, keeps "
                        "whichever is higher or lower, or scales them (which fades a map to its rim).");
    }
    ImGui::DragFloat("Peak", &p.peak, 0.005F);
    ImGui::DragFloat("Base", &p.base, 0.005F);
    ImGui::SliderFloat("Flat top", &p.plateau, 0.0F, 1.0F);
    if (ImGui::IsItemHovered())
    {
      ImGui::SetTooltip("How far out the flat top reaches, as a fraction of the way to the rim. The rest is slope.");
    }
    ImGui::SliderInt("Steps", &p.steps, 0, 16, p.steps == 0 ? "smooth" : "%d");
    if (ImGui::IsItemHovered())
    {
      ImGui::SetTooltip("Cuts the slope into this many flat rings, so the mound is already the terraces it will be "
                        "cut into -- which is how a hill comes out of Height steps with nothing the tiles cannot "
                        "draw. 0 leaves the slope smooth.");
    }
    ImGui::Checkbox("Rounded", &p.rounded);
    if (ImGui::IsItemHovered())
    {
      ImGui::SetTooltip("Eases the slope off at the top and the bottom rather than leaving it straight.");
    }
    if (ImGui::Button("Stamp pyramid", ImVec2{-1, 0}))
    {
      stamp_pyramid(app, layer);
    }
    if (g.pyramid_result.cells > 0)
    {
      ImGui::TextDisabled("%zu of %zu cell(s) changed", g.pyramid_result.changed, g.pyramid_result.cells);
    }
    ImGui::TreePop();
  }
  if (ImGui::TreeNodeEx("smooth", ImGuiTreeNodeFlags_DefaultOpen, "Smooth"))
  {
    procgen::SmoothParams& sm = g.smooth;
    ImGui::SliderInt("Radius", &sm.radius, 1, 8, "%d cell(s)");
    if (ImGui::IsItemHovered())
    {
      ImGui::SetTooltip("How far each cell is averaged over. A larger radius takes out larger bumps.");
    }
    ImGui::SliderFloat("Amount", &sm.amount, 0.0F, 1.0F);
    if (ImGui::IsItemHovered())
    {
      ImGui::SetTooltip("How much of the averaged value each cell takes. 1 is fully smoothed.");
    }
    ImGui::SliderInt("Passes", &sm.iterations, 1, 8);
    ImGui::SameLine();
    info_button(
      "smooth_brush",
      "The Smooth brush (pick Smooth in the viewport toolbar) does the same averaging under the brush, so one "
      "stroke takes the roughness out of one hill instead of the whole map.");
    if (ImGui::Button("Smooth heights", ImVec2{-1, 0}))
    {
      smooth_heights(app, layer);
    }
    if (g.smooth_result.cells > 0)
    {
      ImGui::TextDisabled(
        "%zu of %zu cell(s) changed, largest %.3f",
        g.smooth_result.changed,
        g.smooth_result.cells,
        static_cast<double>(g.smooth_result.max_delta));
    }
    ImGui::TreePop();
  }
}

void reorder_layer(App& app, std::size_t from, std::size_t to)
{
  Level& lv = *app.level;
  if (from >= lv.layers.size() or to >= lv.layers.size() or from == to)
  {
    return;
  }
  move_layer(lv, from, to);
  app.layer = to;
  app.undo.clear();
  invalidate_view(app);
  app.modified = true;
}

void add_ground_layer(App& app, std::size_t source)
{
  Level& lv = *app.level;
  if (source >= lv.layers.size() or lv.layers[source].kind != LayerKind::kTiles)
  {
    return;
  }
  if (lv.layers.size() >= kMaxLayers)
  {
    report(app, Status::error(format<96>("a level holds at most %zu layers", kMaxLayers)));
    return;
  }
  const Name name = lv.layers[source].name;
  const std::size_t cells = level::add_ground_layer(app.project->tilesets, lv, source);
  if (cells == 0)
  {
    report(
      app,
      Status::error(format<256>(
        "no tile on layer '%s' has a ground part; cut them out with View > Split tiles first", name.c_str())));
    return;
  }
  // The new layer took the source's place, which moved up one
  app.layer = source;
  app.undo.clear();
  invalidate_view(app);
  app.modified = true;
  LVL_LOG_INFO() << "Added layer '" << lv.layers[source].name << "' from the ground parts on '" << name
                 << "': " << cells << " cell(s)";
}

std::size_t layer_drop_target(const float* row_bottom, std::size_t rows, float y)
{
  LVL_ASSERT_GT(rows, 0U);
  std::size_t d = 0;
  while (d + 1 < rows and y >= row_bottom[d])
  {
    ++d;
  }
  return rows - 1 - d;
}

namespace
{

/**
 * @brief Carries a picked-up Layers panel row: where it would land, and dropping it there
 *
 * `row_top`/`row_bottom` are the rows' edges in the order drawn (top layer first). Releasing the
 * button drops the row; Escape, or a release this frame never saw (the panel was skipped while a
 * job ran), puts it back, since the mouse position then says nothing about where it was meant to go.
 */
void layer_drag_update(App& app, const float* row_top, const float* row_bottom, std::size_t rows)
{
  LayerDrag& drag = app.layer_drag;
  if (!drag.active)
  {
    return;
  }
  const Level& lv = *app.level;
  if (rows == 0 or rows != lv.layers.size() or drag.from >= rows or ImGui::IsKeyPressed(ImGuiKey_Escape))
  {
    drag.active = false;
    return;
  }
  const float y = ImGui::GetMousePos().y;
  const std::size_t to = layer_drop_target(row_bottom, rows, y);
  if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
  {
    drag.active = false;
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Left))
    {
      reorder_layer(app, drag.from, to);
    }
    return;
  }

  // Where it would land: a line on the side of the target row the carried one ends up, which is
  // above it when moving up the stack (to a higher index) and below it when moving down
  ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
  if (to != drag.from)
  {
    const std::size_t d = rows - 1 - to;
    const float line_y = to > drag.from ? row_top[d] : row_bottom[d];
    const float x0 = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMin().x;
    const float x1 = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
    ImGui::GetWindowDrawList()->AddLine(
      ImVec2{x0, line_y}, ImVec2{x1, line_y}, ImGui::GetColorU32(ImGuiCol_DragDropTarget), 2.0F);
  }
  ImGui::SetTooltip("%s", lv.layers[drag.from].name.c_str());

  // A list longer than the panel scrolls when the row is carried to its edge
  const float top = ImGui::GetWindowPos().y;
  const float bottom = top + ImGui::GetWindowHeight();
  const float margin = ImGui::GetTextLineHeightWithSpacing();
  const float step = margin * 0.5F;
  if (y < top + margin * 2.0F)
  {
    ImGui::SetScrollY(std::max(0.0F, ImGui::GetScrollY() - step));
  }
  else if (y > bottom - margin)
  {
    ImGui::SetScrollY(std::min(ImGui::GetScrollMaxY(), ImGui::GetScrollY() + step));
  }
}

/// What a kind of starting moisture layer is, and amounts of it worth painting
struct MoisturePaint
{
  struct Amount
  {
    const char* label;
    float value;
    const char* what;
  };
  const char* what;
  std::array<Amount, 4> amounts;
};

const MoisturePaint& moisture_paint(LayerKind kind)
{
  static constexpr MoisturePaint kHumidity{
    "Water in the air as the game starts, 1 being all that it can hold.\nWhat is over that starts falling at once.",
    {{{"Clear", 0.001F, "None at all"},
      {"Cloudy", 0.9F, "Not quite enough to fall"},
      {"Shower", 1.25F, "Falls at once, and is soon over"},
      {"Downpour", 2.0F, "Falls at once, and for longer"}}}};
  static constexpr MoisturePaint kAccumulation{
    "Snow lying on the ground as the game starts, however warm it is: it melts from there.\n1 is a full cover.",
    {{{"Bare", 0.001F, "None at all"},
      {"Dusting", 0.25F, "Snow in patches"},
      {"Covered", 1.0F, "Snow all over"},
      {"Deep", 2.0F, "Snow all over, that lasts longer"}}}};
  static constexpr MoisturePaint kMoisture{
    "Water soaked into the ground as the game starts, 1 being as wet as a body of water.",
    {{{"Dry", 0.001F, "None at all"},
      {"Damp", 0.25F, "A quarter as wet as a body of water"},
      {"Wet", 0.6F, "Mist lies on it where the air is damp"},
      {"Sodden", 1.0F, "As wet as a body of water"}}}};
  return (kind == LayerKind::kHumidity) ? kHumidity : (kind == LayerKind::kAccumulation) ? kAccumulation : kMoisture;
}

/// Amounts to paint, each setting the brush to it
void moisture_paint_fields(App& app, LayerKind kind)
{
  const MoisturePaint& paint = moisture_paint(kind);
  for (std::size_t i = 0; i < paint.amounts.size(); ++i)
  {
    const auto& amount = paint.amounts[i];
    if (i != 0)
    {
      ImGui::SameLine();
    }
    if (ImGui::Button(amount.label))
    {
      app.brush.scalar_mode = ScalarMode::kSet;
      app.brush.value = amount.value;
    }
    ImGui::SetItemTooltip("%s (paints %g)", amount.what, static_cast<double>(amount.value));
  }
  ImGui::TextDisabled("Erasing leaves a cell to the weather.");
}

}  // namespace

void layers_panel(App& app)
{
  if (!ImGui::Begin("Layers", &app.panels.layers))
  {
    // A row cannot be carried through a panel that is not drawn
    app.layer_drag.active = false;
    ImGui::End();
    return;
  }
  if (skip_while_busy(app))
  {
    app.layer_drag.active = false;
    return;
  }
  Level& lv = *app.level;
  const project::Project& pr = *app.project;
  if (ImGui::Button("Add"))
  {
    ImGui::OpenPopup("add_layer");
  }
  if (ImGui::BeginPopup("add_layer"))
  {
    for (std::size_t k = 0; k < kLayerKindCount; ++k)
    {
      const auto kind = static_cast<LayerKind>(k);
      if (ImGui::Selectable(enum_name(kind).data()) and lv.layers.size() < kMaxLayers)
      {
        app.layer = add_layer(lv, kind, enum_name(kind));
        app.undo.clear();
        invalidate_view(app);
        app.modified = true;
      }
      if (is_starting_moisture(kind))
      {
        ImGui::SetItemTooltip("%s", moisture_paint(kind).what);
      }
    }
    ImGui::EndPopup();
  }
  ImGui::SameLine();
  ImGui::BeginDisabled(app.layer >= lv.layers.size());
  if (ImGui::Button("Remove"))
  {
    remove_layer(lv, app.layer);
    app.layer = std::min(app.layer, lv.layers.empty() ? 0 : lv.layers.size() - 1);
    app.undo.clear();
    invalidate_view(app);
    app.modified = true;
  }
  ImGui::SameLine();
  if (ImGui::ArrowButton("##up", ImGuiDir_Up))
  {
    reorder_layer(app, app.layer, app.layer + 1);
  }
  ImGui::SameLine();
  if (ImGui::ArrowButton("##down", ImGuiDir_Down) and app.layer > 0)
  {
    reorder_layer(app, app.layer, app.layer - 1);
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  info_button(
    "layers",
    "Layers are drawn in the order listed, the top one over the rest. The arrows move the selected layer one "
    "place.\n\nHold a layer's name to pick it up, then drag it up or down the list. Escape puts it back where it "
    "was. Reordering clears the undo history.");
  ImGui::Separator();

  // Top layer first. Each row's bottom edge is kept, in the order drawn, to say where a dragged
  // row would land
  LayerDrag& drag = app.layer_drag;
  std::array<float, kMaxLayers> row_bottom = {};
  std::array<float, kMaxLayers> row_top = {};
  std::size_t rows = 0;
  for (std::size_t n = lv.layers.size(); n-- > 0;)
  {
    Layer& layer = lv.layers[n];
    ImGui::PushID(static_cast<int>(n));
    if (delete_button("Delete layer"))
    {
      request_delete(
        app,
        PendingDelete{
          .kind = DeleteKind::kLayer,
          .index = n,
          .what = format<128>("layer '%s'", layer.name.c_str()),
          .detail = "Its cells are lost, and the undo history is cleared."});
    }
    if (ImGui::Checkbox("##visible", &layer.visible))
    {
      app.minimap_dirty = true;
    }
    if (ImGui::IsItemHovered())
    {
      ImGui::SetTooltip("Visible");
    }
    ImGui::SameLine();
    ImGui::Checkbox("##locked", &layer.locked);
    if (ImGui::IsItemHovered())
    {
      ImGui::SetTooltip("Locked");
    }
    ImGui::SameLine();
    const bool carried = drag.active and drag.from == n;
    if (ImGui::Selectable(
          format<128>("%s  [%s]", layer.name.c_str(), enum_name(layer.kind).data()), app.layer == n or carried))
    {
      app.layer = n;
    }
    // A press held long enough on the name picks the row up; a click only selects it
    if (
      !drag.active and ImGui::IsItemActive() and
      ImGui::GetIO().MouseDownDuration[ImGuiMouseButton_Left] >= kLayerLongPressSeconds)
    {
      drag = LayerDrag{.from = n, .active = true};
      app.layer = n;
    }
    if (rows < row_bottom.size())
    {
      row_top[rows] = ImGui::GetItemRectMin().y;
      row_bottom[rows] = ImGui::GetItemRectMax().y;
      ++rows;
    }
    ImGui::PopID();
  }
  layer_drag_update(app, row_top.data(), row_bottom.data(), rows);

  if (app.layer < lv.layers.size())
  {
    Layer& layer = lv.layers[app.layer];
    ImGui::SeparatorText("Layer");
    input_text("Name", layer.name);
    if (ImGui::SliderFloat("Opacity", &layer.opacity, 0.0F, 1.0F))
    {
      app.minimap_dirty = true;
    }
    if (layer.kind == LayerKind::kTiles)
    {
      // Nothing to show for it here -- lvl draws no objects to sort against -- so the tooltip is
      // what says why it exists. It is authored here because which layer a canopy lives on is a
      // fact about the level rather than a setting of whichever game reads it.
      if (ImGui::Checkbox("Z-sorted", &layer.z_sorted))
      {
        app.modified = true;
      }
      ImGui::SetItemTooltip("Drawn among the game's objects by depth, rather than flat beneath them.\n"
                            "Turn it on for canopies, roofs and doorways -- anything that should\n"
                            "pass in front of a character standing behind it.");

      // The rate is the layer's and the frames are the tiles', so this is a number here and a
      // cycle in the Tilesets panel. The whole layer runs in step, which is what makes an ocean
      // read as one body of water rather than a field of independent twitches.
      ImGui::SetNextItemWidth(110.0F);
      if (ImGui::DragFloat("Animate", &layer.animation_fps, 0.05F, 0.0F, 60.0F, "%.2f /s"))
      {
        layer.animation_fps = std::max(0.0F, layer.animation_fps);
        app.modified = true;
      }
      ImGui::SetItemTooltip("Cycles per second through the frames its tiles carry (Tilesets >\n"
                            "Animation). 0 holds every cell on frame 0, which is what the cells\n"
                            "hold. View > Animate plays it here; a game reads the rate either way.");
      if (layer.animation_fps > 0.0F)
      {
        std::size_t animated = 0;
        const auto& g = plane<TileGrid>(layer);
        for (std::size_t i = 0; i < g.values.size(); ++i)
        {
          const TileRef t = g.values[i];
          animated += (!t.empty() and t.tileset < pr.tilesets.size() and
                       find_animation(pr.tilesets[t.tileset], t.tile) != nullptr)
            ? 1
            : 0;
        }
        // A rate on a layer whose tiles carry no frames is the quiet way this does nothing, and
        // the count is what says so before the game is run
        if (animated == 0)
        {
          ImGui::TextColored(ImVec4{0.95F, 0.75F, 0.35F, 1.0F}, "No tile here carries frames yet.");
        }
        else
        {
          ImGui::TextDisabled("%zu cell(s) animate.", animated);
        }
      }
    }
    if (layer.kind != LayerKind::kTiles)
    {
      if (is_scalar(layer.kind))
      {
        if (enum_combo("Preview", layer.preview))
        {
          invalidate_layer(app, app.layer);
        }
        if (ImGui::DragFloatRange2("Range", &layer.range_min, &layer.range_max, 0.01F))
        {
          invalidate_layer(app, app.layer);
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Fit"))
        {
          fit_range(layer);
          invalidate_layer(app, app.layer);
        }
        if (
          layer.preview == Preview::kContours and
          ImGui::DragFloat("Contour step", &layer.contour_interval, 0.005F, 0.01F, 1.0F))
        {
          invalidate_layer(app, app.layer);
        }
      }
      // What painting writes on this layer
      info_header(
        "Paint value",
        "What painting writes on this layer. For a layer of amounts, such as a heightmap, the brush's mode, "
        "strength and value are in the viewport toolbar.\n\n"
        "Humidity, accumulation and moisture say how much water the game's weather starts with: in the air, lying "
        "on the ground, and soaked into it. Where there is humidity over 1 it is raining, or snowing, as the game "
        "starts. A cell at 0 is left to the weather. The game reads the lowest layer of each kind, shown or not.");
      switch (layer.kind)
      {
      case LayerKind::kSemantic:
        catalog_combo("Semantic", pr.semantics, app.paint.semantic);
        break;
      case LayerKind::kMaterial:
        catalog_combo("Material", pr.materials, app.paint.material);
        break;
      case LayerKind::kCollision:
        collision_edit("paint", app.paint.collision);
        break;
      case LayerKind::kLevel: {
        // No higher than cutting the heightmap could make, which is what the steps are drawn up to
        const int ceiling = std::max(1, app.generators.terrace.max_level);
        int level = std::min(static_cast<int>(app.paint.level), ceiling);
        if (ImGui::DragInt("Level", &level, 0.1F, 0, ceiling))
        {
          app.paint.level = static_cast<std::uint16_t>(std::clamp(level, 0, ceiling));
        }
        if (ImGui::IsItemHovered())
        {
          ImGui::SetTooltip("The height level painting writes; erasing writes 0.\n"
                            "The step tiles are redrawn once each stroke is done, unless\n"
                            "Generate > Height steps > \"Redraw the tiles too\" is off.");
        }
        break;
      }
      case LayerKind::kHumidity:
      case LayerKind::kAccumulation:
      case LayerKind::kMoisture:
        moisture_paint_fields(app, layer.kind);
        break;
      default:
        break;
      }
      if (layer.kind == LayerKind::kHeight)
      {
        height_tools_section(app, app.layer);
      }
    }
    else
    {
      ImGui::TextDisabled("Paint tile");
      ImGui::SetItemTooltip("Painting writes the tile selected in the Tilesets palette");
      tile_image(app, app.paint.tile, 32.0F);
      // Last, since it changes which layer is selected
      if (ImGui::Button("New layer from ground parts"))
      {
        add_ground_layer(app, app.layer);
      }
      ImGui::SetItemTooltip("Adds a tile layer directly below this one, holding the ground part of every\n"
                            "split tile here (View > Split tiles) at the same cell.\n\n"
                            "This layer is not changed, and its tiles still draw their own ground parts.\n"
                            "Clears the undo history.");
      if (ImGui::Button("Squash tile layers..."))
      {
        open_squash(app);
      }
      ImGui::SetItemTooltip("Makes one layer of several, each cell keeping one of the tiles stacked there");
    }
  }
  ImGui::End();
}

// -------------------------------------------------------------------------------------------------
// Tilesets: list, slicer, palette
// -------------------------------------------------------------------------------------------------

// -------------------------------------------------------------------------------------------------
// Tile groups
// -------------------------------------------------------------------------------------------------

bool rename_group(App& app, const GroupId group, const std::string_view name)
{
  std::size_t rebound = 0;
  if (const Status renamed = project::rename_group(*app.project, app.tileset, group, name, &rebound); !renamed.ok)
  {
    report(app, renamed);
    return false;
  }
  if (rebound > 0)
  {
    LVL_LOG_INFO() << "Renamed tile group to '" << name << "'; " << rebound << " scatter object(s) naming it followed";
  }
  app.project_modified = true;
  return true;
}

bool move_group(App& app, const GroupId group, const std::string_view folder)
{
  project::Project& pr = *app.project;
  if (app.tileset >= pr.tilesets.size())
  {
    return false;
  }
  TileSet& ts = pr.tilesets[app.tileset];
  if (group >= ts.groups.size())
  {
    return false;
  }
  const Name was = ts.groups[group].folder;
  file_group(ts, group, folder);
  if (ts.groups[group].folder != was)
  {
    app.project_modified = true;
  }
  return true;
}

bool move_group_folder(App& app, const std::string_view from, const std::string_view into)
{
  project::Project& pr = *app.project;
  if (app.tileset >= pr.tilesets.size())
  {
    return false;
  }
  std::size_t moved = 0;
  if (const Status status = level::move_group_folder(pr.tilesets[app.tileset], from, into, &moved); !status.ok)
  {
    report(app, status);
    return false;
  }
  app.project_modified = app.project_modified or moved > 0;
  return true;
}

namespace
{

/**
 * @brief Adds the palette selection as a group named by App::group_name
 *
 * A group is made out of the palette selection, because that is already how several tiles are
 * picked and already how they are laid out -- the house in the atlas is the house on the map.
 *
 * @return true if a group was added (or the one of that name replaced)
 */
bool add_group_from_selection(App& app, TileSet& ts)
{
  memory::Scope scope{app.memory.frame};
  Grid<TileRef> layout{app.memory.frame};
  if (!palette_layout(app, layout))
  {
    report(app, Status::error("the palette selection is empty"));
    return false;
  }
  // Only this tileset's tiles can be in its own group; the selection is of one tileset anyway
  auto cells = memory::make_vector<TileIndex>(app.memory.frame, layout.extents.count(), kNoTileIndex);
  for (std::size_t i = 0; i < layout.extents.count(); ++i)
  {
    const TileRef tile = layout.values[i];
    cells[i] = (tile.empty() or tile.tileset != app.tileset) ? kNoTileIndex : tile.tile;
  }
  const GroupId id = set_group(ts, app.group_name.view(), layout.extents, cells.data());
  if (id == kNoGroup)
  {
    report(app, Status::error("could not add tile group '%s'", app.group_name.c_str()));
    return false;
  }
  // The footprint already knows which row each tile sits on, which is the one thing about a
  // z-sort baseline that is tedious by hand
  apply_group_baselines(ts, id);
  ts.groups[id].folder = app.group_folder;
  LVL_LOG_INFO() << "Tile group '" << app.group_name.c_str() << "' holds " << layout.extents.width << "x"
                 << layout.extents.height << " cells";
  app.project_modified = true;
  choose_group(app, id);
  return true;
}

/// Whether the New group fields and the palette selection are enough to make a group
bool can_add_group(const App& app) { return selection_size(app) > 0 and !app.group_name.empty(); }

/// Tooltip saying what the New group button still wants
const char* new_group_hint(const App& app)
{
  if (selection_size(app) == 0)
  {
    return "Select the group's tiles in the palette first";
  }
  return app.group_name.empty() ? "Name the group first"
                                : "Adds the selection as a group, or replaces the one of that name";
}

/**
 * @brief The "New group" fields: the name, the folder and the button that takes the selection
 *
 * It is what the Tile groups window puts above its listing and what the Shift+G prompt is, so the
 * two ask for a group in the same words.
 */
void new_group_section(App& app, TileSet& ts)
{
  ImGui::SetNextItemWidth(160.0F);
  input_text("Name##new_group", app.group_name);
  ImGui::SetNextItemWidth(160.0F);
  input_text("Folder##new_group", app.group_folder);
  ImGui::SameLine();
  ImGui::BeginDisabled(!can_add_group(app));
  const bool add = ImGui::Button("From the palette selection");
  ImGui::EndDisabled();
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
  {
    ImGui::SetTooltip("%s", new_group_hint(app));
  }
  if (add)
  {
    add_group_from_selection(app, ts);
  }
}

/// Drag-and-drop payload types of the Tile groups tree (ImGui allows 32 characters)
constexpr const char* kGroupPayload = "LVL_TILE_GROUP";
constexpr const char* kGroupFolderPayload = "LVL_TILE_GROUP_FOLDER";

/// A group row being dragged: which tileset's tree it came from, since the window can switch
struct GroupPayload
{
  std::size_t tileset = 0;
  GroupId group = kNoGroup;
};

/// A folder node being dragged, carried by its whole path
struct GroupFolderPayload
{
  std::size_t tileset = 0;
  Name folder;
};

/**
 * @brief A re-filing asked for while the tree is drawn, applied once it has been
 *
 * The tree walks the groups in folder order and decides where each folder's run ends by comparing
 * folders, so re-filing a group in the middle of the walk would change the runs under it.
 */
struct GroupMove
{
  enum class Kind
  {
    kNone,
    kGroup,
    kFolder,
  };
  Kind kind = Kind::kNone;
  GroupId group = kNoGroup;
  Name from;
  Name into;
};

/**
 * @brief Accepts a group or a folder dropped on the target being built, to be filed under <code>folder</code>
 *
 * Call between a successful <code>BeginDragDropTarget</code> (or its custom form) and
 * <code>EndDragDropTarget</code>. A folder dropped onto itself or one of its own subfolders cannot go
 * there, so that drop is claimed and does nothing: claiming it keeps the tree's background, which
 * files whatever is dropped on it at the top level, from taking it instead.
 */
void accept_group_drop(const App& app, std::string_view folder, GroupMove& move)
{
  if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kGroupPayload))
  {
    GroupPayload dropped;
    std::memcpy(&dropped, payload->Data, sizeof(dropped));
    if (dropped.tileset == app.tileset)
    {
      move = GroupMove{.kind = GroupMove::Kind::kGroup, .group = dropped.group, .into = folder};
    }
    return;
  }
  const ImGuiPayload* held = ImGui::GetDragDropPayload();
  if (held == nullptr or !held->IsDataType(kGroupFolderPayload))
  {
    return;
  }
  GroupFolderPayload dragged;
  std::memcpy(&dragged, held->Data, sizeof(dragged));
  const bool fits = dragged.tileset == app.tileset and !in_folder(folder, dragged.folder.view());
  const ImGuiPayload* payload =
    ImGui::AcceptDragDropPayload(kGroupFolderPayload, fits ? 0 : ImGuiDragDropFlags_AcceptNoDrawDefaultRect);
  if (payload != nullptr and fits)
  {
    move = GroupMove{.kind = GroupMove::Kind::kFolder, .from = dragged.folder, .into = folder};
  }
}

/// The last item as a drop target filing what is dropped on it under <code>folder</code>
void group_drop_target(const App& app, std::string_view folder, GroupMove& move)
{
  if (ImGui::BeginDragDropTarget())
  {
    accept_group_drop(app, folder, move);
    ImGui::EndDragDropTarget();
  }
}

/// A group row's right-click menu: rename it, or file it under another folder or a new one
void group_row_menu(App& app, const TileSet& ts, GroupId id, GroupMove& move)
{
  if (!ImGui::BeginPopupContextItem("##group_menu"))
  {
    return;
  }
  const TileGroup& group = ts.groups[id];
  if (ImGui::MenuItem("Rename..."))
  {
    app.group_renaming = id;
    app.group_rename = group.name;
  }
  ImGui::SetItemTooltip("Every scatter object naming it follows the new name.");
  if (ImGui::BeginMenu("Move to"))
  {
    if (ImGui::IsWindowAppearing())
    {
      app.group_new_folder = group.folder;
    }
    if (ImGui::MenuItem("(top level)", nullptr, group.folder.empty(), !group.folder.empty()))
    {
      move = GroupMove{.kind = GroupMove::Kind::kGroup, .group = id};
    }
    memory::Scope scope{app.memory.frame};
    const auto folders = group_folders(ts, app.memory.frame);
    for (std::size_t i = 0; i < folders.size(); ++i)
    {
      const std::string_view folder = folders[i];
      const bool here = group.folder == folder;
      if (ImGui::MenuItem(
            format<96>("%.*s##%zu", static_cast<int>(folder.size()), folder.data(), i), nullptr, here, !here))
      {
        move = GroupMove{.kind = GroupMove::Kind::kGroup, .group = id, .into = folder};
      }
    }
    ImGui::Separator();
    ImGui::TextDisabled("New folder");
    ImGui::SetNextItemWidth(180.0F);
    const bool entered = ImGui::InputTextWithHint(
      "##new_folder",
      "nature/trees",
      app.group_new_folder.data,
      app.group_new_folder.kMaxLength + 1,
      ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SetItemTooltip("'/'-separated, so \"nature/trees\" is a folder \"trees\" inside \"nature\"");
    const Name target = normalize_folder(app.group_new_folder.view());
    ImGui::SameLine();
    ImGui::BeginDisabled(target.empty());
    const bool clicked = ImGui::Button("Move##new_folder");
    ImGui::EndDisabled();
    if ((entered or clicked) and !target.empty())
    {
      move = GroupMove{.kind = GroupMove::Kind::kGroup, .group = id, .into = target};
      ImGui::CloseCurrentPopup();
    }
    ImGui::EndMenu();
  }
  ImGui::EndPopup();
}

/**
 * @brief The tileset's groups as a folder tree, so a tileset with a hundred of them stays pickable
 *
 * Groups and folders are dragged to re-file them: onto a folder files them inside it, onto a group
 * files them beside it, and onto the empty part of the list files them at the top level. A group's
 * right-click menu renames it or moves it to a folder chosen from a list or typed in.
 */
void groups_tree(App& app, TileSet& ts)
{
  if (ts.groups.empty())
  {
    ImGui::TextDisabled("This tileset has no groups.");
    return;
  }
  GroupMove move;
  {
    memory::Scope tree_scope{app.memory.frame};
    const auto order = group_order(ts, app.memory.frame);
    const auto leaf = [&app, &ts, &move](GroupId id) {
      const TileGroup& group = ts.groups[id];
      ImGui::PushID(static_cast<int>(id));
      if (delete_button("Remove this tile group"))
      {
        request_delete(
          app,
          PendingDelete{
            .kind = DeleteKind::kTileGroup,
            .index = id,
            .owner = app.tileset,
            .what = format<128>("tile group '%s'", group.name.c_str()),
            .detail = "Only the group goes; the tiles it stamped onto the map stay where they are."});
      }
      const bool chosen = app.group.tileset == app.tileset and app.group.group == id;
      if (ImGui::Selectable(
            format<96>("%s  (%d x %d)", group.name.c_str(), group.size.width, group.size.height), chosen))
      {
        choose_group(app, chosen ? kNoGroup : id);
      }
      if (ImGui::BeginDragDropSource())
      {
        const GroupPayload payload{.tileset = app.tileset, .group = id};
        ImGui::SetDragDropPayload(kGroupPayload, &payload, sizeof(payload));
        ImGui::Text("Move '%s'", group.name.c_str());
        ImGui::EndDragDropSource();
      }
      // Dropped on a group, it goes beside it, which is the folder that group is in
      group_drop_target(app, group.folder.view(), move);
      group_row_menu(app, ts, id, move);
      ImGui::PopID();
    };
    const auto folder = [&app, &move](std::string_view path) {
      if (ImGui::BeginDragDropSource())
      {
        GroupFolderPayload payload{.tileset = app.tileset};
        payload.folder = path;
        ImGui::SetDragDropPayload(kGroupFolderPayload, &payload, sizeof(payload));
        ImGui::Text("Move folder '%.*s'", static_cast<int>(path.size()), path.data());
        ImGui::EndDragDropSource();
      }
      group_drop_target(app, path, move);
    };
    group_tree(ts, order.data(), order.size(), 0, leaf, folder);
  }
  // The rest of the list is the top level, as a target behind every row: ImGui hands a drop to the
  // smallest target under the mouse, so a row or a folder still takes what is dropped on it
  ImGuiWindow* list = ImGui::GetCurrentWindow();
  if (ImGui::BeginDragDropTargetCustom(list->InnerRect, ImGui::GetID("##top_level")))
  {
    accept_group_drop(app, std::string_view{}, move);
    ImGui::EndDragDropTarget();
  }
  switch (move.kind)
  {
  case GroupMove::Kind::kGroup:
    move_group(app, move.group, move.into.view());
    break;
  case GroupMove::Kind::kFolder:
    move_group_folder(app, move.from.view(), move.into.view());
    break;
  case GroupMove::Kind::kNone:
    break;
  }
}

/**
 * @brief The "Rename tile group" prompt, which a group row's "Rename..." opens
 *
 * A field and a button rather than a name edited in place: a rename rewrites the scatter objects
 * naming the group, and the names typed on the way to the one meant could be another group's.
 */
void rename_group_popup(App& app, const TileSet& ts)
{
  if (app.group_renaming != kNoGroup and !ImGui::IsPopupOpen("Rename tile group"))
  {
    ImGui::OpenPopup("Rename tile group");
  }
  if (!ImGui::BeginPopupModal("Rename tile group", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
  {
    return;
  }
  bool close = app.group_renaming >= ts.groups.size();
  if (!close)
  {
    const Name& had = ts.groups[app.group_renaming].name;
    ImGui::Text("Rename '%s' to:", had.c_str());
    if (ImGui::IsWindowAppearing())
    {
      ImGui::SetKeyboardFocusHere();
    }
    ImGui::SetNextItemWidth(260.0F);
    const bool entered = ImGui::InputText(
      "##name", app.group_rename.data, app.group_rename.kMaxLength + 1, ImGuiInputTextFlags_EnterReturnsTrue);
    const bool same = app.group_rename == had;
    const bool taken = !app.group_rename.empty() and !same and find_group(ts, app.group_rename.view()) != kNoGroup;
    const bool ready = !app.group_rename.empty() and !same and !taken;
    if (taken)
    {
      ImGui::TextColored(
        ImVec4{1.0F, 0.45F, 0.4F, 1.0F}, "This tileset already has a group called '%s'.", app.group_rename.c_str());
    }
    ImGui::TextDisabled("Every scatter object naming it follows.");
    ImGui::BeginDisabled(!ready);
    if (
      (ImGui::Button("Rename") or (entered and ready)) and
      rename_group(app, app.group_renaming, app.group_rename.view()))
    {
      close = true;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    // Enter on the name it already has is a rename to nothing, which is a cancel
    if (ImGui::Button("Cancel") or ImGui::IsKeyPressed(ImGuiKey_Escape) or (entered and same))
    {
      close = true;
    }
  }
  if (close)
  {
    app.group_renaming = kNoGroup;
    app.group_rename.clear();
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
}

/// The chosen group's name, folder and footprint, drawn as it will be stamped (a hole is a gap)
void chosen_group_section(App& app, TileSet& ts)
{
  const TileGroup* group = chosen_group(app);
  if (group == nullptr or app.group.tileset != app.tileset)
  {
    return;
  }
  ImGui::SeparatorText(group->name.c_str());
  // Renamed through the prompt, as from the row's menu: a rename rewrites the scatter objects naming
  // the group, so it happens once, when asked for, and never onto another group's name
  if (ImGui::Button("Rename..."))
  {
    app.group_renaming = app.group.group;
    app.group_rename = group->name;
  }
  ImGui::SetItemTooltip("Every scatter object naming it follows the new name.");
  if (input_text("Folder##group", ts.groups[app.group.group].folder))
  {
    app.project_modified = true;
  }
  if (ImGui::IsItemHovered())
  {
    ImGui::SetTooltip("Where this group is filed in the list, '/'-separated (\"nature/trees\"). Organisation "
                      "only: a group is found by name, so re-filing it breaks nothing that points at it.\n\n"
                      "Dragging the group onto a folder in the list, or its right-click menu, does the same.");
  }
  // Tidied once typing is done rather than per keystroke, which would eat the '/' before a subfolder
  if (ImGui::IsItemDeactivatedAfterEdit())
  {
    file_group(ts, app.group.group, ts.groups[app.group.group].folder.view());
  }
  const float thumb = 24.0F;
  for (int y = 0; y < group->size.height; ++y)
  {
    for (int x = 0; x < group->size.width; ++x)
    {
      if (x > 0)
      {
        ImGui::SameLine();
      }
      if (const TileIndex tile = group_cell(ts, *group, x, y); tile == kNoTileIndex)
      {
        ImGui::Dummy(ImVec2{thumb, thumb});
      }
      else
      {
        tile_image(app, TileRef{static_cast<TileSetId>(app.tileset), tile}, thumb);
      }
    }
  }
}

/**
 * @brief The tileset's named multi-tile stamps: how one is made, then the ones it has
 *
 * Making one comes first, since that is what the palette beside it is for; the listing is a
 * scrolling section of its own, so a tileset with many groups does not push the chosen group's
 * preview off the bottom of the window.
 */
void groups_section(App& app, TileSet& ts)
{
  if (app.group.active() and app.group.tileset != app.tileset)
  {
    const project::Project& pr = *app.project;
    ImGui::TextColored(
      ImVec4{0.85F, 0.8F, 0.45F, 1.0F},
      "A group of '%s' is being stamped.",
      app.group.tileset < pr.tilesets.size() ? pr.tilesets[app.group.tileset].name.c_str() : "?");
    ImGui::SameLine();
    if (ImGui::SmallButton("Stop"))
    {
      app.group.clear();
    }
  }
  info_header(
    "New group",
    "A tile group is several tiles stamped onto the map as one thing -- a house, a tree, a rock. Pick its tiles "
    "in the palette, name it, then add it; an empty cell in the selection is a hole the stamp leaves alone.\n\n"
    "Shift+G in the Tilesets panel does the same without leaving it.\n\n"
    "In the list below, drag a group or a whole folder onto a folder to file it there, onto a group to file it "
    "beside that one, or onto the empty part of the list to bring it to the top level. Right-click a group to "
    "rename it or move it to a folder, new or existing.");
  new_group_section(app, ts);
  ImGui::SeparatorText(format<64>("%zu group%s", ts.groups.size(), ts.groups.size() == 1 ? "" : "s"));
  // Scrolls, and can be dragged taller or shorter: the tree is the part that grows without bound
  ImGui::BeginChild(
    "groups", ImVec2{0, 10 * ImGui::GetTextLineHeightWithSpacing()}, ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeY);
  groups_tree(app, ts);
  ImGui::EndChild();
  // At the window's level, since a modal cannot open inside the row's menu that asked for it
  rename_group_popup(app, ts);
  chosen_group_section(app, ts);
}

/**
 * @brief The New group controls as a modal, which Shift+G in the Tilesets panel raises
 *
 * The listing is deliberately left out: the point of the prompt is to name what is selected in the
 * palette right now without going to the Tile groups window for it, and the palette is in the
 * window underneath.
 */
void new_group_popup(App& app, TileSet& ts)
{
  if (!app.new_group_prompt)
  {
    return;
  }
  ImGui::OpenPopup("New tile group");
  if (!ImGui::BeginPopupModal("New tile group", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
  {
    return;
  }
  ImGui::TextDisabled("The palette selection, stamped as one thing.");
  if (selection_size(app) == 0)
  {
    ImGui::TextColored(ImVec4{1.0F, 0.6F, 0.3F, 1.0F}, "Nothing is selected in the palette.");
  }
  else
  {
    selection_preview(app, 24.0F, 4);
  }
  ImGui::SetNextItemWidth(200.0F);
  input_text("Name", app.group_name);
  ImGui::SetNextItemWidth(200.0F);
  input_text("Folder", app.group_folder);
  if (ImGui::IsItemHovered())
  {
    ImGui::SetTooltip("Where the group is filed in the list, '/'-separated (\"nature/trees\")");
  }
  const bool ready = can_add_group(app);
  ImGui::BeginDisabled(!ready);
  // Enter adds it, as it takes the other prompts' first button
  const bool add = ImGui::Button("Add group") or (ready and ImGui::IsKeyPressed(ImGuiKey_Enter));
  ImGui::EndDisabled();
  if (!ready and ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
  {
    ImGui::SetTooltip("%s", new_group_hint(app));
  }
  ImGui::SameLine();
  const bool cancel = ImGui::Button("Cancel") or ImGui::IsKeyPressed(ImGuiKey_Escape);
  if (cancel or (add and add_group_from_selection(app, ts)))
  {
    app.new_group_prompt = false;
  }
  if (!app.new_group_prompt)
  {
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
}

}  // namespace

void tile_groups_panel(App& app)
{
  if (!ImGui::Begin("Tile groups", &app.panels.tile_groups))
  {
    ImGui::End();
    return;
  }
  if (skip_while_busy(app))
  {
    return;
  }
  project::Project& pr = *app.project;
  if (pr.tilesets.empty())
  {
    ImGui::TextDisabled("No tilesets. A group is made of one tileset's tiles, so there is nothing to group yet.");
    ImGui::End();
    return;
  }
  // The groups shown are the chosen tileset's, as they were when this was part of the Tilesets
  // panel; the combo is repeated here so the window stands on its own when it is docked elsewhere
  app.tileset = std::min(app.tileset, pr.tilesets.size() - 1);
  if (ImGui::BeginCombo("Tileset##groups", pr.tilesets[app.tileset].name.c_str()))
  {
    for (std::size_t i = 0; i < pr.tilesets.size(); ++i)
    {
      if (ImGui::Selectable(format<96>("%s##%zu", pr.tilesets[i].name.c_str(), i), i == app.tileset))
      {
        app.tileset = i;
      }
    }
    ImGui::EndCombo();
  }
  ImGui::Separator();
  groups_section(app, pr.tilesets[app.tileset]);
  ImGui::End();
}

// -------------------------------------------------------------------------------------------------
// Palette overlays: a tile's collision, semantic type and material drawn over the atlas
// -------------------------------------------------------------------------------------------------

namespace
{

ImU32 overlay_color(Color c, float opacity) { return IM_COL32(c.r, c.g, c.b, static_cast<int>(255.0F * opacity)); }

/// A stripe the overlay has nothing to show: dimmed and struck through, so the gaps are the obvious part
void unassigned_stripe(ImDrawList* draw, ImVec2 a, ImVec2 b, float opacity)
{
  const auto alpha = static_cast<int>(210.0F * opacity);
  draw->AddRectFilled(a, b, IM_COL32(14, 14, 18, alpha));
  draw->AddLine(ImVec2{a.x + 1, b.y - 1}, ImVec2{b.x - 1, a.y + 1}, IM_COL32(255, 70, 160, alpha), 1.5F);
}

/// The mask's solid quadrants, in the quadrants' own places, plus a ring when it carries any flag
void collision_stripe(ImDrawList* draw, ImVec2 a, ImVec2 b, std::uint8_t mask, float opacity)
{
  if (mask == collision::kNone)
  {
    unassigned_stripe(draw, a, b, opacity);
    return;
  }
  const auto alpha = static_cast<int>(220.0F * opacity);
  const ImU32 solid = IM_COL32(235, 60, 50, alpha);
  const ImVec2 m{(a.x + b.x) * 0.5F, (a.y + b.y) * 0.5F};
  if ((mask & collision::kNorthWest) != 0)
  {
    draw->AddRectFilled(a, m, solid);
  }
  if ((mask & collision::kNorthEast) != 0)
  {
    draw->AddRectFilled(ImVec2{m.x, a.y}, ImVec2{b.x, m.y}, solid);
  }
  if ((mask & collision::kSouthWest) != 0)
  {
    draw->AddRectFilled(ImVec2{a.x, m.y}, ImVec2{m.x, b.y}, solid);
  }
  if ((mask & collision::kSouthEast) != 0)
  {
    draw->AddRectFilled(m, b, solid);
  }
  // The flags are not about any one quadrant, so they are the stripe's edge rather than a quadrant
  if ((mask & (collision::kPlatform | collision::kTrigger | collision::kSightBlocker)) != 0)
  {
    draw->AddRect(a, b, IM_COL32(90, 220, 245, alpha), 0, 0, 2.0F);
  }
}

/// The catalog entry's own color, or the unassigned mark when the tile names none
template <typename CatalogT>
void catalog_stripe(ImDrawList* draw, ImVec2 a, ImVec2 b, const CatalogT& catalog, std::uint16_t id, float opacity)
{
  // A retired entry reads as "none" everywhere (render::colorize draws it transparent), so it is a
  // gap here too rather than a color the user cannot pick any more
  if (id == 0 or id >= catalog.size() or catalog[id].retired)
  {
    unassigned_stripe(draw, a, b, opacity);
    return;
  }
  draw->AddRectFilled(a, b, overlay_color(catalog[id].color, opacity));
}

/// The enabled overlays, as equal stripes down the tile in the order PaletteOverlay declares them
void tile_overlay(const App& app, const TileSet& ts, TileIndex tile, ImDrawList* draw, ImVec2 a, ImVec2 b)
{
  const PaletteOverlay& o = app.palette_overlay;
  const int stripes = o.count();
  if (stripes == 0 or tile >= ts.tiles.size())
  {
    return;
  }
  const TileInfo& info = ts.tiles[tile];
  const project::Project& pr = *app.project;
  const float height = (b.y - a.y) / static_cast<float>(stripes);
  int row = 0;
  const auto top = [&] { return ImVec2{a.x, a.y + height * static_cast<float>(row)}; };
  const auto bottom = [&] { return ImVec2{b.x, a.y + height * static_cast<float>(row + 1)}; };
  if (o.collision)
  {
    collision_stripe(draw, top(), bottom(), info.collision, o.opacity);
    ++row;
  }
  if (o.semantic)
  {
    catalog_stripe(draw, top(), bottom(), pr.semantics, info.semantic, o.opacity);
    ++row;
  }
  if (o.material)
  {
    catalog_stripe(draw, top(), bottom(), pr.materials, info.material, o.opacity);
    ++row;
  }
}

/// What the tile's stripes mean, named: the tooltip the palette shows while an overlay is on
void overlay_tooltip(const App& app, const TileSet& ts, TileIndex tile)
{
  const PaletteOverlay& o = app.palette_overlay;
  const TileInfo& info = ts.tiles[tile];
  const project::Project& pr = *app.project;
  const auto named = [](const auto& catalog, std::uint16_t id) -> const char* {
    return (id == 0 or id >= catalog.size() or catalog[id].retired) ? nullptr : catalog[id].name.c_str();
  };
  if (o.collision)
  {
    if (info.collision == collision::kNone)
    {
      ImGui::TextColored(ImVec4{1.0F, 0.45F, 0.7F, 1.0F}, "collision: none");
    }
    else
    {
      ImGui::Text("collision: 0x%02x", static_cast<unsigned>(info.collision));
    }
  }
  if (o.semantic)
  {
    if (const char* name = named(pr.semantics, info.semantic); name == nullptr)
    {
      ImGui::TextColored(ImVec4{1.0F, 0.45F, 0.7F, 1.0F}, "semantic type: none");
    }
    else
    {
      ImGui::Text("semantic type: %s", name);
    }
  }
  if (o.material)
  {
    if (const char* name = named(pr.materials, info.material); name == nullptr)
    {
      ImGui::TextColored(ImVec4{1.0F, 0.45F, 0.7F, 1.0F}, "material: none");
    }
    else
    {
      ImGui::Text("material: %s", name);
    }
  }
}

/// Whether the palette draws a box around each of the tileset's tile groups (Palette header)
bool g_group_boxes = true;

/**
 * @brief Draws each tile group's tiles as one box in the group's own color, labelled with its name
 *
 * Which tiles a group is made of is otherwise only visible by picking the group in the Tile groups
 * window, so a tileset of houses and trees reads as one undifferentiated sheet.
 *
 * A group's tiles are tile *indices* and need not be a block of the palette -- its footprint is
 * laid out in its own coordinates, and re-slicing or hand-editing can scatter them -- so the box is
 * drawn side by side rather than as a bounding rectangle, which would enclose tiles of other
 * groups: a side is drawn wherever the palette cell next to it is not part of the same group. Tiles
 * that do sit together therefore come out as one box, and ones that do not are boxed where they
 * are instead of being joined by a rectangle that lies about which tiles belong.
 */
void group_boxes(
  const TileSet& ts,
  const Texture& tex,
  level::Extents grid,
  ImVec2 origin,
  float zoom,
  ImDrawList* draw)
{
  const int cols = std::max(1, grid.width);
  for (const TileGroup& group : ts.groups)
  {
    const TileIndex* cells = group_cells_of(ts, group);
    const std::size_t count = group.size.count();
    const ImU32 color = name_color(group.name.view());
    const auto member = [&](int tile) {
      if (tile < 0)
      {
        return false;
      }
      for (std::size_t i = 0; i < count; ++i)
      {
        if (cells[i] != kNoTileIndex and static_cast<int>(cells[i]) == tile)
        {
          return true;
        }
      }
      return false;
    };
    // The name goes on the group's first tile in the palette, which is where the eye starts
    int label = -1;
    for (std::size_t i = 0; i < count; ++i)
    {
      const TileIndex t = cells[i];
      // A hole in the footprint is not one of the group's tiles, so it is not boxed either
      if (t == kNoTileIndex or static_cast<std::size_t>(t) >= ts.tiles.size())
      {
        continue;
      }
      label = (label < 0) ? static_cast<int>(t) : std::min(label, static_cast<int>(t));
      const TileRect r = tile_rect(ts.slice, tex.width, tex.height, t);
      const ImVec2 a{origin.x + r.x * zoom, origin.y + r.y * zoom};
      const ImVec2 b{a.x + r.width * zoom, a.y + r.height * zoom};
      const int index = static_cast<int>(t);
      const int column = index % cols;
      if (!member((column == 0) ? -1 : index - 1))
      {
        draw->AddLine(ImVec2{a.x, a.y}, ImVec2{a.x, b.y}, color, 2.0F);
      }
      if (!member((column + 1 >= cols) ? -1 : index + 1))
      {
        draw->AddLine(ImVec2{b.x, a.y}, ImVec2{b.x, b.y}, color, 2.0F);
      }
      if (!member(index - cols))
      {
        draw->AddLine(ImVec2{a.x, a.y}, ImVec2{b.x, a.y}, color, 2.0F);
      }
      if (!member(index + cols))
      {
        draw->AddLine(ImVec2{a.x, b.y}, ImVec2{b.x, b.y}, color, 2.0F);
      }
    }
    if (label < 0)
    {
      continue;
    }
    const TileRect r = tile_rect(ts.slice, tex.width, tex.height, static_cast<TileIndex>(label));
    const ImVec2 at{origin.x + r.x * zoom + 2.0F, origin.y + r.y * zoom + 2.0F};
    const ImVec2 size = ImGui::CalcTextSize(group.name.c_str());
    // Backed, since the atlas underneath it is any color at all
    draw->AddRectFilled(
      ImVec2{at.x - 2.0F, at.y - 1.0F}, ImVec2{at.x + size.x + 2.0F, at.y + size.y + 1.0F}, IM_COL32(0, 0, 0, 170));
    draw->AddText(at, color, group.name.c_str());
  }
}

/// The overlay toggles and their opacity, above the palette
void overlay_controls(App& app)
{
  PaletteOverlay& o = app.palette_overlay;
  ImGui::TextUnformatted("Overlay");
  ImGui::SameLine();
  ImGui::Checkbox("Collision##overlay", &o.collision);
  ImGui::SameLine();
  ImGui::Checkbox("Semantic##overlay", &o.semantic);
  ImGui::SameLine();
  ImGui::Checkbox("Material##overlay", &o.material);
  ImGui::SameLine();
  ImGui::BeginDisabled(!o.any());
  ImGui::SetNextItemWidth(110.0F);
  ImGui::SliderFloat("Opacity##overlay", &o.opacity, 0.1F, 1.0F, "%.2f");
  ImGui::EndDisabled();
  ImGui::SameLine();
  ImGui::Checkbox("Groups##overlay", &g_group_boxes);
  if (ImGui::IsItemHovered())
  {
    ImGui::SetTooltip("Boxes the tiles of each of this tileset's tile groups, in a color of its own, with its name");
  }
  ImGui::SameLine();
  info_button(
    "overlay",
    "Draws tile metadata over the atlas: a stripe per overlay, top to bottom; struck through in pink where the "
    "tile has none. Hover a tile to name each stripe's entry.");
}

}  // namespace

void tilesets_panel(App& app)
{
  if (!ImGui::Begin("Tilesets", &app.panels.tilesets))
  {
    ImGui::End();
    return;
  }
  if (skip_while_busy(app))
  {
    return;
  }
  project::Project& pr = *app.project;
  Level& lv = *app.level;
  if (ImGui::Button("New tileset") and pr.tilesets.size() < kMaxTileSets)
  {
    app.tileset = project::add_tileset(pr, format<64>("tileset_%zu", pr.tilesets.size()));
    shared_data_modified(app);
  }
  ImGui::SameLine();
  if (ImGui::Button("Import..."))
  {
    open_file_dialog(app, FileAction::kLoadTileSet);
  }
  ImGui::SameLine();
  ImGui::BeginDisabled(app.tileset >= pr.tilesets.size());
  if (ImGui::Button("Export..."))
  {
    open_file_dialog(app, FileAction::kSaveTileSet);
  }
  ImGui::SameLine();
  if (ImGui::Button("Remove"))
  {
    // Refused while the project has several levels: only the open one can be renumbered
    if (const Status s = project::remove_tileset(pr, lv, static_cast<TileSetId>(app.tileset)); !s.ok)
    {
      report(app, s);
    }
    else
    {
      app.tileset = 0;
      app.selection.clear();
      // The tilesets after it were renumbered, so the index the chosen group holds means nothing now
      app.group = GroupSelection{};
      app.undo.clear();
      shared_data_modified(app);
      reload_atlases(app);
    }
  }
  ImGui::EndDisabled();
  if (pr.tilesets.empty())
  {
    ImGui::TextDisabled("No tilesets yet.");
    ImGui::SetItemTooltip("Create one and choose an atlas image, or File > New demo level");
    ImGui::End();
    return;
  }
  app.tileset = std::min(app.tileset, pr.tilesets.size() - 1);
  if (ImGui::BeginCombo("Tileset", pr.tilesets[app.tileset].name.c_str()))
  {
    for (std::size_t i = 0; i < pr.tilesets.size(); ++i)
    {
      if (ImGui::Selectable(format<96>("%s##%zu", pr.tilesets[i].name.c_str(), i), i == app.tileset))
      {
        app.tileset = i;
      }
    }
    ImGui::EndCombo();
  }
  TileSet& ts = pr.tilesets[app.tileset];
  const Texture& tex = app.assets.textures[app.tileset];

  if (ImGui::CollapsingHeader("Slicer", ImGuiTreeNodeFlags_DefaultOpen))
  {
    input_text("Name", ts.name);
    input_text("Atlas", ts.image);
    ImGui::SameLine();
    if (ImGui::SmallButton("..."))
    {
      open_file_dialog(app, FileAction::kAtlasImage);
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Reload"))
    {
      reload_atlases(app);
    }
    if (!app.assets.status[app.tileset].ok)
    {
      ImGui::TextColored(ImVec4{1, 0.5F, 0.4F, 1}, "%s", app.assets.status[app.tileset].message.c_str());
    }
    bool resliced = false;
    resliced |= ImGui::InputInt2("Tile size", &ts.slice.tile_width);
    resliced |= ImGui::InputInt2("Margin", &ts.slice.margin_x);
    resliced |= ImGui::InputInt2("Spacing", &ts.slice.spacing_x);
    resliced |= ImGui::InputInt2("Columns/rows (0 = fit)", &ts.slice.columns);
    ts.slice.tile_width = std::max(1, ts.slice.tile_width);
    ts.slice.tile_height = std::max(1, ts.slice.tile_height);
    ts.slice.margin_x = std::max(0, ts.slice.margin_x);
    ts.slice.margin_y = std::max(0, ts.slice.margin_y);
    ts.slice.spacing_x = std::max(0, ts.slice.spacing_x);
    ts.slice.spacing_y = std::max(0, ts.slice.spacing_y);
    ts.slice.columns = std::max(0, ts.slice.columns);
    ts.slice.rows = std::max(0, ts.slice.rows);
    if (resliced)
    {
      reslice(ts);
      app.selection.clear();
      if (app.tileset < kMaxTileSets and !app.assets.images[app.tileset].empty())
      {
        render::average_tile_colors(ts, app.assets.images[app.tileset], app.assets.tile_colors[app.tileset]);
      }
      invalidate_view(app);
      shared_data_modified(app);
    }
    const Extents grid = slice_grid(ts.slice, ts.image_width, ts.image_height);
    ImGui::TextDisabled(
      "%dx%d px atlas -> %d x %d = %zu tiles",
      ts.image_width,
      ts.image_height,
      grid.width,
      grid.height,
      ts.tiles.size());
  }

  // The groups are a window of their own: the tree, the chosen group's preview and the "new group"
  // fields together grow taller than the palette can spare, and the palette is what they are used
  // beside (a group is made out of the palette selection).
  if (ImGui::Button("Tile groups..."))
  {
    app.panels.tile_groups = true;
    ImGui::SetWindowFocus("Tile groups");
  }
  if (ImGui::IsItemHovered())
  {
    ImGui::SetTooltip("Opens the Tile groups window: this tileset's named multi-tile stamps");
  }
  ImGui::SameLine();
  // The split tool works on the palette selection too, and is reached from beside the palette for
  // the same reason the groups are
  if (ImGui::Button("Split tiles..."))
  {
    app.split.open = true;
    app.sprite_split.chosen = false;
    set_split_mode(app, SplitMode::kGround);
    if (app.selection.count > 0)
    {
      if (const Status s = take_split_selection(app); !s.ok)
      {
        report(app, s);
      }
    }
    ImGui::SetWindowFocus("Split ground");
  }
  if (ImGui::IsItemHovered())
  {
    ImGui::SetTooltip("Opens the Split ground window, taking the palette selection: cut the flat\n"
                      "ground out of these tiles so a game can draw it under its characters");
  }
  ImGui::SameLine();
  if (ImGui::Button("Snow masks..."))
  {
    open_accumulation_masks(app);
  }
  ImGui::SetItemTooltip("Opens the Split tiles window to paint where the tiles selected here keep\n"
                        "snow off: down the face of a cliff, say, and not on its ledge");
  ImGui::SameLine();
  ImGui::TextDisabled("%zu group%s (shift+G: new)", ts.groups.size(), ts.groups.size() == 1 ? "" : "s");

  if (ImGui::CollapsingHeader("Animation"))
  {
    const auto selected = selected_tiles(app, app.memory.frame);
    // Taken from the palette selection, like a tile group, and for the same reason: the palette
    // is already how several tiles are picked, and the frames of a cycle are drawn side by side
    // in an atlas as often as not. The ORDER is the selection's own -- tile index order -- which
    // is the order the frames sit in the atlas; re-cutting a cycle is how you change it.
    ImGui::BeginDisabled(app.selection.tileset != app.tileset or selected.size() < 2);
    if (ImGui::Button("Cycle from the palette selection"))
    {
      set_animation(ts, selected.data(), selected.size());
      app.project_modified = true;
    }
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Select two or more tiles of this tileset in the palette. The first is\n"
                          "frame 0 -- the tile a level's cells hold, and what is drawn where\n"
                          "nothing animates.");
    ImGui::SameLine();
    deselect_all_button(app, "animation");
    ImGui::SameLine();
    info_button(
      "animation",
      "A cycle of tiles drawn one after another on a layer that animates: waves, flowers in wind, a torch. The "
      "frames belong to the tileset; the rate belongs to the layer (Layers > Animate).\n\n"
      "Alt+click a tile in the palette to take the whole cycle it belongs to into the selection.");

    if (ts.animations.empty())
    {
      ImGui::TextDisabled("None yet.");
    }
    for (std::size_t i = 0; i < ts.animations.size(); ++i)
    {
      const TileAnimation& a = ts.animations[i];
      ImGui::PushID("animations");
      ImGui::PushID(static_cast<int>(i));
      if (delete_button("Delete cycle"))
      {
        remove_animation(ts, a.tile);
        app.project_modified = true;
        ImGui::PopID();
        ImGui::PopID();
        break;
      }
      ImGui::PopID();
      ImGui::PopID();
      // Drawn rather than listed by index: which tiles a cycle runs through is the thing worth
      // seeing, and a row of numbers says nothing about whether the frames belong together.
      // Clicking one picks it, which is what the arrows underneath then move -- the order a
      // cycle runs in is not the order its frames sit in the atlas, and the palette can only
      // offer the second.
      for (std::size_t f = 0; f < a.count; ++f)
      {
        ImGui::SameLine();
        ImGui::PushID(static_cast<int>(f));
        const bool picked = (app.animation_cycle == i and app.animation_frame == f);
        if (picked)
        {
          ImGui::PushStyleColor(ImGuiCol_Button, ImVec4{0.95F, 0.80F, 0.25F, 0.75F});
        }
        ImTextureID texture{};
        ImVec2 uv0;
        ImVec2 uv1;
        const bool drawable =
          tile_uv(app, TileRef{static_cast<TileSetId>(app.tileset), a.frames[f]}, texture, uv0, uv1);
        const bool clicked = drawable ? ImGui::ImageButton("##frame", texture, ImVec2{24.0F, 24.0F}, uv0, uv1)
                                      : ImGui::Button("##frame", ImVec2{30.0F, 30.0F});
        if (clicked)
        {
          app.animation_cycle = i;
          app.animation_frame = f;
        }
        if (picked)
        {
          ImGui::PopStyleColor();
        }
        ImGui::SetItemTooltip(
          "frame %zu: tile %u%s",
          f,
          static_cast<unsigned>(a.frames[f]),
          f == 0 ? "\n(frame 0 -- what the cells hold, and what finds the cycle)" : "");
        ImGui::PopID();
      }
      ImGui::SameLine();
      ImGui::TextDisabled("tile %u", static_cast<unsigned>(a.tile));

      if (app.animation_cycle == i and app.animation_frame < a.count)
      {
        ImGui::PushID("frameops");
        ImGui::PushID(static_cast<int>(i));
        const std::size_t f = app.animation_frame;
        ImGui::BeginDisabled(f == 0);
        if (ImGui::SmallButton("<"))
        {
          if (move_animation_frame(ts, i, f, f - 1))
          {
            app.animation_frame = f - 1;
            app.project_modified = true;
          }
          else
          {
            report(app, Status::error("another cycle is already found by that tile"));
          }
        }
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("Move it one earlier. Into first place re-keys the cycle: frame 0 is\n"
                              "what the cells hold, so the tiles painted with the old one stop\n"
                              "animating and the ones painted with this start.");
        ImGui::SameLine();
        ImGui::BeginDisabled(f + 1 >= a.count);
        if (ImGui::SmallButton(">"))
        {
          if (move_animation_frame(ts, i, f, f + 1))
          {
            app.animation_frame = f + 1;
            app.project_modified = true;
          }
          else
          {
            report(app, Status::error("another cycle is already found by that tile"));
          }
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        // A frame twice is how a ping-pong is said (1 2 3 2), and nothing else can say it
        if (ImGui::SmallButton("Duplicate"))
        {
          if (insert_animation_frame(ts, i, f + 1, a.frames[f]))
          {
            app.animation_frame = f + 1;
            app.project_modified = true;
          }
          else
          {
            report(app, Status::error("a cycle holds at most %zu frames", kMaxAnimationFrames));
          }
        }
        ImGui::SetItemTooltip("Repeat this frame after itself -- a cycle that goes 1 2 3 2 rather\n"
                              "than straight back to the start is said by listing 2 twice.");
        ImGui::SameLine();
        if (ImGui::SmallButton("Remove"))
        {
          erase_animation_frame(ts, i, f);
          app.animation_frame = 0;
          app.project_modified = true;
          ImGui::PopID();
          ImGui::PopID();
          break;
        }
        ImGui::SetItemTooltip("Take this frame out. Down to one frame removes the cycle, since a\n"
                              "cycle of one is a still.");
        ImGui::PopID();
        ImGui::PopID();
      }
    }
  }
  // Shift+G asks for a group out of the palette selection without leaving this panel, which is
  // where the selection is made. It belongs to the panel rather than to the global shortcuts
  // because it is the palette underneath that it acts on.
  if (
    ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) and !ImGui::GetIO().WantTextInput and
    ImGui::GetIO().KeyShift and !ImGui::GetIO().KeyCtrl and ImGui::IsKeyPressed(ImGuiKey_G))
  {
    app.new_group_prompt = true;
  }
  new_group_popup(app, ts);

  if (ImGui::CollapsingHeader("Palette", ImGuiTreeNodeFlags_DefaultOpen))
  {
    static float zoom = 2.0F;
    ImGui::SetNextItemWidth(120.0F);
    ImGui::SliderFloat("Zoom##palette", &zoom, 0.5F, 6.0F, "%.1fx");
    ImGui::SameLine();
    info_button(
      "palette",
      "Click picks a tile and dragging picks a rectangle of them to paint with. Ctrl+click toggles tiles and "
      "shift+click extends from the last one clicked; several selected tiles are painted together as laid out "
      "here, and are what Tile metadata > Batch edit and the rules windows apply to.\n\n"
      "Alt+click takes the animation cycle a tile belongs to.");
    overlay_controls(app);
    if (selection_size(app) > 0)
    {
      ImGui::Text("%zu tiles selected", selection_size(app));
      ImGui::SameLine();
      deselect_all_button(app, "palette");
    }
    if (!tex.valid())
    {
      ImGui::TextDisabled("No atlas loaded");
    }
    else
    {
      // The atlas, with the slicing grid and the selection drawn over it
      ImGui::BeginChild("atlas", ImVec2{0, 0}, ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
      const ImVec2 origin = ImGui::GetCursorScreenPos();
      const ImVec2 size{tex.width * zoom, tex.height * zoom};
      ImGui::Image(texture_id(tex), size);
      ImDrawList* draw = ImGui::GetWindowDrawList();
      const Extents grid = slice_grid(ts.slice, tex.width, tex.height);
      static int drag_start = -1;
      // Alt as it was when the button went DOWN. Reading it at release means letting go of Alt
      // first -- which is natural, since the modifier is held for the press -- silently does a
      // plain click instead, and nothing says why
      static bool drag_alt = false;
      const auto tile_at = [&](ImVec2 p) -> int {
        for (int i = 0; i < static_cast<int>(grid.count()); ++i)
        {
          const TileRect r = tile_rect(ts.slice, tex.width, tex.height, static_cast<TileIndex>(i));
          if (
            p.x >= origin.x + r.x * zoom and p.y >= origin.y + r.y * zoom and
            p.x < origin.x + (r.x + r.width) * zoom and p.y < origin.y + (r.y + r.height) * zoom)
          {
            return i;
          }
        }
        return -1;
      };
      for (int i = 0; i < static_cast<int>(grid.count()); ++i)
      {
        const TileRect r = tile_rect(ts.slice, tex.width, tex.height, static_cast<TileIndex>(i));
        const ImVec2 a{origin.x + r.x * zoom, origin.y + r.y * zoom};
        const ImVec2 b{a.x + r.width * zoom, a.y + r.height * zoom};
        const bool hidden = static_cast<std::size_t>(i) < ts.tiles.size() and ts.tiles[i].hidden;
        // Under the grid and the selection, so turning an overlay on never hides what is selected
        tile_overlay(app, ts, static_cast<TileIndex>(i), draw, a, b);
        if (app.selection.has(app.tileset, static_cast<TileIndex>(i)))
        {
          draw->AddRectFilled(a, b, IM_COL32(255, 230, 60, 50));
          draw->AddRect(a, b, IM_COL32(255, 230, 60, 200));
        }
        else
        {
          draw->AddRect(a, b, hidden ? IM_COL32(255, 80, 80, 60) : IM_COL32(255, 255, 255, 40));
        }
      }
      // Over the slicing grid, since a group's box is what says these tiles are one thing, and it
      // has to be readable against it
      if (g_group_boxes)
      {
        group_boxes(ts, tex, grid, origin, zoom, draw);
      }
      if (ImGui::IsItemHovered())
      {
        const int hover = tile_at(ImGui::GetIO().MousePos);
        if (hover >= 0)
        {
          const TileInfo& info = ts.tiles[hover];
          if (app.palette_overlay.any())
          {
            // The stripes are colors; the tooltip is what says which entry each one is
            ImGui::BeginTooltip();
            ImGui::Text("#%d %s", hover, info.name.c_str());
            overlay_tooltip(app, ts, static_cast<TileIndex>(hover));
            ImGui::EndTooltip();
          }
          else
          {
            ImGui::SetTooltip("#%d %s", hover, info.name.c_str());
          }
          // Claimed while Alt is held over the palette, as the viewport's layer peek claims it:
          // a lone Alt press and release is otherwise ImGui's "move keyboard focus to the menu
          // bar", which would steal focus every time a cycle was taken
          if (ImGui::GetIO().KeyAlt)
          {
            ImGui::SetKeyOwner(ImGuiMod_Alt, ImGui::GetID("##palette_cycle"));
          }
          if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
          {
            drag_start = hover;
            drag_alt = ImGui::GetIO().KeyAlt;
          }
        }
        if (drag_start >= 0 and ImGui::IsMouseReleased(ImGuiMouseButton_Left) and hover >= 0)
        {
          // Ctrl and shift build up a selection (ctrl toggles, shift extends from the anchor); a
          // plain click or drag replaces it, and is also what the paint stamp follows
          const ImGuiIO& io = ImGui::GetIO();
          // Alt takes the whole animation cycle the clicked tile belongs to. A cycle's frames
          // need not sit together in the atlas, so selecting them by dragging is a matter of
          // remembering where they all were -- and the selection is what "Cycle from the palette
          // selection" re-cuts from, so this is how one is edited rather than rebuilt.
          // A cycle is keyed by frame 0, and the frame you point at is as likely to be a later
          // one, so this asks which cycle the tile is a frame OF rather than which is keyed by it
          const TileAnimation* alt_cycle =
            drag_alt ? find_animation_with_frame(ts, static_cast<TileIndex>(hover)) : nullptr;
          if (drag_alt)
          {
            if (alt_cycle != nullptr)
            {
              app.group.clear();
              app.selection.retarget(app.tileset);
              app.selection.clear();
              for (std::size_t f = 0; f < alt_cycle->count; ++f)
              {
                app.selection.set(alt_cycle->frames[f], true);
              }
              // The anchor and the chosen tile stay on frame 0, which is what the cells hold and
              // what the cycle is found by, so re-cutting the selection keeps the same cycle
              app.selection.anchor = alt_cycle->tile;
              app.tile = alt_cycle->tile;
            }
            else
            {
              // Said rather than silently doing a plain click: Alt is a deliberate ask, and a
              // tile with no cycle is most of them
              ImGui::SetTooltip("Tile %d is in no animation cycle", hover);
            }
            drag_start = -1;
            drag_alt = false;
          }
          else
          {
            const bool multi = io.KeyCtrl or io.KeyShift;
            const int cols = std::max(1, grid.width);
            const int from = (io.KeyShift and app.selection.tileset == app.tileset) ? app.selection.anchor : drag_start;
            const int x0 = std::min(from % cols, hover % cols);
            const int y0 = std::min(from / cols, hover / cols);
            const int x1 = std::max(from % cols, hover % cols);
            const int y1 = std::max(from / cols, hover / cols);
            // Picking in the palette is the other kind of stamp, so the chosen group steps aside
            app.group.clear();
            app.selection.retarget(app.tileset);
            if (!multi)
            {
              app.selection.clear();
            }
            for (int y = y0; y <= y1; ++y)
            {
              for (int x = x0; x <= x1; ++x)
              {
                const auto tile = static_cast<TileIndex>(y * cols + x);
                if (tile < ts.tiles.size())
                {
                  app.selection.set(tile, io.KeyCtrl ? !app.selection.has(tile) : true);
                }
              }
            }
            app.selection.anchor = static_cast<TileIndex>(hover);
            app.tile = multi ? static_cast<TileIndex>(hover) : static_cast<TileIndex>(y0 * cols + x0);
            if (!multi)
            {
              app.paint.tile = TileRef{static_cast<TileSetId>(app.tileset), app.tile};
              app.paint.stamp_width = x1 - x0 + 1;
              app.paint.stamp_height = y1 - y0 + 1;
              if (app.tool != Tool::kPaint and app.tool != Tool::kFill and app.tool != Tool::kRect)
              {
                app.tool = Tool::kPaint;
              }
            }
            // It is under the mouse, so moving the palette would only move it away from there
            app.palette_shown = TileRef{static_cast<TileSetId>(app.tileset), app.tile};
            drag_start = -1;
            drag_alt = false;
          }
        }
      }
      if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
      {
        drag_start = -1;
      }
      // Selection
      if (app.paint.tile.tileset == app.tileset and grid.width > 0)
      {
        const TileRect r0 = tile_rect(ts.slice, tex.width, tex.height, app.paint.tile.tile);
        const ImVec2 a{origin.x + r0.x * zoom, origin.y + r0.y * zoom};
        const ImVec2 b{
          a.x + (app.paint.stamp_width * (ts.slice.tile_width + ts.slice.spacing_x) - ts.slice.spacing_x) * zoom,
          a.y + (app.paint.stamp_height * (ts.slice.tile_height + ts.slice.spacing_y) - ts.slice.spacing_y) * zoom};
        draw->AddRect(a, b, IM_COL32(255, 230, 60, 255), 0, 0, 2.0F);
      }
      const TileRef chosen{static_cast<TileSetId>(app.tileset), app.tile};
      if (app.tile < ts.tiles.size())
      {
        const TileRect r = tile_rect(ts.slice, tex.width, tex.height, app.tile);
        const ImVec2 a{origin.x + r.x * zoom, origin.y + r.y * zoom};
        const ImVec2 b{a.x + r.width * zoom, a.y + r.height * zoom};
        // Tile metadata can be on a tile that is neither what paints nor selected, by its number
        if (chosen != app.paint.tile and !app.selection.has(app.tileset, app.tile))
        {
          draw->AddRect(a, b, IM_COL32_WHITE, 0, 0, 2.0F);
        }
        if (chosen != app.palette_shown and scroll_into_view(a, b))
        {
          app.palette_shown = chosen;
        }
      }
      ImGui::EndChild();
    }
  }
  ImGui::End();
}

// -------------------------------------------------------------------------------------------------
// Tile metadata
// -------------------------------------------------------------------------------------------------

namespace
{

/// Which tile of the tileset masks the snow on another; -1 for none
bool accumulation_mask_edit(const TileSet& ts, const char* id, TileIndex& mask)
{
  ImGui::PushID(id);
  int index = (mask == kNoTileIndex) ? -1 : static_cast<int>(mask);
  ImGui::SetNextItemWidth(110.0F);
  const bool changed = ImGui::InputInt("Snow mask", &index);
  if (changed)
  {
    index = std::min(index, static_cast<int>(ts.tiles.size()) - 1);
    mask = (index < 0) ? kNoTileIndex : static_cast<TileIndex>(index);
  }
  ImGui::SetItemTooltip("The tile of this tileset that says where on this one snow stays: all of it where that is\n"
                        "white, none where it is black or see-through, and less of it in between. Any number of\n"
                        "tiles can share one. -1 is none, which keeps all of it.\n"
                        "Seen with View > Full snow.");
  ImGui::PopID();
  return changed;
}

/// Batch edit: the fields ticked here are applied to every tile selected in the palette
void batch_edit_section(App& app, TileSet& ts)
{
  const project::Project& pr = *app.project;
  TileEdit& edit = app.batch;
  info_header(
    "Batch edit",
    "Ctrl/shift+click tiles in the palette to edit several of them at once. Each field is behind a checkbox "
    "saying whether it is applied, and \"Take from tile\" fills the fields from the tile shown above.");
  const std::size_t count = selection_size(app);
  if (count < 2)
  {
    if (count == 1)
    {
      deselect_all_button(app, "batch");
    }
    return;
  }
  ImGui::Text("%zu tiles selected", count);
  ImGui::SameLine();
  if (ImGui::SmallButton(format<64>("Take from tile %u", static_cast<unsigned>(app.tile))))
  {
    const TileInfo& info = ts.tiles[app.tile];
    edit.semantic = info.semantic;
    edit.material = info.material;
    edit.collision = info.collision;
    edit.hidden = info.hidden;
    edit.scatter_weight = info.scatter_weight;
    edit.beneath = info.beneath;
    edit.accumulation_mask = info.accumulation_mask;
  }
  if (ImGui::IsItemHovered())
  {
    ImGui::SetTooltip("Fills the fields below with the metadata of the tile shown above");
  }
  ImGui::SameLine();
  if (deselect_all_button(app, "batch"))
  {
    return;
  }

  selection_preview(app, 24.0F, 5);

  // One field per row, behind the checkbox that says whether the batch edit writes it
  batch_field(
    "##batch_semantic", edit.set_semantic, [&] { catalog_combo("Semantic type##batch", pr.semantics, edit.semantic); });
  batch_field(
    "##batch_material", edit.set_material, [&] { catalog_combo("Material##batch", pr.materials, edit.material); });
  batch_field("##batch_hidden", edit.set_hidden, [&] {
    ImGui::Checkbox("Hidden from palettes/generation##batch", &edit.hidden);
  });
  batch_field("##batch_collision", edit.set_collision, [&] { collision_edit("batch", edit.collision); });
  batch_field("##batch_weight", edit.set_scatter_weight, [&] {
    ImGui::SetNextItemWidth(110.0F);
    ImGui::DragFloat("Scatter weight##batch", &edit.scatter_weight, 0.05F, 0.0F, 1000.0F, "%.2f");
  });
  batch_field(
    "##batch_beneath", edit.set_beneath, [&] { ImGui::Checkbox("Drawn beneath objects##batch", &edit.beneath); });
  batch_field(
    "##batch_mask", edit.set_accumulation_mask, [&] { accumulation_mask_edit(ts, "batch", edit.accumulation_mask); });
  // A property is either set to a value or removed by key
  if (batch_field("##batch_property", edit.set_property, [&] {
        ImGui::SetNextItemWidth(110.0F);
        input_text("##batch_key", edit.property_key);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(130.0F);
        input_text("##batch_value", edit.property_value);
        ImGui::SameLine();
        ImGui::TextUnformatted("Property");
      }))
  {
    edit.clear_property = edit.set_property ? false : edit.clear_property;
  }
  if (ImGui::Checkbox("Remove the property with that key instead", &edit.clear_property) and edit.clear_property)
  {
    edit.set_property = false;
  }

  if (ImGui::Button(format<64>("Apply to %zu tiles", count)))
  {
    const auto tiles = selected_tiles(app, app.memory.frame);
    const std::size_t edited = apply_edit(ts, edit, tiles.data(), tiles.size());
    LVL_LOG_INFO() << "Batch edit applied to " << edited << " tiles of '" << ts.name.view() << '\'';
    shared_data_modified(app);
    invalidate_view(app);
  }
}

}  // namespace

void tile_meta_panel(App& app)
{
  if (!ImGui::Begin("Tile metadata", &app.panels.tile_meta))
  {
    ImGui::End();
    return;
  }
  if (skip_while_busy(app))
  {
    return;
  }
  project::Project& pr = *app.project;
  if (app.tileset >= pr.tilesets.size() or pr.tilesets[app.tileset].tiles.empty())
  {
    ImGui::TextDisabled("Select a tile in the Tilesets palette");
    ImGui::End();
    return;
  }
  TileSet& ts = pr.tilesets[app.tileset];
  app.tile = std::min<TileIndex>(app.tile, static_cast<TileIndex>(ts.tiles.size() - 1));
  int index = app.tile;
  tile_image(app, TileRef{static_cast<TileSetId>(app.tileset), app.tile}, 48.0F);
  ImGui::SameLine();
  ImGui::BeginGroup();
  ImGui::SetNextItemWidth(100.0F);
  if (ImGui::InputInt("Tile", &index))
  {
    app.tile = static_cast<TileIndex>(std::clamp(index, 0, static_cast<int>(ts.tiles.size()) - 1));
  }
  TileInfo& info = ts.tiles[app.tile];
  bool changed = input_text("Name", info.name);
  changed |= ImGui::Checkbox("Hidden from palettes/generation", &info.hidden);
  ImGui::EndGroup();
  changed |= catalog_combo("Semantic type", pr.semantics, info.semantic);
  changed |= catalog_combo("Material", pr.materials, info.material);
  changed |= collision_edit("tile", info.collision);
  ImGui::SetNextItemWidth(110.0F);
  changed |= ImGui::DragFloat("Scatter weight", &info.scatter_weight, 0.05F, 0.0F, 1000.0F, "%.2f");
  ImGui::SetItemTooltip("How often a scattered fill (Generate > Fill) picks this tile, against the others it is\n"
                        "scattered with: 2 is picked twice as often as 1, and 0 keeps it out of the scatter.");
  {
    int baseline = info.y_sort_offset;
    ImGui::SetNextItemWidth(110.0F);
    if (ImGui::DragInt("Z-sort baseline", &baseline, 1.0F, -512, 512, "%d px below"))
    {
      info.y_sort_offset = static_cast<std::int16_t>(baseline);
      changed = true;
    }
    ImGui::SetItemTooltip("On a z-sorted layer, how far below this tile's own bottom edge the thing it\n"
                          "draws meets the ground. 0 is the tile's own bottom edge. Taking a tile group\n"
                          "from the palette fills these in from its footprint.");
  }
  changed |= ImGui::Checkbox("Drawn beneath objects", &info.beneath);
  ImGui::SetItemTooltip("Draw this tile under the game's objects even on a z-sorted layer -- for the parts\n"
                        "of an object that lie flat on the ground, like the skirt around a tree's base,\n"
                        "which a character should walk over rather than be hidden by.");
  if (info.beneath_tile != kNoTileIndex)
  {
    ImGui::Text("Ground part: tile %u", static_cast<unsigned>(info.beneath_tile));
    ImGui::SetItemTooltip("The flat-ground pixels split out of this tile into a tile of their own, drawn\n"
                          "beneath the game's objects at the same cell. Made by the split tool; the\n"
                          "editor draws the two together, so the map looks as it always did.");
    ImGui::SameLine();
    if (ImGui::SmallButton("Unlink##beneath_tile"))
    {
      info.beneath_tile = kNoTileIndex;
      changed = true;
    }
    ImGui::SetItemTooltip("Stop drawing that tile under this one. It stays in the atlas.");
  }
  changed |= accumulation_mask_edit(ts, "tile", info.accumulation_mask);
  if (info.accumulation_mask != kNoTileIndex)
  {
    ImGui::SameLine();
    tile_image(app, TileRef{static_cast<TileSetId>(app.tileset), info.accumulation_mask}, ImGui::GetFrameHeight());
  }
  if (ImGui::Button("Paint snow masks..."))
  {
    open_accumulation_masks(app);
  }
  ImGui::SetItemTooltip("Opens the Split tiles window to paint where the tiles selected in the\n"
                        "palette keep snow off");

  ImGui::SeparatorText("Properties");
  for (std::size_t i = 0; i < ts.properties.size(); ++i)
  {
    TileProperty& p = ts.properties[i];
    if (p.tile != app.tile)
    {
      continue;
    }
    ImGui::PushID(static_cast<int>(i));
    if (delete_button("Delete property"))
    {
      request_delete(
        app,
        PendingDelete{
          .kind = DeleteKind::kProperty,
          .index = i,
          .owner = app.tileset,
          .what = format<128>("property '%s' of tile %u", p.key.c_str(), static_cast<unsigned>(p.tile))});
    }
    ImGui::SetNextItemWidth(110.0F);
    changed |= input_text("##key", p.key);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(130.0F);
    changed |= input_text("##value", p.value);
    ImGui::PopID();
  }
  if (ImGui::SmallButton("Add property"))
  {
    ts.properties.push_back(TileProperty{.tile = app.tile, .key = "key", .value = "value"});
    changed = true;
  }

  info_header("Seasonal variants", "The tile and material used instead of this one during a season.");
  for (std::size_t s = 0; s < pr.seasons.size(); ++s)
  {
    const Season& season = pr.seasons[s];
    ImGui::PushID(static_cast<int>(s));
    const TileIndex alt = seasonal_tile(ts, app.tile, season.name.view());
    const SeasonalVariant* existing = nullptr;
    for (const auto& v : ts.seasonal)
    {
      existing = (v.tile == app.tile and v.season == season.name) ? &v : existing;
    }
    SeasonalVariant variant = existing != nullptr
      ? *existing
      : SeasonalVariant{.tile = app.tile, .season = season.name, .alternate = app.tile, .material = kNoMaterial};
    tile_image(app, TileRef{static_cast<TileSetId>(app.tileset), alt}, 24.0F);
    ImGui::SameLine();
    ImGui::Text("%-12s", season.name.c_str());
    ImGui::SameLine();
    int alternate = variant.alternate;
    ImGui::SetNextItemWidth(90.0F);
    bool vchanged = ImGui::InputInt("##alt", &alternate);
    ImGui::SameLine();
    if (ImGui::SmallButton("Use palette tile") and app.paint.tile.tileset == app.tileset)
    {
      alternate = app.paint.tile.tile;
      vchanged = true;
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(120.0F);
    vchanged |= catalog_combo("##mat", pr.materials, variant.material);
    if (vchanged)
    {
      variant.alternate = static_cast<TileIndex>(std::clamp(alternate, 0, static_cast<int>(ts.tiles.size()) - 1));
      set_seasonal_variant(ts, variant);
      changed = true;
    }
    ImGui::PopID();
  }
  batch_edit_section(app, ts);
  if (changed)
  {
    shared_data_modified(app);
    invalidate_view(app);
  }
  ImGui::End();
}

// -------------------------------------------------------------------------------------------------
// Catalogs & seasons
// -------------------------------------------------------------------------------------------------

namespace
{

/// The game's weather grid: how many map cells to a weather cell, and the grid that makes
bool weather_cell_edit(Settings& settings)
{
  const bool changed = ImGui::InputInt("Weather cell", &settings.weather_cell);
  settings.weather_cell = std::clamp(settings.weather_cell, 0, kMaxWeatherCell);
  ImGui::SetItemTooltip("How many map cells wide and tall one cell of the game's weather grid is.\n"
                        "Smaller follows the ground more closely and costs the game more: halving it\n"
                        "makes four times the grid. 0 leaves it to the game.");
  if (const Extents grid = weather_grid(settings); grid.width > 0)
  {
    ImGui::TextDisabled("Weather grid: %d x %d", grid.width, grid.height);
  }
  else
  {
    ImGui::TextDisabled("Weather grid: the game's default");
  }
  return changed;
}

}  // namespace

bool material_sounds(App& app, MaterialId id)
{
  // What each MaterialEvent is, in the order they are declared
  struct Row
  {
    // Drawn above it where it is the first of some
    const char* heading;
    const char* label;
    const char* tooltip;
  };
  constexpr std::array<Row, kMaterialEventCount> kRows = {{
    {"Contact", "Hard hit", "Something runs into it at speed"},
    {nullptr, "Soft hit", "Something runs into it slowly"},
    {nullptr, "Sudden stop", "Something moving fast on it comes to a stop"},
    {nullptr, "Walking", "Something is walking over it"},
    {nullptr, "Running", "Something is running over it"},
    {"As a door", "Opening", "A door, or any other static, that is made of it is opened"},
    {nullptr, "Closing", "A door, or any other static, that is made of it is closed"},
    {"Underfoot", "Arrow to bow", "Someone standing on it puts an arrow to a bow"},
    {nullptr, "Bow drawn", "Someone standing on it draws a bow"},
    {nullptr, "Arrow hit", "An arrow hits something. The game has this sound but does not play it yet"},
    {nullptr, "Out of breath", "Someone standing on it runs out of stamina"},
    {nullptr, "Sword ready", "Someone standing on it makes a sword ready"},
    {nullptr, "Sword swing", "Someone standing on it swings a sword: every other swing"},
    {nullptr, "Sword swing 2", "Someone standing on it swings a sword: the swings between those"},
  }};
  Material& material = app.project->materials[id];
  const auto set = std::count_if(
    material.sounds.begin(), material.sounds.end(), [](const MaterialSound& s) { return !s.sound.empty(); });
  if (!ImGui::TreeNode("sounds", "Sounds (%d of %d)", static_cast<int>(set), static_cast<int>(kMaterialEventCount)))
  {
    return false;
  }
  bool changed = false;
  if (ImGui::BeginTable("sounds", 2, ImGuiTableFlags_SizingFixedFit))
  {
    for (std::size_t i = 0; i < kMaterialEventCount; ++i)
    {
      const auto event = static_cast<MaterialEvent>(i);
      MaterialSound& sound = material.sounds[i];
      ImGui::PushID(static_cast<int>(i));
      if (kRows[i].heading != nullptr)
      {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TextDisabled("%s", kRows[i].heading);
      }
      ImGui::TableNextRow();
      ImGui::TableNextColumn();
      ImGui::AlignTextToFramePadding();
      ImGui::TextUnformatted(kRows[i].label);
      ImGui::SetItemTooltip("%s", kRows[i].tooltip);
      ImGui::TableNextColumn();
      switch (audio_file_field(app, sound.sound, "(the game's)...", AudioUse::kSound))
      {
      case AudioRequest::kNone:
        break;
      case AudioRequest::kChoose:
        app.sound_material = id;
        app.sound_event = event;
        open_file_dialog(app, FileAction::kMaterialSound);
        break;
      case AudioRequest::kMade:
        app.sound_material = id;
        app.sound_event = event;
        file_action(app, FileAction::kMaterialSound, app.sound.chosen.c_str());
        break;
      case AudioRequest::kCopyIn:
        app.sound_material = id;
        app.sound_event = event;
        copy_asset_into_project(app, FileAction::kMaterialSound, sound.sound.view());
        break;
      case AudioRequest::kClear:
        set_material_sound(material, event, {});
        changed = true;
        break;
      }
      if (!sound.sound.empty())
      {
        // Under the file rather than beside it, where a panel as narrow as this one usually is would cut them off
        ImGui::SetNextItemWidth(70.0F);
        changed |=
          ImGui::SliderFloat("##volume", &sound.volume, 0.0F, kMaxSoundVolume, "%.0f%%", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SetItemTooltip("How loud it is");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(60.0F);
        changed |= ImGui::DragFloat("##pitch", &sound.pitch, 0.01F, 0.1F, 4.0F, "x%.2f", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SetItemTooltip("Pitch: 1 is as recorded, and higher is both quicker and higher");
        ImGui::SameLine();
        changed |= ImGui::Checkbox("Loop", &sound.loop);
        ImGui::SetItemTooltip("Play it over and over until what is making it stops, as footsteps are");
      }
      ImGui::PopID();
    }
    ImGui::EndTable();
  }
  ImGui::TreePop();
  // The materials are the project's, so leaving through Save has to write it
  app.project_modified |= changed;
  return changed;
}

void catalogs_panel(App& app)
{
  if (!ImGui::Begin("Catalogs & seasons", &app.panels.catalogs))
  {
    ImGui::End();
    return;
  }
  if (skip_while_busy(app))
  {
    return;
  }
  Level& lv = *app.level;
  project::Project& pr = *app.project;
  bool changed = false;
  if (ImGui::CollapsingHeader("Level", ImGuiTreeNodeFlags_DefaultOpen))
  {
    const Name name_was = lv.settings.name;
    changed |= input_text("Level name", lv.settings.name);
    if (ImGui::IsItemActivated())
    {
      app.game_object.level_was = name_was;
    }
    // A member's objects follow its name when it is saved, as its place in the project does. One the
    // project does not know yet has nothing to do that, so they follow here
    if (
      ImGui::IsItemDeactivatedAfterEdit() and
      project::find_level(*app.project, app.game_object.level_was.view()) == project::kNoLevel and
      project::find_level(*app.project, lv.settings.name.view()) == project::kNoLevel and
      project::rename_object_level(*app.project, app.game_object.level_was.view(), lv.settings.name.view()) > 0)
    {
      app.project_modified = true;
    }
    ImGui::Text("Size: %d x %d cells (Edit > Resize)", lv.settings.extents.width, lv.settings.extents.height);
    changed |= ImGui::InputInt2("Cell size (px)", &lv.settings.cell_width);
    lv.settings.cell_width = std::max(1, lv.settings.cell_width);
    lv.settings.cell_height = std::max(1, lv.settings.cell_height);
    changed |= weather_cell_edit(lv.settings);
    int seed = static_cast<int>(lv.settings.seed & 0x7FFFFFFF);
    if (ImGui::InputInt("Seed", &seed))
    {
      lv.settings.seed = static_cast<std::uint64_t>(std::max(0, seed));
      changed = true;
    }
  }
  // What is above is the level's own, and what is below is the project's
  app.modified |= changed;
  changed = false;
  if (ImGui::CollapsingHeader("Seasons", ImGuiTreeNodeFlags_DefaultOpen))
  {
    std::uint32_t year = 0;
    for (std::size_t i = 0; i < pr.seasons.size(); ++i)
    {
      Season& s = pr.seasons[i];
      year += s.duration_days;
      ImGui::PushID(static_cast<int>(i));
      ImGui::BeginDisabled(pr.seasons.size() <= 1);
      if (delete_button(pr.seasons.size() <= 1 ? "A project needs at least one season" : "Delete season"))
      {
        request_delete(
          app,
          PendingDelete{
            .kind = DeleteKind::kSeason,
            .index = i,
            .what = format<128>("season '%s'", s.name.c_str()),
            .detail = "Tile variants and object animations for it stay where they are (seasons are matched by name)."});
      }
      ImGui::EndDisabled();
      if (ImGui::TreeNode("season", "%s (%u days)", s.name.c_str(), s.duration_days))
      {
        changed |= input_text("Name", s.name);
        int days = static_cast<int>(s.duration_days);
        if (ImGui::InputInt("Duration (days)", &days))
        {
          s.duration_days = static_cast<std::uint32_t>(std::max(1, days));
          changed = true;
        }
        changed |= ImGui::DragFloat("Temperature (C)", &s.temperature, 0.1F, -60.0F, 60.0F);
        changed |= ImGui::DragFloat("Precipitation (mm/day)", &s.precipitation, 0.05F, 0.0F, 100.0F);
        changed |= ImGui::SliderFloat("Humidity", &s.humidity, 0.0F, 1.0F);
        changed |= ImGui::DragFloat("Wind (m/s)", &s.wind, 0.1F, 0.0F, 60.0F);
        if (ImGui::DragFloat("Snow below (C)", &s.snow_below, 0.1F, -30.0F, 30.0F))
        {
          // It is no use for snow to have melted by the time that it is warm enough for none to lie
          s.thaw_above = std::max(s.thaw_above, s.snow_below);
          changed = true;
        }
        ImGui::SetItemTooltip(
          "The snow that falls while it is colder than this lies on the ground. It takes a weather effect\n"
          "that is snow, not the cold alone. The temperature above is the mean of the season, and each day\n"
          "goes some degrees above and below that.");
        if (ImGui::DragFloat("Thaw above (C)", &s.thaw_above, 0.1F, -30.0F, 40.0F))
        {
          s.thaw_above = std::max(s.thaw_above, s.snow_below);
          changed = true;
        }
        ImGui::SetItemTooltip(
          "Snow on the ground melts into it as fast as it can while it is this warm, which is a couple of\n"
          "hours of the game's. Colder than that it is slower, down to hardly at all below the above.");
        if (color_edit("Tint", s.tint))
        {
          changed = true;
          invalidate_view(app);
        }
        ImGui::TreePop();
      }
      ImGui::PopID();
    }
    ImGui::TextDisabled("Year: %u days", year);
    ImGui::SameLine();
    info_button(
      "seasons",
      "The project cycles through its seasons in order; tilesets switch to seasonal variants by name, and what "
      "stands in the levels to the animations it has for that season (Object animations).");
    if (ImGui::SmallButton("Add season") and pr.seasons.size() < 255)
    {
      project::add_season(pr, format<64>("season_%zu", pr.seasons.size() + 1));
      changed = true;
    }
  }
  const auto catalog_editor = [&](const char* title, auto& catalog, DeleteKind kind, auto&& extra) {
    if (!ImGui::CollapsingHeader(title))
    {
      return;
    }
    ImGui::PushID(title);
    for (std::size_t i = 1; i < catalog.size(); ++i)
    {
      ImGui::PushID(static_cast<int>(i));
      // A retired entry is still listed, greyed, because its id is still reserved: hiding it would
      // leave the user wondering why the ids below it never close up. "Restore" brings it back,
      // which is what every cell still holding its id already says it means.
      if (catalog[i].retired)
      {
        ImGui::TextDisabled("%s (removed)", catalog[i].name.c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton("Restore"))
        {
          catalog[i].retired = false;
          changed = true;
          invalidate_view(app);
        }
        ImGui::PopID();
        continue;
      }
      if (delete_button(kind == DeleteKind::kSemantic ? "Delete semantic type" : "Delete material"))
      {
        const bool semantic = (kind == DeleteKind::kSemantic);
        const std::size_t uses = semantic ? project::semantic_uses(pr, lv, static_cast<SemanticId>(i))
                                          : project::material_uses(pr, lv, static_cast<MaterialId>(i));
        request_delete(
          app,
          PendingDelete{
            .kind = kind,
            .index = i,
            .what = format<128>("%s '%s'", semantic ? "semantic type" : "material", catalog[i].name.c_str()),
            // The count is of this level only: the project's other levels are not loaded, so a
            // count of zero does not mean nothing anywhere uses the entry
            // Its id stays reserved, because the project's other levels are not loaded and their
            // cells would otherwise keep an id that had come to mean something else
            .detail = (uses == 0) ? FixedString<256>{"Nothing in this level uses it. Its id stays reserved until the "
                                                     "catalogs are compacted."}
                                  : FixedString<256>{format<256>(
                                      "%zu cells, tiles%s in this level use it; they become 'none'. Its id stays "
                                      "reserved until the catalogs are compacted. The undo history is cleared.",
                                      uses,
                                      semantic ? " and WFC rule tiles" : ", and seasonal variants")}});
      }
      if (color_edit("##color", catalog[i].color))
      {
        changed = true;
        invalidate_view(app);
      }
      ImGui::SameLine();
      ImGui::SetNextItemWidth(140.0F);
      changed |= input_text("##name", catalog[i].name);
      extra(catalog[i]);
      ImGui::PopID();
    }
    if (ImGui::SmallButton("Add") and catalog.size() < 0xFFFF)
    {
      catalog.emplace_back();
      catalog.back().name.assign(format<64>("entry_%zu", catalog.size() - 1));
      changed = true;
    }
    ImGui::PopID();
  };
  catalog_editor("Semantic types", pr.semantics, DeleteKind::kSemantic, [](SemanticType&) {});
  catalog_editor("Materials", pr.materials, DeleteKind::kMaterial, [&app, &pr, &changed](Material& m) {
    ImGui::SameLine();
    ImGui::SetNextItemWidth(60.0F);
    changed |= ImGui::DragFloat("friction", &m.friction, 0.01F, 0.0F, 4.0F);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(60.0F);
    changed |= ImGui::DragFloat("speed", &m.speed, 0.01F, 0.0F, 4.0F);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(90.0F);
    changed |= input_text("known as", m.sound);
    ImGui::SetItemTooltip("The game's own material that this one is, if it goes by another name there. What this\n"
                          "one has no sound of its own for sounds as that one does.");
    changed |= material_sounds(app, static_cast<MaterialId>(&m - pr.materials.data()));
  });

  // Compaction is the only thing that renumbers the catalogs, which is why it is a deliberate act
  // rather than something a removal does: every level of the project has to be rewritten together.
  if (project::needs_compaction(pr))
  {
    ImGui::Separator();
    project::CatalogPlan plan{app.memory.frame};
    project::plan_compaction(pr, plan);
    ImGui::TextWrapped(
      "%zu semantic type(s) and %zu material(s) are removed but still hold their ids.",
      plan.retired_semantics,
      plan.retired_materials);
    if (pr.levels.size() > 1)
    {
      ImGui::TextDisabled("Compacting needs every level rewritten at once, which this build cannot do yet.");
    }
    else if (ImGui::Button("Compact catalogs"))
    {
      project::apply_compaction(plan, lv);
      project::finish_compaction(pr, plan);
      // Every id below a dropped entry has moved, so the snapshots in the ring no longer mean what
      // their planes do
      app.undo.clear();
      invalidate_view(app);
      changed = true;
    }
  }
  if (changed)
  {
    shared_data_modified(app);
  }
  ImGui::End();
}

// -------------------------------------------------------------------------------------------------
// Project: its member levels, tilesets and rule sets
// -------------------------------------------------------------------------------------------------

namespace
{

/// A row of the Project panel for a soundfont. <code>bytes</code> is 0 for one that is not in the project's folder.
void soundfont_row(App& app, const Path& path, std::size_t bytes)
{
  const project::Project& pr = *app.project;
  const bool used = pr.soundfont == path;
  ImGui::PushID(path.c_str());
  if (delete_button("Remove from the project"))
  {
    request_delete_soundfont(app, path.view());
  }
  const std::string_view name = project::file_name(path.view());
  ImGui::Text("%.*s%s", static_cast<int>(name.size()), name.data(), used ? " (in use)" : "");
  ImGui::SetItemTooltip("%s", path.c_str());
  ImGui::SameLine();
  if (Path absolute; bytes > 0)
  {
    ImGui::TextDisabled("%.1f MiB", static_cast<double>(bytes) / (1 << 20));
  }
  else if (!project::resolve(pr.root.view(), path.view(), absolute).ok or !file::exists(absolute.c_str()))
  {
    ImGui::TextColored(ImVec4{0.95F, 0.45F, 0.40F, 1.0F}, "file not found");
  }
  else if (!app.project_path.empty() and project::points_outside(pr.root.view(), path.view()))
  {
    ImGui::TextColored(ImVec4{0.95F, 0.80F, 0.40F, 1.0F}, "outside the project");
    ImGui::SameLine();
    if (ImGui::SmallButton("Copy in"))
    {
      copy_asset_into_project(app, FileAction::kSoundfont, path.view());
    }
  }
  else
  {
    ImGui::TextDisabled("%s", path.c_str());
  }
  ImGui::SameLine();
  Path absolute;
  if (ImGui::SmallButton("Pick from it...") and project::resolve(pr.root.view(), path.view(), absolute).ok)
  {
    open_font_tool(app, absolute.c_str(), false);
  }
  ImGui::SetItemTooltip("Make a smaller one of some of its instruments (View > Soundfonts)");
  ImGui::PopID();
}

/// Every soundfont the project has, of which it plays with one
void soundfont_list(App& app)
{
  info_header(
    "Soundfonts",
    "What the project's songs and MIDI files are played with. It plays with one at a time, which is chosen here or "
    "in the Songs window. The others in its folder are only kept there, such as a small one made for the game.\n\n"
    "Removing one deletes its file, if that is in the project's assets/soundfonts folder. One that is elsewhere is no "
    "longer used, and its file is left alone.");
  if (ImGui::IsWindowAppearing())
  {
    app.sound.fonts.stale = true;
  }
  ImGui::PushID("soundfonts");
  // A copy, as choosing or removing one changes it
  const Path used = app.project->soundfont;
  const std::span<const SoundfontFiles::Entry> files = soundfont_files(app);
  for (const SoundfontFiles::Entry& entry : files)
  {
    soundfont_row(app, entry.path, entry.bytes);
  }
  const bool listed = std::ranges::find(files, used, &SoundfontFiles::Entry::path) != files.end();
  if (!used.empty() and !listed)
  {
    soundfont_row(app, used, 0);
  }
  if (used.empty() and files.empty())
  {
    ImGui::TextDisabled("None; soundfont instruments and MIDI files are silent without one");
  }
  if (ImGui::SmallButton("Choose a soundfont..."))
  {
    open_file_dialog(app, FileAction::kSoundfont);
  }
  ImGui::PopID();
}

}  // namespace

void project_panel(App& app)
{
  if (!ImGui::Begin("Project", &app.panels.project))
  {
    ImGui::End();
    return;
  }
  if (skip_while_busy(app))
  {
    return;
  }
  project::Project& pr = *app.project;
  const Level& lv = *app.level;

  if (app.project_path.empty())
  {
    // What opening a bare level gives: a project synthesized around it, with nowhere to save to
    ImGui::TextWrapped("This level has no project folder yet. File > New project writes one.");
  }
  else
  {
    ImGui::Text("%s%s", pr.name.c_str(), app.project_modified ? " *" : "");
    if (ImGui::IsItemHovered())
    {
      ImGui::SetTooltip("%s", app.project_path.c_str());
    }
  }
  if (input_text("Name", pr.name))
  {
    app.project_modified = true;
  }

  ImGui::SeparatorText("Levels");
  const std::size_t open_member = project::find_level(pr, lv.settings.name.view());
  for (std::size_t i = 0; i < pr.levels.size(); ++i)
  {
    project::LevelEntry& entry = pr.levels[i];
    // Scoped by the list as well as the row: every one of this window's lists starts its rows with a
    // delete button, so a bare PushID(i) makes row 0 of each of them the same item to ImGui
    ImGui::PushID("levels");
    ImGui::PushID(static_cast<int>(i));
    if (delete_button("Remove from the project (the file stays on disk)"))
    {
      request_delete(
        app,
        PendingDelete{
          .kind = DeleteKind::kLevelMember,
          .index = i,
          .what = format<128>("level '%s' from the project", entry.name.c_str()),
          .detail = "Its file stays on disk. Portals pointing at it will show as dangling, and so will the game "
                    "objects in it."});
    }
    const bool is_open = (i == open_member);
    if (is_open)
    {
      // The open one is the document: it is renamed through the level's own settings, not here
      ImGui::TextDisabled("%s (open)", entry.name.c_str());
    }
    else
    {
      ImGui::SetNextItemWidth(140.0F);
      // Through rename_level, which refuses a name another member has and takes its objects along
      if (Name name = entry.name;
          input_text("##name", name) and !name.empty() and project::rename_level(pr, i, name.view()))
      {
        app.project_modified = true;
      }
      ImGui::SameLine();
      if (ImGui::SmallButton("Open"))
      {
        // Leaves the unsaved-changes prompt to request_switch, as quitting does
        request_switch(app, i);
      }
    }
    ImGui::SameLine();
    if (entry.missing)
    {
      ImGui::PushStyleColor(ImGuiCol_Text, ImVec4{0.95F, 0.45F, 0.40F, 1.0F});
      ImGui::Text("%s (file not found)", entry.file.c_str());
      ImGui::PopStyleColor();
    }
    else
    {
      ImGui::TextDisabled(
        "%dx%d, %u portal(s)  %s", entry.extents.width, entry.extents.height, entry.portal_count, entry.file.c_str());
    }
    ImGui::PopID();
    ImGui::PopID();
  }
  if (pr.levels.empty())
  {
    ImGui::TextDisabled("No levels yet. Saving this one makes it the first.");
  }
  if (ImGui::SmallButton("Add a level..."))
  {
    open_file_dialog(app, FileAction::kAddLevel);
  }
  ImGui::SameLine();
  if (ImGui::SmallButton("Rescan"))
  {
    app.sound.fonts.stale = true;
    // What the index says is only as fresh as the last save this editor did
    if (auto* job = prepare_job<RescanProjectJob>(app); job != nullptr)
    {
      job->project = app.project;
      job->scratch = app.spare;
      job->scratch_project = app.spare_project;
      start_job(app);
    }
  }

  info_header(
    "Sectors for the game",
    "Large worlds do not fit in the game's memory whole. With this on, saving a level also writes it "
    "cut into square sectors under sectors/, and the game loads only the sector the player is in and "
    "the eight around it.\n\n"
    "Nothing changes here: the editor always holds the whole level, and the level's own file is saved "
    "as before. The size is the side of a sector in cells, for every level of the project. Smaller "
    "sectors take less memory and are loaded more often; a sector should be at least as wide as the "
    "screen, so that what comes into view is already there.\n\n"
    "After turning it on or changing the size, export every level once. From then on each is kept up "
    "to date as it is saved.");
  bool in_sectors = pr.sector_size > 0;
  if (ImGui::Checkbox("Export levels in sectors", &in_sectors))
  {
    set_sector_size(app, in_sectors ? level::kDefaultSectorSize : 0);
  }
  if (pr.sector_size > 0)
  {
    if (app.sector_size_edit <= 0)
    {
      app.sector_size_edit = pr.sector_size;
    }
    ImGui::SetNextItemWidth(140.0F);
    // Applied when the edit is done, so typing 640 does not pass through 6 and 64
    ImGui::InputInt("Cells across##sector_size", &app.sector_size_edit, 16, 64);
    if (ImGui::IsItemDeactivatedAfterEdit())
    {
      set_sector_size(app, std::clamp(app.sector_size_edit, kMinSectorSize, kMaxSectorSize));
    }
    if (!ImGui::IsItemActive())
    {
      app.sector_size_edit = pr.sector_size;
    }
    const auto exported = static_cast<std::size_t>(std::count_if(
      pr.levels.begin(), pr.levels.end(), [](const project::LevelEntry& e) { return !e.sectors.empty(); }));
    ImGui::BeginDisabled(app.project_path.empty() or pr.levels.empty());
    if (ImGui::SmallButton("Export every level"))
    {
      export_all_sectors(app);
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (exported < pr.levels.size())
    {
      ImGui::TextColored(
        ImVec4{0.95F, 0.80F, 0.40F, 1.0F},
        "%zu of %zu level(s) not exported",
        pr.levels.size() - exported,
        pr.levels.size());
    }
    else
    {
      ImGui::TextDisabled("%zu level(s) exported", exported);
    }
  }

  ImGui::SeparatorText("Tilesets");
  for (std::size_t i = 0; i < pr.tilesets.size(); ++i)
  {
    const level::TileSet& ts = pr.tilesets[i];
    const bool outside =
      !ts.image.empty() and !app.project_path.empty() and project::points_outside(pr.root.view(), ts.image.view());
    ImGui::PushID("tilesets");
    ImGui::PushID(static_cast<int>(i));
    ImGui::BulletText("%s  %s", ts.name.c_str(), ts.image.empty() ? "(no atlas)" : ts.image.c_str());
    if (outside)
    {
      // A reference that points outside the tree is allowed -- the import prompt's "Link in place"
      // -- but it is what stops the folder being self-contained, so it is listed as such with the
      // way to fix it beside it
      ImGui::SameLine();
      ImGui::PushStyleColor(ImGuiCol_Text, ImVec4{0.95F, 0.80F, 0.40F, 1.0F});
      ImGui::TextUnformatted("outside the project");
      ImGui::PopStyleColor();
      ImGui::SameLine();
      if (ImGui::SmallButton("Copy in"))
      {
        app.tileset = i;
        copy_asset_into_project(app, FileAction::kAtlasImage, ts.image.view());
      }
    }
    ImGui::PopID();
    ImGui::PopID();
  }
  if (pr.tilesets.empty())
  {
    ImGui::TextDisabled("None; import one in Tilesets");
  }
  if (
    !app.generators.seed_image.empty() and !app.project_path.empty() and
    project::points_outside(pr.root.view(), app.generators.seed_image.view()))
  {
    ImGui::BulletText("heightmap seed  %s", app.generators.seed_image.c_str());
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4{0.95F, 0.80F, 0.40F, 1.0F});
    ImGui::TextUnformatted("outside the project");
    ImGui::PopStyleColor();
    ImGui::SameLine();
    if (ImGui::SmallButton("Copy in##seed"))
    {
      copy_asset_into_project(app, FileAction::kSeedImage, app.generators.seed_image.view());
    }
  }

  soundfont_list(app);

  ImGui::SeparatorText("Rule sets");
  for (std::size_t i = 0; i < pr.rules.size(); ++i)
  {
    ImGui::PushID("rules");
    ImGui::PushID(static_cast<int>(i));
    if (delete_button("Delete rule set"))
    {
      request_delete(
        app,
        PendingDelete{
          .kind = DeleteKind::kRuleSet,
          .index = i,
          .what = format<128>("rule set '%s'", pr.rules[i].wfc.name.c_str()),
          .detail = "Levels naming it fall back to the project's first set."});
    }
    const bool used = (i == project::rules_of(pr, lv));
    ImGui::Text(
      "%s%s  %zu tile(s), %zu terrain(s)",
      pr.rules[i].wfc.name.c_str(),
      used ? " (this level)" : "",
      pr.rules[i].wfc.tiles.size(),
      pr.rules[i].auto_tiles.terrains.size() + pr.rules[i].steps.terrains.size());
    ImGui::PopID();
    ImGui::PopID();
  }
  if (ImGui::SmallButton("Add a rule set"))
  {
    project::add_rules(pr, format<64>("rules_%zu", pr.rules.size() + 1));
    app.project_modified = true;
  }

  // The sprites are the project's for the reason the tilesets are: they are the art the whole world
  // is drawn from. They are written in gft's own format, so each one is named after its file.
  ImGui::SeparatorText("Sprite sheets");
  for (std::size_t i = 0; i < pr.sprites.size(); ++i)
  {
    const level::SpriteSheet& sheet = pr.sprites[i];
    ImGui::PushID("sprites");
    ImGui::PushID(static_cast<int>(i));
    if (delete_button("Delete sprite sheet"))
    {
      request_delete(
        app,
        PendingDelete{
          .kind = DeleteKind::kSpriteSheet,
          .index = i,
          .what = format<128>("sprite sheet '%s'", sheet.name.c_str()),
          .detail = "Every animation binding naming one of its sequences is left dangling."});
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Open"))
    {
      app.sprite.open = true;
      app.sprite.sheet = i;
      app.sprite.sequence = 0;
    }
    ImGui::SameLine();
    ImGui::Text(
      "%s  %zu sequence(s)  %s",
      sheet.name.c_str(),
      sheet.sequences.size(),
      sheet.atlas.empty() ? "(no atlas)" : sheet.atlas.c_str());
    const auto copy_in = [&](const Path& path, FileAction action, const char* what) {
      if (path.empty() or app.project_path.empty() or !project::points_outside(pr.root.view(), path.view()))
      {
        return;
      }
      ImGui::PushID(what);
      ImGui::SameLine();
      ImGui::TextColored(ImVec4{0.95F, 0.80F, 0.40F, 1.0F}, "%s outside the project", what);
      ImGui::SameLine();
      if (ImGui::SmallButton("Copy in"))
      {
        app.sprite.sheet = i;
        copy_asset_into_project(app, action, path.view());
      }
      ImGui::PopID();
    };
    copy_in(sheet.atlas, FileAction::kSpriteAtlas, "atlas");
    copy_in(sheet.accumulation_mask, FileAction::kSpriteSnowMask, "snow mask");
    ImGui::PopID();
    ImGui::PopID();
  }
  if (pr.sprites.empty())
  {
    ImGui::TextDisabled("None; make or import one in Sprite sheets");
  }
  else if (std::size_t second = project::kNoSpriteSheet; !project::duplicate_sequence(pr, &second).empty())
  {
    // A sequence name is global to the game, so two sheets claiming one is an assert in gft
    ImGui::TextColored(
      ImVec4{1.0F, 0.45F, 0.4F, 1.0F},
      "'%s' is defined by two sheets ('%s' repeats it)",
      project::duplicate_sequence(pr).c_str(),
      pr.sprites[second].name.c_str());
  }

  ImGui::SeparatorText("Animations");
  for (std::size_t i = 0; i < pr.animations.size(); ++i)
  {
    const level::AnimationSet& set = pr.animations[i];
    ImGui::PushID("animations");
    ImGui::PushID(static_cast<int>(i));
    if (delete_button("Delete animation set"))
    {
      request_delete(
        app,
        PendingDelete{
          .kind = DeleteKind::kAnimationSet,
          .index = i,
          .what = format<128>("animation set '%s'", set.name.c_str()),
          .detail = "Its file is left on disk. Game objects drawn with it are left naming it."});
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Open"))
    {
      app.animation.open = true;
      app.animation.set = i;
    }
    ImGui::SameLine();
    ImGui::Text(
      "%s  %zu binding(s)  %s",
      set.name.c_str(),
      set.bindings.size(),
      (set.kind == level::AnimationKind::kStatic) ? "static" : "object");
    ImGui::PopID();
    ImGui::PopID();
  }
  if (pr.animations.empty())
  {
    ImGui::TextDisabled("None; make or import one in Object animations");
  }
  ImGui::End();
}

// -------------------------------------------------------------------------------------------------
// Objects & paths
// -------------------------------------------------------------------------------------------------

/**
 * @brief The two destination fields of a portal, as combos over what the project knows
 *
 * Levels address each other by name, and the project's index holds every member's name and the
 * names of its portals, so both can be picked rather than typed -- which is the point: a typed path
 * was indistinguishable from a working link. A value that resolves to nothing is kept and shown, in
 * red and disabled, so it can be seen and replaced rather than silently dropped.
 */
bool portal_target(App& app, Portal& portal)
{
  const project::Project& pr = *app.project;
  const Level& lv = *app.level;
  bool changed = false;

  const bool self = portal.target_level.empty() or portal.target_level == lv.settings.name;
  const char* preview = self ? "(this level)" : portal.target_level.c_str();
  if (ImGui::BeginCombo("Target level", preview))
  {
    if (ImGui::Selectable("(this level)", self))
    {
      portal.target_level.clear();
      changed = true;
    }
    for (const project::LevelEntry& entry : pr.levels)
    {
      if (entry.name == lv.settings.name)
      {
        // Already offered as "(this level)"
        continue;
      }
      if (ImGui::Selectable(entry.name.c_str(), portal.target_level == entry.name))
      {
        aim_portal(pr, entry, portal);
        changed = true;
      }
    }
    // A name no member has: still listed, so it can be seen rather than silently replaced
    if (!self and project::find_level(pr, portal.target_level.view()) == project::kNoLevel)
    {
      ImGui::PushStyleColor(ImGuiCol_Text, ImVec4{0.95F, 0.45F, 0.40F, 1.0F});
      ImGui::Selectable(
        format<96>("%s (no such level)", portal.target_level.c_str()), true, ImGuiSelectableFlags_Disabled);
      ImGui::PopStyleColor();
    }
    ImGui::EndCombo();
  }

  // The destination's portals: from the live registry when it is this level, so one made this
  // session is offered before any save; from the index otherwise, which is what a project knows
  // about a level it has not loaded
  const char* portal_preview = portal.target_portal.empty() ? "(none)" : portal.target_portal.c_str();
  const auto link = portal_link_of(app, portal);
  const bool dangling = link != project::LinkState::kResolved and link != project::LinkState::kSelf;
  if (dangling)
  {
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4{0.95F, 0.45F, 0.40F, 1.0F});
  }
  const bool open = ImGui::BeginCombo("Target portal", portal_preview);
  if (dangling)
  {
    ImGui::PopStyleColor();
    if (!open and ImGui::IsItemHovered())
    {
      ImGui::SetTooltip("%s", link_message(link, portal));
    }
  }
  if (open)
  {
    if (ImGui::Selectable("(none)", portal.target_portal.empty()))
    {
      portal.target_portal.clear();
      changed = true;
    }
    bool listed = false;
    const auto offer = [&portal, &changed, &listed](std::string_view name) {
      listed = true;
      if (ImGui::Selectable(
            format<96>("%.*s", static_cast<int>(name.size()), name.data()), portal.target_portal == name))
      {
        portal.target_portal.assign(name);
        changed = true;
      }
    };
    if (self)
    {
      for (auto [e, label, other] : lv.registry.view<Label, Portal>().each())
      {
        offer(label.name.view());
      }
    }
    else if (const std::size_t member = project::find_level(pr, portal.target_level.view());
             member != project::kNoLevel)
    {
      const project::LevelEntry& entry = pr.levels[member];
      const Name* names = project::portals_of(pr, entry);
      for (std::uint32_t i = 0; i < entry.portal_count; ++i)
      {
        offer(names[i].view());
      }
    }
    if (!listed)
    {
      ImGui::TextDisabled(self ? "This level has no other portal" : "That level had no portals when it was saved");
    }
    if (!portal.target_portal.empty() and portal_link_of(app, portal) == project::LinkState::kUnknownPortal)
    {
      ImGui::PushStyleColor(ImGuiCol_Text, ImVec4{0.95F, 0.45F, 0.40F, 1.0F});
      ImGui::Selectable(
        format<96>("%s (no such portal)", portal.target_portal.c_str()), true, ImGuiSelectableFlags_Disabled);
      ImGui::PopStyleColor();
    }
    ImGui::EndCombo();
  }
  return changed;
}

/**
 * @brief Combo over the project's seasons, with "(every season)" for an empty name
 *
 * The empty choice is the point rather than a blank default: the game's per-season track table
 * needs a track listed in every slot it should play in, and sums volumes per track, so a track in
 * several slots holds a constant volume across a transition instead of fading. One row meaning
 * "every season" is how always-on ambience is said once, and said correctly.
 */
bool season_combo(const char* label, const project::Project& project, Name& season)
{
  bool changed = false;
  if (ImGui::BeginCombo(label, season.empty() ? "(every season)" : season.c_str()))
  {
    if (ImGui::Selectable("(every season)", season.empty()))
    {
      season.clear();
      changed = true;
    }
    for (std::size_t i = 0; i < project.seasons.size(); ++i)
    {
      ImGui::PushID(static_cast<int>(i));
      if (ImGui::Selectable(project.seasons[i].name.c_str(), season == project.seasons[i].name))
      {
        season = project.seasons[i].name;
        changed = true;
      }
      ImGui::PopID();
    }
    ImGui::EndCombo();
  }
  return changed;
}

/// The ambient tracks of <code>region</code>: one row each, plus the button that adds one
bool region_tracks(App& app, Entity region)
{
  Registry& reg = app.level->registry;
  bool changed = false;
  if (ImGui::SmallButton("Add track"))
  {
    create_region_track(reg, region, RegionTrack{});
    changed = true;
  }
  for (auto [e, track] : reg.view<RegionTrack>().each())
  {
    if (track.region != region)
    {
      continue;
    }
    // The list's name as well as the row's, per the id rule: the portal and marker rows above push
    // an entity id too, and a window may hold several such lists
    ImGui::PushID("tracks");
    ImGui::PushID(static_cast<int>(entt::to_integral(e)));
    if (delete_button("Delete track"))
    {
      request_delete(
        app,
        PendingDelete{
          .kind = DeleteKind::kObject,
          .entity = e,
          .what = format<128>("ambient track '%s'", project::file_name(track.track.view()).data())});
    }
    ImGui::SameLine();
    // An outside file is copied into assets/audio, so the project stays movable as one folder
    switch (audio_file_field(app, track.track, "(no track)...", AudioUse::kTrack))
    {
    case AudioRequest::kNone:
      break;
    case AudioRequest::kChoose:
      app.track_target = e;
      open_file_dialog(app, FileAction::kRegionTrack);
      break;
    case AudioRequest::kMade:
      app.track_target = e;
      file_action(app, FileAction::kRegionTrack, app.sound.chosen.c_str());
      break;
    case AudioRequest::kCopyIn:
      app.track_target = e;
      copy_asset_into_project(app, FileAction::kRegionTrack, track.track.view());
      break;
    case AudioRequest::kClear:
      track.track.clear();
      changed = true;
      break;
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(110.0F);
    changed |= season_combo("##season", *app.project, track.season);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(80.0F);
    changed |= enum_combo("##daynight", track.day_night);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(90.0F);
    changed |= ImGui::SliderFloat("##level", &track.level, 0.0F, 1.0F, "%.2f");
    ImGui::PopID();
    ImGui::PopID();
  }
  return changed;
}

void center_view_on(App& app, Entity e)
{
  const Registry& reg = app.level->registry;
  if (!reg.valid(e) or !reg.all_of<Position>(e))
  {
    return;
  }
  const Position p = reg.get<Position>(e);
  const Extent* ext = reg.try_get<Extent>(e);
  app.view.center = true;
  app.view.center_x = p.x + (ext != nullptr ? ext->width * 0.5F : 0.0F);
  app.view.center_y = p.y + (ext != nullptr ? ext->height * 0.5F : 0.0F);
  app.entity = e;
}

namespace
{

/// A region's own fields: biome, acoustics and ambient tracks (the Selected section and the window)
/**
 * @brief The marker's type, picked from the project's list or typed and added to it
 *
 * The type is what a game reads a marker FOR -- it says what belongs here, and gft resolves an
 * object's "spawn" against it -- so a typo is a marker that silently places nothing. The combo is
 * what makes that hard: the project's types are offered, the one in hand is offered even where
 * the project has not got it, and typing a new one adds it rather than being refused. A list that
 * refused would stop you placing a marker for something the game gained since.
 */
bool marker_type_field(App& app, Marker& marker)
{
  project::Project& pr = *app.project;
  bool changed = false;
  if (ImGui::BeginCombo("Type", marker.type.empty() ? "(none)" : marker.type.c_str()))
  {
    if (ImGui::Selectable("(none)", marker.type.empty()))
    {
      marker.type.clear();
      changed = true;
    }
    for (std::size_t i = 0; i < pr.marker_types.size(); ++i)
    {
      if (ImGui::Selectable(
            format<96>("%s##markertype%zu", pr.marker_types[i].c_str(), i), marker.type == pr.marker_types[i]))
      {
        marker.type = pr.marker_types[i];
        changed = true;
      }
    }
    // One the project has not listed -- a file brought it in, or it was typed before the list
    // existed -- is still shown as the current value rather than reading as "(none)"
    if (!marker.type.empty() and project::find_marker_type(pr, marker.type.view()) == pr.marker_types.size())
    {
      ImGui::Separator();
      ImGui::TextDisabled("%s (not in the project)", marker.type.c_str());
      ImGui::SameLine();
      if (ImGui::SmallButton("Add##markertype"))
      {
        project::add_marker_type(pr, marker.type.view());
        app.project_modified = true;
      }
    }
    ImGui::EndCombo();
  }
  ImGui::SetItemTooltip("What a game should put here: gft resolves an object's \"spawn\" against it.\n"
                        "Picked from the project's list; type a new one beside it to add one.");

  // Typing one is how the list grows, since which types mean anything is the game's business
  ImGui::SetNextItemWidth(140.0F);
  if (input_text("New type", app.new_marker_type) and !app.new_marker_type.empty())
  {
    marker.type = app.new_marker_type;
    project::add_marker_type(pr, app.new_marker_type.view());
    app.new_marker_type.clear();
    app.project_modified = true;
    changed = true;
  }
  ImGui::SetItemTooltip("Enter a type to give this marker and add it to the project's list.");
  return changed;
}

/**
 * @brief The weather pattern a region follows, as a combo over the project's patterns
 *
 * A combo and not a text box, for the reason the portal destination fields are: a typed name is
 * indistinguishable from a working one, and a pattern that names nothing is not an error but
 * weather that silently never falls -- which is exactly how gft's own four underlay names have
 * been drawing nothing. A value naming no pattern is still listed, red and disabled, so it can be
 * seen and replaced rather than quietly dropped.
 */
/// The combo over the project's weather patterns, for a region's own field or one season's row
bool region_weather_combo(App& app, const char* label, Name& weather)
{
  bool changed = false;
  const project::Project& p = *app.project;
  // A name that resolves to nothing is kept, drawn red and disabled, so it can be seen and replaced
  // rather than silently dropped -- as a portal's destination is
  const bool dangling =
    !weather.empty() and project::find_weather_pattern(p, weather.view()) == level::kNoWeatherPattern;
  if (dangling)
  {
    ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(230, 90, 90, 255));
  }
  const char* preview = weather.empty() ? "(none)" : weather.c_str();
  if (ImGui::BeginCombo(label, preview))
  {
    if (ImGui::Selectable("(none)", weather.empty()))
    {
      weather.clear();
      changed = true;
    }
    for (const level::WeatherPattern& pattern : p.weather_patterns)
    {
      const bool chosen = weather == pattern.name;
      if (ImGui::Selectable(pattern.name.c_str(), chosen))
      {
        weather = pattern.name;
        changed = true;
      }
    }
    if (dangling)
    {
      ImGui::BeginDisabled();
      ImGui::Selectable(weather.c_str(), true);
      ImGui::EndDisabled();
    }
    ImGui::EndCombo();
  }
  if (dangling)
  {
    ImGui::PopStyleColor();
    ImGui::SetItemTooltip("No weather pattern is called '%s', so nothing falls here", weather.c_str());
  }
  else if (weather.empty())
  {
    ImGui::SetItemTooltip("No weather falls here, which is the ordinary case");
  }
  return changed;
}

/// The seasons of <code>region</code> that follow a different pattern, one row each
bool region_season_weather(App& app, Entity region)
{
  Registry& reg = app.level->registry;
  bool changed = false;
  if (ImGui::SmallButton("Add season"))
  {
    // The first season the region has no row for, so adding twice does not make two rows naming one
    // season -- which the lookup could not resolve
    const project::Project& p = *app.project;
    std::string_view season;
    for (const level::Season& s : p.seasons)
    {
      if (find_region_weather(reg, region, s.name.view()) == kNullEntity)
      {
        season = s.name.view();
        break;
      }
    }
    if (season.empty())
    {
      report(app, Status::error("every season already follows a pattern of its own in this region"));
    }
    else
    {
      create_region_weather(reg, region, season, "");
      changed = true;
    }
  }
  ImGui::SetItemTooltip("Give one season a pattern of its own. Every other season follows the\n"
                        "region's own, above, so one pattern all year stays one field.");
  for (auto [e, weather] : reg.view<RegionWeather>().each())
  {
    if (weather.region != region)
    {
      continue;
    }
    ImGui::PushID("season weather");
    ImGui::PushID(static_cast<int>(entt::to_integral(e)));
    if (delete_button("Stop this season following its own pattern"))
    {
      request_delete(
        app,
        PendingDelete{
          .kind = DeleteKind::kObject,
          .entity = e,
          .what = format<128>("the weather of season '%s'", weather.season.c_str()),
          .detail = "that season will follow the region's own pattern again"});
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(110.0F);
    changed |= season_combo("##season", *app.project, weather.season);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-1.0F);
    changed |= region_weather_combo(app, "##pattern", weather.pattern);
    ImGui::PopID();
    ImGui::PopID();
  }
  return changed;
}

bool region_fields(App& app, Entity e, Region& region)
{
  bool changed = false;
  // A name, not a combo: it names a biome the game defines, which this editor does not know
  changed |= input_text("Biome", region.biome);
  changed |= region_weather_combo(app, "Weather", region.weather);
  ImGui::SetItemTooltip("The pattern this region follows in every season a row below does not name");
  ImGui::SeparatorText("Weather by season");
  changed |= region_season_weather(app, e);
  ImGui::SeparatorText("Acoustics");
  changed |= ImGui::SliderFloat("Delay wet", &region.delay.wet, 0.0F, 1.0F, "%.2f");
  changed |= ImGui::SliderFloat("Delay time (s)", &region.delay.time_s, 0.0F, 2.0F, "%.3f");
  changed |= ImGui::SliderFloat("Delay feedback", &region.delay.feedback, 0.0F, 0.95F, "%.2f");
  changed |= ImGui::SliderFloat("Reverb wet", &region.reverb.wet, 0.0F, 1.0F, "%.2f");
  changed |= ImGui::SliderFloat("Room size", &region.reverb.room_size, 0.0F, 1.0F, "%.2f");
  changed |= ImGui::SliderFloat("Damping", &region.reverb.damping, 0.0F, 1.0F, "%.2f");
  ImGui::SeparatorText("Ambient tracks");
  changed |= region_tracks(app, e);
  return changed;
}

/**
 * @brief The right-click menu of an object's row in the Objects panel
 *
 * Opened at the mouse on the row drawn just before. Every object can be centered on and deleted;
 * a region also opens its properties window and has its rectangle redrawn with the Region tool.
 */
void object_context_menu(App& app, Entity e, const char* kind, const char* name)
{
  if (!ImGui::BeginPopupContextItem())
  {
    return;
  }
  const Registry& reg = app.level->registry;
  ImGui::TextDisabled("%s '%s'", kind, name);
  ImGui::Separator();
  if (ImGui::MenuItem("Center the view on it"))
  {
    center_view_on(app, e);
  }
  if (ImGui::MenuItem("Properties..."))
  {
    app.entity = e;
    app.properties_window = true;
  }
  if (reg.all_of<Region>(e))
  {
    if (ImGui::MenuItem("Draw its rectangle"))
    {
      app.entity = e;
      app.region_redraw = e;
      app.tool = Tool::kRegion;
    }
    ImGui::SetItemTooltip(
      "Switches to the Region tool: the next rectangle dragged over the map becomes this region's.");
  }
  ImGui::Separator();
  if (ImGui::MenuItem("Delete..."))
  {
    request_delete(
      app, PendingDelete{.kind = DeleteKind::kObject, .entity = e, .what = format<128>("%s '%s'", kind, name)});
  }
  ImGui::EndPopup();
}

}  // namespace

/**
 * @brief The properties of whatever is selected, in a window of its own
 *
 * One window for a marker, a portal, a region and a path node, rather than a block under the
 * Objects panel's lists. Those lists are what you pick through, and a block beneath them moves
 * down the panel as they grow and is off the bottom by the time the list is long -- the fields
 * you want are furthest from the row you clicked.
 *
 * It follows the SELECTION rather than holding an object of its own, so clicking down a list
 * walks the properties along with it, and so a path node -- which has no row in that panel at
 * all, only a presence on the canvas -- is reachable the same way as everything else.
 */
namespace
{

/**
 * @brief The static that is a portal's door
 *
 * Doors are named by number as often as not, so they are listed nearest first. Those are the statics of
 * type Portal; any other of the level is found by typing some of its name.
 */
bool door_field(App& app, Portal& portal, Position position, Extent extent)
{
  static FixedString<64> filter;
  const FixedString<192> problem = door_problem(app, portal);
  if (!problem.empty())
  {
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4{0.95F, 0.45F, 0.40F, 1.0F});
  }
  const bool open = ImGui::BeginCombo("Door", portal.door.empty() ? "(none)" : portal.door.c_str());
  if (!problem.empty())
  {
    ImGui::PopStyleColor();
  }
  if (!open)
  {
    if (ImGui::IsItemHovered())
    {
      ImGui::SetTooltip(
        "%s%s",
        problem.empty() ? "" : format<200>("%s\n\n", problem.c_str()),
        "A static of this level that has to be open (Active) for the portal to be\n"
        "gone into. It is shut behind whoever comes out of the portal.");
    }
    return false;
  }
  bool changed = false;
  if (ImGui::IsWindowAppearing())
  {
    filter.clear();
  }
  ImGui::SetNextItemWidth(-1.0F);
  ImGui::InputTextWithHint("##filter", "Any static, by name", filter.data, sizeof(filter.data));
  if (ImGui::Selectable("(none)", portal.door.empty()))
  {
    portal.door.clear();
    changed = true;
  }

  struct Candidate
  {
    float distance;
    std::uint32_t index;
  };
  const project::Project& pr = *app.project;
  const Settings& s = app.level->settings;
  const Position middle = level::arrival_of(position, extent, Portal{});
  memory::Scope scope{app.memory.frame};
  auto found = memory::make_vector<Candidate>(app.memory.frame);
  for (std::size_t i = 0; i < pr.game_objects.size(); ++i)
  {
    const level::GameObject& object = pr.game_objects[i];
    if (
      object.kind != level::GameObjectKind::kStatic or object.level != s.name or
      (filter.empty() ? object.type != "Portal" : !contains_no_case(object.name.view(), filter.view())))
    {
      continue;
    }
    found.push_back(Candidate{
      .distance = std::hypot(
        object.x / static_cast<float>(s.cell_width) - middle.x,
        object.y / static_cast<float>(s.cell_height) - middle.y),
      .index = static_cast<std::uint32_t>(i)});
  }
  std::sort(found.begin(), found.end(), [](const Candidate& a, const Candidate& b) { return a.distance < b.distance; });
  // As many as anyone would read through
  constexpr std::size_t kMostListed = 100;
  for (std::size_t i = 0; i < found.size() and i < kMostListed; ++i)
  {
    const Name& name = pr.game_objects[found[i].index].name;
    ImGui::PushID(static_cast<int>(found[i].index));
    if (ImGui::Selectable(format<128>("%s  (%.0f cells away)", name.c_str(), found[i].distance), portal.door == name))
    {
      portal.door = name;
      changed = true;
    }
    ImGui::PopID();
  }
  if (found.empty())
  {
    ImGui::TextDisabled(filter.empty() ? "No statics of type Portal in this level" : "No static of that name here");
  }
  ImGui::EndCombo();
  return changed;
}

/// Where whoever comes out of a portal is put
bool arrival_fields(const App& app, Portal& portal, Position position, Extent extent)
{
  bool changed = ImGui::DragFloat2("Arrival offset", &portal.arrival_offset.x, 0.05F, -1000.0F, 1000.0F, "%.2f");
  if (ImGui::IsItemHovered())
  {
    ImGui::SetTooltip("Where the player is put on coming out of this portal, in cells from its middle.\n"
                      "Once it is not the middle it can be dragged on the map. If something solid is\n"
                      "in the way there, the game puts them at the nearest place that is clear.");
  }
  if (ImGui::SmallButton("In front"))
  {
    portal.arrival_offset = level::offset_in_front(extent, portal.exit);
    changed = true;
  }
  if (ImGui::IsItemHovered())
  {
    ImGui::SetTooltip("A cell clear of the portal, on the side that \"Exit facing\" faces");
  }
  ImGui::SameLine();
  if (ImGui::SmallButton("In the middle"))
  {
    portal.arrival_offset = Position{};
    changed = true;
  }
  const Position at = level::arrival_of(position, extent, portal);
  const Extents map = app.level->settings.extents;
  if (at.x < 0.0F or at.y < 0.0F or at.x > static_cast<float>(map.width) or at.y > static_cast<float>(map.height))
  {
    ImGui::TextColored(ImVec4{1.0F, 0.75F, 0.3F, 1.0F}, "That is off the map.");
  }
  return changed;
}

}  // namespace

void object_properties_window(App& app)
{
  if (!app.properties_window)
  {
    return;
  }
  Registry& reg = app.level->registry;
  Level& lv = *app.level;
  const Entity e = app.entity;
  bool open = true;
  ImGui::SetNextWindowSize(ImVec2{420, 480}, ImGuiCond_FirstUseEver);
  // The title names what is shown; the ### keeps it one window whatever that is, so it stays
  // where it was docked and sized as the selection moves
  const char* kind = "Nothing selected";
  if (reg.valid(e))
  {
    kind = reg.all_of<Region>(e) ? "Region"
      : reg.all_of<Portal>(e)    ? "Portal"
      : reg.all_of<Marker>(e)    ? "Marker"
      : reg.all_of<PathNode>(e)  ? "Path node"
                                 : "Object";
  }
  const auto* label = reg.valid(e) ? reg.try_get<Label>(e) : nullptr;
  const std::size_t game_object = selected_game_object(app);
  const Name* title = (label != nullptr) ? &label->name : nullptr;
  if (game_object != kNoGameObject)
  {
    static constexpr const char* kKinds[] = {"Object", "Static object", "Light"};
    kind = kKinds[static_cast<std::size_t>(app.project->game_objects[game_object].kind)];
    title = &app.project->game_objects[game_object].name;
  }
  const bool drawn = ImGui::Begin(
    title == nullptr ? format<160>("%s###Object properties", kind)
                     : format<160>("%s '%s'###Object properties", kind, title->c_str()),
    &open);
  // Deliberately not skip_while_busy: that ends the window itself, and the End() below has to run
  // whatever Begin returned, so the two together end this window twice. It only bites with a job in
  // flight and this window really on screen -- Ctrl+S with it open.
  if (drawn and busy(app))
  {
    ImGui::TextDisabled("Working...");
  }
  else if (drawn and game_object != kNoGameObject)
  {
    game_object_fields(app, game_object);
  }
  else if (drawn)
  {
    if (!reg.valid(e))
    {
      ImGui::TextDisabled("Select a marker, portal, region, path node or game object.");
    }
    else
    {
      bool changed = false;
      if (auto* name = reg.try_get<Label>(e); name != nullptr)
      {
        changed |= input_text("Name", name->name);
      }
      if (auto* p = reg.try_get<Position>(e); p != nullptr)
      {
        changed |= ImGui::DragFloat2("Position", &p->x, 0.05F);
      }
      if (auto* ext = reg.try_get<Extent>(e); ext != nullptr)
      {
        changed |= ImGui::DragFloat2("Size", &ext->width, 0.05F, 0.1F, 1000.0F);
      }
      if (ImGui::SmallButton("Center the view on it"))
      {
        center_view_on(app, e);
      }
      if (reg.all_of<Region>(e))
      {
        ImGui::SameLine();
        if (ImGui::SmallButton("Draw its rectangle"))
        {
          app.region_redraw = e;
          app.tool = Tool::kRegion;
        }
      }
      if (auto* portal = reg.try_get<Portal>(e); portal != nullptr)
      {
        changed |= portal_target(app, *portal);
        changed |= enum_combo("Exit facing", portal->exit);
        if (ImGui::IsItemHovered())
        {
          ImGui::SetTooltip("The way the player faces on coming out of this portal");
        }
        changed |= door_field(app, *portal, reg.get<Position>(e), reg.get<Extent>(e));
        changed |= arrival_fields(app, *portal, reg.get<Position>(e), reg.get<Extent>(e));
        changed |= ImGui::Checkbox("Requires interaction", &portal->interact);
        if (ImGui::IsItemHovered())
        {
          ImGui::SetTooltip("Taken by interacting beside it, rather than by stepping into it");
        }
      }
      if (auto* marker = reg.try_get<Marker>(e); marker != nullptr)
      {
        changed |= marker_type_field(app, *marker);
      }
      if (auto* region = reg.try_get<Region>(e); region != nullptr)
      {
        changed |= region_fields(app, e, *region);
      }
      if (auto* node = reg.try_get<PathNode>(e); node != nullptr)
      {
        ImGui::Text("Graph: %s", node->graph < lv.graphs.size() ? lv.graphs[node->graph].name.c_str() : "?");
        changed |= ImGui::DragFloat("Wait (s)", &node->wait, 0.1F, 0.0F, 3600.0F);
        ImGui::SetItemTooltip("How long whoever comes to this node stands there before going on");
        if (ImGui::SmallButton("Route from here"))
        {
          app.route_from = e;
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Clear route"))
        {
          app.route_from = kNullEntity;
        }
        // Edges touching this node
        for (auto [edge_e, edge] : reg.view<PathEdge>().each())
        {
          if (edge.from != e and edge.to != e)
          {
            continue;
          }
          ImGui::PushID(static_cast<int>(edge_e));
          ImGui::SetNextItemWidth(80.0F);
          changed |= ImGui::DragFloat("cost", &edge.cost, 0.05F, 0.01F, 100.0F);
          ImGui::SameLine();
          changed |= ImGui::Checkbox("two-way", &edge.bidirectional);
          ImGui::PopID();
        }
      }
      ImGui::Separator();
      if (ImGui::Button("Delete"))
      {
        if (reg.all_of<PathNode>(e))
        {
          destroy_path_node(reg, e);
        }
        else if (reg.all_of<Region>(e))
        {
          destroy_region(reg, e);
        }
        else
        {
          reg.destroy(e);
        }
        app.entity = kNullEntity;
        changed = true;
      }
      app.modified |= changed;
    }
  }
  ImGui::End();
  if (!open)
  {
    app.properties_window = false;
  }
}

/**
 * @brief Opens one of the Objects panel's lists as a bordered area of its own that scrolls
 *
 * The four lists grow independently -- a level may have two portals and two hundred path nodes,
 * or a region per biome and no markers at all -- and laid out one after another they push each
 * other off the bottom of the panel, so the one you are working in is the one you cannot see.
 * A fixed height each means a list is always where it was, and scrolls within itself.
 *
 * Deliberately resizable (<code>ImGuiChildFlags_ResizeY</code>), because the right height is a
 * fact about the level and not about the editor: the same window serves a map with one marker and
 * one with fifty. ImGui keeps the height it is dragged to in the .ini, per list, so it is set
 * once rather than every session.
 *
 * Always paired with <code>ImGui::EndChild()</code>, whatever it returns.
 */
void begin_object_list(const char* id, const int rows)
{
  ImGui::BeginChild(
    id,
    ImVec2{0.0F, static_cast<float>(rows) * ImGui::GetTextLineHeightWithSpacing()},
    ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeY);
}

void objects_panel(App& app)
{
  if (!ImGui::Begin("Objects & paths", &app.panels.objects))
  {
    ImGui::End();
    return;
  }
  if (skip_while_busy(app))
  {
    return;
  }
  Level& lv = *app.level;
  Registry& reg = lv.registry;
  bool changed = false;

  if (ImGui::CollapsingHeader("Path graphs", ImGuiTreeNodeFlags_DefaultOpen))
  {
    if (ImGui::SmallButton("Add graph"))
    {
      app.graph = add_graph(lv, format<64>("graph_%zu", lv.graphs.size() + 1), GraphKind::kRoad);
      changed = true;
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Import..."))
    {
      open_file_dialog(app, FileAction::kLoadPaths);
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Export..."))
    {
      open_file_dialog(app, FileAction::kSavePaths);
    }
    ImGui::SameLine();
    info_button(
      "paths",
      "Place nodes with the Node tool (N) and join them with the Edge tool (K). Select a node, then \"Route from "
      "here\" to preview routes.\n\nDouble-click any row in this panel for its properties, or right-click it "
      "for more.");
    begin_object_list("##graph_list", 5);
    if (lv.graphs.empty())
    {
      ImGui::TextDisabled("None yet: \"Add graph\" makes one");
    }
    for (std::size_t g = 0; g < lv.graphs.size(); ++g)
    {
      PathGraph& graph = lv.graphs[g];
      // A graph's index and an entity's integral are both small numbers, and the portal and marker
      // rows below push theirs the same way, so the list needs a scope of its own: graph 0 and the
      // entity numbered 0 would otherwise draw their delete buttons under one id
      ImGui::PushID("graphs");
      ImGui::PushID(static_cast<int>(g));
      std::size_t nodes = 0;
      for (auto [e, node] : reg.view<PathNode>().each())
      {
        nodes += (node.graph == g) ? 1 : 0;
      }
      if (delete_button("Delete graph"))
      {
        request_delete(
          app,
          PendingDelete{
            .kind = DeleteKind::kGraph,
            .index = g,
            .what = format<128>("path graph '%s'", graph.name.c_str()),
            .detail = format<256>(
              "Its %zu nodes and their edges are deleted too, and the %zu objects that go along it no longer will.",
              nodes,
              project::count_on_path(*app.project, open_level_name(app).view(), graph.name.view()))});
      }
      ImGui::Checkbox("##vis", &graph.visible);
      ImGui::SameLine();
      changed |= color_edit("##color", graph.color);
      ImGui::SameLine();
      if (ImGui::Selectable(format<128>("%s (%zu nodes)", graph.name.c_str(), nodes), app.graph == g))
      {
        app.graph = static_cast<GraphId>(g);
      }
      ImGui::PopID();
      ImGui::PopID();
    }
    ImGui::EndChild();
    if (app.graph < lv.graphs.size())
    {
      PathGraph& graph = lv.graphs[app.graph];
      const Name name_was = graph.name;
      changed |= input_text("Graph name", graph.name);
      if (ImGui::IsItemActivated())
      {
        app.game_object.graph_was = name_was;
      }
      // Once it is typed, or whatever goes along another would be taken for this one's on the way
      if (
        ImGui::IsItemDeactivatedAfterEdit() and
        project::rename_object_path(
          *app.project, open_level_name(app).view(), app.game_object.graph_was.view(), graph.name.view()) > 0)
      {
        app.project_modified = true;
      }
      changed |= enum_combo("Kind", graph.kind);
      if (ImGui::SmallButton("Delete graph"))
      {
        remove_graph(lv, app.graph);
        app.graph = 0;
        app.entity = kNullEntity;
        app.route_from = kNullEntity;
        changed = true;
      }
    }
  }

  if (ImGui::CollapsingHeader("Regions", ImGuiTreeNodeFlags_DefaultOpen))
  {
    if (ImGui::SmallButton("Add region"))
    {
      // The whole map, because a catch-all covering everything is what a level needs first: the
      // game asks every region in turn and weights it by how near the player is, and its statics
      // have to stand in one
      std::size_t count = 0;
      for ([[maybe_unused]] auto [e, region] : reg.view<Region>().each())
      {
        ++count;
      }
      app.entity = create_region(
        reg,
        format<64>("region_%zu", count + 1),
        Position{0.0F, 0.0F},
        Extent{static_cast<float>(lv.settings.extents.width), static_cast<float>(lv.settings.extents.height)},
        Region{});
      changed = true;
    }
    ImGui::SetItemTooltip("A region covering the whole map: the catch-all a level needs first");
    ImGui::SameLine();
    if (ImGui::SmallButton("Draw a region"))
    {
      app.region_redraw = kNullEntity;
      app.tool = Tool::kRegion;
    }
    ImGui::SetItemTooltip("The Region tool (W): drag a rectangle over the map");
    ImGui::SameLine();
    info_button(
      "regions",
      "A region is a rectangle of the level with a biome, weather, acoustics and ambient tracks. Overlapping is "
      "normal: the game mixes them by proximity.\n\nDouble-click a row for its properties, or right-click it to "
      "center on it, redraw it or delete it.");
    begin_object_list("##region_list", 5);
    if (reg.view<Region>().empty())
    {
      ImGui::TextDisabled("None yet: \"Add region\" or the Region tool (W)");
    }
    for (auto [e, label, region] : reg.view<Label, Region>().each())
    {
      std::size_t tracks = 0;
      for (auto [track_e, track] : reg.view<RegionTrack>().each())
      {
        tracks += (track.region == e) ? 1 : 0;
      }
      ImGui::PushID("regions");
      ImGui::PushID(static_cast<int>(entt::to_integral(e)));
      if (delete_button("Delete region"))
      {
        request_delete(
          app,
          PendingDelete{
            .kind = DeleteKind::kObject,
            .entity = e,
            .what = format<128>("region '%s'", label.name.c_str()),
            .detail = format<256>("Its %zu ambient tracks are deleted too.", tracks)});
      }
      ImGui::PopID();
      ImGui::PopID();
      // Where nobody gets to: what it has is never heard or seen, and nothing else would say so
      const bool off_map = level::is_off_map(lv.settings.extents, reg.get<Position>(e), reg.get<Extent>(e));
      if (off_map)
      {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4{0.95F, 0.45F, 0.40F, 1.0F});
      }
      if (ImGui::Selectable(
            format<128>(
              "%s (%s, %zu tracks)##region%u",
              label.name.c_str(),
              region.biome.empty() ? "no biome" : region.biome.c_str(),
              tracks,
              static_cast<unsigned>(e)),
            app.entity == e,
            ImGuiSelectableFlags_AllowDoubleClick))
      {
        app.entity = e;
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
        {
          app.properties_window = true;
        }
      }
      if (off_map)
      {
        ImGui::PopStyleColor();
        ImGui::SetItemTooltip(
          "It is off the map, so none of its sound is heard and none of its weather falls.\nRight-click it and "
          "choose to draw its rectangle to put it back.");
      }
      object_context_menu(app, e, "region", label.name.c_str());
    }
    ImGui::EndChild();
  }

  if (ImGui::CollapsingHeader("Portals", ImGuiTreeNodeFlags_DefaultOpen))
  {
    begin_object_list("##portal_list", 5);
    if (reg.view<Portal>().empty())
    {
      ImGui::TextDisabled("None yet: the Portal tool (P) places one");
    }
    for (auto [e, label, portal] : reg.view<Label, Portal>().each())
    {
      // The list's name as well as the row's, per the id rule
      ImGui::PushID("portals");
      ImGui::PushID(static_cast<int>(entt::to_integral(e)));
      if (delete_button("Delete portal"))
      {
        request_delete(
          app,
          PendingDelete{
            .kind = DeleteKind::kObject, .entity = e, .what = format<128>("portal '%s'", label.name.c_str())});
      }
      ImGui::PopID();
      ImGui::PopID();
      // A link the project cannot follow is drawn red, with what is missing in the tooltip, so a
      // typo is not indistinguishable from a working link
      const FixedString<192> problem = portal_problem(app, portal);
      if (!problem.empty())
      {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4{0.95F, 0.45F, 0.40F, 1.0F});
      }
      if (ImGui::Selectable(
            (portal.target_level.empty() and portal.target_portal.empty())
              ? format<128>("%s (arrival only)##portal%u", label.name.c_str(), static_cast<unsigned>(e))
              : format<128>(
                  "%s -> %s:%s##portal%u",
                  label.name.c_str(),
                  portal.target_level.empty() ? "(this level)" : portal.target_level.c_str(),
                  portal.target_portal.empty() ? "(none)" : portal.target_portal.c_str(),
                  static_cast<unsigned>(e)),
            app.entity == e,
            ImGuiSelectableFlags_AllowDoubleClick))
      {
        app.entity = e;
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
        {
          app.properties_window = true;
        }
      }
      if (!problem.empty())
      {
        ImGui::PopStyleColor();
        if (ImGui::IsItemHovered())
        {
          ImGui::SetTooltip("%s", problem.c_str());
        }
      }
      object_context_menu(app, e, "portal", label.name.c_str());
    }
    ImGui::EndChild();
  }

  if (ImGui::CollapsingHeader("Markers", ImGuiTreeNodeFlags_DefaultOpen))
  {
    begin_object_list("##marker_list", 5);
    if (reg.view<Marker>().empty())
    {
      ImGui::TextDisabled("None yet: the Marker tool (M) places one");
    }
    for (auto [e, label, marker] : reg.view<Label, Marker>().each())
    {
      ImGui::PushID("markers");
      ImGui::PushID(static_cast<int>(entt::to_integral(e)));
      if (delete_button("Delete marker"))
      {
        request_delete(
          app,
          PendingDelete{
            .kind = DeleteKind::kObject, .entity = e, .what = format<128>("marker '%s'", label.name.c_str())});
      }
      ImGui::PopID();
      ImGui::PopID();
      if (ImGui::Selectable(
            format<128>("%s (%s)##marker%u", label.name.c_str(), marker.type.c_str(), static_cast<unsigned>(e)),
            app.entity == e,
            ImGuiSelectableFlags_AllowDoubleClick))
      {
        app.entity = e;
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
        {
          app.properties_window = true;
        }
      }
      object_context_menu(app, e, "marker", label.name.c_str());
    }
    ImGui::EndChild();
  }

  // The selected object's fields are a window of its own (object_properties_window): a block
  // under these lists moves down the panel as they grow, so by the time a list is long the
  // fields are off the bottom, furthest from the row just clicked. Double-click a row, or take
  // "Properties..." from its context menu.
  app.modified |= changed;
  ImGui::End();
}

// -------------------------------------------------------------------------------------------------
// Mini-preview
// -------------------------------------------------------------------------------------------------

void minimap_panel(App& app)
{
  if (!ImGui::Begin("Mini-preview", &app.panels.minimap))
  {
    ImGui::End();
    return;
  }
  ImGui::SetNextItemWidth(120.0F);
  if (ImGui::SliderInt("Max size", &app.minimap_size, 32, 1024))
  {
    app.minimap_dirty = true;
  }
  ImGui::SameLine();
  if (ImGui::SmallButton("Export..."))
  {
    open_file_dialog(app, FileAction::kExportMinimap);
  }
  ImGui::Checkbox("Objects", &app.export_options.objects);
  ImGui::SameLine();
  ImGui::Checkbox("Overlays", &app.export_options.overlays);
  ImGui::SameLine();
  ImGui::SetNextItemWidth(80.0F);
  ImGui::InputInt("Map export px/cell", &app.export_options.pixels_per_cell);
  app.export_options.pixels_per_cell = std::clamp(app.export_options.pixels_per_cell, 0, 256);
  if (app.minimap_dirty and std::holds_alternative<std::monostate>(app.job))
  {
    memory::Arena& frame = app.memory.frame;
    memory::Scope scope{frame};
    memory::Arena result;
    memory::Arena work;
    memory::push(frame, result, memory::available(frame) / 4, "minimap");
    memory::push(frame, work, "minimap-work");
    render::ComposeOptions options = app.export_options;
    options.season = view_season(app);
    options.tint = app.view.tint;
    image::Image img;
    if (render::minimap(
          *app.project,
          *app.level,
          app.assets.atlases(app.project->tilesets.size()),
          options,
          app.minimap_size,
          result,
          work,
          img)
          .ok)
    {
      upload(app.minimap_texture, img, true);
    }
    memory::pop(frame, work);
    memory::pop(frame, result);
    app.minimap_dirty = false;
  }
  if (app.minimap_texture.valid())
  {
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float s = std::min(avail.x / app.minimap_texture.width, avail.y / app.minimap_texture.height);
    const ImVec2 size{app.minimap_texture.width * std::max(s, 0.1F), app.minimap_texture.height * std::max(s, 0.1F)};
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::Image(texture_id(app.minimap_texture), size);
    // Click to center the viewport
    if (ImGui::IsItemHovered() and ImGui::IsMouseDown(ImGuiMouseButton_Left))
    {
      const auto& e = app.level->settings.extents;
      const ImVec2 m = ImGui::GetIO().MousePos;
      const float cx = (m.x - origin.x) / size.x * e.width;
      const float cy = (m.y - origin.y) / size.y * e.height;
      const float visible_w = 400.0F / app.view.cell_pixels;
      const float visible_h = 300.0F / app.view.cell_pixels;
      app.view.x = cx - visible_w;
      app.view.y = cy - visible_h;
    }
  }
  ImGui::End();
}

// -------------------------------------------------------------------------------------------------
// Log
// -------------------------------------------------------------------------------------------------

void log_panel(App& app)
{
  if (!ImGui::Begin("Log", &app.panels.log))
  {
    ImGui::End();
    return;
  }
  if (ImGui::SmallButton("Clear"))
  {
    clearLogHistory();
  }
  ImGui::SameLine();
  static bool follow = true;
  ImGui::Checkbox("Follow", &follow);
  ImGui::BeginChild("lines", ImVec2{0, 0}, ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
  visitLogHistory([](const LogHistoryLine& line) {
    // Info/debug follow the style's text colors, so the log reads in light and dark styles alike
    ImVec4 color = ImGui::GetStyleColorVec4(ImGuiCol_Text);
    switch (line.severity)
    {
    case LogSeverity::kDebug:
      color = ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
      break;
    case LogSeverity::kWarn:
      color = ImVec4{0.9F, 0.6F, 0.1F, 1.0F};
      break;
    case LogSeverity::kError:
    case LogSeverity::kFatal:
      color = ImVec4{0.9F, 0.3F, 0.25F, 1.0F};
      break;
    default:
      break;
    }
    // Drop the "[LVL] (Severity:file:line) " prefix for display
    const char* text = line.text;
    if (const char* close = std::strstr(text, ") "); close != nullptr and std::strncmp(text, "[LVL]", 5) == 0)
    {
      text = close + 2;
    }
    ImGui::TextColored(color, "%s", text);
  });
  static std::size_t seen = 0;
  if (follow and getLogHistorySequence() != seen)
  {
    ImGui::SetScrollHereY(1.0F);
    seen = getLogHistorySequence();
  }
  ImGui::EndChild();
  ImGui::End();
}

// -------------------------------------------------------------------------------------------------
// UI style
// -------------------------------------------------------------------------------------------------

void style_panel(App& app)
{
  if (!ImGui::Begin("Style", &app.panels.style))
  {
    ImGui::End();
    return;
  }
  static style::Preset preset = style::Preset::kLvl;
  ImGui::SetNextItemWidth(120.0F);
  enum_combo("##preset", preset);
  ImGui::SameLine();
  if (ImGui::Button("Apply preset"))
  {
    style::apply(preset, app.style_reference);
    style::activate(app.style_reference);
  }
  ImGui::SameLine();
  if (ImGui::Button("Revert"))
  {
    style::activate(app.style_reference);
  }
  ImGui::SetNextItemWidth(120.0F);
  ImGui::SliderFloat("Font scale", &ImGui::GetIO().FontGlobalScale, 0.5F, 2.5F, "%.2f");

  if (ImGui::Button("Save as default"))
  {
    file_action(app, FileAction::kSaveStyle, style::default_path());
  }
  ImGui::SameLine();
  if (ImGui::Button("Load default"))
  {
    file_action(app, FileAction::kLoadStyle, style::default_path());
  }
  ImGui::SameLine();
  if (ImGui::Button("Save..."))
  {
    open_file_dialog(app, FileAction::kSaveStyle);
  }
  ImGui::SameLine();
  if (ImGui::Button("Load..."))
  {
    open_file_dialog(app, FileAction::kLoadStyle);
  }
  ImGui::TextDisabled("Default profile: %s (loaded at startup)", style::default_path());
  ImGui::Separator();
  // Dear ImGui's own style editor; its "Revert Ref" restores the reference above
  ImGui::BeginChild("editor");
  ImGui::ShowStyleEditor(&app.style_reference.style);
  ImGui::EndChild();
  ImGui::End();
}

}  // namespace lvl::editor
