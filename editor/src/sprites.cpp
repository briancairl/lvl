/**
 * @copyright 2026-present Brian Cairl
 *
 * @file sprites.cpp
 *
 * The Sprite sheets window: cutting named frame sequences out of a sprite atlas.
 *
 * It writes gft's own sprite file (level/sprite.hpp), so what is authored here is what the game
 * loads with nothing in between. A sequence's name is global to the game, which is why the window
 * says when two sheets claim one.
 *
 * It is a window of its own, as the Tile groups window is, because the atlas view, the sequence
 * list, the selected sequence's frame groups and the playback together grow taller than a panel
 * can spare -- and because an atlas is looked at zoomed and scrolled, which wants the whole width.
 *
 * The atlas is kept decoded in an arena of its own (Memory::sprites), loaded on demand: a sprite
 * atlas is as big as a tileset's and nothing draws from one unless this window or the animation
 * window is open.
 */

// C++ Standard Library
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <utility>

// ImGui
#include <imgui.h>

// LVL
#include "internal.hpp"
#include "lvl/core/logging.hpp"
#include "lvl/level/sprite_ground.hpp"
#include "lvl/project/paths.hpp"

namespace lvl::editor
{
namespace
{

using namespace level;

constexpr ImVec4 kBad{1.0F, 0.45F, 0.4F, 1.0F};

/**
 * @brief The colours a named thing is drawn and boxed in
 *
 * A fixed set rather than a hue off the hash: eight chosen to be told apart at the size of a tile,
 * and none of them the selection's yellow, which is drawn over the same art.
 */
constexpr std::array<ImU32, 8> kNameColors = {
  IM_COL32(90, 200, 255, 255),
  IM_COL32(255, 120, 190, 255),
  IM_COL32(120, 230, 140, 255),
  IM_COL32(255, 140, 90, 255),
  IM_COL32(180, 150, 255, 255),
  IM_COL32(90, 220, 215, 255),
  IM_COL32(230, 130, 255, 255),
  IM_COL32(150, 190, 90, 255)};

/// Which frame of <code>sequence</code> the preview is showing, from the clock the window keeps
std::size_t preview_frame(const SpriteWindow& w, std::size_t total)
{
  if (total == 0)
  {
    return 0;
  }
  if (!w.playing)
  {
    return std::min(w.frame, total - 1);
  }
  return static_cast<std::size_t>(w.elapsed * std::max(w.fps, 0.1F)) % total;
}

/// The most a motion can be filled in with: ten seconds of it at the preview's own rate
constexpr int kMaxMotionFrames = 120;

/// The sheet the window is on, or nullptr when the project has none
SpriteSheet* open_sheet(App& app)
{
  project::Project& pr = *app.project;
  if (pr.sprites.empty())
  {
    return nullptr;
  }
  app.sprite.sheet = std::min(app.sprite.sheet, pr.sprites.size() - 1);
  return &pr.sprites[app.sprite.sheet];
}

/// The group of the selected sequence that is waiting for a rectangle to be drawn, or nullptr for none
FrameGroup* redrawn_group(App& app, SpriteSheet& sheet)
{
  const SpriteWindow& w = app.sprite;
  if (w.redrawing.empty() or w.sequence >= sheet.sequences.size())
  {
    return nullptr;
  }
  const SpriteSequence& sequence = sheet.sequences[w.sequence];
  const std::size_t at = sequence.first + w.redrawing_group;
  const bool there = w.redrawing_group < sequence.count and at < sheet.groups.size();
  return (sequence.name == w.redrawing and there) ? &sheet.groups[at] : nullptr;
}

/**
 * @brief Dragging out a rectangle on the atlas, whose item was the last one submitted, and what was drawn
 *
 * It is held in pixels of the atlas, so scrolling and zooming under it do not move it.
 */
void draw_rect_on_atlas(App& app, SpriteSheet& sheet, const ImVec2& origin)
{
  SpriteWindow& w = app.sprite;
  const ImGuiIO& io = ImGui::GetIO();
  const int x = static_cast<int>(std::floor((io.MousePos.x - origin.x) / w.zoom));
  const int y = static_cast<int>(std::floor((io.MousePos.y - origin.y) / w.zoom));
  if (ImGui::IsItemActivated())
  {
    w.dragging = true;
    w.drag_x = x;
    w.drag_y = y;
  }
  const ImVec2 clicked = io.MouseClickedPos[ImGuiMouseButton_Left];
  const float moved = std::hypot(io.MousePos.x - clicked.x, io.MousePos.y - clicked.y);
  const bool far_enough = moved >= io.MouseDragThreshold;
  const PixelRect dragged = dragged_rect(w.drag_x, w.drag_y, x, y, sheet.image_width, sheet.image_height);
  if (w.dragging and !ImGui::IsItemActive())
  {
    w.dragging = false;
    // Anything else that ends it, such as Escape, is not finishing it
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Left))
    {
      if (far_enough)
      {
        take_drawn_rect(app, dragged);
      }
      else
      {
        w.drawn = PixelRect{};
      }
    }
  }

  const FrameGroup* const group = redrawn_group(app, sheet);
  const bool dragging = w.dragging and far_enough;
  const PixelRect& area = dragging ? dragged : w.drawn;
  int rows = w.new_rows;
  int cols = w.new_cols;
  if (dragging and group != nullptr)
  {
    const bool grid = group->layout == FrameLayout::kGrid;
    rows = grid ? group->rows : 1;
    cols = grid ? group->cols : 1;
  }
  const PixelRect frame = lattice_frame(area, rows, cols, sheet.image_width, sheet.image_height);
  if (!frame.empty())
  {
    // White over black, to be seen on any art and taken for no sequence's colour
    ImDrawList* const draw = ImGui::GetWindowDrawList();
    const auto at = [&](int px, int py) {
      return ImVec2{origin.x + static_cast<float>(px) * w.zoom, origin.y + static_cast<float>(py) * w.zoom};
    };
    const ImVec2 p0 = at(frame.x, frame.y);
    const ImVec2 p1 = at(frame.x + frame.w * cols, frame.y + frame.h * rows);
    draw->AddRectFilled(p0, p1, IM_COL32(255, 255, 255, 36));
    for (const auto& [color, thickness] : {std::pair{IM_COL32(0, 0, 0, 200), 3.0F}, {IM_COL32_WHITE, 1.0F}})
    {
      for (int c = 1; c < cols; ++c)
      {
        draw->AddLine(
          at(frame.x + frame.w * c, frame.y), ImVec2{at(frame.x + frame.w * c, 0).x, p1.y}, color, thickness);
      }
      for (int r = 1; r < rows; ++r)
      {
        draw->AddLine(
          at(frame.x, frame.y + frame.h * r), ImVec2{p1.x, at(0, frame.y + frame.h * r).y}, color, thickness);
      }
      draw->AddRect(p0, p1, color, 0.0F, 0, thickness);
    }
  }

