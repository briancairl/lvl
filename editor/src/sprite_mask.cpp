/**
 * @copyright 2026-present Brian Cairl
 *
 * @file sprite_mask.cpp
 *
 * The Sprite snow masks window: painting where on a sprite snow stays, as the Split ground window does for
 * tiles.
 *
 * The game lies snow on what stands still -- a tree, a house, a rock -- where its sheet's mask says that some
 * stays, and a mask is an image as big as the sheet's atlas (SpriteSheet::accumulation_mask). So what is
 * painted on here is the whole of that, an animation of the sheet at a time.
 *
 * What is painted takes the snow away, as it does of a tile. The one difference is where it starts: a tile
 * with no mask is under all of the snow, and a sprite with none is under none of it, since with nothing to
 * tell a roof from a wall there is no right way to lie snow on a house. So an animation is given snow first,
 * and then painted where there is not to be any.
 */

// C++ Standard Library
#include <algorithm>

// Dear ImGui
#include <imgui.h>

// LVL
#include "internal.hpp"
#include "lvl/core/file.hpp"
#include "lvl/level/accumulation.hpp"
#include "lvl/project/paths.hpp"
#include "sprite_paint.hpp"

namespace lvl::editor
{
namespace
{

using namespace level;

constexpr ImVec4 kBad{1.0F, 0.45F, 0.4F, 1.0F};

/// What the file of a mask painted here ends in, which is how one that may be written over is told
constexpr std::string_view kSuffix = "-snow.png";

/// The sheet held, which has to be there
const SpriteSheet& sheet_of(const App& app, const SpritePaint& w)
{
  return app.project->sprites[project::find_sprite_sheet(*app.project, w.sheet.view())];
}

/// Lets go of a sheet that is not the one it was: gone, drawn from another atlas, or another project's
void check_held(App& app)
{
  SpriteMask& w = app.sprite_mask;
  if (w.amounts == nullptr)
  {
    return;
  }
  const bool same = is_same_sheet(app, w);
  // Another mask only matters while there is nothing here that it would be taken over
  if (same and (w.modified or sheet_of(app, w).accumulation_mask == w.mask))
  {
    return;
  }
  if (w.modified)
  {
    LVL_LOG_WARN() << "What was painted for sprite sheet '" << w.sheet.view()
                   << "' was let go of, as the sheet is not the one it was";
  }
  const Name sheet = w.sheet;
  drop_sprite_paint(w, app.memory.sprite_mask);
  if (same)
  {
    take_sprite_mask(app, sheet.view(), w.sequence.view());
  }
}

/// Whether any snow stays on the animation
bool has_snow(const SpriteMask& w, const PaintedSheet& work)
{
  for (std::size_t f = 0; f < work.count; ++f)
  {
    const PixelRect& r = work.frames[f];
    for (int y = r.y; y < r.y + r.h; ++y)
    {
      for (int x = r.x; x < r.x + r.w; ++x)
      {
        if (w.amounts[static_cast<std::size_t>(y) * w.width + x] != 0 and counts_at(w, work, x, y))
        {
          return true;
        }
      }
    }
  }
  return false;
}

}  // namespace

Status sprite_snow_file(const App& app, const SpriteSheet& sheet, Path& out)
{
  const project::Project& pr = *app.project;
  const Path& now = sheet.accumulation_mask;
  const bool shared = std::any_of(pr.sprites.begin(), pr.sprites.end(), [&](const SpriteSheet& other) {
    return &other != &sheet and other.accumulation_mask == now;
  });
  if (!now.empty() and now.view().ends_with(kSuffix) and !project::is_absolute(now.view()) and !shared)
  {
    out = now;
    return Status::okay();
  }
  for (int n = 1; n < 1000; ++n)
  {
    const char* name = (n == 1) ? format<96>("%s", sheet.name.c_str()) : format<96>("%s-%d", sheet.name.c_str(), n);
    if (const Status s = project::project_file(project::Folder::kAtlases, name, kSuffix, out); !s.ok)
    {
      return s;
    }
    if (pr.root.empty())
    {
      // No project folder to put it in yet, so it goes beside the atlas
      const Path file{project::file_name(out.view())};
      if (const Status s = project::join(project::parent_path(sheet.atlas.view()), file.view(), out); !s.ok)
      {
        return s;
      }
    }
    Path resolved;
    if (const Status s = project::resolve(pr.root.view(), out.view(), resolved); !s.ok)
    {
      return s;
    }
    if (!file::exists(resolved.c_str()))
    {
      return Status::okay();
    }
  }
  return Status::error("there are too many masks for '%s' already", sheet.name.c_str());
}

void take_sprite_mask(App& app, std::string_view sheet, std::string_view sequence)
{
  SpriteMask& w = app.sprite_mask;
  w.mask.clear();
  if (!take_sprite_paint(app, w, app.memory.sprite_mask, sheet, sequence, 0))
  {
    return;
  }
  const project::Project& pr = *app.project;
  const std::size_t index = project::find_sprite_sheet(pr, w.sheet.view());
  const SpriteSheet& s = pr.sprites[index];
  const SpriteAtlas* const atlas = sprite_atlas(app, index);
  const std::size_t count = atlas->image.size();
  w.mask = s.accumulation_mask;
  if (s.accumulation_mask.empty() or !atlas->mask.ok)
  {
    return;
  }
  Path resolved;
  if (!project::resolve(pr.root.view(), s.accumulation_mask.view(), resolved).ok)
  {
    return;
  }
  memory::Scope scope{app.memory.jobs};
  image::Image mask;
  if (const Status loaded = image::load(resolved.c_str(), app.memory.jobs, mask); !loaded.ok)
  {
    report(app, loaded);
    return;
  }
  if (mask.width == w.width and mask.height == w.height)
  {
    std::transform(mask.pixels, mask.pixels + count, w.amounts, accumulation_at);
  }
}

void open_sprite_mask(App& app)
{
  SpriteMask& w = app.sprite_mask;
  const project::Project& pr = *app.project;
  w.open = true;
  ImGui::SetWindowFocus("Sprite snow masks");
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
    take_sprite_mask(app, sheet.name.view(), sequence.view());
  }
}

