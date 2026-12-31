/**
 * @copyright 2026-present Brian Cairl
 *
 * @file generate.cpp
 *
 * Generators (heightmap from layered noise / seed images, iterative water-shedding, WFC), as tabs of
 * the Generate panel. The tile adjacency rules the WFC generator reads have their own window (see
 * adjacency.cpp).
 */

// C++ Standard Library
#include <algorithm>
#include <cmath>

// Dear ImGui
#include <imgui.h>

// LVL
#include "internal.hpp"
#include "lvl/core/logging.hpp"
#include "lvl/core/random.hpp"
#include "lvl/project/game_objects.hpp"
#include "lvl/project/paths.hpp"

namespace lvl::editor
{
namespace
{

using namespace level;

/// How the folder of what a scatter profile stood on the map ends, which is how its copies are told from
/// what was put there by hand
constexpr std::string_view kScattered = " (scattered)";

/// Combo over the layers of one kind; returns false if there are none
bool layer_combo(const char* label, const Level& lv, LayerKind kind, std::size_t& index)
{
  const std::size_t first = find_layer(lv, kind);
  if (first == lv.layers.size())
  {
    ImGui::TextDisabled("(no %s layer)", enum_name(kind).data());
    return false;
  }
  if (index >= lv.layers.size() or lv.layers[index].kind != kind)
  {
    index = first;
  }
  if (ImGui::BeginCombo(label, lv.layers[index].name.c_str()))
  {
    for (std::size_t i = 0; i < lv.layers.size(); ++i)
    {
      if (
        lv.layers[i].kind == kind and
        ImGui::Selectable(format<96>("%s##%zu", lv.layers[i].name.c_str(), i), i == index))
      {
        index = i;
      }
    }
    ImGui::EndCombo();
  }
  return true;
}

void seed_input(App& app)
{
  int seed = static_cast<int>(app.level->settings.seed & 0x7FFFFFFF);
  ImGui::SetNextItemWidth(120.0F);
  if (ImGui::InputInt("Seed", &seed))
  {
    app.level->settings.seed = static_cast<std::uint64_t>(std::max(seed, 0));
    app.modified = true;
  }
  ImGui::SameLine();
  if (ImGui::SmallButton("Randomize"))
  {
    static random::State rng = random::seeded(0xC0FFEE);
    app.level->settings.seed = random::next(rng) & 0x7FFFFFFF;
    app.modified = true;
  }
}

void heightmap_section(App& app)
{
  Level& lv = *app.level;
  Generators& g = app.generators;
  procgen::HeightmapParams& p = g.heightmap;
  if (!layer_combo("Height layer", lv, LayerKind::kHeight, g.height_layer))
  {
    if (ImGui::SmallButton("Add height layer"))
    {
      g.height_layer = add_layer(lv, LayerKind::kHeight, "height");
      invalidate_view(app);
    }
    return;
  }
  for (std::size_t i = 0; i < p.layer_count; ++i)
  {
    procgen::NoiseLayer& n = p.layers[i];
    ImGui::PushID(static_cast<int>(i));
    const bool open =
      ImGui::TreeNodeEx("noise", ImGuiTreeNodeFlags_DefaultOpen, "Noise %zu (%s)", i + 1, enum_name(n.kind).data());
    if (open)
    {
      ImGui::Checkbox("Enabled", &n.enabled);
      ImGui::SameLine();
      ImGui::SetNextItemWidth(100.0F);
      enum_combo("Kind", n.kind);
      if (i > 0)
      {
        ImGui::SameLine();
        ImGui::SetNextItemWidth(100.0F);
        enum_combo("Blend", n.blend);
      }
      ImGui::DragFloat("Frequency", &n.frequency, 0.0005F, 0.0005F, 1.0F, "%.4f");
      ImGui::DragFloat("Amplitude", &n.amplitude, 0.01F, 0.0F, 4.0F);
      ImGui::SliderInt("Octaves", &n.octaves, 1, 10);
      ImGui::DragFloat("Lacunarity", &n.lacunarity, 0.01F, 1.0F, 4.0F);
      ImGui::DragFloat("Gain", &n.gain, 0.01F, 0.0F, 1.0F);
      ImGui::DragFloat2("Offset", &n.offset_x, 1.0F);
      int seed_offset = static_cast<int>(n.seed_offset);
      if (ImGui::InputInt("Seed offset", &seed_offset))
      {
        n.seed_offset = static_cast<std::uint32_t>(std::max(seed_offset, 0));
      }
      if (p.layer_count > 1 and ImGui::SmallButton("Remove noise layer"))
      {
        for (std::size_t k = i; k + 1 < p.layer_count; ++k)
        {
          p.layers[k] = p.layers[k + 1];
        }
        --p.layer_count;
      }
      ImGui::TreePop();
    }
    ImGui::PopID();
  }
  if (p.layer_count < procgen::kMaxNoiseLayers and ImGui::SmallButton("Add noise layer"))
  {
    p.layers[p.layer_count++] = procgen::NoiseLayer{
      .frequency = 0.08F, .amplitude = 0.3F, .seed_offset = static_cast<std::uint32_t>(p.layer_count)};
  }
  ImGui::SeparatorText("Seed image");
  input_text("Image", g.seed_image);
  ImGui::SameLine();
  if (ImGui::SmallButton("...##seed"))
  {
    open_file_dialog(app, FileAction::kSeedImage);
  }
  ImGui::SliderFloat("Image weight", &p.seed_weight, 0.0F, 1.0F);
  ImGui::SameLine();
  ImGui::Checkbox("Invert", &p.seed_invert);
  ImGui::SeparatorText("Shaping");
  ImGui::SliderFloat("Island falloff", &p.falloff, 0.0F, 1.0F);
  ImGui::Checkbox("Normalize", &p.normalize);
  ImGui::SameLine();
  ImGui::SetNextItemWidth(100.0F);
  ImGui::DragFloat("Exponent", &p.exponent, 0.01F, 0.1F, 5.0F);
  seed_input(app);
  if (ImGui::Button("Generate heightmap", ImVec2{-1, 0}))
  {
    start_heightmap(app);
  }
}

void watershed_section(App& app)
{
  Level& lv = *app.level;
  Generators& g = app.generators;
  procgen::WatershedParams& p = g.watershed;
  if (!layer_combo("Height layer##ws", lv, LayerKind::kHeight, g.height_layer))
  {
    return;
  }
  ImGui::SliderInt("Iterations", &p.iterations, 1, 20);
  ImGui::Checkbox("Hydraulic erosion", &p.erode);
  if (p.erode and ImGui::TreeNode("Erosion"))
  {
    int droplets = static_cast<int>(p.erosion.droplets);
    if (ImGui::DragInt("Droplets / iteration", &droplets, 100.0F, 0, 2000000))
    {
      p.erosion.droplets = static_cast<std::uint32_t>(std::max(droplets, 0));
    }
    ImGui::SliderInt("Lifetime", &p.erosion.max_lifetime, 4, 200);
    ImGui::SliderFloat("Inertia", &p.erosion.inertia, 0.0F, 1.0F);
    ImGui::DragFloat("Capacity", &p.erosion.capacity, 0.05F, 0.0F, 32.0F);
    ImGui::SliderFloat("Erosion", &p.erosion.erosion, 0.0F, 1.0F);
    ImGui::SliderFloat("Deposition", &p.erosion.deposition, 0.0F, 1.0F);
    ImGui::SliderFloat("Evaporation", &p.erosion.evaporation, 0.0F, 0.5F);
    ImGui::DragFloat("Gravity", &p.erosion.gravity, 0.05F, 0.0F, 32.0F);
    ImGui::SliderInt("Brush radius", &p.erosion.radius, 1, 6);
    ImGui::TreePop();
  }
  ImGui::DragFloat("Rainfall", &p.rainfall, 0.01F, 0.01F, 100.0F);
  ImGui::DragFloat("River threshold", &p.river_threshold, 1.0F, 1.0F, 100000.0F, "%.0f cells");
  ImGui::DragFloat("River depth", &p.river_depth, 0.001F, 0.0F, 1.0F, "%.3f");
  ImGui::DragFloat("Carve", &p.carve, 0.01F, 0.0F, 4.0F);
  ImGui::DragFloat("River width", &p.river_width, 0.02F, 0.0F, 8.0F, "%.2f cells");
  ImGui::SetItemTooltip("Half-width gained per doubling of flow past the threshold");
  ImGui::DragFloat("Max river width", &p.river_width_max, 0.1F, 0.0F, 64.0F, "%.1f cells");
  ImGui::DragFloat("Bank width", &p.bank_width, 0.05F, 0.0F, 16.0F, "%.2f cells");
  ImGui::SetItemTooltip("How far the river bed tapers into the terrain over its banks");
  ImGui::SliderInt("Channel smoothing", &p.channel_smoothing, 0, 8);
  enum_combo("Depressions", p.mode);
  if (p.mode == procgen::DepressionMode::kFillLakes)
  {
    ImGui::DragFloat("Lake min depth", &p.lake_min_depth, 0.0005F, 0.0F, 1.0F, "%.4f");
  }
  else
  {
    ImGui::DragFloat("Tunnel threshold", &p.tunnel_threshold, 0.005F, 0.0F, 10.0F, "%.3f");
    ImGui::SetItemTooltip("Breach cuts deeper than this become tunnels");
  }
  ImGui::Checkbox("Mark river/lake/tunnel in semantic layer", &g.watershed_semantics);
  seed_input(app);
  if (ImGui::Button("Run water-shedding", ImVec2{-1, 0}))
  {
    start_watershed(app);
  }
}

void wfc_section(App& app)
{
  Level& lv = *app.level;
  Generators& g = app.generators;
  ImGui::Text("Rules: %zu tiles, %zu adjacencies", rule_set(app).wfc.tiles.size(), rule_set(app).wfc.adjacency.size());
  ImGui::SameLine();
  if (ImGui::SmallButton("Edit rules..."))
  {
    app.panels.adjacency = true;
    ImGui::SetWindowFocus("Tile adjacency rules");
  }
  if (ImGui::IsItemHovered())
  {
    ImGui::SetTooltip("Opens the Tile adjacency rules window");
  }
  static std::size_t target = 0;
  if (app.layer < lv.layers.size() and lv.layers[app.layer].kind == LayerKind::kTiles)
  {
    target = app.layer;
  }
  if (!layer_combo("Target tile layer", lv, LayerKind::kTiles, target))
  {
    return;
  }
  if (ImGui::SmallButton("Learn rules from target layer"))
  {
    learn(rule_set(app).wfc, plane<TileGrid>(lv.layers[target]));
    shared_data_modified(app);
  }
  ImGui::SeparatorText("Constraints from layers");
  ImGui::Checkbox("Height bands", &g.wfc_use_height);
  ImGui::SameLine();
  ImGui::Checkbox("Water", &g.wfc_use_water);
  ImGui::SameLine();
  ImGui::Checkbox("Semantics", &g.wfc_use_semantic);
  if (g.wfc_use_water)
  {
    ImGui::DragFloat("Wet above", &g.wfc_water_threshold, 0.0005F, 0.0F, 10.0F, "%.4f");
  }
  ImGui::Checkbox("Keep existing rule tiles", &g.wfc_keep_existing);
  ImGui::SliderInt("Attempts", &g.wfc_attempts, 1, 100);
  if (g.region_w > 0)
  {
    ImGui::Text("Region: %d,%d %dx%d", g.region_x, g.region_y, g.region_w, g.region_h);
    ImGui::SameLine();
    if (ImGui::SmallButton("Whole map"))
    {
      g.region_w = 0;
      g.region_h = 0;
    }
  }
  else
  {
    ImGui::TextDisabled("Region: whole map");
    ImGui::SetItemTooltip("Drag a region with the Select tool to limit it");
  }
  seed_input(app);
  if (ImGui::Button("Generate tiles (WFC)", ImVec2{-1, 0}))
  {
    start_wfc(app, target);
  }
}

/// Combo over every scalar layer (a heightmap, or water depth); returns false if there are none
bool scalar_layer_combo(const char* label, const Level& lv, std::size_t& index)
{
  std::size_t first = lv.layers.size();
  for (std::size_t i = 0; i < lv.layers.size(); ++i)
  {
    first = (first == lv.layers.size() and is_scalar(lv.layers[i].kind)) ? i : first;
  }
  if (first == lv.layers.size())
  {
    ImGui::TextDisabled("(no height or water layer)");
    return false;
  }
  if (index >= lv.layers.size() or !is_scalar(lv.layers[index].kind))
  {
    index = first;
  }
  if (ImGui::BeginCombo(label, lv.layers[index].name.c_str()))
  {
    for (std::size_t i = 0; i < lv.layers.size(); ++i)
    {
      if (
        is_scalar(lv.layers[i].kind) and
        ImGui::Selectable(format<96>("%s##%zu", lv.layers[i].name.c_str(), i), i == index))
      {
        index = i;
      }
    }
    ImGui::EndCombo();
  }
  return true;
}

/// Combo over the semantic catalog
void semantic_combo(const char* label, const project::Project& pr, int& id)
{
  id = std::clamp(id, 0, static_cast<int>(pr.semantics.size()) - 1);
  if (ImGui::BeginCombo(label, pr.semantics[static_cast<std::size_t>(id)].name.c_str()))
  {
    for (std::size_t i = 0; i < pr.semantics.size(); ++i)
    {
      if (pr.semantics[i].retired)
      {
        continue;
      }
      if (ImGui::Selectable(format<96>("%s##%zu", pr.semantics[i].name.c_str(), i), static_cast<int>(i) == id))
      {
        id = static_cast<int>(i);
      }
    }
    ImGui::EndCombo();
  }
}

/**
 * @brief The tiles a fill writes: the palette selection, or else the tile being painted
 *
 * The selection is what the fill scatters, exactly as it is what the paint tool stamps, so the
 * same handful of grass variants serves both.
 */
void fill_tiles(const App& app, memory::Arena& arena, memory::Vector<TileRef>& tiles, memory::Vector<float>& weights)
{
  const TileSelection& selection = app.selection;
  if (selection.count > 0 and selection.tileset < app.project->tilesets.size())
  {
    const auto id = static_cast<TileSetId>(selection.tileset);
    const TileSet& ts = app.project->tilesets[selection.tileset];
    for (const TileIndex tile : selected_tiles(app, arena))
    {
      tiles.push_back(TileRef{id, tile});
      weights.push_back(tile < ts.tiles.size() ? ts.tiles[tile].scatter_weight : 1.0F);
    }
    if (!app.generators.fill_scatter and tiles.size() > 1)
    {
      tiles.resize(1);
      weights.resize(1);
    }
  }
  else if (!app.paint.tile.empty())
  {
    tiles.push_back(app.paint.tile);
    weights.push_back(1.0F);
  }
}

/**
 * @brief The weight rows of the Fill tab: each tile, its share of the scatter, and its weight
 *
 * The weights live on the tiles (<code>TileInfo::scatter_weight</code>), so they are the ones the
 * Tile metadata panel shows and they travel in the tileset; this is only where they are reachable
 * while a fill is being set up. The share is what the weights actually come to, which is the
 * number being chosen.
 */
void fill_weights_section(App& app, const memory::Vector<TileRef>& tiles, const memory::Vector<float>& weights)
{
  TileSet& ts = app.project->tilesets[app.selection.tileset];
  float total = 0.0F;
  for (const float w : weights)
  {
    total += std::max(w, 0.0F);
  }
  const float rows = std::min(static_cast<float>(tiles.size()), 6.0F);
  ImGui::BeginChild(
    "weights", ImVec2{0.0F, rows * (ImGui::GetFrameHeightWithSpacing() + 2.0F)}, ImGuiChildFlags_Border);
  for (std::size_t i = 0; i < tiles.size(); ++i)
  {
    ImGui::PushID(static_cast<int>(i));
    tile_image(app, tiles[i], ImGui::GetFrameHeight());
    ImGui::SameLine();
    const float even = 100.0F / static_cast<float>(tiles.size());
    const float share = (total > 0.0F) ? (std::max(weights[i], 0.0F) / total * 100.0F) : even;
    ImGui::TextDisabled("%5.1f%%", static_cast<double>(share));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(90.0F);
    float weight = weights[i];
    if (ImGui::DragFloat("##weight", &weight, 0.05F, 0.0F, 1000.0F, "%.2f") and tiles[i].tile < ts.tiles.size())
    {
      ts.tiles[tiles[i].tile].scatter_weight = std::max(weight, 0.0F);
      shared_data_modified(app);
    }
    ImGui::PopID();
  }
  ImGui::EndChild();
  if (total <= 0.0F)
  {
    ImGui::TextDisabled("Every weight is zero, so the scatter is even.");
  }
}

void fill_section(App& app)
{
  Level& lv = *app.level;
  const project::Project& pr = *app.project;
  Generators& g = app.generators;
  if (app.layer < lv.layers.size() and lv.layers[app.layer].kind == LayerKind::kTiles)
  {
    g.fill_layer = app.layer;
  }
  if (!layer_combo("Target tile layer", lv, LayerKind::kTiles, g.fill_layer))
  {
    return;
  }

  info_header(
    "Tiles",
    "The palette selection is what fills: pick one tile in the palette, or ctrl+click several to scatter them. "
    "Scattered, each cell picks one of them by its position and the seed, weighted by the tiles' scatter "
    "weights, so filling again writes the same tiles and only the seed moves them.");
  memory::Scope scope{app.memory.frame};
  auto tiles = memory::make_vector<TileRef>(app.memory.frame);
  auto weights = memory::make_vector<float>(app.memory.frame);
  fill_tiles(app, app.memory.frame, tiles, weights);
  if (app.selection.count > 1)
  {
    ImGui::Checkbox("Scatter the selection", &g.fill_scatter);
    if (ImGui::IsItemHovered())
    {
      ImGui::SetTooltip("On: every filled cell takes one of the selected tiles, by its position -- so variants of a "
                        "ground cover scatter and stay put. Off: every cell takes the first selected tile.");
    }
  }
  if (tiles.empty())
  {
    ImGui::TextColored(ImVec4{1.0F, 0.6F, 0.3F, 1.0F}, "No tile to fill with");
  }
  else if (tiles.size() == 1)
  {
    ImGui::Text("Fills with 1 tile");
  }
  else
  {
    ImGui::Text("Scatters %zu tiles", tiles.size());
  }
  if (app.selection.count > 0)
  {
    ImGui::SameLine();
    deselect_all_button(app, "fill");
  }
  if (tiles.size() > 1)
  {
    fill_weights_section(app, tiles, weights);
  }
  else if (app.selection.count > 0)
  {
    selection_preview(app, 24.0F, 2);
  }

  ImGui::SeparatorText("Where");
  ImGui::Checkbox("Height band", &g.fill_use_band);
  if (ImGui::IsItemHovered())
  {
    ImGui::SetTooltip("Fill only where a scalar layer's value falls inside the band");
  }
  if (g.fill_use_band and scalar_layer_combo("Band layer", lv, g.fill_band_layer))
  {
    // The layer's own range, so the numbers mean something whatever the heightmap holds
    const Layer& band = lv.layers[g.fill_band_layer];
    const float lo = std::min(band.range_min, band.range_max);
    const float hi = std::max(band.range_min, band.range_max);
    const float speed = std::max((hi - lo) / 400.0F, 1e-4F);
    ImGui::DragFloatRange2("Low / high", &g.fill_lo, &g.fill_hi, speed, lo, hi, "%.3f", "%.3f");
    ImGui::SameLine();
    if (ImGui::SmallButton("Whole range"))
    {
      g.fill_lo = lo;
      g.fill_hi = hi;
    }
  }
  ImGui::Checkbox("Ground type", &g.fill_use_id);
  if (ImGui::IsItemHovered())
  {
    ImGui::SetTooltip("Fill only where a semantic layer holds one ground type");
  }
  if (g.fill_use_id and layer_combo("Semantic layer", lv, LayerKind::kSemantic, g.fill_id_layer))
  {
    // "##fill" because the checkbox above is labelled "Ground type" too, and two items of one ID in
    // one window is what ImGui raises its "programmer error" popup over
    semantic_combo("Ground type##fill", pr, g.fill_id);
  }
  ImGui::Checkbox("Only empty cells", &g.fill_only_empty);
  if (ImGui::IsItemHovered())
  {
    ImGui::SetTooltip("Leave every cell that already has a tile, so what is drawn survives the fill");
  }
  ImGui::Checkbox("Honour the selected region", &g.fill_region);
  ImGui::SameLine();
  if (g.region_w > 0 and g.fill_region)
  {
    ImGui::Text("(%d,%d %dx%d)", g.region_x, g.region_y, g.region_w, g.region_h);
  }
  else
  {
    ImGui::TextDisabled("(whole map)");
    ImGui::SetItemTooltip("Drag a region with the Select tool to limit it");
  }

  seed_input(app);
  if (ImGui::Button("Fill", ImVec2{-1, 0}) and !tiles.empty())
  {
    apply_fill(app, g.fill_layer, tiles.data(), weights.data(), tiles.size());
  }
  const procgen::FillResult& result = g.fill_result;
  if (result.matched > 0 or result.changed > 0)
  {
    ImGui::TextDisabled("Last fill: %zu cells matched, %zu changed", result.matched, result.changed);
  }
}

/// How large a scatter object's hover preview may grow: on its longer side, and per cell
constexpr float kScatterPreviewExtent = 192.0F;
constexpr float kScatterPreviewCell = 48.0F;

/// Which game objects a profile has stood in the open level, whatever is carried included, and how many
/// stand there; <code>out</code> gets a byte for each of the project's, if it is not null
std::size_t scattered(App& app, std::string_view profile, memory::Vector<std::uint8_t>* out)
{
  const project::Project& pr = *app.project;
  const FixedString<96> group = scatter_group(profile);
  const Name here = open_level_name(app);
  if (out != nullptr)
  {
    out->assign(pr.game_objects.size(), 0);
  }
  std::size_t count = 0;
  for (std::size_t i = 0; i < pr.game_objects.size(); ++i)
  {
    if (pr.game_objects[i].group != group or pr.game_objects[project::root_of(pr, i)].level != here)
    {
      continue;
    }
    // What is being copied is never one of the copies, however it came to be filed with them
    const bool source =
      std::any_of(pr.scatter_objects.begin(), pr.scatter_objects.end(), [&](const project::ScatterObject& o) {
        return o.object == pr.game_objects[i].name and o.kind == pr.game_objects[i].kind;
      });
    if (source)
    {
      continue;
    }
    count += stands_in(pr, i, here) ? 1 : 0;
    if (out != nullptr)
    {
      (*out)[i] = 1;
    }
  }
  return count;
}

/// Removes them; returns how many stood there
std::size_t clear_scattered(App& app, std::string_view profile)
{
  memory::Scope scope{app.memory.frame};
  auto doomed = memory::make_vector<std::uint8_t>(app.memory.frame);
  const std::size_t count = scattered(app, profile, &doomed);
  if (count > 0)
  {
    remove_game_objects(app, doomed);
  }
  return count;
}

/// Whether game object <code>index</code> is something to scatter: not the player, not carried, not itself a copy
bool can_scatter(const project::Project& pr, std::size_t index)
{
  const GameObject& object = pr.game_objects[index];
  return object.type.view() != "Player" and project::carrier_of(pr, index) == kNoGameObject and
    !object.group.view().ends_with(kScattered);
}

/// The name of a scatter entry that is a game object, with what it looks like
void scatter_source_row(App& app, const project::ScatterObject& entry)
{
  const project::Project& pr = *app.project;
  const std::size_t source = project::find_game_object(pr, entry.kind, entry.object.view());
  if (source == kNoGameObject)
  {
    ImGui::TextColored(ImVec4{1.0F, 0.45F, 0.4F, 1.0F}, "%s", entry.object.c_str());
    ImGui::SetItemTooltip("This project has no %s of that name, so it is skipped", enum_name(entry.kind).data());
    return;
  }
  game_object_image(app, pr.game_objects[source], ImGui::GetTextLineHeight());
  ImGui::SameLine();
  ImGui::Text("%s (%s)", entry.object.c_str(), enum_name(entry.kind).data());
  if (ImGui::BeginItemTooltip())
  {
    game_object_image(app, pr.game_objects[source], kScatterPreviewExtent);
    ImGui::EndTooltip();
  }
}

/// Chooses a game object of the project to add to the profile
void scatter_source_picker(App& app)
{
  const project::Project& pr = *app.project;
  Generators& g = app.generators;
  ImGui::SetNextItemWidth(220.0F);
  const bool chosen = project::find_game_object(pr, g.scatter_pick_kind, g.scatter_pick.view()) != kNoGameObject;
  if (ImGui::BeginCombo("##object", chosen ? g.scatter_pick.c_str() : "(a game object)"))
  {
    memory::Scope scope{app.memory.frame};
    auto sources = memory::make_vector<std::size_t>(app.memory.frame);
    // Statics first: scenery is what there is usually a lot of
    for (const GameObjectKind kind : {GameObjectKind::kStatic, GameObjectKind::kObject, GameObjectKind::kLight})
    {
      for (std::size_t i = 0; i < pr.game_objects.size(); ++i)
      {
        if (pr.game_objects[i].kind == kind and can_scatter(pr, i))
        {
          sources.push_back(i);
        }
      }
    }
    if (sources.empty())
    {
      ImGui::TextDisabled("None yet: make one in View > Game objects");
    }
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(sources.size()));
    while (clipper.Step())
    {
      for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row)
      {
        const GameObject& object = pr.game_objects[sources[static_cast<std::size_t>(row)]];
        ImGui::PushID(row);
        game_object_image(app, object, ImGui::GetTextLineHeight());
        ImGui::SameLine();
        if (ImGui::Selectable(format<96>("%s (%s)", object.name.c_str(), enum_name(object.kind).data())))
        {
          g.scatter_pick = object.name;
          g.scatter_pick_kind = object.kind;
        }
        ImGui::PopID();
      }
    }
    ImGui::EndCombo();
  }
  ImGui::SameLine();
  ImGui::BeginDisabled(!chosen);
  if (ImGui::Button("Add the object"))
  {
    scatter_game_object(app, project::find_game_object(pr, g.scatter_pick_kind, g.scatter_pick.view()));
  }
  ImGui::EndDisabled();
}