  if (dragging)
  {
    ImGui::SetTooltip("%d, %d\n%d x %d frame(s) of %dx%d", frame.x, frame.y, rows, cols, frame.w, frame.h);
  }
  else if (ImGui::IsItemHovered())
  {
    ImGui::SetTooltip(
      "%d, %d%s",
      x,
      y,
      (group == nullptr) ? "" : format<128>("\nDrag to draw the frames of '%s'", w.redrawing.c_str()));
  }
}

/// Scrolls the atlas, drawn from <code>origin</code>, to the selected frame when that is another than it was
void show_selected_frame(SpriteWindow& w, const SpriteSheet& sheet, const ImVec2& origin)
{
  if (w.sequence >= sheet.sequences.size())
  {
    return;
  }
  const SpriteSequence& sequence = sheet.sequences[w.sequence];
  // The one selected and not the one playing, which would have the atlas jump about
  SpriteFrame frame;
  if (
    (w.shown_sheet == sheet.name and w.shown_sequence == sequence.name and w.shown_frame == w.frame) or
    !sequence_frame(sheet, sequence, w.frame, frame))
  {
    return;
  }
  const PixelRect& r = frame.rect;
  const ImVec2 from{origin.x + static_cast<float>(r.x) * w.zoom, origin.y + static_cast<float>(r.y) * w.zoom};
  const ImVec2 to{from.x + static_cast<float>(r.w) * w.zoom, from.y + static_cast<float>(r.h) * w.zoom};
  if (scroll_into_view(from, to))
  {
    w.shown_sheet = sheet.name;
    w.shown_sequence = sequence.name;
    w.shown_frame = w.frame;
  }
}

/// Whether the mask for the snow that a sheet names, if any, is there and is one the game would take
Status check_mask(App& app, const SpriteSheet& sheet)
{
  if (sheet.accumulation_mask.empty())
  {
    return Status::okay();
  }
  Path absolute;
  image::Info info;
  Status s = project::resolve(app.project->root.view(), sheet.accumulation_mask.view(), absolute);
  if (s.ok)
  {
    s = image::probe(absolute.c_str(), app.memory.frame, info);
  }
  if (s.ok and (info.width != sheet.image_width or info.height != sheet.image_height))
  {
    s = Status::error(
      "The snow mask is %dx%d and the atlas it is for %dx%d. The game will refuse to load it.",
      info.width,
      info.height,
      sheet.image_width,
      sheet.image_height);
  }
  return s;
}

/// The sheet combo, shared by this window and the animation window's thumbnails
void sheet_combo(App& app)
{
  project::Project& pr = *app.project;
  const char* current = pr.sprites.empty() ? "(none)" : pr.sprites[app.sprite.sheet].name.c_str();
  ImGui::SetNextItemWidth(200.0F);
  if (ImGui::BeginCombo("Sheet", current))
  {
    for (std::size_t i = 0; i < pr.sprites.size(); ++i)
    {
      if (ImGui::Selectable(pr.sprites[i].name.c_str(), i == app.sprite.sheet))
      {
        app.sprite.sheet = i;
        app.sprite.sequence = 0;
        app.sprite.frame = 0;
      }
    }
    ImGui::EndCombo();
  }
}

/// Which image says where on the sheet's sprites snow stays, and what can be done about it
void snow_mask_row(App& app, SpriteSheet& sheet)
{
  ImGui::PushID("snow_mask");
  if (ImGui::Button("Paint..."))
  {
    open_sprite_mask(app);
  }
  ImGui::SetItemTooltip("Paint where on the sprites of this sheet snow stays.");
  ImGui::SameLine();
  if (ImGui::Button("..."))
  {
    open_file_dialog(app, FileAction::kSpriteSnowMask);
  }
  ImGui::SetItemTooltip("Choose an image as big as the atlas: snow stays where it is light and opaque.\n"
                        "One from outside the project is copied in.");
  ImGui::SameLine();
  if (sheet.accumulation_mask.empty())
  {
    ImGui::TextDisabled("No snow mask");
  }
  else
  {
    if (ImGui::Button("Remove"))
    {
      sheet.accumulation_mask.clear();
      app.project_modified = true;
      release_sprite_atlases(app);
    }
    ImGui::SetItemTooltip("Have no snow lie on this sheet's sprites. The image is left where it is.");
    ImGui::SameLine();
    ImGui::Text("Snow mask: %s", sheet.accumulation_mask.c_str());
  }
  ImGui::PopID();
}

/**
 * @brief Where a repeated frame is drawn each time it is shown: a motion to fill in, and each by hand
 *
 * <code>first</code> is the frame of the sequence the group starts at, for the preview to show the one
 * whose number is clicked.
 */
