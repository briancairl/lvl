/**
 * @copyright 2026-present Brian Cairl
 *
 * @file sprite_paint.cpp
 */

// C++ Standard Library
#include <algorithm>

// Dear ImGui
#include <imgui.h>

// LVL
#include "internal.hpp"
#include "mask_brush.hpp"
#include "sprite_paint.hpp"

namespace lvl::editor
{

using namespace level;

namespace
{

/// The pixels of the atlas that <code>name</code> is drawn from
void find_frames(App& app, const SpritePaint& w, PaintedSheet& work, std::string_view name)
{
  work.frames = nullptr;
  work.count = 0;
  const SpriteSheet& sheet = *work.sheet;
  const std::size_t found = find_sequence(sheet, name);
  if (found == kNoSequence)
  {
    return;
  }
  const SpriteSequence& sequence = sheet.sequences[found];
  const std::size_t total = frame_count(sheet, sequence);
  if (memory::available(app.memory.frame) < (total + 1) * sizeof(PixelRect))
  {
    return;
  }
  auto* rects = memory::allocate<PixelRect>(app.memory.frame, total + 1);
  for (std::size_t f = 0; f < total; ++f)
  {
    SpriteFrame frame;
    if (!sequence_frame(sheet, sequence, f, frame))
    {
      continue;
    }
    const PixelRect& r = frame.rect;
    const int x0 = std::max(0, r.x);
    const int y0 = std::max(0, r.y);
    const int x1 = std::min(w.width, r.x + r.w);
    const int y1 = std::min(w.height, r.y + r.h);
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

}  // namespace

void drop_sprite_paint(SpritePaint& w, memory::Arena& arena)
{
  w.sheet.clear();
  w.atlas.clear();
  w.root.clear();
  w.width = 0;
  w.height = 0;
  w.amounts = nullptr;
  w.modified = false;
  memory::clear(arena);
}

bool take_sprite_paint(
  App& app,
  SpritePaint& w,
  memory::Arena& arena,
  std::string_view sheet,
  std::string_view sequence,
  std::uint8_t value)
{
  const project::Project& pr = *app.project;
  // Copied first, as they may be what is about to be cleared
  const Name named{sheet};
  const Name animation{sequence};
  const std::size_t index = project::find_sprite_sheet(pr, named.view());
  drop_sprite_paint(w, arena);
  if (index == project::kNoSpriteSheet)
  {
    return false;
  }
  const SpriteSheet& s = pr.sprites[index];
  w.sheet = named;
  w.sequence = !animation.empty() ? animation : s.sequences.empty() ? Name{} : s.sequences.front().name;
  const SpriteAtlas* atlas = sprite_atlas(app, index);
  if (atlas == nullptr or !atlas->status.ok or busy(app))
  {
    return false;
  }
  const std::size_t count = atlas->image.size();
  if (memory::available(arena) < count + 64)
  {
    report(
      app, Status::error("not enough memory to paint on an atlas of %dx%d", atlas->image.width, atlas->image.height));
    w.sheet.clear();
    return false;
  }
  w.root = pr.root;
  w.atlas = s.atlas;
  w.width = atlas->image.width;
  w.height = atlas->image.height;
  w.amounts = memory::allocate<std::uint8_t>(arena, count);
  std::fill_n(w.amounts, count, value);
  return true;
}

bool find_painted(App& app, const SpritePaint& w, PaintedSheet& work)
{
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
  find_frames(app, w, work, w.sequence.view());
  return true;
}

bool is_same_sheet(const App& app, const SpritePaint& w)
{
  const project::Project& pr = *app.project;
  const std::size_t index = project::find_sprite_sheet(pr, w.sheet.view());
  return index != project::kNoSpriteSheet and pr.root == w.root and pr.sprites[index].atlas == w.atlas;
}

std::uint8_t paint_value(const SpritePaint& w, bool add)
{
  return (w.mode == SplitMode::kGround) ? static_cast<std::uint8_t>(add ? 1 : 0) : snow_left(w, add);
}

bool counts_at(const SpritePaint& w, const PaintedSheet& work, int x, int y)
{
  // Ground is often a shadow, which is mostly see-through, and no snow lies on those
  return work.atlas->image.at(x, y).a >= ((w.mode == SplitMode::kGround) ? 1 : 128);
}

void paint_frames(App& app, SpritePaint& w, const PaintedSheet& work)
{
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

    // A run of pixels at a time, since there may be a great many. Nothing is shown where what is painted
    // comes to nothing
    const auto tint_at = [&](int x, int y) {
      const std::uint8_t value = w.amounts[static_cast<std::size_t>(y) * w.width + x];
      return counts_at(w, work, x, y) ? split_tint(w.mode, value) : ImU32{0};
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
      paint_sprite(app, w, r.x + x, r.y + y, left);
    }
    const ImVec2 h0{p0.x + static_cast<float>(x) * w.zoom, p0.y + static_cast<float>(y) * w.zoom};
    draw->AddRect(h0, ImVec2{h0.x + w.zoom, h0.y + w.zoom}, IM_COL32(255, 255, 0, 255));
    if (w.mode == SplitMode::kGround)
    {
      ImGui::SetTooltip("pixel %d,%d", x, y);
      continue;
    }
    const int kept = w.amounts[static_cast<std::size_t>(r.y + y) * w.width + r.x + x] * 100 / 255;
    ImGui::SetTooltip("pixel %d,%d: %d%% of the snow", x, y, counts_at(w, work, r.x + x, r.y + y) ? kept : 0);
  }
}

void paint_sprite(App& app, SpritePaint& w, int x, int y, bool add)
{
  PaintedSheet work;
  if (!find_painted(app, w, work))
  {
    return;
  }
  const std::uint8_t value = paint_value(w, add);
  const auto in = [&](const PixelRect& r) { return x >= r.x and y >= r.y and x < r.x + r.w and y < r.y + r.h; };
  const PixelRect* const at = std::find_if(work.frames, work.frames + work.count, in);
  if (at == work.frames + work.count)
  {
    return;
  }
  w.modified = true;
  ++w.strokes;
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

}  // namespace lvl::editor