/**
 * @brief Generate > Scatter: objects dropped over an area, from a saved profile
 *
 * The objects are the tile groups the project's tilesets carry and its game objects, so this tab is
 * where either stops being something placed by hand and becomes what the map is populated with. What the panel
 * edits is a <code>project::ScatterProfile</code>, which lives in the project and is saved with it,
 * so "oaks and pines on grass between these two heights, two cells apart" is written down once.
 *
 * Which layers the band, the ground type and the collision mask are read from stays editor state:
 * a project's levels do not have the same layers in the same order, so a profile that named them
 * would mean different things in different levels.
 */
void scatter_section(App& app)
{
  Level& lv = *app.level;
  project::Project& pr = *app.project;
  Generators& g = app.generators;

  info_header(
    "Profile",
    "A scatter profile remembers the objects it places and the criteria for where they go, and is saved with the "
    "project in a file of its own. A project holds as many as it likes; one is edited and run at a time.");
  if (pr.scatter.empty())
  {
    ImGui::TextDisabled("No scatter profiles yet.");
  }
  else
  {
    // A project holds as many profiles as it likes and one is edited and run at a time, so which
    // one that is comes first
    g.scatter_profile = std::min(g.scatter_profile, pr.scatter.size() - 1);
    if (ImGui::BeginCombo("Profile", pr.scatter[g.scatter_profile].name.c_str()))
    {
      for (std::size_t i = 0; i < pr.scatter.size(); ++i)
      {
        if (ImGui::Selectable(format<96>("%s##%zu", pr.scatter[i].name.c_str(), i), i == g.scatter_profile))
        {
          g.scatter_profile = i;
        }
      }
      ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (delete_button("Remove this scatter profile"))
    {
      request_delete(
        app,
        PendingDelete{
          .kind = DeleteKind::kScatterProfile,
          .index = g.scatter_profile,
          .what = format<128>("scatter profile '%s'", pr.scatter[g.scatter_profile].name.c_str()),
          .detail = "Objects it has already scattered onto the map stay where they are."});
    }
  }
  ImGui::SetNextItemWidth(160.0F);
  input_text("New profile", g.scatter_name);
  ImGui::SameLine();
  ImGui::BeginDisabled(g.scatter_name.empty());
  if (ImGui::SmallButton("Add"))
  {
    const std::size_t added = project::add_scatter(pr, g.scatter_name.view());
    if (added == project::kNoScatterProfile)
    {
      report(app, Status::error("could not add scatter profile '%s'", g.scatter_name.c_str()));
    }
    else
    {
      g.scatter_profile = added;
      g.scatter_name.clear();
      app.project_modified = true;
    }
  }
  ImGui::EndDisabled();
  // Each profile is a file of its own, which the manifest names, so one can be handed to another
  // project the way a tileset or a rule set can
  if (ImGui::SmallButton("Import..."))
  {
    open_file_dialog(app, FileAction::kLoadScatter);
  }
  if (ImGui::IsItemHovered())
  {
    ImGui::SetTooltip("Reads a scatter profile file. It names the profile it holds, so it replaces the one of that "
                      "name or becomes a new one.");
  }
  ImGui::SameLine();
  ImGui::BeginDisabled(pr.scatter.empty());
  if (ImGui::SmallButton("Export..."))
  {
    open_file_dialog(app, FileAction::kSaveScatter);
  }
  ImGui::EndDisabled();
  if (pr.scatter.empty())
  {
    return;
  }
  project::ScatterProfile& profile = pr.scatter[g.scatter_profile];
  if (input_text("Name##scatter", profile.name))
  {
    app.project_modified = true;
  }
  if (ImGui::IsItemDeactivatedAfterEdit())
  {
    // What it stood on the map goes on being its own
    const FixedString<96> now = scatter_group(profile.name.view());
    for (const GameObjectKind kind : {GameObjectKind::kObject, GameObjectKind::kStatic, GameObjectKind::kLight})
    {
      rename_group(app, kind, g.scatter_group_was.view(), now.view(), true);
    }
  }
  if (!ImGui::IsItemActive())
  {
    g.scatter_group_was = scatter_group(profile.name.view());
  }
  if (g.scatter_profile < pr.scatter_files.size() and !pr.scatter_files[g.scatter_profile].empty())
  {
    ImGui::TextDisabled("%s", pr.scatter_files[g.scatter_profile].c_str());
    if (ImGui::IsItemHovered())
    {
      ImGui::SetTooltip("The file this profile is saved in, relative to the project root. Renaming the profile does "
                        "not move it.");
    }
  }

  project::ScatterObject* objects = project::objects_of(pr, profile);
  std::size_t stands = 0;
  for (std::uint32_t i = 0; objects != nullptr and i < profile.count; ++i)
  {
    stands += objects[i].is_game_object() ? 1 : 0;
  }
  // Only tiles go into a layer
  if (
    (stands == 0 or stands < profile.count) and
    !layer_combo("Target tile layer", lv, LayerKind::kTiles, g.scatter_layer) and stands == 0)
  {
    return;
  }

  info_header(
    "Objects",
    "What the profile may place, each with its share of the placements. Each is placed whole or not at all.\n\n"
    "A tile group is drawn into the target layer. A game object -- a tree, a rock, a chest -- has copies of itself "
    "stood on the map, with everything set on it, which the game loads like any other. Where one may go is judged "
    "by the ground it stands on (its collision box), so a canopy can hang over what a trunk may not stand in.\n\n"
    "They overlap neither each other nor the cells the criteria rule out, so a crowded area places fewer than "
    "asked for.");
  float total = 0.0F;
  for (std::uint32_t i = 0; objects != nullptr and i < profile.count; ++i)
  {
    total += std::max(objects[i].weight, 0.0F);
  }
  total = (total > 0.0F) ? total : static_cast<float>(profile.count);
  for (std::uint32_t i = 0; objects != nullptr and i < profile.count; ++i)
  {
    project::ScatterObject& object = objects[i];
    ImGui::PushID(static_cast<int>(i));
    if (delete_button("Remove this object from the profile"))
    {
      request_delete(
        app,
        PendingDelete{
          .kind = DeleteKind::kScatterObject,
          .index = i,
          .owner = g.scatter_profile,
          .what = format<128>(
            "object '%s' of scatter profile '%s'",
            object.is_game_object() ? object.object.c_str() : object.group.c_str(),
            profile.name.c_str())});
    }
    if (object.is_game_object())
    {
      scatter_source_row(app, object);
      ImGui::SameLine();
      ImGui::SetNextItemWidth(90.0F);
      app.project_modified |= ImGui::DragFloat("##weight", &object.weight, 0.05F, 0.0F, 1000.0F, "w %.2f");
      ImGui::SameLine();
      ImGui::TextDisabled("%.0f%%", std::max(object.weight, 0.0F) / total * 100.0F);
      ImGui::PopID();
      continue;
    }
    // A profile outlives the tilesets it was written against, so a name that resolves to nothing is
    // shown rather than dropped -- the same way a dangling portal is
    const std::size_t set = project::find_tileset(pr, object.tileset.view());
    const GroupId group = (set >= pr.tilesets.size()) ? kNoGroup : find_group(pr.tilesets[set], object.group.view());
    if (group == kNoGroup)
    {
      ImGui::TextColored(ImVec4{1.0F, 0.45F, 0.4F, 1.0F}, "%s / %s", object.tileset.c_str(), object.group.c_str());
      if (ImGui::IsItemHovered())
      {
        ImGui::SetTooltip("No tileset of that name has a group of that name, so this object is skipped");
      }
    }
    else
    {
      const TileGroup& g_ref = pr.tilesets[set].groups[group];
      // The folder it is filed under, so two groups of similar name are told apart in the list
      ImGui::Text(
        "%s / %s%s%s (%d x %d)",
        object.tileset.c_str(),
        g_ref.folder.empty() ? "" : g_ref.folder.c_str(),
        g_ref.folder.empty() ? "" : "/",
        object.group.c_str(),
        g_ref.size.width,
        g_ref.size.height);
      // A name says little about what will land on the map, so hovering the row shows the object
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip) and ImGui::BeginTooltip())
      {
        if (!group_image(app, set, g_ref, kScatterPreviewExtent, kScatterPreviewCell))
        {
          ImGui::TextDisabled("The tileset's atlas is not loaded");
        }
        ImGui::EndTooltip();
      }
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(90.0F);
    if (ImGui::DragFloat("##weight", &object.weight, 0.05F, 0.0F, 1000.0F, "w %.2f"))
    {
      app.project_modified = true;
    }
    ImGui::SameLine();
    const float share = (total > 0.0F) ? std::max(object.weight, 0.0F) / total : 0.0F;
    ImGui::TextDisabled("%.0f%%", share * 100.0F);
    ImGui::PopID();
  }
  if (profile.count == 0)
  {
    ImGui::TextColored(ImVec4{1.0F, 0.6F, 0.3F, 1.0F}, "No objects yet");
  }
  // Added from the open tileset's groups, which is where they are made (Tilesets > Tile groups)
  const TileSet* tileset = (app.tileset < pr.tilesets.size()) ? &pr.tilesets[app.tileset] : nullptr;
  if (tileset == nullptr or tileset->groups.empty())
  {
    ImGui::TextDisabled("Make a group in Tilesets > Tile groups to scatter it.");
  }
  else
  {
    static int choice = 0;
    choice = std::clamp(choice, 0, static_cast<int>(tileset->groups.size()) - 1);
    ImGui::SetNextItemWidth(220.0F);
    // The same folder tree the Tilesets panel lists them in, so a tileset with a hundred groups is
    // picked through rather than scrolled
    if (ImGui::BeginCombo("##group", tileset->groups[static_cast<std::size_t>(choice)].name.c_str()))
    {
      memory::Scope tree_scope{app.memory.frame};
      const auto order = group_order(*tileset, app.memory.frame);
      group_tree(*tileset, order.data(), order.size(), 0, [&app, tileset](GroupId id) {
        if (ImGui::Selectable(
              format<96>("%s##pick%u", tileset->groups[id].name.c_str(), static_cast<unsigned>(id)),
              static_cast<int>(id) == choice))
        {
          choice = static_cast<int>(id);
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip) and ImGui::BeginTooltip())
        {
          if (!group_image(app, app.tileset, tileset->groups[id], kScatterPreviewExtent, kScatterPreviewCell))
          {
            ImGui::TextDisabled("The tileset's atlas is not loaded");
          }
          ImGui::EndTooltip();
        }
      });
      ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (ImGui::Button("Add the group"))
    {
      const project::ScatterObject object{
        .tileset = tileset->name, .group = tileset->groups[static_cast<std::size_t>(choice)].name, .weight = 1.0F};
      if (!project::add_scatter_object(pr, g.scatter_profile, object))
      {
        report(app, Status::error("the scatter profiles are full"));
      }
      else
      {
        app.project_modified = true;
      }
    }
  }

  scatter_source_picker(app);

  project::ScatterSettings& st = profile.settings;
  bool changed = false;

  ImGui::SeparatorText("How many");
  ImGui::SetNextItemWidth(120.0F);
  changed |= ImGui::DragInt("Objects", &st.count, 0.5F, 1, 100000);
  ImGui::SameLine();
  ImGui::SetNextItemWidth(120.0F);
  changed |= ImGui::DragInt("Spacing", &st.spacing, 0.1F, 0, 64);
  if (ImGui::IsItemHovered())
  {
    ImGui::SetTooltip("Cells of clearance kept between placements; 0 lets two objects touch");
  }
  ImGui::SetNextItemWidth(120.0F);
  changed |= ImGui::DragInt("Tries each", &st.attempts, 0.5F, 1, 4096);
  if (ImGui::IsItemHovered())
  {
    ImGui::SetTooltip("Candidate positions tried per object before it is given up on, which is what "
                      "ends the run when the area has no room left");
  }
  st.count = std::max(st.count, 1);
  st.spacing = std::clamp(st.spacing, 0, 64);
  st.attempts = std::clamp(st.attempts, 1, 4096);

  ImGui::SeparatorText("Where");
  changed |= ImGui::Checkbox("Height band", &st.use_band);
  if (ImGui::IsItemHovered())
  {
    ImGui::SetTooltip("Place only where every cell of the object falls inside a scalar layer's band");
  }
  if (st.use_band and scalar_layer_combo("Band layer##scatter", lv, g.scatter_band_layer))
  {
    const Layer& band = lv.layers[g.scatter_band_layer];
    const float lo = std::min(band.range_min, band.range_max);
    const float hi = std::max(band.range_min, band.range_max);
    const float speed = std::max((hi - lo) / 400.0F, 1e-4F);
    changed |= ImGui::DragFloatRange2("Low / high##scatter", &st.lo, &st.hi, speed, lo, hi, "%.3f", "%.3f");
  }
  changed |= ImGui::Checkbox("Ground type", &st.use_semantic);
  if (st.use_semantic and layer_combo("Semantic layer##scatter", lv, LayerKind::kSemantic, g.scatter_id_layer))
  {
    int id = static_cast<int>(st.semantic);
    semantic_combo("Ground type##scatter", pr, id);
    changed |= (static_cast<SemanticId>(id) != st.semantic);
    st.semantic = static_cast<SemanticId>(id);
  }
  changed |= ImGui::Checkbox("Height level", &st.use_level);
  if (ImGui::IsItemHovered())
  {
    ImGui::SetTooltip("Place only where every cell of the object is on one terrace of a level layer (the one "
                      "Generate > Height steps cuts), so nothing is placed straddling a cliff");
  }
  if (st.use_level)
  {
    if (layer_combo("Level layer##scatter", lv, LayerKind::kLevel, g.scatter_level_layer))
    {
      ImGui::SetNextItemWidth(120.0F);
      constexpr std::uint16_t kLowest = 0;
      changed |= ImGui::DragScalar("Level##scatter", ImGuiDataType_U16, &st.level, 0.05F, &kLowest, nullptr);
      // A level no cell is at places nothing, which looks exactly like a scatter that is broken
      const IdGrid& levels = plane<IdGrid>(lv.layers[g.scatter_level_layer]);
      if (std::find(levels.values.begin(), levels.values.end(), st.level) == levels.values.end())
      {
        ImGui::SameLine();
        ImGui::TextColored(ImVec4{1.0F, 0.6F, 0.3F, 1.0F}, "no cell is at this level");
      }
    }
    else
    {
      ImGui::TextColored(ImVec4{1.0F, 0.6F, 0.3F, 1.0F}, "(no level layer; the scatter will refuse to run)");
    }
  }
  changed |= ImGui::Checkbox("Clear of the collision mask", &st.use_collision);
  if (ImGui::IsItemHovered())
  {
    ImGui::SetTooltip("Place nothing over a cell the collision layer marks solid, so objects do not "
                      "land in walls or water the level already blocks");
  }
  if (st.use_collision and !layer_combo("Collision layer", lv, LayerKind::kCollision, g.scatter_collision_layer))
  {
    ImGui::TextDisabled("(no collision layer; the test is skipped)");
  }
  changed |= ImGui::Checkbox("Only empty cells##scatter", &st.only_empty);
  if (ImGui::IsItemHovered())
  {
    ImGui::SetTooltip(
      "Place tiles only where every cell of the group has none yet, so what is drawn survives. Game objects draw over "
      "nothing, so they are not held to this.");
  }
  if (stands > 0)
  {
    changed |= ImGui::Checkbox("Off the grid", &st.jitter);
    ImGui::SetItemTooltip("Stand game objects anywhere in the cells they take up rather than in the middle, which "
                          "keeps a wood from looking planted in rows");
  }
  changed |= ImGui::Checkbox("Honour the selected region##scatter", &st.region);
  ImGui::SameLine();
  if (g.region_w > 0 and st.region)
  {
    ImGui::Text("(%d,%d %dx%d)", g.region_x, g.region_y, g.region_w, g.region_h);
  }
  else
  {
    ImGui::TextDisabled("(whole map)");
    ImGui::SetItemTooltip("Drag a region with the Select tool to limit it");
  }
  app.project_modified = app.project_modified or changed;

  seed_input(app);
  const std::size_t standing = scattered(app, profile.name.view(), nullptr);
  if (stands > 0 or standing > 0)
  {
    ImGui::Checkbox("Replace what it stood here before", &g.scatter_replace);
    ImGui::SetItemTooltip(
      "Takes away the game objects filed in '%s' in this level first, so that running it again moves them about "
      "instead of adding more. Move one to another folder to keep it.",
      scatter_group(profile.name.view()).c_str());
    ImGui::BeginDisabled(standing == 0);
    if (ImGui::Button(format<64>("Take away the %zu it stood here###clear", standing)))
    {
      clear_scattered(app, profile.name.view());
    }
    ImGui::EndDisabled();
  }
  if (ImGui::Button("Scatter", ImVec2{-1, 0}))
  {
    apply_scatter(app);
  }
  const procgen::ScatterResult& result = g.scatter_result;
  if (result.placed > 0 or result.unplaced > 0 or result.rejected > 0)
  {
    ImGui::TextDisabled(
      "Last scatter: %zu placed (%zu cells), %zu with no room, %zu positions refused",
      result.placed,
      result.cells,
      result.unplaced,
      result.rejected);
    if (g.scatter_stood > 0)
    {
      ImGui::TextDisabled("%zu of them game objects, in place of %zu", g.scatter_stood, g.scatter_replaced);
    }
  }
}

