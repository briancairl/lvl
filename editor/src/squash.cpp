/**
 * @copyright 2026-present Brian Cairl
 *
 * @file squash.cpp
 *
 * Edit > Squash tile layers: several tile layers made into one (see <code>level::squash_layers</code>).
 *
 * A dialog because there are two things to choose, the layers and which tile a cell keeps, and because
 * what it does is not undoable: so it counts what would be lost before the button is pressed.
 */

// C++ Standard Library
#include <algorithm>
#include <array>

// ImGui
#include <imgui.h>

// LVL
#include "internal.hpp"
#include "lvl/core/logging.hpp"

namespace lvl::editor
{
namespace
{

using namespace level;

constexpr ImVec4 kAmber = {1.0F, 0.6F, 0.3F, 1.0F};

/// The ticked layers, in <code>arena</code>
memory::Vector<std::size_t> ticked_layers(const App& app, memory::Arena& arena)
{
  auto out = memory::make_vector<std::size_t>(arena);
  out.reserve(kMaxLayers);
  for (std::size_t i = 0; i < app.level->layers.size() and i < kMaxLayers; ++i)
  {
    if (app.squash.layers.test(i))
    {
      out.push_back(i);
    }
  }
  return out;
}

/// Every tile's coverage as it is drawn this season, split-out ground included, in <code>arena</code>
TileCoverage coverage_table(const App& app, memory::Arena& arena)
{
  const auto& tilesets = app.project->tilesets;
  auto out = memory::make_vector<memory::Vector<std::uint8_t>>(arena);
  out.reserve(tilesets.size());
  for (std::size_t s = 0; s < tilesets.size(); ++s)
  {
    out.push_back(memory::make_vector<std::uint8_t>(arena, tilesets[s].tiles.size()));
    for (std::size_t t = 0; t < tilesets[s].tiles.size(); ++t)
    {
      const TileRef ref{static_cast<TileSetId>(s), static_cast<TileIndex>(t)};
      out.back()[t] = static_cast<std::uint8_t>(tile_coverage(app, ref, true));
    }
  }
  return out;
}

const char* pick_help(SquashPick pick)
{
  switch (pick)
  {
  case SquashPick::kTopVisible:
    return "The tile on top of those that show something, looking through hidden layers and tiles that are all "
           "but transparent. The closest to what the map looks like.";
  case SquashPick::kTop:
    return "The tile on the highest layer that has one, on a hidden layer or not and however little of it shows.";
  case SquashPick::kMostOpaque:
    return "The tile that covers the most of its cell, and the topmost of equals: the ground rather than the "
           "flower on it. Hidden layers are left alone.";
  case SquashPick::kBottomVisible:
    return "The lowest tile that shows something: what everything else was drawn over. Hidden layers are left alone.";
  }
  return "";
}

/// What the choice would do to the map that is easy to miss, each only when it is so
void squash_warnings(const App& app)
{
  const Level& lv = *app.level;
  const LayerSquash& q = app.squash;
  std::size_t lowest = lv.layers.size();
  std::size_t highest = 0;
  bool differ = false;
  for (std::size_t i = 0; i < lv.layers.size() and i < kMaxLayers; ++i)
  {
    if (!q.layers.test(i) or !squash_reads(lv.layers[i], q.pick))
    {
      continue;
    }
    if (lowest == lv.layers.size())
    {
      lowest = i;
    }
    highest = i;
    const Layer& a = lv.layers[lowest];
    const Layer& b = lv.layers[i];
    differ = differ or a.z_sorted != b.z_sorted or a.animation_fps != b.animation_fps or a.opacity != b.opacity;
  }
  if (q.plan.see_through > 0)
  {
    ImGui::TextColored(kAmber, "%zu cell(s) may look different.", q.plan.see_through);
    ImGui::SetItemTooltip("The tile kept there is part-transparent, and the others that\n"
                          "were drawn with it are not kept.");
  }
  if (differ)
  {
    ImGui::TextColored(
      kAmber, "Opacity, z-sorting and animation will be those of '%s'.", lv.layers[lowest].name.c_str());
    ImGui::SetItemTooltip("The layers differ in at least one of them, and the result\ntakes the lowest layer's.");
  }
  for (std::size_t i = lowest + 1; i < highest; ++i)
  {
    const Layer& layer = lv.layers[i];
    if (layer.visible and layer.kind == LayerKind::kTiles and !q.layers.test(i))
    {
      ImGui::TextColored(kAmber, "'%s' lies between them and will be drawn over the result.", layer.name.c_str());
    }
  }
}

}  // namespace

void open_squash(App& app)
{
  const Level& lv = *app.level;
  LayerSquash& q = app.squash;
  q.layers.reset();
  for (std::size_t i = 0; i < lv.layers.size() and i < kMaxLayers; ++i)
  {
    // A locked layer is protected from editing, so taking it in has to be asked for
    q.layers.set(i, squash_reads(lv.layers[i], SquashPick::kTopVisible) and !lv.layers[i].locked);
  }
  q.pick = SquashPick::kTopVisible;
  q.keep = false;
  q.stale = true;
  q.open = true;
}

void squash_tile_layers(App& app)
{
  Level& lv = *app.level;
  LayerSquash& q = app.squash;
  if (q.keep and lv.layers.size() >= kMaxLayers)
  {
    report(app, Status::error(format<96>("a level holds at most %zu layers", kMaxLayers)));
    return;
  }
  memory::Scope scope{app.memory.frame};
  const auto layers = ticked_layers(app, app.memory.frame);
  // Which of them will be read, noted now since the squash hides or removes them
  std::array<bool, kMaxLayers> read = {};
  for (const std::size_t i : layers)
  {
    read[i] = squash_reads(lv.layers[i], q.pick);
  }
  const TileCoverage coverage = coverage_table(app, app.memory.frame);
  const SquashResult result =
    squash_layers(lv, layers.data(), layers.size(), q.pick, coverage, q.keep, app.memory.frame);
  if (result.layers < 2)
  {
    report(app, Status::error("squashing needs at least two tile layers to read"));
    return;
  }

  // The Generate panel's layers are indices, which have moved; one squashed away is the result now
  const auto follow = [&](std::size_t& index) {
    if (index >= kMaxLayers)
    {
      return;
    }
    if (q.keep)
    {
      index += (index >= result.layer) ? 1 : 0;
      return;
    }
    index = read[index] ? result.layer
                        : index -
        static_cast<std::size_t>(std::count(
          read.begin() + static_cast<std::ptrdiff_t>(result.layer) + 1,
          read.begin() + static_cast<std::ptrdiff_t>(std::max(index, result.layer + 1)),
          true));
  };
  Generators& g = app.generators;
  for (std::size_t* index :
       {&g.height_layer,
        &g.fill_layer,
        &g.fill_band_layer,
        &g.fill_id_layer,
        &g.scatter_layer,
        &g.scatter_band_layer,
        &g.scatter_id_layer,
        &g.scatter_level_layer,
        &g.scatter_collision_layer,
        &g.step_height_layer,
        &g.step_level_layer,
        &g.step_tile_layer,
        &g.step_collision_layer})
  {
    follow(*index);
  }
  app.layer = result.layer;
  app.undo.clear();
  invalidate_view(app);
  app.modified = true;
  q.open = false;
  LVL_LOG_INFO() << "Squashed " << result.layers << " tile layers into '" << lv.layers[result.layer].name << "' ("
                 << enum_name(q.pick) << "): " << result.cells << " cell(s), " << result.dropped << " tile(s) not kept";
}

void squash_popup(App& app)
{
  Level& lv = *app.level;
  LayerSquash& q = app.squash;
  constexpr const char* kTitle = "Squash tile layers";
  if (q.open and !ImGui::IsPopupOpen(kTitle))
  {
    ImGui::OpenPopup(kTitle);
  }
  if (!ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize))
  {
    return;
  }