void repeat_fields(App& app, SpriteSheet& sheet, std::size_t g, std::size_t first)
{
  SpriteWindow& w = app.sprite;
  FrameMotion& motion = w.motion;
  int path = static_cast<int>(motion.path);
  ImGui::SetNextItemWidth(90.0F);
  if (ImGui::Combo("Motion", &path, "sway\0hop\0circle\0"))
  {
    motion.path = static_cast<MotionPath>(path);
  }
  ImGui::SetItemTooltip("Sway: to one side, then as far to the other.\n"
                        "Hop: out to one side and back.\n"
                        "Circle: around an ellipse.");
  ImGui::SameLine();
  ImGui::SetNextItemWidth(110.0F);
  ImGui::DragFloat2("x, y", &motion.x, 0.1F, -256.0F, 256.0F, "%.1f");
  ImGui::SetItemTooltip("How far it goes, in the frame's own pixels. Right and down are positive.");
  ImGui::SameLine();
  ImGui::SetNextItemWidth(60.0F);
  ImGui::DragInt("frames", &motion.frames, 0.1F, 1, kMaxMotionFrames, "%d", ImGuiSliderFlags_AlwaysClamp);
  ImGui::SetItemTooltip("How many frames it takes to come back to where it started.");
  ImGui::Checkbox("Whole pixels", &motion.whole);
  ImGui::SetItemTooltip("Round every offset, so that pixel art is not drawn between pixels.");
  ImGui::SameLine();
  if (ImGui::Button("Fill"))
  {
    set_frame_motion(app, g, motion);
  }
  ImGui::SetItemTooltip("Write this motion's offsets in place of the ones below.");

  const std::size_t count = sheet.groups[g].offsets_count;
  const float row = ImGui::GetFrameHeightWithSpacing();
  const float rows = static_cast<float>(std::min<std::size_t>(count, 8));
  ImGui::BeginChild("##offsets", ImVec2{0, rows * row + 12.0F}, ImGuiChildFlags_Borders);
  const std::size_t shown = preview_frame(w, frame_count(sheet, sheet.sequences[w.sequence]));
  // Done after the rows, which it would move under the ones still to be drawn
  std::size_t picked = count;
  OffsetEdit edit = OffsetEdit::kRemove;
  const auto button = [&](bool pressed, std::size_t i, OffsetEdit what, const char* tooltip) {
    ImGui::SetItemTooltip("%s", tooltip);
    ImGui::SameLine();
    if (pressed)
    {
      picked = i;
      edit = what;
    }
  };
  for (std::size_t i = 0; i < count; ++i)
  {
    ImGui::PushID(static_cast<int>(i));
    ImGui::BeginDisabled(count == 1);
    if (delete_button("Remove this frame"))
    {
      picked = i;
      edit = OffsetEdit::kRemove;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(i == 0);
    button(ImGui::ArrowButton("##earlier", ImGuiDir_Up), i, OffsetEdit::kEarlier, "Show it earlier");
    ImGui::EndDisabled();
    ImGui::BeginDisabled(i + 1 == count);
    button(ImGui::ArrowButton("##later", ImGuiDir_Down), i, OffsetEdit::kLater, "Show it later");
    ImGui::EndDisabled();
    button(ImGui::Button("+"), i, OffsetEdit::kDuplicate, "Show it once more, straight after");
    if (ImGui::Selectable(format<16>("%zu", first + i), first + i == shown, 0, ImVec2{28.0F, 0.0F}))
    {
      w.playing = false;
      w.frame = first + i;
    }
    ImGui::SetItemTooltip("Show this frame in the preview");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(150.0F);
    if (ImGui::DragFloat2("##offset", &sheet.offsets[sheet.groups[g].offsets_first + i].x, 0.1F, 0.0F, 0.0F, "%.2f"))
    {
      app.project_modified = true;
    }
    ImGui::SetItemTooltip("How far right and down of where the object stands it is drawn, in the frame's own pixels.");
    ImGui::PopID();
  }
  ImGui::EndChild();
  if (picked < count)
  {
    edit_frame_offset(app, g, picked, edit);
  }
}

/// The frame groups of the selected sequence, one collapsible row each
void sequence_groups(App& app, SpriteSheet& sheet, std::size_t index)
{
  SpriteSequence& sequence = sheet.sequences[index];
  const std::size_t last = std::min<std::size_t>(sequence.first + sequence.count, sheet.groups.size());
  std::size_t next_frame = 0;
  for (std::size_t g = std::min<std::size_t>(sequence.first, sheet.groups.size()); g < last; ++g)
  {
    FrameGroup& group = sheet.groups[g];
    ImGui::PushID(static_cast<int>(g));
    const std::size_t n = frame_count(group);
    const std::size_t first_frame = next_frame;
    next_frame += n;
    const char* kind = (group.layout == FrameLayout::kGrid) ? "grid"
      : (group.layout == FrameLayout::kRepeat)              ? "repeat"
                                                            : "single";
    if (ImGui::TreeNodeEx(
          format<64>("Group %zu: %s, %zu frame(s)", g - sequence.first, kind, n),
          (g == sequence.first) ? ImGuiTreeNodeFlags_DefaultOpen : 0))
    {
      bool changed = false;
      int layout = static_cast<int>(group.layout);
      ImGui::SetNextItemWidth(120.0F);
      if (ImGui::Combo("Layout", &layout, "single\0grid\0repeat\0"))
      {
        set_frame_layout(app, g, static_cast<FrameLayout>(layout));
      }
      ImGui::SetItemTooltip("A grid is one lattice of same-sized frames stepping right then down\n"
                            "from the rectangle below -- which is how a walk cycle is cut.\n"
                            "A repeat is that one frame shown again and again, drawn a way off each\n"
                            "time -- which is how a still thing is made to bob, sway or hop. Only the\n"
                            "picture moves: the collision box and the baseline stay where they are.");
      const bool waiting = app.sprite.redrawing == sequence.name and app.sprite.redrawing_group == g - sequence.first;
      if (ImGui::Button(waiting ? "Cancel###draw" : "Draw###draw"))
      {
        if (waiting)
        {
          app.sprite.redrawing.clear();
        }
        else
        {
          redraw_frame_group(app, g);
          // The atlas is above, and may have been scrolled away to get here
          ImGui::SetScrollY(0.0F);
        }
      }
      ImGui::SetItemTooltip("Draw it instead: drag a rectangle over the atlas. For a grid that is all of its\n"
                            "frames together, which it is then cut into by its rows and columns.");
      ImGui::SameLine();
      int rect[4] = {group.rect.x, group.rect.y, group.rect.w, group.rect.h};
      ImGui::SetNextItemWidth(220.0F);
      if (ImGui::DragInt4("Frame (x, y, w, h)", rect, 1.0F, 0, 1 << 15))
      {
        set_group_rect(group, PixelRect{rect[0], rect[1], rect[2], rect[3]});
        changed = true;
      }
      int aabb[4] = {group.aabb.x, group.aabb.y, group.aabb.w, group.aabb.h};
      ImGui::SetNextItemWidth(220.0F);
      if (ImGui::DragInt4("Box (x, y, w, h)", aabb, 1.0F, -(1 << 15), 1 << 15))
      {
        group.aabb = PixelRect{aabb[0], aabb[1], aabb[2], aabb[3]};
        changed = true;
      }
      ImGui::SetItemTooltip("The collision box, in pixels from the frame's own top-left corner.\n"
                            "gft re-centres it on the frame when it loads.");
      changed = ImGui::Checkbox("Ground", &group.has_beneath) or changed;
      ImGui::SetItemTooltip("The ground that was cut out of these frames (View > Split ground), which a game\n"
                            "draws beneath its characters. It is as big as the frames and laid out as they\n"
                            "are, so this is where on the atlas the first one's is.");
      if (group.has_beneath)
      {
        ImGui::SameLine();
        int at[2] = {group.beneath_x, group.beneath_y};
        ImGui::SetNextItemWidth(140.0F);
        if (ImGui::DragInt2("x, y##ground", at, 1.0F, 0, 1 << 15))
        {
          group.beneath_x = at[0];
          group.beneath_y = at[1];
          changed = true;
        }
      }
      changed = ImGui::Checkbox("Flip X", &group.flip_x) or changed;
      ImGui::SameLine();
      changed = ImGui::Checkbox("Flip Y", &group.flip_y) or changed;
      if (group.layout == FrameLayout::kGrid)
      {
        int grid[2] = {group.rows, group.cols};
        ImGui::SetNextItemWidth(140.0F);
        if (ImGui::DragInt2("Rows, columns", grid, 0.2F, 1, 256))
        {
          group.rows = static_cast<std::uint16_t>(std::clamp(grid[0], 1, 256));
          group.cols = static_cast<std::uint16_t>(std::clamp(grid[1], 1, 256));
          changed = true;
        }
        int span[2] = {group.start, group.stop};
        ImGui::SetNextItemWidth(140.0F);
        if (ImGui::DragInt2("Start, stop", span, 0.2F, 0, 1024))
        {
          group.start = static_cast<std::uint16_t>(std::max(span[0], 0));
          group.stop = static_cast<std::uint16_t>(std::max(span[1], 0));
          changed = true;
        }
        ImGui::SetItemTooltip("Skip this many frames of the lattice, and stop at this one.\n"
                              "Both zero takes the whole lattice.");
      }
      if (group.layout == FrameLayout::kRepeat)
      {
        repeat_fields(app, sheet, g, first_frame);
      }
      changed = ImGui::Checkbox("Speed", &group.has_speed) or changed;
      ImGui::SetItemTooltip("The linear speed gft moves the object at on every frame of this group.");
      if (group.has_speed)
      {
        ImGui::SameLine();
        ImGui::SetNextItemWidth(100.0F);
        changed = ImGui::DragFloat("##speed", &group.speed, 0.01F) or changed;
      }
      changed = ImGui::Checkbox("Sorting", &group.has_sorting) or changed;
      ImGui::SetItemTooltip("How far the drawn thing reaches around the point it stands at.\n"
                            "gft sorts it against the other objects by y + y_offset_max, so this\n"
                            "is where it meets the ground -- the sprite's y_sort_offset.");
      if (group.has_sorting)
      {
        float sorting[4] = {
          group.sorting.x_offset_min,
          group.sorting.x_offset_max,
          group.sorting.y_offset_min,
          group.sorting.y_offset_max};
        ImGui::SetNextItemWidth(220.0F);
        if (ImGui::DragFloat4("x min/max, y min/max", sorting, 0.5F))
        {
          group.sorting = FrameSorting{sorting[0], sorting[1], sorting[2], sorting[3]};
          changed = true;
        }
      }
      if (group.speeds_count > 0 and group.speeds_first + group.speeds_count <= sheet.speeds.size())
      {
        // A swing moves the character on some of its frames and not others, which is the one thing
        // about a group that is per frame
        ImGui::TextDisabled("Per-frame speeds");
        for (std::size_t s = 0; s < group.speeds_count; ++s)
        {
          if (s % 6 != 0)
          {
            ImGui::SameLine();
          }
          ImGui::SetNextItemWidth(60.0F);
          changed = ImGui::DragFloat(format<16>("##s%zu", s), &sheet.speeds[group.speeds_first + s], 0.01F) or changed;
        }
      }
      if (changed)
      {
        app.project_modified = true;
      }
      ImGui::TreePop();
    }
    ImGui::PopID();
  }
}

}  // namespace