/**
 * @brief Generate > Height steps: the heightmap cut into levels, and the cliffs between them drawn
 *
 * Two passes, run by two buttons, because the first is the one that matters: the levels are what
 * the game is given, and the tiles are this editor showing what it will draw from them. Recutting
 * the levels redraws the tiles too unless that is turned off, since leaving the two out of step is
 * never what is wanted.
 */
void steps_section(App& app)
{
  Level& lv = *app.level;
  Generators& g = app.generators;
  if (rule_set(app).steps.terrains.empty())
  {
    ImGui::TextDisabled("No step terrains yet.");
    if (ImGui::SmallButton("Edit rules..."))
    {
      app.panels.adjacency = true;
      app.rules_mode = RulesMode::kSteps;
      ImGui::SetWindowFocus("Tile adjacency rules");
    }
    ImGui::SetItemTooltip("Opens the Height steps tab of the Tile adjacency rules window");
    return;
  }
  ImGui::Text("%zu step terrain(s)", rule_set(app).steps.terrains.size());
  ImGui::SameLine();
  if (ImGui::SmallButton("Edit rules..."))
  {
    app.panels.adjacency = true;
    app.rules_mode = RulesMode::kSteps;
    ImGui::SetWindowFocus("Tile adjacency rules");
  }

  ImGui::SeparatorText("Levels");
  const bool has_height = layer_combo("Heightmap", lv, LayerKind::kHeight, g.step_height_layer);
  const bool has_levels = layer_combo("Level layer", lv, LayerKind::kLevel, g.step_level_layer);
  if (!has_levels)
  {
    if (ImGui::Button("Add a level layer", ImVec2{-1, 0}))
    {
      g.step_level_layer = add_layer(lv, LayerKind::kLevel, "levels");
      app.modified = true;
    }
    return;
  }
  if (!has_height)
  {
    ImGui::TextDisabled("Without a heightmap the levels can only be drawn by hand.");
  }
  int mode = static_cast<int>(g.terrace.mode);
  ImGui::SetNextItemWidth(160.0F);
  if (ImGui::Combo("Cut by", &mode, "Number of levels\0Height per level\0"))
  {
    g.terrace.mode = static_cast<procgen::TerraceMode>(mode);
  }
  if (g.terrace.mode == procgen::TerraceMode::kCount)
  {
    ImGui::SetNextItemWidth(160.0F);
    ImGui::SliderInt("Levels", &g.terrace.levels, 1, 32);
    if (ImGui::IsItemHovered())
    {
      ImGui::SetTooltip("The height range is cut into this many bands of equal height");
    }
  }
  else
  {
    ImGui::SetNextItemWidth(160.0F);
    ImGui::DragFloat("Height per level", &g.terrace.rate, 0.002F, 0.001F, 100.0F, "%.3f");
    if (ImGui::IsItemHovered())
    {
      ImGui::SetTooltip("Each band is this tall, so a steeper map simply gets more of them");
    }
  }
  ImGui::SetNextItemWidth(160.0F);
  ImGui::SliderFloat("Skew", &g.terrace.skew, 0.25F, 2.0F, "%.2f");
  if (ImGui::IsItemHovered())
  {
    ImGui::SetTooltip("How tall each band is against the one below it.\n"
                      "1: every band the same. Below 1: each one thinner than the last, so the ground is cut\n"
                      "finely towards the top and coarsely at the bottom. Above 1: the other way round.");
  }
  ImGui::SameLine();
  if (ImGui::SmallButton("Even"))
  {
    g.terrace.skew = 1.0F;
  }
  ImGui::SetNextItemWidth(160.0F);
  ImGui::DragInt("Level ceiling", &g.terrace.max_level, 1.0F, 1, 255);
  if (ImGui::IsItemHovered())
  {
    ImGui::SetTooltip("Levels are held down to this, so one stray peak cannot run the count up");
  }
  ImGui::Checkbox("Tidy the levels", &g.step_tidy);
  if (ImGui::IsItemHovered())
  {
    ImGui::SetTooltip("Squares the terraces off so every one of them is a shape the step tiles can draw.\n"
                      "Without it a terraced heightmap is full of one-cell spurs and 45-degree edges,\n"
                      "and gft's table has no tile for any of those -- they come out flat.");
  }
  if (g.step_tidy)
  {
    ImGui::Indent();
    ImGui::SetNextItemWidth(160.0F);
    ImGui::SliderInt("Narrowest feature", &g.tidy.min_feature, 1, 6);
    if (ImGui::IsItemHovered())
    {
      ImGui::SetTooltip("Terraces and holes narrower than this are smoothed away. 1 leaves the smoothing off "
                        "and only squares off what has no tile.");
    }
    ImGui::Checkbox("Shave spurs", &g.tidy.remove_spurs);
    ImGui::SameLine();
    ImGui::Checkbox("Fill notches", &g.tidy.fill_notches);
    ImGui::SameLine();
    ImGui::Checkbox("Square off", &g.tidy.square_corners);
    if (ImGui::IsItemHovered())
    {
      ImGui::SetTooltip("The one that matters: it grows a terrace until every cell of it is a shape the table "
                        "has a tile for. Turning it off will leave cells flat that should be cliffs.");
    }
    ImGui::Checkbox("Terrace ledges", &g.tidy.terrace_ledge);
    if (ImGui::IsItemHovered())
    {
      ImGui::SetTooltip("Holds open the band between one terrace and the next, to the narrowest feature above, by "
                        "widening the lower one -- so a hill steps back as it rises and no cliff is drawn hard "
                        "against the one above it.");
    }
    ImGui::Unindent();
  }
  ImGui::Checkbox("Redraw the tiles too", &g.step_tile_after_terrace);
  if (ImGui::IsItemHovered())
  {
    ImGui::SetTooltip("Redraws the step tiles whenever the levels change: after cutting the heightmap,\n"
                      "and after each stroke, fill or rectangle painted onto the level layer by hand");
  }
  ImGui::BeginDisabled(!has_height);
  if (ImGui::Button("Cut the heightmap into levels", ImVec2{-1, 0}))
  {
    apply_terrace(app);
  }
  ImGui::EndDisabled();
  if (g.terrace_result.rate > 0.0F)
  {
    ImGui::TextDisabled(
      "Last cut: %d level(s), %.4f tall at the bottom and %.4f at the top, %zu cell(s) moved",
      g.terrace_result.top + 1,
      static_cast<double>(g.terrace_result.rate),
      static_cast<double>(g.terrace_result.top_rate),
      g.terrace_result.changed);
    if (g.step_tidy)
    {
      ImGui::TextDisabled("Tidying moved %zu more over %d round(s)", g.tidy_result.changed, g.tidy_result.passes);
      if (!g.tidy_result.stable)
      {
        ImGui::TextColored(ImVec4{1.0F, 0.6F, 0.3F, 1.0F}, "The tidy did not settle; raise the rounds");
      }
    }
  }

  ImGui::SeparatorText("Tiles and collision");
  // A layer per height level, not per terrain: the terrain only says which tiles a level is drawn
  // in, and one terrain covering every level is the ordinary case
  const int levels = step_level_count(lv, g.step_level_layer);
  std::size_t missing_layers = 0;
  for (int k = 0; k < levels; ++k)
  {
    missing_layers += (step_layer_of(lv, k) < lv.layers.size()) ? 0U : 1U;
  }
  if (levels <= 1)
  {
    ImGui::TextColored(
      ImVec4{1.0F, 0.6F, 0.3F, 1.0F}, "The level layer holds one level, so there are no steps to draw");
    ImGui::SetItemTooltip("Cut the heightmap into levels above. A flat or empty heightmap gives one level.");
  }
  else
  {
    ImGui::TextDisabled("%d level(s), one tile layer each, stacked lowest first.", levels);
  }
  for (int k = 0; k < levels; ++k)
  {
    const std::size_t at = step_layer_of(lv, k);
    const level::StepTerrainId id = level::step_terrain_at(rule_set(app).steps, k);
    const char* art = (id == level::kNoStepTerrain) ? "no terrain" : rule_set(app).steps.terrains[id].name.c_str();
    if (at < lv.layers.size())
    {
      ImGui::BulletText("level %d -> layer '%s', drawn as %s", k, lv.layers[at].name.c_str(), art);
    }
    else
    {
      ImGui::Bullet();
      ImGui::TextColored(ImVec4{1.0F, 0.6F, 0.3F, 1.0F}, "level %d has no layer", k);
    }
  }
  if (missing_layers > 0)
  {
    if (ImGui::Button(format<64>("Add the %zu missing layer(s)", missing_layers), ImVec2{-1, 0}))
    {
      add_step_layers(app);
    }
    if (ImGui::IsItemHovered())
    {
      ImGui::SetTooltip("Adds a tile layer for each height level that has none, lowest first");
    }
  }
  int collision = static_cast<int>(g.step_collision);
  ImGui::SetNextItemWidth(220.0F);
  if (ImGui::Combo("Block steps", &collision, "Don't touch collision\0Below the step\0Above the step\0"))
  {
    g.step_collision = static_cast<procgen::StepCollision>(collision);
  }
  if (ImGui::IsItemHovered())
  {
    ImGui::SetTooltip("Marks the cells on one side of every cliff solid, so it cannot be walked through.\n"
                      "This stays one flat mask over the whole map, whatever the tiles are spread over.\n"
                      "Below: the foot of the cliff, which leaves the ground on top walkable.\n"
                      "Above: its edge. Either way the mark is cleared again where the cliff has gone.");
  }
  bool has_collision = true;
  if (g.step_collision != procgen::StepCollision::kNone)
  {
    has_collision = layer_combo("Collision layer", lv, LayerKind::kCollision, g.step_collision_layer);
  }
  ImGui::BeginDisabled(!has_collision or levels <= 0 or missing_layers == static_cast<std::size_t>(levels));
  if (ImGui::Button("Draw the steps", ImVec2{-1, 0}))
  {
    apply_steps(app);
  }
  ImGui::EndDisabled();
  const procgen::StepFillResult& r = g.step_result;
  if (r.tiled > 0 or r.untermed > 0 or r.missing > 0)
  {
    ImGui::TextDisabled("Last draw: %zu tiled, %zu changed, %zu blocked", r.tiled, r.changed, r.blocked);
    if (r.untermed > 0)
    {
      ImGui::TextColored(ImVec4{1.0F, 0.6F, 0.3F, 1.0F}, "%zu cell(s) at a level no terrain covers", r.untermed);
    }
    if (r.missing > 0)
    {
      ImGui::TextColored(
        ImVec4{1.0F, 0.6F, 0.3F, 1.0F}, "%zu cell(s) whose terrain has no tile for the shape", r.missing);
    }
    if (r.unexpressed > 0)
    {
      ImGui::TextColored(
        ImVec4{1.0F, 0.6F, 0.3F, 1.0F}, "%zu cell(s) drawn flat: no tile exists for their shape", r.unexpressed);
      if (ImGui::IsItemHovered())
      {
        ImGui::SetTooltip("One-cell spurs or 45-degree edges in the levels. Tidy the levels to square them off.");
      }
    }
    if (r.pinched > 0)
    {
      ImGui::TextColored(
        ImVec4{1.0F, 0.6F, 0.3F, 1.0F}, "%zu cell(s) where a terrace is hard against the one above", r.pinched);
      if (ImGui::IsItemHovered())
      {
        ImGui::SetTooltip("The band between the two has pinched out, so their cliffs are drawn against each other "
                          "with nowhere for the upper one's border to go. Tidy the levels with \"Terrace ledges\" "
                          "on to step the hill back.");
      }
    }
  }
}

}  // namespace

