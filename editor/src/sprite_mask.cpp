/**
 * @copyright 2026-present Brian Cairl
 *
 * @file sprite_mask.cpp
 *
 * The Sprite snow masks window: painting where on a sprite snow stays, as the Split tiles window does for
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
#include "mask_brush.hpp"

namespace lvl::editor
{
namespace
{

using namespace level;

constexpr ImVec4 kBad{1.0F, 0.45F, 0.4F, 1.0F};

/// What the file of a mask painted here ends in, which is how one that may be written over is told
constexpr std::string_view kSuffix = "-snow.png";

/// What the window is working on, all of it in memory: found again each time, since a sheet may be edited
struct Work
{
  SpriteSheet* sheet = nullptr;
  std::size_t index = 0;
  const SpriteAtlas* atlas = nullptr;
  /// The places in the atlas that the animation is drawn from, each once and none reaching out of it
  const PixelRect* frames = nullptr;
  std::size_t count = 0;

  /// The pixels in all of the frames, those in more than one counted for each
  [[nodiscard]] std::size_t area() const
  {
    std::size_t sum = 0;
    for (std::size_t f = 0; f < count; ++f)
    {
      sum += static_cast<std::size_t>(frames[f].w) * static_cast<std::size_t>(frames[f].h);
    }
    return sum;
  }
};

/// Lets go of the sheet and what was painted for it
void drop(SpriteMask& w, memory::Arena& arena)
{
  w.sheet.clear();
  w.atlas.clear();
  w.mask.clear();
  w.root.clear();
  w.width = 0;
  w.height = 0;
  w.amounts = nullptr;
  w.modified = false;
  memory::clear(arena);
}

/// The pixels of the atlas that <code>name</code> is drawn from
void find_frames(App& app, Work& work, std::string_view name)
{
  work.frames = nullptr;
  work.count = 0;
  const SpriteSheet& sheet = *work.sheet;
  const auto found = std::find_if(
    sheet.sequences.begin(), sheet.sequences.end(), [name](const SpriteSequence& s) { return s.name == name; });
  if (found == sheet.sequences.end())
  {
    return;
  }
  const std::size_t total = frame_count(sheet, *found);
  if (memory::available(app.memory.frame) < (total + 1) * sizeof(PixelRect))
  {
    return;
  }
  auto* rects = memory::allocate<PixelRect>(app.memory.frame, total + 1);
  for (std::size_t f = 0; f < total; ++f)
  {
    SpriteFrame frame;
    if (!sequence_frame(sheet, *found, f, frame))
    {
      continue;
    }
    const PixelRect& r = frame.rect;
    const int x0 = std::max(0, r.x);
    const int y0 = std::max(0, r.y);
    const int x1 = std::min(app.sprite_mask.width, r.x + r.w);
    const int y1 = std::min(app.sprite_mask.height, r.y + r.h);
    // A frame that is shown again is painted on once
    const bool again = std::any_of(rects, rects + work.count, [&](const PixelRect& other) {
      return other.x == x0 and other.y == y0 and other.w == x1 - x0 and other.h == y1 - y0;
    });
    if (x0 < x1 and y0 < y1 and !again)
    {
      rects[work.count++] = PixelRect{x0, y0, x1 - x0, y1 - y0};
    }
  }
  work.frames = rects;
}

/// The sheet the window holds, with its atlas and the frames of the animation; false while there is none
bool find_work(App& app, Work& work)
{
  SpriteMask& w = app.sprite_mask;
  if (w.amounts == nullptr)
  {
    return false;
  }
  work.index = project::find_sprite_sheet(*app.project, w.sheet.view());
  if (work.index == project::kNoSpriteSheet)
  {
    return false;
  }
  work.sheet = &app.project->sprites[work.index];
  work.atlas = sprite_atlas(app, work.index);
  if (
    work.atlas == nullptr or !work.atlas->status.ok or work.atlas->image.width != w.width or
    work.atlas->image.height != w.height)
  {
    return false;
  }
  find_frames(app, work, w.sequence.view());
  return true;
}

/// Lets go of a sheet that is not the one it was: gone, drawn from another atlas, or another project's
void check_held(App& app)
{
  SpriteMask& w = app.sprite_mask;
  if (w.amounts == nullptr)
  {
    return;
  }
  const project::Project& pr = *app.project;
  const std::size_t index = project::find_sprite_sheet(pr, w.sheet.view());
  const bool same = index != project::kNoSpriteSheet and pr.root == w.root and pr.sprites[index].atlas == w.atlas;
  // Another mask only matters while there is nothing here that it would be taken over
  if (same and (w.modified or pr.sprites[index].accumulation_mask == w.mask))
  {
    return;
  }
  if (w.modified)
  {
    LVL_LOG_WARN() << "What was painted for sprite sheet '" << w.sheet.view()
                   << "' was let go of, as the sheet is not the one it was";
  }
  const Name sheet = w.sheet;
  drop(w, app.memory.sprite_mask);
  if (same)
  {
    take_sprite_mask(app, sheet.view(), w.sequence.view());
  }
}

/// How much of the snow stays at the pixel of the atlas, for one that is seen
bool is_seen(const Work& work, int x, int y) { return work.atlas->image.at(x, y).a >= 128; }

/// Whether any snow stays on the animation
bool has_snow(const SpriteMask& w, const Work& work)
{
  for (std::size_t f = 0; f < work.count; ++f)
  {
    const PixelRect& r = work.frames[f];
    for (int y = r.y; y < r.y + r.h; ++y)
    {
      for (int x = r.x; x < r.x + r.w; ++x)
      {
        if (w.amounts[static_cast<std::size_t>(y) * w.width + x] != 0 and is_seen(work, x, y))
        {
          return true;
        }
      }
    }
  }
  return false;
}

/// Where the mask goes, relative to the project's root: over one that was painted here, or a file of its own
Status mask_file(const App& app, const Work& work, Path& out)
{
  const project::Project& pr = *app.project;
  const Path& now = work.sheet->accumulation_mask;
  const bool shared = std::any_of(pr.sprites.begin(), pr.sprites.end(), [&](const SpriteSheet& other) {
    return &other != work.sheet and other.accumulation_mask == now;
  });
  if (!now.empty() and now.view().ends_with(kSuffix) and !project::is_absolute(now.view()) and !shared)
  {
    out = now;
    return Status::okay();
  }
  for (int n = 1; n < 1000; ++n)
  {
    const char* name =
      (n == 1) ? format<96>("%s", work.sheet->name.c_str()) : format<96>("%s-%d", work.sheet->name.c_str(), n);
    if (const Status s = project::project_file(project::Folder::kAtlases, name, kSuffix, out); !s.ok)
    {
      return s;
    }
    if (pr.root.empty())
    {
      // No project folder to put it in yet, so it goes beside the atlas
      const Path file{project::file_name(out.view())};
      if (const Status s = project::join(project::parent_path(work.sheet->atlas.view()), file.view(), out); !s.ok)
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
  return Status::error("there are too many masks for '%s' already", work.sheet->name.c_str());
}

/// A combo of the sheets, and one of the animations of the one taken
void choose(App& app)
{
  const project::Project& pr = *app.project;
  SpriteMask& w = app.sprite_mask;
  ImGui::BeginDisabled(w.modified);
  ImGui::SetNextItemWidth(180.0F);
  if (ImGui::BeginCombo("Sheet", w.sheet.empty() ? "(none)" : w.sheet.c_str()))
  {
    for (std::size_t i = 0; i < pr.sprites.size(); ++i)
    {
      const SpriteSheet& sheet = pr.sprites[i];
      ImGui::PushID(static_cast<int>(i));
      if (ImGui::Selectable(sheet.name.c_str(), sheet.name == w.sheet))
      {
        take_sprite_mask(app, sheet.name.view(), {});
      }
      ImGui::PopID();
    }
    ImGui::EndCombo();
  }
  ImGui::EndDisabled();
  if (w.modified and ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
  {
    ImGui::SetTooltip("Write the mask, or go back to the one there was, before going on to another sheet.");
  }

  const std::size_t index = project::find_sprite_sheet(pr, w.sheet.view());
  if (index == project::kNoSpriteSheet)
  {
    return;
  }
  ImGui::SameLine();
  ImGui::SetNextItemWidth(220.0F);
  if (ImGui::BeginCombo("Animation", w.sequence.empty() ? "(none)" : w.sequence.c_str()))
  {
    for (std::size_t i = 0; i < pr.sprites[index].sequences.size(); ++i)
    {
      const Name& name = pr.sprites[index].sequences[i].name;
      ImGui::PushID(static_cast<int>(i));
      if (ImGui::Selectable(name.c_str(), name == w.sequence))
      {
        w.sequence = name;
      }
      ImGui::PopID();
    }
    ImGui::EndCombo();
  }
}

/// The frames of the animation side by side, tinted where snow is kept off, to be painted on
void paint_frames(App& app, const Work& work)
{
  SpriteMask& w = app.sprite_mask;
  const Texture& tex = work.atlas->texture;
  const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
  ImDrawList* draw = ImGui::GetWindowDrawList();
  for (std::size_t f = 0; f < work.count; ++f)
  {
    const PixelRect& r = work.frames[f];
    const ImVec2 size{static_cast<float>(r.w) * w.zoom, static_cast<float>(r.h) * w.zoom};
    if (f > 0 and ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + size.x <= right)
    {
      ImGui::SameLine();
    }
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const ImVec2 p1{p0.x + size.x, p0.y + size.y};
    ImGui::PushID(static_cast<int>(f));
    ImGui::InvisibleButton("##frame", size);
    ImGui::PopID();
    if (!ImGui::IsItemVisible())
    {
      continue;
    }
    const bool hovered = ImGui::IsItemHovered();
    checkerboard(draw, p0, p1);
    draw->AddImage(
      texture_id(tex),
      p0,
      p1,
      ImVec2{static_cast<float>(r.x) / tex.width, static_cast<float>(r.y) / tex.height},
      ImVec2{static_cast<float>(r.x + r.w) / tex.width, static_cast<float>(r.y + r.h) / tex.height});

    // A run of pixels at a time, since there may be a great many. None lies on what is not seen, whatever
    // the mask says of it, so there is nothing to show there
    const auto tint_at = [&](int x, int y) {
      const std::uint8_t left = w.amounts[static_cast<std::size_t>(y) * w.width + x];
      return is_seen(work, x, y) ? split_tint(SplitMode::kAccumulation, left) : ImU32{0};
    };
    for (int y = 0; w.overlay and y < r.h; ++y)
    {
      for (int x = 0; x < r.w;)
      {
        const ImU32 color = tint_at(r.x + x, r.y + y);
        const int from = x;
        do
        {
          ++x;
        } while (x < r.w and tint_at(r.x + x, r.y + y) == color);
        if ((color & IM_COL32_A_MASK) != 0)
        {
          draw->AddRectFilled(
            ImVec2{p0.x + static_cast<float>(from) * w.zoom, p0.y + static_cast<float>(y) * w.zoom},
            ImVec2{p0.x + static_cast<float>(x) * w.zoom, p0.y + static_cast<float>(y + 1) * w.zoom},
            color);
        }
      }
    }
    draw->AddRect(p0, p1, IM_COL32(120, 120, 130, 255));

    if (!hovered)
    {
      continue;
    }
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const int x = static_cast<int>((mouse.x - p0.x) / w.zoom);
    const int y = static_cast<int>((mouse.y - p0.y) / w.zoom);
    if (x < 0 or y < 0 or x >= r.w or y >= r.h)
    {
      continue;
    }
    // One shot for a pick, which goes over every frame, and all through a drag for the brush
    const bool left = w.picking ? ImGui::IsMouseClicked(ImGuiMouseButton_Left) : ImGui::IsMouseDown(0);
    const bool rubs = w.picking ? ImGui::IsMouseClicked(ImGuiMouseButton_Right) : ImGui::IsMouseDown(1);
    if (left or rubs)
    {
      paint_sprite_mask(app, r.x + x, r.y + y, left);
    }
    const ImVec2 h0{p0.x + static_cast<float>(x) * w.zoom, p0.y + static_cast<float>(y) * w.zoom};
    draw->AddRect(h0, ImVec2{h0.x + w.zoom, h0.y + w.zoom}, IM_COL32(255, 255, 0, 255));
    const int kept = w.amounts[static_cast<std::size_t>(r.y + y) * w.width + r.x + x] * 100 / 255;
    ImGui::SetTooltip("pixel %d,%d: %d%% of the snow", x, y, is_seen(work, r.x + x, r.y + y) ? kept : 0);
  }
}

}  // namespace

void take_sprite_mask(App& app, std::string_view sheet, std::string_view sequence)
{
  SpriteMask& w = app.sprite_mask;
  const project::Project& pr = *app.project;
  // Copied first, as they may be what is about to be cleared
  const Name named{sheet};
  const Name animation{sequence};
  const std::size_t index = project::find_sprite_sheet(pr, named.view());
  drop(w, app.memory.sprite_mask);
  if (index == project::kNoSpriteSheet)
  {
    return;
  }
  const SpriteSheet& s = pr.sprites[index];
  w.sheet = named;
  w.sequence = !animation.empty() ? animation : s.sequences.empty() ? Name{} : s.sequences.front().name;
  const SpriteAtlas* atlas = sprite_atlas(app, index);
  // The decode of the mask borrows the jobs arena, which a running job has carved up
  if (atlas == nullptr or !atlas->status.ok or busy(app))
  {
    return;
  }
  const std::size_t count = atlas->image.size();
  if (memory::available(app.memory.sprite_mask) < count + 64)
  {
    report(
      app, Status::error("not enough memory to paint a mask of %dx%d pixels", atlas->image.width, atlas->image.height));
    // Not to be tried again in every frame
    w.sheet.clear();
    return;
  }
  w.root = pr.root;
  w.atlas = s.atlas;
  w.mask = s.accumulation_mask;
  w.width = atlas->image.width;
  w.height = atlas->image.height;
  w.amounts = memory::allocate<std::uint8_t>(app.memory.sprite_mask, count);
  std::fill_n(w.amounts, count, std::uint8_t{0});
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
  Work work;
  if (!find_work(app, work))
  {
    return;
  }
  SpriteMask& w = app.sprite_mask;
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

void paint_sprite_mask(App& app, int x, int y, bool add)
{
  Work work;
  if (!find_work(app, work))
  {
    return;
  }
  SpriteMask& w = app.sprite_mask;
  const std::uint8_t value = snow_left(w, add);
  const auto in = [&](const PixelRect& r) { return x >= r.x and y >= r.y and x < r.x + r.w and y < r.y + r.h; };
  const PixelRect* const at = std::find_if(work.frames, work.frames + work.count, in);
  if (at == work.frames + work.count)
  {
    return;
  }
  w.modified = true;
  if (!w.picking)
  {
    for (int py = std::max(at->y, y - w.brush); py <= std::min(at->y + at->h - 1, y + w.brush); ++py)
    {
      const int from = std::max(at->x, x - w.brush);
      const int to = std::min(at->x + at->w - 1, x + w.brush);
      std::fill_n(w.amounts + static_cast<std::size_t>(py) * w.width + from, to - from + 1, value);
    }
    return;
  }
  const image::Image& art = work.atlas->image;
  if (!w.contiguous)
  {
    const image::Rgba want = art.at(x, y);
    for (std::size_t f = 0; f < work.count; ++f)
    {
      const PixelRect& r = work.frames[f];
      for (int py = r.y; py < r.y + r.h; ++py)
      {
        for (int px = r.x; px < r.x + r.w; ++px)
        {
          if (color_distance(art.at(px, py), want) <= w.tolerance)
          {
            w.amounts[static_cast<std::size_t>(py) * w.width + px] = value;
          }
        }
      }
    }
    return;
  }
  // Within the one frame: those next to it in the atlas are the same thing at another moment
  const auto mask_at = [&](int px, int py) -> std::uint8_t* {
    const bool inside = px >= at->x and py >= at->y and px < at->x + at->w and py < at->y + at->h;
    return inside ? w.amounts + static_cast<std::size_t>(py) * w.width + px : nullptr;
  };
  flood_mask(
    app.memory.frame,
    art,
    x,
    y,
    w.tolerance,
    value,
    w.amounts,
    art.size(),
    static_cast<std::size_t>(at->w) * static_cast<std::size_t>(at->h),
    mask_at);
}

void write_sprite_mask(App& app)
{
  Work work;
  if (!find_work(app, work))
  {
    report(app, Status::error("there is no mask to write"));
    return;
  }
  SpriteMask& w = app.sprite_mask;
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
  Status s = mask_file(app, work, path);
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
  choose(app);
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
  Work work;
  if (!find_work(app, work))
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
  paint_frames(app, work);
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