void set_sprite_snow(App& app, bool lies)
{
  SpriteMask& w = app.sprite_mask;
  PaintedSheet work;
  if (!find_painted(app, w, work))
  {
    return;
  }
  for (std::size_t f = 0; f < work.count; ++f)
  {
    const PixelRect& r = work.frames[f];
    for (int y = r.y; y < r.y + r.h; ++y)
    {
      std::fill_n(
        w.amounts + static_cast<std::size_t>(y) * w.width + r.x, r.w, lies ? std::uint8_t{255} : std::uint8_t{0});
    }
  }
  w.modified = true;
}

void paint_sprite_mask(App& app, int x, int y, bool add) { paint_sprite(app, app.sprite_mask, x, y, add); }

void write_sprite_mask(App& app)
{
  SpriteMask& w = app.sprite_mask;
  PaintedSheet work;
  if (!find_painted(app, w, work))
  {
    report(app, Status::error("there is no mask to write"));
    return;
  }
  const std::size_t count = work.atlas->image.size();
  if (std::all_of(w.amounts, w.amounts + count, [](std::uint8_t a) { return a == 0; }))
  {
    // A mask that keeps the snow off everything is what having none comes to. The file is left where it is
    app.project_modified = app.project_modified or !work.sheet->accumulation_mask.empty();
    work.sheet->accumulation_mask.clear();
    w.mask.clear();
    w.modified = false;
    release_sprite_atlases(app);
    return;
  }
  Path path;
  Path resolved;
  Status s = sprite_snow_file(app, *work.sheet, path);
  if (s.ok)
  {
    s = project::resolve(app.project->root.view(), path.view(), resolved);
  }
  if (s.ok and !app.project->root.empty())
  {
    s = project::ensure_tree(app.project->root.view());
  }
  if (!s.ok)
  {
    report(app, s);
    return;
  }
  if (auto* job = prepare_job<SpriteMaskJob>(app); job != nullptr)
  {
    job->amounts = w.amounts;
    job->width = w.width;
    job->height = w.height;
    job->path = resolved;
    start_job(app);
  }
}

void finish_sprite_mask(App& app, const SpriteMaskJob& job)
{
  if (!job.result.ok)
  {
    report(app, job.result);
    return;
  }
  project::Project& pr = *app.project;
  SpriteMask& w = app.sprite_mask;
  const std::size_t index = project::find_sprite_sheet(pr, w.sheet.view());
  if (index == project::kNoSpriteSheet)
  {
    report(app, Status::error("the sprite sheet was removed while its mask was being written"));
    return;
  }
  Path stored;
  if (!project::relativize(pr.root.view(), job.path.view(), stored).ok)
  {
    stored = job.path;
  }
  SpriteSheet& sheet = pr.sprites[index];
  if (!(sheet.accumulation_mask == stored))
  {
    sheet.accumulation_mask = stored;
    app.project_modified = true;
  }
  w.mask = stored;
  w.modified = false;
  // Whatever is drawn from the mask there was
  release_sprite_atlases(app);
  LVL_LOG_INFO_FMT("Wrote the snow mask of '%s' to %s", sheet.name.c_str(), job.path.c_str());
}

