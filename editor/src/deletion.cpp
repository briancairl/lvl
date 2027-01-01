/**
 * @copyright 2026-present Brian Cairl
 *
 * @file deletion.cpp
 *
 * Delete buttons: request, confirm, apply. Deletes are applied after every panel has drawn, so no
 * panel is iterating over what gets removed.
 */

// C++ Standard Library
#include <algorithm>

// Dear ImGui
#include <imgui.h>

// LVL
#include "internal.hpp"
#include "lvl/core/logging.hpp"
#include "lvl/project/game_objects.hpp"

namespace lvl::editor
{
namespace
{

using namespace level;

/// Keeps a catalog id pointing at the same entry after entry <code>removed</code> is erased
std::uint16_t remap(std::uint16_t v, std::uint16_t removed)
{
  return (v == removed) ? 0 : (v > removed ? static_cast<std::uint16_t>(v - 1) : v);
}

/// Forgets selections that refer to entities which no longer exist
void drop_stale_selection(App& app)
{
  const Registry& reg = app.level->registry;
  app.entity = reg.valid(app.entity) ? app.entity : kNullEntity;
  app.route_from = reg.valid(app.route_from) ? app.route_from : kNullEntity;
  app.edge_start = reg.valid(app.edge_start) ? app.edge_start : kNullEntity;
  app.track_target = reg.valid(app.track_target) ? app.track_target : kNullEntity;
}

void apply(App& app, const PendingDelete& d)
{
  Level& lv = *app.level;
  project::Project& pr = *app.project;
  switch (d.kind)
  {
  case DeleteKind::kNone:
    return;
  case DeleteKind::kLayer:
    if (d.index >= lv.layers.size())
    {
      return;
    }
    remove_layer(lv, d.index);
    app.layer =
      (app.layer > d.index) ? app.layer - 1 : std::min(app.layer, lv.layers.empty() ? 0 : lv.layers.size() - 1);
    app.generators.height_layer = (app.generators.height_layer > d.index) ? app.generators.height_layer - 1 : 0;
    app.undo.clear();
    break;
  case DeleteKind::kSemantic:
    if (d.index == 0 or d.index >= pr.semantics.size())
    {
      return;
    }
    project::remove_semantic(pr, lv, static_cast<SemanticId>(d.index));
    app.paint.semantic = remap(app.paint.semantic, static_cast<std::uint16_t>(d.index));
    app.undo.clear();
    shared_data_modified(app);
    break;
  case DeleteKind::kMaterial:
    if (d.index == 0 or d.index >= pr.materials.size())
    {
      return;
    }
    project::remove_material(pr, lv, static_cast<MaterialId>(d.index));
    app.paint.material = remap(app.paint.material, static_cast<std::uint16_t>(d.index));
    app.undo.clear();
    shared_data_modified(app);
    break;
  case DeleteKind::kSeason:
    if (d.index >= pr.seasons.size() or pr.seasons.size() <= 1)
    {
      return;
    }
    project::remove_season(pr, static_cast<SeasonId>(d.index));
    app.view.season = 0;
    shared_data_modified(app);
    break;
  case DeleteKind::kTerrain:
    if (d.index >= rule_set(app).auto_tiles.terrains.size())
    {
      return;
    }
    remove_terrain(rule_set(app).auto_tiles, static_cast<TerrainId>(d.index));
    app.terrain = 0;
    shared_data_modified(app);
    break;
  case DeleteKind::kStepTerrain:
    if (d.index >= rule_set(app).steps.terrains.size())
    {
      return;
    }
    remove_step_terrain(rule_set(app).steps, static_cast<StepTerrainId>(d.index));
    app.step_terrain = 0;
    shared_data_modified(app);
    break;
  case DeleteKind::kLevelMember:
    if (d.index >= pr.levels.size())
    {
      return;
    }
    // The member leaves the index; its file stays on disk. Portals naming it are left as they are
    // and show as dangling, which is what they now are -- quietly clearing them would throw away
    // what the user wrote on the strength of a removal they may be undoing by hand.
    project::remove_level(pr, d.index, app.memory.frame);
    app.project_modified = true;
    break;
  case DeleteKind::kRuleSet:
    if (d.index >= pr.rules.size())
    {
      return;
    }
    project::remove_rules(pr, d.index);
    app.project_modified = true;
    break;
  case DeleteKind::kGraph:
    if (d.index >= lv.graphs.size())
    {
      return;
    }
    remove_graph(lv, static_cast<GraphId>(d.index));
    app.graph = 0;
    drop_stale_selection(app);
    break;
  case DeleteKind::kObject:
    if (!lv.registry.valid(d.entity))
    {
      return;
    }
    if (lv.registry.all_of<PathNode>(d.entity))
    {
      destroy_path_node(lv.registry, d.entity);
    }
    else if (lv.registry.all_of<Region>(d.entity))
    {
      // A track means nothing without its region, so the region takes its tracks with it -- the
      // same reason a path node takes its edges. A track deleted on its own is the plain case below.
      destroy_region(lv.registry, d.entity);
    }
    else
    {
      lv.registry.destroy(d.entity);
    }
    drop_stale_selection(app);
    break;
  case DeleteKind::kTileGroup:
    if (d.owner >= pr.tilesets.size() or d.index >= pr.tilesets[d.owner].groups.size())
    {
      return;
    }
    remove_group(pr.tilesets[d.owner], static_cast<GroupId>(d.index));
    // The groups after it have moved down one, so what is being stamped follows or stops
    if (app.group.tileset == d.owner and app.group.active())
    {
      app.group.group = (app.group.group == d.index)
        ? kNoGroup
        : static_cast<GroupId>(app.group.group - ((app.group.group > d.index) ? 1 : 0));
    }
    app.project_modified = true;
    break;
  case DeleteKind::kScatterProfile:
    if (d.index >= pr.scatter.size())
    {
      return;
    }
    project::remove_scatter(pr, d.index);
    app.generators.scatter_profile = (app.generators.scatter_profile > d.index)
      ? app.generators.scatter_profile - 1
      : std::min(app.generators.scatter_profile, pr.scatter.empty() ? 0 : pr.scatter.size() - 1);
    app.project_modified = true;
    break;
  case DeleteKind::kScatterObject:
    if (d.owner >= pr.scatter.size() or d.index >= pr.scatter[d.owner].count)
    {
      return;
    }
    project::remove_scatter_object(pr, d.owner, d.index);
    app.project_modified = true;
    break;
  case DeleteKind::kSpriteSheet:
    if (d.index >= pr.sprites.size())
    {
      return;
    }
    project::remove_sprite_sheet(pr, d.index);
    // Whichever sheet the window was on has moved, or has gone
    app.sprite.sheet = (app.sprite.sheet > d.index)
      ? app.sprite.sheet - 1
      : std::min(app.sprite.sheet, pr.sprites.empty() ? 0 : pr.sprites.size() - 1);
    app.sprite.sequence = 0;
    release_sprite_atlases(app);
    app.project_modified = true;
    break;
  case DeleteKind::kSpriteSequence:
    if (d.owner >= pr.sprites.size() or d.index >= pr.sprites[d.owner].sequences.size())
    {
      return;
    }
    // Every binding naming it is left dangling rather than cleared: a sequence deleted by mistake
    // is put back, and a binding that quietly emptied itself would not say what it used to play
    level::remove_sequence(pr.sprites[d.owner], d.index);
    if (app.sprite.sheet == d.owner and app.sprite.sequence >= pr.sprites[d.owner].sequences.size())
    {
      app.sprite.sequence = pr.sprites[d.owner].sequences.empty() ? 0 : pr.sprites[d.owner].sequences.size() - 1;
    }
    app.project_modified = true;
    break;
  case DeleteKind::kAnimationSet:
    if (d.index >= pr.animations.size())
    {
      return;
    }
    project::remove_animation_set(pr, d.index);
    app.animation.set = (app.animation.set > d.index)
      ? app.animation.set - 1
      : std::min(app.animation.set, pr.animations.empty() ? 0 : pr.animations.size() - 1);
    app.project_modified = true;
    break;
  case DeleteKind::kAnimationBinding:
    if (d.owner >= pr.animations.size() or d.index >= pr.animations[d.owner].bindings.size())
    {
      return;
    }
    pr.animations[d.owner].bindings.erase(
      pr.animations[d.owner].bindings.begin() + static_cast<std::ptrdiff_t>(d.index));
    app.project_modified = true;
    break;
  case DeleteKind::kWeatherEffect:
    if (d.index >= pr.weather_effects.size())
    {
      return;
    }
    // Tiers naming it are left dangling rather than cleared: one removed by mistake is put back,
    // and a tier that quietly emptied itself would not say what it used to draw
    project::remove_weather_effect(pr, d.index);
    app.weather.effect = (app.weather.effect > d.index)
      ? app.weather.effect - 1
      : std::min(app.weather.effect, pr.weather_effects.empty() ? 0 : pr.weather_effects.size() - 1);
    app.project_modified = true;
    break;
  case DeleteKind::kWeatherPattern:
    if (d.index >= pr.weather_patterns.size())
    {
      return;
    }
    project::remove_weather_pattern(pr, d.index);
    app.weather.pattern = (app.weather.pattern > d.index)
      ? app.weather.pattern - 1
      : std::min(app.weather.pattern, pr.weather_patterns.empty() ? 0 : pr.weather_patterns.size() - 1);
    app.weather.tier = 0;
    app.project_modified = true;
    break;
  case DeleteKind::kWeatherTier:
    if (d.owner >= pr.weather_patterns.size() or d.index >= pr.weather_patterns[d.owner].count)
    {
      return;
    }
    project::remove_weather_tier(pr, d.owner, d.index);
    app.weather.tier = 0;
    app.project_modified = true;
    break;
  case DeleteKind::kGameObject:
    if (d.index >= pr.game_objects.size())
    {
      return;
    }
    {
      memory::Scope scope{app.memory.frame};
      auto doomed = memory::make_vector<std::uint8_t>(app.memory.frame, pr.game_objects.size());
      doomed[d.index] = 1;
      remove_game_objects(app, doomed);
    }
    break;
  case DeleteKind::kGameObjectGroup: {
    memory::Scope scope{app.memory.frame};
    std::size_t count = 0;
    const auto doomed =
      group_members(app, app.memory.frame, static_cast<GameObjectKind>(d.index), d.group.view(), d.every_level, count);
    remove_game_objects(app, doomed);
    break;
  }
  case DeleteKind::kSoundfont:
    // No part of the level, nor of the project unless it plays with it
    remove_soundfont(app, d.file.view());
    return;
  case DeleteKind::kProperty:
    if (d.owner >= pr.tilesets.size() or d.index >= pr.tilesets[d.owner].properties.size())
    {
      return;
    }
    pr.tilesets[d.owner].properties.erase(
      pr.tilesets[d.owner].properties.begin() + static_cast<std::ptrdiff_t>(d.index));
    shared_data_modified(app);
    break;
  }
  LVL_LOG_INFO() << "Deleted " << d.what;
  app.modified = true;
  invalidate_view(app);
}

}  // namespace

bool delete_button(const char* tooltip)
{
  ImGui::PushStyleColor(ImGuiCol_Button, ImVec4{0, 0, 0, 0});
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4{0.75F, 0.2F, 0.2F, 1.0F});
  ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4{0.9F, 0.25F, 0.25F, 1.0F});
  const bool clicked = ImGui::SmallButton("x##delete");
  ImGui::PopStyleColor(3);
  if (ImGui::IsItemHovered())
  {
    ImGui::SetTooltip("%s\n(Shift+click: no confirmation)", tooltip);
  }
  ImGui::SameLine();
  return clicked;
}

