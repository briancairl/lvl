/**
 * @copyright 2027-present Brian Cairl
 *
 * @file dialogue.cpp
 */

// C++ Standard Library
#include <algorithm>
#include <utility>

// LVL
#include "lvl/core/logging.hpp"
#include "lvl/dialogue/dialogue.hpp"
#include "lvl/level/game_object.hpp"

namespace lvl::dialogue
{
namespace
{

constexpr float kColumnGap = 70.0F;
constexpr float kRowGap = 24.0F;

/// The first of "say", "say_2", ... that <code>taken</code> does not say is
template <typename TakenT> [[nodiscard]] Name free_name(std::string_view like, TakenT&& taken)
{
  Name name{like};
  for (int n = 2; taken(name.view()); ++n)
  {
    name.assign(format<64>("%.*s_%d", static_cast<int>(std::min<std::size_t>(like.size(), 56)), like.data(), n));
  }
  return name;
}

[[nodiscard]] Name free_node_name(const Dialogue& d, std::string_view like)
{
  return free_name(like, [&d](std::string_view name) { return find_node(d, name) != kNone; });
}

/// Calls <code>fn</code> with each condition of a step, which only answers and cases have
template <typename NodeT, typename Fn> void each_condition(NodeT& node, Fn&& fn)
{
  for (std::size_t i = 0; i < node.exit_count; ++i)
  {
    fn(node.exits[i].condition);
  }
}

/// Goes on by itself, without anybody having to do anything first
[[nodiscard]] bool is_silent(const Node& node)
{
  return node.type == NodeType::kBranch or node.type == NodeType::kRemember or node.type == NodeType::kEvent or
    node.type == NodeType::kGive;
}

/// The first way out of a step that can be gone by in silence. Having given something, the player was asked for it; if
/// they have nothing to give they are not
[[nodiscard]] std::size_t first_silent_port(const Node& node)
{
  return (node.type == NodeType::kGive and node.speaker == Speaker::kPlayer) ? 1 : 0;
}

/// Whether going on from a step by silent ones alone comes back to it
[[nodiscard]] bool goes_around(const Dialogue& d, std::size_t from)
{
  std::array<bool, kMaxNodes> seen = {};
  std::array<std::uint16_t, kMaxNodes> todo = {};
  std::size_t count = 0;
  todo[count++] = static_cast<std::uint16_t>(from);
  while (count > 0)
  {
    const Node& node = d.nodes[todo[--count]];
    for (std::size_t port = first_silent_port(node); port < port_count(node); ++port)
    {
      const std::size_t to = link_of(node, port).node();
      if (to == from)
      {
        return true;
      }
      if (to != kNone and !seen[to] and is_silent(d.nodes[to]))
      {
        seen[to] = true;
        todo[count++] = static_cast<std::uint16_t>(to);
      }
    }
  }
  return false;
}

/// How many steps each is from the start at the least, or <code>kNone</code>
[[nodiscard]] std::array<std::size_t, kMaxNodes> steps_from_start(const Dialogue& d)
{
  std::array<std::size_t, kMaxNodes> steps;
  steps.fill(kNone);
  std::array<std::uint16_t, kMaxNodes> queue = {};
  std::size_t end = 0;
  steps[d.start] = 0;
  queue[end++] = static_cast<std::uint16_t>(d.start);
  for (std::size_t at = 0; at < end; ++at)
  {
    const Node& node = d.nodes[queue[at]];
    for (std::size_t port = 0; port < port_count(node); ++port)
    {
      if (const std::size_t to = link_of(node, port).node(); to != kNone and steps[to] == kNone)
      {
        steps[to] = steps[queue[at]] + 1;
        queue[end++] = static_cast<std::uint16_t>(to);
      }
    }
  }
  return steps;
}

Status check_name(std::string_view name, std::size_t other, std::size_t self, const char* what)
{
  if (name.empty() or name.size() > Name::kMaxLength)
  {
    return Status::error("a %s has a name of 1 to %zu characters", what, Name::kMaxLength);
  }
  if (other != kNone and other != self)
  {
    return Status::error("another %s is called '%.*s'", what, static_cast<int>(name.size()), name.data());
  }
  return Status::okay();
}

}  // namespace

void create(Dialogue& dialogue, memory::Arena& arena)
{
  dialogue.nodes = {memory::allocate<Node>(arena, kMaxNodes, Node{}), kMaxNodes};
}

void start_dialogue(Dialogue& dialogue)
{
  dialogue.node_count = dialogue.fact_count = dialogue.start = 0;
  const std::size_t said = add_node(dialogue, NodeType::kSay, 0.0F, 0.0F);
  const std::size_t end = add_node(dialogue, NodeType::kEnd, kNodeWidth + kColumnGap, 0.0F);
  dialogue.nodes[said].next = Link{end};
}

void copy(const Dialogue& from, Dialogue& to)
{
  const std::span<Node> nodes = to.nodes;
  std::copy(from.nodes.begin(), from.nodes.begin() + static_cast<std::ptrdiff_t>(from.node_count), nodes.begin());
  to = from;
  to.nodes = nodes;
}

const char* type_label(NodeType type)
{
  constexpr std::array<const char*, kNodeTypeCount> kLabels = {
    "Say", "Choose", "Branch", "Remember", "Event", "Give", "End"};
  return kLabels[static_cast<std::size_t>(type)];
}

std::size_t port_count(const Node& node)
{
  switch (node.type)
  {
  case NodeType::kChoose:
    return node.exit_count;
  case NodeType::kBranch:
    return node.exit_count + 1U;
  case NodeType::kGive:
    return 2;
  case NodeType::kSay:
  case NodeType::kRemember:
  case NodeType::kEvent:
  case NodeType::kEnd:
    break;
  }
  return 1;
}

bool has_port_rows(const Node& node)
{
  return node.type == NodeType::kChoose or node.type == NodeType::kBranch or node.type == NodeType::kGive;
}

const Link& link_of(const Node& node, std::size_t port)
{
  LVL_ASSERT_LT(port, port_count(node));
  if (node.type == NodeType::kGive)
  {
    return (port == 0) ? node.next : node.otherwise;
  }
  const bool exits = node.type == NodeType::kChoose or node.type == NodeType::kBranch;
  return (exits and port < node.exit_count) ? node.exits[port].next : node.next;
}

Link& link_of(Node& node, std::size_t port) { return const_cast<Link&>(link_of(std::as_const(node), port)); }

std::size_t find_node(const Dialogue& dialogue, std::string_view name)
{
  const auto nodes = dialogue.all_nodes();
  const auto itr = std::ranges::find(nodes, name, [](const Node& node) { return node.name.view(); });
  return (itr == nodes.end()) ? kNone : static_cast<std::size_t>(itr - nodes.begin());
}

std::size_t find_fact(const Dialogue& dialogue, std::string_view name)
{
  const auto facts = dialogue.all_facts();
  const auto itr = std::ranges::find(facts, name, [](const Fact& fact) { return fact.name.view(); });
  return (itr == facts.end()) ? kNone : static_cast<std::size_t>(itr - facts.begin());
}

std::size_t add_node(Dialogue& dialogue, NodeType type, float x, float y)
{
  if (dialogue.node_count >= kMaxNodes)
  {
    return kNone;
  }
  const Name name = free_node_name(dialogue, enum_name(type));
  Node& node = dialogue.nodes[dialogue.node_count];
  node = Node{};
  node.name = name;
  node.type = type;
  node.x = x;
  node.y = y;
  if (type == NodeType::kChoose or type == NodeType::kBranch)
  {
    node.exit_count = 1;
  }
  if (type == NodeType::kRemember and dialogue.fact_count == 0)
  {
    static_cast<void>(add_fact(dialogue));
  }
  return dialogue.node_count++;
}

std::size_t duplicate_node(Dialogue& dialogue, std::size_t node)
{
  LVL_ASSERT_LT(node, dialogue.node_count);
  if (dialogue.node_count >= kMaxNodes)
  {
    return kNone;
  }
  const Name name = free_node_name(dialogue, dialogue.nodes[node].name.view());
  Node& copied = dialogue.nodes[dialogue.node_count];
  copied = dialogue.nodes[node];
  copied.name = name;
  copied.x += 30.0F;
  copied.y += 30.0F;
  return dialogue.node_count++;
}

std::size_t remove_node(Dialogue& dialogue, std::size_t node)
{
  LVL_ASSERT_LT(node, dialogue.node_count);
  if (dialogue.node_count < 2)
  {
    return 0;
  }
  const auto nodes = dialogue.nodes.begin();
  const auto at = [&nodes](std::size_t i) { return nodes + static_cast<std::ptrdiff_t>(i); };
  std::copy(at(node + 1), at(dialogue.node_count), at(node));
  --dialogue.node_count;
  const auto follow = [node](Link& link) {
    const std::size_t to = link.node();
    link = (to == node) ? Link{} : (to != kNone and to > node) ? Link{to - 1} : link;
  };
  std::size_t asked = 0;
  for (Node& each : dialogue.all_nodes())
  {
    follow(each.next);
    follow(each.otherwise);
    // Those past the last as well, as they come back when another is added
    for (Exit& exit : each.exits)
    {
      follow(exit.next);
    }
    each_condition(each, [&](Condition& condition) {
      if (condition.subject != Subject::kVisits)
      {
        return;
      }
      if (condition.index == node)
      {
        condition = Condition{};
        ++asked;
      }
      else if (condition.index > node)
      {
        --condition.index;
      }
    });
  }
  dialogue.start = (dialogue.start == node) ? 0 : (dialogue.start > node) ? dialogue.start - 1 : dialogue.start;
  return asked;
}

Status rename_node(Dialogue& dialogue, std::size_t node, std::string_view name)
{
  LVL_RETURN_IF_ERROR(check_name(name, find_node(dialogue, name), node, "step"));
  dialogue.nodes[node].name.assign(name);
  return Status::okay();
}

bool add_exit(Node& node)
{
  if (node.exit_count >= kMaxExits)
  {
    return false;
  }
  node.exits[node.exit_count++] = Exit{};
  return true;
}

void remove_exit(Node& node, std::size_t exit)
{
  LVL_ASSERT_LT(exit, node.exit_count);
  const auto begin = node.exits.begin();
  std::copy(begin + exit + 1, begin + node.exit_count, begin + exit);
  node.exits[--node.exit_count] = Exit{};
}

void move_exit(Node& node, std::size_t from, std::size_t to)
{
  LVL_ASSERT_LT(std::max(from, to), node.exit_count);
  const auto begin = node.exits.begin();
  if (from < to)
  {
    std::rotate(begin + from, begin + from + 1, begin + to + 1);
  }
  else
  {
    std::rotate(begin + to, begin + from, begin + from + 1);
  }
}

std::size_t add_fact(Dialogue& dialogue)
{
  if (dialogue.fact_count >= kMaxFacts)
  {
    return kNone;
  }
  const Name name =
    free_name("fact", [&dialogue](std::string_view taken) { return find_fact(dialogue, taken) != kNone; });
  dialogue.facts[dialogue.fact_count] = Fact{.name = name, .initial = 0};
  return dialogue.fact_count++;
}

Status remove_fact(Dialogue& dialogue, std::size_t fact)
{
  LVL_ASSERT_LT(fact, dialogue.fact_count);
  for (const Node& node : dialogue.all_nodes())
  {
    bool used = node.type == NodeType::kRemember and node.fact == fact;
    each_condition(node, [&](const Condition& condition) {
      used = used or (condition.subject == Subject::kFact and condition.index == fact);
    });
    if (used)
    {
      return Status::error("'%s' has to do with '%s'", node.name.c_str(), dialogue.facts[fact].name.c_str());
    }
  }
  const auto begin = dialogue.facts.begin();
  std::copy(begin + fact + 1, begin + dialogue.fact_count, begin + fact);
  --dialogue.fact_count;
  for (Node& node : dialogue.all_nodes())
  {
    // Of a step that has nothing to do with facts this is whatever it was
    node.fact = static_cast<std::uint16_t>((node.fact > fact) ? node.fact - 1 : (node.fact == fact) ? 0 : node.fact);
    each_condition(node, [fact](Condition& condition) {
      condition.index -= (condition.subject == Subject::kFact and condition.index > fact) ? 1 : 0;
    });
  }
  return Status::okay();
}

Status rename_fact(Dialogue& dialogue, std::size_t fact, std::string_view name)
{
  LVL_RETURN_IF_ERROR(check_name(name, find_fact(dialogue, name), fact, "fact"));
  dialogue.facts[fact].name.assign(name);
  return Status::okay();
}

float port_y(const Node& node, std::size_t port)
{
  return has_port_rows(node) ? kTitleHeight + 4.0F + (static_cast<float>(port) + 0.5F) * kLineHeight
                             : kTitleHeight * 0.5F;
}

float node_height(const Node& node)
{
  std::size_t lines = 1;
  if (node.type == NodeType::kSay)
  {
    lines = kTextLines;
  }
  else if (has_port_rows(node))
  {
    lines = std::max<std::size_t>(1, port_count(node));
  }
  return kTitleHeight + 8.0F + static_cast<float>(lines) * kLineHeight;
}

void arrange(Dialogue& dialogue)
{
  const auto steps = steps_from_start(dialogue);
  std::array<float, kMaxNodes + 1> below = {};
  // What is never come to goes underneath all the rest
  float lowest = 0.0F;
  const auto place = [&below](Node& node, std::size_t column) {
    node.x = static_cast<float>(column) * (kNodeWidth + kColumnGap);
    node.y = below[column];
    below[column] += node_height(node) + kRowGap;
    return below[column];
  };
  for (std::size_t n = 0; n < dialogue.node_count; ++n)
  {
    if (steps[n] != kNone)
    {
      lowest = std::max(lowest, place(dialogue.nodes[n], steps[n]));
    }
  }
  below.fill(lowest + kRowGap);
  std::size_t column = 0;
  for (std::size_t n = 0; n < dialogue.node_count; ++n)
  {
    if (steps[n] == kNone)
    {
      place(dialogue.nodes[n], column++);
    }
  }
}

std::size_t check(const Dialogue& dialogue, std::span<Problem> problems)
{
  std::size_t count = 0;
  const auto add = [&](std::size_t node, const char* text) {
    if (count < problems.size())
    {
      problems[count++] =
        Problem{.node = node, .text = format<160>("'%s' %s", dialogue.nodes[node].name.c_str(), text)};
    }
  };
  const auto steps = steps_from_start(dialogue);
  const auto undrawable = [](std::string_view text) { return level::find_undrawable(text) != std::string_view::npos; };
  for (std::size_t n = 0; n < dialogue.node_count; ++n)
  {
    const Node& node = dialogue.nodes[n];
    if (steps[n] == kNone)
    {
      add(n, "is never come to");
    }
    if (node.type == NodeType::kSay)
    {
      if (node.text.empty())
      {
        add(n, "says nothing");
      }
      else if (undrawable(node.text.view()))
      {
        add(n, "has something in it that the game's font has no letter for");
      }
    }
    if (node.type == NodeType::kEvent and node.event.empty())
    {
      add(n, "does not say what the game is to be told of");
    }
    if (node.type == NodeType::kGive and node.speaker == Speaker::kNpc and node.item.empty())
    {
      add(n, "does not say what is given");
    }
    if (is_silent(node) and goes_around(dialogue, n))
    {
      add(n, "can come back to itself with nothing said, which the game gives up on if it goes on");
    }
    if (node.type == NodeType::kChoose)
    {
      bool always = false;
      for (std::size_t i = 0; i < node.exit_count; ++i)
      {
        const Exit& exit = node.exits[i];
        always = always or (!exit.once and exit.condition.subject == Subject::kNothing);
        if (exit.text.empty())
        {
          add(n, "has an answer with no text");
        }
        else if (undrawable(exit.text.view()))
        {
          add(n, "has an answer that the game's font has no letters for");
        }
      }
      if (!always)
      {
        add(n, "may have no answer left to give, which ends the dialogue");
      }
    }
    if (node.type == NodeType::kBranch)
    {
      for (std::size_t i = 0; i < node.exit_count; ++i)
      {
        if (node.exits[i].condition.subject == Subject::kNothing)
        {
          add(n, "has a case that is always so, and nothing after it is ever taken");
          break;
        }
      }
    }
  }
  return count;
}

}  // namespace lvl::dialogue
