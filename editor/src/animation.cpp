/**
 * @copyright 2026-present Brian Cairl
 *
 * @file animation.cpp
 *
 * The Object animations window: which sprite sequence an object plays for each thing it does.
 *
 * This is the half of a gft sprite that nothing could edit before. A character has 15 actions and
 * faces 8 ways, so an animation file is 120 cells of sequence names typed by hand -- and a typo
 * there is not an error but a sprite that silently never plays, which is the worst kind. So the
 * cells are a grid of combos over the sequences the project's sheets actually define: a name that
 * resolves to nothing is drawn red and kept rather than quietly dropped, exactly as a portal
 * pointing at a level that has gone is.
 *
 * What makes 120 cells bearable is that the answer is almost always already written down. Every
 * animation file in gft names its sequences "<stem>_<direction suffix>" -- red_walk_down,
 * red_walk_down_right -- so one stem fills a whole row, binding only the cells whose sequence is
 * really there and saying how many it found.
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

using namespace level;

constexpr ImVec4 kBad{1.0F, 0.45F, 0.4F, 1.0F};
constexpr ImVec4 kDim{0.55F, 0.55F, 0.58F, 1.0F};

/// The rows of the open set: the actions of an object, or the activity states of a static object
std::size_t row_count(const AnimationSet& set)
{
  return (set.kind == AnimationKind::kStatic) ? kActivityNames.size() : kActionNames.size();
}

std::string_view row_name(const AnimationSet& set, std::size_t row)
{
  return (set.kind == AnimationKind::kStatic) ? kActivityNames[row] : kActionNames[row];
}

/// The columns: the eight directions, or the single unnamed one a static object's states have
std::size_t column_count(const AnimationSet& set)
{
  return (set.kind == AnimationKind::kStatic) ? 1 : kDirectionNames.size();
}

std::string_view column_name(const AnimationSet& set, std::size_t column)
{
  return (set.kind == AnimationKind::kStatic) ? std::string_view{} : kDirectionNames[column];
}

/// Which frame of a bound sequence the preview is on
std::size_t preview_frame(const AnimationWindow& w, const AnimationEntry& entry, std::size_t total)
{
  if (total == 0)
  {
    return 0;
  }
  const std::size_t step =
    static_cast<std::size_t>(w.elapsed * std::max(w.fps, 0.1F)) / std::max<std::size_t>(entry.frame_multiplier, 1);
  const std::size_t at = step % total;
  return entry.reversed ? (total - 1 - at) : at;
}


/// How what is bound to a cell plays, as a start for binding it anew: the season's own, or as all year
AnimationEntry
entry_to_edit(const AnimationSet& set, std::string_view action, std::string_view direction, std::string_view season)
{
  std::size_t at = find_binding(set, action, direction, season);
  at = (at == kNoBinding) ? find_binding(set, action, direction) : at;
  return (at == kNoBinding) ? AnimationEntry{} : set.bindings[at].entry;
}

/// The selected cell's own fields, beside the grid rather than as more columns of it
void entry_fields(App& app, AnimationSet& set, AnimationEntry& entry)
{
  bool changed = sequence_combo(app, "Sequence", entry.frames);
  changed = ImGui::Checkbox("Reversed", &entry.reversed) or changed;
  ImGui::SetItemTooltip("Play the sequence's frames back to front.");
  ImGui::SetNextItemWidth(140.0F);
  changed = ImGui::DragFloat("Frame scaling", &entry.frame_scaling, 0.01F, 0.05F, 8.0F) or changed;
  int multiplier = static_cast<int>(entry.frame_multiplier);
  ImGui::SetNextItemWidth(140.0F);
  if (ImGui::DragInt("Frame multiplier", &multiplier, 0.2F, 1, 64))
  {
    entry.frame_multiplier = static_cast<std::uint32_t>(std::max(multiplier, 1));
    changed = true;
  }
  ImGui::SetItemTooltip("How many of the game's animation ticks each frame is held for.");
  float tint[4] = {
    static_cast<float>((entry.frame_tint >> 24) & 0xFFU) / 255.0F,
    static_cast<float>((entry.frame_tint >> 16) & 0xFFU) / 255.0F,
    static_cast<float>((entry.frame_tint >> 8) & 0xFFU) / 255.0F,
    static_cast<float>(entry.frame_tint & 0xFFU) / 255.0F};
  if (ImGui::ColorEdit4("Tint", tint, ImGuiColorEditFlags_AlphaBar))
  {
    const auto channel = [](float v) { return static_cast<std::uint32_t>(std::clamp(v, 0.0F, 1.0F) * 255.0F + 0.5F); };
    entry.frame_tint = (channel(tint[0]) << 24) | (channel(tint[1]) << 16) | (channel(tint[2]) << 8) | channel(tint[3]);
    changed = true;
  }
  if (changed)
  {
    app.project_modified = true;
  }
  (void)set;
}

/// Draws the first (or current) frame of whatever <code>entry</code> plays
void entry_preview(App& app, const AnimationWindow& w, const AnimationEntry& entry, float height)
{
  const project::SequenceRef ref = project::find_sequence(*app.project, entry.frames.view());
  if (!ref.found())
  {
    ImGui::TextColored(kDim, "nothing to preview");
    return;
  }
  SpriteAtlas* atlas = sprite_atlas(app, ref.sheet);
  if (atlas == nullptr or !atlas->status.ok)
  {
    ImGui::TextColored(kBad, "%s", (atlas == nullptr) ? "no atlas" : atlas->status.message.c_str());
    return;
  }
  const SpriteSheet& sheet = app.project->sprites[ref.sheet];
  const SpriteSequence& sequence = sheet.sequences[ref.sequence];
  const std::size_t total = frame_count(sheet, sequence);
  SpriteFrame frame;
  if (!sequence_frame(sheet, sequence, preview_frame(w, entry, total), frame))
  {
    ImGui::TextColored(kDim, "nothing to preview");
    return;
  }
  sprite_frame_image(*atlas, sheet, sequence, frame, height, entry.frame_tint);
  ImGui::SameLine();
  ImGui::TextDisabled("%zu frame(s)", total);
}

}  // namespace

/// The combo over every sequence the project defines, plus "(none)" and whatever is already named
bool sequence_combo(App& app, const char* label, Name& frames, const char* none)
{
  const project::Project& pr = *app.project;
  bool changed = false;
  const bool dangling = !frames.empty() and !project::find_sequence(pr, frames.view()).found();
  if (dangling)
  {
    ImGui::PushStyleColor(ImGuiCol_Text, kBad);
  }
  if (ImGui::BeginCombo(label, frames.empty() ? none : frames.c_str()))
  {
    if (ImGui::Selectable(none, frames.empty()))
    {
      frames.clear();
      changed = true;
    }
    for (const SpriteSheet& sheet : pr.sprites)
    {
      if (sheet.sequences.empty())
      {
        continue;
      }
      ImGui::SeparatorText(sheet.name.c_str());
      for (const SpriteSequence& sequence : sheet.sequences)
      {
        if (ImGui::Selectable(sequence.name.c_str(), frames == sequence.name))
        {
          frames = sequence.name;
          changed = true;
        }
      }
    }
    if (dangling)
    {
      // Kept and listed, never silently dropped: it says what the object used to play, which is
      // what makes it a thing to fix rather than a thing to wonder about
      ImGui::SeparatorText("not in this project");
      ImGui::BeginDisabled(true);
      ImGui::Selectable(frames.c_str(), true);
      ImGui::EndDisabled();
    }
    ImGui::EndCombo();
  }
  if (dangling)
  {
    ImGui::PopStyleColor();
    ImGui::SetItemTooltip("No sprite sheet of this project defines '%s'.", frames.c_str());
  }
  return changed;
}

void edit_animation_set(App& app, std::size_t set)
{
  app.animation.open = true;
  app.animation.set = set;
  app.animation.action = 0;
  app.animation.direction = 0;
  ImGui::SetWindowFocus("Object animations");
}

void animation_season_combo(App& app)
{
  const project::Project& pr = *app.project;
  Name& season = app.animation.season;
  if (!season.empty() and project::find_season(pr, season.view()) >= pr.seasons.size())
  {
    season.clear();
  }
  if (ImGui::BeginCombo("Season", season.empty() ? "(all year)" : season.c_str()))
  {
    if (ImGui::Selectable("(all year)", season.empty()))
    {
      season.clear();
    }
    ImGui::PushID("seasons");
    for (std::size_t i = 0; i < pr.seasons.size(); ++i)
    {
      ImGui::PushID(static_cast<int>(i));
      if (ImGui::Selectable(pr.seasons[i].name.c_str(), season == pr.seasons[i].name))
      {
        season = pr.seasons[i].name;
      }
      ImGui::PopID();
    }
    ImGui::PopID();
    ImGui::EndCombo();
  }
  ImGui::SetItemTooltip("Which season to say what is played in. A season only has to say what is different about\n"
                        "it: anything else is as it is all year. The map shows the season chosen in the menu bar.");
}

void fill_static_animations(App& app, AnimationSet& set, const Name& sequence, std::string_view season)
{
  for (const std::string_view state : kActivityNames)
  {
    AnimationEntry entry = entry_to_edit(set, state, {}, season);
    entry.frames = sequence;
    set_binding(set, state, {}, entry, season);
  }
  app.project_modified = true;
}

void fill_animation_row(App& app, AnimationSet& set, std::size_t row, bool whole_grid)
{
  AnimationWindow& w = app.animation;
  w.filled = 0;
  w.fill_missing = 0;
  if (w.fill_stem.empty() or set.kind == AnimationKind::kStatic)
  {
    return;
  }
  const std::size_t first = whole_grid ? 0 : row;
  const std::size_t last = whole_grid ? kActionNames.size() : row + 1;
  for (std::size_t a = first; a < last and a < kActionNames.size(); ++a)
  {
    for (std::size_t d = 0; d < kDirectionNames.size(); ++d)
    {
      const Name name{format<64>(
        "%s_%.*s", w.fill_stem.c_str(), static_cast<int>(kDirectionSuffixes[d].size()), kDirectionSuffixes[d].data())};
      if (!project::find_sequence(*app.project, name.view()).found())
      {
        ++w.fill_missing;
        continue;
      }
      AnimationEntry entry = entry_to_edit(set, kActionNames[a], kDirectionNames[d], w.season.view());
      entry.frames = name;
      if (set_binding(set, kActionNames[a], kDirectionNames[d], entry, w.season.view()))
      {
        ++w.filled;
      }
    }
  }
  if (w.filled > 0)
  {
    app.project_modified = true;
  }
}

namespace
{

/// The bindings the grid has no place for: an action, a direction or a season that is not known here
void unknown_bindings(App& app, AnimationSet& set)
{
  const project::Project& pr = *app.project;
  const auto has_a_cell = [&](const AnimationBinding& binding) {
    return known_binding(set, binding) and
      (binding.season.empty() or project::find_season(pr, binding.season.view()) < pr.seasons.size());
  };
  std::size_t unknown = 0;
  for (const AnimationBinding& binding : set.bindings)
  {
    unknown += has_a_cell(binding) ? 0 : 1;
  }
  if (unknown == 0)
  {
    return;
  }
  if (!ImGui::CollapsingHeader(format<64>("Other (%zu)###other", unknown)))
  {
    return;
  }
  ImGui::PushID("other");
  info_button(
    "about",
    "Actions and directions this build of lvl has no row for -- a gft that gained one, or a file written by hand -- "
    "and seasons the project does not have. They are kept exactly as the file had them.");
  for (std::size_t i = 0; i < set.bindings.size(); ++i)
  {
    if (has_a_cell(set.bindings[i]))
    {
      continue;
    }
    ImGui::PushID(static_cast<int>(i));
    if (delete_button("Delete this binding"))
    {
      PendingDelete d{.kind = DeleteKind::kAnimationBinding, .index = i, .owner = app.animation.set};
      d.what.assign(
        format<128>("binding '%s' / '%s'", set.bindings[i].action.c_str(), set.bindings[i].direction.c_str()));
      request_delete(app, d);
    }
    ImGui::SameLine();
    ImGui::Text("%s", set.bindings[i].action.c_str());
    ImGui::SameLine();
    ImGui::TextDisabled("%s", set.bindings[i].direction.c_str());
    ImGui::SameLine();
    if (!set.bindings[i].season.empty())
    {
      ImGui::TextDisabled("in %s", set.bindings[i].season.c_str());
      ImGui::SameLine();
    }
    ImGui::SetNextItemWidth(220.0F);
    if (sequence_combo(app, "##frames", set.bindings[i].entry.frames))
    {
      app.project_modified = true;
    }
    ImGui::PopID();
  }
  ImGui::PopID();
}

}  // namespace

void animation_window(App& app)
{
  if (!app.animation.open)
  {
    return;
  }
  if (!ImGui::Begin("Object animations", &app.animation.open))
  {
    ImGui::End();
    return;
  }
  // skip_while_busy ends the window itself, so this must not end it again
  if (skip_while_busy(app))
  {
    return;
  }
  project::Project& pr = *app.project;
  AnimationWindow& w = app.animation;

  const char* current =
    pr.animations.empty() ? "(none)" : pr.animations[std::min(w.set, pr.animations.size() - 1)].name.c_str();
  ImGui::SetNextItemWidth(200.0F);
  if (ImGui::BeginCombo("Set", current))
  {
    for (std::size_t i = 0; i < pr.animations.size(); ++i)
    {
      if (ImGui::Selectable(pr.animations[i].name.c_str(), i == w.set))
      {
        w.set = i;
      }
    }
    ImGui::EndCombo();
  }
  ImGui::SameLine();
  if (ImGui::Button("New set..."))
  {
    ImGui::OpenPopup("New animation set");
  }
  ImGui::SameLine();
  if (ImGui::Button("Import..."))
  {
    open_file_dialog(app, FileAction::kLoadAnimation);
  }
  ImGui::SetItemTooltip("Read a gft animation file into the project.");
  ImGui::SameLine();
  ImGui::BeginDisabled(pr.animations.empty());
  if (ImGui::Button("Export..."))
  {
    open_file_dialog(app, FileAction::kSaveAnimation);
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  info_button(
    "object_animations",
    "Which sprite sequence a gft object plays for each thing it does, facing each way. Each cell is a choice of "
    "the sequences the project's sprite sheets define; one naming a sequence that is not there is drawn red and "
    "kept, with the reason as its tooltip.\n\n"
    "A stem fills a row: \"red_walk\" binds red_walk_up, red_walk_down and the rest, wherever the sequence "
    "really exists.\n\n"
    "A cell with nothing bound plays nothing; gft falls back to whatever it was already drawing.\n\n"
    "Season says which season the grid is of. What a season has nothing of its own for is drawn dim and plays as "
    "it does all year, so only what changes has to be bound.");

  if (ImGui::BeginPopupModal("New animation set", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
  {
    ImGui::TextDisabled("Named after the file it will be written to.");
    input_text("Name", w.fill_stem);
    ImGui::Combo("Kind", &w.new_kind, "object (action x direction)\0static (activity states)\0");
    const bool taken = project::find_animation_set(pr, w.fill_stem.view()) != project::kNoAnimationSet;
    if (taken)
    {
      ImGui::TextColored(kBad, "The project already has a set of that name.");
    }
    ImGui::BeginDisabled(w.fill_stem.empty() or taken);
    if (ImGui::Button("Add"))
    {
      const std::size_t added = project::add_animation_set(pr, w.fill_stem.view());
      if (added == project::kNoAnimationSet)
      {
        report(app, Status::error("the project already holds %zu animation sets", project::kMaxAnimationSets));
      }
      else
      {
        pr.animations[added].kind = (w.new_kind == 1) ? AnimationKind::kStatic : AnimationKind::kObject;
        edit_animation_set(app, added);
        app.project_modified = true;
      }
      w.fill_stem.clear();
      ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Cancel") or ImGui::IsKeyPressed(ImGuiKey_Escape))
    {
      ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
  }

  if (pr.animations.empty())
  {
    ImGui::TextDisabled("The project has no animation sets yet.");
    ImGui::End();
    return;
  }
  w.set = std::min(w.set, pr.animations.size() - 1);
  AnimationSet& set = pr.animations[w.set];

  int kind = (set.kind == AnimationKind::kStatic) ? 1 : 0;
  ImGui::SetNextItemWidth(200.0F);
  if (ImGui::Combo("Kind", &kind, "object (action x direction)\0static (activity states)\0"))
  {
    set.kind = (kind == 1) ? AnimationKind::kStatic : AnimationKind::kObject;
    w.action = 0;
    w.direction = 0;
    app.project_modified = true;
  }
  ImGui::SetItemTooltip("An object faces a way and has actions; a static object -- a door, a\n"
                        "waterfall -- has activity states and no facing. gft reads the two from\n"
                        "different tables, so the file is written in whichever shape this says.");

  if (ImGui::Checkbox("Preview animation", &set.has_preview))
  {
    app.project_modified = true;
  }
  ImGui::SetItemTooltip("What is drawn where the object is previewed rather than played.");
  if (set.has_preview)
  {
    ImGui::SameLine();
    ImGui::SetNextItemWidth(220.0F);
    if (sequence_combo(app, "##preview", set.preview.frames))
    {
      app.project_modified = true;
    }
  }

  ImGui::SetNextItemWidth(200.0F);
  animation_season_combo(app);

  // ----------------------------------------------------------------------------------------------
  // Filling from a naming pattern
  // ----------------------------------------------------------------------------------------------
  if (set.kind == AnimationKind::kObject)
  {
    ImGui::SetNextItemWidth(160.0F);
    input_text("Stem", w.fill_stem);
    ImGui::SetItemTooltip("A sequence name without its direction: \"red_walk\" binds red_walk_up,\n"
                          "red_walk_down, red_walk_down_right and the rest of the row.");
    ImGui::SameLine();
    ImGui::BeginDisabled(w.fill_stem.empty());
    if (ImGui::Button("Fill this row"))
    {
      fill_animation_row(app, set, w.action, false);
    }
    ImGui::SameLine();
    if (ImGui::Button("Fill every row"))
    {
      fill_animation_row(app, set, 0, true);
    }
    ImGui::EndDisabled();
    if (w.filled > 0 or w.fill_missing > 0)
    {
      ImGui::SameLine();
      ImGui::TextDisabled("bound %zu, %zu named nothing", w.filled, w.fill_missing);
    }
  }

  else
  {
    // Most of what stands about never changes, so one sequence is usually all there is to say
    Name every;
    ImGui::SetNextItemWidth(220.0F);
    if (sequence_combo(app, "In every state", every) and !every.empty())
    {
      fill_static_animations(app, set, every, w.season.view());
    }
    ImGui::SetItemTooltip("Plays one sequence in all five states, as scenery does");
  }

  // ----------------------------------------------------------------------------------------------
  // The grid
  // ----------------------------------------------------------------------------------------------
  const std::size_t rows = row_count(set);
  const std::size_t columns = column_count(set);
  const float grid_height = std::max(140.0F, ImGui::GetContentRegionAvail().y * 0.55F);
  if (ImGui::BeginTable(
        "##grid",
        static_cast<int>(columns) + 1,
        ImGuiTableFlags_Borders | ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit,
        ImVec2{0, grid_height}))
  {
    ImGui::TableSetupScrollFreeze(1, 1);
    ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 150.0F);
    for (std::size_t c = 0; c < columns; ++c)
    {
      const std::string_view name = column_name(set, c);
      ImGui::TableSetupColumn(name.empty() ? "Animation" : name.data(), ImGuiTableColumnFlags_WidthFixed, 150.0F);
    }
    ImGui::TableHeadersRow();
    for (std::size_t r = 0; r < rows; ++r)
    {
      ImGui::TableNextRow();
      ImGui::TableNextColumn();
      ImGui::PushID(static_cast<int>(r));
      const std::string_view action = row_name(set, r);
      if (ImGui::Selectable(action.data(), r == w.action, ImGuiSelectableFlags_SpanAllColumns))
      {
        w.action = r;
      }
      for (std::size_t c = 0; c < columns; ++c)
      {
        ImGui::TableNextColumn();
        ImGui::PushID(static_cast<int>(c));
        const std::string_view direction = column_name(set, c);
        const std::size_t at = binding_in_season(set, action, direction, w.season.view());
        const bool inherited = (at != kNoBinding) and set.bindings[at].season != w.season;
        const bool chosen = (r == w.action and c == w.direction);
        const Name& frames = (at == kNoBinding) ? Name{} : set.bindings[at].entry.frames;
        const bool dangling =
          (at != kNoBinding) and !frames.empty() and !project::find_sequence(pr, frames.view()).found();
        if (dangling)
        {
          ImGui::PushStyleColor(ImGuiCol_Text, kBad);
        }
        else if (at == kNoBinding or inherited)
        {
          ImGui::PushStyleColor(ImGuiCol_Text, kDim);
        }
        if (ImGui::Selectable(
              (at == kNoBinding) ? "--##cell" : format<96>("%s##cell", frames.c_str()),
              chosen,
              ImGuiSelectableFlags_AllowDoubleClick))
        {
          w.action = r;
          w.direction = c;
          w.elapsed = 0.0F;
        }
        if (at == kNoBinding or dangling or inherited)
        {
          ImGui::PopStyleColor();
        }
        if (dangling)
        {
          ImGui::SetItemTooltip("No sprite sheet of this project defines '%s'.", frames.c_str());
        }
        else if (inherited)
        {
          ImGui::SetItemTooltip("As all year: %s has nothing of its own here.", w.season.c_str());
        }
        ImGui::PopID();
      }
      ImGui::PopID();
    }
    ImGui::EndTable();
  }

  // ----------------------------------------------------------------------------------------------
  // The selected cell
  // ----------------------------------------------------------------------------------------------
  w.action = std::min(w.action, rows - 1);
  w.direction = std::min(w.direction, columns - 1);
  const std::string_view action = row_name(set, w.action);
  const std::string_view direction = column_name(set, w.direction);
  ImGui::SeparatorText(
    direction.empty() ? format<96>("%.*s", static_cast<int>(action.size()), action.data())
                      : format<96>(
                          "%.*s facing %.*s",
                          static_cast<int>(action.size()),
                          action.data(),
                          static_cast<int>(direction.size()),
                          direction.data()));

  if (ImGui::Button("Boxes and baselines..."))
  {
    open_boxes(app, set.name.view());
    for (const AnimationBinding& binding : set.bindings)
    {
      if (binding.action == action and project::find_sequence(pr, binding.entry.frames.view()).found())
      {
        tick_sequence(app, binding.entry.frames.view(), true);
      }
    }
  }
  ImGui::SetItemTooltip("Give every frame this object plays for this action, facing every way, one\n"
                        "collision box and one baseline at once. Its other actions can be ticked too.");

  std::size_t at = find_binding(set, action, direction, w.season.view());
  if (at == kNoBinding)
  {
    const AnimationEntry start = entry_to_edit(set, action, direction, w.season.view());
    if (ImGui::Button(w.season.empty() ? "Bind this one" : format<96>("Bind this one in %s", w.season.c_str())))
    {
      if (set_binding(set, action, direction, start, w.season.view()))
      {
        app.project_modified = true;
        at = find_binding(set, action, direction, w.season.view());
      }
      else
      {
        report(app, Status::error("the set already holds %zu bindings", kMaxAnimationBindings));
      }
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%s", start.frames.empty() ? "Nothing plays here." : "Plays as it does all year.");
  }
  else
  {
    if (delete_button("Unbind this cell"))
    {
      PendingDelete d{.kind = DeleteKind::kAnimationBinding, .index = at, .owner = w.set};
      d.what.assign(format<128>(
        "the animation bound to %.*s%s%s",
        static_cast<int>(action.size()),
        action.data(),
        w.season.empty() ? "" : " in ",
        w.season.c_str()));
      request_delete(app, d);
    }
    ImGui::SameLine();
    ImGui::Checkbox("Play", &w.playing);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(120.0F);
    ImGui::SliderFloat("fps", &w.fps, 1.0F, 60.0F, "%.0f");
    if (w.playing)
    {
      w.elapsed += ImGui::GetIO().DeltaTime;
    }
    entry_preview(app, w, set.bindings[at].entry, 80.0F);
    entry_fields(app, set, set.bindings[at].entry);
  }

  unknown_bindings(app, set);
  ImGui::End();
}

}  // namespace lvl::editor
