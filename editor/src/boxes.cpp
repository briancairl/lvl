/**
 * @copyright 2026-present Brian Cairl
 *
 * @file boxes.cpp
 *
 * The Boxes and baselines window: one collision box and one baseline for many frames at once.
 *
 * The Sprite sheets window edits a frame group at a time, which is the right tool for cutting a
 * sheet and the wrong one for this: a character is a hundred sequences over a dozen sheets, and
 * where its feet are is one fact about all of them. So this window is about sequences rather than
 * sheets. Animations are ticked on the left, by the name they share or as whatever an object plays;
 * their frames are listed on the right, for picking some of them; and what is dragged below goes to
 * every frame that is picked (level/frame_edit.hpp).
 *
 * The frames are drawn over one another, centred, because that is how the game places them: a box
 * that fits all of them is one that can be seen to.
 */

// C++ Standard Library
#include <algorithm>
#include <cmath>

// Dear ImGui
#include <imgui.h>
#include <imgui_internal.h>

// LVL
#include "internal.hpp"
#include "lvl/core/logging.hpp"
#include "lvl/level/frame_edit.hpp"

namespace lvl::editor
{
namespace
{

using namespace level;

constexpr ImVec4 kWarn{0.95F, 0.80F, 0.40F, 1.0F};
constexpr ImU32 kPickedColor = IM_COL32(255, 225, 90, 255);
constexpr ImU32 kBoxColor = IM_COL32(255, 90, 90, 255);
constexpr ImU32 kReachColor = IM_COL32(120, 220, 255, 255);

/// Most frames drawn over one another; past this another is a shade nobody could see
constexpr std::size_t kMaxOverlaid = 256;

constexpr float kThumbnail = 44.0F;
/// Frames smaller than this are shown whole in the list
constexpr float kLeastCropped = 32.0F;
constexpr float kLabelWidth = 190.0F;

/// The same colour at another opacity
ImU32 faded(ImU32 color, float alpha)
{
  return (color & ~IM_COL32_A_MASK) | (static_cast<ImU32>(alpha * 255.0F) << IM_COL32_A_SHIFT);
}

/// Every ticked sequence that is still there, in the order they were ticked
memory::Vector<project::SequenceRef> ticked_sequences(const App& app, memory::Arena& arena)
{
  auto out = memory::make_vector<project::SequenceRef>(arena);
  out.reserve(app.box.ticked_count);
  for (std::size_t i = 0; i < app.box.ticked_count; ++i)
  {
    if (const project::SequenceRef ref = project::find_sequence(*app.project, app.box.ticked[i].view()); ref.found())
    {
      out.push_back(ref);
    }
  }
  return out;
}

const SpriteSequence& sequence_of(const App& app, const project::SequenceRef& ref)
{
  return app.project->sprites[ref.sheet].sequences[ref.sequence];
}

/// The sequences there are to tick: those the chosen object plays, or all of them, the like ones together
memory::Vector<project::SequenceRef> listed_sequences(const App& app, memory::Arena& arena)
{
  const project::Project& pr = *app.project;
  auto out = memory::make_vector<project::SequenceRef>(arena);
  const auto add = [&](const project::SequenceRef& ref) {
    if (ref.found() and sequence_of(app, ref).name.view().find(app.box.filter.view()) != std::string_view::npos)
    {
      out.push_back(ref);
    }
  };
  if (const std::size_t set = project::find_animation_set(pr, app.box.set.view()); set != project::kNoAnimationSet)
  {
    const AnimationSet& played = pr.animations[set];
    out.reserve(played.bindings.size() + 1);
    for (const AnimationBinding& binding : played.bindings)
    {
      add(project::find_sequence(pr, binding.entry.frames.view()));
    }
    if (played.has_preview)
    {
      add(project::find_sequence(pr, played.preview.frames.view()));
    }
  }
  else
  {
    for (std::size_t s = 0; s < pr.sprites.size(); ++s)
    {
      for (std::size_t q = 0; q < pr.sprites[s].sequences.size(); ++q)
      {
        add(project::SequenceRef{.sheet = s, .sequence = q});
      }
    }
  }
  std::sort(out.begin(), out.end(), [&](const project::SequenceRef& a, const project::SequenceRef& b) {
    const std::string_view an = sequence_of(app, a).name.view();
    const std::string_view bn = sequence_of(app, b).name.view();
    const int stems = sequence_stem(an).compare(sequence_stem(bn));
    return (stems != 0) ? stems < 0 : an < bn;
  });
  // One sequence may be bound to several cells
  out.erase(
    std::unique(
      out.begin(),
      out.end(),
      [](const project::SequenceRef& a, const project::SequenceRef& b) {
        return a.sheet == b.sheet and a.sequence == b.sequence;
      }),
    out.end());
  return out;
}

/// Draws a frame into a rectangle of the screen, flipped as the game flips it
void draw_sprite(App& app, ImDrawList* draw, std::size_t sheet, const SpriteFrame& frame, ImVec2 p0, ImVec2 p1, float a)
{
  const Texture* texture = sprite_texture(app, app.project->sprites[sheet].atlas);
  if (texture == nullptr or frame.rect.empty())
  {
    draw->AddRect(p0, p1, IM_COL32(120, 120, 130, 90));
    return;
  }
  const float w = static_cast<float>(texture->width);
  const float h = static_cast<float>(texture->height);
  ImVec2 uv0{static_cast<float>(frame.rect.x) / w, static_cast<float>(frame.rect.y) / h};
  ImVec2 uv1{static_cast<float>(frame.rect.x + frame.rect.w) / w, static_cast<float>(frame.rect.y + frame.rect.h) / h};
  if (frame.flip_x)
  {
    std::swap(uv0.x, uv1.x);
  }
  if (frame.flip_y)
  {
    std::swap(uv0.y, uv1.y);
  }
  draw->AddImage(texture_id(*texture), p0, p1, uv0, uv1, faded(IM_COL32_WHITE, a));
}

/// Where a frame's fields are on the screen, given where its centre is and the size of its pixels
struct FrameLines
{
  ImVec2 box0;
  ImVec2 box1;
  ImVec2 reach0;
  ImVec2 reach1;
  bool has_box = false;
  /// Without a reach there is only the baseline, which is <code>reach1.y</code> either way
  bool has_reach = false;
};

template <typename ValueT> FrameLines frame_lines(const ValueT& value, ImVec2 center, float zoom)
{
  FrameLines out;
  const float x = value(FrameField::kBoxX);
  const float y = value(FrameField::kBoxY);
  const float w = value(FrameField::kBoxWidth);
  const float h = value(FrameField::kBoxHeight);
  out.has_box = w > 0.0F and h > 0.0F;
  out.box0 = ImVec2{center.x + x * zoom, center.y + y * zoom};
  out.box1 = ImVec2{center.x + (x + w) * zoom, center.y + (y + h) * zoom};
  out.reach0 = ImVec2{center.x + value(FrameField::kReachLeft) * zoom, center.y + value(FrameField::kReachTop) * zoom};
  out.reach1 = ImVec2{center.x + value(FrameField::kReachRight) * zoom, center.y + value(FrameField::kBaseline) * zoom};
  out.has_reach = out.reach0.x < out.reach1.x and out.reach0.y < out.reach1.y;
  return out;
}

/// Gives every picked frame what one frame says about its own
void copy_frame(App& app, const project::SequenceRef& ref, const SpriteFrame& frame)
{
  edit_boxes(app, frame_edit_of(app.project->sprites[ref.sheet].groups[frame.group]));
}

// -------------------------------------------------------------------------------------------------
// The animations
// -------------------------------------------------------------------------------------------------

/// The checkbox of a ticked or unticked sequence
void sequence_tick(App& app, const Name& name, const char* label)
{
  bool on = is_ticked(app, name.view());
  if (ImGui::Checkbox(label, &on))
  {
    tick_sequence(app, name.view(), on);
  }
  ImGui::SetItemTooltip("%s", name.c_str());
}

void animation_list(App& app, const memory::Vector<project::SequenceRef>& listed)
{
  BoxWindow& w = app.box;
  ImGui::SetNextItemWidth(-60.0F);
  if (ImGui::BeginCombo("Object", w.set.empty() ? "(every animation)" : w.set.c_str()))
  {
    // Choosing another object starts again: animations left ticked out of sight would be edited too
    const auto choose = [&](std::string_view name) {
      if (w.set != name)
      {
        w.set.assign(name);
        w.ticked_count = 0;
      }
    };
    if (ImGui::Selectable("(every animation)", w.set.empty()))
    {
      choose({});
    }
    for (const AnimationSet& set : app.project->animations)
    {
      if (ImGui::Selectable(set.name.c_str(), w.set == set.name))
      {
        choose(set.name.view());
      }
    }
    ImGui::EndCombo();
  }
  ImGui::SetItemTooltip("List only the animations this object plays.");
  ImGui::SetNextItemWidth(-60.0F);
  input_text("Filter", w.filter);
  if (ImGui::Button("Tick all"))
  {
    for (const project::SequenceRef& ref : listed)
    {
      tick_sequence(app, sequence_of(app, ref).name.view(), true);
    }
  }
  ImGui::SetItemTooltip("Tick every animation listed below.");
  ImGui::SameLine();
  if (ImGui::Button("Untick all"))
  {
    w.ticked_count = 0;
  }

  ImGui::BeginChild("##list", ImVec2{0, 0}, ImGuiChildFlags_Borders);
  if (listed.empty())
  {
    ImGui::TextDisabled("No animations.");
  }
  for (std::size_t i = 0; i < listed.size();)
  {
    // The run of sequences sharing a stem: one animation, drawn facing each way
    const std::string_view stem = sequence_stem(sequence_of(app, listed[i]).name.view());
    std::size_t end = i;
    std::size_t on = 0;
    for (; end < listed.size() and sequence_stem(sequence_of(app, listed[end]).name.view()) == stem; ++end)
    {
      on += is_ticked(app, sequence_of(app, listed[end]).name.view()) ? 1 : 0;
    }
    const std::size_t like = end - i;
    if (like == 1)
    {
      sequence_tick(app, sequence_of(app, listed[i]).name, sequence_of(app, listed[i]).name.c_str());
      i = end;
      continue;
    }
    const Name id{stem};
    ImGui::PushID(id.c_str());
    bool all = on == like;
    ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, on > 0 and on < like);
    const bool clicked = ImGui::Checkbox("##all", &all);
    ImGui::PopItemFlag();
    ImGui::SetItemTooltip("All %zu directions of it", like);
    if (clicked)
    {
      for (std::size_t j = i; j < end; ++j)
      {
        tick_sequence(app, sequence_of(app, listed[j]).name.view(), on < like);
      }
    }
    ImGui::SameLine();
    if (ImGui::TreeNode("##like", "%s (%zu/%zu)", id.c_str(), on, like))
    {
      for (std::size_t j = i; j < end; ++j)
      {
        const Name& name = sequence_of(app, listed[j]).name;
        // What is left of the name is the direction, or nothing where the stem is a name itself
        const char* facing = name.c_str() + std::min(stem.size() + 1, name.size());
        ImGui::PushID(static_cast<int>(j - i));
        sequence_tick(app, name, (*facing == '\0') ? name.c_str() : facing);
        ImGui::PopID();
      }
      ImGui::TreePop();
    }
    ImGui::PopID();
    i = end;
  }
  ImGui::EndChild();
}

// -------------------------------------------------------------------------------------------------
// The frames
// -------------------------------------------------------------------------------------------------

/// The frame under the mouse in the list, which the canvas then shows alone
struct Pointed
{
  bool any = false;
  std::size_t sheet = 0;
  SpriteFrame frame;
};

/// How many pixels of the art a thumbnail is across. A frame is mostly empty around a character that
/// has room to swing a sword, so the middle half of one is shown wherever that has its box and its
/// reach in it, and there is something to tell the frames apart by.
float thumbnail_span(const FrameGroup& group)
{
  const float whole = static_cast<float>(std::max({group.rect.w, group.rect.h, 1}));
  const auto edge = [&](FrameField at) { return std::abs(frame_field(group, at)); };
  const auto far_edge = [&](FrameField at, FrameField size) {
    return std::abs(frame_field(group, at) + frame_field(group, size));
  };
  const float needed = std::max(
    {edge(FrameField::kBoxX),
     edge(FrameField::kBoxY),
     far_edge(FrameField::kBoxX, FrameField::kBoxWidth),
     far_edge(FrameField::kBoxY, FrameField::kBoxHeight),
     edge(FrameField::kReachLeft),
     edge(FrameField::kReachRight),
     edge(FrameField::kReachTop),
     edge(FrameField::kBaseline)});
  const bool has_box = group.aabb.w > 0 and group.aabb.h > 0;
  return (has_box and whole >= kLeastCropped and needed <= whole / 4.0F) ? whole / 2.0F : whole;
}

/// One ticked animation's frames, the picked ones outlined
void frame_row(App& app, const project::SequenceRef& ref, Pointed& pointed)
{
  BoxWindow& w = app.box;
  const SpriteSheet& sheet = app.project->sprites[ref.sheet];
  const SpriteSequence& sequence = sheet.sequences[ref.sequence];
  const std::size_t total = frame_count(sheet, sequence);
  const float left = ImGui::GetCursorPosX();
  ImGui::PushStyleColor(ImGuiCol_Text, name_color(sequence_stem(sequence.name.view())));
  ImGui::TextUnformatted(sequence.name.c_str());
  ImGui::PopStyleColor();
  ImDrawList* draw = ImGui::GetWindowDrawList();
  // Copied out: a click below may cut the sequence's groups up, and moves the rest of the table
  bool copy = false;
  SpriteFrame copied;
  for (std::size_t f = 0; f < total; ++f)
  {
    ImGui::SameLine(left + kLabelWidth + static_cast<float>(f) * (kThumbnail + 4.0F));
    ImGui::PushID(static_cast<int>(f));
    SpriteFrame frame;
    sequence_frame(sheet, sequence, f, frame);
    const bool clicked = ImGui::InvisibleButton("##frame", ImVec2{kThumbnail, kThumbnail});
    const ImVec2 p0 = ImGui::GetItemRectMin();
    const ImVec2 p1 = ImGui::GetItemRectMax();
    if (ImGui::IsItemVisible())
    {
      const bool picked = w.pick.has(f, total);
      const FrameGroup& group = sheet.groups[frame.group];
      const float scale = kThumbnail / thumbnail_span(group);
      const ImVec2 center{(p0.x + p1.x) * 0.5F, (p0.y + p1.y) * 0.5F};
      const ImVec2 half{
        static_cast<float>(frame.rect.w) * scale * 0.5F, static_cast<float>(frame.rect.h) * scale * 0.5F};
      // Only the picture is offset: the box and the baseline are from where the object stands
      const ImVec2 middle{center.x + frame.offset.x * scale, center.y + frame.offset.y * scale};
      const float alpha = picked ? 1.0F : 0.35F;
      draw->AddRectFilled(p0, p1, IM_COL32(48, 48, 54, 255));
      draw->PushClipRect(p0, p1, true);
      draw_sprite(
        app,
        draw,
        ref.sheet,
        frame,
        ImVec2{middle.x - half.x, middle.y - half.y},
        ImVec2{middle.x + half.x, middle.y + half.y},
        alpha);
      draw->PopClipRect();
      const FrameLines lines = frame_lines([&](FrameField field) { return frame_field(group, field); }, center, scale);
      if (lines.has_box)
      {
        draw->AddRect(lines.box0, lines.box1, faded(kBoxColor, alpha));
      }
      if (group.has_sorting)
      {
        const float y = std::clamp(lines.reach1.y, p0.y, p1.y);
        draw->AddLine(ImVec2{p0.x, y}, ImVec2{p1.x, y}, faded(kReachColor, alpha));
      }
      draw->AddRect(p0, p1, picked ? kPickedColor : IM_COL32(80, 80, 88, 255), 0.0F, 0, picked ? 2.0F : 1.0F);
    }
    if (ImGui::IsItemHovered())
    {
      pointed = Pointed{.any = true, .sheet = ref.sheet, .frame = frame};
      ImGui::SetTooltip("%s, frame %zu of %zu", sequence.name.c_str(), f + 1, total);
    }
    if (clicked)
    {
      const ImGuiIO& io = ImGui::GetIO();
      pick_frame(app, f, total, io.KeyShift ? PickMode::kExtend : (io.KeyCtrl ? PickMode::kToggle : PickMode::kOnly));
    }
    if (ImGui::BeginPopupContextItem("##menu"))
    {
      if (ImGui::MenuItem("Give the picked frames this one's box and baseline"))
      {
        copy = true;
        copied = frame;
      }
      ImGui::EndPopup();
    }
    ImGui::PopID();
  }
  if (total == 0)
  {
    ImGui::SameLine(left + kLabelWidth);
    ImGui::Dummy(ImVec2{kThumbnail, kThumbnail});
  }
  if (copy)
  {
    copy_frame(app, ref, copied);
  }
}

void frame_list(App& app, const memory::Vector<project::SequenceRef>& ticked, Pointed& pointed)
{
  BoxWindow& w = app.box;
  if (ImGui::RadioButton("Every frame", w.pick.every))
  {
    w.pick.every = true;
  }
  ImGui::SetItemTooltip("Of every ticked animation, however many each has.");
  ImGui::SameLine();
  if (ImGui::RadioButton("Picked frames", !w.pick.every) and w.pick.every)
  {
    w.pick = FramePick{.every = false, .align = w.pick.align};
  }
  ImGui::SetItemTooltip("Click a frame below to pick it, Ctrl+click for another, Shift+click for a run.");
  if (!w.pick.every)
  {
    ImGui::SameLine(0.0F, 24.0F);
    ImGui::TextDisabled("in the others:");
    const auto align = [&](const char* label, FrameAlign value, const char* tooltip) {
      ImGui::SameLine();
      if (ImGui::RadioButton(label, w.pick.align == value))
      {
        w.pick.align = value;
      }
      ImGui::SetItemTooltip("%s", tooltip);
    };
    align(
      "same number",
      FrameAlign::kNumber,
      "Frame 3 is frame 3 of each of them. One too short to have it has nothing picked.");
    align(
      "same moment",
      FrameAlign::kStretch,
      "Stretched to each one's length: the first frame is the first of each, the last the last,\n"
      "and what is between them as far along.");
  }
  ImGui::BeginChild(
    "##frames",
    ImVec2{0, std::max(120.0F, ImGui::GetContentRegionAvail().y * 0.35F)},
    ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeY,
    ImGuiWindowFlags_HorizontalScrollbar);
  if (ticked.empty())
  {
    ImGui::TextDisabled("Tick the animations to edit.");
  }
  ImGuiListClipper clipper;
  clipper.Begin(static_cast<int>(ticked.size()), kThumbnail + ImGui::GetStyle().ItemSpacing.y);
  while (clipper.Step())
  {
    for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
    {
      ImGui::PushID(i);
      frame_row(app, ticked[static_cast<std::size_t>(i)], pointed);
      ImGui::PopID();
    }
  }
  ImGui::EndChild();
}

// -------------------------------------------------------------------------------------------------
// The box and the baseline
// -------------------------------------------------------------------------------------------------

/// What of the box and baseline is under the mouse
BoxGrip grip_at(const FrameLines& lines, ImVec2 mouse)
{
  constexpr float kNear = 5.0F;
  const auto near = [](float a, float b) { return std::abs(a - b) <= kNear; };
  if (lines.has_box)
  {
    const bool x = mouse.x >= lines.box0.x - kNear and mouse.x <= lines.box1.x + kNear;
    const bool y = mouse.y >= lines.box0.y - kNear and mouse.y <= lines.box1.y + kNear;
    std::uint8_t edges = 0;
    edges |= (y and near(mouse.x, lines.box0.x)) ? BoxGrip::kLeft : 0;
    edges |= (y and near(mouse.x, lines.box1.x) and edges == 0) ? BoxGrip::kRight : 0;
    edges |= (x and near(mouse.y, lines.box0.y)) ? BoxGrip::kTop : 0;
    edges |= (x and near(mouse.y, lines.box1.y) and (edges & BoxGrip::kTop) == 0) ? BoxGrip::kBottom : 0;
    if (edges != 0)
    {
      return BoxGrip{.edges = edges};
    }
  }
  // The baseline runs the width of the canvas, so it can be taken where the box is not over it
  if (near(mouse.y, lines.reach1.y))
  {
    return BoxGrip{.reach = true, .edges = BoxGrip::kBottom};
  }
  if (
    lines.has_box and mouse.x > lines.box0.x and mouse.x < lines.box1.x and mouse.y > lines.box0.y and
    mouse.y < lines.box1.y)
  {
    return BoxGrip{.edges = BoxGrip::kAll};
  }
  if (lines.has_reach)
  {
    const bool x = mouse.x >= lines.reach0.x and mouse.x <= lines.reach1.x;
    const bool y = mouse.y >= lines.reach0.y and mouse.y <= lines.reach1.y;
    if (y and (near(mouse.x, lines.reach0.x) or near(mouse.x, lines.reach1.x)))
    {
      return BoxGrip{.reach = true, .edges = near(mouse.x, lines.reach0.x) ? BoxGrip::kLeft : BoxGrip::kRight};
    }
    if (x and near(mouse.y, lines.reach0.y))
    {
      return BoxGrip{.reach = true, .edges = BoxGrip::kTop};
    }
  }
  return BoxGrip{};
}

ImGuiMouseCursor grip_cursor(const BoxGrip& grip)
{
  const bool x = (grip.edges & (BoxGrip::kLeft | BoxGrip::kRight)) != 0;
  const bool y = (grip.edges & (BoxGrip::kTop | BoxGrip::kBottom)) != 0;
  if (grip.edges == BoxGrip::kAll)
  {
    return ImGuiMouseCursor_ResizeAll;
  }
  if (x and y)
  {
    const bool falling =
      grip.edges == (BoxGrip::kLeft | BoxGrip::kTop) or grip.edges == (BoxGrip::kRight | BoxGrip::kBottom);
    return falling ? ImGuiMouseCursor_ResizeNWSE : ImGuiMouseCursor_ResizeNESW;
  }
  return x ? ImGuiMouseCursor_ResizeEW : (y ? ImGuiMouseCursor_ResizeNS : ImGuiMouseCursor_Arrow);
}

/// The picked frames over one another, and the box and baseline to drag
void canvas(
  App& app,
  const memory::Vector<project::SequenceRef>& ticked,
  const FrameSummary& summary,
  const Pointed& pointed)
{
  BoxWindow& w = app.box;
  const ImVec2 size{
    std::max(ImGui::GetContentRegionAvail().x, 64.0F), std::max(ImGui::GetContentRegionAvail().y, 64.0F)};
  ImGui::InvisibleButton("##canvas", size);
  const ImVec2 p0 = ImGui::GetItemRectMin();
  const ImVec2 p1 = ImGui::GetItemRectMax();
  // Whole pixels, so that the lines of the box fall between the art's
  const ImVec2 center{std::floor((p0.x + p1.x) * 0.5F), std::floor((p0.y + p1.y) * 0.5F)};
  const bool hovered = ImGui::IsItemHovered();
  if (hovered)
  {
    ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
    if (const float wheel = ImGui::GetIO().MouseWheel; wheel != 0.0F)
    {
      w.zoom = std::clamp(w.zoom * std::pow(1.15F, wheel), BoxWindow::kMinZoom, BoxWindow::kMaxZoom);
    }
  }
  ImDrawList* draw = ImGui::GetWindowDrawList();
  draw->PushClipRect(p0, p1, true);
  draw->AddRectFilled(p0, p1, IM_COL32(44, 44, 50, 255));

  const auto draw_centred = [&](std::size_t sheet, const SpriteFrame& frame, float alpha) {
    // Halves are whole pixels, as they are in the numbers of the box
    const ImVec2 corner{
      center.x + (frame.offset.x - static_cast<float>(frame.rect.w / 2)) * w.zoom,
      center.y + (frame.offset.y - static_cast<float>(frame.rect.h / 2)) * w.zoom};
    draw_sprite(
      app,
      draw,
      sheet,
      frame,
      corner,
      ImVec2{
        corner.x + static_cast<float>(frame.rect.w) * w.zoom, corner.y + static_cast<float>(frame.rect.h) * w.zoom},
      alpha);
  };
  if (pointed.any)
  {
    draw_centred(pointed.sheet, pointed.frame, 1.0F);
  }
  else
  {
    const std::size_t shown = w.overlay ? std::min(summary.frames, kMaxOverlaid) : 1;
    const float alpha = std::clamp(2.0F / static_cast<float>(std::max<std::size_t>(shown, 1)), 0.06F, 1.0F);
    std::size_t drawn = 0;
    for (const project::SequenceRef& ref : ticked)
    {
      const SpriteSheet& sheet = app.project->sprites[ref.sheet];
      const SpriteSequence& sequence = sheet.sequences[ref.sequence];
      const std::size_t total = frame_count(sheet, sequence);
      std::uint32_t boxed = static_cast<std::uint32_t>(-1);
      for (std::size_t f = 0; f < total and drawn < shown; ++f)
      {
        SpriteFrame frame;
        if (!w.pick.has(f, total) or !sequence_frame(sheet, sequence, f, frame))
        {
          continue;
        }
        draw_centred(ref.sheet, frame, alpha);
        ++drawn;
        // Where the frames do not agree, each box they have is drawn faintly beside the one being dragged
        if (summary.mixed.any() and frame.group != boxed)
        {
          boxed = frame.group;
          const FrameGroup& group = sheet.groups[frame.group];
          const FrameLines lines =
            frame_lines([&](FrameField field) { return frame_field(group, field); }, center, w.zoom);
          if (lines.has_box)
          {
            draw->AddRect(lines.box0, lines.box1, faded(kBoxColor, 0.3F));
          }
          if (group.has_sorting)
          {
            draw->AddLine(ImVec2{p0.x, lines.reach1.y}, ImVec2{p1.x, lines.reach1.y}, faded(kReachColor, 0.3F));
          }
        }
      }
    }
  }

  // Where the object stands
  draw->AddLine(ImVec2{center.x - 6, center.y}, ImVec2{center.x + 7, center.y}, IM_COL32(255, 255, 255, 160));
  draw->AddLine(ImVec2{center.x, center.y - 6}, ImVec2{center.x, center.y + 7}, IM_COL32(255, 255, 255, 160));
  if (summary.frames > 0)
  {
    const FrameLines lines = frame_lines([&](FrameField field) { return summary.value(field); }, center, w.zoom);
    if (lines.has_reach)
    {
      draw->AddRect(lines.reach0, lines.reach1, faded(kReachColor, 0.6F));
    }
    // With no sorting the game takes the centre itself, so that is where the line waits to be dragged from
    draw->AddLine(
      ImVec2{p0.x, lines.reach1.y},
      ImVec2{p1.x, lines.reach1.y},
      faded(kReachColor, (summary.sorted > 0) ? 1.0F : 0.45F),
      2.0F);
    if (lines.has_box)
    {
      draw->AddRectFilled(lines.box0, lines.box1, faded(kBoxColor, 0.15F));
      draw->AddRect(lines.box0, lines.box1, kBoxColor, 0.0F, 0, 2.0F);
    }

    const ImVec2 mouse = ImGui::GetIO().MousePos;
    if (ImGui::IsItemActivated())
    {
      w.grip = grip_at(lines, mouse);
      w.grip_x = mouse.x;
      w.grip_y = mouse.y;
      w.grip_from = summary;
    }
    if (ImGui::IsItemActive() and w.grip.edges != 0)
    {
      ImGui::SetMouseCursor(grip_cursor(w.grip));
      const int dx = static_cast<int>(std::lround((mouse.x - w.grip_x) / w.zoom));
      const int dy = static_cast<int>(std::lround((mouse.y - w.grip_y) / w.zoom));
      // A click alone moves nothing, even where the frames do not agree
      if (dx != 0 or dy != 0 or w.gripped)
      {
        w.gripped = true;
        edit_boxes(app, drag_grip(w.grip_from, w.grip, dx, dy));
      }
    }
    else
    {
      w.gripped = false;
      if (hovered)
      {
        ImGui::SetMouseCursor(grip_cursor(grip_at(lines, mouse)));
      }
    }
  }
  draw->PopClipRect();
}

/// One number of the picked frames, saying so where they do not agree on it
void field_drag(App& app, const FrameSummary& summary, FrameField field, const char* label, const char* tooltip)
{
  float value = summary.value(field);
  const bool whole = field < FrameField::kReachLeft;
  const char* number = whole ? "%.0f" : "%.1f";
  const bool size = field == FrameField::kBoxWidth or field == FrameField::kBoxHeight;
  ImGui::SetNextItemWidth(90.0F);
  if (ImGui::DragFloat(
        label,
        &value,
        whole ? 0.2F : 0.5F,
        size ? 0.0F : -4096.0F,
        4096.0F,
        summary.is_mixed(field) ? "mixed" : number,
        ImGuiSliderFlags_AlwaysClamp))
  {
    edit_boxes(app, FrameEdit{}.set(field, value));
  }
  ImGui::SetItemTooltip("%s", tooltip);
}

void fields(App& app, const FrameSummary& summary, std::size_t animations)
{
  BoxWindow& w = app.box;
  ImGui::Text("%zu frames, %zu animations", summary.frames, animations);
  if (summary.mixed.any())
  {
    ImGui::TextColored(kWarn, "They do not all agree.");
    ImGui::SetItemTooltip("A field reading \"mixed\" differs between them, and shows the first one's.\n"
                          "Changing it gives them all the one value; the others are left as they are.\n"
                          "Right-click a frame above to give them all of that one's.");
  }
  ImGui::BeginDisabled(summary.frames == 0);
  ImGui::SeparatorText("Baseline");
  field_drag(
    app,
    summary,
    FrameField::kBaseline,
    "Baseline",
    "Where it meets the ground, in pixels below the frame's centre. The game draws whatever\n"
    "has the lower baseline in front.");
  field_drag(app, summary, FrameField::kReachTop, "Reach up", "The top of what it can hide, which the game fades.");
  field_drag(app, summary, FrameField::kReachLeft, "Reach left", "The left edge of what it can hide.");
  field_drag(app, summary, FrameField::kReachRight, "Reach right", "The right edge of what it can hide.");
  bool sorted = summary.sorted == summary.frames and summary.frames > 0;
  ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, summary.sorted > 0 and summary.sorted < summary.frames);
  if (ImGui::Checkbox("Has a baseline", &sorted))
  {
    FrameEdit edit;
    edit.sorting = summary.sorted < summary.frames;
    edit_boxes(app, edit);
  }
  ImGui::PopItemFlag();
  ImGui::SetItemTooltip("Off leaves the four out of the file. The game then takes them all as 0, the frame's centre.");
  ImGui::SeparatorText("Collision box");
  field_drag(app, summary, FrameField::kBoxX, "Left", "From the frame's centre, which is where the object stands.");
  field_drag(app, summary, FrameField::kBoxY, "Top", "From the frame's centre, which is where the object stands.");
  field_drag(app, summary, FrameField::kBoxWidth, "Width", "0 for no box.");
  field_drag(app, summary, FrameField::kBoxHeight, "Height", "0 for no box.");
  ImGui::EndDisabled();
  ImGui::Separator();
  ImGui::SetNextItemWidth(90.0F);
  ImGui::SliderFloat("Zoom", &w.zoom, BoxWindow::kMinZoom, BoxWindow::kMaxZoom, "%.1fx");
  ImGui::Checkbox("Overlay them all", &w.overlay);
  ImGui::SetItemTooltip("Draw every picked frame over the others, rather than only the first.");
}

}  // namespace

