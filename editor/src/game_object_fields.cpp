/**
 * @copyright 2026-present Brian Cairl
 *
 * @file game_object_fields.cpp
 *
 * The fields of a game object, as the Object properties window shows them for the one selected.
 *
 * An object's strings are the project's, one copy for however many have them (project::intern_text), so
 * a field being typed in is kept apart (<code>TextEdit</code>) and put in the project once it is done
 * with rather than at every letter.
 */

// C++ Standard Library
#include <algorithm>
#include <array>
#include <cstdint>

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

constexpr ImVec4 kBad{1.0F, 0.45F, 0.4F, 1.0F};

/// A text field of game object <code>index</code>; <code>lines</code> over 0 makes it that many lines tall
void text_field(
  App& app,
  const char* label,
  std::size_t index,
  Text GameObject::*field,
  std::size_t longest,
  float lines = 0.0F)
{
  TextEdit& edit = app.game_object.text;
  const bool editing = edit.object == index and edit.field == field;
  const std::string_view shown =
    editing ? edit.text.view() : (app.project->game_objects[index].*field).view().substr(0, longest);
  char text[kMaxObjectDescription + 1] = {};
  LVL_ASSERT_LT(longest, sizeof(text));
  std::copy(shown.begin(), shown.end(), text);
  const bool changed = (lines > 0.0F)
    ? ImGui::InputTextMultiline(label, text, longest + 1, ImVec2{0.0F, ImGui::GetTextLineHeight() * lines})
    : ImGui::InputText(label, text, longest + 1);
  if (changed)
  {
    if (!editing)
    {
      commit_text_edit(app);
    }
    edit.object = index;
    edit.field = field;
    edit.text.assign(text);
    app.project_modified = true;
  }
  if (ImGui::IsItemDeactivated())
  {
    commit_text_edit(app);
  }
}

/// The combo of the levels an object can be in: the project's, and the open one before it is saved
bool level_combo(App& app, const char* label, Name& level)
{
  const project::Project& pr = *app.project;
  const Name here = open_level_name(app);
  const bool missing = project::find_level(pr, level.view()) == project::kNoLevel and level != here;
  bool changed = false;
  if (missing)
  {
    ImGui::PushStyleColor(ImGuiCol_Text, kBad);
  }
  const bool open = ImGui::BeginCombo(label, level.empty() ? "(none)" : level.c_str());
  if (missing)
  {
    ImGui::PopStyleColor();
  }
  if (open)
  {
    const auto offer = [&](const Name& name) {
      if (ImGui::Selectable(name.c_str(), level == name))
      {
        level = name;
        changed = true;
      }
    };
    if (project::find_level(pr, here.view()) == project::kNoLevel)
    {
      offer(here);
    }
    for (const project::LevelEntry& entry : pr.levels)
    {
      offer(entry.name);
    }
    ImGui::EndCombo();
  }
  return changed;
}

/// The path graph a character goes along, out of those of the level it is in, and whether it goes on doing so
bool path_fields(App& app, GameObject& object)
{
  const Name here = open_level_name(app);
  const bool walks = can_walk(object.kind, object.type.view());
  const bool wrong = !object.path.empty() and (!walks or !path_problem(app, object, here).empty());
  bool changed = false;
  if (wrong)
  {
    ImGui::PushStyleColor(ImGuiCol_Text, kBad);
  }
  const bool open = ImGui::BeginCombo("Path", object.path.empty() ? "(none)" : object.path.c_str());
  if (wrong)
  {
    ImGui::PopStyleColor();
  }
  if (open)
  {
    if (ImGui::Selectable("(none)", object.path.empty()))
    {
      object.path.clear();
      changed = true;
    }
    if (object.level != here)
    {
      ImGui::TextDisabled("Open level '%s' to choose one of its paths", object.level.c_str());
    }
    else if (walks)
    {
      for (const PathGraph& graph : app.level->graphs)
      {
        ImGui::PushID(&graph);
        if (!graph.name.empty() and ImGui::Selectable(graph.name.c_str(), object.path == graph.name.view()))
        {
          object.path = project::intern_text(*app.project, graph.name.view());
          changed = true;
        }
        ImGui::PopID();
      }
      if (app.level->graphs.empty())
      {
        ImGui::TextDisabled("This level has none: draw one with the Node (N) and Edge (K) tools");
      }
    }
    ImGui::EndCombo();
  }
  else
  {
    ImGui::SetItemTooltip(
      "The path graph it has, which a Patrol step of its behavior has it go along from the nearest node\n"
      "on, or gives it another. It waits at each node for as long as that says. A graph can be gone\n"
      "along by many.");
  }
  if (!object.path.empty())
  {
    changed |= ImGui::Checkbox("Repeat", &object.path_repeat);
    ImGui::SetItemTooltip("Around and around a loop, and back and forth along a line, unless it has one-way edges:\n"
                          "there it stops at the end. Without this it goes along it once.");
  }
  return changed;
}

