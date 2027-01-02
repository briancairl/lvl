/**
 * @copyright 2027-present Brian Cairl
 *
 * @file behavior_graph.cpp
 *
 * The open behavior as a tree: the step at the top, and under each step those that it goes through, from left to right.
 * A wire goes down from the middle of a step to each one under it, which has one at most.
 *
 * What is under a step comes along when that is dragged, and is in the order that it is drawn, so dragging a step past
 * another is what has it come first.
 */

// C++ Standard Library
#include <algorithm>
#include <array>
#include <cmath>

// Dear ImGui
#include <imgui.h>
#include <imgui_internal.h>

// LVL
#include "behaviors.hpp"

namespace lvl::editor
{
namespace
{

using behavior::Behavior;
using behavior::Children;
using behavior::Kind;
using behavior::kNodeWidth;
using behavior::kNone;
using behavior::kTitleHeight;
using behavior::Node;
using behavior::NodeType;

constexpr float kLetters = 14.0F;
constexpr float kPort = 5.0F;
/// How near the mouse has to be to a port, and to a wire
constexpr float kPortReach = 12.0F;
constexpr float kWireReach = 5.0F;
constexpr float kLeastZoom = 0.25F;
constexpr float kMostZoom = 2.0F;

constexpr ImU32 kInk = IM_COL32(20, 22, 26, 255);
constexpr ImU32 kText = IM_COL32(235, 236, 240, 255);
constexpr ImU32 kDim = IM_COL32(150, 155, 168, 255);
constexpr ImU32 kSelected = IM_COL32(255, 214, 102, 255);

[[nodiscard]] bool near(ImVec2 a, ImVec2 b, float reach)
{
  const float x = a.x - b.x;
  const float y = a.y - b.y;
  return x * x + y * y <= reach * reach;
}

[[nodiscard]] ImVec2 corner(const BehaviorGraph& g, const Node& node)
{
  return ImVec2{g.origin_x + (node.x - g.x) * g.zoom, g.origin_y + (node.y - g.y) * g.zoom};
}

/// A wire's corners: down, across and down again, so that those under one step share what they can
[[nodiscard]] std::array<ImVec2, 4> wire(const BehaviorGraph& g, ImVec2 from, ImVec2 to)
{
  if (std::abs(to.x - from.x) < 1.0F)
  {
    // Straight down, with no corners to draw on top of each other
    return {from, ImVec2{from.x, from.y + (to.y - from.y) / 3.0F}, ImVec2{from.x, to.y - (to.y - from.y) / 3.0F}, to};
  }
  const float middle = (to.y > from.y + 20.0F * g.zoom) ? from.y + 18.0F * g.zoom : 0.5F * (from.y + to.y);
  return {from, ImVec2{from.x, middle}, ImVec2{to.x, middle}, to};
}

/// What the mouse is over: where wires leave a step or come to it, else the step, else a wire
struct Pointed
{
  std::size_t port = kNone;
  std::size_t entry = kNone;
  std::size_t node = kNone;
  /// The step that the wire goes to
  std::size_t wire = kNone;
};

[[nodiscard]] Pointed find_pointed(const App& app, ImVec2 mouse)
{
  const Behavior& b = app.behavior.behavior;
  const BehaviorGraph& g = app.behavior.graph;
  const float reach = std::max(6.0F, kPortReach * g.zoom);
  Pointed out;
  // The last is drawn on top
  for (std::size_t n = b.node_count; n-- > 0;)
  {
    const Node& node = b.nodes[n];
    if (kind_of(node.type) != Kind::kAction and near(behavior_port(app, n), mouse, reach))
    {
      out.port = out.node = n;
      return out;
    }
    if (n != b.root and near(behavior_entry(app, n), mouse, reach * 0.8F))
    {
      out.entry = out.node = n;
      return out;
    }
    const ImVec2 at = corner(g, node);
    if (
      mouse.x >= at.x and mouse.x < at.x + kNodeWidth * g.zoom and mouse.y >= at.y and
      mouse.y < at.y + behavior::node_height(node) * g.zoom)
    {
      out.node = n;
      return out;
    }
  }
  for (std::size_t n = 0; n < b.node_count; ++n)
  {
    if (const std::size_t above = b.nodes[n].above(); above != kNone)
    {
      const auto line = wire(g, behavior_port(app, above), behavior_entry(app, n));
      // The last two pieces, as the first is shared with those next to it
      for (std::size_t i = 1; i + 1 < line.size(); ++i)
      {
        if (near(ImLineClosestPoint(line[i], line[i + 1], mouse), mouse, kWireReach))
        {
          out.wire = n;
        }
      }
    }
  }
  return out;
}

void zoom_by(BehaviorGraph& g, ImVec2 mouse, float wheel)
{
  const float zoom = std::clamp(g.zoom * std::pow(1.15F, wheel), kLeastZoom, kMostZoom);
  // What is under the mouse stays there
  g.x += (mouse.x - g.origin_x) * (1.0F / g.zoom - 1.0F / zoom);
  g.y += (mouse.y - g.origin_y) * (1.0F / g.zoom - 1.0F / zoom);
  g.zoom = zoom;
}

/// What a kind of step is known by from afar: an arrow for one after another, a question mark for the first that works,
/// and so on. <code>at</code> is its middle.
void draw_symbol(NodeType type, ImVec2 at, float z)
{
  ImDrawList& draw = *ImGui::GetWindowDrawList();
  const float thick = std::max(1.0F, 1.8F * z);
  const auto arrow = [&](float y) {
    const ImVec2 tip{at.x + 6.0F * z, at.y + y * z};
    draw.AddLine(ImVec2{at.x - 6.0F * z, tip.y}, tip, kInk, thick);
    draw.AddLine(ImVec2{tip.x - 4.0F * z, tip.y - 3.5F * z}, tip, kInk, thick);
    draw.AddLine(ImVec2{tip.x - 4.0F * z, tip.y + 3.5F * z}, tip, kInk, thick);
  };
  const auto letters = [&](const char* text) {
    const ImVec2 size = ImGui::GetFont()->CalcTextSizeA(kLetters * z, FLT_MAX, 0.0F, text);
    draw.AddText(ImGui::GetFont(), kLetters * z, ImVec2{at.x - 0.5F * size.x, at.y - 0.5F * size.y}, kInk, text);
  };
  switch (type)
  {
  case NodeType::kSequence:
    arrow(0.0F);
    break;
  case NodeType::kAll:
    arrow(-3.5F);
    arrow(3.5F);
    break;
  case NodeType::kFirst:
    letters("?");
    break;
  case NodeType::kRandom:
    draw.AddRect(
      ImVec2{at.x - 5.5F * z, at.y - 5.5F * z}, ImVec2{at.x + 5.5F * z, at.y + 5.5F * z}, kInk, 2.0F * z, 0, thick);
    for (const float d : {-2.5F, 0.0F, 2.5F})
    {
      draw.AddCircleFilled(ImVec2{at.x + d * z, at.y + d * z}, 1.2F * z, kInk);
    }
    break;
  case NodeType::kIf:
    draw.AddQuad(
      ImVec2{at.x, at.y - 6.0F * z},
      ImVec2{at.x + 6.0F * z, at.y},
      ImVec2{at.x, at.y + 6.0F * z},
      ImVec2{at.x - 6.0F * z, at.y},
      kInk,
      thick);
    break;
  case NodeType::kOn:
    letters("!");
    break;
  default:
    if (behavior::kind_of(type) == Kind::kDecorator)
    {
      draw.AddCircle(at, 5.0F * z, kInk, 0, thick);
    }
    else
    {
      draw.AddTriangleFilled(
        ImVec2{at.x - 4.0F * z, at.y - 5.0F * z},
        ImVec2{at.x - 4.0F * z, at.y + 5.0F * z},
        ImVec2{at.x + 5.0F * z, at.y},
        kInk);
    }
  }
}

void draw_node(const App& app, std::size_t n, const Pointed& pointed)
{
  const Behavior& b = app.behavior.behavior;
  const BehaviorGraph& g = app.behavior.graph;
  const Node& node = b.nodes[n];
  const float z = g.zoom;
  ImDrawList& draw = *ImGui::GetWindowDrawList();
  const ImVec2 p = corner(g, node);
  const ImVec2 q{p.x + kNodeWidth * z, p.y + behavior::node_height(node) * z};
  const ImU32 color = behavior_node_color(node.type);
  // What has to do with what is under it is round, and what is done is not
  const float round = ((behavior::kind_of(node.type) == Kind::kAction) ? 2.0F : 9.0F) * z;
  draw.AddRectFilled(p, q, IM_COL32(50, 53, 62, 255), round);
  draw.AddRectFilled(p, ImVec2{q.x, p.y + kTitleHeight * z}, color, round, ImDrawFlags_RoundCornersTop);
  const bool selected = n == app.behavior.node;
  draw.AddRect(p, q, selected ? kSelected : IM_COL32(95, 100, 115, 255), round, 0, selected ? 2.0F : 1.0F);
  const auto line = [&](float x, float y, ImU32 ink, const char* text) {
    draw.AddText(ImGui::GetFont(), kLetters * z, ImVec2{p.x + x * z, p.y + y * z}, ink, text);
  };
  if (n == b.root)
  {
    line(2.0F, -18.0F, IM_COL32(150, 220, 150, 255), "Starts here");
  }
  draw_symbol(node.type, ImVec2{p.x + 15.0F * z, p.y + 0.5F * kTitleHeight * z}, z);
  draw.PushClipRect(p, ImVec2{q.x - 4.0F * z, q.y - 2.0F * z}, true);
  line(28.0F, 5.0F, kInk, behavior::type_label(node.type));
  const FixedString<192> does = behavior::summary(node);
  constexpr float kLeft = 9.0F;
  float y = kTitleHeight + 4.0F;
  const bool named = behavior::is_named(node);
  if (named)
  {
    line(kLeft, y, kDim, node.name.c_str());
    y += behavior::kLineHeight;
  }
  if (!does.empty())
  {
    // As many lines as there is room for, and none of them cut through
    draw.PushClipRect(p, ImVec2{q.x, p.y + (y + 2.0F * kLetters + 1.0F) * z}, true);
    draw.AddText(
      ImGui::GetFont(),
      kLetters * z,
      ImVec2{p.x + kLeft * z, p.y + y * z},
      kText,
      does.c_str(),
      nullptr,
      (kNodeWidth - 1.6F * kLeft) * z);
    draw.PopClipRect();
  }
  draw.PopClipRect();

  const auto dot = [&](ImVec2 at, bool over, ImU32 fill) {
    draw.AddCircleFilled(at, (over ? kPort + 2.0F : kPort) * z, fill);
    draw.AddCircle(at, (over ? kPort + 2.0F : kPort) * z, kInk);
  };
  if (n != b.root)
  {
    dot(behavior_entry(app, n), pointed.entry == n, IM_COL32(200, 204, 214, 255));
  }
  if (behavior::kind_of(node.type) != Kind::kAction)
  {
    dot(behavior_port(app, n), pointed.port == n, color);
  }
}

void draw_wires(const App& app, const Pointed& pointed)
{
  const Behavior& b = app.behavior.behavior;
  const BehaviorGraph& g = app.behavior.graph;
  ImDrawList& draw = *ImGui::GetWindowDrawList();
  const float width = std::max(1.5F, 2.0F * g.zoom);
  for (std::size_t above = 0; above < b.node_count; ++above)
  {
    const Children under = behavior::children_of(b, above);
    for (std::size_t i = 0; i < under.count; ++i)
    {
      const std::size_t n = under.nodes[i];
      const bool over = pointed.wire == n;
      const auto line = wire(g, behavior_port(app, above), behavior_entry(app, n));
      draw.AddPolyline(
        line.data(),
        static_cast<int>(line.size()),
        over ? IM_COL32(255, 230, 150, 255) : behavior_node_color(b.nodes[above].type),
        0,
        over ? width + 1.0F : width);
      // Which comes first is what it all goes by, so it is said and not only shown. Of any one, or all, it does not
      // matter
      const NodeType type = b.nodes[above].type;
      if (under.count > 1 and (type == NodeType::kSequence or type == NodeType::kFirst))
      {
        draw.AddText(
          ImGui::GetFont(),
          (kLetters - 2.0F) * g.zoom,
          ImVec2{line[3].x + 5.0F * g.zoom, line[3].y - 19.0F * g.zoom},
          kDim,
          format<8>("%zu", i + 1));
      }
    }
  }
  if (g.wiring < b.node_count)
  {
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const auto line =
      g.upwards ? wire(g, mouse, behavior_entry(app, g.wiring)) : wire(g, behavior_port(app, g.wiring), mouse);
    draw.AddPolyline(line.data(), static_cast<int>(line.size()), kSelected, 0, width);
  }
}

/// What a step can be added as, where it was asked for. One asked for by letting go of a wire there is wired to it.
void add_menu(App& app)
{
  BehaviorGraph& g = app.behavior.graph;
  ImGui::TextDisabled("Add a step");
  NodeType type = NodeType::kSequence;
  // What another is to be under has to have room for it
  const bool above = g.upwards and g.menu != kNone;
  if (!behavior_type_menu(type, !above))
  {
    return;
  }
  const std::size_t from = g.menu;
  const std::size_t added = add_behavior_node(
    app, type, g.menu_x - 0.5F * kNodeWidth, above ? g.menu_y - behavior::node_height(Node{.type = type}) : g.menu_y);
  if (added != kNone and from < app.behavior.behavior.node_count)
  {
    put_behavior_node(app, above ? from : added, above ? added : from);
  }
}

void node_menu(App& app)
{
  BehaviorWindow& w = app.behavior;
  Behavior& b = w.behavior;
  const std::size_t n = w.graph.menu;
  if (n >= b.node_count)
  {
    return;
  }
  ImGui::TextDisabled("%s", b.nodes[n].name.c_str());
  if (ImGui::MenuItem("Start here", nullptr, b.root == n, b.root != n))
  {
    behavior::set_root(b, n);
    behavior_changed(app, "Start");
  }
  ImGui::SetItemTooltip("Has it be the one at the top, which the game begins with in every tick");
  if (ImGui::BeginMenu("Put a step above it", b.root == n or b.nodes[n].above() != kNone))
  {
    NodeType type = NodeType::kSequence;
    if (behavior_type_menu(type, false))
    {
      const std::size_t above = b.nodes[n].above();
      const float x = b.nodes[n].x;
      const float y = b.nodes[n].y;
      if (const std::size_t added = add_behavior_node(app, type, x, y); added != kNone)
      {
        // Everything further down makes way for it
        for (std::size_t each = 0; each < b.node_count; ++each)
        {
          b.nodes[each].y += behavior::is_under(b, each, n) ? behavior::node_height(b.nodes[added]) + 46.0F : 0.0F;
        }
        if (b.root == n)
        {
          behavior::set_root(b, added);
        }
        b.nodes[n].parent = 0xFFFF;
        put_behavior_node(app, added, above);
        put_behavior_node(app, n, added);
      }
    }
    ImGui::EndMenu();
  }
  if (ImGui::MenuItem("Duplicate", nullptr))
  {
    if (const std::size_t added = behavior::duplicate_tree(b, n); added != kNone)
    {
      w.node = added;
      behavior_changed(app, "Duplicate steps");
    }
    else
    {
      w.message.assign(format<256>("A behavior has room for %zu steps.", behavior::kMaxNodes));
    }
  }
  ImGui::SetItemTooltip("With all that is under it");
  if (ImGui::MenuItem("Take it out from there", nullptr, false, b.nodes[n].above() != kNone))
  {
    put_behavior_node(app, n, kNone);
  }
  ImGui::Separator();
  if (ImGui::MenuItem("Delete", "Del", false, b.node_count > 1))
  {
    delete_behavior_node(app, n, false);
  }
  else if (ImGui::MenuItem("Delete with all under it", "Shift+Del", false, b.node_count > 1))
  {
    delete_behavior_node(app, n, true);
  }
}

}  // namespace

ImU32 behavior_node_color(NodeType type)
{
  switch (behavior::kind_of(type))
  {
  case Kind::kComposite:
    return IM_COL32(240, 190, 96, 255);
  case Kind::kDecorator:
    return (type == NodeType::kOn) ? IM_COL32(238, 140, 120, 255)
      : (type == NodeType::kIf)    ? IM_COL32(190, 150, 235, 255)
                                   : IM_COL32(120, 176, 240, 255);
  case Kind::kAction:
    break;
  }
  return IM_COL32(128, 205, 140, 255);
}

bool behavior_type_menu(NodeType& chosen, bool with_actions)
{
  bool any = false;
  const auto group = [&](const char* label, NodeType first, NodeType last) {
    ImGui::SeparatorText(label);
    for (auto t = static_cast<std::size_t>(first); t <= static_cast<std::size_t>(last); ++t)
    {
      const auto type = static_cast<NodeType>(t);
      const ImVec2 at = ImGui::GetCursorScreenPos();
      const float side = ImGui::GetTextLineHeight();
      if (ImGui::MenuItem(format<64>("    %s", behavior::type_label(type))))
      {
        chosen = type;
        any = true;
      }
      // The color that it has on the canvas, with its symbol
      ImGui::GetWindowDrawList()->AddRectFilled(
        at, ImVec2{at.x + side * 1.4F, at.y + side}, behavior_node_color(type), 3.0F);
      draw_symbol(type, ImVec2{at.x + side * 0.7F, at.y + side * 0.5F}, 0.85F);
      ImGui::SetItemTooltip("%s", behavior::type_help(type));
    }
  };
  group("What is done, in which order", NodeType::kSequence, NodeType::kRandom);
  group("When, and for how long", NodeType::kIf, NodeType::kSteady);
  if (with_actions)
  {
    group("Something to do", NodeType::kWait, NodeType::kHeal);
  }
  return any;
}

ImVec2 behavior_port(const App& app, std::size_t node)
{
  const BehaviorGraph& g = app.behavior.graph;
  const Node& n = app.behavior.behavior.nodes[node];
  const ImVec2 p = corner(g, n);
  return ImVec2{p.x + 0.5F * kNodeWidth * g.zoom, p.y + behavior::node_height(n) * g.zoom};
}

ImVec2 behavior_entry(const App& app, std::size_t node)
{
  const BehaviorGraph& g = app.behavior.graph;
  const ImVec2 p = corner(g, app.behavior.behavior.nodes[node]);
  return ImVec2{p.x + 0.5F * kNodeWidth * g.zoom, p.y};
}

void show_behavior_node(App& app, std::size_t node)
{
  BehaviorGraph& g = app.behavior.graph;
  const Node& n = app.behavior.behavior.nodes[node];
  g.x = n.x + 0.5F * (kNodeWidth - g.width / g.zoom);
  g.y = n.y + 0.5F * (behavior::node_height(n) - g.height / g.zoom);
}

void behavior_graph(App& app)
{
  BehaviorWindow& w = app.behavior;
  BehaviorGraph& g = w.graph;
  Behavior& b = w.behavior;
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const ImVec2 room = ImGui::GetContentRegionAvail();
  const ImVec2 size{std::max(100.0F, room.x), std::max(100.0F, room.y)};
  g.origin_x = at.x;
  g.origin_y = at.y;
  g.width = size.x;
  g.height = size.y;
  if (g.show_all)
  {
    g.show_all = false;
    show_whole_behavior(app);
  }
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
    if (pointed.port != kNone or pointed.entry != kNone)
    {
      g.upwards = pointed.port == kNone;
      g.wiring = g.upwards ? pointed.entry : pointed.port;
    }
    else if (pointed.node != kNone)
    {
      g.moving = w.node = pointed.node;
      g.from_x = b.nodes[pointed.node].x;
      g.from_y = b.nodes[pointed.node].y;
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
    else if (pointed.wire != kNone)
    {
      put_behavior_node(app, pointed.wire, kNone);
    }
    else
    {
      ask_what_to_add(kNone);
    }
  }

  // Dragging
  if (g.moving < b.node_count)
  {
    // Not at the first pixel, or selecting one would be a change
    const ImVec2 from = ImGui::GetIO().MouseClickedPos[ImGuiMouseButton_Left];
    const Node& moved = b.nodes[g.moving];
    const float x = std::round(g.from_x + (mouse.x - from.x) / g.zoom) - moved.x;
    const float y = std::round(g.from_y + (mouse.y - from.y) / g.zoom) - moved.y;
    const bool far = !near(from, mouse, 3.0F) or moved.x != g.from_x or moved.y != g.from_y;
    if (far and (x != 0.0F or y != 0.0F))
    {
      const bool alone = ImGui::GetIO().KeyShift;
      for (std::size_t n = 0; n < b.node_count; ++n)
      {
        if (n == g.moving or (!alone and behavior::is_under(b, n, g.moving)))
        {
          b.nodes[n].x += x;
          b.nodes[n].y += y;
        }
      }
      behavior_changed(app, "Move step");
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
    if (g.wiring < b.node_count)
    {
      // Letting go anywhere on a step will do; on nothing, it asks for what is to be there
      if (pointed.node != kNone and pointed.node != g.wiring)
      {
        put_behavior_node(app, g.upwards ? g.wiring : pointed.node, g.upwards ? pointed.node : g.wiring);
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
  for (std::size_t n = 0; n < b.node_count; ++n)
  {
    draw_node(app, n, pointed);
  }
  draw.PopClipRect();
  // Once the mouse rests there, or it would be in the way of whatever it is on its way to
  if (
    pointed.node != kNone and g.wiring == kNone and g.moving == kNone and
    ImGui::IsItemHovered(ImGuiHoveredFlags_Stationary | ImGuiHoveredFlags_DelayNormal) and ImGui::BeginTooltip())
  {
    const FixedString<192> does = behavior::summary(b.nodes[pointed.node]);
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 26.0F);
    if (!does.empty())
    {
      ImGui::TextUnformatted(does.c_str());
      ImGui::Spacing();
    }
    ImGui::TextUnformatted(behavior::type_help(b.nodes[pointed.node].type));
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
  }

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

void show_whole_behavior(App& app)
{
  const Behavior& b = app.behavior.behavior;
  BehaviorGraph& g = app.behavior.graph;
  ImVec2 least{FLT_MAX, FLT_MAX};
  ImVec2 most{-FLT_MAX, -FLT_MAX};
  for (const Node& node : b.all_nodes())
  {
    least = ImVec2{std::min(least.x, node.x), std::min(least.y, node.y)};
    most = ImVec2{std::max(most.x, node.x + kNodeWidth), std::max(most.y, node.y + behavior::node_height(node))};
  }
  const float width = most.x - least.x + 60.0F;
  const float height = most.y - least.y + 80.0F;
  g.zoom = std::clamp(std::min(g.width / width, g.height / height), 0.5F, 1.0F);
  // From the top, and around where it starts if it does not all fit
  const float middle = (width * g.zoom > g.width) ? b.nodes[b.root].x + 0.5F * kNodeWidth : 0.5F * (least.x + most.x);
  g.x = middle - 0.5F * g.width / g.zoom;
  g.y = least.y - 50.0F;
}

}  // namespace lvl::editor