Name step_layer_name(int level) { return Name{format<32>("step %d", level)}; }

std::size_t step_layer_of(const Level& level, int height_level)
{
  const Name wanted = step_layer_name(height_level);
  for (std::size_t i = 0; i < level.layers.size(); ++i)
  {
    if (level.layers[i].kind == LayerKind::kTiles and level.layers[i].name == wanted.view())
    {
      return i;
    }
  }
  return level.layers.size();
}

int step_level_count(const Level& level, std::size_t level_layer)
{
  if (level_layer >= level.layers.size() or level.layers[level_layer].kind != LayerKind::kLevel)
  {
    return 0;
  }
  int top = 0;
  for (const std::uint16_t v : plane<IdGrid>(level.layers[level_layer]).values)
  {
    top = std::max(top, static_cast<int>(v));
  }
  return top + 1;
}

void add_step_layers(App& app)
{
  Level& lv = *app.level;
  // One per height level, lowest first, so they stack the way they are drawn: each cliff tile is
  // transparent where the terrace below shows through it
  const int levels = step_level_count(lv, app.generators.step_level_layer);
  for (int k = 0; k < levels; ++k)
  {
    if (step_layer_of(lv, k) < lv.layers.size())
    {
      continue;
    }
    const std::size_t at = add_layer(lv, LayerKind::kTiles, step_layer_name(k).view());
    LVL_LOG_INFO() << "Added step layer '" << lv.layers[at].name.view() << '\'';
    app.modified = true;
  }
}

