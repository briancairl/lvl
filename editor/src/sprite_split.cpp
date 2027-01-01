/**
 * @copyright 2026-present Brian Cairl
 *
 * @file sprite_split.cpp
 *
 * The split tool on sprites (see split.cpp for what it is for): painting the flat ground in the animations of a
 * sheet, and having it cut out into new rows at the bottom of the sheet's atlas.
 *
 * Unlike a tile, a pixel of a sprite may be in many frames: a still is often the first frame of something, and
 * facing left is often facing right, flipped. So what is painted is the atlas, whichever animation it is painted
 * in, and every one that is drawn from there has its ground cut out with it (level/sprite_ground.hpp).
 */

// C++ Standard Library
#include <algorithm>

// Dear ImGui
#include <imgui.h>

// LVL
#include "internal.hpp"
#include "lvl/level/sprite_ground.hpp"
#include "lvl/project/paths.hpp"
#include "sprite_paint.hpp"

namespace lvl::editor
{
namespace
{

using namespace level;

constexpr ImVec4 kBad{1.0F, 0.45F, 0.4F, 1.0F};

/// Works out what a split would come to, unless nothing has changed since it last was
void plan(App& app, const PaintedSheet& work)
{
  SpriteSplit& w = app.sprite_split;
  if (w.planned and w.planned_strokes == w.strokes and w.planned_groups == work.sheet->groups.size())
  {
    return;
  }
  // It goes over all of the sheet's frames, so not in the middle of a stroke
  if (w.planned and (ImGui::IsMouseDown(ImGuiMouseButton_Left) or ImGui::IsMouseDown(ImGuiMouseButton_Right)))
  {
    return;
  }
  const memory::Scope scope{app.memory.frame};
  SpriteGroundPlan plan{app.memory.frame};
  w.status = plan_sprite_ground(*work.sheet, work.atlas->image, w.amounts, app.memory.frame, plan);
  w.groups = plan.groups;
  w.sequences = plan.sequences;
  w.atlas_height = plan.height;
  w.planned = true;
  w.planned_strokes = w.strokes;
  w.planned_groups = work.sheet->groups.size();
}

}  // namespace

void take_sprite_split(App& app, std::string_view sheet, std::string_view sequence)
{
  app.sprite_split.planned = false;
  take_sprite_paint(app, app.sprite_split, app.memory.sprite_split, sheet, sequence, 0);
}

void open_sprite_split(App& app)
{
  SpriteSplit& w = app.sprite_split;
  const project::Project& pr = *app.project;
  app.split.open = true;
  w.chosen = true;
  ImGui::SetWindowFocus("Split ground");
  if (app.sprite.sheet >= pr.sprites.size())
  {
    return;
  }
  const SpriteSheet& sheet = pr.sprites[app.sprite.sheet];
  const Name sequence =
    (app.sprite.sequence < sheet.sequences.size()) ? sheet.sequences[app.sprite.sequence].name : Name{};
  if (sheet.name == w.sheet and w.amounts != nullptr)
  {
    w.sequence = sequence;
  }
  else if (!w.modified)
  {
    take_sprite_split(app, sheet.name.view(), sequence.view());
  }
}

void clear_sprite_split(App& app)
{
  SpriteSplit& w = app.sprite_split;
  if (w.amounts != nullptr)
  {
    std::fill_n(w.amounts, static_cast<std::size_t>(w.width) * static_cast<std::size_t>(w.height), std::uint8_t{0});
  }
  w.modified = false;
  w.planned = false;
}

void split_sprites(App& app)
{
  SpriteSplit& w = app.sprite_split;
  PaintedSheet work;
  if (!is_same_sheet(app, w) or !find_painted(app, w, work))
  {
    report(app, Status::error("there is no sprite sheet to split"));
    return;
  }
  const SpriteSheet& sheet = *work.sheet;
  if (app.sprite_mask.modified and app.sprite_mask.sheet == w.sheet)
  {
    report(
      app,
      Status::error(
        "the snow mask of '%s' has not been written yet: write it, or go back, before splitting", sheet.name.c_str()));
    return;
  }
  if (!work.atlas->mask.ok)
  {
    report(app, work.atlas->mask);
    return;
  }
  // The art the project was given is kept, and so is an atlas that something else is drawn from
  Path atlas;
  Path snow;
  Path snow_source;
  const std::string_view root = app.project->root.view();
  Path atlas_source;
  Path atlas_file;
  derived_atlas(app, sheet.atlas, "-split", sheet.atlas.view().ends_with("-split.png"), &sheet, atlas);
  Status s = project::resolve(root, atlas.view(), atlas_file);
  s = s.ok ? project::resolve(root, sheet.atlas.view(), atlas_source) : s;
  Path snow_file;
  if (s.ok and !sheet.accumulation_mask.empty())
  {
    // The mask has to be as big as the atlas, or the game refuses the sheet
    s = project::resolve(root, sheet.accumulation_mask.view(), snow_source);
    s = s.ok ? sprite_snow_file(app, sheet, snow) : s;
    s = s.ok ? project::resolve(root, snow.view(), snow_file) : s;
    s = (s.ok and !root.empty()) ? project::ensure_tree(root) : s;
  }
  if (!s.ok)
  {
    report(app, s);
    return;
  }
  if (auto* job = prepare_job<SplitSpritesJob>(app); job != nullptr)
  {
    job->sheet = &sheet;
    job->source = atlas_source;
    job->mask = w.amounts;
    job->width = w.width;
    job->height = w.height;
    job->path = atlas_file;
    job->snow_source = snow_source;
    job->snow_path = snow_file;
    start_job(app);
  }
}

void finish_sprite_split(App& app, const SplitSpritesJob& job)
{
  if (!job.result.ok)
  {
    report(app, job.result);
    return;
  }
  project::Project& pr = *app.project;
  SpriteSplit& w = app.sprite_split;
  const std::size_t index = project::find_sprite_sheet(pr, w.sheet.view());
  if (index == project::kNoSpriteSheet)
  {
    report(app, Status::error("the sprite sheet was removed while it was being split"));
    return;
  }
  const auto store = [&pr](const Path& file, Path& out) {
    if (!project::relativize(pr.root.view(), file.view(), out).ok)
    {
      out = file;
    }
  };
  SpriteSheet& sheet = pr.sprites[index];
  apply_sprite_ground(sheet, *job.plan);
  store(job.path, sheet.atlas);
  if (!job.snow_path.empty())
  {
    store(job.snow_path, sheet.accumulation_mask);
  }
  app.project_modified = true;
  // Both windows that paint on it hold a byte for every pixel of the atlas there was. Each takes it again when it is
  // next drawn, as they do while there is a sheet named and nothing held
  const auto take_again = [&sheet](SpritePaint& paint, memory::Arena& arena) {
    if (paint.sheet == sheet.name)
    {
      // The animation stays chosen
      drop_sprite_paint(paint, arena);
      paint.sheet = sheet.name;
    }
  };
  take_again(w, app.memory.sprite_split);
  take_again(app.sprite_mask, app.memory.sprite_mask);
  w.planned = false;
  release_sprite_atlases(app);
  LVL_LOG_INFO_FMT(
    "Split the ground out of %zu animation(s) of '%s' into %s",
    job.plan->sequences,
    sheet.name.c_str(),
    job.path.c_str());
}

void sprite_split_section(App& app)
{
  SpriteSplit& w = app.sprite_split;
  if (w.amounts != nullptr and !is_same_sheet(app, w))
  {
    if (w.modified)
    {
      LVL_LOG_WARN() << "What was painted for sprite sheet '" << w.sheet.view()
                     << "' was let go of, as the sheet is not the one it was";
    }
    drop_sprite_paint(w, app.memory.sprite_split);
  }
  choose_painted(
    app, w, "Split the sheet, or erase what is painted, before going on to another.", [&app](std::string_view sheet) {
      take_sprite_split(app, sheet, {});
    });
  ImGui::SameLine();
  info_button(
    "split_sprites",
    "Cut the flat ground out of a sprite -- the grass a tree stands on, the shadow under a rock -- so a game can draw "
    "it under the characters walking on it while the rest of the sprite still sorts among them.\n\n"
    "Choose a sheet and an animation, then paint over the ground: left-drag paints it, right-drag takes it away, and "
    "\"Pick similar colours\" takes the pixels of the colour clicked. Go on to other animations of the sheet before "
    "splitting, if they have ground too: what is painted stays.\n\n"
    "Splitting writes a new atlas with the ground moved into new rows at the bottom, so no frame there is moves, and "
    "has the sheet say where each animation's ground is. Every animation cut from the same pixels is split with the "
    "one painted. A snow mask is made to fit.");
  if (w.sheet.empty())
  {
    ImGui::TextDisabled(app.project->sprites.empty() ? "The project has no sprite sheets yet." : "No sheet chosen.");
    return;
  }
  if (w.amounts == nullptr)
  {
    // Its atlas could not be read, or could not yet
    take_sprite_split(app, w.sheet.view(), w.sequence.view());
  }
  PaintedSheet work;
  if (!find_painted(app, w, work))
  {
    const bool broken = work.atlas != nullptr and !work.atlas->status.ok;
    ImGui::TextColored(kBad, "%s", broken ? work.atlas->status.message.c_str() : "The atlas is not loaded.");
    return;
  }
  ImGui::BeginDisabled(!w.modified);
  if (ImGui::Button("Erase the mask"))
  {
    clear_sprite_split(app);
  }
  ImGui::EndDisabled();
  ImGui::SetItemTooltip("Unpaint every animation of the sheet.");
  mask_brush_controls(w, w.mode);

  ImGui::BeginChild("##frames", ImVec2{0, -ImGui::GetFrameHeightWithSpacing() * 2.2F}, ImGuiChildFlags_Borders);
  if (work.count == 0)
  {
    ImGui::TextDisabled("No animation chosen.");
  }
  paint_frames(app, w, work);
  ImGui::EndChild();

  plan(app, work);
  const int height = work.atlas->image.height;
  if (!w.status.ok)
  {
    ImGui::TextColored(kBad, "%s", w.status.message.c_str());
  }
  else if (w.groups == 0)
  {
    ImGui::TextUnformatted("No ground painted yet.");
  }
  else
  {
    ImGui::Text(
      "%zu animation(s) -> %d new pixel row(s) at the bottom (%dx%d -> %dx%d)",
      w.sequences,
      w.atlas_height - height,
      w.width,
      height,
      w.width,
      w.atlas_height);
    ImGui::SetItemTooltip("Counting those that are cut from the same pixels as the ones painted.\n"
                          "Ground that is cut out of them already is added to where it is.");
  }
  ImGui::BeginDisabled(w.groups == 0 or !w.status.ok);
  if (ImGui::Button("Split"))
  {
    split_sprites(app);
  }
  ImGui::EndDisabled();
  ImGui::SetItemTooltip("Write a new atlas with the painted pixels moved to the bottom of it, and have\n"
                        "the sheet say where they are. No frame there is moves.");
}

}  // namespace lvl::editor