bool is_ticked(const App& app, std::string_view name)
{
  const auto end = app.box.ticked.begin() + static_cast<std::ptrdiff_t>(app.box.ticked_count);
  return std::find(app.box.ticked.begin(), end, name) != end;
}

void tick_sequence(App& app, std::string_view name, bool on)
{
  BoxWindow& w = app.box;
  const auto end = w.ticked.begin() + static_cast<std::ptrdiff_t>(w.ticked_count);
  const auto found = std::find(w.ticked.begin(), end, name);
  if (on == (found != end))
  {
    return;
  }
  if (!on)
  {
    std::move(found + 1, end, found);
    --w.ticked_count;
  }
  else if (w.ticked_count < w.ticked.size())
  {
    w.ticked[w.ticked_count++].assign(name);
  }
  else
  {
    LVL_LOG_WARN() << "No more than " << w.ticked.size() << " animations can be edited together";
  }
}

void tick_like(App& app, std::string_view name)
{
  const std::string_view stem = sequence_stem(name);
  for (const SpriteSheet& sheet : app.project->sprites)
  {
    for (const SpriteSequence& sequence : sheet.sequences)
    {
      if (sequence_stem(sequence.name.view()) == stem)
      {
        tick_sequence(app, sequence.name.view(), true);
      }
    }
  }
}