void apply_terrace(App& app)
{
  Level& lv = *app.level;
  Generators& g = app.generators;
  if (g.step_height_layer >= lv.layers.size() or g.step_level_layer >= lv.layers.size())
  {
    return;
  }
  app.undo.snapshot(lv, g.step_level_layer, "Cut levels");
  auto& levels = plane<IdGrid>(lv.layers[g.step_level_layer]);
  g.terrace_result = procgen::terrace(plane<ScalarGrid>(lv.layers[g.step_height_layer]), g.terrace, levels);
  g.tidy_result = procgen::TidyResult{};
  if (g.step_tidy)
  {
    g.tidy_result = procgen::tidy_levels(levels, g.tidy, app.memory.frame);
    LVL_LOG_INFO() << "Tidy: " << g.tidy_result.changed << " cell(s) moved over " << g.tidy_result.passes << " round(s)"
                   << (g.tidy_result.stable ? "" : " (not settled)");
  }
  invalidate_layer(app, g.step_level_layer);
  app.modified = app.modified or (g.terrace_result.changed > 0);
  LVL_LOG_INFO() << "Terrace: " << (g.terrace_result.top + 1) << " level(s), " << g.terrace_result.changed
                 << " cell(s) moved";
  if (g.step_tile_after_terrace)
  {
    // The levels decide how many layers are wanted, so they can only be added once the levels
    // exist -- which is here, and doing it now saves cutting the levels and seeing nothing drawn
    add_step_layers(app);
    apply_steps(app);
  }
}