bool drag_count(const char* label, std::uint32_t& value, float speed = 1.0F)
{
  return ImGui::DragScalar(label, ImGuiDataType_U32, &value, speed);
}

/// A row of 0-255 sliders, one per name
template <std::size_t N>
bool amount_sliders(const std::array<std::string_view, N>& names, std::array<std::uint8_t, N>& values)
{
  bool changed = false;
  for (std::size_t i = 0; i < N; ++i)
  {
    constexpr std::uint8_t kLow = 0;
    constexpr std::uint8_t kHigh = 255;
    changed |= ImGui::SliderScalar(names[i].data(), ImGuiDataType_U8, &values[i], &kLow, &kHigh);
  }
  return changed;
}

/**
 * @brief One of the blocks gft has a default for: a checkbox saying whether this object has its own
 *
 * Off leaves it out of the file, so the object follows the game's default rather than a copy of what
 * that was on the day it was made.
 */
template <typename T, typename FieldsT>
bool optional_block(const char* label, const char* help, std::optional<T>& value, FieldsT&& fields)
{
  ImGui::PushID(label);
  bool on = value.has_value();
  bool changed = false;
  if (ImGui::Checkbox(label, &on))
  {
    value = on ? std::optional<T>{T{}} : std::nullopt;
    changed = true;
  }
  ImGui::SetItemTooltip("%s", help);
  if (value.has_value())
  {
    ImGui::Indent();
    changed |= fields(*value);
    ImGui::Unindent();
  }
  ImGui::PopID();
  return changed;
}

/// The blocks only an object has
bool object_blocks(GameObject& object)
{
  bool changed = optional_block("Health", "Without it: 100 of 100.", object.health, [](HealthData& v) {
    bool c = drag_count("Value", v.value);
    c |= drag_count("Total", v.total);
    return c;
  });
  changed |= optional_block(
    "Stamina", "Without it: 1000, used 10 and recovered 5 at a time.", object.stamina, [](StaminaData& v) {
      bool c = drag_count("Total", v.total, 5.0F);
      c |= drag_count("Used", v.used, 5.0F);
      c |= drag_count("Use rate", v.use_rate);
      c |= drag_count("Cooling", v.cooling);
      c |= drag_count("Cooling rate", v.cooling_rate);
      return c;
    });
  changed |=
    optional_block("Speeds", "In world pixels a second. Without it: 10, 25 and 50.", object.speed, [](SpeedData& v) {
      bool c = ImGui::DragFloat("Slow", &v.slow_speed, 0.5F, 0.0F, 4096.0F, "%.1f");
      c |= ImGui::DragFloat("Move", &v.move_speed, 0.5F, 0.0F, 4096.0F, "%.1f");
      c |= ImGui::DragFloat("Fast", &v.fast_speed, 0.5F, 0.0F, 4096.0F, "%.1f");
      return c;
    });
  changed |=
    optional_block("Body", "What the physics pushes. Without it: 1 and 1.", object.physical, [](PhysicalData& v) {
      bool c = drag_count("Mass", v.mass);
      c |= drag_count("Inertia", v.inertia);
      return c;
    });
  changed |= optional_block(
    "Attributes", "Its resistances, and what it lends to whoever carries it.", object.attributes, [](AttributeData& v) {
      bool c = ImGui::DragFloat("Speed bonus", &v.speed_bonus, 0.005F, -1.0F, 4.0F, "%.2f");
      ImGui::SetItemTooltip("Added to the wearer's speed: 0.1 is a tenth faster");
      c |= ImGui::DragScalar("Bonus slots", ImGuiDataType_U8, &v.bonus_equipment_slots, 0.1F);
      ImGui::SetItemTooltip("Equipment slots this unlocks for whoever carries it, as far as their type allows");
      ImGui::SeparatorText("Resistances");
      c |= amount_sliders(kResistanceNames, v.resistances);
      return c;
    });
  changed |= optional_block("Gives off light", "A light that moves with it.", object.light, light_fields);
  changed |= optional_block("Starts moving", "In world pixels a second.", object.velocity, [](VelocityData& v) {
    bool c = ImGui::DragFloat2("Velocity", &v.x, 0.5F);
    c |= ImGui::DragFloat("Spin", &v.angular, 0.01F);
    return c;
  });
  return changed;
}

