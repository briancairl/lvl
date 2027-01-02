/**
 * @copyright 2027-present Brian Cairl
 *
 * @file behaviors.cpp
 *
 * The Behaviors window, where what objects do by themselves is drawn: the open behavior as a document (its file, its
 * undo steps and what may replace it), its facts, and who has it.
 *
 * A behavior is not in the manifest: the objects that have it name its file (GameObject::behavior), as they do a
 * dialogue. Any number of them may have the same.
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
#include "behaviors.hpp"
#include "lvl/behavior/behavior_io.hpp"
#include "lvl/core/file.hpp"
#include "lvl/core/logging.hpp"
#include "lvl/project/game_objects.hpp"

namespace lvl::editor
{
namespace
{

using behavior::Behavior;
using behavior::kNone;
using behavior::Node;
using behavior::NodeType;

constexpr ImVec4 kWarning{0.95F, 0.75F, 0.35F, 1.0F};
constexpr ImVec4 kBad{1.0F, 0.45F, 0.4F, 1.0F};

[[nodiscard]] bool has_project(const App& app) { return !app.project_path.empty() and !app.project->root.empty(); }

/// Points what is selected, and what is being done, at something that is there
void check_selection(App& app)
{
  BehaviorWindow& w = app.behavior;
  w.node = std::min(w.node, w.behavior.node_count - 1);
  w.fact_named = kNone;
  w.graph.wiring = w.graph.moving = w.graph.menu = kNone;
}

void look_for_problems(App& app)
{
  BehaviorWindow& w = app.behavior;
  w.problem_count = behavior::check(w.behavior, w.problems);
  look_for_unknown_names(app);
}

/// Makes one undo step of what has been changed since the last
void commit_behavior(App& app)
{
  BehaviorWindow& w = app.behavior;
  if (w.changed)
  {
    behavior::commit(w.history, w.behavior, w.change.c_str());
    w.changed = false;
  }
}

void step_back(App& app, bool forward)
{
  BehaviorWindow& w = app.behavior;
  commit_behavior(app);
  if (forward ? behavior::redo(w.history, w.behavior) : behavior::undo(w.history, w.behavior))
  {
    check_selection(app);
    look_for_problems(app);
  }
}

void close_behavior(App& app)
{
  BehaviorWindow& w = app.behavior;
  w.loaded = w.changed = false;
  w.path.clear();
  w.message.clear();
}

/// Opens what was asked for, whatever that does to the open one
void perform_request(App& app)
{
  BehaviorWindow& w = app.behavior;
  w.requested = false;
  const Path path = w.request;
  if (const Status s = behavior::load_behavior(path.c_str(), w.beside, app.memory.frame); !s.ok)
  {
    report(app, s);
    return;
  }
  behavior::copy(w.beside, w.behavior);
  w.path = path;
  w.loaded = true;
  w.changed = false;
  w.message.clear();
  behavior::reset(w.history, w.behavior);
  w.node = w.behavior.root;
  check_selection(app);
  look_for_hints(app);
  look_for_problems(app);
  w.graph = BehaviorGraph{.show_all = true, .width = w.graph.width, .height = w.graph.height};
  LVL_LOG_INFO() << "Opened '" << path << "'";
}

/// Where a behavior of that name goes, relative to the project and not; fails if there is one
Status free_place(const App& app, std::string_view name, Path& relative, Path& absolute)
{
  if (!has_project(app))
  {
    return Status::error("a behavior is a project's: make or open one first (File > New project)");
  }
  LVL_RETURN_IF_ERROR(project::project_file(project::Folder::kBehaviors, name, behavior::kSuffix, relative));
  LVL_RETURN_IF_ERROR(project::resolve(app.project->root.view(), relative.view(), absolute));
  return file::exists(absolute.c_str()) ? Status::error("there already is a '%s'", relative.c_str()) : Status::okay();
}

/// Writes one to a file that is not there yet, in a folder that may not be either
Status write_new(App& app, const Behavior& written, const Path& absolute)
{
  // A project from before there were any has no folder for them
  std::error_code ec;
  std::filesystem::create_directories(std::filesystem::path{project::parent_path(absolute.view())}, ec);
  LVL_RETURN_IF_ERROR(behavior::save_behavior(absolute.c_str(), written));
  app.behavior.files.stale = true;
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
    Name& name = app.behavior.file_name;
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

/// The row that says which behavior is open, and opens another
void file_row(App& app)
{
  BehaviorWindow& w = app.behavior;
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
    const Status s = make_behavior(app, w.file_name.view(), relative);
    report(app, s);
    if (s.ok and project::resolve(app.project->root.view(), relative.view(), absolute).ok)
    {
      request_behavior(app, absolute.view());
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
    const std::span<const Path> files = behavior_files(app);
    for (const Path& file : files)
    {
      Path absolute;
      if (
        project::resolve(app.project->root.view(), file.view(), absolute).ok and
        ImGui::MenuItem(file.c_str(), nullptr, w.loaded and w.path == absolute))
      {
        request_behavior(app, absolute.view());
      }
    }
    if (files.empty())
    {
      ImGui::TextDisabled("The project has no behaviors yet.");
    }
    ImGui::EndPopup();
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  ImGui::BeginDisabled(!w.loaded);
  if (ImGui::Button("Save"))
  {
    static_cast<void>(save_behavior(app));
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
    s = s.ok ? write_new(app, w.behavior, absolute) : s;
    report(app, s);
    if (s.ok)
    {
      commit_behavior(app);
      w.path = absolute;
      behavior::mark_saved(w.history);
    }
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  if (ImGui::Button("Arrange"))
  {
    behavior::arrange(w.behavior);
    w.graph.show_all = true;
    behavior_changed(app, "Arrange");
  }
  ImGui::SetItemTooltip("Lays the steps out evenly, each over those under it, in the order that they have");
  ImGui::EndDisabled();
  ImGui::SameLine();
  info_button(
    "about",
    "What an object does by itself: a tree of steps, which the game goes through from the top many times a second. Any "
    "object can have one, the player included, and any number of them the same; it is given in their properties, or "
    "under Who has it here.\n\n"
    "Each step works out, fails, or is still under way. Sequence does those under it one after another, from left to "
    "right. First that works does the first that there is a use for, so what matters most goes to its left: when the "
    "condition of that comes to be met, it takes over from whatever is under way further to the right.\n\n"
    "An If asks how things are and a When waits for something to happen: to the object, in the world, or in a "
    "dialogue. An event of a dialogue is a signal here, and the facts of one can be asked for, and changed.\n\n"
    "The game keeps the facts of a behavior, and where in it they are, for each object apart, and saves them with the "
    "game.\n\n"
    "Right-click the canvas to add a step, and drag from the dot under a step to another to put that under it. Letting "
    "go over nothing adds one there. Drag a step to move it with all that is under it, or with Shift on its own. Those "
    "under a step are in the order that they are from left to right. Right-click a wire to take it away, and a step "
    "for what can be done with it. Drag the background to move about, and zoom with the wheel.\n\n"
    "Ctrl+Z and Ctrl+Y undo and redo here while this window has the focus. Delete deletes the step that is selected, "
    "and with Shift all that is under it too.");
  if (w.loaded)
  {
    const std::string_view file = project::file_name(w.path.view());
    ImGui::SameLine();
    ImGui::TextDisabled("%.*s%s", static_cast<int>(file.size()), file.data(), behavior_modified(app) ? " *" : "");
    ImGui::SetItemTooltip("%s", w.path.c_str());
  }
}

void fact_list(App& app)
{
  BehaviorWindow& w = app.behavior;
  Behavior& d = w.behavior;
  info_header(
    "Facts",
    "Numbers that each object that has this keeps for itself, changed by its Remember steps and asked for by its "
    "conditions. What is here is what each is at first. Those of a dialogue are the dialogue's own.");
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
      const Status s = behavior::rename_fact(d, f, shown.view());
      if (s.ok)
      {
        behavior_changed(app, "Rename fact");
      }
      w.message.assign(s.message.view());
      w.fact_named = kNone;
    }
    ImGui::SameLine(0.0F, 4.0F);
    ImGui::SetNextItemWidth(70.0F);
    if (ImGui::DragInt("##initial", &d.facts[f].initial, 0.1F))
    {
      behavior_changed(app, "Change fact");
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
    const Status s = behavior::remove_fact(d, gone);
    if (s.ok)
    {
      behavior_changed(app, "Delete fact");
    }
    w.message.assign(s.ok ? std::string_view{} : format<256>("Not deleted: %s", s.message.c_str()));
  }
  ImGui::BeginDisabled(d.fact_count >= behavior::kMaxFacts);
  if (ImGui::Button("Add a fact"))
  {
    static_cast<void>(behavior::add_fact(d));
    behavior_changed(app, "Add fact");
  }
  ImGui::EndDisabled();
  ImGui::PopID();
}

/// Who has the open behavior, and giving it to somebody
void owner_list(App& app)
{
  project::Project& pr = *app.project;
  info_header(
    "Who has it",
    "Any object can have it, whoever the player plays as well: what the keys say goes before what it does then.");
  ImGui::PushID("owners");
  const std::string_view root = pr.root.view();
  Path relative;
  const bool inside = project::relativize(root, app.behavior.path.view(), relative).ok;
  bool changed = false;
  for (std::size_t i = 0; i < pr.game_objects.size(); ++i)
  {
    level::GameObject& object = pr.game_objects[i];
    if (!has_open_behavior(app, object))
    {
      continue;
    }
    ImGui::PushID(static_cast<int>(i));
    if (ImGui::SmallButton("x##take"))
    {
      object.behavior = {};
      changed = true;
    }
    ImGui::SetItemTooltip("Take it away from them");
    ImGui::SameLine();
    ImGui::TextUnformatted(object.name.c_str());
    ImGui::PopID();
  }
  ImGui::BeginDisabled(!inside);
  if (ImGui::BeginCombo("##give", "Give it to...", ImGuiComboFlags_HeightLarge))
  {
    for (std::size_t i = 0; i < pr.game_objects.size(); ++i)
    {
      level::GameObject& object = pr.game_objects[i];
      if (object.kind != level::GameObjectKind::kObject or has_open_behavior(app, object))
      {
        continue;
      }
      ImGui::PushID(static_cast<int>(i));
      if (ImGui::Selectable(object.name.c_str()))
      {
        object.behavior = project::intern_text(pr, relative.view());
        changed = true;
      }
      if (!object.behavior.empty())
      {
        ImGui::SameLine();
        ImGui::TextDisabled("instead of %s", object.behavior.c_str());
      }
      ImGui::PopID();
    }
    ImGui::EndCombo();
  }
  ImGui::EndDisabled();
  if (changed)
  {
    app.project_modified = true;
    look_for_hints(app);
    look_for_problems(app);
  }
  ImGui::PopID();
}

void problem_list(App& app)
{
  BehaviorWindow& w = app.behavior;
  if (w.problem_count == 0)
  {
    return;
  }
  ImGui::SeparatorText(format<48>("To look at (%zu)###problems", w.problem_count));
  ImGui::PushStyleColor(ImGuiCol_Text, kWarning);
  for (std::size_t i = 0; i < w.problem_count; ++i)
  {
    const behavior::Problem& problem = w.problems[i];
    ImGui::PushID(static_cast<int>(i));
    ImGui::TextWrapped("%s", problem.text.c_str());
    if (ImGui::IsItemClicked() and problem.node < w.behavior.node_count)
    {
      w.node = problem.node;
      show_behavior_node(app, problem.node);
    }
    ImGui::PopID();
  }
  ImGui::PopStyleColor();
}

}  // namespace

// ---------------------------------------------------------------------------------------------------
// What the other parts use
// ---------------------------------------------------------------------------------------------------

void behavior_changed(App& app, const char* what)
{
  app.behavior.changed = true;
  app.behavior.change.assign(what);
  look_for_problems(app);
}

std::size_t add_behavior_node(App& app, NodeType type, float x, float y)
{
  BehaviorWindow& w = app.behavior;
  const std::size_t added = behavior::add_node(w.behavior, type, std::round(x), std::round(y));
  if (added == kNone)
  {
    report(app, Status::error("a behavior has room for %zu steps", behavior::kMaxNodes));
    return added;
  }
  w.node = added;
  behavior_changed(app, "Add step");
  return added;
}

void delete_behavior_node(App& app, std::size_t node, bool with_all_under_it)
{
  BehaviorWindow& w = app.behavior;
  if (w.behavior.node_count < 2)
  {
    w.message = "A behavior has at least one step.";
    return;
  }
  // What it was under is what is selected then
  const Name above =
    (w.behavior.nodes[node].above() == kNone) ? Name{} : w.behavior.nodes[w.behavior.nodes[node].above()].name;
  with_all_under_it ? behavior::remove_tree(w.behavior, node) : behavior::remove_node(w.behavior, node);
  w.message.clear();
  const std::size_t next = behavior::find_node(w.behavior, above.view());
  w.node = (next == kNone) ? w.behavior.root : next;
  check_selection(app);
  behavior_changed(app, with_all_under_it ? "Delete steps" : "Delete step");
}

void put_behavior_node(App& app, std::size_t node, std::size_t above)
{
  BehaviorWindow& w = app.behavior;
  if (w.behavior.nodes[node].above() == above)
  {
    return;
  }
  const Status s = behavior::put_under(w.behavior, node, above);
  w.message.assign(s.message.view());
  if (s.ok)
  {
    behavior_changed(app, (above == kNone) ? "Remove wire" : "Add wire");
  }
}

// ---------------------------------------------------------------------------------------------------
// What the rest of the editor uses
// ---------------------------------------------------------------------------------------------------

void create_behaviors(App& app)
{
  BehaviorWindow& w = app.behavior;
  memory::Arena& arena = app.memory.behavior;
  behavior::create(w.behavior, arena);
  behavior::create(w.beside, arena);
  w.files.paths = {memory::allocate<Path>(arena, DialogueFiles::kCapacity, Path{}), DialogueFiles::kCapacity};
  const auto reserve = [&arena](BehaviorHints::Names& names) {
    names.names = {memory::allocate<Name>(arena, BehaviorHints::kCapacity, Name{}), BehaviorHints::kCapacity};
  };
  reserve(w.hints.facts);
  reserve(w.hints.steps);
  reserve(w.hints.events);
  // Whatever is left is how far back undoing goes
  behavior::create(w.history, arena, memory::available(arena) - 64);
}

bool behavior_modified(const App& app)
{
  const BehaviorWindow& w = app.behavior;
  return w.loaded and (w.changed or w.history.modified());
}

void request_behavior(App& app, std::string_view path)
{
  BehaviorWindow& w = app.behavior;
  w.open = true;
  ImGui::SetWindowFocus("Behaviors");
  if (w.loaded and w.path == path)
  {
    // It is open, with whatever has been done to it since
    return;
  }
  w.requested = true;
  w.request.assign(path);
  if (!behavior_modified(app))
  {
    perform_request(app);
  }
}

void behavior_prompt(App& app)
{
  BehaviorWindow& w = app.behavior;
  if (!w.requested)
  {
    return;
  }
  if (!ImGui::IsPopupOpen("Unsaved behavior"))
  {
    ImGui::OpenPopup("Unsaved behavior");
  }
  if (!ImGui::BeginPopupModal("Unsaved behavior", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
  {
    return;
  }
  const std::string_view file = project::file_name(w.path.view());
  ImGui::Text("The behavior '%.*s' has unsaved changes.", static_cast<int>(file.size()), file.data());
  ImGui::TextUnformatted("Save them first?");
  ImGui::Spacing();
  if (ImGui::Button("Save") or ImGui::IsKeyPressed(ImGuiKey_Enter))
  {
    ImGui::CloseCurrentPopup();
    if (save_behavior(app))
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

Status make_behavior(App& app, std::string_view name, Path& relative)
{
  Path absolute;
  LVL_RETURN_IF_ERROR(free_place(app, name, relative, absolute));
  Behavior& made = app.behavior.beside;
  behavior::start_behavior(made);
  return write_new(app, made, absolute);
}

bool save_behavior(App& app)
{
  BehaviorWindow& w = app.behavior;
  if (!w.loaded)
  {
    return true;
  }
  commit_behavior(app);
  const Status s = behavior::save_behavior(w.path.c_str(), w.behavior);
  report(app, s);
  if (s.ok)
  {
    behavior::mark_saved(w.history);
    w.files.stale = true;
    app.version.stale = true;
    LVL_LOG_INFO() << "Saved '" << w.path << "'";
  }
  return s.ok;
}

void reread_behavior(App& app)
{
  BehaviorWindow& w = app.behavior;
  if (!w.loaded)
  {
    return;
  }
  const Path path = w.path;
  close_behavior(app);
  if (file::exists(path.c_str()))
  {
    w.request = path;
    perform_request(app);
  }
}

bool behavior_shortcuts(App& app)
{
  BehaviorWindow& w = app.behavior;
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
    static_cast<void>(save_behavior(app));
  }
  else if (ImGui::IsKeyPressed(ImGuiKey_Delete, false))
  {
    delete_behavior_node(app, w.node, io.KeyShift);
  }
  // The level's keys are for when it is the level that is looked at, but for opening and making another
  return !(io.KeyCtrl and (ImGui::IsKeyPressed(ImGuiKey_O) or ImGui::IsKeyPressed(ImGuiKey_N)));
}

std::span<const Path> behavior_files(App& app)
{
  DialogueFiles& files = app.behavior.files;
  if (files.stale or files.root != app.project->root)
  {
    files.stale = false;
    files.root = app.project->root;
    files.count = 0;
    Path folder;
    std::error_code ec;
    if (has_project(app) and project::subfolder(files.root.view(), project::Folder::kBehaviors, folder).ok)
    {
      for (std::filesystem::directory_iterator it{folder.c_str(), ec}, end; !ec and it != end; it.increment(ec))
      {
        const std::string name = it->path().filename().string();
        Path& path = files.paths[files.count];
        if (
          name.ends_with(behavior::kSuffix) and
          project::join(project::folder_path(project::Folder::kBehaviors), name, path).ok and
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

bool object_behavior(App& app, std::size_t index)
{
  project::Project& pr = *app.project;
  level::GameObject& object = pr.game_objects[index];
  const std::span<const Path> files = behavior_files(app);
  const bool missing =
    !object.behavior.empty() and std::ranges::find(files, object.behavior.view(), &Path::view) == files.end();
  const auto open_it = [&] {
    if (Path absolute; project::resolve(pr.root.view(), object.behavior.view(), absolute).ok)
    {
      request_behavior(app, absolute.view());
    }
  };
  bool changed = false;
  ImGui::PushID("behavior");
  if (missing)
  {
    ImGui::PushStyleColor(ImGuiCol_Text, kBad);
  }
  const std::string_view file = project::file_name(object.behavior.view());
  ImGui::SetNextItemWidth(std::max(80.0F, ImGui::CalcItemWidth() - 44.0F));
  const bool open = ImGui::BeginCombo(
    "##file", object.behavior.empty() ? "(none)" : format<128>("%.*s", static_cast<int>(file.size()), file.data()));
  if (missing)
  {
    ImGui::PopStyleColor();
  }
  if (open)
  {
    if (ImGui::IsWindowAppearing())
    {
      app.behavior.files.stale = true;
    }
    if (ImGui::Selectable("(none)", object.behavior.empty()))
    {
      object.behavior = {};
      changed = true;
    }
    if (ImGui::Selectable("New"))
    {
      // Under this object's name, or as near to it as is free
      Path made;
      Status s = Status::error("no name is free");
      for (int n = 1; n < 100 and !s.ok; ++n)
      {
        s = make_behavior(
          app, (n == 1) ? format<96>("%s", object.name.c_str()) : format<96>("%s-%d", object.name.c_str(), n), made);
        if (!s.ok and !has_project(app))
        {
          break;
        }
      }
      report(app, s);
      if (s.ok)
      {
        object.behavior = project::intern_text(pr, made.view());
        changed = true;
        open_it();
      }
    }
    ImGui::SetItemTooltip("Makes one for this object, named after it, and opens it");
    for (const Path& each : files)
    {
      if (ImGui::Selectable(each.c_str(), object.behavior == each.view()))
      {
        object.behavior = project::intern_text(pr, each.view());
        changed = true;
      }
    }
    ImGui::EndCombo();
  }
  else if (missing)
  {
    ImGui::SetItemTooltip(
      "%s\nThere is no such file, and the game does not start without it.", object.behavior.c_str());
  }
  else
  {
    ImGui::SetItemTooltip("What it does by itself. Any object can have one, and any number of them the same.");
  }
  ImGui::SameLine(0.0F, 4.0F);
  ImGui::BeginDisabled(object.behavior.empty() or missing);
  if (ImGui::Button("Edit"))
  {
    open_it();
  }
  ImGui::EndDisabled();
  ImGui::SameLine(0.0F, 4.0F);
  ImGui::TextUnformatted("Behavior");
  ImGui::PopID();
  if (changed and app.behavior.loaded)
  {
    look_for_hints(app);
    look_for_problems(app);
  }
  return changed;
}

void behaviors_window(App& app)
{
  BehaviorWindow& w = app.behavior;
  // A step is all that is done before the mouse, or the keyboard, is let go
  if (w.changed and !ImGui::IsAnyItemActive())
  {
    commit_behavior(app);
  }
  if (!w.open)
  {
    w.focused = false;
    return;
  }
  ImGui::SetNextWindowSize(ImVec2{1120.0F, 680.0F}, ImGuiCond_FirstUseEver);
  if (!ImGui::Begin("Behaviors", &w.open, ImGuiWindowFlags_NoNavInputs))
  {
    w.focused = false;
    ImGui::End();
    return;
  }
  if (skip_while_busy(app))
  {
    return;
  }
  const bool focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
  if (focused and !w.focused and w.loaded)
  {
    // A dialogue, or the objects, may have been changed since
    look_for_hints(app);
    look_for_problems(app);
  }
  w.focused = focused;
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
      has_project(app) ? "Nothing is open. Make a behavior, or open one."
                       : "Behaviors are a project's. Make or open one first (File > New project).");
    ImGui::End();
    return;
  }
  if (ImGui::BeginChild("##fields", ImVec2{320.0F, 0.0F}, ImGuiChildFlags_ResizeX, ImGuiWindowFlags_NoNavInputs))
  {
    behavior_node_fields(app);
    fact_list(app);
    owner_list(app);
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
    behavior_graph(app);
  }
  ImGui::EndChild();
  ImGui::End();
}

}  // namespace lvl::editor