  // Listed top first, as the viewport stacks them
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted("Layers to squash");
  ImGui::SameLine();
  info_button(
    "squash",
    "Makes one layer of the ticked ones. A cell holds one tile, so where several are stacked one is kept and the "
    "others are lost.\n\nThe result goes where the lowest of them is and takes its opacity, z-sorting and "
    "animation rate. It is named after it, with \"squashed\" added.\n\nThis cannot be undone. \"Keep the originals, "
    "hidden\" leaves a way back.");
  if (ImGui::BeginChild(
        "##layers",
        ImVec2{460.0F, ImGui::GetFrameHeightWithSpacing() * 8.0F},
        ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeY))
  {
    bool any = false;
    for (std::size_t i = std::min(lv.layers.size(), kMaxLayers); i-- > 0;)
    {
      const Layer& layer = lv.layers[i];
      if (layer.kind != LayerKind::kTiles)
      {
        continue;
      }
      any = true;
      ImGui::PushID(static_cast<int>(i));
      const bool reads = squash_reads(layer, q.pick);
      bool on = reads and q.layers.test(i);
      ImGui::BeginDisabled(!reads);
      if (ImGui::Checkbox(layer.name.empty() ? "(unnamed)" : layer.name.c_str(), &on))
      {
        q.layers.set(i, on);
        q.stale = true;
      }
      ImGui::EndDisabled();
      if (!reads or !layer.visible or layer.locked)
      {
        ImGui::SameLine();
        ImGui::TextDisabled("(%s)", !reads ? "not shown; left alone" : layer.locked ? "locked" : "hidden");
      }
      ImGui::PopID();
    }
    if (!any)
    {
      ImGui::TextDisabled("The level has no tile layers.");
    }
  }
  ImGui::EndChild();

