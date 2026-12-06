/**
 * @copyright 2026-present Brian Cairl
 *
 * @file split.cpp
 *
 * The split tool: cutting the flat-ground pixels out of a tile into a tile of their own.
 *
 * TileInfo::beneath says a tile is flat ground entire, and in a real tileset almost none are. In
 * the sheets these sprites come from a tree's bottom row is leaves and trunk drawn OVER the pale
 * skirt of grass the tree stands on, all in the same sixteen pixels, and the two want different
 * depths: the skirt beneath the character walking on it, the leaves above the character standing
 * behind them. One tile cannot say that, and no flag can make it, because the division is in the
 * art and nothing but an eye can find it.
 *
 * So the eye finds it. The user picks tiles in the palette, paints over the ground in them here,
 * and the split (SplitTilesJob) writes a new atlas with those pixels moved into fresh tiles and
 * erased where they were, then points each tile at the one now holding its ground
 * (TileInfo::beneath_tile).
 *
 * Painting a mask by hand over a hundred tiles would be its own kind of unbearable, so the tool
 * leads with "pick similar": the ground in these sheets is a palette of its own -- pale, washed
 * out, nothing like the saturated greens above it -- and one click with a tolerance takes nearly
 * all of it. The brush is for the rest, which is the handful of pixels where leaf meets grass.
 */

// C++ Standard Library
#include <algorithm>
#include <cmath>
#include <cstring>

// ImGui
#include <imgui.h>
#include <imgui_internal.h>

// LVL
#include "internal.hpp"
#include "lvl/project/paths.hpp"

