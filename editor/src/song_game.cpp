/**
 * @copyright 2026-present Brian Cairl
 *
 * @file song_game.cpp
 *
 * What the open song does about the game that it is played in: which of its parameters follow something there, which
 * scene plays when, and sliders that stand in for the game while it is worked on.
 */

// C++ Standard Library
#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

// Dear ImGui
#include <imgui.h>

// LVL
#include "songs.hpp"

namespace lvl::editor
{
namespace
{

using sound::GameSignal;
using sound::Song;

constexpr ImVec4 kWarning{0.95F, 0.75F, 0.35F, 1.0F};
constexpr ImVec4 kHolds{0.45F, 0.75F, 0.50F, 1.0F};

[[nodiscard]] const char* signal_help(GameSignal signal)
{
  constexpr std::array<const char*, sound::kGameSignalCount> kHelp{
    "0 at midnight, 1 at noon, and 1 wherever there is no night",
    "How hard it is raining or snowing where the player is",
    "How hard the wind blows where the player is.\nThe usual wind of a level is 0.5, and less where the ground is in "
    "its way.",
    "0 while it is as warm as it gets, 1 while it is as cold",
    "How much of the year has gone by: winter, spring, summer and autumn, a quarter each",
    "How fast the player is going: 0 standing, 1 running",
    "How close the closest of those after the player is: 1 within reach.\nOne that only follows them counts half."};
  return kHelp[static_cast<std::size_t>(signal)];
}

/// How a slider writes what a signal is
[[nodiscard]] const char* signal_format(GameSignal signal, float value)
{
  if (signal != GameSignal::kSeason)
  {
    return "%.2f";
  }
  constexpr std::array kSeasons{"%.2f winter", "%.2f spring", "%.2f summer", "%.2f autumn"};
  return kSeasons[std::min<std::size_t>(static_cast<std::size_t>(std::max(0.0F, value) * 4.0F), kSeasons.size() - 1)];
}

/// Chooses one of the signals; true if another was
bool signal_combo(const char* label, float width, GameSignal& signal)
{
  bool changed = false;
  ImGui::SetNextItemWidth(width);
  if (ImGui::BeginCombo(label, sound::describe(signal).label))
  {
    for (std::size_t i = 0; i < sound::kGameSignalCount; ++i)
    {
      const auto each = static_cast<GameSignal>(i);
      if (ImGui::Selectable(sound::describe(each).label, each == signal))
      {
        changed = changed or each != signal;
        signal = each;
      }
      ImGui::SetItemTooltip("%s", signal_help(each));
    }
    ImGui::EndCombo();
  }
  else
  {
    ImGui::SetItemTooltip("%s", signal_help(signal));
  }
  return changed;
}

/// Stands in for the game
void signal_sliders(App& app)
{
  SongWindow& w = app.song;
  info_header(
    "Try it out",
    "In the game, a song is told how things are with the player. Here these sliders tell it, so that what it does "
    "about "
    "that can be heard. They are no part of the song.\n\n"
    "What follows one of them takes a moment to get there. A scene changes as the next bar begins.");
  for (std::size_t i = 0; i < sound::kGameSignalCount; ++i)
  {
    const auto signal = static_cast<GameSignal>(i);
    const bool used =
      std::ranges::any_of(
        w.song.all_modulations(), [signal](const sound::Modulation& m) { return m.signal == signal; }) or
      std::ranges::any_of(w.song.all_scene_rules(), [signal](const sound::SceneRule& r) { return r.signal == signal; });
    ImGui::PushID(static_cast<int>(i));
    ImGui::SetNextItemWidth(260.0F);
    // Those that nothing goes by are there, but do nothing
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * (used ? 1.0F : 0.5F));
    ImGui::SliderFloat(
      sound::describe(signal).label,
      &w.signals[i],
      0.0F,
      1.0F,
      signal_format(signal, w.signals[i]),
      ImGuiSliderFlags_AlwaysClamp);
    ImGui::PopStyleVar();
    ImGui::SetItemTooltip("%s%s", signal_help(signal), used ? "" : "\nNothing in this song goes by it.");
    ImGui::PopID();
  }
  if (ImGui::Button("Back to usual"))
  {
    w.signals = sound::default_game_signals();
  }
  ImGui::SetItemTooltip("Daylight, and nothing else going on");
}

void rule_list(App& app)
{
  SongWindow& w = app.song;
  Song& song = w.song;
  info_header(
    "Which scene plays",
    "As each bar begins, the first of these that is so says which scene plays. While none is, it is the first scene in "
    "the game, and here the one you chose.\n\n"
    "From the greater to the less goes round: a season from 0.75 to 0.25 is autumn and winter.\n\n"
    "One that is so stays so until it is a little out of its range, or it would go back and forth at the edge of it.");
  ImGui::Checkbox("Go by these while it plays here", &w.follow_rules);
  ImGui::SetItemTooltip("Off, the scene you choose above is the one that plays");
  std::size_t gone = sound::kNoElement;
  std::size_t up = 0;
  bool found = false;
  ImGui::PushID("rules");
  for (std::size_t i = 0; i < song.scene_rule_count; ++i)
  {
    sound::SceneRule& rule = song.scene_rules[i];
    const float value = w.signals[static_cast<std::size_t>(rule.signal)];
    const bool holds = !found and sound::holds(rule, value);
    found = found or holds;
    ImGui::PushID(static_cast<int>(i));
    if (ImGui::SmallButton("x##delete"))
    {
      gone = i;
    }
    ImGui::SetItemTooltip("Delete it. Ctrl+Z brings it back.");
    ImGui::SameLine();
    ImGui::BeginDisabled(i == 0);
    if (ImGui::ArrowButton("##up", ImGuiDir_Up))
    {
      up = i;
    }
    ImGui::SetItemTooltip("Before the one above it");
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (signal_combo("##signal", 100.0F, rule.signal))
    {
      song_changed(app, "Scene rule");
    }
    ImGui::SameLine();
    ImGui::TextUnformatted("from");
    ImGui::SameLine();
    // Not to be kept in order, as it may go round
    bool moved = false;
    ImGui::SetNextItemWidth(90.0F);
    moved |= ImGui::SliderFloat(
      "##from", &rule.from, 0.0F, 1.0F, signal_format(rule.signal, rule.from), ImGuiSliderFlags_AlwaysClamp);
    ImGui::SameLine();
    ImGui::TextUnformatted("to");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(90.0F);
    // Up to where a season begins is all of the one before
    moved |= ImGui::SliderFloat(
      "##to", &rule.to, 0.0F, 1.0F, signal_format(rule.signal, rule.to - 0.001F), ImGuiSliderFlags_AlwaysClamp);
    if (moved)
    {
      song_changed(app, "Scene rule");
    }
    ImGui::SameLine();
    ImGui::TextUnformatted("plays");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(110.0F);
    if (ImGui::BeginCombo("##scene", song.scenes[rule.scene].c_str()))
    {
      for (std::size_t s = 0; s < song.scene_count; ++s)
      {
        ImGui::PushID(static_cast<int>(s));
        if (ImGui::Selectable(song.scenes[s].c_str(), s == rule.scene) and s != rule.scene)
        {
          rule.scene = static_cast<std::uint8_t>(s);
          song_changed(app, "Scene rule");
        }
        ImGui::PopID();
      }
      ImGui::EndCombo();
    }
    if (holds)
    {
      ImGui::SameLine();
      ImGui::TextColored(kHolds, "now");
    }
    ImGui::PopID();
  }
  ImGui::PopID();
  ImGui::BeginDisabled(song.scene_rule_count >= sound::kMaxSceneRules);
  if (ImGui::Button("Add a rule"))
  {
    add_scene_rule(app);
  }
  ImGui::EndDisabled();
  if (song.scene_count < 2)
  {
    ImGui::SameLine();
    ImGui::TextDisabled("There is only one scene. \"+\" beside it makes another.");
  }
  if (gone != sound::kNoElement)
  {
    sound::remove_scene_rule(song, gone);
    song_changed(app, "Delete scene rule");
  }
  else if (up > 0)
  {
    std::swap(song.scene_rules[up], song.scene_rules[up - 1]);
    song_changed(app, "Order scene rules");
  }
}

/// Everything that follows something, of all the elements: each is also beside the parameter itself
void modulation_list(App& app)
{
  SongWindow& w = app.song;
  Song& song = w.song;
  info_header(
    "What follows the game",
    "A parameter that follows one of those above goes from one value to another with it, in place of the value it "
    "has.\n"
    "\n"
    "To have one follow something, select its element on the left and press the \"~\" before the parameter. A few "
    "cannot, "
    "such as which instrument it is.");
  if (song.modulation_count == 0)
  {
    ImGui::TextDisabled("Nothing yet.");
  }
  std::size_t gone = sound::kNoElement;
  ImGui::PushID("modulations");
  for (std::size_t i = 0; i < song.modulation_count; ++i)
  {
    const sound::Modulation& m = song.modulations[i];
    const sound::Element& element = song.elements[m.element];
    ImGui::PushID(static_cast<int>(i));
    if (ImGui::SmallButton("x##delete"))
    {
      gone = i;
    }
    ImGui::SetItemTooltip("Have it be what it is set to again. Ctrl+Z brings this back.");
    ImGui::SameLine();
    if (ImGui::Selectable(
          format<160>(
            "%s: %s follows %s, from %g to %g###row",
            element.name.c_str(),
            param_label(element.type, m.param).c_str(),
            sound::describe(m.signal).label,
            static_cast<double>(m.from),
            static_cast<double>(m.to)),
          w.element == m.element))
    {
      select_element(app, m.element);
    }
    ImGui::PopID();
  }
  ImGui::PopID();
  if (gone != sound::kNoElement)
  {
    const sound::Modulation m = song.modulations[gone];
    static_cast<void>(sound::remove_modulation(song, m.element, m.param));
    song_changed(app, "Stop following");
  }
}

}  // namespace

