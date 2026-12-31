/**
 * @copyright 2026-present Brian Cairl
 *
 * @file weather.cpp
 *
 * The Weather window: the full-screen effects a project draws, and the patterns that say when.
 *
 * gft simulates the weather already -- humidity, wind, storms, and the `rain_shed` that says how
 * hard it is raining on a given tile. What it reads to *draw* that was a hand-written table beside
 * the game config naming sprite sequences as bare strings, and all four of its underlay names name
 * nothing, so the impact splashes have never once drawn. That is the failure this window exists to
 * end: every sequence here is picked from a combo over what the project's sheets really define, so
 * a name that resolves to nothing is red and obvious rather than silent.
 *
 * Two lists, because the two halves answer different questions. An **effect** is one drawable sheet
 * of weather -- which sequence, tiled which way, drifting how fast, at what opacity -- and is a
 * property of the art. A **pattern** is what the weather does over a season: tiers of `rain_shed`
 * naming the effects at each, and what standing in them does. A region names one pattern, so a
 * world that rains the same way everywhere says so once.
 */

// C++ Standard Library
#include <algorithm>

// ImGui
#include <imgui.h>

// LVL
#include "internal.hpp"
#include "lvl/core/logging.hpp"

namespace lvl::editor
{
namespace
{

using level::WeatherEffect;
using level::WeatherLayer;
using level::WeatherPattern;
using level::WeatherRepeat;
using level::WeatherTier;

constexpr ImU32 kBad = IM_COL32(230, 90, 90, 255);

/// The combo over the project's effects for one of a tier's two slots
bool effect_combo(App& app, const char* label, Name& name)
{
  const project::Project& p = *app.project;
  bool changed = false;
  const bool dangling = !name.empty() and project::find_weather_effect(p, name.view()) == level::kNoWeatherEffect;
  if (dangling)
  {
    ImGui::PushStyleColor(ImGuiCol_Text, kBad);
  }
  if (ImGui::BeginCombo(label, name.empty() ? "(none)" : name.c_str()))
  {
    if (ImGui::Selectable("(none)", name.empty()))
    {
      name.clear();
      changed = true;
    }
    for (const WeatherEffect& e : p.weather_effects)
    {
      if (ImGui::Selectable(e.name.c_str(), name == e.name))
      {
        name = e.name;
        changed = true;
      }
    }
    if (dangling)
    {
      // Kept and listed, as a dangling portal target is: it says what used to draw here
      ImGui::SeparatorText("not in this project");
      ImGui::BeginDisabled(true);
      ImGui::Selectable(name.c_str(), true);
      ImGui::EndDisabled();
    }
    ImGui::EndCombo();
  }
  if (dangling)
  {
    ImGui::PopStyleColor();
    ImGui::SetItemTooltip("No weather effect is called '%s', so nothing draws for it", name.c_str());
  }
  return changed;
}

/// The season combo for a tier; "(every season)" is the empty name, which is a real value here
bool season_combo(App& app, Name& season)
{
  const project::Project& p = *app.project;
  bool changed = false;
  if (ImGui::BeginCombo("Season", season.empty() ? "(every season)" : season.c_str()))
  {
    if (ImGui::Selectable("(every season)", season.empty()))
    {
      season.clear();
      changed = true;
    }
    for (const level::Season& s : p.seasons)
    {
      if (ImGui::Selectable(s.name.c_str(), season == s.name))
      {
        season = s.name;
        changed = true;
      }
    }
    ImGui::EndCombo();
  }
  ImGui::SetItemTooltip(
    "A tier with no season applies in every one, which is how 'it rains all year' is said once.\n"
    "At the same level a tier naming the season beats the all-year one, so 'rain all year, snow in\n"
    "winter' is two rows that do not fight.");
  return changed;
}

/// The selected effect's own fields
bool effect_fields(App& app, WeatherEffect& e)
{
  bool changed = false;
  changed |= sequence_combo(app, "Sequence", e.sequence);
  ImGui::SetItemTooltip("The sprite sequence this tiles across the view");

  int layer = static_cast<int>(e.layer);
  if (ImGui::Combo("Draw", &layer, "Over the world\0Under it (on the ground)\0"))
  {
    e.layer = static_cast<WeatherLayer>(layer);
    changed = true;
  }
  ImGui::SetItemTooltip("The falling rain goes over everything; the splash it makes is on the ground, behind\n"
                        "the character standing in it. That is the whole difference between the two passes.");

  int repeat = static_cast<int>(e.repeat);
  if (ImGui::Combo("Repeat", &repeat, "Across and down\0Across only\0Down only\0"))
  {
    e.repeat = static_cast<WeatherRepeat>(repeat);
    changed = true;
  }
  ImGui::SetItemTooltip("A rain sheet is 32x128 pixels and a screen is not, so covering one means repeating\n"
                        "the other. Rain repeats both ways; a band of fog spans the width at one height.");

  changed |= ImGui::Checkbox("Snow", &e.snow);
  ImGui::SetItemTooltip("Where this falls and it is colder than the season's \"Snow below\", it lies on the ground,\n"
                        "until it melts. Anything else goes straight into the ground, however cold it is.");

  changed |= ImGui::DragFloat("Frames a second", &e.fps, 0.1F, 0.0F, 60.0F, "%.1f");
  ImGui::SetItemTooltip("0 holds it on frame 0, which is the still the sequence starts from");
  changed |= ImGui::DragFloat("Drift across (px/s)", &e.drift_x, 1.0F, -2000.0F, 2000.0F, "%.0f");
  changed |= ImGui::DragFloat("Drift down (px/s)", &e.drift_y, 1.0F, -2000.0F, 2000.0F, "%.0f");
  ImGui::SetItemTooltip("Rain falls by sliding its own tiling downward, so this is what turns eight frames\n"
                        "into weather that moves rather than weather that flickers. Wind is the across one.");
  changed |= ImGui::SliderFloat("Opacity", &e.opacity, 0.0F, 1.0F, "%.2f");
  changed |= ImGui::DragInt("Gap across (px)", &e.spacing_x, 1.0F, 0, 4096);
  changed |= ImGui::DragInt("Gap down (px)", &e.spacing_y, 1.0F, 0, 4096);
  ImGui::SetItemTooltip("Gaps between repeats, so a sparse effect need not be a sparse sheet");

  ImGui::PushID("sound");
  switch (audio_file_field(app, e.sound, "(the game's)...", AudioUse::kTrack))
  {
  case AudioRequest::kNone:
    break;
  case AudioRequest::kChoose:
    // The effect it is for is the selected one, which stays so while the dialog and the prompt are up
    open_file_dialog(app, FileAction::kWeatherSound);
    break;
  case AudioRequest::kMade:
    file_action(app, FileAction::kWeatherSound, app.sound.chosen.c_str());
    break;
  case AudioRequest::kCopyIn:
    copy_asset_into_project(app, FileAction::kWeatherSound, e.sound.view());
    break;
  case AudioRequest::kClear:
    e.sound.clear();
    e.sound_level = 1.0F;
    changed = true;
    break;
  }
  ImGui::SameLine();
  ImGui::TextUnformatted("Sound");
  ImGui::SetItemTooltip("Played over and over for as long as this falls. With none, the game plays what it has for\n"
                        "an overlay of this name, if anything.");
  if (!e.sound.empty())
  {
    changed |= ImGui::SliderFloat("Sound level", &e.sound_level, 0.0F, 1.0F, "%.2f", ImGuiSliderFlags_AlwaysClamp);
  }
  ImGui::PopID();
  return changed;
}

/// The effects list and the fields of the chosen one
void effects_section(App& app)
{
  project::Project& p = *app.project;
  WeatherWindow& w = app.weather;

  ImGui::InputTextWithHint("##new-effect", "name a new effect", w.new_effect.data, w.new_effect.kMaxLength + 1);
  ImGui::SameLine();
  ImGui::BeginDisabled(w.new_effect.empty());
  if (ImGui::Button("Add an effect"))
  {
    const std::size_t at = project::add_weather_effect(p, w.new_effect.view());
    if (at == level::kNoWeatherEffect)
    {
      LVL_LOG_WARN() << "could not add the weather effect '" << w.new_effect.c_str() << "'";
    }
    else
    {
      w.effect = at;
      app.project_modified = true;
    }
    w.new_effect.clear();
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  info_button(
    "effects",
    "A weather effect is one sprite sequence tiled across the whole view -- rain, snow, the splashes they make "
    "-- drifting at a speed, at an opacity and a rate, and what it sounds like. It is drawn over everything, or on the "
    "ground under the "
    "objects. \"Preview it over the map\" shows it in the viewport, at the scale it is seen at.");

  if (p.weather_effects.empty())
  {
    ImGui::TextDisabled("No weather effects yet.");
    return;
  }
  // The list's name is pushed as well as the row index, so row 0 here and row 0 of the tiers list
  // are not the same item (both rows start with a delete_button labelled the same)
  ImGui::PushID("effects");
  if (ImGui::BeginChild("list", ImVec2{0.0F, 120.0F}, ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeY))
  {
    for (std::size_t i = 0; i < p.weather_effects.size(); ++i)
    {
      ImGui::PushID(static_cast<int>(i));
      if (delete_button("Delete this weather effect"))
      {
        app.pending_delete = PendingDelete{
          .kind = DeleteKind::kWeatherEffect,
          .index = i,
          .what = format<128>("weather effect '%s'", p.weather_effects[i].name.c_str()),
          .detail = "every tier naming it will draw nothing until it is pointed somewhere else"};
      }
      ImGui::SameLine();
      const WeatherEffect& e = p.weather_effects[i];
      const bool dangling = !e.sequence.empty() and !project::find_sequence(p, e.sequence.view()).found();
      if (dangling or e.sequence.empty())
      {
        ImGui::PushStyleColor(ImGuiCol_Text, kBad);
      }
      if (ImGui::Selectable(e.name.c_str(), w.effect == i))
      {
        w.effect = i;
      }
      if (dangling or e.sequence.empty())
      {
        ImGui::PopStyleColor();
        ImGui::SetItemTooltip(
          e.sequence.empty() ? "This effect names no sequence, so it draws nothing"
                             : "No sequence called '%s' is in this project, so it draws nothing",
          e.sequence.c_str());
      }
      ImGui::SameLine();
      ImGui::TextDisabled("%s", (e.layer == WeatherLayer::kOverlay) ? "over" : "under");
      ImGui::PopID();
    }
  }
  ImGui::EndChild();
  ImGui::PopID();

  w.effect = std::min(w.effect, p.weather_effects.size() - 1);
  ImGui::SeparatorText(p.weather_effects[w.effect].name.c_str());
  if (effect_fields(app, p.weather_effects[w.effect]))
  {
    app.project_modified = true;
  }
  ImGui::Checkbox("Preview it over the map", &w.preview);
  ImGui::SetItemTooltip("Tiles this effect across the viewport, drifting, at its own opacity -- which is the\n"
                        "only way to see what a repeat and a drift really come to short of running the game.");
}

/// The patterns list, the chosen pattern's tiers, and the tier lookup shown answering
void patterns_section(App& app)
{
  project::Project& p = *app.project;
  WeatherWindow& w = app.weather;

  ImGui::InputTextWithHint("##new-pattern", "name a new pattern", w.new_pattern.data, w.new_pattern.kMaxLength + 1);
  ImGui::SameLine();
  ImGui::BeginDisabled(w.new_pattern.empty());
  if (ImGui::Button("Add a pattern"))
  {
    const std::size_t at = project::add_weather_pattern(p, w.new_pattern.view());
    if (at == level::kNoWeatherPattern)
    {
      LVL_LOG_WARN() << "could not add the weather pattern '" << w.new_pattern.c_str() << "'";
    }
    else
    {
      w.pattern = at;
      app.project_modified = true;
    }
    w.new_pattern.clear();
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  info_button(
    "patterns",
    "A weather pattern is what the weather does: tiers of rain_shed, each naming the effects drawn at that "
    "threshold and what standing in it does. The heaviest tier the shed reaches is the one that draws, and a "
    "tier naming the season beats an all-year one.\n\nA region names the pattern it follows.");

  if (p.weather_patterns.empty())
  {
    ImGui::TextDisabled("No weather patterns yet.");
    return;
  }
  ImGui::PushID("patterns");
  if (ImGui::BeginChild("list", ImVec2{0.0F, 100.0F}, ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeY))
  {
    for (std::size_t i = 0; i < p.weather_patterns.size(); ++i)
    {
      ImGui::PushID(static_cast<int>(i));
      if (delete_button("Delete this weather pattern"))
      {
        app.pending_delete = PendingDelete{
          .kind = DeleteKind::kWeatherPattern,
          .index = i,
          .what = format<128>("weather pattern '%s'", p.weather_patterns[i].name.c_str()),
          .detail = "its tiers go with it, and every region naming it stops having weather"};
      }
      ImGui::SameLine();
      if (ImGui::Selectable(p.weather_patterns[i].name.c_str(), w.pattern == i))
      {
        w.pattern = i;
        w.tier = 0;
      }
      ImGui::SameLine();
      ImGui::TextDisabled("%u tier(s)", p.weather_patterns[i].count);
      ImGui::PopID();
    }
  }
  ImGui::EndChild();
  ImGui::PopID();

  w.pattern = std::min(w.pattern, p.weather_patterns.size() - 1);
  const WeatherPattern& chosen = p.weather_patterns[w.pattern];
  ImGui::SeparatorText(chosen.name.c_str());

  if (ImGui::Button("Add a tier"))
  {
    if (project::add_weather_tier(p, w.pattern, WeatherTier{.level = 1}))
    {
      app.project_modified = true;
    }
  }
  ImGui::SetItemTooltip("A threshold of gft's `rain_shed`, and what draws once the weather reaches it");

  const std::size_t first = chosen.first;
  const std::size_t count = chosen.count;
  ImGui::PushID("tiers");
  for (std::size_t i = 0; i < count; ++i)
  {
    const std::size_t at = first + i;
    if (at >= p.weather_tiers.size())
    {
      break;
    }
    ImGui::PushID(static_cast<int>(i));
    WeatherTier& t = p.weather_tiers[at];
    if (delete_button("Delete this tier"))
    {
      app.pending_delete = PendingDelete{
        .kind = DeleteKind::kWeatherTier,
        .index = i,
        .owner = w.pattern,
        .what = format<128>("a tier of '%s'", p.weather_patterns[w.pattern].name.c_str()),
        .detail = "the weather it drew stops at this threshold"};
    }
    ImGui::SameLine();
    const char* season = t.season.empty() ? "every season" : t.season.c_str();
    if (ImGui::TreeNodeEx(
          "tier",
          (w.tier == i) ? ImGuiTreeNodeFlags_DefaultOpen : ImGuiTreeNodeFlags_None,
          "at %d, %s: %s / %s",
          t.level,
          season,
          t.overlay.empty() ? "-" : t.overlay.c_str(),
          t.underlay.empty() ? "-" : t.underlay.c_str()))
    {
      w.tier = i;
      bool changed = false;
      changed |= season_combo(app, t.season);
      changed |= ImGui::DragInt("At rain_shed", &t.level, 1.0F, 0, 1000);
      ImGui::SetItemTooltip("This tier draws once a cell's rain_shed reaches this; the heaviest one wins");
      changed |= effect_combo(app, "Overlay", t.overlay);
      changed |= effect_combo(app, "Underlay", t.underlay);
      ImGui::SetItemTooltip("The impact splash -- the half gft has never managed to draw");
      ImGui::SeparatorText("What standing in it does");
      changed |= ImGui::DragInt("Cold", &t.statuses.cold, 1.0F, 0, 1000);
      changed |= ImGui::DragInt("Wet", &t.statuses.wet, 1.0F, 0, 1000);
      changed |= ImGui::DragInt("Slowed", &t.statuses.slowed, 1.0F, 0, 1000);
      changed |= ImGui::DragInt("Burning", &t.statuses.burning, 1.0F, 0, 1000);
      changed |= ImGui::DragInt("Poisoned", &t.statuses.poisoned, 1.0F, 0, 1000);
      if (changed)
      {
        app.project_modified = true;
      }
      ImGui::TreePop();
    }
    ImGui::PopID();
  }
  ImGui::PopID();

  // The lookup shown answering, which is what says the thresholds are what the author meant
  ImGui::SeparatorText("At a given rain_shed");
  ImGui::DragInt("rain_shed", &w.shed, 1.0F, 0, 1000);
  // The season the viewport is showing, so the lookup is answered for what is on screen
  const std::string_view season = view_season(app);
  const std::size_t t = level::tier_at(p.weather_patterns, p.weather_tiers, w.pattern, season, w.shed);
  if (t == level::kNoWeatherTier)
  {
    ImGui::TextDisabled("In %.*s at %d: nothing falls.", static_cast<int>(season.size()), season.data(), w.shed);
  }
  else
  {
    const WeatherTier& drawn = p.weather_tiers[t];
    ImGui::Text(
      "In %.*s at %d: %s over, %s under.",
      static_cast<int>(season.size()),
      season.data(),
      w.shed,
      drawn.overlay.empty() ? "nothing" : drawn.overlay.c_str(),
      drawn.underlay.empty() ? "nothing" : drawn.underlay.c_str());
  }
}

}  // namespace

void weather_window(App& app)
{
  WeatherWindow& w = app.weather;
  if (!w.open)
  {
    return;
  }
  if (!ImGui::Begin("Weather", &w.open))
  {
    ImGui::End();
    return;
  }
  // skip_while_busy ends the window itself, so this branch must NOT call End()
  if (skip_while_busy(app))
  {
    return;
  }
  if (ImGui::BeginTabBar("weather-tabs"))
  {
    if (ImGui::BeginTabItem("Effects"))
    {
      effects_section(app);
      ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("Patterns"))
    {
      patterns_section(app);
      ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
  }
  ImGui::End();
}

}  // namespace lvl::editor
