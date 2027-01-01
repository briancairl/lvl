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
 *
 * Where on a tile snow stays is the other thing only an eye can say, and is painted here in the same way
 * (SplitMode::kAccumulation). What is painted there is what takes the snow away: a tile with nothing on it
 * keeps all of it, and one painted all over keeps none. Nothing of the tiles themselves is changed.
 *
 * Sprites have ground in them just as tiles do, and the window cuts it out of those too (sprite_split.cpp).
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
#include "lvl/level/accumulation.hpp"
#include "lvl/project/paths.hpp"
#include "mask_brush.hpp"

namespace lvl::editor
{
namespace
{

using namespace level;

/// Mask value of a painted pixel. One byte rather than one bit, because the brush reads and writes
/// single pixels constantly and a bitset would buy a few kilobytes at the cost of every access
constexpr std::uint8_t kGround = 1;

/// What painting puts into the mask, and what taking it away again does
std::uint8_t mask_value(const App& app, bool add)
{
  if (app.split.mode == SplitMode::kGround)
  {
    return add ? kGround : std::uint8_t{0};
  }
  return snow_left(app.split, add);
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

/// Whether a tile's mask says anything: some of it is ground, or keeps less than all of the snow
bool is_painted(const App& app, std::size_t tile)
{
  const std::size_t per_tile =
    static_cast<std::size_t>(app.split.tile_width) * static_cast<std::size_t>(app.split.tile_height);
  const std::uint8_t* m = app.split.mask + tile * per_tile;
  const std::uint8_t unpainted = mask_value(app, false);
  return std::any_of(m, m + per_tile, [unpainted](std::uint8_t v) { return v != unpainted; });
}

/// The mask as it is when tiles are taken: no ground, or the snow that they keep now
void start_mask(App& app)
{
  clear_split_mask(app);
  if (app.split.mode == SplitMode::kGround or app.split.mask == nullptr)
  {
    return;
  }
  const image::Image& atlas = app.assets.images[app.split.tileset];
  if (atlas.empty())
  {
    return;
  }
  const std::size_t per_tile =
    static_cast<std::size_t>(app.split.tile_width) * static_cast<std::size_t>(app.split.tile_height);
  for (std::size_t i = 0; i < app.split.count; ++i)
  {
    read_accumulation_mask(
      app.project->tilesets[app.split.tileset], atlas, app.split.tiles[i], app.split.mask + i * per_tile);
  }
}

/// Whether any other tileset or sprite sheet of the project than <code>owner</code> draws from <code>image</code>
bool is_shared(const project::Project& pr, const Path& image, const void* owner)
{
  return std::any_of(
           pr.tilesets.begin(),
           pr.tilesets.end(),
           [&](const TileSet& ts) { return &ts != owner and ts.image == image; }) or
    std::any_of(pr.sprites.begin(), pr.sprites.end(), [&](const SpriteSheet& s) {
           return &s != owner and s.atlas == image;
         });
}

/// Whether an image path is an atlas that one of the editor's tools wrote, and so may be written over
bool is_derived_atlas(std::string_view image)
{
  return image.ends_with("-split.png") or image.ends_with("-merged.png") or image.ends_with("-masks.png");
}

/// <code>image</code> with <code>suffix</code> before its extension, as a PNG
Path beside_atlas(std::string_view image, std::string_view suffix)
{
  const std::size_t dot = image.rfind('.');
  const std::string_view stem = (dot == std::string_view::npos) ? image : image.substr(0, dot);
  Path out;
  out.assign(format<512>(
    "%.*s%.*s.png", static_cast<int>(stem.size()), stem.data(), static_cast<int>(suffix.size()), suffix.data()));
  return out;
}

}  // namespace

void derived_atlas(const App& app, const Path& image, std::string_view suffix, bool over, const void* owner, Path& out)
{
  const project::Project& pr = *app.project;
  out = image;
  if (over and !is_shared(pr, image, owner))
  {
    return;
  }
  // "tree-split.png" that something else uses too gives "tree-2-split.png", and not a suffix on a suffix
  Path plain = image;
  const std::string_view stem = image.view().substr(0, image.view().rfind('.'));
  if (stem.ends_with(suffix))
  {
    plain.assign(format<512>("%.*s.png", static_cast<int>(stem.size() - suffix.size()), stem.data()));
  }
  out = beside_atlas(plain.view(), suffix);
  for (int n = 2; n < 1000 and (is_shared(pr, out, owner) or out == image); ++n)
  {
    out = beside_atlas(plain.view(), format<64>("-%d%.*s", n, static_cast<int>(suffix.size()), suffix.data()));
  }
}

void set_split_mode(App& app, SplitMode mode)
{
  if (app.split.mode != mode)
  {
    app.split.mode = mode;
    start_mask(app);
  }
}

ImU32 split_tint(SplitMode mode, std::uint8_t value)
{
  if (mode == SplitMode::kGround)
  {
    return (value == 0) ? IM_COL32(0, 0, 0, 0) : IM_COL32(255, 80, 200, 110);
  }
  // The other way round from what the mask holds, which is how much of the snow stays. Even a little taken
  // away starts from something that can be seen
  const int taken = 255 - static_cast<int>(value);
  return (taken == 0) ? IM_COL32(0, 0, 0, 0) : IM_COL32(255, 80, 200, 40 + taken * 140 / 255);
}

void open_accumulation_masks(App& app)
{
  app.split.open = true;
  app.sprite_split.chosen = false;
  set_split_mode(app, SplitMode::kAccumulation);
  if (selection_size(app) == 0)
  {
    app.selection.retarget(app.tileset);
    app.selection.set(app.tile, true);
  }
  if (const Status s = take_split_selection(app); !s.ok)
  {
    report(app, s);
  }
  ImGui::SetWindowFocus("Split ground");
}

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
  start_mask(app);
  return Status::okay();
}

void clear_split_mask(App& app)
{
  if (app.split.mask != nullptr)
  {
    std::fill_n(app.split.mask, app.split.mask_bytes(), mask_value(app, false));
  }
}

void pick_similar(App& app, std::size_t tile, int x, int y, bool add)
{
  const project::Project& pr = *app.project;
  if (app.split.tileset >= pr.tilesets.size() or app.split.mask == nullptr)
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

  if (!app.split.contiguous)
  {
    // Every tile of the working set, not just the one clicked: the skirt under one tree is the
    // skirt under all of them, and picking it tree by tree is the tedium this is here to remove
    for (std::size_t i = 0; i < app.split.count; ++i)
    {
      std::uint8_t* m = app.split.mask + i * static_cast<std::size_t>(tw) * static_cast<std::size_t>(th);
      for (int py = 0; py < th; ++py)
      {
        for (int px = 0; px < tw; ++px)
        {
          if (color_distance(source_pixel(app, atlas, ts, i, px, py), want) <= app.split.tolerance)
          {
            m[static_cast<std::size_t>(py) * tw + px] = mask_value(app, add);
          }
        }
      }
    }
    return;
  }

  // Contiguous: a flood from the pixel clicked. Matching the colour everywhere also takes the
  // leaf highlights that happen to share it with the grass; a flood takes the splash of ground
  // the user pointed at and stops where it stops.
  //
  // It floods in ATLAS space rather than within the one tile, because a thing drawn across
  // several tiles is contiguous across them -- a tree's skirt runs through all three tiles of its
  // bottom row -- and stopping at a tile edge would be an accident of the slicing rather than
  // anything about the art. Only pixels of the working set are eligible, so the flood cannot
  // escape into tiles the user did not pick.
  const Extents grid = slice_grid(ts.slice, atlas.width, atlas.height);
  if (grid.width <= 0 or grid.height <= 0)
  {
    return;
  }
  // Tile index -> its slot in the working set, so a pixel's eligibility is one lookup
  auto* slot = memory::allocate<std::uint16_t>(app.memory.frame, ts.tiles.size());
  std::fill_n(slot, ts.tiles.size(), std::uint16_t{0xFFFF});
  for (std::size_t i = 0; i < app.split.count; ++i)
  {
    if (app.split.tiles[i] < ts.tiles.size())
    {
      slot[app.split.tiles[i]] = static_cast<std::uint16_t>(i);
    }
  }

  const int stride_x = tw + ts.slice.spacing_x;
  const int stride_y = th + ts.slice.spacing_y;
  // The mask byte for an atlas pixel, or nullptr where it is in a gap, off the grid, or in a tile
  // the user did not pick
  const auto mask_at = [&](int ax, int ay) -> std::uint8_t* {
    const int rx = ax - ts.slice.margin_x;
    const int ry = ay - ts.slice.margin_y;
    if (rx < 0 or ry < 0 or stride_x <= 0 or stride_y <= 0)
    {
      return nullptr;
    }
    const int col = rx / stride_x;
    const int row = ry / stride_y;
    const int lx = rx % stride_x;
    const int ly = ry % stride_y;
    if (col >= grid.width or row >= grid.height or lx >= tw or ly >= th)
    {
      return nullptr;
    }
    const auto index = static_cast<std::size_t>(row) * grid.width + col;
    if (index >= ts.tiles.size() or slot[index] == 0xFFFF)
    {
      return nullptr;
    }
    return app.split.mask + slot[index] * static_cast<std::size_t>(tw) * static_cast<std::size_t>(th) +
      static_cast<std::size_t>(ly) * tw + lx;
  };

  const TileRect seed_rect = tile_rect(ts.slice, atlas.width, atlas.height, app.split.tiles[tile]);
  const int sx = seed_rect.x + x;
  const int sy = seed_rect.y + y;
  if (sx < 0 or sy < 0 or sx >= atlas.width or sy >= atlas.height)
  {
    return;
  }
  const std::size_t bytes = app.split.mask_bytes();
  flood_mask(
    app.memory.frame, atlas, sx, sy, app.split.tolerance, mask_value(app, add), app.split.mask, bytes, bytes, mask_at);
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
      m[static_cast<std::size_t>(py) * tw + px] = mask_value(app, add);
    }
  }
}