  ImGui::SeparatorText("Tile each cell keeps");
  for (std::size_t p = 0; p < kSquashPickCount; ++p)
  {
    const auto pick = static_cast<SquashPick>(p);
    FixedString<32> label{enum_name(pick)};
    label.data[0] = static_cast<char>(label.data[0] - 'a' + 'A');
    if (ImGui::RadioButton(label.c_str(), q.pick == pick))
    {
      q.pick = pick;
      q.stale = true;
    }
    if (ImGui::BeginItemTooltip())
    {
      ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0F);
      ImGui::TextUnformatted(pick_help(pick));
      ImGui::PopTextWrapPos();
      ImGui::EndTooltip();
    }
  }

  ImGui::Separator();
  ImGui::Checkbox("Keep the originals, hidden", &q.keep);
  ImGui::SetItemTooltip("Adds the result as a new layer and hides the ones it was made from,\n"
                        "rather than removing them.");

  if (q.stale)
  {
    memory::Scope scope{app.memory.frame};
    const auto layers = ticked_layers(app, app.memory.frame);
    q.plan =
      plan_squash(lv, layers.data(), layers.size(), q.pick, coverage_table(app, app.memory.frame), app.memory.frame);
    q.stale = false;
  }
  const bool ready = q.plan.layers >= 2;
  if (ready)
  {
    ImGui::TextDisabled(
      "%zu layers into one: %zu cell(s) with a tile, %zu tile(s) not kept.",
      q.plan.layers,
      q.plan.cells,
      q.plan.dropped);
    squash_warnings(app);
  }
  else
  {
    ImGui::TextDisabled("Choose at least two layers.");
  }

  ImGui::BeginDisabled(!ready);
  if (ImGui::Button("Squash"))
  {
    squash_tile_layers(app);
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  if (ImGui::Button("Cancel") or ImGui::IsKeyPressed(ImGuiKey_Escape))
  {
    q.open = false;
  }
  if (!q.open)
  {
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
}

}  // namespace lvl::editor