void apply_steps(App& app)
{
  Level& lv = *app.level;
  Generators& g = app.generators;
  if (g.step_level_layer >= lv.layers.size() or rule_set(app).steps.terrains.empty())
  {
    return;
  }
  const bool block = (g.step_collision != procgen::StepCollision::kNone) and
    (g.step_collision_layer < lv.layers.size()) and (lv.layers[g.step_collision_layer].kind == LayerKind::kCollision);

  // One tile layer per height level, found by name. A cliff tile is transparent where the terrace
  // below shows through it, so the terraces cannot share a plane
  const int levels = step_level_count(lv, g.step_level_layer);
  // And the layers of levels there no longer are, which the cells have dropped out of: tile_steps
  // clears a layer no cell reaches, where skipping it would leave the old cliffs standing
  int drawn = levels;
  while (step_layer_of(lv, drawn) < lv.layers.size())
  {
    ++drawn;
  }
  memory::Scope scope{app.memory.frame};
  auto targets = memory::make_vector<TileGrid*>(app.memory.frame, static_cast<std::size_t>(drawn), nullptr);
  for (int k = 0; k < drawn; ++k)
  {
    const std::size_t at = step_layer_of(lv, k);
    if (at >= lv.layers.size())
    {
      continue;
    }
    targets[static_cast<std::size_t>(k)] = &plane<TileGrid>(lv.layers[at]);
    app.undo.snapshot(lv, at, "Draw steps");
  }
  g.step_result = procgen::tile_steps(
    rule_set(app).steps,
    plane<IdGrid>(lv.layers[g.step_level_layer]),
    procgen::StepFillParams{.collision = block ? g.step_collision : procgen::StepCollision::kNone},
    targets.data(),
    targets.size(),
    block ? &plane<MaskGrid>(lv.layers[g.step_collision_layer]) : nullptr);
  for (int k = 0; k < drawn; ++k)
  {
    if (const std::size_t at = step_layer_of(lv, k); at < lv.layers.size())
    {
      invalidate_layer(app, at);
    }
  }
  if (block)
  {
    invalidate_layer(app, g.step_collision_layer);
  }
  app.modified = app.modified or (g.step_result.changed > 0) or (g.step_result.blocked > 0);
  LVL_LOG_INFO() << "Steps: " << g.step_result.tiled << " tiled over " << levels << " level(s), "
                 << g.step_result.changed << " changed, " << g.step_result.blocked << " blocked";
}

void levels_edited(App& app, std::size_t layer)
{
  Level& lv = *app.level;
  Generators& g = app.generators;
  if (layer >= lv.layers.size() or lv.layers[layer].kind != LayerKind::kLevel)
  {
    return;
  }
  // The tab may never have been opened, so it may name no level layer yet: this is the one
  if (g.step_level_layer >= lv.layers.size() or lv.layers[g.step_level_layer].kind != LayerKind::kLevel)
  {
    g.step_level_layer = layer;
  }
  if (g.step_level_layer != layer or !g.step_tile_after_terrace or rule_set(app).steps.terrains.empty())
  {
    return;
  }
  // A level painted above the highest one there was needs a layer to be drawn into
  add_step_layers(app);
  apply_steps(app);
}

void apply_fill(App& app, std::size_t layer, const level::TileRef* tiles, const float* weights, std::size_t count)
{
  Level& lv = *app.level;
  Generators& g = app.generators;
  LVL_ASSERT_LT(layer, lv.layers.size());
  procgen::FillMask mask;
  if (g.fill_use_band and g.fill_band_layer < lv.layers.size() and is_scalar(lv.layers[g.fill_band_layer].kind))
  {
    mask.band = &plane<ScalarGrid>(lv.layers[g.fill_band_layer]);
    mask.lo = std::min(g.fill_lo, g.fill_hi);
    mask.hi = std::max(g.fill_lo, g.fill_hi);
  }
  if (g.fill_use_id and g.fill_id_layer < lv.layers.size() and lv.layers[g.fill_id_layer].kind == LayerKind::kSemantic)
  {
    mask.ids = &plane<IdGrid>(lv.layers[g.fill_id_layer]);
    mask.id = static_cast<std::uint16_t>(std::max(g.fill_id, 0));
  }
  if (g.fill_region and g.region_w > 0 and g.region_h > 0)
  {
    mask.region = procgen::Region{.x = g.region_x, .y = g.region_y, .width = g.region_w, .height = g.region_h};
  }
  mask.only_empty = g.fill_only_empty;
  app.undo.snapshot(lv, layer, "Fill");
  g.fill_result =
    procgen::fill_masked(tiles, weights, count, mask, lv.settings.seed, plane<TileGrid>(lv.layers[layer]));
  if (g.fill_result.changed > 0)
  {
    app.modified = true;
  }
  invalidate_layer(app, layer);
  LVL_LOG_INFO() << "Fill: " << g.fill_result.matched << " cell(s) matched, " << g.fill_result.changed << " changed";
}

namespace
{

/// The rectangle the heightmap tools act over: the select tool's region, or the whole map
procgen::Region shape_region(const App& app)
{
  const Generators& g = app.generators;
  if (g.shape_region and g.region_w > 0 and g.region_h > 0)
  {
    return procgen::Region{.x = g.region_x, .y = g.region_y, .width = g.region_w, .height = g.region_h};
  }
  return procgen::Region{};
}

}  // namespace

void stamp_pyramid(App& app, std::size_t layer)
{
  Level& lv = *app.level;
  Generators& g = app.generators;
  if (layer >= lv.layers.size() or !is_scalar(lv.layers[layer].kind))
  {
    return;
  }
  app.undo.snapshot(lv, layer, "Stamp pyramid");
  g.pyramid_result = procgen::apply_pyramid(g.pyramid, shape_region(app), plane<ScalarGrid>(lv.layers[layer]));
  if (g.pyramid_result.changed > 0)
  {
    app.modified = true;
  }
  invalidate_layer(app, layer);
  LVL_LOG_INFO() << "Pyramid: " << g.pyramid_result.changed << " of " << g.pyramid_result.cells << " cell(s) changed";
}