/// The fields only a static has
bool static_blocks(App& app, std::size_t index)
{
  GameObject& object = app.project->game_objects[index];
  bool changed = false;
  if (ImGui::BeginCombo("Starts", object.action.empty() ? "Active" : object.action.c_str()))
  {
    for (const std::string_view name : kActivityNames)
    {
      if (ImGui::Selectable(name.data(), object.action == name))
      {
        object.action = Text::stored(name.data());
        changed = true;
      }
    }
    ImGui::EndCombo();
  }
  ImGui::SetItemTooltip("The state it is in when the game starts, and so the sprite drawn for it here");
  text_field(app, "Floating text", index, &GameObject::description, kMaxObjectDescription, 4.0F);
  ImGui::SetItemTooltip(
    "Shown in a box above it while the player is beside it and facing it, as the map shows for the one\n"
    "selected. Pointing at the box and pressing the advance key (Enter) scrolls it a line at a time.\n"
    "Empty shows nothing. The file has it as \"description\".");
  changed |= optional_block(
    "Applies statuses", "What touching it does to whoever does.", object.status_applied, [](StatusData& v) {
      bool c = drag_count("Charge-up", v.chargeup);
      c |= amount_sliders(kStatusNames, v.effects);
      return c;
    });
  return changed;
}

/// How many objects play the animation set <code>name</code>
std::size_t players_of(const project::Project& pr, const Text& name)
{
  return static_cast<std::size_t>(std::count_if(
    pr.game_objects.begin(), pr.game_objects.end(), [&name](const GameObject& o) { return o.animations == name; }));
}

/// Opens the set an object plays in the Object animations window, or makes it one of its own
void animation_buttons(App& app, std::size_t index)
{
  project::Project& pr = *app.project;
  const GameObject& object = pr.game_objects[index];
  const std::size_t set = project::find_animation_set(pr, object.animations.view());
  const bool found = !object.animations.empty() and set != project::kNoAnimationSet;
  ImGui::BeginDisabled(!found);
  if (ImGui::SmallButton("Edit...##animations"))
  {
    edit_animation_set(app, set);
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  if (ImGui::SmallButton("New..."))
  {
    if (const std::size_t made = give_animation_set(app, index, project::kNoAnimationSet);
        made != project::kNoAnimationSet)
    {
      edit_animation_set(app, made);
    }
  }
  ImGui::SetItemTooltip("Makes it an empty animation set of its own, named after it, to fill in");
  if (const std::size_t players = found ? players_of(pr, object.animations) : 0; players > 1)
  {
    ImGui::SameLine();
    if (ImGui::SmallButton("Make its own"))
    {
      give_animation_set(app, index, set);
    }
    ImGui::SetItemTooltip(
      "%zu objects play this set, so editing it changes them all. This gives this one a copy.", players);
  }
}

/// What a static shows in each of its states, here rather than in a window, since there are but five
void static_animations(App& app, std::size_t index)
{
  project::Project& pr = *app.project;
  const Text& animations = pr.game_objects[index].animations;
  if (animations.empty())
  {
    // The usual start: a tree is one picture, and choosing it is all there is to say
    Name sequence;
    if (sequence_combo(app, "Sprite", sequence) and !sequence.empty())
    {
      if (const std::size_t made = give_animation_set(app, index, project::kNoAnimationSet);
          made != project::kNoAnimationSet)
      {
        fill_static_animations(app, pr.animations[made], sequence);
      }
    }
    ImGui::SetItemTooltip("Shows this sequence whatever it is doing, in an animation set made for it");
    return;
  }
  const std::size_t at = project::find_animation_set(pr, animations.view());
  if (at == project::kNoAnimationSet or pr.animations[at].kind != AnimationKind::kStatic)
  {
    return;
  }
  AnimationSet& set = pr.animations[at];
  if (!ImGui::TreeNodeEx("What it shows", ImGuiTreeNodeFlags_DefaultOpen))
  {
    return;
  }
  animation_season_combo(app);
  const std::string_view season = app.animation.season.view();
  const std::string_view starts =
    pr.game_objects[index].action.empty() ? std::string_view{"Active"} : pr.game_objects[index].action.view();
  for (const std::string_view state : kActivityNames)
  {
    ImGui::PushID(state.data());
    // Drawn from the season's own alone, so that one with nothing of its own says so
    const std::size_t binding = find_binding(set, state, {}, season);
    const std::size_t all_year = find_binding(set, state, {});
    AnimationEntry entry = (binding != kNoBinding) ? set.bindings[binding].entry
      : (all_year != kNoBinding)                   ? set.bindings[all_year].entry
                                                   : AnimationEntry{};
    Name frames = (binding == kNoBinding) ? Name{} : entry.frames;
    if (sequence_combo(app, state.data(), frames, season.empty() ? "(none)" : "(as all year)"))
    {
      entry.frames = frames;
      if (frames.empty())
      {
        clear_binding(set, state, {}, season);
      }
      else
      {
        set_binding(set, state, {}, entry, season);
      }
      app.project_modified = true;
    }
    if (state == starts)
    {
      ImGui::SameLine();
      ImGui::BeginDisabled(frames.empty());
      if (ImGui::SmallButton("All"))
      {
        fill_static_animations(app, set, frames, season);
      }
      ImGui::EndDisabled();
      ImGui::SetItemTooltip("Shows this one in every state: scenery that never changes");
    }
    ImGui::PopID();
  }
  ImGui::TreePop();
}

}  // namespace

