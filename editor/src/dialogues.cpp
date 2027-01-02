/**
 * @copyright 2027-present Brian Cairl
 *
 * @file dialogues.cpp
 *
 * The Dialogues window, where what characters say to each other is written: the open dialogue as a document (its file,
 * its undo steps and what may replace it), the fields of its steps, and its facts.
 *
 * A dialogue is not in the manifest: the characters who have it name its file (GameObject::dialogues), as what plays a
 * song does.
 */

// C++ Standard Library
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <string>

// Dear ImGui
#include <imgui.h>
#include <imgui_internal.h>

// LVL
#include "dialogues.hpp"
#include "lvl/core/file.hpp"
#include "lvl/core/logging.hpp"
#include "lvl/dialogue/dialogue_io.hpp"
#include "lvl/project/game_objects.hpp"

namespace lvl::editor
{
namespace
{

using dialogue::Comparison;
using dialogue::Condition;
using dialogue::Dialogue;
using dialogue::kNone;
using dialogue::Link;
using dialogue::Node;
using dialogue::NodeType;
using dialogue::Subject;

constexpr ImVec4 kWarning{0.95F, 0.75F, 0.35F, 1.0F};
constexpr ImVec4 kBad{1.0F, 0.45F, 0.4F, 1.0F};

[[nodiscard]] bool has_project(const App& app) { return !app.project_path.empty() and !app.project->root.empty(); }

/// Points what is selected, and what is being done, at something that is there
void check_selection(App& app)
{
  DialogueWindow& w = app.dialogue;
  w.node = std::min(w.node, w.dialogue.node_count - 1);
  w.fact_named = kNone;
  w.graph.wiring = w.graph.moving = w.graph.menu = kNone;
}

/// Whether there is an object of that name in the project that somebody could have on them
[[nodiscard]] bool is_item(const App& app, std::string_view name)
{
  const std::size_t index = project::find_game_object(*app.project, level::GameObjectKind::kObject, name);
  return index != level::kNoGameObject and
    !level::can_talk(level::GameObjectKind::kObject, app.project->game_objects[index].type.view());
}

void look_for_problems(App& app)
{
  DialogueWindow& w = app.dialogue;
  w.problem_count = dialogue::check(w.dialogue, w.problems);
  // And what only the project can tell
  for (std::size_t n = 0; n < w.dialogue.node_count and w.problem_count < w.problems.size(); ++n)
  {
    const Node& node = w.dialogue.nodes[n];
    if (node.type == NodeType::kGive and !node.item.empty() and !is_item(app, node.item.view()))
    {
      w.problems[w.problem_count++] = dialogue::Problem{
        .node = n,
        .text = format<160>("'%s' gives '%s', and there is no such item", node.name.c_str(), node.item.c_str())};
    }
  }
}

/// Makes one undo step of what has been changed since the last
void commit_dialogue(App& app)
{
  DialogueWindow& w = app.dialogue;
  if (w.changed)
  {
    dialogue::commit(w.history, w.dialogue, w.change.c_str());
    w.changed = false;
  }
}

void step_back(App& app, bool forward)
{
  DialogueWindow& w = app.dialogue;
  commit_dialogue(app);
  if (forward ? dialogue::redo(w.history, w.dialogue) : dialogue::undo(w.history, w.dialogue))
  {
    check_selection(app);
    look_for_problems(app);
  }
}

void close_dialogue(App& app)
{
  DialogueWindow& w = app.dialogue;
  w.loaded = w.changed = false;
  w.path.clear();
  w.message.clear();
}

/// Opens what was asked for, whatever that does to the open one
void perform_request(App& app)
{
  DialogueWindow& w = app.dialogue;
  w.requested = false;
  const Path path = w.request;
  if (const Status s = dialogue::load_dialogue(path.c_str(), w.beside, app.memory.frame); !s.ok)
  {
    report(app, s);
    return;
  }
  dialogue::copy(w.beside, w.dialogue);
  w.path = path;
  w.loaded = true;
  w.changed = false;
  w.message.clear();
  dialogue::reset(w.history, w.dialogue);
  w.node = w.dialogue.start;
  check_selection(app);
  look_for_problems(app);
  w.graph = DialogueGraph{.zoom = w.graph.zoom, .width = w.graph.width, .height = w.graph.height};
  const Node& start = w.dialogue.nodes[w.dialogue.start];
  w.graph.x = start.x - 40.0F;
  w.graph.y = start.y - std::max(60.0F, 0.4F * w.graph.height / w.graph.zoom);
  LVL_LOG_INFO() << "Opened '" << path << "'";
}

/// Where a dialogue of that name goes, relative to the project and not; fails if there is one
Status free_place(const App& app, std::string_view name, Path& relative, Path& absolute)
{
  if (!has_project(app))
  {
    return Status::error("a dialogue is a project's: make or open one first (File > New project)");
  }
  LVL_RETURN_IF_ERROR(project::project_file(project::Folder::kDialogues, name, dialogue::kSuffix, relative));
  LVL_RETURN_IF_ERROR(project::resolve(app.project->root.view(), relative.view(), absolute));
  return file::exists(absolute.c_str()) ? Status::error("there already is a '%s'", relative.c_str()) : Status::okay();
}

/// Writes one to a file that is not there yet, in a folder that may not be either
Status write_new(App& app, const Dialogue& written, const Path& absolute)
{
  // A project from before there were dialogues has no folder for them
  std::error_code ec;
  std::filesystem::create_directories(std::filesystem::path{project::parent_path(absolute.view())}, ec);
  LVL_RETURN_IF_ERROR(dialogue::save_dialogue(absolute.c_str(), written));
  app.dialogue.files.stale = true;
  app.version.stale = true;
  LVL_LOG_INFO() << "Made '" << absolute << "'";
  return Status::okay();
}

// -------------------------------------------------------------------------------------------------
// The window's parts
// -------------------------------------------------------------------------------------------------

/// Asks for the name of a file to make; true once it has been given
bool name_popup(App& app, const char* id, const char* action)
{
  bool named = false;
  if (ImGui::BeginPopup(id))
  {
    if (ImGui::IsWindowAppearing())
    {
      ImGui::SetKeyboardFocusHere();
    }
    ImGui::SetNextItemWidth(200.0F);
    Name& name = app.dialogue.file_name;
    named =
      ImGui::InputTextWithHint("##name", "its name", name.data, Name::capacity(), ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    named = (ImGui::Button(action) or named) and !name.empty();
    if (named)
    {
      ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
  }
  return named;
}

/// The row that says which dialogue is open, and opens another
void file_row(App& app)
{
  DialogueWindow& w = app.dialogue;
  ImGui::BeginDisabled(!has_project(app));
  if (ImGui::Button("New..."))
  {
    w.file_name.clear();
    ImGui::OpenPopup("##new");
  }
  if (name_popup(app, "##new", "Make"))
  {
    Path relative;
    Path absolute;
    const Status s = make_dialogue(app, w.file_name.view(), relative);
    report(app, s);
    if (s.ok and project::resolve(app.project->root.view(), relative.view(), absolute).ok)
    {
      request_dialogue(app, absolute.view());
    }
  }
  ImGui::SameLine();
  if (ImGui::Button("Open"))
  {
    w.files.stale = true;
    ImGui::OpenPopup("##open");
  }
  if (ImGui::BeginPopup("##open"))
  {
    const std::span<const Path> files = dialogue_files(app);
    for (const Path& file : files)
    {
      Path absolute;
      if (
        project::resolve(app.project->root.view(), file.view(), absolute).ok and
        ImGui::MenuItem(file.c_str(), nullptr, w.loaded and w.path == absolute))
      {
        request_dialogue(app, absolute.view());
      }
    }
    if (files.empty())
    {
      ImGui::TextDisabled("The project has no dialogues yet.");
    }
    ImGui::EndPopup();
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  ImGui::BeginDisabled(!w.loaded);
  if (ImGui::Button("Save"))
  {
    static_cast<void>(save_dialogue(app));
  }
  ImGui::SetItemTooltip("Ctrl+S, while this window has the focus");
  ImGui::SameLine();
  ImGui::BeginDisabled(!has_project(app));
  if (ImGui::Button("Save as..."))
  {
    w.file_name.clear();
    ImGui::OpenPopup("##save-as");
  }
  ImGui::SetItemTooltip("Goes on with a copy of it, under another name. Whoever had it still has the one it is of.");
  if (name_popup(app, "##save-as", "Save"))
  {
    Path relative;
    Path absolute;
    Status s = free_place(app, w.file_name.view(), relative, absolute);
    s = s.ok ? write_new(app, w.dialogue, absolute) : s;
    report(app, s);
    if (s.ok)
    {
      commit_dialogue(app);
      w.path = absolute;
      dialogue::mark_saved(w.history);
    }
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  if (ImGui::Button("Arrange"))
  {
    dialogue::arrange(w.dialogue);
    w.graph.x = w.graph.y = -40.0F;
    dialogue_changed(app, "Arrange");
  }
  ImGui::SetItemTooltip("Lays the steps out in the order that they come");
  ImGui::EndDisabled();
  ImGui::SameLine();
  info_button(
    "about",
    "What characters say to each other. A dialogue is a graph of steps that the game goes through, and a character is "
    "given one in their properties: with whoever the player plays, or with any other character.\n\n"
    "The game keeps what has come of it for each two characters apart: where they are in it, which steps they have "
    "been "
    "at and how often, which answers were given, and its facts, which are numbers of its own. Conditions ask for "
    "those, "
    "so what is said can depend on what was said before. It is all saved with the game.\n\n"
    "Right-click the canvas to add a step, and drag from the dot at the right of a step to another to have it lead "
    "there. Letting go over nothing adds the step that comes next. Right-click a wire to take it away, and a step for "
    "what can be done with it. Drag the background to move about, and zoom with the wheel.\n\n"
    "An answer marked ? has a condition, and one marked 1 can be given only once.\n\n"
    "Ctrl+Z and Ctrl+Y undo and redo in the dialogue while this window has the focus, and Delete deletes the step that "
    "is selected.");
  if (w.loaded)
  {
    const std::string_view file = project::file_name(w.path.view());
    ImGui::SameLine();
    ImGui::TextDisabled("%.*s%s", static_cast<int>(file.size()), file.data(), dialogue_modified(app) ? " *" : "");
    ImGui::SetItemTooltip("%s", w.path.c_str());
  }
}

/// A combo of the steps there are; true if another was chosen
bool node_combo(const Dialogue& d, const char* label, const char* none, std::size_t& node)
{
  bool changed = false;
  if (ImGui::BeginCombo(label, (node == kNone) ? none : d.nodes[node].name.c_str(), ImGuiComboFlags_HeightLarge))
  {
    if (none != nullptr and ImGui::Selectable(none, node == kNone))
    {
      changed = node != kNone;
      node = kNone;
    }
    for (std::size_t n = 0; n < d.node_count; ++n)
    {
      ImGui::PushID(static_cast<int>(n));
      if (ImGui::Selectable(d.nodes[n].name.c_str(), node == n) and node != n)
      {
        node = n;
        changed = true;
      }
      ImGui::PopID();
    }
    ImGui::EndCombo();
  }
  return changed;
}

/// Where a way out leads to, for when it is too far to drag a wire there
void link_field(App& app, const char* label, const char* none, Link& link)
{
  std::size_t to = link.node();
  if (node_combo(app.dialogue.dialogue, label, none, to))
  {
    link = Link{to};
    dialogue_changed(app, "Change wire");
  }
}

bool fact_combo(const Dialogue& d, const char* label, std::uint16_t& fact)
{
  bool changed = false;
  if (ImGui::BeginCombo(label, d.facts[fact].name.c_str()))
  {
    for (std::size_t f = 0; f < d.fact_count; ++f)
    {
      ImGui::PushID(static_cast<int>(f));
      if (ImGui::Selectable(d.facts[f].name.c_str(), fact == f))
      {
        fact = static_cast<std::uint16_t>(f);
        changed = true;
      }
      ImGui::PopID();
    }
    ImGui::EndCombo();
  }
  return changed;
}

void condition_fields(App& app, Condition& condition)
{
  Dialogue& d = app.dialogue.dialogue;
  constexpr std::array<const char*, 3> kSubjects = {"Always", "If fact", "If been at"};
  bool changed = false;
  ImGui::SetNextItemWidth(90.0F);
  if (ImGui::BeginCombo("##subject", kSubjects[static_cast<std::size_t>(condition.subject)]))
  {
    for (std::size_t s = 0; s < kSubjects.size(); ++s)
    {
      const auto subject = static_cast<Subject>(s);
      ImGui::BeginDisabled(subject == Subject::kFact and d.fact_count == 0);
      if (ImGui::Selectable(kSubjects[s], condition.subject == subject) and condition.subject != subject)
      {
        condition = Condition{.subject = subject};
        changed = true;
      }
      ImGui::EndDisabled();
    }
    ImGui::EndCombo();
  }
  ImGui::SetItemTooltip("If fact: by how much a fact is.\n"
                        "If been at: by how often these two have been at a step, in all the times they have talked.");
  if (condition.subject != Subject::kNothing)
  {
    ImGui::SameLine(0.0F, 4.0F);
    ImGui::SetNextItemWidth(std::max(60.0F, ImGui::GetContentRegionAvail().x - 118.0F));
    if (condition.subject == Subject::kFact)
    {
      changed |= fact_combo(d, "##fact", condition.index);
    }
    else
    {
      std::size_t node = condition.index;
      if (node_combo(d, "##step", nullptr, node))
      {
        condition.index = static_cast<std::uint16_t>(node);
        changed = true;
      }
    }
    ImGui::SameLine(0.0F, 4.0F);
    ImGui::SetNextItemWidth(48.0F);
    if (ImGui::BeginCombo("##op", enum_name(condition.comparison).data(), ImGuiComboFlags_NoArrowButton))
    {
      for (std::size_t c = 0; c < EnumNames<Comparison>::kNames.size(); ++c)
      {
        const auto comparison = static_cast<Comparison>(c);
        if (ImGui::Selectable(enum_name(comparison).data(), condition.comparison == comparison))
        {
          condition.comparison = comparison;
          changed = true;
        }
      }
      ImGui::EndCombo();
    }
    ImGui::SameLine(0.0F, 4.0F);
    ImGui::SetNextItemWidth(60.0F);
    changed |= ImGui::DragInt("##value", &condition.value, 0.1F);
  }
  if (changed)
  {
    dialogue_changed(app, "Change condition");
  }
}

/// The answers of a choice, or the cases of a branch
void exit_fields(App& app, Node& node)
{
  const bool answers = node.type == NodeType::kChoose;
  std::size_t gone = kNone;
  std::size_t up = kNone;
  for (std::size_t i = 0; i < node.exit_count; ++i)
  {
    dialogue::Exit& exit = node.exits[i];
    ImGui::PushID(static_cast<int>(i));
    ImGui::Separator();
    if (answers)
    {
      ImGui::SetNextItemWidth(std::max(60.0F, ImGui::GetContentRegionAvail().x - 56.0F));
      if (ImGui::InputTextWithHint("##text", "what is answered", exit.text.data, exit.text.capacity()))
      {
        dialogue_changed(app, "Change answer");
      }
      ImGui::SameLine(0.0F, 4.0F);
    }
    else
    {
      ImGui::AlignTextToFramePadding();
      ImGui::TextDisabled("Case %zu", i + 1);
      ImGui::SameLine(std::max(60.0F, ImGui::GetContentRegionMax().x - 50.0F));
    }
    ImGui::BeginDisabled(i == 0);
    if (ImGui::ArrowButton("##up", ImGuiDir_Up))
    {
      up = i;
    }
    ImGui::EndDisabled();
    ImGui::SetItemTooltip(answers ? "Before the one above it" : "Asked before the one above it");
    ImGui::SameLine(0.0F, 4.0F);
    if (ImGui::Button("x##delete"))
    {
      gone = i;
    }
    condition_fields(app, exit.condition);
    link_field(app, "Leads to", "(the end)", exit.next);
    if (answers)
    {
      if (ImGui::Checkbox("Only once", &exit.once))
      {
        dialogue_changed(app, "Change answer");
      }
      ImGui::SetItemTooltip("It is gone once these two have had it");
    }
    ImGui::PopID();
  }
  ImGui::Separator();
  if (gone != kNone)
  {
    dialogue::remove_exit(node, gone);
    dialogue_changed(app, answers ? "Delete answer" : "Delete case");
  }
  else if (up != kNone)
  {
    dialogue::move_exit(node, up, up - 1);
    dialogue_changed(app, answers ? "Move answer" : "Move case");
  }
  ImGui::BeginDisabled(node.exit_count >= dialogue::kMaxExits);
  if (ImGui::Button(answers ? "Add an answer" : "Add a case"))
  {
    static_cast<void>(dialogue::add_exit(node));
    dialogue_changed(app, answers ? "Add answer" : "Add case");
  }
  ImGui::EndDisabled();
}

/// Calls <code>fn</code> with each thing that somebody who has the open dialogue starts out with
template <typename Fn> void each_carried(const App& app, Fn&& fn)
{
  const project::Project& pr = *app.project;
  for (const level::GameObject& object : pr.game_objects)
  {
    if (object.dialogues.empty())
    {
      continue;
    }
    const level::DialogueList list = level::read_dialogues(object.dialogues.view());
    const auto is_open = [&](const level::DialogueList::Entry& entry) {
      Path absolute;
      return project::resolve(pr.root.view(), entry.file.view(), absolute).ok and absolute == app.dialogue.path;
    };
    if (std::any_of(list.entries.begin(), list.entries.begin() + list.count, is_open))
    {
      for (std::size_t i = 0; i < object.equipment_count; ++i)
      {
        fn(object.equipment[i].view());
      }
    }
  }
}

/// What is given, and by whom
void give_fields(App& app, Node& node)
{
  const project::Project& pr = *app.project;
  int who = static_cast<int>(node.speaker);
  bool changed = ImGui::RadioButton("Whoever has this", &who, 0);
  ImGui::SetItemTooltip("They give something that they carry to the other");
  ImGui::SameLine();
  changed |= ImGui::RadioButton("The other", &who, 1);
  ImGui::SetItemTooltip("The player gives something that they carry to whoever has this");
  node.speaker = static_cast<dialogue::Speaker>(who);
  const bool by_player = node.speaker == dialogue::Speaker::kPlayer;

  const bool missing = !node.item.empty() and !is_item(app, node.item.view());
  if (missing)
  {
    ImGui::PushStyleColor(ImGuiCol_Text, kBad);
  }
  const bool open = ImGui::BeginCombo(
    "Item",
    !node.item.empty() ? node.item.c_str()
      : by_player      ? "(what the player picks)"
                       : "(choose one)",
    ImGuiComboFlags_HeightLarge);
  if (missing)
  {
    ImGui::PopStyleColor();
  }
  if (open)
  {
    const auto choice = [&](const char* label, std::string_view name) {
      if (ImGui::Selectable(label, node.item == name) and node.item != name)
      {
        node.item.assign(name);
        changed = true;
      }
    };
    if (by_player)
    {
      choice("(what the player picks)", {});
    }
    else
    {
      ImGui::SeparatorText("They start out with");
      ImGui::PushID("carried");
      each_carried(app, [&choice](std::string_view name) { choice(Name{name}.c_str(), name); });
      ImGui::PopID();
      ImGui::SeparatorText("All");
    }
    for (const level::GameObject& object : pr.game_objects)
    {
      if (object.kind == level::GameObjectKind::kObject and !level::can_talk(object.kind, object.type.view()))
      {
        choice(object.name.c_str(), object.name.view());
      }
    }
    ImGui::EndCombo();
  }
  else if (missing)
  {
    ImGui::SetItemTooltip("There is no such item in the project, so nothing is given");
  }
  if (!by_player and !node.item.empty() and !missing)
  {
    bool carried = false;
    each_carried(app, [&](std::string_view name) { carried = carried or node.item == name; });
    if (!carried)
    {
      ImGui::PushStyleColor(ImGuiCol_Text, kWarning);
      ImGui::TextWrapped("Nobody who has this dialogue starts out with it. They have to have come by it to give it.");
      ImGui::PopStyleColor();
    }
  }
  if (changed)
  {
    dialogue_changed(app, "Change what is given");
  }
  link_field(app, "Leads to", "(the end)", node.next);
  link_field(app, "If not given", "(the end)", node.otherwise);
}

/// The fields of the step that is selected
void node_fields(App& app)
{
  DialogueWindow& w = app.dialogue;
  Dialogue& d = w.dialogue;
  Node& node = d.nodes[w.node];
  ImGui::PushID(static_cast<int>(w.node));
  ImGui::SeparatorText(dialogue::type_label(node.type));
  ImGui::TextWrapped("%s", dialogue_node_help(node.type));
  // Applied once typing ends, as the names on the way to the one meant may be other steps'
  ImGui::InputText("Name", w.step_name.data, Name::capacity());
  if (ImGui::IsItemDeactivatedAfterEdit())
  {
    const Status s = dialogue::rename_node(d, w.node, w.step_name.view());
    if (s.ok)
    {
      dialogue_changed(app, "Rename step");
    }
    w.message.assign(s.message.view());
  }
  if (!ImGui::IsItemActive())
  {
    w.step_name = node.name;
  }
  ImGui::SetItemTooltip("What it is called here and in saved games: in a game that was saved before it is renamed,\n"
                        "it has never been come to.");
  switch (node.type)
  {
  case NodeType::kSay: {
    int who = static_cast<int>(node.speaker);
    bool changed = ImGui::RadioButton("Whoever has this", &who, 0);
    ImGui::SameLine();
    changed |= ImGui::RadioButton("The other", &who, 1);
    ImGui::SetItemTooltip("Who they have it with, which is mostly the player");
    if (changed)
    {
      node.speaker = static_cast<dialogue::Speaker>(who);
      dialogue_changed(app, "Change speaker");
    }
    if (ImGui::InputTextMultiline(
          "##text", node.text.data, node.text.capacity(), ImVec2{-FLT_MIN, ImGui::GetTextLineHeight() * 8.0F}))
    {
      dialogue_changed(app, "Change text");
    }
    ImGui::SetItemTooltip("The game breaks it into lines and pages by itself");
    link_field(app, "Leads to", "(the end)", node.next);
    break;
  }
  case NodeType::kChoose:
    exit_fields(app, node);
    break;
  case NodeType::kBranch:
    exit_fields(app, node);
    link_field(app, "Otherwise", "(the end)", node.next);
    break;
  case NodeType::kRemember: {
    bool changed = fact_combo(d, "Fact", node.fact);
    int adds = node.adds ? 1 : 0;
    changed |= ImGui::RadioButton("Add", &adds, 1);
    ImGui::SameLine();
    changed |= ImGui::RadioButton("Set to", &adds, 0);
    node.adds = adds == 1;
    changed |= ImGui::DragInt("##value", &node.value, 0.1F);
    if (changed)
    {
      dialogue_changed(app, "Change step");
    }
    link_field(app, "Leads to", "(the end)", node.next);
    break;
  }
  case NodeType::kEvent:
    if (input_text("Event", node.event) | input_text("Argument", node.argument))
    {
      dialogue_changed(app, "Change event");
    }
    link_field(app, "Leads to", "(the end)", node.next);
    break;
  case NodeType::kGive:
    give_fields(app, node);
    break;
  case NodeType::kEnd:
    link_field(app, "Next time", "(from the start)", node.next);
    break;
  }
  ImGui::PopID();
}

void fact_list(App& app)
{
  DialogueWindow& w = app.dialogue;
  Dialogue& d = w.dialogue;
  info_header(
    "Facts",
    "Numbers that are kept for each two who have this dialogue, and changed by its Remember steps. What is here is "
    "what "
    "each is at first.");
  std::size_t gone = kNone;
  ImGui::PushID("facts");
  for (std::size_t f = 0; f < d.fact_count; ++f)
  {
    ImGui::PushID(static_cast<int>(f));
    Name shown = (w.fact_named == f) ? w.fact_name : d.facts[f].name;
    ImGui::SetNextItemWidth(std::max(60.0F, ImGui::GetContentRegionAvail().x - 110.0F));
    if (input_text("##name", shown))
    {
      w.fact_named = f;
      w.fact_name = shown;
    }
    if (ImGui::IsItemDeactivatedAfterEdit())
    {
      const Status s = dialogue::rename_fact(d, f, shown.view());
      if (s.ok)
      {
        dialogue_changed(app, "Rename fact");
      }
      w.message.assign(s.message.view());
      w.fact_named = kNone;
    }
    ImGui::SameLine(0.0F, 4.0F);
    ImGui::SetNextItemWidth(70.0F);
    if (ImGui::DragInt("##initial", &d.facts[f].initial, 0.1F))
    {
      dialogue_changed(app, "Change fact");
    }
    ImGui::SameLine(0.0F, 4.0F);
    if (ImGui::Button("x##delete"))
    {
      gone = f;
    }
    ImGui::PopID();
  }
  if (gone != kNone)
  {
    const Status s = dialogue::remove_fact(d, gone);
    if (s.ok)
    {
      dialogue_changed(app, "Delete fact");
    }
    w.message.assign(s.ok ? std::string_view{} : format<256>("Not deleted: %s", s.message.c_str()));
  }
  ImGui::BeginDisabled(d.fact_count >= dialogue::kMaxFacts);
  if (ImGui::Button("Add a fact"))
  {
    static_cast<void>(dialogue::add_fact(d));
    dialogue_changed(app, "Add fact");
  }
  ImGui::EndDisabled();
  ImGui::PopID();
}

void problem_list(App& app)
{
  DialogueWindow& w = app.dialogue;
  if (w.problem_count == 0)
  {
    return;
  }
  ImGui::SeparatorText(format<48>("To look at (%zu)###problems", w.problem_count));
  ImGui::PushStyleColor(ImGuiCol_Text, kWarning);
  for (std::size_t i = 0; i < w.problem_count; ++i)
  {
    const dialogue::Problem& problem = w.problems[i];
    ImGui::PushID(static_cast<int>(i));
    ImGui::TextWrapped("%s", problem.text.c_str());
    if (ImGui::IsItemClicked() and problem.node < w.dialogue.node_count)
    {
      w.node = problem.node;
      show_dialogue_node(app, problem.node);
    }
    ImGui::PopID();
  }
  ImGui::PopStyleColor();
}

}  // namespace

// ---------------------------------------------------------------------------------------------------
// What the other parts use
// ---------------------------------------------------------------------------------------------------

const char* dialogue_node_help(NodeType type)
{
  constexpr std::array<const char*, dialogue::kNodeTypeCount> kHelp = {
    "One of the two says something, in a bubble.",
    "The player picks an answer. It is shown along with what was said before it.",
    "Goes on by the first of its cases that is so.",
    "Changes a fact.",
    "Tells the game of something: whoever has a behavior with a When for a signal by that name does something about "
    "it, "
    "once they are through talking.",
    "One of the two gives the other something that they carry. The player can be asked for one thing, or to pick any. "
    "It goes on another way if nothing was given: they do not have it, there is no room for it, or the player would "
    "not.",
    "It is over. Where it leads to is where these two begin the next time."};
  return kHelp[static_cast<std::size_t>(type)];
}

FixedString<160> condition_text(const Dialogue& dialogue, const Condition& condition)
{
  const char* const op = enum_name(condition.comparison).data();
  const int value = static_cast<int>(condition.value);
  switch (condition.subject)
  {
  case Subject::kNothing:
    break;
  case Subject::kFact:
    return format<160>("%s %s %d", dialogue.facts[condition.index].name.c_str(), op, value);
  case Subject::kVisits: {
    const char* const node = dialogue.nodes[condition.index].name.c_str();
    return (condition.comparison == Comparison::kGreaterOrEqual and value == 1)
      ? format<160>("been at %s", node)
      : format<160>("been at %s %s %d", node, op, value);
  }
  }
  return {};
}

void dialogue_changed(App& app, const char* what)
{
  app.dialogue.changed = true;
  app.dialogue.change.assign(what);
  look_for_problems(app);
}

std::size_t add_dialogue_node(App& app, NodeType type, float x, float y)
{
  DialogueWindow& w = app.dialogue;
  const std::size_t added = dialogue::add_node(w.dialogue, type, std::round(x), std::round(y));
  if (added == kNone)
  {
    report(app, Status::error("a dialogue has room for %zu steps", dialogue::kMaxNodes));
    return added;
  }
  w.node = added;
  dialogue_changed(app, "Add step");
  return added;
}

void delete_dialogue_node(App& app, std::size_t node)
{
  DialogueWindow& w = app.dialogue;
  if (w.dialogue.node_count < 2)
  {
    w.message = "A dialogue has at least one step.";
    return;
  }
  const std::size_t asked = dialogue::remove_node(w.dialogue, node);
  w.message.clear();
  if (asked > 0)
  {
    w.message.assign(format<256>("%zu condition(s) asked about that step, and now ask for nothing.", asked));
  }
  w.node -= (w.node > node) ? 1 : 0;
  check_selection(app);
  dialogue_changed(app, "Delete step");
}

// ---------------------------------------------------------------------------------------------------
// What the rest of the editor uses
// ---------------------------------------------------------------------------------------------------

void create_dialogues(App& app)
{
  DialogueWindow& w = app.dialogue;
  memory::Arena& arena = app.memory.dialogue;
  dialogue::create(w.dialogue, arena);
  dialogue::create(w.beside, arena);
  w.files.paths = {memory::allocate<Path>(arena, DialogueFiles::kCapacity, Path{}), DialogueFiles::kCapacity};
  // Whatever is left is how far back undoing goes
  dialogue::create(w.history, arena, memory::available(arena) - 64);
}

bool dialogue_modified(const App& app)
{
  const DialogueWindow& w = app.dialogue;
  return w.loaded and (w.changed or w.history.modified());
}

void request_dialogue(App& app, std::string_view path)
{
  DialogueWindow& w = app.dialogue;
  w.open = true;
  ImGui::SetWindowFocus("Dialogues");
  if (w.loaded and w.path == path)
  {
    // It is open, with whatever has been done to it since
    return;
  }
  w.requested = true;
  w.request.assign(path);
  if (!dialogue_modified(app))
  {
    perform_request(app);
  }
}

void dialogue_prompt(App& app)
{
  DialogueWindow& w = app.dialogue;
  if (!w.requested)
  {
    return;
  }
  if (!ImGui::IsPopupOpen("Unsaved dialogue"))
  {
    ImGui::OpenPopup("Unsaved dialogue");
  }
  if (!ImGui::BeginPopupModal("Unsaved dialogue", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
  {
    return;
  }
  const std::string_view file = project::file_name(w.path.view());
  ImGui::Text("The dialogue '%.*s' has unsaved changes.", static_cast<int>(file.size()), file.data());
  ImGui::TextUnformatted("Save them first?");
  ImGui::Spacing();
  if (ImGui::Button("Save") or ImGui::IsKeyPressed(ImGuiKey_Enter))
  {
    ImGui::CloseCurrentPopup();
    if (save_dialogue(app))
    {
      perform_request(app);
    }
    w.requested = false;
  }
  ImGui::SameLine();
  if (ImGui::Button("Discard"))
  {
    ImGui::CloseCurrentPopup();
    perform_request(app);
  }
  ImGui::SameLine();
  if (ImGui::Button("Cancel") or ImGui::IsKeyPressed(ImGuiKey_Escape))
  {
    ImGui::CloseCurrentPopup();
    w.requested = false;
  }
  ImGui::EndPopup();
}

Status make_dialogue(App& app, std::string_view name, Path& relative)
{
  Path absolute;
  LVL_RETURN_IF_ERROR(free_place(app, name, relative, absolute));
  Dialogue& made = app.dialogue.beside;
  dialogue::start_dialogue(made);
  return write_new(app, made, absolute);
}

bool save_dialogue(App& app)
{
  DialogueWindow& w = app.dialogue;
  if (!w.loaded)
  {
    return true;
  }
  commit_dialogue(app);
  const Status s = dialogue::save_dialogue(w.path.c_str(), w.dialogue);
  report(app, s);
  if (s.ok)
  {
    dialogue::mark_saved(w.history);
    w.files.stale = true;
    app.version.stale = true;
    LVL_LOG_INFO() << "Saved '" << w.path << "'";
  }
  return s.ok;
}

void reread_dialogue(App& app)
{
  DialogueWindow& w = app.dialogue;
  if (!w.loaded)
  {
    return;
  }
  const Path path = w.path;
  close_dialogue(app);
  if (file::exists(path.c_str()))
  {
    w.request = path;
    perform_request(app);
  }
}

bool dialogue_shortcuts(App& app)
{
  DialogueWindow& w = app.dialogue;
  if (!w.focused or !w.loaded)
  {
    return false;
  }
  const ImGuiIO& io = ImGui::GetIO();
  if (io.KeyCtrl and ImGui::IsKeyPressed(ImGuiKey_Z))
  {
    step_back(app, io.KeyShift);
  }
  else if (io.KeyCtrl and ImGui::IsKeyPressed(ImGuiKey_Y))
  {
    step_back(app, true);
  }
  else if (io.KeyCtrl and ImGui::IsKeyPressed(ImGuiKey_S))
  {
    static_cast<void>(save_dialogue(app));
  }
  else if (ImGui::IsKeyPressed(ImGuiKey_Delete, false))
  {
    delete_dialogue_node(app, w.node);
  }
  // The level's keys are for when it is the level that is looked at, but for opening and making another
  return !(io.KeyCtrl and (ImGui::IsKeyPressed(ImGuiKey_O) or ImGui::IsKeyPressed(ImGuiKey_N)));
}

std::span<const Path> dialogue_files(App& app)
{
  DialogueFiles& files = app.dialogue.files;
  if (files.stale or files.root != app.project->root)
  {
    files.stale = false;
    files.root = app.project->root;
    files.count = 0;
    Path folder;
    std::error_code ec;
    if (has_project(app) and project::subfolder(files.root.view(), project::Folder::kDialogues, folder).ok)
    {
      for (std::filesystem::directory_iterator it{folder.c_str(), ec}, end; !ec and it != end; it.increment(ec))
      {
        const std::string name = it->path().filename().string();
        Path& path = files.paths[files.count];
        if (
          name.ends_with(dialogue::kSuffix) and
          project::join(project::folder_path(project::Folder::kDialogues), name, path).ok and
          ++files.count == files.paths.size())
        {
          break;
        }
      }
    }
    std::ranges::sort(files.paths.first(files.count), {}, &Path::view);
  }
  return files.paths.first(files.count);
}

bool object_dialogues(App& app, std::size_t index)
{
  project::Project& pr = *app.project;
  const level::GameObject& object = pr.game_objects[index];
  level::DialogueList list = level::read_dialogues(object.dialogues.view());
  info_header(
    "Dialogues",
    "What this character has to say, and to whom. Nearly all there is to say is to whoever the player plays, and is "
    "gone through by interacting with this character.\n\n"
    "One with another character is kept and remembered by the game in the same way, and is there for the game to "
    "begin: "
    "nothing in it does so yet.");
  bool changed = false;
  std::size_t gone = list.count;
  const std::span<const Path> files = dialogue_files(app);
  ImGui::PushID("dialogues");
  for (std::size_t i = 0; i < list.count; ++i)
  {
    level::DialogueList::Entry& entry = list.entries[i];
    ImGui::PushID(static_cast<int>(i));
    ImGui::SetNextItemWidth(110.0F);
    if (ImGui::BeginCombo("##with", entry.with.empty() ? "the player" : entry.with.c_str()))
    {
      if (ImGui::Selectable("the player", entry.with.empty()))
      {
        entry.with.clear();
        changed = true;
      }
      for (std::size_t o = 0; o < pr.game_objects.size(); ++o)
      {
        const level::GameObject& other = pr.game_objects[o];
        // Whoever the player plays is offered as that, so that it goes on being them
        if (o == index or !level::can_talk(other.kind, other.type.view()) or other.type == "Player")
        {
          continue;
        }
        if (ImGui::Selectable(other.name.c_str(), entry.with == other.name))
        {
          entry.with = other.name;
          changed = true;
        }
      }
      ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("Who it is with");
    ImGui::SameLine(0.0F, 4.0F);
    const bool missing = !entry.file.empty() and std::ranges::find(files, entry.file) == files.end();
    const std::string_view file = project::file_name(entry.file.view());
    if (missing)
    {
      ImGui::PushStyleColor(ImGuiCol_Text, kBad);
    }
    ImGui::SetNextItemWidth(std::max(80.0F, ImGui::GetContentRegionAvail().x - 76.0F));
    const bool open = ImGui::BeginCombo(
      "##file", entry.file.empty() ? "(choose one)" : format<128>("%.*s", static_cast<int>(file.size()), file.data()));
    if (missing)
    {
      ImGui::PopStyleColor();
    }
    if (open)
    {
      if (ImGui::IsWindowAppearing())
      {
        app.dialogue.files.stale = true;
      }
      if (ImGui::Selectable("New"))
      {
        // Under this character's name, or as near to it as is free
        Status s = Status::error("no name is free");
        for (int n = 1; n < 100 and !s.ok; ++n)
        {
          s = make_dialogue(
            app,
            (n == 1) ? format<96>("%s", object.name.c_str()) : format<96>("%s-%d", object.name.c_str(), n),
            entry.file);
          if (!s.ok and !has_project(app))
          {
            break;
          }
        }
        report(app, s);
        changed = s.ok;
        if (Path absolute; s.ok and project::resolve(pr.root.view(), entry.file.view(), absolute).ok)
        {
          request_dialogue(app, absolute.view());
        }
      }
      ImGui::SetItemTooltip("Makes one for this character, named after them, and opens it");
      for (const Path& each : files)
      {
        if (ImGui::Selectable(each.c_str(), entry.file == each))
        {
          entry.file = each;
          changed = true;
        }
      }
      ImGui::EndCombo();
    }
    else if (missing)
    {
      ImGui::SetItemTooltip("%s\nThere is no such file, and the game does not start without it.", entry.file.c_str());
    }
    ImGui::SameLine(0.0F, 4.0F);
    ImGui::BeginDisabled(entry.file.empty() or missing);
    if (ImGui::Button("Edit"))
    {
      if (Path absolute; project::resolve(pr.root.view(), entry.file.view(), absolute).ok)
      {
        request_dialogue(app, absolute.view());
      }
    }
    ImGui::EndDisabled();
    ImGui::SameLine(0.0F, 4.0F);
    if (ImGui::Button("x##remove"))
    {
      gone = i;
    }
    ImGui::SetItemTooltip("They have nothing to say here anymore. The file stays.");
    ImGui::PopID();
  }
  if (gone < list.count)
  {
    std::copy(list.entries.begin() + gone + 1, list.entries.begin() + list.count, list.entries.begin() + gone);
    --list.count;
    changed = true;
  }
  ImGui::BeginDisabled(list.count >= level::kMaxObjectDialogues);
  if (ImGui::Button("Add a dialogue"))
  {
    list.entries[list.count++] = {};
    changed = true;
  }
  ImGui::EndDisabled();
  ImGui::PopID();
  if (changed)
  {
    pr.game_objects[index].dialogues = project::intern_text(pr, level::pack_dialogues(list).view());
  }
  return changed;
}

void dialogues_window(App& app)
{
  DialogueWindow& w = app.dialogue;
  // A step is all that is done before the mouse, or the keyboard, is let go
  if (w.changed and !ImGui::IsAnyItemActive())
  {
    commit_dialogue(app);
  }
  w.focused = false;
  if (!w.open)
  {
    return;
  }
  ImGui::SetNextWindowSize(ImVec2{1120.0F, 680.0F}, ImGuiCond_FirstUseEver);
  if (!ImGui::Begin("Dialogues", &w.open, ImGuiWindowFlags_NoNavInputs))
  {
    ImGui::End();
    return;
  }
  if (skip_while_busy(app))
  {
    return;
  }
  w.focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
  file_row(app);
  if (!w.message.empty())
  {
    ImGui::TextDisabled("%s", w.message.c_str());
    ImGui::SameLine();
    if (ImGui::SmallButton("x##message"))
    {
      w.message.clear();
    }
  }
  if (!w.loaded)
  {
    ImGui::Separator();
    ImGui::TextDisabled(
      has_project(app) ? "Nothing is open. Make a dialogue, or open one."
                       : "Dialogues are a project's. Make or open one first (File > New project).");
    ImGui::End();
    return;
  }
  if (ImGui::BeginChild("##fields", ImVec2{320.0F, 0.0F}, ImGuiChildFlags_ResizeX, ImGuiWindowFlags_NoNavInputs))
  {
    node_fields(app);
    fact_list(app);
    problem_list(app);
  }
  ImGui::EndChild();
  ImGui::SameLine();
  if (ImGui::BeginChild(
        "##steps",
        ImVec2{0.0F, 0.0F},
        ImGuiChildFlags_None,
        ImGuiWindowFlags_NoNavInputs | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
  {
    dialogue_graph(app);
  }
  ImGui::EndChild();
  ImGui::End();
}

}  // namespace lvl::editor
