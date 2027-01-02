/**
 * @copyright 2027-present Brian Cairl
 *
 * @file behavior_fields.cpp
 *
 * What a step of the open behavior is about: its fields, each offering what the project has of that kind, and what
 * there is to be said against what was typed.
 *
 * Everything can be typed as well as chosen, as the game goes by names, and a thing may be made after the step that is
 * about it.
 */

// C++ Standard Library
#include <algorithm>
#include <array>

// Dear ImGui
#include <imgui.h>

// LVL
#include "behaviors.hpp"
#include "lvl/dialogue/dialogue_io.hpp"
#include "lvl/project/game_objects.hpp"

namespace lvl::editor
{
namespace
{

using behavior::Behavior;
using behavior::Check;
using behavior::Event;
using behavior::Field;
using behavior::Fields;
using behavior::kNone;
using behavior::Node;
using behavior::NodeType;
using behavior::Who;

/// What a name is the name of
enum class Names : std::uint8_t
{
  kOwnFact,
  kDialogueFact,
  kDialogueStep,
  kPlace,
  kItem,
  kSeason,
  kLevel,
  kSignal,
  kStatic,
  kObject,
  kPath,
};

[[nodiscard]] Names names_of(const Node& node)
{
  if (behavior::fields_of(node).has(Field::kCheck))
  {
    switch (node.check)
    {
    case Check::kDialogueFact:
      return Names::kDialogueFact;
    case Check::kDialogueVisits:
      return Names::kDialogueStep;
    case Check::kPlaceDistance:
      return Names::kPlace;
    case Check::kCarries:
      return Names::kItem;
    case Check::kSeason:
      return Names::kSeason;
    case Check::kWorld:
      return Names::kLevel;
    default:
      return Names::kOwnFact;
    }
  }
  switch (node.type)
  {
  case NodeType::kOn:
    return (node.event == Event::kSignal) ? Names::kSignal : Names::kItem;
  case NodeType::kGo:
    return Names::kPlace;
  case NodeType::kPatrol:
    return Names::kPath;
  case NodeType::kRemember:
    return node.of_dialogue ? Names::kDialogueFact : Names::kOwnFact;
  case NodeType::kSignal:
    return Names::kSignal;
  case NodeType::kSwitch:
    return Names::kStatic;
  default:
    return Names::kItem;
  }
}

[[nodiscard]] const char* name_kind(Names names)
{
  constexpr std::array<const char*, 11> kLabels = {
    "fact",
    "fact of a dialogue",
    "step of a dialogue",
    "place",
    "item",
    "season",
    "level",
    "signal",
    "static",
    "object",
    "path in this level"};
  return kLabels[static_cast<std::size_t>(names)];
}

/// Calls <code>fn</code> with each name there is of a kind
template <typename Fn> void each_name(const App& app, Names names, Fn&& fn)
{
  const project::Project& pr = *app.project;
  const BehaviorWindow& w = app.behavior;
  const auto each_hint = [&fn](const BehaviorHints::Names& hints) {
    std::ranges::for_each(hints.all(), [&fn](const Name& name) { fn(name.view()); });
  };
  switch (names)
  {
  case Names::kOwnFact:
    std::ranges::for_each(w.behavior.all_facts(), [&fn](const behavior::Fact& fact) { fn(fact.name.view()); });
    break;
  case Names::kDialogueFact:
    each_hint(w.hints.facts);
    break;
  case Names::kDialogueStep:
    each_hint(w.hints.steps);
    break;
  case Names::kPlace: {
    fn("home");
    for (const project::LevelEntry& level : pr.levels)
    {
      const auto each = [&](const Name* places, std::size_t count) {
        for (std::size_t i = 0; i < count; ++i)
        {
          fn(FixedString<160>{format<160>("%s.%s", level.name.c_str(), places[i].c_str())}.view());
        }
      };
      each(project::markers_of(pr, level), level.marker_count);
      each(project::portals_of(pr, level), level.portal_count);
    }
    break;
  }
  case Names::kItem:
  case Names::kObject:
    for (const level::GameObject& object : pr.game_objects)
    {
      const bool item =
        object.kind == level::GameObjectKind::kObject and !level::can_talk(object.kind, object.type.view());
      if (names == Names::kItem ? item : object.kind == level::GameObjectKind::kObject)
      {
        fn(object.name.view());
      }
    }
    break;
  case Names::kStatic:
    for (const level::GameObject& object : pr.game_objects)
    {
      if (object.kind == level::GameObjectKind::kStatic)
      {
        fn(object.name.view());
      }
    }
    break;
  case Names::kPath:
    // Those of other levels are not in memory to look at
    std::ranges::for_each(app.level->graphs, [&fn](const level::PathGraph& graph) {
      if (!graph.name.empty())
      {
        fn(graph.name.view());
      }
    });
    break;
  case Names::kSeason:
    std::ranges::for_each(pr.seasons, [&fn](const level::Season& season) { fn(season.name.view()); });
    break;
  case Names::kLevel:
    std::ranges::for_each(pr.levels, [&fn](const project::LevelEntry& level) { fn(level.name.view()); });
    break;
  case Names::kSignal:
    each_hint(w.hints.events);
    for (const Node& node : w.behavior.all_nodes())
    {
      if (node.type == NodeType::kSignal and !node.text.empty())
      {
        fn(node.text.view());
      }
    }
    break;
  }
}

/// Whether there is anything of that kind by a name; also where that cannot be told
/// Whether whoever has the open behavior is in the open level, and nobody is anywhere else
[[nodiscard]] bool is_of_this_level(const App& app)
{
  const Name here = open_level_name(app);
  bool any = false;
  for (const level::GameObject& object : app.project->game_objects)
  {
    if (has_open_behavior(app, object))
    {
      any = true;
      if (object.level != here)
      {
        return false;
      }
    }
  }
  return any;
}

[[nodiscard]] bool is_known(const App& app, Names names, std::string_view name)
{
  const BehaviorHints& hints = app.behavior.hints;
  // Others may call out as well, and facts are looked for by the behavior itself
  const bool unsure = names == Names::kSignal or names == Names::kOwnFact or
    (names == Names::kDialogueFact and (!hints.any or hints.facts.full)) or
    (names == Names::kDialogueStep and (!hints.any or hints.steps.full)) or
    (names == Names::kPath and !is_of_this_level(app));
  bool known = unsure;
  each_name(app, names, [&](std::string_view each) {
    // A marker goes by its own name as well as by that and its level's
    const std::size_t dot = each.find('.');
    known = known or each == name or
      (names == Names::kPlace and dot != std::string_view::npos and each.substr(dot + 1) == name);
  });
  return known;
}

/// A name that is typed, or chosen from those there are
template <std::size_t N>
bool name_field(App& app, const char* label, const char* hint, Names names, FixedString<N>& text)
{
  ImGui::PushID(label);
  const float arrow = ImGui::GetFrameHeight();
  const bool wrong = !text.empty() and !is_known(app, names, text.view());
  if (wrong)
  {
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4{1.0F, 0.45F, 0.4F, 1.0F});
  }
  ImGui::SetNextItemWidth(ImGui::CalcItemWidth() - arrow);
  bool changed = ImGui::InputTextWithHint("##text", hint, text.data, FixedString<N>::capacity());
  if (wrong)
  {
    ImGui::PopStyleColor();
    ImGui::SetItemTooltip("There is no such %s", name_kind(names));
  }
  ImGui::SameLine(0.0F, 0.0F);
  if (ImGui::BeginCombo("##choose", nullptr, ImGuiComboFlags_NoPreview | ImGuiComboFlags_HeightLarge))
  {
    if (ImGui::IsWindowAppearing())
    {
      look_for_hints(app);
    }
    int n = 0;
    each_name(app, names, [&](std::string_view each) {
      const FixedString<160> shown{each};
      ImGui::PushID(n++);
      if (ImGui::Selectable(shown.c_str(), text == each) and text != each)
      {
        text.assign(each);
        changed = true;
      }
      ImGui::PopID();
    });
    if (n == 0)
    {
      ImGui::TextDisabled(
        (names == Names::kDialogueFact or names == Names::kDialogueStep)
          ? "None: it is for the dialogues of whoever has this"
          : (names == Names::kPath) ? "This level has none: draw one with the Node (N) and Edge (K) tools"
                                    : "There is none yet");
    }
    ImGui::EndCombo();
  }
  ImGui::SameLine(0.0F, ImGui::GetStyle().ItemInnerSpacing.x);
  ImGui::TextUnformatted(label);
  ImGui::PopID();
  return changed;
}

/// A combo of all there is of an enum; true if another was chosen
template <typename E, typename LabelT>
bool enum_combo(const char* label, E& value, LabelT&& label_of, std::size_t count, E skip)
{
  bool changed = false;
  if (ImGui::BeginCombo(label, label_of(value), ImGuiComboFlags_HeightLarge))
  {
    for (std::size_t i = 0; i < count; ++i)
    {
      const auto each = static_cast<E>(i);
      if (each != skip and ImGui::Selectable(label_of(each), each == value) and each != value)
      {
        value = each;
        changed = true;
      }
    }
    ImGui::EndCombo();
  }
  return changed;
}

bool amount(const char* label, float& value, float speed, const char* shown, const char* tooltip)
{
  const bool changed = ImGui::DragFloat(label, &value, speed, 0.0F, 1e6F, shown, ImGuiSliderFlags_AlwaysClamp);
  ImGui::SetItemTooltip("%s", tooltip);
  return changed;
}

/// What a condition asks, and what it is held against
bool condition_fields(Node& node)
{
  const auto label = [](Check check) { return behavior::check_label(check); };
  // What is up to chance does not come about at any one time
  const Check never = (node.type == NodeType::kOn) ? Check::kChance : static_cast<Check>(behavior::kCheckCount);
  bool changed = false;
  if (enum_combo("Asks", node.check, label, behavior::kCheckCount, never))
  {
    behavior::check_changed(node);
    changed = true;
  }
  const Fields fields = behavior::fields_of(node);
  if (fields.has(Field::kComparison))
  {
    ImGui::SetNextItemWidth(54.0F);
    const auto sign = [](behavior::Comparison c) { return enum_name(c).data(); };
    changed |= enum_combo("##op", node.comparison, sign, 6, static_cast<behavior::Comparison>(6));
    ImGui::SameLine(0.0F, 4.0F);
    ImGui::SetNextItemWidth(ImGui::CalcItemWidth() - 58.0F);
  }
  if (fields.has(Field::kValue))
  {
    changed |= ImGui::DragFloat("##value", &node.value, 0.25F, 0.0F, 0.0F, "%g");
  }
  changed |= ImGui::Checkbox("The other way round", &node.negated);
  ImGui::SetItemTooltip("It is met when it would not be otherwise");
  return changed;
}

[[nodiscard]] const char* value_label(NodeType type)
{
  switch (type)
  {
  case NodeType::kRepeat:
    return "Times";
  case NodeType::kAttack:
    return "Slot";
  case NodeType::kOn:
    return "Degrees C";
  default:
    return "By";
  }
}

[[nodiscard]] const char* value_help(NodeType type)
{
  switch (type)
  {
  case NodeType::kRepeat:
    return "How many times, or 0 for until it fails";
  case NodeType::kAttack:
    return "Which of its slots has what it attacks with, from 1 on: those that are shown along the bottom of the "
           "screen "
           "for the player";
  case NodeType::kOn:
    return "It happens each time that the temperature goes past this";
  default:
    return "How much";
  }
}

[[nodiscard]] const char* seconds_help(NodeType type)
{
  return (type == NodeType::kOn)
    ? "For how long it still counts once it has happened, if there was something that mattered more at the time"
    : "How long that is, in seconds";
}

void remember_fields(Node& node, bool& changed)
{
  int whose = node.of_dialogue ? 1 : 0;
  bool other = ImGui::RadioButton("Its own fact", &whose, 0);
  ImGui::SameLine();
  other |= ImGui::RadioButton("A dialogue's", &whose, 1);
  ImGui::SetItemTooltip("One of the facts of the dialogue that it has with somebody, which that goes on by");
  if (other)
  {
    node.of_dialogue = whose == 1;
    node.text.clear();
    node.who = Who::kPlayer;
    changed = true;
  }
  int adds = node.adds ? 1 : 0;
  changed |= ImGui::RadioButton("Add", &adds, 1);
  ImGui::SameLine();
  changed |= ImGui::RadioButton("Set to", &adds, 0);
  node.adds = adds == 1;
  ImGui::SameLine();
  ImGui::SetNextItemWidth(std::max(40.0F, ImGui::GetContentRegionAvail().x - 4.0F));
  changed |= ImGui::DragFloat("##change", &node.value, 0.1F, -1e6F, 1e6F, "%.0f", ImGuiSliderFlags_AlwaysClamp);
}

/// All but what it is called and what kind of step it is; true if something was changed
bool content_fields(App& app, Node& node)
{
  bool changed = false;
  if (node.type == NodeType::kOn)
  {
    const auto label = [](Event event) { return behavior::event_label(event); };
    if (enum_combo("When", node.event, label, behavior::kEventCount, static_cast<Event>(behavior::kEventCount)))
    {
      behavior::event_changed(node);
      changed = true;
    }
  }
  if (behavior::fields_of(node).has(Field::kCheck))
  {
    changed |= condition_fields(node);
  }
  if (node.type == NodeType::kRemember)
  {
    remember_fields(node, changed);
  }
  // As what was chosen so far has it
  const Fields fields = behavior::fields_of(node);
  const Names names = names_of(node);
  if (fields.has(Field::kText))
  {
    const char* const hint = (node.type == NodeType::kGo)      ? "(somebody)"
      : (node.type == NodeType::kDrop)                         ? "(everything)"
      : (node.type == NodeType::kPatrol)                       ? "(the one it has)"
      : (node.type == NodeType::kOn and names == Names::kItem) ? "(any)"
                                                               : "(choose one)";
    changed |= name_field(app, behavior::text_label(node), hint, names, node.text);
    if (names == Names::kSignal and node.type == NodeType::kOn)
    {
      ImGui::TextDisabled("Steps called Signal, and events of dialogues");
    }
  }
  if (fields.has(Field::kWho))
  {
    const auto label = [](Who who) { return behavior::who_label(who); };
    changed |= enum_combo("Who", node.who, label, behavior::kWhoCount, static_cast<Who>(behavior::kWhoCount));
    ImGui::SetItemTooltip("Its target: whom a Target step has chosen.\n"
                          "Its attacker: who hurt it last.\n"
                          "Whoever caused it: of what the When above this waited for.");
    if (node.who == Who::kObject)
    {
      changed |= name_field(app, "Object", "(choose one)", Names::kObject, node.object);
    }
  }
  if (fields.has(Field::kState))
  {
    constexpr std::array<const char*, 3> kStates = {"whichever it is not", "open", "shut"};
    const auto label = [&kStates](behavior::Switch state) { return kStates[static_cast<std::size_t>(state)]; };
    changed |= enum_combo("To be", node.state, label, kStates.size(), static_cast<behavior::Switch>(kStates.size()));
  }
  if (fields.has(Field::kValue) and !fields.has(Field::kCheck) and node.type != NodeType::kRemember)
  {
    if (node.type == NodeType::kOn)
    {
      changed |= ImGui::DragFloat(value_label(node.type), &node.value, 0.25F, 0.0F, 0.0F, "%g");
      ImGui::SetItemTooltip("%s", value_help(node.type));
    }
    else
    {
      const bool whole = node.type == NodeType::kRepeat or node.type == NodeType::kAttack;
      changed |= amount(value_label(node.type), node.value, whole ? 0.05F : 0.25F, "%.0f", value_help(node.type));
    }
    if (node.type == NodeType::kAttack)
    {
      node.value = std::clamp(node.value, 1.0F, 8.0F);
    }
  }
  if (fields.has(Field::kSeconds))
  {
    changed |= amount("Seconds", node.seconds, 0.05F, "%.2f", seconds_help(node.type));
  }
  if (fields.has(Field::kMore))
  {
    changed |= amount("and up to", node.more, 0.05F, "%.2f more", "By chance, and another each time");
  }
  if (fields.has(Field::kNear))
  {
    const bool attack = node.type == NodeType::kAttack;
    changed |= amount(
      attack ? "At least" : "Near",
      node.near,
      0.5F,
      "%.0f",
      attack ? "How far off it keeps, in pixels of the world: it backs off from who is nearer"
             : "In pixels of the world: how near is near enough. A tile is 16 in most levels.");
  }
  if (fields.has(Field::kFar))
  {
    const char* const label = (node.type == NodeType::kAttack) ? "At most"
      : (node.type == NodeType::kSignal)                       ? "Heard within"
      : (node.type == NodeType::kFlee)                         ? "Until"
                                                               : "Runs beyond";
    const char* const help =
      (node.type == NodeType::kSignal) ? "In pixels of the world, or 0 for everywhere" : "In pixels of the world";
    changed |= amount(label, node.far, 0.5F, "%.0f", help);
  }
  if (fields.has(Field::kFast))
  {
    changed |= ImGui::Checkbox("Runs", &node.fast);
  }
  if (fields.has(Field::kRepeats))
  {
    changed |= ImGui::Checkbox("Repeat", &node.repeats);
    ImGui::SetItemTooltip("Around and around a loop, and back and forth along a line, unless it has one-way edges:\n"
                          "there it is done at the end. Without this it goes along it once.");
  }
  if (fields.has(Field::kWaits))
  {
    changed |= ImGui::Checkbox("Wait for it", &node.waits);
    ImGui::SetItemTooltip("Until then it is under way, rather than failing, so a Sequence stays at it");
  }
  return changed;
}

/// Another step of the same sort, which what is under it stays under
void type_field(App& app, Node& node)
{
  const behavior::Kind kind = behavior::kind_of(node.type);
  if (!ImGui::BeginCombo("Step", behavior::type_label(node.type), ImGuiComboFlags_HeightLarge))
  {
    return;
  }
  for (std::size_t t = 0; t < behavior::kNodeTypeCount; ++t)
  {
    const auto type = static_cast<NodeType>(t);
    if (behavior::kind_of(type) != kind)
    {
      continue;
    }
    if (ImGui::Selectable(behavior::type_label(type), type == node.type) and type != node.type)
    {
      Behavior& b = app.behavior.behavior;
      const bool named = behavior::is_named(node);
      node.type = type;
      behavior::set_defaults(node);
      if (!named)
      {
        // It is called after what it is
        Name name{enum_name(type)};
        for (int n = 2; behavior::find_node(b, name.view()) != kNone; ++n)
        {
          name.assign(format<64>("%s_%d", enum_name(type).data(), n));
        }
        node.name = name;
      }
      behavior_changed(app, "Change step");
    }
    ImGui::SetItemTooltip("%s", behavior::type_help(type));
  }
  ImGui::EndCombo();
}

/// Adds a name once
void add_hint(BehaviorHints::Names& hints, std::string_view name)
{
  const auto known = [name](const Name& each) { return each == name; };
  if (name.empty() or std::ranges::any_of(hints.all(), known))
  {
    return;
  }
  Name kept;
  if (hints.count == hints.names.size() or !kept.assign(name))
  {
    hints.full = true;
    return;
  }
  hints.names[hints.count++] = kept;
}

}  // namespace