void sprite_mask_window(App& app)
{
  SpriteMask& w = app.sprite_mask;
  if (!w.open)
  {
    return;
  }
  ImGui::SetNextWindowSize(ImVec2{620, 560}, ImGuiCond_FirstUseEver);
  if (!ImGui::Begin("Sprite snow masks", &w.open))
  {
    ImGui::End();
    return;
  }
  // skip_while_busy ends the window itself, so this must not end it again
  if (skip_while_busy(app))
  {
    return;
  }
  check_held(app);
  choose_painted(
    app,
    w,
    "Write the mask, or go back to the one there was, before going on to another sheet.",
    [&app](std::string_view sheet) { take_sprite_mask(app, sheet, {}); });
  ImGui::SameLine();
  info_button(
    "sprite_mask",
    "Say where on a sprite snow stays: on the roof of a house and not on its walls. The game lies snow only on what "
    "stands still, and only where its sprite sheet has a mask, as deep as the weather has made it on the ground "
    "there.\n\n"
    "Choose an animation, tick \"Snow lies on it\", and paint where the snow is to be kept off. Where nothing is "
    "painted all of it stays, and at full strength none does. Left-drag paints, right-drag takes the paint away "
    "again, and \"Pick similar colours\" does either to the pixels of the colour clicked. None ever lies on a pixel "
    "that is more than half see-through, which a shadow is.\n\n"
    "The mask is an image as big as the atlas, for the whole of the sheet, and goes into the project beside it. See "
    "the result with View > Full snow.");
  if (w.sheet.empty())
  {
    ImGui::TextDisabled(app.project->sprites.empty() ? "The project has no sprite sheets yet." : "No sheet chosen.");
    ImGui::End();
    return;
  }
  if (w.amounts == nullptr)
  {
    // Its atlas could not be read, or could not yet
    take_sprite_mask(app, w.sheet.view(), w.sequence.view());
  }
  PaintedSheet work;
  if (!find_painted(app, w, work))
  {
    ImGui::TextColored(
      kBad,
      "%s",
      (work.atlas != nullptr and !work.atlas->status.ok) ? work.atlas->status.message.c_str()
                                                         : "The atlas is not loaded.");
    ImGui::End();
    return;
  }
  if (!work.atlas->mask.ok)
  {
    ImGui::TextColored(kBad, "%s", work.atlas->mask.message.c_str());
  }
  if (work.count == 0)
  {
    ImGui::TextDisabled("No animation chosen.");
  }
  else
  {
    bool lies = has_snow(w, work);
    if (ImGui::Checkbox("Snow lies on it", &lies))
    {
      set_sprite_snow(app, lies);
    }
    ImGui::SetItemTooltip("Whether there is ever snow on this animation. Unticking it takes all of it\n"
                          "away, and what is painted here with it.");
    ImGui::SameLine();
    if (ImGui::Button("Erase the mask"))
    {
      set_sprite_snow(app, true);
    }
    ImGui::SetItemTooltip("Unpaint every frame here, which gives all of the snow back.");
    mask_brush_controls(w, SplitMode::kAccumulation);
  }

  ImGui::BeginChild("##frames", ImVec2{0, -ImGui::GetFrameHeightWithSpacing() * 1.4F}, ImGuiChildFlags_Borders);
  paint_frames(app, w, work);
  ImGui::EndChild();

  ImGui::BeginDisabled(!w.modified);
  if (ImGui::Button("Write the mask"))
  {
    write_sprite_mask(app);
  }
  ImGui::SetItemTooltip("Write the mask of the whole sheet as an image beside its atlas, and have the\n"
                        "sheet use it.");
  ImGui::SameLine();
  if (ImGui::Button("Go back"))
  {
    take_sprite_mask(app, w.sheet.view(), w.sequence.view());
  }
  ImGui::SetItemTooltip("Let go of what was painted since the mask was last written.");
  ImGui::EndDisabled();
  if (w.modified)
  {
    ImGui::SameLine();
    ImGui::TextColored(ImVec4{0.95F, 0.80F, 0.40F, 1.0F}, "Not written yet.");
  }
  ImGui::End();
}

}  // namespace lvl::editor