void open_boxes(App& app, std::string_view set)
{
  app.box.open = true;
  app.box.set.assign(set);
  app.box.filter.clear();
  app.box.ticked_count = 0;
  app.box.pick = FramePick{};
  ImGui::SetWindowFocus("Boxes and baselines");
}

void pick_frame(App& app, std::size_t frame, std::size_t length, PickMode mode)
{
  BoxWindow& w = app.box;
  if (frame >= kMaxPickedFrames)
  {
    return;
  }
  if (mode == PickMode::kOnly)
  {
    w.pick = FramePick{.every = false, .align = w.pick.align, .length = length};
    w.pick.frames.set(frame);
    w.anchor = frame;
    return;
  }
  // The clicked animation is the one the pick is said of from here on, as it may be of another length
  w.pick = repick(w.pick, length);
  if (mode == PickMode::kToggle)
  {
    w.pick.frames.flip(frame);
    w.anchor = frame;
    return;
  }
  w.pick.frames.reset();
  const std::size_t anchor = std::min(w.anchor, std::min(length, kMaxPickedFrames) - 1);
  for (std::size_t i = std::min(anchor, frame); i <= std::max(anchor, frame); ++i)
  {
    w.pick.frames.set(i);
  }
}

FrameSummary summarize_boxes(const App& app)
{
  FrameSummary summary;
  for (std::size_t i = 0; i < app.box.ticked_count; ++i)
  {
    if (const project::SequenceRef ref = project::find_sequence(*app.project, app.box.ticked[i].view()); ref.found())
    {
      summarize_frames(app.project->sprites[ref.sheet], sequence_of(app, ref), app.box.pick, summary);
    }
  }
  return summary;
}