bool has_open_behavior(const App& app, const level::GameObject& object)
{
  Path absolute;
  return !object.behavior.empty() and app.behavior.loaded and
    project::resolve(app.project->root.view(), object.behavior.view(), absolute).ok and absolute == app.behavior.path;
}

void look_for_hints(App& app)
{
  BehaviorHints& hints = app.behavior.hints;
  for (BehaviorHints::Names* const names : {&hints.facts, &hints.steps, &hints.events})
  {
    names->count = 0;
    names->full = false;
  }
  hints.any = false;
  // The one that is open may say more than its file does
  const auto add = [&hints](const dialogue::Dialogue& d) {
    hints.any = true;
    std::ranges::for_each(d.all_facts(), [&](const dialogue::Fact& fact) { add_hint(hints.facts, fact.name.view()); });
    for (const dialogue::Node& node : d.all_nodes())
    {
      add_hint(hints.steps, node.name.view());
      if (node.type == dialogue::NodeType::kEvent)
      {
        add_hint(hints.events, node.event.view());
      }
    }
  };
  for (const level::GameObject& object : app.project->game_objects)
  {
    if (object.dialogues.empty() or !has_open_behavior(app, object))
    {
      continue;
    }
    const level::DialogueList list = level::read_dialogues(object.dialogues.view());
    for (std::size_t i = 0; i < list.count; ++i)
    {
      Path absolute;
      if (!project::resolve(app.project->root.view(), list.entries[i].file.view(), absolute).ok)
      {
        continue;
      }
      if (app.dialogue.loaded and app.dialogue.path == absolute)
      {
        add(app.dialogue.dialogue);
      }
      else if (dialogue::load_dialogue(absolute.c_str(), app.dialogue.beside, app.memory.frame).ok)
      {
        add(app.dialogue.beside);
      }
    }
  }
}