bool light_fields(LightData& light)
{
  bool changed = ImGui::DragFloat("Radius (px)", &light.radius, 0.5F, 0.0F, 4096.0F, "%.0f");
  changed |= ImGui::SliderFloat("Intensity", &light.intensity, 0.0F, 1.0F, "%.2f");
  changed |= ImGui::SliderFloat("Flicker", &light.flicker, 0.0F, 1.0F, "%.2f", ImGuiSliderFlags_AlwaysClamp);
  ImGui::SetItemTooltip("How much of its intensity it loses at its dimmest, as a flame does: 0 is a steady light.\n"
                        "View > Animate shows it on the map.");
  return changed;
}

/// The combo of the types gft has for a kind, keeping one it does not
bool game_object_type_combo(const char* label, GameObjectKind kind, Text& type)
{
  if (kind == GameObjectKind::kLight)
  {
    return false;
  }
  bool changed = false;
  const bool unknown = !known_type(kind, type.view());
  if (unknown)
  {
    ImGui::PushStyleColor(ImGuiCol_Text, kBad);
  }
  const bool open = ImGui::BeginCombo(label, type.empty() ? "(none)" : type.c_str());
  if (unknown)
  {
    ImGui::PopStyleColor();
  }
  if (open)
  {
    const auto offer = [&](std::string_view name) {
      if (ImGui::Selectable(name.data(), type == name))
      {
        type = Text::stored(name.data());
        changed = true;
      }
    };
    if (kind == GameObjectKind::kObject)
    {
      std::for_each(kObjectTypeNames.begin(), kObjectTypeNames.end(), offer);
    }
    else
    {
      std::for_each(kStaticTypeNames.begin(), kStaticTypeNames.end(), offer);
    }
    ImGui::EndCombo();
  }
  return changed;
}