namespace lvl::editor
{
namespace
{

using namespace level;

/// Mask value of a painted pixel. One byte rather than one bit, because the brush reads and writes
/// single pixels constantly and a bitset would buy a few kilobytes at the cost of every access
constexpr std::uint8_t kGround = 1;

/// How far apart two colours are, in [0, 1]: the largest difference over the four channels
float color_distance(const image::Rgba& a, const image::Rgba& b)
{
  const int dr = std::abs(static_cast<int>(a.r) - static_cast<int>(b.r));
  const int dg = std::abs(static_cast<int>(a.g) - static_cast<int>(b.g));
  const int db = std::abs(static_cast<int>(a.b) - static_cast<int>(b.b));
  const int da = std::abs(static_cast<int>(a.a) - static_cast<int>(b.a));
  return static_cast<float>(std::max({dr, dg, db, da})) / 255.0F;
}

/// Pixel at (x, y) of tile i of the working set, or a transparent pixel if it is off the atlas
image::Rgba source_pixel(const App& app, const image::Image& atlas, const TileSet& ts, std::size_t i, int x, int y)
{
  const TileRect r = tile_rect(ts.slice, atlas.width, atlas.height, app.split.tiles[i]);
  const int sx = r.x + x;
  const int sy = r.y + y;
  if (sx < 0 or sy < 0 or sx >= atlas.width or sy >= atlas.height)
  {
    return image::Rgba{0, 0, 0, 0};
  }
  return atlas.at(sx, sy);
}

/// Lays the working set out as a grid of thumbnails: how many across, at the current zoom
int columns_for(const App& app, float avail)
{
  const float cell = static_cast<float>(app.split.tile_width) * app.split.zoom + 4.0F;
  return std::max(1, static_cast<int>(avail / std::max(1.0F, cell)));
}

}  // namespace

void clear_split(App& app)
{
  app.split.count = 0;
  app.split.mask = nullptr;
  app.split.tile_width = 0;
  app.split.tile_height = 0;
  memory::clear(app.memory.split);
}

Status take_split_selection(App& app)
{
  const project::Project& pr = *app.project;
  if (app.selection.tileset >= pr.tilesets.size() or app.selection.count == 0)
  {
    return Status::error("select the tiles to split in the palette first");
  }
  const TileSet& ts = pr.tilesets[app.selection.tileset];
  const int tw = ts.slice.tile_width;
  const int th = ts.slice.tile_height;
  if (tw <= 0 or th <= 0 or tw > kMaxSplitTileExtent or th > kMaxSplitTileExtent)
  {
    return Status::error("the split tool works on tiles up to %dx%d pixels", kMaxSplitTileExtent, kMaxSplitTileExtent);
  }
  if (app.selection.count > kMaxSplitTiles)
  {
    return Status::error(
      "%zu tiles are selected; the split tool takes %zu at a time", app.selection.count, kMaxSplitTiles);
  }

  clear_split(app);
  app.split.tileset = app.selection.tileset;
  app.split.tile_width = tw;
  app.split.tile_height = th;
  const auto tile_count = static_cast<TileIndex>(ts.tiles.size());
  for (TileIndex t = 0; t < tile_count and app.split.count < kMaxSplitTiles; ++t)
  {
    if (app.selection.has(t))
    {
      app.split.tiles[app.split.count++] = t;
    }
  }
  // The mask is the user's work and has to survive between frames, so it comes from the arena kept
  // for it rather than from the frame arena everything else in a panel uses
  const std::size_t bytes = app.split.mask_bytes();
  if (memory::available(app.memory.split) < bytes)
  {
    clear_split(app);
    return Status::error("not enough memory to mask that many tiles");
  }
  app.split.mask = memory::allocate<std::uint8_t>(app.memory.split, bytes);
  std::fill_n(app.split.mask, bytes, std::uint8_t{0});
  return Status::okay();
}

void pick_similar(App& app, std::size_t tile, int x, int y, bool add)
{
  const project::Project& pr = *app.project;
  if (app.split.tileset >= pr.tilesets.size())
  {
    return;
  }
  const image::Image& atlas = app.assets.images[app.split.tileset];
  if (atlas.empty())
  {
    return;
  }
  const TileSet& ts = pr.tilesets[app.split.tileset];
  const image::Rgba want = source_pixel(app, atlas, ts, tile, x, y);
  const int tw = app.split.tile_width;
  const int th = app.split.tile_height;
  // Every tile of the working set, not just the one clicked: the skirt under one tree is the skirt
  // under all of them, and picking it tree by tree is the tedium this is here to remove
  for (std::size_t i = 0; i < app.split.count; ++i)
  {
    std::uint8_t* m = app.split.mask + i * static_cast<std::size_t>(tw) * static_cast<std::size_t>(th);
    for (int py = 0; py < th; ++py)
    {
      for (int px = 0; px < tw; ++px)
      {
        if (color_distance(source_pixel(app, atlas, ts, i, px, py), want) <= app.split.tolerance)
        {
          m[static_cast<std::size_t>(py) * tw + px] = add ? kGround : std::uint8_t{0};
        }
      }
    }
  }
}

void paint_split_mask(App& app, std::size_t tile, int x, int y, bool add)
{
  const int tw = app.split.tile_width;
  const int th = app.split.tile_height;
  std::uint8_t* m = app.split.mask + tile * static_cast<std::size_t>(tw) * static_cast<std::size_t>(th);
  const int r = app.split.brush;
  for (int py = std::max(0, y - r); py <= std::min(th - 1, y + r); ++py)
  {
    for (int px = std::max(0, x - r); px <= std::min(tw - 1, x + r); ++px)
    {
      m[static_cast<std::size_t>(py) * tw + px] = add ? kGround : std::uint8_t{0};
    }
  }
}

void split_window(App& app)
{
  if (!app.split.open)
  {
    return;
  }
  ImGui::SetNextWindowSize(ImVec2{620, 560}, ImGuiCond_FirstUseEver);
  if (!ImGui::Begin("Split tiles", &app.split.open))
  {
    ImGui::End();
    return;
  }
  project::Project& pr = *app.project;
  if (pr.tilesets.empty())
  {
    ImGui::TextDisabled("No tilesets.");
    ImGui::End();
    return;
  }

  ImGui::TextWrapped("Cut the flat ground out of a tile -- the skirt around a tree's base, a doorstep, a shadow -- "
                     "into a tile of its own, so a game can draw it under the characters walking on it while the "
                     "rest of the tile still sorts among them.");
  ImGui::Separator();

  if (ImGui::Button("Take the palette selection"))
  {
    if (const Status s = take_split_selection(app); !s.ok)
    {
      report(app, s);
    }
  }
  ImGui::SetItemTooltip("Work on the tiles selected in the Tilesets panel's palette.");
  ImGui::SameLine();
  ImGui::BeginDisabled(app.split.count == 0);
  if (ImGui::Button("Clear"))
  {
    clear_split(app);
  }
  ImGui::EndDisabled();

  if (app.split.count == 0)
  {
    ImGui::TextDisabled("Select tiles in the palette, then take them here.");
    ImGui::End();
    return;
  }

  // A re-slice since the set was taken would leave the mask describing pixels that have moved
  const TileSet& ts = pr.tilesets[std::min(app.split.tileset, pr.tilesets.size() - 1)];
  if (
    app.split.tileset >= pr.tilesets.size() or ts.slice.tile_width != app.split.tile_width or
    ts.slice.tile_height != app.split.tile_height)
  {
    ImGui::TextColored(ImVec4{1, 0.5F, 0.4F, 1}, "The tileset was re-sliced; take the selection again.");
    ImGui::End();
    return;
  }

  const image::Image& atlas = app.assets.images[app.split.tileset];
  const Texture& tex = app.assets.textures[app.split.tileset];
  if (atlas.empty() or !tex.valid())
  {
    ImGui::TextColored(ImVec4{1, 0.5F, 0.4F, 1}, "The atlas is not loaded.");
    ImGui::End();
    return;
  }

  ImGui::SetNextItemWidth(120.0F);
  ImGui::SliderFloat("Zoom", &app.split.zoom, 2.0F, 24.0F, "%.0fx");
  ImGui::SameLine();
  ImGui::SetNextItemWidth(100.0F);
  ImGui::SliderInt("Brush", &app.split.brush, 0, 8, "%d px");
  ImGui::SameLine();
  ImGui::Checkbox("Show the mask", &app.split.overlay);
  ImGui::SetItemTooltip("Tint the pixels painted as ground.");

  ImGui::Checkbox("Pick similar colours", &app.split.picking);
  ImGui::SetItemTooltip("Click a pixel to take every pixel of the same colour, in every tile of\n"
                        "the working set, rather than painting with the brush. The ground in\n"
                        "these sheets is a palette of its own, so this takes nearly all of it.");
  ImGui::SameLine();
  ImGui::BeginDisabled(!app.split.picking);
  ImGui::SetNextItemWidth(120.0F);
  ImGui::SliderFloat("Tolerance", &app.split.tolerance, 0.0F, 0.6F, "%.2f");
  ImGui::EndDisabled();

  ImGui::TextDisabled("Left-drag paints ground, right-drag takes it away. %zu tile(s).", app.split.count);

  ImGui::BeginChild("##split_tiles", ImVec2{0, -ImGui::GetFrameHeightWithSpacing() * 1.6F}, ImGuiChildFlags_Borders);
  const int tw = app.split.tile_width;
  const int th = app.split.tile_height;
  const float zoom = app.split.zoom;
  const float cw = static_cast<float>(tw) * zoom;
  const float ch = static_cast<float>(th) * zoom;
  const int per_row = columns_for(app, ImGui::GetContentRegionAvail().x);
  ImDrawList* draw = ImGui::GetWindowDrawList();

  for (std::size_t i = 0; i < app.split.count; ++i)
  {
    if (i % static_cast<std::size_t>(per_row) != 0)
    {
      ImGui::SameLine();
    }
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton(format<32>("##tile%zu", i), ImVec2{cw, ch});
    const bool hovered = ImGui::IsItemHovered();

    const TileRect r = tile_rect(ts.slice, tex.width, tex.height, app.split.tiles[i]);
    const ImVec2 uv0{static_cast<float>(r.x) / tex.width, static_cast<float>(r.y) / tex.height};
    const ImVec2 uv1{static_cast<float>(r.x + r.width) / tex.width, static_cast<float>(r.y + r.height) / tex.height};
    // A checkerboard first, so the transparent parts of a tile read as transparent rather than as
    // whatever the window happens to be: what is already a hole matters here as much as the art
    for (int qy = 0; qy * 8 < static_cast<int>(ch); ++qy)
    {
      for (int qx = 0; qx * 8 < static_cast<int>(cw); ++qx)
      {
        const ImVec2 q0{p0.x + qx * 8.0F, p0.y + qy * 8.0F};
        const ImVec2 q1{std::min(q0.x + 8.0F, p0.x + cw), std::min(q0.y + 8.0F, p0.y + ch)};
        draw->AddRectFilled(q0, q1, ((qx + qy) % 2 == 0) ? IM_COL32(60, 60, 66, 255) : IM_COL32(44, 44, 50, 255));
      }
    }
    draw->AddImage(texture_id(tex), p0, ImVec2{p0.x + cw, p0.y + ch}, uv0, uv1);

    const std::uint8_t* m = app.split.mask + i * static_cast<std::size_t>(tw) * static_cast<std::size_t>(th);
    if (app.split.overlay)
    {
      for (int py = 0; py < th; ++py)
      {
        for (int px = 0; px < tw; ++px)
        {
          if (m[static_cast<std::size_t>(py) * tw + px] == 0)
          {
            continue;
          }
          const ImVec2 q0{p0.x + px * zoom, p0.y + py * zoom};
          draw->AddRectFilled(q0, ImVec2{q0.x + zoom, q0.y + zoom}, IM_COL32(255, 80, 200, 110));
        }
      }
    }
    draw->AddRect(p0, ImVec2{p0.x + cw, p0.y + ch}, IM_COL32(120, 120, 130, 255));

    if (hovered)
    {
      const ImVec2 mouse = ImGui::GetIO().MousePos;
      const int px = static_cast<int>((mouse.x - p0.x) / zoom);
      const int py = static_cast<int>((mouse.y - p0.y) / zoom);
      if (px >= 0 and py >= 0 and px < tw and py < th)
      {
        const bool left = ImGui::IsMouseDown(ImGuiMouseButton_Left);
        const bool right = ImGui::IsMouseDown(ImGuiMouseButton_Right);
        if (app.split.picking)
        {
          // One shot per click: picking sweeps every tile, so repeating it every frame of a drag
          // would be both pointless and slow
          if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) or ImGui::IsMouseClicked(ImGuiMouseButton_Right))
          {
            pick_similar(app, i, px, py, ImGui::IsMouseClicked(ImGuiMouseButton_Left));
          }
        }
        else if (left or right)
        {
          paint_split_mask(app, i, px, py, left);
        }
        const ImVec2 h0{p0.x + px * zoom, p0.y + py * zoom};
        draw->AddRect(h0, ImVec2{h0.x + zoom, h0.y + zoom}, IM_COL32(255, 255, 0, 255));
        ImGui::SetTooltip("tile %u, pixel %d,%d", static_cast<unsigned>(app.split.tiles[i]), px, py);
      }
    }
  }
  ImGui::EndChild();

  std::size_t masked = 0;
  for (std::size_t i = 0; i < app.split.count; ++i)
  {
    const std::uint8_t* m = app.split.mask + i * static_cast<std::size_t>(tw) * static_cast<std::size_t>(th);
    masked += std::any_of(m, m + static_cast<std::size_t>(tw) * th, [](std::uint8_t v) { return v != 0; }) ? 1 : 0;
  }
  ImGui::Text("%zu of %zu tile(s) have ground painted on them.", masked, app.split.count);
  ImGui::BeginDisabled(masked == 0 or app.job.index() != 0);
  if (ImGui::Button("Split"))
  {
    split_tiles(app);
  }
  ImGui::EndDisabled();
  ImGui::SetItemTooltip("Write a new atlas with the painted pixels moved into tiles of their own,\n"
                        "appended below the last row -- so every tile keeps the index it has and\n"
                        "no level has to be rewritten.");
  ImGui::End();
}