void look_for_unknown_names(App& app)
{
  BehaviorWindow& w = app.behavior;
  const auto add = [&w](std::size_t node, const char* text) {
    if (w.problem_count < w.problems.size())
    {
      w.problems[w.problem_count++] = behavior::Problem{.node = node, .text = text};
    }
  };
  bool talks = false;
  for (std::size_t n = 0; n < w.behavior.node_count; ++n)
  {
    const Node& node = w.behavior.nodes[n];
    const Fields fields = behavior::fields_of(node);
    talks = talks or node.type == NodeType::kTalk;
    if (fields.has(Field::kText) and !node.text.empty() and !is_known(app, names_of(node), node.text.view()))
    {
      add(
        n,
        format<192>(
          "'%s' is about '%.64s', and there is no such %s",
          node.name.c_str(),
          node.text.c_str(),
          name_kind(names_of(node))));
    }
    if (
      fields.has(Field::kWho) and node.who == Who::kObject and !node.object.empty() and
      !is_known(app, Names::kObject, node.object.view()))
    {
      add(n, format<192>("'%s' is about '%s', and there is no such object", node.name.c_str(), node.object.c_str()));
    }
  }
  for (const level::GameObject& object : app.project->game_objects)
  {
    if (talks and object.dialogues.empty() and has_open_behavior(app, object))
    {
      add(kNone, format<192>("It is to talk, and '%s' has no dialogue", object.name.c_str()));
    }
  }
}

