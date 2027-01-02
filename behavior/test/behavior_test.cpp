/**
 * @copyright 2027-present Brian Cairl
 *
 * @file behavior_test.cpp
 */

// C++ Standard Library
#include <array>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

// GTest
#include <gtest/gtest.h>

// LVL
#include "lvl/behavior/behavior.hpp"
#include "lvl/behavior/behavior_io.hpp"
#include "lvl/behavior/history.hpp"
#include "lvl/core/json.hpp"
#include "lvl/core/memory.hpp"

namespace lvl::behavior
{
namespace
{

class BehaviorTest : public ::testing::Test
{
protected:
  void SetUp() override
  {
    memory::create(arena, std::size_t{1} << 24);
    memory::create(json_memory, std::size_t{1} << 24);
    json::install(json_memory);
    create(b, arena);
    create(other, arena);
  }

  void TearDown() override
  {
    json::uninstall();
    memory::destroy(json_memory);
    memory::destroy(arena);
  }

  [[nodiscard]] static std::string path(const char* name) { return ::testing::TempDir() + name; }

  [[nodiscard]] static std::string read(const std::string& from)
  {
    std::ostringstream text;
    text << std::ifstream{from}.rdbuf();
    return text.str();
  }

  /// What a file with these steps comes to
  Status load(const std::string& nodes, const std::string& root = "a")
  {
    const std::string file = path("text.behavior.json");
    std::ofstream{file} << R"({"format": "lvl-behavior", "version": 1, "root": ")" << root
                        << R"(", "facts": {"f": 2}, "nodes": {)" << nodes << "}}";
    return load_behavior(file.c_str(), other, arena);
  }

  std::size_t add(NodeType type, std::size_t above = kNone, float x = 0.0F)
  {
    const std::size_t node = add_node(b, type, x, 0.0F);
    EXPECT_TRUE(put_under(b, node, above).ok);
    return node;
  }

  [[nodiscard]] std::size_t count_problems(const char* text) const
  {
    std::array<Problem, 64> problems;
    const std::size_t count = check(b, problems);
    std::size_t found = 0;
    for (std::size_t i = 0; i < count; ++i)
    {
      found += problems[i].text.view().find(text) != std::string_view::npos ? 1 : 0;
    }
    return found;
  }

  memory::Arena arena;
  memory::Arena json_memory;
  Behavior b;
  Behavior other;
};

TEST_F(BehaviorTest, StepsAreInOrderFromLeftToRight)
{
  const std::size_t root = add(NodeType::kSequence);
  const std::size_t right = add(NodeType::kWait, root, 100.0F);
  const std::size_t left = add(NodeType::kForget, root, -100.0F);
  const std::size_t middle = add(NodeType::kPatrol, root, 10.0F);
  const Children under = children_of(b, root);
  ASSERT_EQ(under.count, 3U);
  EXPECT_EQ(under.nodes[0], left);
  EXPECT_EQ(under.nodes[1], middle);
  EXPECT_EQ(under.nodes[2], right);

  arrange(b);
  const Children after = children_of(b, root);
  EXPECT_EQ(after.nodes, under.nodes);
  EXPECT_EQ(b.nodes[root].x, b.nodes[middle].x) << "over the middle of them";
  EXPECT_GE(b.nodes[middle].x - b.nodes[left].x, kNodeWidth);
  EXPECT_GE(b.nodes[left].y - b.nodes[root].y, node_height(b.nodes[root]));
}

TEST_F(BehaviorTest, AStepIsUnderOneAtMostAndNeverUnderItself)
{
  const std::size_t root = add(NodeType::kFirst);
  const std::size_t when = add(NodeType::kOn, root);
  const std::size_t wait = add(NodeType::kWait, when);
  const std::size_t follow = add(NodeType::kFollow);
  EXPECT_FALSE(put_under(b, follow, wait).ok) << "which is something to do";
  EXPECT_FALSE(put_under(b, root, when).ok);
  EXPECT_FALSE(put_under(b, when, when).ok);

  // One at most, so the other is let go of
  EXPECT_TRUE(put_under(b, follow, when).ok);
  EXPECT_EQ(b.nodes[wait].above(), kNone);
  EXPECT_EQ(b.nodes[follow].above(), when);
  EXPECT_TRUE(put_under(b, follow, root).ok);
  EXPECT_EQ(children_of(b, when).count, 0U);
  EXPECT_EQ(children_of(b, root).count, 2U);

  // The one at the top is under none, whichever that is
  set_root(b, when);
  EXPECT_EQ(b.nodes[when].above(), kNone);
  EXPECT_FALSE(put_under(b, when, root).ok);
}