void smooth_heights(App& app, std::size_t layer)
{
  Level& lv = *app.level;
  Generators& g = app.generators;
  if (layer >= lv.layers.size() or !is_scalar(lv.layers[layer].kind))
  {
    return;
  }
  app.undo.snapshot(lv, layer, "Smooth");
  g.smooth_result =
    procgen::smooth_scalar(g.smooth, shape_region(app), plane<ScalarGrid>(lv.layers[layer]), app.memory.frame);
  if (g.smooth_result.changed > 0)
  {
    app.modified = true;
  }
  invalidate_layer(app, layer);
  LVL_LOG_INFO() << "Smooth: " << g.smooth_result.changed << " of " << g.smooth_result.cells
                 << " cell(s) changed, largest " << g.smooth_result.max_delta;
}

namespace
{

/// A game object being scattered: the entry naming it, the ground it stands on, and where naming is up to
struct Source
{
  const project::ScatterObject* entry = nullptr;
  GroundBox ground;
  level::Extents footprint = {1, 1};
  std::size_t hint = 1;
};

/// How many objects a copy of <code>index</code> makes, what it carries being copied with it
std::size_t size_of_tree(const project::Project& pr, std::size_t index, std::size_t steps = 0)
{
  std::size_t count = 1;
  const GameObject& object = pr.game_objects[index];
  for (std::size_t i = 0; i < object.equipment_count and steps < kMaxEquipment; ++i)
  {
    const std::size_t child = project::find_game_object(pr, GameObjectKind::kObject, object.equipment[i].view());
    count += (child == kNoGameObject) ? 0 : size_of_tree(pr, child, steps + 1);
  }
  return count;
}

/// The cells taken by whatever stands in the open level already
void standing_boxes(App& app, memory::Vector<procgen::Region>& out)
{
  const project::Project& pr = *app.project;
  const Name here = open_level_name(app);
  const float w = static_cast<float>(app.level->settings.cell_width);
  const float h = static_cast<float>(app.level->settings.cell_height);
  out.reserve(pr.game_objects.size());
  for (std::size_t i = 0; i < pr.game_objects.size(); ++i)
  {
    const GameObject& object = pr.game_objects[i];
    if (object.kind == GameObjectKind::kLight or !stands_in(pr, i, here))
    {
      continue;
    }
    const GroundBox box = ground_box(app, object);
    const int x0 = static_cast<int>(std::floor((object.x + box.left) / w));
    const int y0 = static_cast<int>(std::floor((object.y + box.top) / h));
    const int x1 = static_cast<int>(std::ceil((object.x + box.left + box.width) / w));
    const int y1 = static_cast<int>(std::ceil((object.y + box.top + box.height) / h));
    out.push_back(procgen::Region{.x = x0, .y = y0, .width = std::max(x1 - x0, 1), .height = std::max(y1 - y0, 1)});
  }
}

/// Files a copy and what it carries in a folder
void file_tree(project::Project& pr, std::size_t index, const Text& group, std::size_t steps = 0)
{
  pr.game_objects[index].group = group;
  for (std::size_t i = 0; i < pr.game_objects[index].equipment_count and steps < kMaxEquipment; ++i)
  {
    const std::size_t child =
      project::find_game_object(pr, GameObjectKind::kObject, pr.game_objects[index].equipment[i].view());
    if (child != kNoGameObject)
    {
      file_tree(pr, child, group, steps + 1);
    }
  }
}

/// Stands a copy of its source at every placement that is a game object's; returns how many
std::size_t stand_copies(
  App& app,
  const memory::Vector<procgen::ScatterPlacement>& placements,
  memory::Vector<Source>& sources,
  const project::ScatterProfile& profile)
{
  project::Project& pr = *app.project;
  const Settings& s = app.level->settings;
  const Name here = open_level_name(app);
  const Text group = project::intern_text(pr, scatter_group(profile.name.view()).view());
  // One run of numbers of its own, so that where things go does not depend on whether they are nudged
  random::State rng = random::seeded(s.seed ^ 0x6F66662D67726964ULL);
  // Made at once, not grown into
  project::reserve_game_objects(pr, placements.size());
  std::size_t count = 0;
  for (const procgen::ScatterPlacement& at : placements)
  {
    Source& source = sources[at.object];
    if (source.entry == nullptr)
    {
      continue;
    }
    const std::size_t index = project::find_game_object(pr, source.entry->kind, source.entry->object.view());
    std::size_t copy = kNoGameObject;
    if (pr.game_objects[index].equipment_count > 0)
    {
      copy = project::duplicate_game_object(pr, index);
    }
    else
    {
      GameObject object = pr.game_objects[index];
      object.name = project::unique_game_object_name(pr, object.kind, object.name.view(), &source.hint);
      // A marker it starts at is the original's
      object.spawn = {};
      copy = project::add_game_object(pr, object);
    }
    if (copy == kNoGameObject)
    {
      report_full(app);
      break;
    }
    file_tree(pr, copy, group);
    // Its box somewhere in the cells it was given, which it may not fill
    const float spare_x = static_cast<float>(source.footprint.width * s.cell_width) - source.ground.width;
    const float spare_y = static_cast<float>(source.footprint.height * s.cell_height) - source.ground.height;
    const float u = random::unit(rng);
    const float v = random::unit(rng);
    GameObject& object = pr.game_objects[copy];
    object.level = here;
    object.x = std::round(
      static_cast<float>(at.x * s.cell_width) - source.ground.left + spare_x * (profile.settings.jitter ? u : 0.5F));
    object.y = std::round(
      static_cast<float>(at.y * s.cell_height) - source.ground.top + spare_y * (profile.settings.jitter ? v : 0.5F));
    ++count;
  }
  return count;
}

}  // namespace

FixedString<96> scatter_group(std::string_view profile)
{
  // Short enough for a folder's name whatever the profile's is
  FixedString<96> out;
  out.assign(format<96>(
    "%.*s%s",
    static_cast<int>(std::min(profile.size(), kMaxObjectWord - kScattered.size())),
    profile.data(),
    kScattered.data()));
  return out;
}

bool scatter_game_object(App& app, std::size_t index)
{
  project::Project& pr = *app.project;
  Generators& g = app.generators;
  if (index >= pr.game_objects.size() or !can_scatter(pr, index))
  {
    report(app, Status::error("the player, something carried, or a scattered copy is not a thing to scatter"));
    return false;
  }
  if (pr.scatter.empty())
  {
    project::add_scatter(pr, "scatter");
  }
  g.scatter_profile = std::min(g.scatter_profile, pr.scatter.size() - 1);
  const GameObject& object = pr.game_objects[index];
  const project::ScatterProfile& profile = pr.scatter[g.scatter_profile];
  const project::ScatterObject* entries = project::objects_of(pr, profile);
  const bool there =
    entries != nullptr and std::any_of(entries, entries + profile.count, [&object](const project::ScatterObject& o) {
      return o.object == object.name and o.kind == object.kind;
    });
  if (
    !there and
    !project::add_scatter_object(
      pr, g.scatter_profile, project::ScatterObject{.object = object.name, .kind = object.kind}))
  {
    report(app, Status::error("the scatter profiles are full"));
    return false;
  }
  app.project_modified = true;
  app.panels.generate = true;
  g.show_scatter = true;
  ImGui::SetWindowFocus("Generate");
  return true;
}

