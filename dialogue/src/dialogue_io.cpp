/**
 * @copyright 2027-present Brian Cairl
 *
 * @file dialogue_io.cpp
 */

// C++ Standard Library
#include <algorithm>
#include <cmath>
#include <initializer_list>

// LVL
#include "lvl/core/file.hpp"
#include "lvl/core/json.hpp"
#include "lvl/core/logging.hpp"
#include "lvl/dialogue/dialogue_io.hpp"

namespace lvl::dialogue
{
namespace
{

constexpr std::string_view kFormat = "lvl-dialogue";
constexpr int kFileVersion = 1;

/// JSON memory a document takes, as a multiple of its text when read, and for each of its steps when written. Both are
/// more than it does, as running out of it is not something that can be reported.
constexpr std::size_t kReadFactor = 16;
constexpr std::size_t kWriteBytesPerNode = 16384;
constexpr std::size_t kDocumentBytes = std::size_t{1} << 18;

Status check_json_room(std::size_t needed, const char* path)
{
  const std::size_t room = memory::available(json::active_arena());
  return (needed <= room)
    ? Status::okay()
    : Status::error(
        "'%s' needs %zu KiB of memory for its JSON and there are %zu; start lvl with more (--memory)",
        path,
        needed >> 10,
        room >> 10);
}

/// Fails on a key that is none of these, as it would be gone once the file is saved
bool only(json::Reader& r, const Json& j, std::initializer_list<std::string_view> keys)
{
  for (auto itr = j.begin(); r.ok() and itr != j.end(); ++itr)
  {
    if (const std::string_view key{itr.key()}; std::find(keys.begin(), keys.end(), key) == keys.end())
    {
      return r.fail("has '%.*s', which lvl knows nothing of", static_cast<int>(key.size()), key.data());
    }
  }
  return r.ok();
}

/// A piece of text, which fails rather than being cut off where it is too long
template <std::size_t N> void get_text(json::Reader& r, const Json& j, std::string_view key, FixedString<N>& out)
{
  const auto itr = j.find(key);
  if (!r.ok() or itr == j.end())
  {
    return;
  }
  const int size = static_cast<int>(key.size());
  if (!itr->is_string())
  {
    r.fail("'%.*s' is to be text", size, key.data());
  }
  else if (!out.assign(std::string_view{itr->template get_ref<const JsonString&>()}))
  {
    r.fail("'%.*s' is more than %zu characters", size, key.data(), N - 1);
  }
}

void get_link(json::Reader& r, const Json& j, std::string_view key, const Dialogue& d, Link& out)
{
  Name name;
  get_text(r, j, key, name);
  if (r.ok() and !name.empty())
  {
    const std::size_t node = find_node(d, name.view());
    if (node == kNone)
    {
      r.fail("'%.*s' is '%s', and there is no such step", static_cast<int>(key.size()), key.data(), name.c_str());
    }
    out = Link{node};
  }
}

void get_condition(json::Reader& r, const Json& exit, const Dialogue& d, Condition& out)
{
  const auto itr = exit.find("if");
  if (!r.ok() or itr == exit.end() or !r.object(*itr, "if") or !only(r, *itr, {"fact", "visits", "op", "value"}))
  {
    return;
  }
  const bool of_fact = itr->contains("fact");
  if (of_fact == itr->contains("visits"))
  {
    r.fail("'if' has to ask about either a fact or visits");
    return;
  }
  Name name;
  get_text(r, *itr, of_fact ? "fact" : "visits", name);
  const std::size_t index = of_fact ? find_fact(d, name.view()) : find_node(d, name.view());
  if (r.ok() and index == kNone)
  {
    r.fail("'if' asks about '%s', and there is no such %s", name.c_str(), of_fact ? "fact" : "step");
    return;
  }
  out.subject = of_fact ? Subject::kFact : Subject::kVisits;
  out.index = static_cast<std::uint16_t>(index);
  r.get_optional(*itr, "op", out.comparison);
  r.get_optional(*itr, "value", out.value);
}

void get_exits(json::Reader& r, const Json& j, const char* key, const Dialogue& d, Node& node)
{
  const auto list = j.find(key);
  if (!r.ok() or list == j.end() or !r.array(*list, key))
  {
    return;
  }
  if (list->size() > kMaxExits)
  {
    r.fail("has %zu of '%s', and there is room for %zu", list->size(), key, kMaxExits);
    return;
  }
  const bool answers = node.type == NodeType::kChoose;
  for (const Json& each : *list)
  {
    Exit& exit = node.exits[node.exit_count++];
    if (
      !r.object(each, key) or
      !(answers ? only(r, each, {"text", "next", "once", "if"}) : only(r, each, {"next", "if"})))
    {
      return;
    }
    get_text(r, each, "text", exit.text);
    get_link(r, each, "next", d, exit.next);
    r.get_optional(each, "once", exit.once);
    get_condition(r, each, d, exit.condition);
  }
}

/// False if it says nothing of where it is on the canvas
bool get_node(json::Reader& r, const Json& j, const Dialogue& d, Node& node)
{
  r.get(j, "type", node.type);
  if (!r.ok())
  {
    return false;
  }
  switch (node.type)
  {
  case NodeType::kSay:
    only(r, j, {"type", "at", "who", "text", "next"});
    r.get_optional(j, "who", node.speaker);
    get_text(r, j, "text", node.text);
    break;
  case NodeType::kChoose:
    only(r, j, {"type", "at", "options"});
    get_exits(r, j, "options", d, node);
    break;
  case NodeType::kBranch:
    only(r, j, {"type", "at", "cases", "else"});
    get_exits(r, j, "cases", d, node);
    get_link(r, j, "else", d, node.next);
    break;
  case NodeType::kRemember: {
    only(r, j, {"type", "at", "fact", "add", "set", "next"});
    Name name;
    get_text(r, j, "fact", name);
    const std::size_t fact = find_fact(d, name.view());
    if (r.ok() and fact == kNone)
    {
      r.fail("there is no fact '%s'", name.c_str());
    }
    node.fact = static_cast<std::uint16_t>(fact);
    node.adds = j.contains("add");
    if (r.ok() and node.adds == j.contains("set"))
    {
      r.fail("has to either 'add' or 'set'");
    }
    r.get_optional(j, node.adds ? "add" : "set", node.value);
    break;
  }
  case NodeType::kEvent:
    only(r, j, {"type", "at", "event", "argument", "next"});
    get_text(r, j, "event", node.event);
    get_text(r, j, "argument", node.argument);
    break;
  case NodeType::kGive:
    only(r, j, {"type", "at", "who", "item", "next", "else"});
    r.get_optional(j, "who", node.speaker);
    get_text(r, j, "item", node.item);
    get_link(r, j, "else", d, node.otherwise);
    break;
  case NodeType::kEnd:
    only(r, j, {"type", "at", "next_time"});
    get_link(r, j, "next_time", d, node.next);
    break;
  }
  if (node.type != NodeType::kBranch and node.type != NodeType::kEnd)
  {
    get_link(r, j, "next", d, node.next);
  }
  const auto at = j.find("at");
  if (at == j.end())
  {
    return false;
  }
  std::array<float, 2> xy = {};
  r.convert(*at, xy, "at");
  node.x = xy[0];
  node.y = xy[1];
  return true;
}

Status from_json(const Json& j, Dialogue& d)
{
  json::Reader r;
  FixedString<32> format_name;
  int version = 0;
  r.object(j, "dialogue");
  r.get_optional(j, "format", format_name);
  if (!r.ok() or format_name != kFormat)
  {
    return Status::error("it is not a dialogue");
  }
  r.get(j, "version", version);
  if (r.ok() and version != kFileVersion)
  {
    return Status::error("it is of version %d, and this lvl knows version %d", version, kFileVersion);
  }
  only(r, j, {"format", "version", "start", "facts", "nodes"});
  LVL_RETURN_IF_ERROR(r.status);

  if (const auto facts = j.find("facts"); facts != j.end() and r.object(*facts, "facts"))
  {
    if (facts->size() > kMaxFacts)
    {
      return Status::error("it has %zu facts, and there is room for %zu", facts->size(), kMaxFacts);
    }
    for (auto itr = facts->begin(); r.ok() and itr != facts->end(); ++itr)
    {
      Fact& fact = d.facts[d.fact_count++];
      fact = Fact{};
      if (!fact.name.assign(std::string_view{itr.key()}) or fact.name.empty())
      {
        r.fail("a fact's name is of 1 to %zu characters", Name::kMaxLength);
      }
      r.convert(*itr, fact.initial, fact.name.view());
    }
  }
  const auto nodes = j.find("nodes");
  if (r.ok() and (nodes == j.end() or !nodes->is_object() or nodes->empty()))
  {
    return Status::error("it has no steps");
  }
  LVL_RETURN_IF_ERROR(r.status);
  if (nodes->size() > kMaxNodes)
  {
    return Status::error("it has %zu steps, and there is room for %zu", nodes->size(), kMaxNodes);
  }
  // Their names first, as any may lead to any other
  for (auto itr = nodes->begin(); itr != nodes->end(); ++itr)
  {
    Node& node = d.nodes[d.node_count++];
    node = Node{};
    if (!node.name.assign(std::string_view{itr.key()}) or node.name.empty())
    {
      return Status::error("a step's name is of 1 to %zu characters", Name::kMaxLength);
    }
  }
  bool placed = true;
  std::size_t at = 0;
  for (auto itr = nodes->begin(); itr != nodes->end(); ++itr, ++at)
  {
    json::Reader of_node;
    of_node.object(*itr, "step");
    placed = of_node.ok() and get_node(of_node, *itr, d, d.nodes[at]) and placed;
    if (!of_node.ok())
    {
      return Status::error("step '%s': %s", d.nodes[at].name.c_str(), of_node.status.message.c_str());
    }
  }
  Link start;
  get_link(r, j, "start", d, start);
  LVL_RETURN_IF_ERROR(r.status);
  if (start.node() == kNone)
  {
    return Status::error("it does not say where it starts");
  }
  d.start = start.node();
  if (!placed)
  {
    arrange(d);
  }
  return Status::okay();
}

void put_link(Json& j, std::string_view key, const Dialogue& d, const Link& link)
{
  if (link.node() != kNone)
  {
    json::write(j, key, d.nodes[link.node()].name);
  }
}

[[nodiscard]] Json exits_of(const Dialogue& d, const Node& node)
{
  Json list = Json::array();
  for (std::size_t i = 0; i < node.exit_count; ++i)
  {
    const Exit& exit = node.exits[i];
    Json j = Json::object();
    if (node.type == NodeType::kChoose)
    {
      json::write(j, "text", exit.text);
      if (exit.once)
      {
        json::write(j, "once", true);
      }
    }
    put_link(j, "next", d, exit.next);
    if (const Condition& c = exit.condition; c.subject != Subject::kNothing)
    {
      const bool of_fact = c.subject == Subject::kFact;
      Json asked = Json::object();
      json::write(asked, of_fact ? "fact" : "visits", of_fact ? d.facts[c.index].name : d.nodes[c.index].name);
      json::write(asked, "op", c.comparison);
      json::write(asked, "value", c.value);
      j["if"] = std::move(asked);
    }
    list.push_back(std::move(j));
  }
  return list;
}

[[nodiscard]] Json node_json(const Dialogue& d, const Node& node)
{
  Json j = Json::object();
  json::write(j, "type", node.type);
  // Whole numbers, so that moving one about is no more than that in a diff
  json::write(
    j, "at", std::array<int, 2>{static_cast<int>(std::lround(node.x)), static_cast<int>(std::lround(node.y))});
  const char* next = "next";
  switch (node.type)
  {
  case NodeType::kSay:
    json::write(j, "who", node.speaker);
    json::write(j, "text", node.text);
    break;
  case NodeType::kChoose:
    j["options"] = exits_of(d, node);
    return j;
  case NodeType::kBranch:
    j["cases"] = exits_of(d, node);
    next = "else";
    break;
  case NodeType::kRemember:
    json::write(j, "fact", d.facts[node.fact].name);
    json::write(j, node.adds ? "add" : "set", node.value);
    break;
  case NodeType::kEvent:
    json::write(j, "event", node.event);
    if (!node.argument.empty())
    {
      json::write(j, "argument", node.argument);
    }
    break;
  case NodeType::kGive:
    json::write(j, "who", node.speaker);
    if (!node.item.empty())
    {
      json::write(j, "item", node.item);
    }
    put_link(j, "else", d, node.otherwise);
    break;
  case NodeType::kEnd:
    next = "next_time";
    break;
  }
  put_link(j, next, d, node.next);
  return j;
}

}  // namespace

Status load_dialogue(const char* path, Dialogue& dialogue, memory::Arena& scratch)
{
  dialogue.node_count = dialogue.fact_count = dialogue.start = 0;
  memory::Scope scope{scratch};
  std::size_t size = 0;
  LVL_RETURN_IF_ERROR(file::size(path, size));
  if (size + 64 > memory::available(scratch))
  {
    return Status::error("'%s' is too big to be a dialogue (%zu KiB)", path, size >> 10);
  }
  char* data = nullptr;
  LVL_RETURN_IF_ERROR(file::read(path, scratch, data, size));
  json::Scope json_scope;
  LVL_RETURN_IF_ERROR(check_json_room(size * kReadFactor + kDocumentBytes, path));
  Json j;
  Status s = json::parse({data, size}, j);
  s = s.ok ? from_json(j, dialogue) : s;
  return s.ok ? s : Status::error("'%s': %s", path, s.message.c_str());
}

Status save_dialogue(const char* path, const Dialogue& dialogue)
{
  LVL_ASSERT_LT(dialogue.start, dialogue.node_count);
  json::Scope json_scope;
  LVL_RETURN_IF_ERROR(check_json_room(dialogue.node_count * kWriteBytesPerNode + kDocumentBytes, path));
  return json::write_file(path, [&dialogue](Json& j) {
    j = Json::object();
    json::write(j, "format", FixedString<32>{kFormat});
    json::write(j, "version", kFileVersion);
    json::write(j, "start", dialogue.nodes[dialogue.start].name);
    Json facts = Json::object();
    for (const Fact& fact : dialogue.all_facts())
    {
      json::write(facts, fact.name.view(), fact.initial);
    }
    j["facts"] = std::move(facts);
    Json nodes = Json::object();
    for (const Node& node : dialogue.all_nodes())
    {
      nodes[JsonString{node.name.view()}] = node_json(dialogue, node);
    }
    j["nodes"] = std::move(nodes);
  });
}

}  // namespace lvl::dialogue