TEST_F(BehaviorTest, AsManyAsTheGameTakes)
{
  std::size_t last = add(NodeType::kSequence);
  for (std::size_t n = 1; n < kMaxDepth; ++n)
  {
    last = add(NodeType::kRepeat, last);
  }
  const std::size_t more = add_node(b, NodeType::kWait, 0.0F, 0.0F);
  EXPECT_FALSE(put_under(b, more, last).ok);

  for (std::size_t n = 1; n < kMaxChildren; ++n)
  {
    add(NodeType::kWait, 0);
  }
  EXPECT_FALSE(put_under(b, more, 0).ok);
  while (add_node(b, NodeType::kWait, 0.0F, 0.0F) != kNone)
  {
  }
  EXPECT_EQ(b.node_count, kMaxNodes);
  EXPECT_EQ(duplicate_tree(b, 0), kNone);
}

TEST_F(BehaviorTest, TakingStepsOutAndCopyingThem)
{
  const std::size_t root = add(NodeType::kFirst);
  const std::size_t when = add(NodeType::kOn, root, 0.0F);
  const std::size_t row = add(NodeType::kSequence, when);
  add(NodeType::kWait, row, 0.0F);
  add(NodeType::kFollow, row, 10.0F);
  const std::size_t patrol = add(NodeType::kPatrol, root, 10.0F);

  const std::size_t copied = duplicate_tree(b, when);
  ASSERT_EQ(b.node_count, 10U);
  EXPECT_EQ(b.nodes[copied].above(), kNone);
  EXPECT_EQ(b.nodes[copied].name.view(), "on_2");
  const Children under = children_of(b, children_of(b, copied).nodes[0]);
  ASSERT_EQ(under.count, 2U);
  EXPECT_EQ(b.nodes[under.nodes[1]].type, NodeType::kFollow);

  remove_tree(b, copied);
  EXPECT_EQ(b.node_count, 6U);
  EXPECT_EQ(b.nodes[patrol].above(), root);

  // What was under it stays, and is under nothing
  remove_node(b, when);
  EXPECT_EQ(b.node_count, 5U);
  const std::size_t left = find_node(b, "sequence");
  EXPECT_EQ(b.nodes[left].above(), kNone);
  EXPECT_EQ(children_of(b, left).count, 2U);
  EXPECT_EQ(children_of(b, root).count, 1U);
  EXPECT_EQ(count_problems("never come to"), 1U);

  // Without the one at the top, another is
  remove_node(b, root);
  EXPECT_EQ(b.nodes[b.root].above(), kNone);
  remove_tree(b, b.root);
  while (b.node_count > 1)
  {
    remove_tree(b, b.root);
  }
  remove_tree(b, 0);
  EXPECT_EQ(b.node_count, 1U);
  EXPECT_EQ(b.root, 0U);
}

TEST_F(BehaviorTest, FactsAreKnownByName)
{
  const std::size_t root = add(NodeType::kSequence);
  const std::size_t remember = add(NodeType::kRemember, root);
  ASSERT_EQ(b.fact_count, 1U) << "one is made for it";
  const std::size_t asks = add(NodeType::kIf, root);
  b.nodes[asks].check = Check::kFact;
  check_changed(b.nodes[asks]);
  b.nodes[asks].text = "fact";
  const std::size_t theirs = add(NodeType::kRemember, root);
  b.nodes[theirs].of_dialogue = true;

  EXPECT_TRUE(rename_fact(b, 0, "anger").ok);
  EXPECT_EQ(b.nodes[remember].text.view(), "anger");
  EXPECT_EQ(b.nodes[asks].text.view(), "anger");
  EXPECT_EQ(b.nodes[theirs].text.view(), "fact") << "which is the dialogue's";
  EXPECT_FALSE(remove_fact(b, 0).ok);
  const std::size_t unused = add_fact(b);
  EXPECT_FALSE(rename_fact(b, unused, "anger").ok);
  EXPECT_TRUE(remove_fact(b, unused).ok);

  b.nodes[asks].text = "gone";
  EXPECT_EQ(count_problems("there is none of"), 1U);
}

