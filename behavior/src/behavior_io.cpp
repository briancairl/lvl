/**
 * @copyright 2027-present Brian Cairl
 *
 * @file behavior_io.cpp
 */

// C++ Standard Library
#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <tuple>

// LVL
#include "lvl/behavior/behavior_io.hpp"
#include "lvl/core/file.hpp"
#include "lvl/core/json.hpp"
#include "lvl/core/logging.hpp"

namespace lvl::behavior
{
namespace
{

constexpr std::string_view kFormat = "lvl-behavior";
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

/// The keys that a step has for what it uses, next to those that any has
bool only_used(json::Reader& r, const Json& j, const Node& node)
{
  const Fields fields = fields_of(node);
  const auto known = [&](std::string_view key) {
    return key == "type" or key == "at" or (key == "children" and kind_of(node.type) == Kind::kComposite) or
      (key == "child" and kind_of(node.type) == Kind::kDecorator) or
      ((key == "check" or key == "not") and fields.has(Field::kCheck)) or
      (key == "op" and fields.has(Field::kComparison)) or
      (key == "value" and fields.has(Field::kValue) and !fields.has(Field::kChange)) or
      (key == "event" and fields.has(Field::kEvent)) or (key == "name" and fields.has(Field::kText)) or
      ((key == "who" or key == "object") and fields.has(Field::kWho)) or
      (key == "wait" and fields.has(Field::kWaits)) or (key == "fast" and fields.has(Field::kFast)) or
      (key == "repeat" and fields.has(Field::kRepeats)) or (key == "state" and fields.has(Field::kState)) or
      ((key == "add" or key == "set" or key == "of") and fields.has(Field::kChange)) or
      (key == "seconds" and fields.has(Field::kSeconds)) or (key == "more" and fields.has(Field::kMore)) or
      (key == "near" and fields.has(Field::kNear)) or (key == "far" and fields.has(Field::kFar));
  };
  for (auto itr = j.begin(); r.ok() and itr != j.end(); ++itr)
  {
    if (const std::string_view key{itr.key()}; !known(key))
    {
      return r.fail("has '%.*s', which it has no use for", static_cast<int>(key.size()), key.data());
    }
  }
  return r.ok();
}

/// Puts a step that is not under any yet under another
void get_child(json::Reader& r, const Json& j, Behavior& b, std::size_t above)
{
  Name name;
  if (!j.is_string() or !name.assign(std::string_view{j.get_ref<const JsonString&>()}))
  {
    r.fail("what is under it is to be the name of a step");
    return;
  }
  const std::size_t node = find_node(b, name.view());
  if (node == kNone)
  {
    r.fail("'%s' is to be under it, and there is no such step", name.c_str());
    return;
  }
  if (b.nodes[node].above() != kNone)
  {
    r.fail("'%s' is under two others", name.c_str());
    return;
  }
  if (const Status s = put_under(b, node, above); !s.ok)
  {
    r.fail("%s", s.message.c_str());
  }
}

/// False if it says nothing of where it is on the canvas
bool get_node(json::Reader& r, const Json& j, Node& node)
{
  r.get(j, "type", node.type);
  if (!r.ok())
  {
    return false;
  }
  set_defaults(node);
  if (node.type == NodeType::kOn)
  {
    r.get(j, "event", node.event);
    event_changed(node);
  }
  if (r.ok() and fields_of(node).has(Field::kCheck))
  {
    r.get(j, "check", node.check);
    check_changed(node);
    if (r.ok() and node.type == NodeType::kOn and node.check == Check::kChance)
    {
      r.fail("waits for what is up to chance to come about");
    }
  }
  // Which decide what else there is to it
  get_text(r, j, "name", node.text);
  if (node.type == NodeType::kRemember)
  {
    node.adds = j.contains("add");
    if (r.ok() and node.adds == j.contains("set"))
    {
      r.fail("has to either 'add' or 'set'");
    }
    r.get_optional(j, node.adds ? "add" : "set", node.value);
    FixedString<16> of{"self"};
    get_text(r, j, "of", of);
    node.of_dialogue = of.view() == "dialogue";
    if (r.ok() and !node.of_dialogue and of.view() != "self")
    {
      r.fail("'of' is 'self' or 'dialogue'");
    }
  }
  if (!r.ok() or !only_used(r, j, node))
  {
    return false;
  }
  r.get_optional(j, "op", node.comparison);
  r.get_optional(j, "not", node.negated);
  r.get_optional(j, "who", node.who);
  get_text(r, j, "object", node.object);
  r.get_optional(j, "wait", node.waits);
  r.get_optional(j, "fast", node.fast);
  r.get_optional(j, "repeat", node.repeats);
  r.get_optional(j, "state", node.state);
  r.get_optional(j, "value", node.value);
  r.get_optional(j, "seconds", node.seconds);
  r.get_optional(j, "more", node.more);
  r.get_optional(j, "near", node.near);
  r.get_optional(j, "far", node.far);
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

/// Whether the steps under each are as far to the right of each other as their order says. Of two that are at the same
/// place the later is moved a little.
[[nodiscard]] bool keeps_order(const Json& nodes, Behavior& b)
{
  for (auto itr = nodes.begin(); itr != nodes.end(); ++itr)
  {
    const auto under = itr->find("children");
    float last = -INFINITY;
    for (std::size_t i = 0; under != itr->end() and i < under->size(); ++i)
    {
      float& x = b.nodes[find_node(b, std::string_view{(*under)[i].get_ref<const JsonString&>()})].x;
      if (x < last)
      {
        return false;
      }
      x = (x == last) ? x + 1.0F : x;
      last = x;
    }
  }
  return true;
}

Status from_json(const Json& j, Behavior& b)
{
  json::Reader r;
  FixedString<32> format_name;
  int version = 0;
  r.object(j, "behavior");
  r.get_optional(j, "format", format_name);
  if (!r.ok() or format_name != kFormat)
  {
    return Status::error("it is not a behavior");
  }
  r.get(j, "version", version);
  if (r.ok() and version != kFileVersion)
  {
    return Status::error("it is of version %d, and this lvl knows version %d", version, kFileVersion);
  }
  only(r, j, {"format", "version", "root", "facts", "nodes"});
  LVL_RETURN_IF_ERROR(r.status);

  if (const auto facts = j.find("facts"); facts != j.end() and r.object(*facts, "facts"))
  {
    if (facts->size() > kMaxFacts)
    {
      return Status::error("it has %zu facts, and there is room for %zu", facts->size(), kMaxFacts);
    }
    for (auto itr = facts->begin(); r.ok() and itr != facts->end(); ++itr)
    {
      Fact& fact = b.facts[b.fact_count++];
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
  // Their names first, as any may be under any other
  for (auto itr = nodes->begin(); itr != nodes->end(); ++itr)
  {
    Node& node = b.nodes[b.node_count++];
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
    placed = of_node.ok() and get_node(of_node, *itr, b.nodes[at]) and placed;
    if (!of_node.ok())
    {
      return Status::error("step '%s': %s", b.nodes[at].name.c_str(), of_node.status.message.c_str());
    }
  }
  Name root;
  get_text(r, j, "root", root);
  LVL_RETURN_IF_ERROR(r.status);
  b.root = find_node(b, root.view());
  if (b.root == kNone)
  {
    b.root = 0;
    return Status::error("it does not say where it starts");
  }
  at = 0;
  for (auto itr = nodes->begin(); itr != nodes->end(); ++itr, ++at)
  {
    json::Reader of_node;
    const auto under = itr->find("children");
    if (const auto child = itr->find("child"); child != itr->end())
    {
      get_child(of_node, *child, b, at);
    }
    else if (under != itr->end() and of_node.array(*under, "children"))
    {
      for (std::size_t i = 0; of_node.ok() and i < under->size(); ++i)
      {
        get_child(of_node, (*under)[i], b, at);
      }
    }
    if (!of_node.ok())
    {
      return Status::error("step '%s': %s", b.nodes[at].name.c_str(), of_node.status.message.c_str());
    }
  }
  // A file that somebody wrote need not have them where they are in order, and that is what has to stay
  if (!placed or !keeps_order(*nodes, b))
  {
    for (auto itr = nodes->begin(); itr != nodes->end(); ++itr)
    {
      const auto under = itr->find("children");
      for (std::size_t i = 0; under != itr->end() and i < under->size(); ++i)
      {
        const std::size_t node = find_node(b, std::string_view{(*under)[i].get_ref<const JsonString&>()});
        b.nodes[node].x = static_cast<float>(i);
      }
    }
    arrange(b);
  }
  return Status::okay();
}

/// A whole number as one, so that it is not "1.0" in a diff
void put_number(Json& j, std::string_view key, float value)
{
  if (value == std::round(value) and std::abs(value) < 1e9F)
  {
    json::write(j, key, static_cast<std::int32_t>(value));
  }
  else
  {
    json::write(j, key, value);
  }
}

[[nodiscard]] Json node_json(const Behavior& b, std::size_t n)
{
  const Node& node = b.nodes[n];
  const Fields fields = fields_of(node);
  Json j = Json::object();
  json::write(j, "type", node.type);
  // Whole numbers, so that moving one about is no more than that in a diff
  json::write(
    j, "at", std::array<int, 2>{static_cast<int>(std::lround(node.x)), static_cast<int>(std::lround(node.y))});
  const Children under = children_of(b, n);
  if (kind_of(node.type) == Kind::kComposite)
  {
    Json list = Json::array();
    for (const std::uint16_t each : under)
    {
      list.push_back(JsonString{b.nodes[each].name.view()});
    }
    j["children"] = std::move(list);
  }
  else if (under.count > 0)
  {
    json::write(j, "child", b.nodes[under.nodes[0]].name);
  }
  if (fields.has(Field::kEvent))
  {
    json::write(j, "event", node.event);
  }
  if (fields.has(Field::kCheck))
  {
    json::write(j, "check", node.check);
    if (node.negated)
    {
      json::write(j, "not", true);
    }
  }
  if (fields.has(Field::kComparison))
  {
    json::write(j, "op", node.comparison);
  }
  if (fields.has(Field::kText) and !node.text.empty())
  {
    json::write(j, "name", node.text);
  }
  if (fields.has(Field::kWho))
  {
    json::write(j, "who", node.who);
    if (node.who == Who::kObject)
    {
      json::write(j, "object", node.object);
    }
  }
  if (fields.has(Field::kWaits) and node.waits)
  {
    json::write(j, "wait", true);
  }
  if (fields.has(Field::kFast) and node.fast)
  {
    json::write(j, "fast", true);
  }
  if (fields.has(Field::kRepeats) and !node.repeats)
  {
    json::write(j, "repeat", false);
  }
  if (fields.has(Field::kState))
  {
    json::write(j, "state", node.state);
  }
  if (fields.has(Field::kChange))
  {
    put_number(j, node.adds ? "add" : "set", node.value);
    if (node.of_dialogue)
    {
      json::write(j, "of", FixedString<16>{"dialogue"});
    }
  }
  else if (fields.has(Field::kValue))
  {
    put_number(j, "value", node.value);
  }
  for (const auto& [field, key, value] :
       {std::tuple{Field::kSeconds, "seconds", node.seconds},
        {Field::kMore, "more", node.more},
        {Field::kNear, "near", node.near},
        {Field::kFar, "far", node.far}})
  {
    if (fields.has(field) and (field != Field::kMore or value > 0.0F))
    {
      put_number(j, key, value);
    }
  }
  return j;
}

}  // namespace

Status load_behavior(const char* path, Behavior& behavior, memory::Arena& scratch)
{
  behavior.node_count = behavior.fact_count = behavior.root = 0;
  memory::Scope scope{scratch};
  std::size_t size = 0;
  LVL_RETURN_IF_ERROR(file::size(path, size));
  if (size + 64 > memory::available(scratch))
  {
    return Status::error("'%s' is too big to be a behavior (%zu KiB)", path, size >> 10);
  }
  char* data = nullptr;
  LVL_RETURN_IF_ERROR(file::read(path, scratch, data, size));
  json::Scope json_scope;
  LVL_RETURN_IF_ERROR(check_json_room(size * kReadFactor + kDocumentBytes, path));
  Json j;
  Status s = json::parse({data, size}, j);
  s = s.ok ? from_json(j, behavior) : s;
  return s.ok ? s : Status::error("'%s': %s", path, s.message.c_str());
}

Status save_behavior(const char* path, const Behavior& behavior)
{
  LVL_ASSERT_LT(behavior.root, behavior.node_count);
  json::Scope json_scope;
  LVL_RETURN_IF_ERROR(check_json_room(behavior.node_count * kWriteBytesPerNode + kDocumentBytes, path));
  return json::write_file(path, [&behavior](Json& j) {
    j = Json::object();
    json::write(j, "format", FixedString<32>{kFormat});
    json::write(j, "version", kFileVersion);
    json::write(j, "root", behavior.nodes[behavior.root].name);
    Json facts = Json::object();
    for (const Fact& fact : behavior.all_facts())
    {
      json::write(facts, fact.name.view(), fact.initial);
    }
    j["facts"] = std::move(facts);
    Json nodes = Json::object();
    for (std::size_t n = 0; n < behavior.node_count; ++n)
    {
      nodes[JsonString{behavior.nodes[n].name.view()}] = node_json(behavior, n);
    }
    j["nodes"] = std::move(nodes);
  });
}

}  // namespace lvl::behavior