void apply_scatter(App& app)
{
  Level& lv = *app.level;
  project::Project& pr = *app.project;
  Generators& g = app.generators;
  if (g.scatter_profile >= pr.scatter.size())
  {
    report(app, Status::error("no scatter profile selected"));
    return;
  }
  commit_text_edit(app);
  const project::ScatterProfile& profile = pr.scatter[g.scatter_profile];
  const project::ScatterSettings& st = profile.settings;

  memory::Scope scope{app.memory.frame};
  // The profile names what it places, so that is looked up here; an entry naming something that has gone
  // is dropped, which is what the panel's red row says will happen
  auto objects = memory::make_vector<procgen::ScatterObject>(app.memory.frame);
  auto sources = memory::make_vector<Source>(app.memory.frame);
  const project::ScatterObject* entries = project::objects_of(pr, profile);
  std::size_t dangling = 0;
  std::size_t stands = 0;
  // Most of the project's objects one placement can come to: itself, and what it carries
  std::size_t largest = 1;
  for (std::uint32_t i = 0; entries != nullptr and i < profile.count; ++i)
  {
    if (entries[i].is_game_object())
    {
      const std::size_t source = project::find_game_object(pr, entries[i].kind, entries[i].object.view());
      if (source == kNoGameObject or pr.game_objects[source].type.view() == "Player")
      {
        ++dangling;
        continue;
      }
      const GroundBox box = ground_box(app, pr.game_objects[source]);
      const level::Extents footprint{
        std::max(static_cast<int>(std::ceil(box.width / static_cast<float>(lv.settings.cell_width))), 1),
        std::max(static_cast<int>(std::ceil(box.height / static_cast<float>(lv.settings.cell_height))), 1)};
      objects.push_back(procgen::ScatterObject{.weight = entries[i].weight, .footprint = footprint});
      sources.push_back(Source{&entries[i], box, footprint, 1});
      largest = std::max(largest, size_of_tree(pr, source));
      ++stands;
      continue;
    }
    const std::size_t set = project::find_tileset(pr, entries[i].tileset.view());
    const GroupId group =
      (set >= pr.tilesets.size()) ? kNoGroup : find_group(pr.tilesets[set], entries[i].group.view());
    if (group == kNoGroup)
    {
      ++dangling;
      continue;
    }
    objects.push_back(
      procgen::ScatterObject{.tileset = static_cast<TileSetId>(set), .group = group, .weight = entries[i].weight});
    sources.push_back(Source{});
  }
  if (objects.empty())
  {
    report(app, Status::error("scatter profile '%s' names no object that is still there", profile.name.c_str()));
    return;
  }
  const bool tiles = stands < objects.size();
  if (tiles and (g.scatter_layer >= lv.layers.size() or lv.layers[g.scatter_layer].kind != LayerKind::kTiles))
  {
    report(app, Status::error("no tile layer selected to scatter into"));
    return;
  }

  procgen::ScatterMask mask;
  if (st.use_band and g.scatter_band_layer < lv.layers.size() and is_scalar(lv.layers[g.scatter_band_layer].kind))
  {
    mask.band = &plane<ScalarGrid>(lv.layers[g.scatter_band_layer]);
    mask.lo = std::min(st.lo, st.hi);
    mask.hi = std::max(st.lo, st.hi);
  }
  if (
    st.use_semantic and g.scatter_id_layer < lv.layers.size() and
    lv.layers[g.scatter_id_layer].kind == LayerKind::kSemantic)
  {
    mask.ids = &plane<IdGrid>(lv.layers[g.scatter_id_layer]);
    mask.id = st.semantic;
  }
  if (st.use_level)
  {
    // Unlike the other layer tests this one is not skipped when the layer is missing: a profile
    // held to one terrace and run everywhere would drop its objects down every cliff
    if (g.scatter_level_layer >= lv.layers.size() or lv.layers[g.scatter_level_layer].kind != LayerKind::kLevel)
    {
      g.scatter_level_layer = find_layer(lv, LayerKind::kLevel);
    }
    if (g.scatter_level_layer >= lv.layers.size())
    {
      report(
        app,
        Status::error(
          "scatter profile '%s' places only on height level %u, and this level has no level layer",
          profile.name.c_str(),
          static_cast<unsigned>(st.level)));
      return;
    }
    mask.levels = &plane<IdGrid>(lv.layers[g.scatter_level_layer]);
    mask.level = st.level;
  }
  if (
    st.use_collision and g.scatter_collision_layer < lv.layers.size() and
    lv.layers[g.scatter_collision_layer].kind == LayerKind::kCollision)
  {
    mask.collision = &plane<MaskGrid>(lv.layers[g.scatter_collision_layer]);
    mask.blocked = st.blocked;
  }
  if (st.region and g.region_w > 0 and g.region_h > 0)
  {
    mask.region = procgen::Region{.x = g.region_x, .y = g.region_y, .width = g.region_w, .height = g.region_h};
  }
  mask.only_empty = st.only_empty;
  procgen::ScatterParams params{.count = st.count, .spacing = st.spacing, .attempts = st.attempts};

  auto placements = memory::make_vector<procgen::ScatterPlacement>(app.memory.frame);
  auto occupied = memory::make_vector<procgen::Region>(app.memory.frame);
  g.scatter_replaced = 0;
  g.scatter_stood = 0;
  std::size_t room = 0;
  if (stands > 0)
  {
    g.scatter_replaced = g.scatter_replace ? clear_scattered(app, profile.name.view()) : 0;
    room = (kMaxGameObjects - pr.game_objects.size()) / largest;
    if (room == 0)
    {
      report_full(app);
      return;
    }
    params.count = static_cast<int>(std::min<std::size_t>(static_cast<std::size_t>(std::max(params.count, 0)), room));
    placements.reserve(static_cast<std::size_t>(params.count));
    // Clear of what stands there already, the ones being copied among them
    standing_boxes(app, occupied);
    mask.occupied = occupied.data();
    mask.occupied_count = occupied.size();
  }
  if (tiles)
  {
    app.undo.snapshot(lv, g.scatter_layer, "Scatter");
  }
  g.scatter_result = procgen::scatter(
    pr.tilesets,
    objects.data(),
    objects.size(),
    mask,
    params,
    lv.settings.seed,
    app.memory.frame,
    lv.settings.extents,
    tiles ? &plane<TileGrid>(lv.layers[g.scatter_layer]) : nullptr,
    (stands > 0) ? &placements : nullptr);
  if (g.scatter_result.cells > 0)
  {
    app.modified = true;
  }
  if (tiles)
  {
    invalidate_layer(app, g.scatter_layer);
  }
  if (stands > 0)
  {
    g.scatter_stood = stand_copies(app, placements, sources, profile);
    app.project_modified = true;
    if (static_cast<int>(room) < st.count and g.scatter_result.unplaced == 0)
    {
      report(
        app,
        Status::error(
          "only %zu were placed: a project holds at most %zu game objects", g.scatter_result.placed, kMaxGameObjects));
    }
  }
  LVL_LOG_INFO() << "Scatter '" << profile.name.c_str() << "': " << g.scatter_result.placed << " object(s) placed, "
                 << g.scatter_stood << " of them game objects in place of " << g.scatter_replaced << ", "
                 << g.scatter_result.cells << " cell(s) written, " << g.scatter_result.unplaced << " with no room, "
                 << dangling << " object kind(s) skipped";
}

void start_heightmap(App& app)
{
  Level& lv = *app.level;
  Generators& g = app.generators;
  const procgen::HeightmapParams& p = g.heightmap;
  if (g.height_layer >= lv.layers.size() or lv.layers[g.height_layer].kind != LayerKind::kHeight)
  {
    report(app, Status::error("no height layer selected"));
    return;
  }
  // The seed image is stored relative to the project root, as an atlas is, and is read from a job
  // that has no project to resolve it against -- so it is resolved here, on the UI thread, and
  // before prepare_job, since a prepared job that is never started would leave the slot busy
  Path seed_image;
  if (p.seed_weight > 0.0F and !g.seed_image.empty())
  {
    if (const Status s = project::resolve(app.project->root.view(), g.seed_image.view(), seed_image); !s.ok)
    {
      report(app, s);
      return;
    }
  }
  if (auto* job = prepare_job<HeightmapJob>(app); job != nullptr)
  {
    job->params = p;
    job->seed = lv.settings.seed;
    job->extents = lv.settings.extents;
    job->seed_image = seed_image;
    start_job(app);
  }
}

void start_watershed(App& app)
{
  Level& lv = *app.level;
  project::Project& pr = *app.project;
  Generators& g = app.generators;
  const procgen::WatershedParams& p = g.watershed;
  if (g.height_layer >= lv.layers.size() or lv.layers[g.height_layer].kind != LayerKind::kHeight)
  {
    report(app, Status::error("no height layer selected"));
    return;
  }
  // Make sure the output layers exist before the job copies them
  if (find_layer(lv, LayerKind::kWater) == lv.layers.size())
  {
    add_layer(lv, LayerKind::kWater, "water");
    app.undo.clear();
    invalidate_view(app);
  }
  if (g.watershed_semantics and find_layer(lv, LayerKind::kSemantic) == lv.layers.size())
  {
    add_layer(lv, LayerKind::kSemantic, "semantics");
    app.undo.clear();
    invalidate_view(app);
  }
  if (auto* job = prepare_job<WatershedJob>(app); job != nullptr)
  {
    memory::Arena& arena = job->memory->general;
    job->params = p;
    job->seed = lv.settings.seed;
    const auto& height = plane<ScalarGrid>(lv.layers[g.height_layer]);
    job->height = ScalarGrid{arena};
    job->height.extents = height.extents;
    job->height.values.assign(height.values.begin(), height.values.end());
    job->water = ScalarGrid{arena};
    job->water.assign(height.extents, 0.0F);
    job->semantics = g.watershed_semantics;
    job->semantic = IdGrid{arena};
    if (job->semantics)
    {
      const auto& sem = plane<IdGrid>(lv.layers[find_layer(lv, LayerKind::kSemantic)]);
      job->semantic.extents = sem.extents;
      job->semantic.values.assign(sem.values.begin(), sem.values.end());
      job->river_id = project::intern_semantic(pr, "river");
      job->lake_id = project::intern_semantic(pr, "lake");
      job->tunnel_id = project::intern_semantic(pr, "tunnel");
    }
    start_job(app);
  }
}

void start_wfc(App& app, std::size_t target)
{
  Level& lv = *app.level;
  Generators& g = app.generators;
  if (target >= lv.layers.size() or lv.layers[target].kind != LayerKind::kTiles)
  {
    report(app, Status::error("the WFC target must be a tile layer"));
    return;
  }
  if (auto* job = prepare_job<WfcJob>(app); job != nullptr)
  {
    job->project = app.project;
    job->rules = project::rules_of(*app.project, lv);
    job->layer = target;
    const auto& tiles = plane<TileGrid>(lv.layers[target]);
    job->tiles = TileGrid{job->memory->general};
    job->tiles.extents = tiles.extents;
    job->tiles.values.assign(tiles.values.begin(), tiles.values.end());
    job->params = procgen::WfcParams{
      .seed = lv.settings.seed,
      .max_attempts = g.wfc_attempts,
      .keep_existing = g.wfc_keep_existing,
      .region = procgen::Region{g.region_x, g.region_y, g.region_w, g.region_h}};
    procgen::WfcConstraints& c = job->constraints;
    if (const std::size_t h = find_layer(lv, LayerKind::kHeight); g.wfc_use_height and h < lv.layers.size())
    {
      const std::size_t height =
        (g.height_layer < lv.layers.size() and lv.layers[g.height_layer].kind == LayerKind::kHeight) ? g.height_layer
                                                                                                     : h;
      c.height = &plane<ScalarGrid>(lv.layers[height]);
      // Bands are relative to the layer's preview range (normalized heights)
      c.height_lo = lv.layers[height].range_min;
      c.height_hi = lv.layers[height].range_max;
    }
    if (const std::size_t w = find_layer(lv, LayerKind::kWater); g.wfc_use_water and w < lv.layers.size())
    {
      c.water = &plane<ScalarGrid>(lv.layers[w]);
      c.water_threshold = g.wfc_water_threshold;
    }
    if (const std::size_t s = find_layer(lv, LayerKind::kSemantic); g.wfc_use_semantic and s < lv.layers.size())
    {
      c.semantic = &plane<IdGrid>(lv.layers[s]);
    }
    start_job(app);
  }
}

void generate_panel(App& app)
{
  if (!ImGui::Begin("Generate", &app.panels.generate))
  {
    ImGui::End();
    return;
  }
  if (skip_while_busy(app))
  {
    return;
  }
  // One tab per generator
  if (ImGui::BeginTabBar("generators", ImGuiTabBarFlags_FittingPolicyScroll))
  {
    if (ImGui::BeginTabItem("Heightmap"))
    {
      ImGui::BeginChild("tab");
      heightmap_section(app);
      ImGui::EndChild();
      ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("Water-shedding"))
    {
      ImGui::BeginChild("tab");
      watershed_section(app);
      ImGui::EndChild();
      ImGui::EndTabItem();
    }
    // WFC is held back for now (kWfcUi), so the tab that runs it is not offered
    if (kWfcUi and ImGui::BeginTabItem("WFC"))
    {
      ImGui::BeginChild("tab");
      wfc_section(app);
      ImGui::EndChild();
      ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("Fill"))
    {
      ImGui::BeginChild("tab");
      fill_section(app);
      ImGui::EndChild();
      ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem(
          "Scatter", nullptr, app.generators.show_scatter ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None))
    {
      ImGui::BeginChild("tab");
      scatter_section(app);
      ImGui::EndChild();
      ImGui::EndTabItem();
    }
    app.generators.show_scatter = false;
    if (ImGui::BeginTabItem("Height steps"))
    {
      ImGui::BeginChild("tab");
      steps_section(app);
      ImGui::EndChild();
      ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
  }
  ImGui::End();
}

}  // namespace lvl::editor