void behavior_node_fields(App& app)
{
  BehaviorWindow& w = app.behavior;
  Node& node = w.behavior.nodes[w.node];
  ImGui::PushID(static_cast<int>(w.node));
  ImGui::PushItemWidth(-100.0F);
  ImGui::SeparatorText(behavior::type_label(node.type));
  ImGui::TextWrapped("%s", behavior::type_help(node.type));
  ImGui::Spacing();
  type_field(app, node);
  // Applied once typing ends, as the names on the way to the one meant may be other steps'
  ImGui::InputText("Name", w.step_name.data, Name::capacity());
  if (ImGui::IsItemDeactivatedAfterEdit())
  {
    const Status s = behavior::rename_node(w.behavior, w.node, w.step_name.view());
    if (s.ok)
    {
      behavior_changed(app, "Rename step");
    }
    w.message.assign(s.message.view());
  }
  if (!ImGui::IsItemActive())
  {
    w.step_name = node.name;
  }
  ImGui::SetItemTooltip("What it is called here and in saved games: in a game that was saved before it is renamed,\n"
                        "it begins anew.");
  if (content_fields(app, node))
  {
    behavior_changed(app, "Change step");
  }
  ImGui::PopItemWidth();
  ImGui::PopID();
}

}  // namespace lvl::editor