/// Of each kind, and with everything that there is to each changed
TEST_F(BehaviorTest, EverythingIsReadAsItWasWritten)
{
  const std::size_t root = add(NodeType::kSequence);
  add_fact(b);
  const auto put = [&](std::size_t node, int n) {
    Node& it = b.nodes[node];
    const Fields fields = fields_of(it);
    it.x = static_cast<float>(10 * n);
    it.y = 50.0F;
    it.value = (it.type == NodeType::kAttack) ? 3.0F : fields.has(Field::kValue) ? -2.5F : it.value;
    it.seconds = fields.has(Field::kSeconds) ? 0.25F : it.seconds;
    it.more = fields.has(Field::kMore) ? 1.5F : it.more;
    it.near = fields.has(Field::kNear) ? 11.0F : it.near;
    it.far = fields.has(Field::kFar) ? 77.0F : it.far;
    it.comparison = fields.has(Field::kComparison) ? Comparison::kLess : it.comparison;
    it.negated = fields.has(Field::kCheck);
    it.waits = fields.has(Field::kWaits);
    it.fast = fields.has(Field::kFast);
    it.repeats = it.type != NodeType::kPatrol;
    it.state = fields.has(Field::kState) ? Switch::kShut : it.state;
    if (fields.has(Field::kWho))
    {
      it.who = Who::kObject;
      it.object = "somebody";
    }
    if (fields.has(Field::kText) and it.type != NodeType::kGo)
    {
      it.text = "fact";
    }
  };
  int n = 0;
  const std::size_t spread = add(NodeType::kAll, root);
  for (std::size_t t = 1; t < kNodeTypeCount; ++t)
  {
    put(add(static_cast<NodeType>(t), root), ++n);
  }
  for (std::size_t c = 0; c < kCheckCount; ++c)
  {
    const std::size_t node = add(NodeType::kIf, spread);
    b.nodes[node].check = static_cast<Check>(c);
    check_changed(b.nodes[node]);
    put(node, ++n);
  }
  const std::size_t rest = add(NodeType::kAll, root, 9000.0F);
  for (std::size_t e = 0; e < kEventCount; ++e)
  {
    const std::size_t node = add(NodeType::kOn, rest);
    b.nodes[node].event = static_cast<Event>(e);
    event_changed(b.nodes[node]);
    put(node, ++n);
  }
  const std::size_t theirs = add(NodeType::kRemember, rest, 9000.0F);
  b.nodes[theirs].of_dialogue = true;
  b.nodes[theirs].adds = false;

  const std::string file = path("all.behavior.json");
  ASSERT_TRUE(save_behavior(file.c_str(), b).ok);
  const Status s = load_behavior(file.c_str(), other, arena);
  ASSERT_TRUE(s.ok) << s.message.c_str();
  ASSERT_EQ(other.node_count, b.node_count);
  for (const Node& was : b.all_nodes())
  {
    const std::size_t at = find_node(other, was.name.view());
    ASSERT_NE(at, kNone) << was.name.c_str();
    const Node& is = other.nodes[at];
    EXPECT_EQ(is.type, was.type) << was.name.c_str();
    EXPECT_EQ(summary(is).view(), summary(was).view()) << was.name.c_str();
    EXPECT_EQ(is.x, was.x) << was.name.c_str();
    for (const auto member : {&Node::value, &Node::seconds, &Node::more, &Node::near, &Node::far})
    {
      EXPECT_EQ(is.*member, was.*member) << was.name.c_str();
    }
    for (const auto member :
         {&Node::negated, &Node::waits, &Node::fast, &Node::adds, &Node::of_dialogue, &Node::repeats})
    {
      EXPECT_EQ(is.*member, was.*member) << was.name.c_str();
    }
    EXPECT_EQ(is.who, was.who) << was.name.c_str();
    EXPECT_EQ(is.state, was.state) << was.name.c_str();
    EXPECT_EQ(is.event, was.event) << was.name.c_str();
    const auto name_above = [](const Behavior& of, const Node& node) {
      return (node.above() == kNone) ? std::string{} : std::string{of.nodes[node.above()].name.view()};
    };
    EXPECT_EQ(name_above(other, is), name_above(b, was)) << was.name.c_str();
  }
  // And is written as it was read
  const std::string again = path("again.behavior.json");
  ASSERT_TRUE(save_behavior(again.c_str(), other).ok);
  EXPECT_EQ(read(again), read(file));
}

TEST_F(BehaviorTest, TheOneThatTheGameHas)
{
  const Status s = load_behavior("behavior/test/data/archer.behavior.json", b, arena);
  ASSERT_TRUE(s.ok) << s.message.c_str();
  EXPECT_EQ(b.nodes[b.root].name.view(), "root");
  const Children under = children_of(b, b.root);
  ASSERT_EQ(under.count, 2U);
  EXPECT_EQ(b.nodes[under.nodes[0]].name.view(), "hunt");
  EXPECT_EQ(b.nodes[under.nodes[1]].type, NodeType::kPatrol);
  EXPECT_EQ(summary(b.nodes[under.nodes[1]]).view(), "the path it has");
  std::array<Problem, 8> problems;
  EXPECT_EQ(check(b, problems), 0U) << problems[0].text.c_str();
  const std::string file = path("archer.behavior.json");
  ASSERT_TRUE(save_behavior(file.c_str(), b).ok);
  EXPECT_EQ(read(file), read("behavior/test/data/archer.behavior.json"));
}