ImU32 name_color(std::string_view name)
{
  // FNV-1a, as the binary chunks use
  std::uint32_t hash = 2166136261U;
  for (const char c : name)
  {
    hash = (hash ^ static_cast<std::uint32_t>(static_cast<std::uint8_t>(c))) * 16777619U;
  }
  return kNameColors[hash % kNameColors.size()];
}

void sprite_frame_image(
  const SpriteAtlas& atlas,
  const SpriteSheet& sheet,
  const SpriteSequence& sequence,
  const SpriteFrame& frame,
  float height,
  std::uint32_t tint)
{
  if (!atlas.texture.valid() or frame.rect.empty())
  {
    ImGui::Dummy(ImVec2{height, height});
    return;
  }
  FrameOffset low;
  FrameOffset high;
  offset_bounds(sheet, sequence, low, high);
  const ImVec2 frame_size{static_cast<float>(frame.rect.w), static_cast<float>(frame.rect.h)};
  const float scale = height / (frame_size.y + high.y - low.y);
  const ImVec2 room{(frame_size.x + high.x - low.x) * scale, height};
  const ImVec2 p0 = ImGui::GetCursorScreenPos();
  ImGui::Dummy(room);
  ImDrawList* const draw = ImGui::GetWindowDrawList();
  checkerboard(draw, p0, ImVec2{p0.x + room.x, p0.y + room.y});
  const ImVec2 at{p0.x + (frame.offset.x - low.x) * scale, p0.y + (frame.offset.y - low.y) * scale};
  const ImVec2 to{at.x + frame_size.x * scale, at.y + frame_size.y * scale};
  // gft's tint is 0xRRGGBBAA, and ImGui's has its channels the other way round
  const ImU32 color = IM_COL32((tint >> 24) & 0xFFU, (tint >> 16) & 0xFFU, (tint >> 8) & 0xFFU, tint & 0xFFU);
  // Whole, with the ground that was cut out of it under it
  for (const PixelRect& part : {frame.beneath, frame.rect})
  {
    if (!part.empty())
    {
      ImVec2 uv0;
      ImVec2 uv1;
      texture_corners(part, frame.flip_x, frame.flip_y, atlas.texture.width, atlas.texture.height, uv0, uv1);
      draw->AddImage(texture_id(atlas.texture), at, to, uv0, uv1, color);
    }
  }
}

void redraw_frame_group(App& app, std::size_t group)
{
  const SpriteSheet* const sheet = open_sheet(app);
  SpriteWindow& w = app.sprite;
  w.redrawing.clear();
  if (sheet == nullptr or w.sequence >= sheet->sequences.size())
  {
    return;
  }
  const SpriteSequence& sequence = sheet->sequences[w.sequence];
  if (group >= sequence.first and group - sequence.first < sequence.count)
  {
    w.redrawing = sequence.name;
    w.redrawing_group = group - sequence.first;
  }
}

bool take_drawn_rect(App& app, const PixelRect& area)
{
  SpriteSheet* const sheet = open_sheet(app);
  if (sheet == nullptr or area.empty())
  {
    return false;
  }
  SpriteWindow& w = app.sprite;
  FrameGroup* const group = redrawn_group(app, *sheet);
  if (group == nullptr)
  {
    w.drawn = area;
    w.drawn_on = sheet->name;
    w.ask_name = true;
    return true;
  }
  const bool grid = group->layout == FrameLayout::kGrid;
  const PixelRect frame =
    lattice_frame(area, grid ? group->rows : 1, grid ? group->cols : 1, sheet->image_width, sheet->image_height);
  if (frame.empty())
  {
    return false;
  }
  if (group->aabb == PixelRect{0, 0, group->rect.w, group->rect.h})
  {
    group->aabb = PixelRect{0, 0, frame.w, frame.h};
  }
  set_group_rect(*group, frame);
  w.redrawing.clear();
  app.project_modified = true;
  return true;
}

