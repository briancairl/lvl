/**
 * @copyright 2027-present Brian Cairl
 *
 * @file dialogue_graph.cpp
 *
 * The open dialogue as a graph: its steps as boxes on a canvas, and the wires between them, each from one way out of a
 * step to the step that it leads to. A way out has one wire at most, and a step any number that come to it.
 */

// C++ Standard Library
#include <algorithm>
#include <array>
#include <cmath>

// Dear ImGui
#include <imgui.h>
#include <imgui_internal.h>

// LVL
#include "dialogues.hpp"

namespace lvl::editor
{
namespace
{

using dialogue::kNodeWidth;
using dialogue::kNone;
using dialogue::kTitleHeight;
using dialogue::Link;
using dialogue::Node;
using dialogue::NodeType;

constexpr float kLetters = 14.0F;
constexpr float kPort = 5.0F;
/// How near the mouse has to be to a port, and to a wire
constexpr float kPortReach = 11.0F;
constexpr float kWireReach = 6.0F;
constexpr float kLeastZoom = 0.3F;
constexpr float kMostZoom = 2.0F;

constexpr ImU32 kText = IM_COL32(235, 236, 240, 255);
constexpr ImU32 kDim = IM_COL32(150, 155, 168, 255);
constexpr ImU32 kSelected = IM_COL32(255, 214, 102, 255);

/// A wire's curve, leaving and arriving level
struct Curve
{
  ImVec2 a;
  ImVec2 b;
  ImVec2 c;
  ImVec2 d;
};

[[nodiscard]] Curve curve(ImVec2 from, ImVec2 to, float zoom)
{
  const float bend = std::max(40.0F * zoom, std::abs(to.x - from.x) * 0.5F);
  return {from, ImVec2{from.x + bend, from.y}, ImVec2{to.x - bend, to.y}, to};
}

[[nodiscard]] bool near(ImVec2 a, ImVec2 b, float reach)
{
  const float x = a.x - b.x;
  const float y = a.y - b.y;
  return x * x + y * y <= reach * reach;
}

[[nodiscard]] ImVec2 corner(const DialogueGraph& g, const Node& node)
{
  return ImVec2{g.origin_x + (node.x - g.x) * g.zoom, g.origin_y + (node.y - g.y) * g.zoom};
}

/// A way out of a step
struct Port
{
  std::size_t node = kNone;
  std::size_t port = 0;