void split_tiles(App& app)
{
  project::Project& pr = *app.project;
  if (app.split.count == 0 or app.split.tileset >= pr.tilesets.size())
  {
    return;
  }
  const TileSet& ts = pr.tilesets[app.split.tileset];
  const image::Image& atlas = app.assets.images[app.split.tileset];
  if (atlas.empty())
  {
    report(app, Status::error("the atlas is not loaded"));
    return;
  }

  // The original is kept: the split writes beside it and the tileset is repointed, so the art the
  // project was given is still there to go back to. A later split overwrites the split atlas
  // rather than making "-split-split.png"
  Path out = ts.image;
  if (const std::string_view v = out.view(); v.size() < 10 or v.substr(v.size() - 10) != "-split.png")
  {
    const std::size_t dot = v.rfind('.');
    const std::string_view stem = (dot == std::string_view::npos) ? v : v.substr(0, dot);
    out.assign(format<512>("%.*s-split.png", static_cast<int>(stem.size()), stem.data()));
  }
  Path resolved;
  if (const Status s = project::resolve(pr.root.view(), out.view(), resolved); !s.ok)
  {
    report(app, s);
    return;
  }

  if (auto* job = prepare_job<SplitTilesJob>(app); job != nullptr)
  {
    job->source = atlas;
    job->slice = ts.slice;
    job->tiles = app.split.tiles.data();
    job->mask = app.split.mask;
    job->tile_count = app.split.count;
    job->path = resolved;
    start_job(app);
  }
}

}  // namespace lvl::editor