std::size_t edit_boxes(App& app, const FrameEdit& edit)
{
  std::size_t total = 0;
  Status failed = Status::okay();
  for (std::size_t i = 0; i < app.box.ticked_count; ++i)
  {
    const project::SequenceRef ref = project::find_sequence(*app.project, app.box.ticked[i].view());
    if (!ref.found())
    {
      continue;
    }
    std::size_t changed = 0;
    const Status status =
      edit_frames(app.project->sprites[ref.sheet], ref.sequence, app.box.pick, edit, app.memory.frame, &changed);
    failed = status.ok ? failed : status;
    total += changed;
  }
  if (total > 0)
  {
    app.project_modified = true;
  }
  if (!failed.ok)
  {
    report(app, failed);
  }
  return total;
}

FrameEdit drag_grip(const FrameSummary& from, const BoxGrip& grip, int dx, int dy)
{
  FrameEdit edit;
  const float x = static_cast<float>(dx);
  const float y = static_cast<float>(dy);
  const auto grabbed = [&](std::uint8_t edge) { return (grip.edges & edge) != 0; };
  const auto move = [&](FrameField field, float by) { edit.set(field, from.value(field) + by); };
  if (grip.reach)
  {
    if (grabbed(BoxGrip::kLeft))
    {
      move(FrameField::kReachLeft, x);
    }
    if (grabbed(BoxGrip::kRight))
    {
      move(FrameField::kReachRight, x);
    }
    if (grabbed(BoxGrip::kTop))
    {
      move(FrameField::kReachTop, y);
    }
    if (grabbed(BoxGrip::kBottom))
    {
      move(FrameField::kBaseline, y);
    }
    return edit;
  }
  // The box that is drawn is what every frame gets, all of it: were only the fields that move
  // written, boxes that differed would come out alike in size and still be in different places
  move(FrameField::kBoxX, 0.0F);
  move(FrameField::kBoxY, 0.0F);
  move(FrameField::kBoxWidth, 0.0F);
  move(FrameField::kBoxHeight, 0.0F);
  if (grip.edges == BoxGrip::kAll)
  {
    move(FrameField::kBoxX, x);
    move(FrameField::kBoxY, y);
    return edit;
  }
  // A near edge moves the corner and takes from the size, stopping short of the far edge
  const auto resize = [&](std::uint8_t near, std::uint8_t far, FrameField at, FrameField size, float by) {
    if (grabbed(near))
    {
      by = std::min(by, from.value(size) - 1.0F);
      move(at, by);
      move(size, -by);
    }
    else if (grabbed(far))
    {
      move(size, std::max(by, 1.0F - from.value(size)));
    }
  };
  resize(BoxGrip::kLeft, BoxGrip::kRight, FrameField::kBoxX, FrameField::kBoxWidth, x);
  resize(BoxGrip::kTop, BoxGrip::kBottom, FrameField::kBoxY, FrameField::kBoxHeight, y);
  return edit;
}