  friend bool operator==(const Port&, const Port&) = default;
};

/// What the mouse is over: the way out of a step, else a step, else a wire
struct Pointed
{
  Port port;
  std::size_t node = kNone;
  Port wire;
};

[[nodiscard]] Pointed find_pointed(const App& app, ImVec2 mouse)
{
  const dialogue::Dialogue& d = app.dialogue.dialogue;
  const DialogueGraph& g = app.dialogue.graph;
  Pointed out;
  // The last is drawn on top
  for (std::size_t n = d.node_count; n-- > 0;)
  {
    for (std::size_t p = 0; p < dialogue::port_count(d.nodes[n]); ++p)
    {
      if (near(dialogue_port(app, n, p), mouse, std::max(6.0F, kPortReach * g.zoom)))
      {
        out.port = {n, p};
        out.node = n;
        return out;
      }
    }
    const ImVec2 at = corner(g, d.nodes[n]);
    if (
      mouse.x >= at.x and mouse.x < at.x + kNodeWidth * g.zoom and mouse.y >= at.y and
      mouse.y < at.y + dialogue::node_height(d.nodes[n]) * g.zoom)
    {
      out.node = n;
      return out;
    }
  }
  for (std::size_t n = 0; n < d.node_count; ++n)
  {
    for (std::size_t p = 0; p < dialogue::port_count(d.nodes[n]); ++p)
    {
      const std::size_t to = dialogue::link_of(d.nodes[n], p).node();
      if (to == kNone)
      {
        continue;
      }
      const Curve c = curve(dialogue_port(app, n, p), dialogue_entry(app, to), g.zoom);
      if (near(ImBezierCubicClosestPointCasteljau(c.a, c.b, c.c, c.d, mouse, 1.25F), mouse, kWireReach))
      {
        out.wire = {n, p};
      }
    }
  }
  return out;
}

void zoom_by(DialogueGraph& g, ImVec2 mouse, float wheel)
{
  const float zoom = std::clamp(g.zoom * std::pow(1.15F, wheel), kLeastZoom, kMostZoom);
  // What is under the mouse stays there
  g.x += (mouse.x - g.origin_x) * (1.0F / g.zoom - 1.0F / zoom);
  g.y += (mouse.y - g.origin_y) * (1.0F / g.zoom - 1.0F / zoom);
  g.zoom = zoom;
}

/// A line of text, cut off at the right
void draw_line(const DialogueGraph& g, ImVec2 corner, float x, float y, ImU32 color, const char* text)
{
  ImGui::GetWindowDrawList()->AddText(
    ImGui::GetFont(), kLetters * g.zoom, ImVec2{corner.x + x * g.zoom, corner.y + y * g.zoom}, color, text);
}

void draw_node(const App& app, std::size_t n, const Pointed& pointed)
{
  const dialogue::Dialogue& d = app.dialogue.dialogue;
  const DialogueGraph& g = app.dialogue.graph;
  const Node& node = d.nodes[n];
  const float z = g.zoom;
  ImDrawList& draw = *ImGui::GetWindowDrawList();
  const ImVec2 p = corner(g, node);
  const ImVec2 q{p.x + kNodeWidth * z, p.y + dialogue::node_height(node) * z};
  const ImU32 color = dialogue_node_color(node.type);
  const float round = 5.0F * z;
  draw.AddRectFilled(p, q, IM_COL32(50, 53, 62, 255), round);
  draw.AddRectFilled(p, ImVec2{q.x, p.y + kTitleHeight * z}, color, round, ImDrawFlags_RoundCornersTop);
  const bool selected = n == app.dialogue.node;
  draw.AddRect(p, q, selected ? kSelected : IM_COL32(95, 100, 115, 255), round, 0, selected ? 2.0F : 1.0F);
  if (n == d.start)
  {
    draw_line(g, p, 2.0F, -18.0F, IM_COL32(150, 220, 150, 255), "Start");
  }

  draw.PushClipRect(p, ImVec2{q.x - 12.0F * z, q.y - 4.0F * z}, true);
  const bool by_player =
    (node.type == NodeType::kSay or node.type == NodeType::kGive) and node.speaker == dialogue::Speaker::kPlayer;
  draw_line(
    g,
    p,
    12.0F,
    5.0F,
    IM_COL32(20, 22, 26, 255),
    format<128>("%s%s: %s", by_player ? "Player: " : "", dialogue::type_label(node.type), node.name.c_str()));
  constexpr float kLeft = 12.0F;
  constexpr float kTop = kTitleHeight + 5.0F;
  switch (node.type)
  {
  case NodeType::kSay:
    // As many lines as there is room for, and none of them cut through
    draw.PushClipRect(p, ImVec2{q.x, p.y + (kTop + static_cast<float>(dialogue::kTextLines) * kLetters) * z}, true);
    draw.AddText(
      ImGui::GetFont(),
      kLetters * z,
      ImVec2{p.x + kLeft * z, p.y + kTop * z},
      node.text.empty() ? kDim : kText,
      node.text.empty() ? "(nothing yet)" : node.text.c_str(),
      nullptr,
      (kNodeWidth - 2.0F * kLeft) * z);
    draw.PopClipRect();
    break;
  case NodeType::kChoose:
  case NodeType::kBranch:
    for (std::size_t i = 0; i < dialogue::port_count(node); ++i)
    {
      const float y = kTop + static_cast<float>(i) * dialogue::kLineHeight;
      if (i == node.exit_count)
      {
        draw_line(g, p, kLeft, y, kDim, "otherwise");
        continue;
      }
      const dialogue::Exit& exit = node.exits[i];
      const FixedString<160> asks = condition_text(d, exit.condition);
      if (node.type == NodeType::kBranch)
      {
        draw_line(g, p, kLeft, y, kText, asks.empty() ? "always" : asks.c_str());
        continue;
      }
      // That there is more to an answer, which its fields have
      const char* const mark = (!asks.empty() and exit.once) ? "?1 " : !asks.empty() ? "? " : exit.once ? "1 " : "";
      draw_line(
        g,
        p,
        kLeft,
        y,
        exit.text.empty() ? kDim : kText,
        format<256>("%s%s", mark, exit.text.empty() ? "(nothing yet)" : exit.text.c_str()));
    }
    break;
  case NodeType::kRemember:
    draw_line(
      g,
      p,
      kLeft,
      kTop,
      kText,
      format<128>(node.adds ? "%s %+d" : "%s = %d", d.facts[node.fact].name.c_str(), static_cast<int>(node.value)));
    break;
  case NodeType::kEvent:
    draw_line(
      g,
      p,
      kLeft,
      kTop,
      node.event.empty() ? kDim : kText,
      node.event.empty() ? "(nothing yet)" : format<256>("%s %s", node.event.c_str(), node.argument.c_str()));
    break;
  case NodeType::kGive:
    draw_line(
      g,
      p,
      kLeft,
      kTop,
      node.item.empty() ? kDim : kText,
      !node.item.empty() ? node.item.c_str()
        : by_player      ? "(what the player picks)"
                         : "(nothing yet)");
    draw_line(g, p, kLeft, kTop + dialogue::kLineHeight, kDim, "if nothing was given");
    break;
  case NodeType::kEnd:
    draw_line(
      g, p, kLeft, kTop, kDim, (node.next.node() == kNone) ? "next time: from the start" : "next time: on from there");
    break;
  }
  draw.PopClipRect();

  draw.AddCircleFilled(dialogue_entry(app, n), (kPort - 1.0F) * z, IM_COL32(200, 204, 214, 255));
  for (std::size_t i = 0; i < dialogue::port_count(node); ++i)
  {
    const bool over = pointed.port == Port{n, i};
    const ImVec2 at = dialogue_port(app, n, i);
    draw.AddCircleFilled(at, (over ? kPort + 2.0F : kPort) * z, color);
    draw.AddCircle(at, (over ? kPort + 2.0F : kPort) * z, IM_COL32(20, 22, 26, 255));
  }
}

void draw_wires(const App& app, const Pointed& pointed)
{
  const dialogue::Dialogue& d = app.dialogue.dialogue;
  const DialogueGraph& g = app.dialogue.graph;
  ImDrawList& draw = *ImGui::GetWindowDrawList();
  const float width = std::max(1.5F, 2.5F * g.zoom);
  for (std::size_t n = 0; n < d.node_count; ++n)
  {
    for (std::size_t p = 0; p < dialogue::port_count(d.nodes[n]); ++p)
    {
      const std::size_t to = dialogue::link_of(d.nodes[n], p).node();
      if (to == kNone or (g.wiring == n and g.port == p))
      {
        continue;
      }
      const Curve c = curve(dialogue_port(app, n, p), dialogue_entry(app, to), g.zoom);
      // Where it is over until the next time, the wire is fainter, as it is not gone on with
      const ImU32 color = (pointed.wire == Port{n, p}) ? IM_COL32(255, 230, 150, 255)
        : (d.nodes[n].type == NodeType::kEnd)          ? IM_COL32(150, 155, 168, 110)
                                                       : dialogue_node_color(d.nodes[n].type);
      draw.AddBezierCubic(c.a, c.b, c.c, c.d, color, width);
    }
  }
  if (g.wiring < d.node_count)
  {
    const Curve c = curve(dialogue_port(app, g.wiring, g.port), ImGui::GetIO().MousePos, g.zoom);
    draw.AddBezierCubic(c.a, c.b, c.c, c.d, kSelected, width);
  }
}

/// What a step can be added as, where it was asked for. One asked for by letting go of a wire there is wired to it.
void add_menu(App& app)
{
  DialogueGraph& g = app.dialogue.graph;
  ImGui::TextDisabled("Add a step");
  for (std::size_t t = 0; t < dialogue::kNodeTypeCount; ++t)
  {
    const auto type = static_cast<NodeType>(t);
    if (ImGui::MenuItem(dialogue::type_label(type)))
    {
      const std::size_t added = add_dialogue_node(app, type, g.menu_x, g.menu_y - kTitleHeight * 0.5F);
      dialogue::Dialogue& d = app.dialogue.dialogue;
      if (added != kNone and g.menu < d.node_count and g.port < dialogue::port_count(d.nodes[g.menu]))
      {
        dialogue::link_of(d.nodes[g.menu], g.port) = Link{added};
        dialogue_changed(app, "Add step");
      }
    }
    ImGui::SetItemTooltip("%s", dialogue_node_help(type));
  }
}

void node_menu(App& app)
{
  DialogueWindow& w = app.dialogue;
  const std::size_t n = w.graph.menu;
  if (n >= w.dialogue.node_count)
  {
    return;
  }
  ImGui::TextDisabled("%s", w.dialogue.nodes[n].name.c_str());
  if (ImGui::MenuItem("Start here", nullptr, w.dialogue.start == n, w.dialogue.start != n))
  {
    w.dialogue.start = n;
    dialogue_changed(app, "Start");
  }
  ImGui::SetItemTooltip("Where two that have never spoken begin");
  if (ImGui::MenuItem("Duplicate"))
  {
    if (const std::size_t added = dialogue::duplicate_node(w.dialogue, n); added != kNone)
    {
      w.node = added;
      dialogue_changed(app, "Duplicate step");
    }
  }
  if (ImGui::MenuItem("Take its wires away"))
  {
    for (Node& node : w.dialogue.all_nodes())
    {
      for (std::size_t p = 0; p < dialogue::port_count(node); ++p)
      {
        Link& link = dialogue::link_of(node, p);
        link = (&node == &w.dialogue.nodes[n] or link.node() == n) ? Link{} : link;
      }
    }
    dialogue_changed(app, "Remove wires");
  }
  if (ImGui::MenuItem("Delete", "Del", false, w.dialogue.node_count > 1))
  {
    delete_dialogue_node(app, n);
  }
}

}  // namespace

ImU32 dialogue_node_color(NodeType type)
{
  constexpr std::array<ImU32, dialogue::kNodeTypeCount> kColors = {
    IM_COL32(120, 176, 240, 255),
    IM_COL32(240, 190, 96, 255),
    IM_COL32(190, 150, 235, 255),
    IM_COL32(128, 205, 140, 255),
    IM_COL32(238, 140, 120, 255),
    IM_COL32(110, 205, 205, 255),
    IM_COL32(168, 172, 184, 255)};
  return kColors[static_cast<std::size_t>(type)];
}

ImVec2 dialogue_port(const App& app, std::size_t node, std::size_t port)
{
  const DialogueGraph& g = app.dialogue.graph;
  const Node& n = app.dialogue.dialogue.nodes[node];
  const ImVec2 p = corner(g, n);
  return ImVec2{p.x + kNodeWidth * g.zoom, p.y + dialogue::port_y(n, port) * g.zoom};
}

ImVec2 dialogue_entry(const App& app, std::size_t node)
{
  const DialogueGraph& g = app.dialogue.graph;
  const ImVec2 p = corner(g, app.dialogue.dialogue.nodes[node]);
  return ImVec2{p.x, p.y + kTitleHeight * 0.5F * g.zoom};
}

void show_dialogue_node(App& app, std::size_t node)
{
  DialogueGraph& g = app.dialogue.graph;
  const Node& n = app.dialogue.dialogue.nodes[node];
  g.x = n.x + 0.5F * (kNodeWidth - g.width / g.zoom);
  g.y = n.y + 0.5F * (dialogue::node_height(n) - g.height / g.zoom);
}

void dialogue_graph(App& app)
{
  DialogueWindow& w = app.dialogue;
  DialogueGraph& g = w.graph;
  dialogue::Dialogue& d = w.dialogue;
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const ImVec2 room = ImGui::GetContentRegionAvail();
  const ImVec2 size{std::max(100.0F, room.x), std::max(100.0F, room.y)};
  g.origin_x = at.x;
  g.origin_y = at.y;
  g.width = size.x;
  g.height = size.y;
  const ImVec2 mouse = ImGui::GetIO().MousePos;
  ImDrawList& draw = *ImGui::GetWindowDrawList();
  ImGui::InvisibleButton(
    "##canvas",
    size,
    ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
  ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
  const bool hovered = ImGui::IsItemHovered();
  if (const float wheel = ImGui::GetIO().MouseWheel; hovered and wheel != 0.0F)
  {
    zoom_by(g, mouse, wheel);
  }
  const Pointed pointed = hovered ? find_pointed(app, mouse) : Pointed{};

  // Pressing
  if (ImGui::IsItemActivated() and ImGui::IsMouseClicked(ImGuiMouseButton_Left))
  {
    if (pointed.port.node != kNone)
    {
      g.wiring = pointed.port.node;
      g.port = pointed.port.port;
    }
    else if (pointed.node != kNone)
    {
      g.moving = w.node = pointed.node;
      g.from_x = d.nodes[pointed.node].x;
      g.from_y = d.nodes[pointed.node].y;
    }
  }
  const auto ask_what_to_add = [&](std::size_t from) {
    g.menu = from;
    g.menu_x = g.x + (mouse.x - at.x) / g.zoom;
    g.menu_y = g.y + (mouse.y - at.y) / g.zoom;
    ImGui::OpenPopup("##add-menu");
  };
  const ImVec2 dragged = ImGui::GetMouseDragDelta(ImGuiMouseButton_Right);
  if (hovered and ImGui::IsMouseReleased(ImGuiMouseButton_Right) and near(dragged, ImVec2{}, 3.0F))
  {
    if (pointed.node != kNone)
    {
      g.menu = w.node = pointed.node;
      ImGui::OpenPopup("##node-menu");
    }
    else if (pointed.wire.node != kNone)
    {
      dialogue::link_of(d.nodes[pointed.wire.node], pointed.wire.port) = Link{};
      dialogue_changed(app, "Remove wire");
    }
    else
    {
      ask_what_to_add(kNone);
    }
  }

  // Dragging
  if (g.moving < d.node_count)
  {
    // Not at the first pixel, or selecting one would be a change
    const ImVec2 from = ImGui::GetIO().MouseClickedPos[ImGuiMouseButton_Left];
    Node& moved = d.nodes[g.moving];
    const float x = std::round(g.from_x + (mouse.x - from.x) / g.zoom);
    const float y = std::round(g.from_y + (mouse.y - from.y) / g.zoom);
    const bool far = !near(from, mouse, 3.0F) or moved.x != g.from_x or moved.y != g.from_y;
    if (far and (moved.x != x or moved.y != y))
    {
      moved.x = x;
      moved.y = y;
      dialogue_changed(app, "Move step");
    }
  }
  // How far the mouse came before it was pressed is no dragging
  else if (g.wiring == kNone and ImGui::IsItemActive() and !ImGui::IsItemActivated())
  {
    g.x -= ImGui::GetIO().MouseDelta.x / g.zoom;
    g.y -= ImGui::GetIO().MouseDelta.y / g.zoom;
  }
  if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
  {
    if (g.wiring < d.node_count and g.port < dialogue::port_count(d.nodes[g.wiring]))
    {
      // Letting go anywhere on a step will do; on nothing, it asks for what is to be there
      Link& link = dialogue::link_of(d.nodes[g.wiring], g.port);
      const bool back = pointed.port == Port{g.wiring, g.port};
      if (pointed.node != kNone and !back and link.node() != pointed.node)
      {
        link = Link{pointed.node};
        dialogue_changed(app, "Add wire");
      }
      else if (pointed.node == kNone and hovered)
      {
        ask_what_to_add(g.wiring);
      }
    }
    g.wiring = g.moving = kNone;
  }

  // Drawing
  draw.PushClipRect(at, ImVec2{at.x + size.x, at.y + size.y}, true);
  draw.AddRectFilled(at, ImVec2{at.x + size.x, at.y + size.y}, IM_COL32(28, 30, 35, 255));
  const float dots = ((g.zoom < 0.6F) ? 100.0F : 25.0F) * g.zoom;
  for (float x = at.x - std::fmod(g.x * g.zoom, dots); x < at.x + size.x; x += dots)
  {
    for (float y = at.y - std::fmod(g.y * g.zoom, dots); y < at.y + size.y; y += dots)
    {
      draw.AddRectFilled(ImVec2{x, y}, ImVec2{x + 1.0F, y + 1.0F}, IM_COL32(255, 255, 255, 28));
    }
  }
  draw_wires(app, pointed);
  for (std::size_t n = 0; n < d.node_count; ++n)
  {
    draw_node(app, n, pointed);
  }
  draw.PopClipRect();

  if (ImGui::BeginPopup("##add-menu"))
  {
    add_menu(app);
    ImGui::EndPopup();
  }
  if (ImGui::BeginPopup("##node-menu"))
  {
    node_menu(app);
    ImGui::EndPopup();
  }
}

}  // namespace lvl::editor