void request_delete(App& app, const PendingDelete& request)
{
  // The dialog itself is opened by process_deletes(), outside any panel's ID scope
  app.pending_delete = request;
  app.pending_delete.confirmed = ImGui::GetIO().KeyShift;
}

void process_deletes(App& app)
{
  PendingDelete& d = app.pending_delete;
  // Jobs read the document without locks: deletes wait for them
  if (d.kind == DeleteKind::kNone or busy(app))
  {
    return;
  }
  if (d.confirmed)
  {
    apply(app, d);
    d = PendingDelete{};
    return;
  }
  if (!ImGui::IsPopupOpen("Delete?"))
  {
    ImGui::OpenPopup("Delete?");
  }
  if (ImGui::BeginPopupModal("Delete?", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
  {
    ImGui::Text("Delete %s?", d.what.c_str());
    if (!d.detail.empty())
    {
      ImGui::PushTextWrapPos(460.0F);
      ImGui::TextUnformatted(d.detail.c_str());
      ImGui::PopTextWrapPos();
    }
    ImGui::TextDisabled("This can't be undone.");
    if (ImGui::Button("Delete") or ImGui::IsKeyPressed(ImGuiKey_Enter))
    {
      d.confirmed = true;
      ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel") or ImGui::IsKeyPressed(ImGuiKey_Escape))
    {
      d = PendingDelete{};
      ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
  }
}

}  // namespace lvl::editor