/// The combo of the project's animation sets of the shape a kind plays, keeping one it does not have
bool game_object_animations_combo(App& app, const char* label, GameObjectKind kind, Text& animations)
{
  if (kind == GameObjectKind::kLight)
  {
    return false;
  }
  project::Project& pr = *app.project;
  bool changed = false;
  const bool missing =
    !animations.empty() and project::find_animation_set(pr, animations.view()) == project::kNoAnimationSet;
  if (missing)
  {
    ImGui::PushStyleColor(ImGuiCol_Text, kBad);
  }
  const bool open = ImGui::BeginCombo(label, animations.empty() ? "(none)" : animations.c_str());
  if (missing)
  {
    ImGui::PopStyleColor();
    if (!open)
    {
      ImGui::SetItemTooltip(
        "This project has no animation set of that name, so there is nothing to draw it with here.\n"
        "A path is read by the game as it is; import the file in Object animations to see it.");
    }
  }
  if (open)
  {
    if (ImGui::Selectable("(none)", animations.empty()))
    {
      animations.clear();
      changed = true;
    }
    const AnimationKind wanted = (kind == GameObjectKind::kStatic) ? AnimationKind::kStatic : AnimationKind::kObject;
    std::size_t offered = 0;
    for (const AnimationSet& set : pr.animations)
    {
      if (set.kind != wanted)
      {
        continue;
      }
      ++offered;
      if (ImGui::Selectable(set.name.c_str(), animations == set.name.view()))
      {
        animations = project::intern_text(pr, set.name.view());
        changed = true;
      }
      if (ImGui::IsItemHovered())
      {
        GameObject shown = make_game_object(kind);
        shown.animations = project::intern_text(pr, set.name.view());
        if (ImGui::BeginTooltip())
        {
          game_object_image(app, shown, 64.0F);
          ImGui::EndTooltip();
        }
      }
    }
    if (offered == 0)
    {
      ImGui::TextDisabled("No %s animation sets: make or import one in Object animations", enum_name(kind).data());
    }
    ImGui::EndCombo();
  }
  return changed;
}

std::size_t give_animation_set(App& app, std::size_t index, std::size_t copied)
{
  project::Project& pr = *app.project;
  GameObject& object = pr.game_objects[index];
  Name name = object.name;
  for (std::size_t n = 1; project::find_animation_set(pr, name.view()) != project::kNoAnimationSet; ++n)
  {
    name.assign(format<64>("%.56s_%zu", object.name.c_str(), n));
  }
  const std::size_t made = project::add_animation_set(pr, name.view());
  if (made == project::kNoAnimationSet)
  {
    report(app, Status::error("the project already holds %zu animation sets", project::kMaxAnimationSets));
    return made;
  }
  AnimationSet& set = pr.animations[made];
  set.kind = (object.kind == GameObjectKind::kStatic) ? AnimationKind::kStatic : AnimationKind::kObject;
  if (copied < made)
  {
    const AnimationSet& from = pr.animations[copied];
    set.kind = from.kind;
    set.preview = from.preview;
    set.has_preview = from.has_preview;
    set.bindings.assign(from.bindings.begin(), from.bindings.end());
  }
  object.animations = project::intern_text(pr, name.view());
  app.project_modified = true;
  return made;
}