void boxes_window(App& app)
{
  BoxWindow& w = app.box;
  if (!w.open)
  {
    return;
  }
  ImGui::SetNextWindowSize(ImVec2{980.0F, 720.0F}, ImGuiCond_FirstUseEver);
  if (!ImGui::Begin("Boxes and baselines", &w.open))
  {
    ImGui::End();
    return;
  }
  // skip_while_busy ends the window itself, so this must not end it again
  if (skip_while_busy(app))
  {
    return;
  }
  info_button(
    "boxes",
    "The collision box and the baseline of many frames at once. Tick animations on the left -- a name alone "
    "ticks all the directions of it -- and what is dragged below, or typed beside it, goes to every frame of "
    "every one of them, whichever sheets they are on and however each was cut.\n\n"
    "To edit some frames only, click them in the list. Animations of other lengths have either the frames of the "
    "same numbers picked, or those the same part of the way through. A grid is cut up around the frames that "
    "differ from the rest of it, and is one grid again once they agree.\n\n"
    "The frames are drawn over one another as the game places them, centred on where the object stands (the "
    "cross), and everything is measured from there. Red is the collision box. The blue line is the baseline: "
    "where the thing meets the ground, which is what the game sorts it by. The blue box above it, if there is "
    "one, is what it hides when something stands behind it.\n\n"
    "A box belongs to the animation, so every object playing it has the same one.");
  ImGui::SameLine();
  auto ticked = ticked_sequences(app, app.memory.frame);
  const auto listed = listed_sequences(app, app.memory.frame);
  std::size_t hidden = 0;
  for (const project::SequenceRef& ref : ticked)
  {
    const auto same = [&](const project::SequenceRef& r) {
      return r.sheet == ref.sheet and r.sequence == ref.sequence;
    };
    hidden += std::none_of(listed.begin(), listed.end(), same) ? 1 : 0;
  }
  ImGui::Text("%zu animation(s) ticked", ticked.size());
  if (hidden > 0)
  {
    ImGui::SameLine();
    ImGui::TextColored(kWarn, "%zu of them not listed", hidden);
    ImGui::SetItemTooltip("They are edited along with the rest. Clear the filter to see them, or untick all.");
  }

  ImGui::BeginChild("##animations", ImVec2{260.0F, 0}, ImGuiChildFlags_ResizeX);
  animation_list(app, listed);
  ImGui::EndChild();
  ImGui::SameLine();
  ImGui::BeginChild("##edit", ImVec2{0, 0});
  // Again, since the list may have just been clicked
  ticked = ticked_sequences(app, app.memory.frame);
  Pointed pointed;
  frame_list(app, ticked, pointed);
  const FrameSummary summary = summarize_boxes(app);
  ImGui::BeginChild("##fields", ImVec2{210.0F, 0});
  fields(app, summary, ticked.size());
  ImGui::EndChild();
  ImGui::SameLine();
  ImGui::BeginChild("##view", ImVec2{0, 0});
  canvas(app, ticked, summary, pointed);
  ImGui::EndChild();
  ImGui::EndChild();
  ImGui::End();
}

}  // namespace lvl::editor