bool cut_sequence(App& app)
{
  SpriteSheet* const sheet = open_sheet(app);
  if (sheet == nullptr)
  {
    return false;
  }
  SpriteWindow& w = app.sprite;
  const int rows = std::max(w.new_rows, 1);
  const int cols = std::max(w.new_cols, 1);
  const bool drawn = !w.drawn.empty() and w.drawn_on == sheet->name;
  const PixelRect area = drawn ? w.drawn : PixelRect{0, 0, sheet->image_width, sheet->image_height};
  FrameGroup group;
  group.layout = (rows * cols > 1) ? FrameLayout::kGrid : FrameLayout::kSingle;
  group.rows = static_cast<std::uint16_t>(rows);
  group.cols = static_cast<std::uint16_t>(cols);
  group.rect = lattice_frame(area, rows, cols, sheet->image_width, sheet->image_height);
  // From the frame's own corner, wherever on the atlas that is
  group.aabb = PixelRect{0, 0, group.rect.w, group.rect.h};
  if (group.rect.empty())
  {
    report(app, Status::error("%d x %d frames do not fit on the atlas there", rows, cols));
    return false;
  }
  // The ground may have been cut out of there already, and then it is these frames' too
  adopt_ground(*sheet, group);
  const std::size_t added = set_sequence(*sheet, w.new_sequence.view(), &group, 1);
  if (added == kNoSequence)
  {
    report(app, Status::error("'%s' could not be added to the sheet", w.new_sequence.c_str()));
    return false;
  }
  w.sequence = added;
  w.frame = 0;
  w.new_sequence.clear();
  w.drawn = PixelRect{};
  app.project_modified = true;
  return true;
}

bool set_frame_motion(App& app, std::size_t group, const FrameMotion& motion)
{
  SpriteSheet* const sheet = open_sheet(app);
  if (sheet == nullptr or group >= sheet->groups.size())
  {
    return false;
  }
  FrameMotion filled = motion;
  filled.frames = std::clamp(motion.frames, 1, kMaxMotionFrames);
  std::array<FrameOffset, static_cast<std::size_t>(kMaxMotionFrames)> offsets;
  const auto count = static_cast<std::size_t>(filled.frames);
  for (std::size_t i = 0; i < count; ++i)
  {
    offsets[i] = motion_offset(filled, i);
  }
  if (!set_frame_offsets(*sheet, group, offsets.data(), count))
  {
    report(app, Status::error("a sprite sheet holds at most %zu offsets", kMaxFrameOffsets));
    return false;
  }
  app.project_modified = true;
  return true;
}

bool set_frame_layout(App& app, std::size_t group, FrameLayout layout)
{
  SpriteSheet* const sheet = open_sheet(app);
  if (sheet == nullptr or group >= sheet->groups.size())
  {
    return false;
  }
  FrameGroup& edited = sheet->groups[group];
  if (edited.layout == layout)
  {
    return true;
  }
  if (layout == FrameLayout::kRepeat)
  {
    // A grid that skips some of its lattice starts further along it than its rectangle says
    SpriteSequence alone;
    alone.first = static_cast<std::uint32_t>(group);
    alone.count = 1;
    SpriteFrame first;
    const bool has_first = sequence_frame(*sheet, alone, 0, first);
    if (!set_frame_motion(app, group, app.sprite.motion))
    {
      return false;
    }
    if (has_first)
    {
      edited.rect = first.rect;
      edited.beneath_x = first.beneath.x;
      edited.beneath_y = first.beneath.y;
      edited.start = 0;
      edited.stop = 0;
    }
    return true;
  }
  if (edited.layout == FrameLayout::kRepeat)
  {
    set_frame_offsets(*sheet, group, nullptr, 0);
  }
  edited.layout = layout;
  app.project_modified = true;
  return true;
}

bool edit_frame_offset(App& app, std::size_t group, std::size_t index, OffsetEdit edit)
{
  SpriteSheet* const sheet = open_sheet(app);
  if (sheet == nullptr or group >= sheet->groups.size() or index >= sheet->groups[group].offsets_count)
  {
    return false;
  }
  const FrameGroup& edited = sheet->groups[group];
  const auto first = sheet->offsets.begin() + edited.offsets_first;
  const auto at = static_cast<std::ptrdiff_t>(index);
  if (edit == OffsetEdit::kEarlier or edit == OffsetEdit::kLater)
  {
    const std::ptrdiff_t other = at + (edit == OffsetEdit::kEarlier ? -1 : 1);
    if (other < 0 or other >= static_cast<std::ptrdiff_t>(edited.offsets_count))
    {
      return false;
    }
    std::swap(first[at], first[other]);
    app.project_modified = true;
    return true;
  }
  if (edit == OffsetEdit::kRemove and edited.offsets_count == 1)
  {
    return false;
  }
  memory::Scope scope{app.memory.frame};
  auto offsets = memory::make_vector<FrameOffset>(app.memory.frame);
  offsets.reserve(edited.offsets_count + 1);
  offsets.assign(first, first + static_cast<std::ptrdiff_t>(edited.offsets_count));
  if (edit == OffsetEdit::kDuplicate)
  {
    offsets.insert(offsets.begin() + at, FrameOffset{offsets[index]});
  }
  else
  {
    offsets.erase(offsets.begin() + at);
  }
  if (!set_frame_offsets(*sheet, group, offsets.data(), offsets.size()))
  {
    report(app, Status::error("a sprite sheet holds at most %zu offsets", kMaxFrameOffsets));
    return false;
  }
  app.project_modified = true;
  return true;
}

namespace
{

/// Drops the decoded atlases alone: they are only making room for each other
void drop_atlases(App& app)
{
  for (SpriteAtlas& slot : app.sprite_atlases)
  {
    slot.sheet = static_cast<std::size_t>(-1);
    slot.image = image::Image{};
    slot.status = Status::okay();
  }
  memory::clear(app.memory.sprites);
}

}  // namespace

SpriteAtlas* sprite_atlas(App& app, std::size_t sheet)
{
  project::Project& pr = *app.project;
  if (sheet >= pr.sprites.size())
  {
    return nullptr;
  }
  for (SpriteAtlas& slot : app.sprite_atlases)
  {
    if (slot.sheet == sheet)
    {
      return &slot;
    }
  }
  SpriteAtlas* free_slot = nullptr;
  for (SpriteAtlas& slot : app.sprite_atlases)
  {
    if (slot.sheet == static_cast<std::size_t>(-1))
    {
      free_slot = &slot;
      break;
    }
  }
  if (free_slot == nullptr)
  {
    // Every slot taken: start again with only what is being looked at. A bump arena cannot free one
    // atlas out of the middle, and a sprite atlas is never on a hot path.
    drop_atlases(app);
    free_slot = &app.sprite_atlases[0];
  }
  SpriteSheet& s = pr.sprites[sheet];
  free_slot->sheet = sheet;
  free_slot->image = image::Image{};
  free_slot->mask = Status::okay();
  if (s.atlas.empty())
  {
    free_slot->status = Status::error("the sheet names no atlas image");
    return free_slot;
  }
  Path absolute;
  Status status = project::resolve(pr.root.view(), s.atlas.view(), absolute);
  if (status.ok)
  {
    status = image::load(absolute.c_str(), app.memory.sprites, free_slot->image);
  }
  if (!status.ok and app.memory.sprites.utilized > 0)
  {
    // It may simply not fit beside the atlases already there; clearing costs only a re-decode
    drop_atlases(app);
    free_slot = &app.sprite_atlases[0];
    free_slot->sheet = sheet;
    status = image::load(absolute.c_str(), app.memory.sprites, free_slot->image);
  }
  free_slot->status = status;
  if (status.ok)
  {
    upload(free_slot->texture, free_slot->image);
    s.image_width = free_slot->image.width;
    s.image_height = free_slot->image.height;
    free_slot->mask = check_mask(app, s);
  }
  else
  {
    free_slot->image = image::Image{};
    LVL_LOG_WARN() << "Sprite atlas '" << s.atlas.c_str() << "': " << status.message.c_str();
  }
  return free_slot;
}