FixedString<32> param_label(sound::ElementType type, std::size_t param)
{
  FixedString<32> label{std::string_view{sound::describe(type).params[param].name}};
  std::ranges::replace(label.data, '_', ' ');
  return label;
}

bool param_slider(const char* label, const sound::ParamDesc& param, float& value)
{
  if (param.step == 1.0F)
  {
    int whole = static_cast<int>(std::lround(value));
    const bool changed = ImGui::SliderInt(
      label, &whole, static_cast<int>(param.min), static_cast<int>(param.max), "%d", ImGuiSliderFlags_AlwaysClamp);
    if (changed)
    {
      value = static_cast<float>(whole);
    }
    return changed;
  }
  // Times are worth more care near nothing
  const bool time = param.min > 0.0F and param.max / param.min > 100.0F;
  return ImGui::SliderFloat(
    label,
    &value,
    param.min,
    param.max,
    time ? "%.3f" : "%.2f",
    ImGuiSliderFlags_AlwaysClamp | (time ? ImGuiSliderFlags_Logarithmic : ImGuiSliderFlags_None));
}

void follow_signal(App& app, std::size_t element, std::size_t param, GameSignal signal)
{
  Song& song = app.song.song;
  sound::Modulation m{
    .signal = signal, .element = static_cast<std::uint8_t>(element), .param = static_cast<std::uint8_t>(param)};
  if (const sound::Modulation* const was = sound::find_modulation(song, element, param); was != nullptr)
  {
    m.from = was->from;
    m.to = was->to;
  }
  else
  {
    // From what it is to whichever end is further off, so that it does something and starts from where it was
    const sound::ParamDesc& desc = sound::describe(song.elements[element].type).params[param];
    m.from = song.elements[element].params[param];
    m.to = (desc.max - m.from >= m.from - desc.min) ? desc.max : desc.min;
  }
  const sound::Status set = sound::set_modulation(song, m);
  report(app, audio::to_status(set));
  if (set.ok())
  {
    song_changed(app, "Follow the game");
  }
}

