/**
 * @copyright 2026-present Brian Cairl
 *
 * @file version.cpp
 *
 * The Version control window: the project folder's history, kept in git.
 *
 * A project is a folder of human-readable files with a fixed layout, which is exactly what git is
 * good at -- so this is the git the user already has, driven from the editor, rather than a version
 * store of lvl's own (see vcs/git.hpp). It answers the four questions a person working on a project
 * asks of its history: what have I changed since the last version, make this a version, what are
 * the versions, and put it back to one of them. Pushing the history to a remote is one button,
 * using whatever credentials the environment already has; setting those up is not lvl's business.
 *
 * Everything is limited to the project folder, so a project inside a larger repository -- a game's,
 * beside its code -- never has anything outside the folder committed or restored from here.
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

constexpr ImVec4 kBad{1.0F, 0.45F, 0.4F, 1.0F};
constexpr ImVec4 kWarn{1.0F, 0.75F, 0.3F, 1.0F};
constexpr ImVec4 kAdded{0.45F, 0.85F, 0.45F, 1.0F};
constexpr ImVec4 kModified{0.95F, 0.8F, 0.35F, 1.0F};
constexpr ImVec4 kDim{0.55F, 0.55F, 0.58F, 1.0F};

constexpr std::size_t kNone = static_cast<std::size_t>(-1);

constexpr const char* kInfo =
  "The project folder's history, kept in git.\n\n"
  "Changes lists what is different in the project's files since the last version. Save first: what "
  "the editor has not written yet is not in the files, so it is not in a version either.\n\n"
  "Commit makes those changes a version, with a message saying what changed. Only the project "
  "folder is committed, even when it sits inside a larger repository.\n\n"
  "Push sends the versions to the remote, using the git credentials this machine already has (an "
  "ssh key, a credential helper, gh auth). A branch with no upstream yet is pushed to the first "
  "remote and tracks it from then on.\n\n"
  "History lists the versions that touched the project. Right-click one to restore it: the files go "
  "back to how they were, as changes you then commit, and the project is reopened from them. Nothing "
  "in the history is lost, so a restore is undone by restoring the version before it.";

/// The colour a status letter is drawn in
ImVec4 change_color(const vcs::Change& c)
{
  if (c.staged == '?' or c.staged == 'A' or c.unstaged == 'A')
  {
    return kAdded;
  }
  if (c.staged == 'D' or c.unstaged == 'D' or c.staged == 'U')
  {
    return kBad;
  }
  return kModified;
}

/// One letter for a change, as a person reads it: new, modified, deleted, renamed, conflicted
char change_letter(const vcs::Change& c)
{
  if (c.staged == '?')
  {
    return 'N';
  }
  const char shown = (c.unstaged != '.') ? c.unstaged : c.staged;
  return (shown == 'A') ? 'N' : shown;
}

/// Starts <code>operation</code> as a job from what the window holds
void start_git(App& app, GitOperation operation)
{
  VersionWindow& w = app.version;
  if (auto* job = prepare_job<GitJob>(app); job != nullptr)
  {
    job->operation = operation;
    job->root = app.project->root;
    job->message = w.message;
    job->ignore_artifacts = w.ignore_artifacts;
    job->remote = (w.snapshot.remote_count > 0) ? w.snapshot.remotes[0].name : w.remote_name;
    job->url = w.remote_url;
    // The arrays live in the vcs arena, which a refresh would reuse; the push only reads the branch
    job->state = w.snapshot;
    job->state.changes = nullptr;
    job->state.commits = nullptr;
    job->state.remotes = nullptr;
    job->state.change_count = job->state.commit_count = job->state.remote_count = 0;
    job->hash = w.restore;
    start_job(app);
  }
}

void branch_section(App& app)
{
  VersionWindow& w = app.version;
  const vcs::Snapshot& s = w.snapshot;
  if (s.detached)
  {
    ImGui::TextColored(kWarn, "No branch checked out (detached)");
  }
  else
  {
    ImGui::Text("Branch: %s", s.branch.c_str());
  }
  ImGui::SameLine();
  if (s.upstream.empty())
  {
    ImGui::TextDisabled("(no upstream)");
  }
  else if (s.ahead == 0 and s.behind == 0)
  {
    ImGui::TextDisabled("(up to date with %s)", s.upstream.c_str());
  }
  else
  {
    ImGui::TextDisabled("(%s: %d ahead, %d behind)", s.upstream.c_str(), s.ahead, s.behind);
  }
  if (!s.prefix.empty())
  {
    ImGui::TextDisabled("In the repository at %s, as %s", s.top.c_str(), s.prefix.c_str());
  }

  if (s.remote_count == 0)
  {
    ImGui::TextColored(kDim, "No remote to push to.");
    ImGui::SetNextItemWidth(90.0F);
    input_text("##remote-name", w.remote_name);
    ImGui::SetItemTooltip("The remote's name");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(std::max(120.0F, ImGui::GetContentRegionAvail().x - 110.0F));
    input_text("##remote-url", w.remote_url);
    ImGui::SetItemTooltip("Where the versions are pushed: git@github.com:you/project.git, or a path");
    ImGui::SameLine();
    ImGui::BeginDisabled(w.remote_name.empty() or w.remote_url.empty());
    if (ImGui::Button("Add remote"))
    {
      start_git(app, GitOperation::kAddRemote);
    }
    ImGui::EndDisabled();
    return;
  }
  ImGui::Text("Remote: %s", s.remotes[0].name.c_str());
  ImGui::SameLine();
  ImGui::TextDisabled("%s", s.remotes[0].url.c_str());

  // A branch with no upstream is pushed to the first remote and tracks it from then on
  const bool can_push = !s.initial and !s.detached and (s.upstream.empty() or s.ahead > 0);
  ImGui::BeginDisabled(!can_push);
  const char* label = s.upstream.empty() ? format<96>("Push to %s", s.remotes[0].name.c_str())
    : (s.ahead > 0)                      ? format<96>("Push %d version(s)", s.ahead)
                                         : "Push";
  if (ImGui::Button(label))
  {
    start_git(app, GitOperation::kPush);
  }
  ImGui::EndDisabled();
  if (s.initial)
  {
    ImGui::SetItemTooltip("Commit a version first");
  }
  else if (!can_push and !s.detached)
  {
    ImGui::SetItemTooltip("Every version is already on %s", s.upstream.c_str());
  }
  if (s.behind > 0)
  {
    ImGui::TextColored(
      kWarn,
      "%s has %d version(s) this copy does not. Pull them (outside the editor) before pushing.",
      s.upstream.c_str(),
      s.behind);
  }
}

void changes_section(App& app)
{
  VersionWindow& w = app.version;
  const vcs::Snapshot& s = w.snapshot;
  info_header(
    format<64>("Changes (%zu%s)###changes", s.change_count, s.more_changes ? "+" : ""),
    "What is different in the project's files since the last version: N new, M modified, D deleted, "
    "R renamed, U in conflict. Only files under the project folder are listed.");
  if (app.modified or app.project_modified or documents_modified(app))
  {
    ImGui::TextColored(kWarn, "The editor has unsaved changes, which a version made now leaves out.");
    ImGui::SameLine();
    if (ImGui::SmallButton("Save"))
    {
      save_open(app);
    }
  }
  if (ImGui::BeginChild("##changes-list", ImVec2{0.0F, 120.0F}, ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeY))
  {
    if (s.change_count == 0)
    {
      ImGui::TextColored(kDim, s.initial ? "Nothing to commit yet." : "No changes since the last version.");
    }
    ImGui::PushID("changes");
    for (std::size_t i = 0; i < s.change_count; ++i)
    {
      const vcs::Change& c = s.changes[i];
      ImGui::TextColored(change_color(c), "%c", change_letter(c));
      ImGui::SameLine();
      if (c.from.empty())
      {
        ImGui::TextUnformatted(c.path.c_str());
      }
      else
      {
        ImGui::Text("%s  <-  %s", c.path.c_str(), c.from.c_str());
      }
    }
    if (s.more_changes)
    {
      ImGui::TextColored(kDim, "... and more");
    }
    ImGui::PopID();
  }
  ImGui::EndChild();

  ImGui::InputTextMultiline(
    "##message", w.message.data, w.message.capacity(), ImVec2{-1.0F, ImGui::GetTextLineHeight() * 3.5F});
  if (w.message.empty() and !ImGui::IsItemActive())
  {
    // A hint drawn over the empty box, as InputTextWithHint does for one line
    const ImVec2 at = ImGui::GetItemRectMin();
    ImGui::GetWindowDrawList()->AddText(
      ImVec2{at.x + ImGui::GetStyle().FramePadding.x, at.y + ImGui::GetStyle().FramePadding.y},
      ImGui::GetColorU32(ImGuiCol_TextDisabled),
      "What changed in this version?");
  }
  const bool can_commit = s.change_count > 0 and !w.message.empty();
  ImGui::BeginDisabled(!can_commit);
  if (ImGui::Button("Commit"))
  {
    start_git(app, GitOperation::kCommit);
  }
  ImGui::EndDisabled();
  if (s.change_count > 0 and w.message.empty())
  {
    ImGui::SetItemTooltip("Say what changed first");
  }
}

void history_section(App& app)
{
  VersionWindow& w = app.version;
  const vcs::Snapshot& s = w.snapshot;
  info_header(
    format<64>("History (%zu)###history", s.commit_count),
    "The versions that touched the project folder, newest first. Right-click one to restore the "
    "project's files to it.");
  if (!ImGui::BeginChild("##history-list", ImVec2{0.0F, 0.0F}, ImGuiChildFlags_Borders))
  {
    ImGui::EndChild();
    return;
  }
  if (s.commit_count == 0)
  {
    ImGui::TextColored(kDim, "No versions yet.");
  }
  ImGui::PushID("history");
  for (std::size_t i = 0; i < s.commit_count; ++i)
  {
    const vcs::Commit& c = s.commits[i];
    ImGui::PushID(static_cast<int>(i));
    if (ImGui::Selectable(
          format<320>("%s  %s", c.short_hash.c_str(), c.subject.c_str()),
          w.selected == i,
          ImGuiSelectableFlags_AllowOverlap))
    {
      w.selected = i;
    }
    ImGui::SetItemTooltip("%s\n%s, %s\n\n%s", c.hash.c_str(), c.author.c_str(), c.when.c_str(), c.subject.c_str());
    ImGui::SameLine();
    ImGui::TextColored(kDim, "%s, %s", c.author.c_str(), c.when.c_str());
    if (ImGui::BeginPopupContextItem("##commit-menu"))
    {
      w.selected = i;
      // The newest version is what the files already are, unless they have changed since
      const bool pointless = i == 0 and s.change_count == 0;
      if (ImGui::MenuItem("Restore this version...", nullptr, false, !pointless))
      {
        // The confirmation is a modal, which cannot open inside a menu: it opens at window level
        w.restore = c.hash;
        w.restore_subject = c.subject;
      }
      if (ImGui::MenuItem("Copy its hash"))
      {
        ImGui::SetClipboardText(c.hash.c_str());
      }
      ImGui::EndPopup();
    }
    ImGui::PopID();
  }
  ImGui::PopID();
  ImGui::EndChild();
}

/// "Put the files back to this version?"
void restore_prompt(App& app)
{
  VersionWindow& w = app.version;
  if (!w.restore.empty() and !ImGui::IsPopupOpen("Restore a version"))
  {
    ImGui::OpenPopup("Restore a version");
  }
  if (!ImGui::BeginPopupModal("Restore a version", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
  {
    return;
  }
  const vcs::Snapshot& s = w.snapshot;
  ImGui::Text("Put the project's files back to version %.7s?", w.restore.c_str());
  ImGui::TextDisabled("\"%s\"", w.restore_subject.c_str());
  ImGui::Spacing();
  ImGui::TextUnformatted("The history is kept: the restore becomes changes to commit, and the");
  ImGui::TextUnformatted("project is reopened from the restored files.");
  // A restore rewrites the files, so anything not in a version yet would be lost
  const bool unsaved = app.modified or app.project_modified or documents_modified(app);
  const bool uncommitted = s.change_count > 0;
  if (unsaved)
  {
    ImGui::TextColored(kBad, "The editor has unsaved changes: save and commit them first.");
  }
  else if (uncommitted)
  {
    ImGui::TextColored(kBad, "The project has changes that are not in a version: commit them first.");
  }
  ImGui::BeginDisabled(unsaved or uncommitted);
  if (ImGui::Button("Restore"))
  {
    ImGui::CloseCurrentPopup();
    restore_version(app);
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  if (ImGui::Button("Cancel") or ImGui::IsKeyPressed(ImGuiKey_Escape) or w.restore.empty())
  {
    ImGui::CloseCurrentPopup();
    w.restore.clear();
  }
  ImGui::EndPopup();
}

}  // namespace

void refresh_version(App& app)
{
  VersionWindow& w = app.version;
  w.stale = false;
  w.root = app.project->root;
  w.selected = kNone;
  memory::clear(app.memory.vcs);
  w.status = vcs::read_snapshot(app.project->root.view(), app.memory.frame, app.memory.vcs, w.snapshot);
  if (!w.status.ok)
  {
    LVL_LOG_WARN() << "Version control: " << w.status.message;
  }
}

void commit_version(App& app) { start_git(app, GitOperation::kCommit); }

void push_version(App& app) { start_git(app, GitOperation::kPush); }

void init_version(App& app) { start_git(app, GitOperation::kInit); }

void add_version_remote(App& app) { start_git(app, GitOperation::kAddRemote); }

void restore_version(App& app)
{
  VersionWindow& w = app.version;
  if (app.modified or app.project_modified or documents_modified(app))
  {
    report(app, Status::error("save and commit the editor's changes before restoring a version"));
    w.restore.clear();
    return;
  }
  start_git(app, GitOperation::kRestore);
  w.restore.clear();
}

void version_window(App& app)
{
  VersionWindow& w = app.version;
  if (!w.open)
  {
    return;
  }
  // Floating by default, so it opens where it can be seen rather than under another floating panel
  const ImGuiViewport* viewport = ImGui::GetMainViewport();
  ImGui::SetNextWindowPos(
    ImVec2{viewport->WorkPos.x + viewport->WorkSize.x * 0.5F, viewport->WorkPos.y + viewport->WorkSize.y * 0.5F},
    ImGuiCond_FirstUseEver,
    ImVec2{0.5F, 0.5F});
  ImGui::SetNextWindowSize(ImVec2{560.0F, 600.0F}, ImGuiCond_FirstUseEver);
  if (!ImGui::Begin("Version control", &w.open))
  {
    ImGui::End();
    return;
  }
  // skip_while_busy ends the window itself, so this branch must NOT call End()
  if (skip_while_busy(app))
  {
    return;
  }
  info_button("version", kInfo);
  ImGui::SameLine();
  if (!vcs::available())
  {
    ImGui::TextColored(kDim, "Version control needs git, which the browser does not have.");
    ImGui::End();
    return;
  }
  if (app.project_path.empty() or app.project->root.empty())
  {
    ImGui::TextColored(kDim, "Version control keeps a project folder's history.");
    if (ImGui::Button("Make a project folder..."))
    {
      open_file_dialog(app, FileAction::kNewProject);
    }
    ImGui::End();
    return;
  }
  if (w.stale or w.root != app.project->root)
  {
    refresh_version(app);
  }
  if (ImGui::SmallButton("Refresh"))
  {
    refresh_version(app);
  }
  if (!w.status.ok)
  {
    ImGui::TextColored(kBad, "%s", w.status.message.c_str());
  }
  const vcs::Snapshot& s = w.snapshot;
  if (!s.git)
  {
    ImGui::TextColored(kBad, "git was not found: install it, or put it on the PATH, to keep a history.");
  }
  else if (!s.repository)
  {
    ImGui::TextColored(kDim, "This project folder has no history yet.");
    ImGui::Checkbox("Leave artifacts/ out of it", &w.ignore_artifacts);
    ImGui::SetItemTooltip("The PNG exports are made from the levels, so versioning them only makes every diff larger");
    if (ImGui::Button("Start version control"))
    {
      start_git(app, GitOperation::kInit);
    }
  }
  else if (w.status.ok)
  {
    branch_section(app);
    changes_section(app);
    history_section(app);
  }
  restore_prompt(app);
  ImGui::End();
}

}  // namespace lvl::editor