void checkerboard(ImDrawList* draw, const ImVec2& p0, const ImVec2& p1)
{
  for (float y = p0.y; y < p1.y; y += 8.0F)
  {
    for (float x = p0.x; x < p1.x; x += 8.0F)
    {
      const bool even = (static_cast<int>((x - p0.x) / 8.0F) + static_cast<int>((y - p0.y) / 8.0F)) % 2 == 0;
      draw->AddRectFilled(
        ImVec2{x, y},
        ImVec2{std::min(x + 8.0F, p1.x), std::min(y + 8.0F, p1.y)},
        even ? IM_COL32(60, 60, 66, 255) : IM_COL32(44, 44, 50, 255));
    }
  }
}

void release_sprite_atlases(App& app)
{
  drop_atlases(app);
  // Whatever made the images stale made what the map draws from them stale too
  release_sprite_textures(app);
}

/**
 * @brief Renames a sequence of the open sheet, carrying every reference to it along
 *
 * The model does the work (`project::rename_sequence`): a sequence is addressed by name from every
 * animation binding and weather effect, so a rename that left them naming the old name would be a
 * delete in all but name. This is only the editor's half -- reporting a refusal, marking the
 * project, and saying how much followed, since the bindings that moved are in another window.
 */
bool rename_sequence(App& app, const std::size_t sequence, const std::string_view name)
{
  project::Project& p = *app.project;
  if (app.sprite.sheet >= p.sprites.size())
  {
    return false;
  }
  const Name was = (sequence < p.sprites[app.sprite.sheet].sequences.size())
    ? p.sprites[app.sprite.sheet].sequences[sequence].name
    : Name{};
  std::size_t rebound = 0;
  if (const Status renamed = project::rename_sequence(p, app.sprite.sheet, sequence, name, &rebound); !renamed.ok)
  {
    report(app, renamed);
    return false;
  }
  if (rebound > 0)
  {
    LVL_LOG_INFO() << "Renamed sequence to '" << name << "'; " << rebound << " reference(s) to it followed";
  }
  // Held by name in the Boxes and baselines window too
  if (is_ticked(app, was.view()))
  {
    tick_sequence(app, was.view(), false);
    tick_sequence(app, name, true);
  }
  app.project_modified = true;
  return true;
}