void game_object_fields(App& app, std::size_t index)
{
  project::Project& pr = *app.project;
  GameObjectWindow& w = app.game_object;
  GameObject& object = pr.game_objects[index];
  bool changed = false;
  if (w.text.object != index)
  {
    commit_text_edit(app);
  }

  if (const FixedString<192> problem = game_object_problem(app, index); !problem.empty())
  {
    ImGui::PushStyleColor(ImGuiCol_Text, kBad);
    ImGui::TextWrapped("%s", problem.c_str());
    ImGui::PopStyleColor();
  }
  game_object_image(app, object, 64.0F);
  ImGui::SameLine();
  ImGui::BeginGroup();
  if (ImGui::Button("Clone"))
  {
    // Another object is in hand from here on, and this one's fields may have moved
    duplicate_game_object(app, index);
    ImGui::EndGroup();
    return;
  }
  ImGui::SetItemTooltip("Another just like it, beside it, with copies of everything it carries");
  ImGui::SameLine();
  if (ImGui::Button("Place more like it"))
  {
    place_more_like(app, index);
  }
  ImGui::SetItemTooltip(
    "Has the Object tool (O) place these wherever the map is clicked, until Escape or a right click");
  if (ImGui::Button("Scatter it..."))
  {
    scatter_game_object(app, index);
  }
  ImGui::SetItemTooltip("Adds it to the chosen scatter profile, which stands copies of it all over the map");
  ImGui::EndGroup();

  // Applied once typing ends rather than per letter: the names on the way to the one meant may be
  // other objects', and everything carrying this one is rewritten with it
  if (w.renaming != index)
  {
    w.rename = object.name;
  }
  input_text("Name", w.rename);
  if (ImGui::IsItemActive())
  {
    w.renaming = index;
  }
  if (ImGui::IsItemDeactivated())
  {
    rename_game_object(app, index, w.rename.view());
    w.renaming = kNoGameObject;
  }

  const std::size_t carrier = project::carrier_of(pr, index);
  if (carrier != kNoGameObject)
  {
    ImGui::Text("Carried by '%s'", pr.game_objects[carrier].name.c_str());
    ImGui::SameLine();
    if (ImGui::SmallButton("Select"))
    {
      select_game_object(app, carrier);
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Put down"))
    {
      project::unequip(pr, index);
      changed = true;
    }
  }
  else
  {
    changed |= level_combo(app, "Level", object.level);
    ImGui::SetItemTooltip("Where it is until something in the game moves it. It is only seen and only acts\n"
                          "while the player is in the same level, and is kept as it was meanwhile.");
    changed |= ImGui::DragFloat2("Position (px)", &object.x, 0.5F, 0.0F, 0.0F, "%.1f");
    ImGui::SetItemTooltip(
      "In world pixels, as the game measures it. Here a cell is %d x %d.",
      app.level->settings.cell_width,
      app.level->settings.cell_height);
    if (object.level == open_level_name(app) and ImGui::SmallButton("Center the view on it"))
    {
      center_view_on_object(app, index);
    }
  }
  if (object.kind == GameObjectKind::kLight)
  {
    LightData light = object.light.value_or(LightData{});
    if (light_fields(light))
    {
      object.light = light;
      changed = true;
    }
  }
  else
  {
    changed |= ImGui::SliderAngle("Rotation", &object.angle, -180.0F, 180.0F);
    if (game_object_type_combo("Type", object.kind, object.type))
    {
      // Only where nothing has been said of it: how it starts may be on purpose
      object.action = object.action.empty() ? starting_action(object.kind, object.type.view()) : object.action;
      changed = true;
    }
    if (object.kind == GameObjectKind::kStatic)
    {
      ImGui::SetItemTooltip("Basic and Portal only open and shut. A Cache drops all that is in it when the player\n"
                            "interacts with it, as a shaken tree does. A Chest opens for things to be taken from it\n"
                            "and put in.");
    }
    changed |= game_object_animations_combo(app, "Animations", object.kind, object.animations);
    animation_buttons(app, index);
    if (object.kind == GameObjectKind::kStatic)
    {
      static_animations(app, index);
    }
    text_field(app, "Label", index, &GameObject::label, kMaxObjectLabel);
    ImGui::SetItemTooltip("What the player is shown");
    text_field(app, "Material", index, &GameObject::material, kMaxObjectWord);
    ImGui::SetItemTooltip("What it sounds like: one of the project's materials, or of the game's own");
    if (carrier == kNoGameObject)
    {
      text_field(app, "Spawn at", index, &GameObject::spawn, kMaxObjectWord);
      ImGui::SetItemTooltip("The name or type of a marker to start at instead of the position above.\n"
                            "Empty starts it where it is placed.");
    }
    if (carrier == kNoGameObject and (can_walk(object.kind, object.type.view()) or !object.path.empty()))
    {
      changed |= path_fields(app, object);
    }
    if (can_talk(object.kind, object.type.view()) or !object.dialogues.empty())
    {
      changed |= object_dialogues(app, index);
    }
    if (object.kind == GameObjectKind::kObject)
    {
      changed |= object_behavior(app, index);
    }
    equipment_section(app, index);
    // Handing things about, or renaming, may have moved the list this one is in
    if (index >= pr.game_objects.size())
    {
      return;
    }
    ImGui::SeparatorText("Properties");
    changed |= (pr.game_objects[index].kind == GameObjectKind::kObject) ? object_blocks(pr.game_objects[index])
                                                                        : static_blocks(app, index);
  }
  text_field(app, "Group", index, &GameObject::group, kMaxObjectWord);
  ImGui::SetItemTooltip("The folder it is listed in here. It means nothing to the game.");
  if (const std::string_view extra = pr.game_objects[index].extra; !extra.empty())
  {
    ImGui::SeparatorText("Also in its file");
    ImGui::TextWrapped("%.*s", static_cast<int>(extra.size()), extra.data());
    ImGui::SetItemTooltip("Settings of the game's that this build of lvl has no field for. They are kept as they are.");
  }
  ImGui::Separator();
  if (ImGui::Button("Delete"))
  {
    request_delete_game_object(app, index);
  }
  app.project_modified |= changed;
}

}  // namespace lvl::editor