void mask_brush_controls(MaskBrush& brush, SplitMode mode)
{
  ImGui::SetNextItemWidth(120.0F);
  ImGui::SliderFloat("Zoom", &brush.zoom, 2.0F, 24.0F, "%.0fx");
  ImGui::SameLine();
  ImGui::SetNextItemWidth(100.0F);
  ImGui::SliderInt("Brush", &brush.brush, 0, 8, "%d px");
  ImGui::SameLine();
  ImGui::Checkbox("Show the mask", &brush.overlay);
  ImGui::SetItemTooltip(
    mode == SplitMode::kGround ? "Tint the pixels painted as ground."
                               : "Tint the pixels that keep snow off, more strongly the more of it they do.");
  if (mode == SplitMode::kAccumulation)
  {
    float percent = brush.strength * 100.0F;
    ImGui::SetNextItemWidth(120.0F);
    if (ImGui::SliderFloat("Mask strength", &percent, 0.0F, 100.0F, "%.0f%%"))
    {
      brush.strength = percent / 100.0F;
    }
    ImGui::SetItemTooltip("How much of the snow the brush keeps off: all of it at 100%%. With half, it takes\n"
                          "twice as deep a snow to turn these pixels white, and some of them stay bare.");
  }

  ImGui::Checkbox("Pick similar colours", &brush.picking);
  ImGui::SetItemTooltip("Click a pixel to paint the pixels of the same colour rather than with the\n"
                        "brush. What is one thing in a sheet is mostly a palette of its own, so this\n"
                        "takes nearly all of it. Right-click to take it back again.");
  ImGui::SameLine();
  ImGui::BeginDisabled(!brush.picking);
  ImGui::SetNextItemWidth(120.0F);
  ImGui::SliderFloat("Tolerance", &brush.tolerance, 0.0F, 0.6F, "%.2f");
  ImGui::SameLine();
  ImGui::Checkbox("Touching only", &brush.contiguous);
  ImGui::SetItemTooltip("Take only the splash of colour the click lands in, rather than every\n"
                        "pixel of that colour wherever it is. It flows across the edges of tiles,\n"
                        "since a thing drawn over several carries on through them, but not into\n"
                        "any that are not being worked on.");
  ImGui::EndDisabled();
}