TEST_F(BehaviorTest, TheOrderOfAFileGoesBeforeWhereItsStepsAre)
{
  ASSERT_TRUE(load(R"("a": {"type": "first", "children": ["z", "y", "x"], "at": [0, 0]},
    "x": {"type": "patrol", "at": [0, 0]}, "y": {"type": "patrol", "at": [5, 0]}, "z": {"type": "patrol", "at": [9, 0]})")
                .ok);
  const Children under = children_of(other, other.root);
  ASSERT_EQ(under.count, 3U);
  EXPECT_EQ(other.nodes[under.nodes[0]].name.view(), "z");
  EXPECT_EQ(other.nodes[under.nodes[1]].name.view(), "y");
  EXPECT_EQ(other.nodes[under.nodes[2]].name.view(), "x");

  // As it does where it says nothing of that
  ASSERT_TRUE(
    load(R"("a": {"type": "first", "children": ["c", "b"]}, "b": {"type": "patrol"}, "c": {"type": "talk"})").ok);
  EXPECT_EQ(other.nodes[children_of(other, other.root).nodes[0]].name.view(), "c");
  EXPECT_EQ(other.nodes[children_of(other, other.root).nodes[0]].who, Who::kPlayer);
}

TEST_F(BehaviorTest, WhatMakesNoSenseIsRefused)
{
  const auto refused = [this](const std::string& nodes, const char* why, const std::string& root = "a") {
    const Status s = load(nodes, root);
    EXPECT_FALSE(s.ok) << nodes;
    EXPECT_NE(s.message.view().find(why), std::string_view::npos) << s.message.c_str();
  };
  refused("", "no steps");
  refused(R"("a": {"type": "patrol"})", "where it starts", "b");
  refused(R"("a": {"type": "dance"})", "type");
  refused(R"("a": {"type": "first", "children": ["b"]})", "no such step");
  refused(R"("a": {"type": "first", "children": ["a"]})", "under");
  refused(R"("a": {"type": "first", "children": ["b", "b"]}, "b": {"type": "patrol"})", "under two others");
  refused(R"("a": {"type": "patrol", "children": []})", "no use for");
  refused(R"("a": {"type": "patrol", "seconds": 3})", "no use for");
  refused(R"("a": {"type": "patrol", "repeat": false})", "no use for");
  refused(R"("a": {"type": "remember", "name": "f"})", "either 'add' or 'set'");
  refused(R"("a": {"type": "on", "event": "becomes", "check": "chance"})", "chance");
  refused(
    R"("b": {"type": "if", "check": "night", "child": "c"}, "c": {"type": "if", "check": "night", "child": "b"},
             "a": {"type": "patrol"})",
    "already");
}

TEST_F(BehaviorTest, WhatIsMostLikelyNotMeantIsSaid)
{
  start_behavior(b);
  EXPECT_EQ(count_problems(""), 0U);
  const std::size_t when = add(NodeType::kOn, b.root, -100.0F);
  EXPECT_EQ(count_problems(""), 0U);
  b.nodes[when].waits = true;
  EXPECT_EQ(count_problems("never come to"), 1U);
  b.nodes[when].waits = false;
  b.nodes[when].event = Event::kSignal;
  EXPECT_EQ(count_problems("which Signal"), 1U);
  b.nodes[when].text = "come";
  const std::size_t repeat = add(NodeType::kRepeat, when);
  EXPECT_EQ(count_problems("nothing under it"), 1U);
  const std::size_t attack = add(NodeType::kAttack, repeat);
  b.nodes[attack].near = 90.0F;
  b.nodes[attack].who = Who::kObject;
  EXPECT_EQ(count_problems("further off"), 1U);
  EXPECT_EQ(count_problems("whom it is about"), 1U);
}

TEST_F(BehaviorTest, ANameSomebodyGaveIt)
{
  const std::size_t node = add(NodeType::kWait);
  EXPECT_FALSE(is_named(b.nodes[node]));
  EXPECT_FALSE(is_named(b.nodes[add(NodeType::kWait)]));
  for (const char* const name : {"waits", "wait_a", "wait2", "rest"})
  {
    EXPECT_TRUE(rename_node(b, node, name).ok);
    EXPECT_TRUE(is_named(b.nodes[node])) << name;
  }
}

TEST_F(BehaviorTest, UndoAndRedo)
{
  History history;
  create(history, arena, sizeof(Behavior) + (kMaxNodes + 16) * sizeof(Node));
  start_behavior(b);
  reset(history, b);
  EXPECT_FALSE(history.modified());
  const std::size_t added = add(NodeType::kPatrol, b.root, 300.0F);
  commit(history, b, "Add step");
  EXPECT_TRUE(history.modified());
  ASSERT_TRUE(undo(history, b));
  EXPECT_EQ(b.node_count, 2U);
  EXPECT_FALSE(history.modified());
  ASSERT_TRUE(redo(history, b));
  EXPECT_EQ(b.nodes[added].above(), b.root);
  mark_saved(history);
  EXPECT_FALSE(history.modified());
}

}  // namespace
}  // namespace lvl::behavior