bool follow_button(App& app, std::size_t element, std::size_t param)
{
  Song& song = app.song.song;
  const sound::ParamDesc& desc = sound::describe(song.elements[element].type).params[param];
  const ImVec2 size{ImGui::GetFrameHeight(), ImGui::GetFrameHeight()};
  if (desc.fixed)
  {
    ImGui::Dummy(size);
    return false;
  }
  const sound::Modulation* const m = sound::find_modulation(song, element, param);
  if (m != nullptr)
  {
    ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
  }
  if (ImGui::Button("~##follow", size))
  {
    ImGui::OpenPopup("##following");
  }
  if (m != nullptr)
  {
    ImGui::PopStyleColor();
    ImGui::SetItemTooltip(
      "It follows %s, from %g to %g",
      sound::describe(m->signal).label,
      static_cast<double>(m->from),
      static_cast<double>(m->to));
  }
  else
  {
    ImGui::SetItemTooltip("Have it follow something in the game");
  }
  if (ImGui::BeginPopup("##following"))
  {
    ImGui::TextDisabled("%s follows", param_label(song.elements[element].type, param).c_str());
    for (std::size_t i = 0; i < sound::kGameSignalCount; ++i)
    {
      const auto signal = static_cast<GameSignal>(i);
      const bool follows = m != nullptr and m->signal == signal;
      if (ImGui::RadioButton(sound::describe(signal).label, follows) and !follows)
      {
        follow_signal(app, element, param, signal);
      }
      ImGui::SetItemTooltip("%s", signal_help(signal));
    }
    // Which there may be only since the line above
    if (const sound::Modulation* const now = sound::find_modulation(song, element, param); now != nullptr)
    {
      ImGui::Separator();
      sound::Modulation changed = *now;
      ImGui::SetNextItemWidth(160.0F);
      bool moved = param_slider("at 0", desc, changed.from);
      ImGui::SetNextItemWidth(160.0F);
      moved = param_slider("at 1", desc, changed.to) or moved;
      if (moved and sound::set_modulation(song, changed).ok())
      {
        song_changed(app, "Follow the game");
      }
      if (ImGui::Button("Stop following"))
      {
        static_cast<void>(sound::remove_modulation(song, element, param));
        song_changed(app, "Stop following");
        ImGui::CloseCurrentPopup();
      }
    }
    ImGui::EndPopup();
  }
  return sound::find_modulation(song, element, param) != nullptr;
}

void add_scene_rule(App& app)
{
  SongWindow& w = app.song;
  // The scene that is looked at, if it is not the one that plays when no rule is so
  const std::size_t scene = (w.scene > 0) ? w.scene : w.song.scene_count - 1;
  const sound::Status added = sound::add_scene_rule(w.song, {.scene = static_cast<std::uint8_t>(scene)});
  report(app, audio::to_status(added));
  if (added.ok())
  {
    song_changed(app, "Add scene rule");
  }
}

void song_game(App& app)
{
  if (!ImGui::BeginChild("##game", ImVec2{0.0F, 0.0F}, ImGuiChildFlags_None, ImGuiWindowFlags_NoNavInputs))
  {
    ImGui::EndChild();
    return;
  }
  app.song.game_shown = true;
  if (app.song.song.one_shot)
  {
    ImGui::PushTextWrapPos();
    ImGui::TextColored(
      kWarning,
      "The game renders a sound once, as it starts, so nothing here changes how it is heard there. It is for songs.");
    ImGui::PopTextWrapPos();
  }
  signal_sliders(app);
  rule_list(app);
  modulation_list(app);
  ImGui::EndChild();
}

}  // namespace lvl::editor