void split_window(App& app)
{
  if (!app.split.open)
  {
    return;
  }
  ImGui::SetNextWindowSize(ImVec2{620, 560}, ImGuiCond_FirstUseEver);
  if (!ImGui::Begin("Split ground", &app.split.open))
  {
    ImGui::End();
    return;
  }
  if (skip_while_busy(app))
  {
    return;
  }
  bool& sprites = app.sprite_split.chosen;
  if (ImGui::RadioButton("Tiles", !sprites))
  {
    sprites = false;
  }
  ImGui::SetItemTooltip("Work on tiles taken from the palette.");
  ImGui::SameLine();
  if (ImGui::RadioButton("Sprites", sprites))
  {
    sprites = true;
  }
  ImGui::SetItemTooltip("Work on the animations of a sprite sheet. What is painted on the tiles stays.\n"
                        "Where snow stays on sprites has a window of its own, View > Sprite snow masks.");
  ImGui::Separator();
  if (sprites)
  {
    sprite_split_section(app);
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
  const bool ground = app.split.mode == SplitMode::kGround;
  if (ImGui::RadioButton("Cut the ground out", ground))
  {
    set_split_mode(app, SplitMode::kGround);
  }
  ImGui::SetItemTooltip("Paint the flat ground in the tiles, to be drawn under the characters.\n"
                        "Changing between the two starts what is painted here afresh.");
  ImGui::SameLine();
  if (ImGui::RadioButton("Snow masks", !ground))
  {
    set_split_mode(app, SplitMode::kAccumulation);
  }
  ImGui::SetItemTooltip("Paint where on the tiles snow does not stay, or only some of it.\n"
                        "Changing between the two starts what is painted here afresh.");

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
  // Two different undos, and conflating them was a trap: wanting the mask back is the common one,
  // and it must not cost the working set
  if (ImGui::Button("Erase the mask"))
  {
    clear_split_mask(app);
  }
  ImGui::SetItemTooltip(
    app.split.mode == SplitMode::kGround
      ? "Unpaint every tile here, keeping the tiles themselves."
      : "Unpaint every tile here, which gives all of the snow back, keeping the tiles themselves.");
  ImGui::SameLine();
  if (ImGui::Button("Drop the tiles"))
  {
    clear_split(app);
  }
  ImGui::SetItemTooltip("Let go of the working set and its mask.");
  ImGui::EndDisabled();
  ImGui::SameLine();
  info_button(
    "split",
    app.split.mode == SplitMode::kAccumulation
      ? "Say where on a tile snow stays: on the ledge of a cliff and not down its face, less of it under a bush. The "
        "game lies its snow over the ground as deep as the weather has made it, and these masks only take some "
        "away.\n\n"
        "Select tiles in the palette and take them here, then paint where the snow is to be kept off. Where nothing "
        "is painted all of it stays, and at full strength none does. Left-drag paints, right-drag takes the paint "
        "away again, and \"Pick similar colours\" does either to the pixels of the colour clicked, which is how to "
        "mask a rock face in one go.\n\n"
        "Writing them adds the masks to the atlas as tiles of their own, in new rows, so no existing tile moves, "
        "and hides those from the palette. Tiles with the same mask share one. See the result with View > Full snow."
      : "Cut the flat ground out of a tile -- the skirt around a tree's base, a doorstep, a shadow -- into a tile of "
        "its own, so a game can draw it under the characters walking on it while the rest of the tile still sorts "
        "among them.\n\n"
        "Select tiles in the palette and take them here, then paint over their ground: left-drag paints it, "
        "right-drag takes it away, and \"Pick similar colours\" takes the pixels of the colour clicked. Splitting "
        "appends "
        "the ground tiles to the atlas as new rows, so no existing tile moves.");

  if (app.split.count == 0)
  {
    ImGui::TextDisabled("No tiles taken yet.");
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

  mask_brush_controls(app.split, app.split.mode);

  ImGui::TextDisabled("%zu tile(s)", app.split.count);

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
          const std::uint8_t value = m[static_cast<std::size_t>(py) * tw + px];
          const ImU32 color = split_tint(app.split.mode, value);
          if ((color & IM_COL32_A_MASK) == 0)
          {
            continue;
          }
          const ImVec2 q0{p0.x + px * zoom, p0.y + py * zoom};
          draw->AddRectFilled(q0, ImVec2{q0.x + zoom, q0.y + zoom}, color);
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
    masked += is_painted(app, i) ? 1 : 0;
  }
  if (app.split.mode == SplitMode::kAccumulation)
  {
    ImGui::Text("%zu of %zu tile(s) painted; the others keep all of the snow.", masked, app.split.count);
    ImGui::BeginDisabled(app.job.index() != 0);
    if (ImGui::Button("Write the masks"))
    {
      write_accumulation_masks(app);
    }
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Write a new atlas with these masks in it as tiles of their own, and point the\n"
                          "tiles at them. One with nothing painted on it has its mask taken away.");
    ImGui::End();
    return;
  }
  // Taking the selection creates nothing; the split does. Saying where the tiles will land, before
  // the button is pressed, is the difference between a tool you can predict and one you try
  if (masked == 0)
  {
    ImGui::Text("%zu tile(s) taken, none painted yet.", app.split.count);
  }
  else
  {
    const Extents grid = slice_grid(ts.slice, atlas.width, atlas.height);
    const auto first = static_cast<std::size_t>(grid.count());
    const int added_rows = (grid.width > 0) ? static_cast<int>((masked + grid.width - 1) / grid.width) : 0;
    ImGui::Text(
      "%zu of %zu tile(s) painted -> tiles %zu..%zu, in %d new row(s) at the bottom of the atlas "
      "(%dx%d -> %dx%d).",
      masked,
      app.split.count,
      first,
      first + masked - 1,
      added_rows,
      atlas.width,
      atlas.height,
      atlas.width,
      atlas.height + added_rows * (ts.slice.tile_height + ts.slice.spacing_y));
    ImGui::SetItemTooltip("Appending rows leaves every existing tile where it is, so no level that\n"
                          "already names these tiles has to be rewritten.");
  }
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
  const std::string_view image = ts.image.view();
  const bool ours = image.ends_with("-split.png") or image.ends_with("-masks.png");
  Path out;
  derived_atlas(app, ts.image, "-split", ours, &ts, out);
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

void write_accumulation_masks(App& app)
{
  project::Project& pr = *app.project;
  if (app.split.count == 0 or app.split.tileset >= pr.tilesets.size() or app.split.mode != SplitMode::kAccumulation)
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
  // The art the project was given is kept, as a split keeps it. In an atlas of the editor's own every tile
  // that is not a mask comes out as it went in, so that is written over
  Path out;
  derived_atlas(app, ts.image, "-masks", is_derived_atlas(ts.image.view()), &ts, out);
  Path resolved;
  if (const Status s = project::resolve(pr.root.view(), out.view(), resolved); !s.ok)
  {
    report(app, s);
    return;
  }
  if (auto* job = prepare_job<AccumulationMasksJob>(app); job != nullptr)
  {
    job->tileset = &ts;
    job->source = atlas;
    job->tiles = app.split.tiles.data();
    job->amounts = app.split.mask;
    job->tile_count = app.split.count;
    job->path = resolved;
    start_job(app);
  }
}

}  // namespace lvl::editor
