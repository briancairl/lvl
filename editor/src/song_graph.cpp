/**
 * @copyright 2026-present Brian Cairl
 *
 * @file song_graph.cpp
 *
 * The wiring of the open song: its elements as boxes on a canvas, and the wires that notes and sound go along between
 * them. What may be wired to what is lvl-sound's to say.
 */

// C++ Standard Library
#include <algorithm>
#include <cmath>

// Dear ImGui
#include <imgui.h>
#include <imgui_internal.h>

// LVL
#include "lvl/audio/song_edit.hpp"
#include "lvl/audio/song_io.hpp"
#include "songs.hpp"

namespace lvl::editor
{
namespace
{

using audio::kElementHeight;
using audio::kElementWidth;
using sound::kNoElement;
using sound::SignalKind;

constexpr float kPort = 6.0F;
/// How near the mouse has to be to a port, and to a wire
constexpr float kPortReach = 12.0F;
constexpr float kWireReach = 6.0F;

[[nodiscard]] ImU32 signal_color(SignalKind kind)
{
  return (kind == SignalKind::kNotes) ? IM_COL32(110, 170, 240, 255) : IM_COL32(120, 200, 130, 255);
}

/// A wire's curve, leaving and arriving level
struct Curve
{
  ImVec2 a;
  ImVec2 b;
  ImVec2 c;
  ImVec2 d;
};

[[nodiscard]] Curve curve(ImVec2 from, ImVec2 to)
{
  const float bend = std::max(30.0F, std::abs(to.x - from.x) * 0.5F);
  return {from, ImVec2{from.x + bend, from.y}, ImVec2{to.x - bend, to.y}, to};
}

[[nodiscard]] bool near(ImVec2 a, ImVec2 b, float reach)
{
  const float x = a.x - b.x;
  const float y = a.y - b.y;
  return x * x + y * y <= reach * reach;
}

}  // namespace

void song_graph(App& app)
{
  SongWindow& w = app.song;
  SongGraph& g = w.graph;
  sound::Song& song = w.song;
  if (ImGui::Button("Arrange"))
  {
    audio::arrange(song);
    g.x = g.y = -20.0F;
    song_changed(app, "Arrange");
  }
  ImGui::SetItemTooltip("Lay the elements out in the order sound goes through them");
  ImGui::SameLine();
  info_button(
    "wiring",
    "Drag from the right side of an element to the left side of another to wire them together. Notes (blue) go to "
    "instruments, and sound (green) goes to effects and to speakers. An element may have any number of wires on either "
    "side: what comes in is added together.\n\n"
    "Right-click a wire to take it away, and an element for what can be done with it. Drag an element to put it "
    "elsewhere, which changes nothing that is heard, and drag the background to move about.");

  const ImVec2 at = ImGui::GetCursorScreenPos();
  g.origin_x = at.x;
  g.origin_y = at.y;
  const ImVec2 room = ImGui::GetContentRegionAvail();
  const ImVec2 size{std::max(100.0F, room.x), std::max(100.0F, room.y)};
  const ImVec2 mouse = ImGui::GetIO().MousePos;
  ImDrawList& draw = *ImGui::GetWindowDrawList();
  ImGui::InvisibleButton(
    "##canvas",
    size,
    ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
  const bool hovered = ImGui::IsItemHovered();

  const auto corner = [&](std::size_t e) {
    return ImVec2{at.x + song.elements[e].x - g.x, at.y + song.elements[e].y - g.y};
  };
  const auto input = [&](std::size_t e) {
    const ImVec2 p = corner(e);
    return ImVec2{p.x, p.y + kElementHeight * 0.5F};
  };
  const auto output = [&](std::size_t e) {
    const ImVec2 p = corner(e);
    return ImVec2{p.x + kElementWidth, p.y + kElementHeight * 0.5F};
  };
  const auto box_under = [&]() {
    // The last is drawn on top
    for (std::size_t e = song.element_count; e-- > 0;)
    {
      const ImVec2 p = corner(e);
      if (mouse.x >= p.x and mouse.x < p.x + kElementWidth and mouse.y >= p.y and mouse.y < p.y + kElementHeight)
      {
        return e;
      }
    }
    return kNoElement;
  };
  const auto output_under = [&]() {
    for (std::size_t e = song.element_count; e-- > 0;)
    {
      if (sound::describe(song.elements[e].type).output != SignalKind::kNone and near(output(e), mouse, kPortReach))
      {
        return e;
      }
    }
    return kNoElement;
  };
  const auto input_under = [&]() {
    for (std::size_t e = song.element_count; e-- > 0;)
    {
      if (sound::describe(song.elements[e].type).input != SignalKind::kNone and near(input(e), mouse, kPortReach))
      {
        return e;
      }
    }
    return kNoElement;
  };
  const std::size_t box = hovered ? box_under() : kNoElement;
  const std::size_t port = hovered ? output_under() : kNoElement;
  std::size_t wire = song.wire_count;
  if (hovered and box == kNoElement and port == kNoElement)
  {
    for (std::size_t i = 0; i < song.wire_count; ++i)
    {
      const Curve c = curve(output(song.wires[i].from), input(song.wires[i].to));
      if (near(ImBezierCubicClosestPointCasteljau(c.a, c.b, c.c, c.d, mouse, 1.25F), mouse, kWireReach))
      {
        wire = i;
      }
    }
  }

  // Pressing
  if (ImGui::IsItemActivated() and ImGui::IsMouseClicked(ImGuiMouseButton_Left))
  {
    if (port != kNoElement)
    {
      g.wiring = port;
    }
    else if (box != kNoElement)
    {
      g.moving = box;
      g.from_x = song.elements[box].x;
      g.from_y = song.elements[box].y;
      select_element(app, box);
    }
  }
  static std::size_t menu = kNoElement;
  if (hovered and ImGui::IsMouseReleased(ImGuiMouseButton_Right))
  {
    if (box != kNoElement)
    {
      menu = box;
      select_element(app, box);
      ImGui::OpenPopup("##element-menu");
    }
    else if (wire < song.wire_count)
    {
      const sound::Wire gone = song.wires[wire];
      static_cast<void>(sound::disconnect(song, gone.from, gone.to));
      wire = song.wire_count;
      song_changed(app, "Remove wire");
    }
  }

  // Dragging
  const ImVec2 by = ImGui::GetIO().MouseDelta;
  if (g.moving < song.element_count)
  {
    // Not at the first pixel, or selecting one would be a change
    const ImVec2 from = ImGui::GetIO().MouseClickedPos[ImGuiMouseButton_Left];
    sound::Element& moved = song.elements[g.moving];
    const bool far = !near(from, mouse, 3.0F) or moved.x != g.from_x or moved.y != g.from_y;
    if (far and (by.x != 0.0F or by.y != 0.0F))
    {
      moved.x = g.from_x + mouse.x - from.x;
      moved.y = g.from_y + mouse.y - from.y;
      song_changed(app, "Move element");
    }
  }
  else if (g.wiring == kNoElement and ImGui::IsItemActive() and !ImGui::IsMouseDown(ImGuiMouseButton_Right))
  {
    g.x -= by.x;
    g.y -= by.y;
  }
  if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
  {
    if (g.wiring < song.element_count)
    {
      // Letting go anywhere on an element will do
      const std::size_t to = (input_under() != kNoElement) ? input_under() : box_under();
      if (to != kNoElement and to != g.wiring)
      {
        const sound::Status s = sound::connect(song, g.wiring, to);
        if (s.ok())
        {
          song_changed(app, "Add wire");
        }
        else
        {
          w.message.assign(format<256>("Not wired: %s", s.message()));
        }
      }
    }
    g.wiring = g.moving = kNoElement;
  }

  // Drawing
  draw.PushClipRect(at, ImVec2{at.x + size.x, at.y + size.y}, true);
  draw.AddRectFilled(at, ImVec2{at.x + size.x, at.y + size.y}, IM_COL32(28, 30, 35, 255));
  constexpr float kDots = 25.0F;
  for (float x = at.x - std::fmod(g.x, kDots); x < at.x + size.x; x += kDots)
  {
    for (float y = at.y - std::fmod(g.y, kDots); y < at.y + size.y; y += kDots)
    {
      draw.AddRectFilled(ImVec2{x, y}, ImVec2{x + 1.0F, y + 1.0F}, IM_COL32(255, 255, 255, 28));
    }
  }
  for (std::size_t i = 0; i < song.wire_count; ++i)
  {
    const Curve c = curve(output(song.wires[i].from), input(song.wires[i].to));
    const SignalKind kind = sound::describe(song.elements[song.wires[i].from].type).output;
    draw.AddBezierCubic(c.a, c.b, c.c, c.d, (i == wire) ? IM_COL32(255, 230, 150, 255) : signal_color(kind), 2.5F);
  }
  if (g.wiring < song.element_count)
  {
    const Curve c = curve(output(g.wiring), mouse);
    draw.AddBezierCubic(c.a, c.b, c.c, c.d, signal_color(sound::describe(song.elements[g.wiring].type).output), 2.5F);
  }
  for (std::size_t e = 0; e < song.element_count; ++e)
  {
    const sound::Element& element = song.elements[e];
    const sound::ElementDesc& desc = sound::describe(element.type);
    const ImVec2 p = corner(e);
    const ImVec2 q{p.x + kElementWidth, p.y + kElementHeight};
    const bool muted = song.parts[w.scene][e].muted;
    draw.AddRectFilled(p, q, muted ? IM_COL32(42, 44, 50, 255) : IM_COL32(56, 60, 70, 255), 5.0F);
    draw.AddRectFilled(p, ImVec2{p.x + 5.0F, q.y}, element_color(element.type), 5.0F, ImDrawFlags_RoundCornersLeft);
    draw.AddRect(
      p,
      q,
      (e == w.element) ? IM_COL32(255, 214, 102, 255) : IM_COL32(95, 100, 115, 255),
      5.0F,
      0,
      (e == w.element) ? 2.0F : 1.0F);
    draw.PushClipRect(p, ImVec2{q.x - 6.0F, q.y}, true);
    draw.AddText(ImVec2{p.x + 12.0F, p.y + 5.0F}, IM_COL32(235, 236, 240, muted ? 120 : 255), element.name.c_str());
    draw.AddText(
      ImVec2{p.x + 12.0F, p.y + 23.0F},
      IM_COL32(150, 155, 168, 255),
      format<48>("%s%s", desc.label, muted ? " (muted)" : ""));
    draw.PopClipRect();
    if (desc.input != SignalKind::kNone)
    {
      // While a wire is being drawn, those that would take it stand out
      const bool takes = g.wiring < song.element_count and
        sound::describe(song.elements[g.wiring].type).output == desc.input and e != g.wiring;
      draw.AddCircleFilled(input(e), takes ? kPort + 2.0F : kPort - 1.0F, signal_color(desc.input));
    }
    if (desc.output != SignalKind::kNone)
    {
      draw.AddCircleFilled(output(e), (e == port) ? kPort + 2.0F : kPort - 1.0F, signal_color(desc.output));
    }
  }
  draw.PopClipRect();

  if (ImGui::BeginPopup("##element-menu"))
  {
    if (menu < song.element_count)
    {
      ImGui::TextDisabled("%s", song.elements[menu].name.c_str());
      bool& muted = song.parts[w.scene][menu].muted;
      if (ImGui::MenuItem("Muted in this scene", nullptr, &muted))
      {
        song_changed(app, muted ? "Mute" : "Unmute");
      }
      if (ImGui::MenuItem("Take its wires away"))
      {
        for (std::size_t i = song.wire_count; i-- > 0;)
        {
          if (const sound::Wire each = song.wires[i]; each.from == menu or each.to == menu)
          {
            static_cast<void>(sound::disconnect(song, each.from, each.to));
          }
        }
        song_changed(app, "Remove wires");
      }
      if (ImGui::MenuItem("Delete"))
      {
        delete_element(app, menu);
      }
    }
    ImGui::EndPopup();
  }
}

}  // namespace lvl::editor