void sprite_window(App& app)
{
  if (!app.sprite.open)
  {
    return;
  }
  if (!ImGui::Begin("Sprite sheets", &app.sprite.open))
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
  SpriteWindow& w = app.sprite;

  sheet_combo(app);
  ImGui::SameLine();
  if (ImGui::Button("New sheet..."))
  {
    ImGui::OpenPopup("New sprite sheet");
  }
  ImGui::SameLine();
  if (ImGui::Button("Import..."))
  {
    open_file_dialog(app, FileAction::kLoadSpriteSheet);
  }
  ImGui::SetItemTooltip("Read a gft sprite file into the project.");
  ImGui::SameLine();
  ImGui::BeginDisabled(pr.sprites.empty());
  if (ImGui::Button("Export..."))
  {
    open_file_dialog(app, FileAction::kSaveSpriteSheet);
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  info_button(
    "sprite_sheets",
    "A sprite sheet is named frame sequences cut out of an atlas, written in gft's own format: what a character "
    "walking or a sword swinging is drawn from. Every sequence's frames are boxed on the atlas in a colour of "
    "its own, the selected one in yellow.\n\n"
    "Drag over the atlas to draw where a new sequence is cut from, all of its frames together. The rows and "
    "columns beside its name say what that is cut into; then type the name and press Enter. A click takes the "
    "rectangle away. \"Draw\" beside a frame's numbers has the next rectangle be that frame instead.\n\n"
    "A sequence name is global to the game, so two sheets defining one name is reported here. A sheet is named "
    "after its file.");

  if (ImGui::BeginPopupModal("New sprite sheet", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
  {
    ImGui::TextDisabled("Named after the file it will be written to.");
    input_text("Name", w.new_sequence);
    const bool taken = project::find_sprite_sheet(pr, w.new_sequence.view()) != project::kNoSpriteSheet;
    if (taken)
    {
      ImGui::TextColored(kBad, "The project already has a sheet of that name.");
    }
    ImGui::BeginDisabled(w.new_sequence.empty() or taken);
    if (ImGui::Button("Add") or (!w.new_sequence.empty() and !taken and ImGui::IsKeyPressed(ImGuiKey_Enter)))
    {
      const std::size_t added = project::add_sprite_sheet(pr, w.new_sequence.view());
      if (added == project::kNoSpriteSheet)
      {
        report(app, Status::error("the project already holds %zu sprite sheets", project::kMaxSpriteSheets));
      }
      else
      {
        w.sheet = added;
        w.sequence = 0;
        app.project_modified = true;
      }
      w.new_sequence.clear();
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

  SpriteSheet* sheet_ptr = open_sheet(app);
  if (sheet_ptr == nullptr)
  {
    ImGui::TextDisabled("The project has no sprite sheets yet.");
    ImGui::End();
    return;
  }
  SpriteSheet& sheet = *sheet_ptr;

  // A sequence name is global to the game -- gft keys one cache on it for the whole scene -- so two
  // sheets claiming one is an assert there rather than a warning
  if (std::size_t second = project::kNoSpriteSheet; !project::duplicate_sequence(pr, &second).empty())
  {
    ImGui::TextColored(
      kBad,
      "'%s' is defined by two sheets ('%s' repeats it). The game will refuse to load them.",
      project::duplicate_sequence(pr).c_str(),
      pr.sprites[second].name.c_str());
  }

  ImGui::SetNextItemWidth(-120.0F);
  if (input_text("Atlas", sheet.atlas))
  {
    app.project_modified = true;
  }
  ImGui::SameLine();
  if (ImGui::Button("..."))
  {
    app.sprite.sheet = w.sheet;
    open_file_dialog(app, FileAction::kSpriteAtlas);
  }
  ImGui::SetItemTooltip("Choose the atlas image. One from outside the project is copied in.");

  SpriteAtlas* atlas = sprite_atlas(app, w.sheet);
  if (atlas == nullptr or !atlas->status.ok)
  {
    ImGui::TextColored(kBad, "%s", (atlas == nullptr) ? "no atlas" : atlas->status.message.c_str());
  }

  snow_mask_row(app, sheet);
  if (ImGui::Button("Split ground..."))
  {
    open_sprite_split(app);
  }
  ImGui::SetItemTooltip("Cut the flat ground out of these sprites -- the grass a tree stands on, a shadow --\n"
                        "so a game can draw it under its characters.");
  if (atlas != nullptr and !atlas->mask.ok)
  {
    ImGui::TextColored(kBad, "%s", atlas->mask.message.c_str());
  }

  ImGui::SetNextItemWidth(120.0F);
  ImGui::SliderFloat("Zoom", &w.zoom, 0.25F, 8.0F, "%.2fx");
  ImGui::SameLine();
  ImGui::Checkbox("Box the sequences", &w.show_sequences);
  ImGui::SetItemTooltip("Outline every sequence's frames on the atlas, each in a colour of its own,\n"
                        "so which of the sheet is spoken for can be read at a glance.");
  ImGui::SameLine();
  ImGui::Checkbox("Box and baseline", &w.show_aabb);
  ImGui::SetItemTooltip("Draw the selected frame's collision box, and a line where its sorting\n"
                        "says it meets the ground.");

  // ----------------------------------------------------------------------------------------------
  // The atlas
  // ----------------------------------------------------------------------------------------------
  if (redrawn_group(app, sheet) == nullptr)
  {
    w.redrawing.clear();
  }
  if (w.drawn_on != sheet.name)
  {
    w.drawn = PixelRect{};
  }
  // An Escape that ends typing, or closes a prompt, is only for that
  if (
    ImGui::IsKeyPressed(ImGuiKey_Escape, false) and !ImGui::GetIO().WantTextInput and
    ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) and
    !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
  {
    w.dragging = false;
    w.drawn = PixelRect{};
    w.redrawing.clear();
  }
  const float atlas_height = std::max(160.0F, ImGui::GetContentRegionAvail().y * 0.45F);
  ImGui::BeginChild(
    "##atlas",
    ImVec2{0, atlas_height},
    ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeY,
    ImGuiWindowFlags_HorizontalScrollbar);
  if (atlas != nullptr and atlas->texture.valid())
  {
    const float iw = static_cast<float>(atlas->texture.width) * w.zoom;
    const float ih = static_cast<float>(atlas->texture.height) * w.zoom;
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##canvas", ImVec2{iw, ih});
    ImDrawList* draw = ImGui::GetWindowDrawList();
    checkerboard(draw, p0, ImVec2{p0.x + iw, p0.y + ih});
    draw->AddImage(texture_id(atlas->texture), p0, ImVec2{p0.x + iw, p0.y + ih});

    const auto box = [&](const PixelRect& r, ImU32 color, float thickness) {
      draw->AddRect(
        ImVec2{p0.x + static_cast<float>(r.x) * w.zoom, p0.y + static_cast<float>(r.y) * w.zoom},
        ImVec2{p0.x + static_cast<float>(r.x + r.w) * w.zoom, p0.y + static_cast<float>(r.y + r.h) * w.zoom},
        color,
        0.0F,
        0,
        thickness);
    };

    if (w.show_sequences)
    {
      for (std::size_t i = 0; i < sheet.sequences.size(); ++i)
      {
        const ImU32 color = name_color(sheet.sequences[i].name.view());
        const std::size_t total = frame_count(sheet, sheet.sequences[i]);
        for (std::size_t f = 0; f < total; ++f)
        {
          SpriteFrame frame;
          if (sequence_frame(sheet, sheet.sequences[i], f, frame))
          {
            box(frame.rect, color, (i == w.sequence) ? 2.0F : 1.0F);
          }
        }
      }
    }
    // The selected frame on top of the rest, with the two things only the game would otherwise show
    if (w.sequence < sheet.sequences.size())
    {
      const std::size_t total = frame_count(sheet, sheet.sequences[w.sequence]);
      SpriteFrame frame;
      if (sequence_frame(sheet, sheet.sequences[w.sequence], preview_frame(w, total), frame))
      {
        box(frame.rect, IM_COL32(255, 225, 90, 255), 2.0F);
        if (!frame.beneath.empty())
        {
          box(frame.beneath, kSplitPartTint, 2.0F);
        }
        if (w.show_aabb)
        {
          if (!frame.aabb.empty())
          {
            box(
              PixelRect{frame.rect.x + frame.aabb.x, frame.rect.y + frame.aabb.y, frame.aabb.w, frame.aabb.h},
              IM_COL32(255, 90, 90, 255),
              1.0F);
          }
          const FrameGroup& group = sheet.groups[std::min<std::size_t>(frame.group, sheet.groups.size() - 1)];
          if (group.has_sorting)
          {
            // gft sorts by the object's y plus y_offset_max, measured from the frame's centre
            const float baseline =
              static_cast<float>(frame.rect.y) + static_cast<float>(frame.rect.h) * 0.5F + group.sorting.y_offset_max;
            draw->AddLine(
              ImVec2{p0.x + static_cast<float>(frame.rect.x) * w.zoom, p0.y + baseline * w.zoom},
              ImVec2{p0.x + static_cast<float>(frame.rect.x + frame.rect.w) * w.zoom, p0.y + baseline * w.zoom},
              IM_COL32(120, 220, 255, 255),
              1.0F);
          }
        }
      }
    }
    draw_rect_on_atlas(app, sheet, p0);
    show_selected_frame(w, sheet, p0);
  }
  else
  {
    ImGui::TextDisabled("No atlas to draw.");
  }
  ImGui::EndChild();

  // ----------------------------------------------------------------------------------------------
  // The sequences
  // ----------------------------------------------------------------------------------------------
  ImGui::TextDisabled("%zu sequence(s), %zu frame group(s)", sheet.sequences.size(), sheet.groups.size());
  ImGui::SetNextItemWidth(120.0F);
  if (w.ask_name)
  {
    ImGui::SetKeyboardFocusHere();
    w.ask_name = false;
  }
  const bool ready = atlas != nullptr and atlas->status.ok;
  const bool entered = ImGui::InputTextWithHint(
    "##new_sequence",
    "new sequence",
    w.new_sequence.data,
    w.new_sequence.kMaxLength + 1,
    ImGuiInputTextFlags_EnterReturnsTrue);
  ImGui::SameLine();
  ImGui::SetNextItemWidth(60.0F);
  ImGui::DragInt("##rows", &w.new_rows, 0.2F, 1, 64, "%d rows");
  ImGui::SameLine();
  ImGui::SetNextItemWidth(60.0F);
  ImGui::DragInt("##cols", &w.new_cols, 0.2F, 1, 64, "%d cols");
  ImGui::SameLine();
  ImGui::BeginDisabled(w.new_sequence.empty() or !ready);
  const bool again = find_sequence(sheet, w.new_sequence.view()) != kNoSequence;
  if (ImGui::Button(again ? "Cut again###cut" : "Cut###cut") or (entered and ready and !w.new_sequence.empty()))
  {
    cut_sequence(app);
  }
  ImGui::EndDisabled();
  ImGui::SetItemTooltip(
    "%s of rows x columns frames, out of the rectangle drawn on the atlas,\n"
    "or of the whole atlas where none is. Enter in the name does it too.",
    again ? "Replace the sequence of that name with one" : "Add a sequence");
  if (!w.drawn.empty() and atlas != nullptr)
  {
    const PixelRect frame = lattice_frame(w.drawn, w.new_rows, w.new_cols, sheet.image_width, sheet.image_height);
    ImGui::TextDisabled(
      "%d x %d frame(s) of %dx%d at %d, %d", w.new_rows, w.new_cols, frame.w, frame.h, frame.x, frame.y);
  }

  ImGui::BeginChild("##sequences", ImVec2{0, 0}, ImGuiChildFlags_Borders);
  ImGui::PushID("sequences");
  for (std::size_t i = 0; i < sheet.sequences.size(); ++i)
  {
    ImGui::PushID(static_cast<int>(i));
    if (delete_button("Delete this sequence"))
    {
      PendingDelete d{.kind = DeleteKind::kSpriteSequence, .index = i, .owner = w.sheet};
      d.what.assign(format<128>("sequence '%s'", sheet.sequences[i].name.c_str()));
      d.detail.assign("Every animation binding naming it is left dangling, so it can be put back.");
      request_delete(app, d);
    }
    ImGui::SameLine();
    const std::size_t total = frame_count(sheet, sheet.sequences[i]);
    ImGui::PushStyleColor(ImGuiCol_Text, name_color(sheet.sequences[i].name.view()));
    const bool picked =
      ImGui::Selectable(format<96>("%s (%zu)##row", sheet.sequences[i].name.c_str(), total), i == w.sequence);
    ImGui::PopStyleColor();
    if (picked)
    {
      w.sequence = i;
      w.frame = 0;
      // Even if it was selected already, since the atlas may have been scrolled away from it
      w.shown_sequence.clear();
    }
    // The row's own menu is where a sequence is renamed: it is the row being named, and the prompt
    // it opens is drawn below, at the window's level, since a modal cannot open inside a menu
    if (ImGui::BeginPopupContextItem("##menu"))
    {
      if (ImGui::MenuItem("Rename..."))
      {
        w.renaming = i;
        w.rename = sheet.sequences[i].name;
      }
      ImGui::SetItemTooltip("Every animation binding and weather effect playing it follows the new name.");
      ImGui::EndPopup();
    }
    ImGui::PopID();
  }
  ImGui::PopID();
  ImGui::EndChild();

  // A field and a button rather than an editable name in the row: a rename rewrites every binding
  // and effect naming the sequence, and the names typed on the way to the one meant could collide
  // with sequences that exist
  if (w.renaming != kNoSequence and !ImGui::IsPopupOpen("Rename sequence"))
  {
    ImGui::OpenPopup("Rename sequence");
  }
  if (ImGui::BeginPopupModal("Rename sequence", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
  {
    bool close = w.renaming >= sheet.sequences.size();
    if (!close)
    {
      const Name& had = sheet.sequences[w.renaming].name;
      ImGui::Text("Rename '%s' to:", had.c_str());
      if (ImGui::IsWindowAppearing())
      {
        ImGui::SetKeyboardFocusHere();
      }
      ImGui::SetNextItemWidth(260.0F);
      const bool entered =
        ImGui::InputText("##name", w.rename.data, w.rename.kMaxLength + 1, ImGuiInputTextFlags_EnterReturnsTrue);
      const bool same = w.rename == had;
      const bool taken = !w.rename.empty() and !same and project::find_sequence(pr, w.rename.view()).found();
      const bool ready = !w.rename.empty() and !same and !taken;
      if (taken)
      {
        ImGui::TextColored(kBad, "A sequence called '%s' is already defined.", w.rename.c_str());
      }
      ImGui::TextDisabled("Every animation binding and weather effect playing it follows.");
      ImGui::BeginDisabled(!ready);
      if ((ImGui::Button("Rename") or (entered and ready)) and rename_sequence(app, w.renaming, w.rename.view()))
      {
        close = true;
      }
      ImGui::EndDisabled();
      ImGui::SameLine();
      // Enter on the name it already has is a rename to nothing, which is a cancel
      if (ImGui::Button("Cancel") or ImGui::IsKeyPressed(ImGuiKey_Escape) or (entered and same))
      {
        close = true;
      }
    }
    if (close)
    {
      w.renaming = kNoSequence;
      w.rename.clear();
      ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
  }

  if (w.sequence < sheet.sequences.size())
  {
    ImGui::SeparatorText(sheet.sequences[w.sequence].name.c_str());
    const std::size_t total = frame_count(sheet, sheet.sequences[w.sequence]);
    w.frame = (total == 0) ? 0 : std::min(w.frame, total - 1);
    ImGui::Checkbox("Play", &w.playing);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(120.0F);
    ImGui::SliderFloat("fps", &w.fps, 1.0F, 60.0F, "%.0f");
    ImGui::SetItemTooltip("How fast the preview runs. gft's own rate comes from its animation tick\n"
                          "and the binding's frame multiplier, so this is an approximation of it.");
    if (w.playing)
    {
      w.elapsed += ImGui::GetIO().DeltaTime;
    }
    else if (total > 0)
    {
      ImGui::SameLine();
      int frame = static_cast<int>(w.frame);
      ImGui::SetNextItemWidth(140.0F);
      if (ImGui::SliderInt("Frame", &frame, 0, static_cast<int>(total) - 1))
      {
        w.frame = static_cast<std::size_t>(frame);
      }
    }
    if (atlas != nullptr)
    {
      SpriteFrame frame;
      if (sequence_frame(sheet, sheet.sequences[w.sequence], preview_frame(w, total), frame))
      {
        sprite_frame_image(*atlas, sheet, sheet.sequences[w.sequence], frame, 96.0F, 0xFFFFFFFFU);
      }
    }
    if (ImGui::Button("Boxes and baselines..."))
    {
      open_boxes(app, {});
      tick_like(app, sheet.sequences[w.sequence].name.view());
    }
    ImGui::SetItemTooltip("Give every frame of this animation, in all of its directions, one collision\n"
                          "box and one baseline at once -- or only some of the frames.");
    sequence_groups(app, sheet, w.sequence);
  }

  ImGui::End();
}

}  // namespace lvl::editor
