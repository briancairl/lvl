/**
 * @copyright 2027-present Brian Cairl
 *
 * @file dialogue_test.cpp
 *
 * test/data has copies of the game's own fixtures (gft: game/test/data/dialogue_fixture), which is what holds the two
 * to one format.
 */

// C++ Standard Library
#include <algorithm>
#include <array>
#include <fstream>
#include <iterator>
#include <string>

// GTest
#include <gtest/gtest.h>

// LVL
#include "lvl/core/file.hpp"
#include "lvl/core/json.hpp"
#include "lvl/core/memory.hpp"
#include "lvl/dialogue/dialogue.hpp"
#include "lvl/dialogue/dialogue_io.hpp"
#include "lvl/dialogue/history.hpp"

using namespace lvl;
using namespace lvl::dialogue;

namespace
{

constexpr const char* kKeeper = "dialogue/test/data/keeper.dialogue.json";
constexpr const char* kGifts = "dialogue/test/data/gifts.dialogue.json";

class DialogueTest : public ::testing::Test
{
protected:
  void SetUp() override
  {
    memory::create(arena, std::size_t{16} << 20, "test");
    memory::create(json_arena, std::size_t{16} << 20, "json");
    json::install(json_arena);
    create(d, arena);
    create(other, arena);
  }
  void TearDown() override
  {
    json::uninstall();
    memory::destroy(json_arena);
    memory::destroy(arena);
  }

  [[nodiscard]] static std::string temporary(const char* name) { return ::testing::TempDir() + name; }

  /// What is wrong with a dialogue of this text, or nothing
  std::string problem_with(const std::string& text)
  {
    const std::string path = temporary("written.dialogue.json");
    std::ofstream{path} << text;
    const Status s = load_dialogue(path.c_str(), d, arena);
    return s.ok ? std::string{} : std::string{s.message.view()};
  }

  /// The same of one with these steps
  std::string problem_with_nodes(const std::string& nodes)
  {
    return problem_with(
      R"({"format": "lvl-dialogue", "version": 1, "start": "a", "facts": {"f": 0}, "nodes": {)" + nodes + "}}");
  }

  [[nodiscard]] static std::string read_text(const char* path)
  {
    std::ifstream in{path};
    return {std::istreambuf_iterator<char>{in}, {}};
  }

  /// The whole file as nlohmann has it, to hold two against each other whatever their layout
  [[nodiscard]] static std::string canonical(const char* path)
  {
    json::Scope scope;
    Json j;
    EXPECT_TRUE(json::parse(read_text(path), j).ok);
    const JsonString text = json::dump(j);
    return {text.data(), text.size()};
  }

  [[nodiscard]] std::size_t node(const char* name) const { return find_node(d, name); }

  [[nodiscard]] std::size_t problems(const char* text) const
  {
    std::array<Problem, 64> found;
    const std::size_t count = check(d, found);
    return static_cast<std::size_t>(std::count_if(found.begin(), found.begin() + count, [text](const Problem& p) {
      return p.text.view().find(text) != std::string_view::npos;
    }));
  }

  memory::Arena arena;
  memory::Arena json_arena;
  Dialogue d;
  Dialogue other;
};

TEST_F(DialogueTest, TheGamesOwnIsReadAndWrittenAsItWas)
{
  ASSERT_EQ(load_dialogue(kKeeper, d, arena).message.view(), "");
  EXPECT_EQ(d.node_count, 12U);
  EXPECT_EQ(d.nodes[d.start].name.view(), "met");
  const Node& ask = d.nodes[node("ask")];
  ASSERT_EQ(ask.exit_count, 4U);
  EXPECT_TRUE(ask.exits[1].once);
  EXPECT_EQ(ask.exits[2].condition.subject, Subject::kFact);
  EXPECT_EQ(ask.exits[2].next.node(), node("told"));
  const Node& met = d.nodes[node("met")];
  EXPECT_EQ(met.exits[1].condition.subject, Subject::kVisits);
  EXPECT_EQ(met.exits[1].condition.index, node("hello"));
  EXPECT_EQ(link_of(met, 2).node(), node("hello"));
  EXPECT_EQ(problems(""), 0U);

  const std::string path = temporary("again.dialogue.json");
  ASSERT_TRUE(save_dialogue(path.c_str(), d).ok);
  EXPECT_EQ(canonical(path.c_str()), canonical(kKeeper));
}

TEST_F(DialogueTest, WhatIsGivenIsReadAndWrittenAsItWas)
{
  ASSERT_EQ(load_dialogue(kGifts, d, arena).message.view(), "");
  const Node& gift = d.nodes[node("gift")];
  EXPECT_EQ(gift.type, NodeType::kGive);
  EXPECT_EQ(gift.speaker, Speaker::kNpc);
  EXPECT_EQ(gift.item.view(), "sword_0");
  ASSERT_EQ(port_count(gift), 2U);
  EXPECT_EQ(link_of(gift, 0).node(), node("got"));
  EXPECT_EQ(link_of(gift, 1).node(), node("kept"));
  const Node& offer = d.nodes[node("offer")];
  EXPECT_EQ(offer.speaker, Speaker::kPlayer);
  EXPECT_TRUE(offer.item.empty());
  EXPECT_EQ(problems(""), 0U);
  const std::string path = temporary("gifts_again.dialogue.json");
  ASSERT_TRUE(save_dialogue(path.c_str(), d).ok);
  EXPECT_EQ(canonical(path.c_str()), canonical(kGifts));

  // Both of its ways out follow what they lead to
  remove_node(d, node("asked"));
  EXPECT_EQ(link_of(d.nodes[node("gift")], 1).node(), node("kept"));
  remove_node(d, node("kept"));
  EXPECT_EQ(link_of(d.nodes[node("gift")], 0).node(), node("got"));
  EXPECT_EQ(link_of(d.nodes[node("gift")], 1).node(), kNone);
}

TEST_F(DialogueTest, GivingThatMakesNoSenseIsSaid)
{
  start_dialogue(d);
  d.nodes[0].text.assign("Said.");
  const std::size_t give = add_node(d, NodeType::kGive, 0.0F, 0.0F);
  d.nodes[0].next = Link{give};
  d.nodes[give].next = Link{1U};
  EXPECT_EQ(problems("what is given"), 1U);
  d.nodes[give].item.assign("lamp");
  EXPECT_EQ(problems(""), 0U);
  d.nodes[give].next = Link{give};
  EXPECT_EQ(problems("nothing said"), 1U);
  // The player is asked each time, for as long as they have anything
  d.nodes[give].speaker = Speaker::kPlayer;
  d.nodes[give].item.clear();
  EXPECT_EQ(problems("nothing said"), 0U);
  EXPECT_EQ(problems("what is given"), 0U);
  d.nodes[give].otherwise = Link{give};
  EXPECT_EQ(problems("nothing said"), 1U);
}

TEST_F(DialogueTest, ANewOneIsReadBack)
{
  start_dialogue(d);
  EXPECT_EQ(d.node_count, 2U);
  const std::size_t choose = add_node(d, NodeType::kChoose, 10.4F, -20.6F);
  const std::size_t remember = add_node(d, NodeType::kRemember, 0.0F, 0.0F);
  EXPECT_EQ(d.fact_count, 1U);
  d.nodes[remember].adds = false;
  d.nodes[remember].value = -3;
  d.nodes[choose].exits[0].next = Link{remember};
  d.nodes[choose].exits[0].text.assign("One.\nTwo \"quoted\".");
  const std::string path = temporary("new.dialogue.json");
  ASSERT_TRUE(save_dialogue(path.c_str(), d).ok);
  copy(d, other);
  ASSERT_TRUE(load_dialogue(path.c_str(), d, arena).ok);
  ASSERT_EQ(d.node_count, other.node_count);
  EXPECT_EQ(d.nodes[node("choose")].exits[0].text, other.nodes[choose].exits[0].text);
  EXPECT_EQ(d.nodes[node("choose")].x, 10.0F);
  EXPECT_EQ(d.nodes[node("choose")].y, -21.0F);
  EXPECT_FALSE(d.nodes[node("remember")].adds);
  EXPECT_EQ(d.nodes[node("remember")].value, -3);
}

TEST_F(DialogueTest, AFullOneIsReadBack)
{
  start_dialogue(d);
  while (add_fact(d) != kNone)
  {
  }
  std::size_t n = 0;
  while ((n = add_node(d, NodeType::kChoose, 0.0F, 0.0F)) != kNone)
  {
    while (add_exit(d.nodes[n]))
    {
    }
    d.nodes[n].name.assign(std::string(50, 'n') + std::to_string(n));
    for (Exit& exit : d.nodes[n].exits)
    {
      exit.text.assign(std::string(191, 'x'));
      exit.condition = Condition{.subject = Subject::kVisits, .index = static_cast<std::uint16_t>(n)};
      exit.next = Link{n};
    }
  }
  EXPECT_EQ(d.node_count, kMaxNodes);
  const std::string path = temporary("full.dialogue.json");
  ASSERT_TRUE(save_dialogue(path.c_str(), d).ok);
  const Status s = load_dialogue(path.c_str(), other, arena);
  // There is little more memory for its JSON here than it is said to need
  ASSERT_TRUE(s.ok) << s.message;
  EXPECT_EQ(other.node_count, kMaxNodes);
  EXPECT_EQ(other.fact_count, kMaxFacts);
}

TEST_F(DialogueTest, OneWithNothingButKeysHasTheMemoryItNeeds)
{
  // The most there is to a document for the size of its text
  std::string nodes;
  for (std::size_t n = 0; n < kMaxNodes; ++n)
  {
    nodes += (n == 0) ? "\"a\":" : ",\"" + std::to_string(n) + "\":";
    nodes += R"({"type":"choose","at":[0,0],"options":[{},{},{},{},{},{},{},{"if":{"fact":"f"}}]})";
  }
  memory::Arena small;
  const std::size_t needed = (nodes.size() + 256) * 16 + (std::size_t{1} << 18);
  memory::create(small, needed, "small");
  json::uninstall();
  json::install(small);
  EXPECT_EQ(problem_with_nodes(nodes), "");
  EXPECT_EQ(d.node_count, kMaxNodes);
  json::uninstall();
  json::install(json_arena);
  memory::destroy(small);
}

TEST_F(DialogueTest, WhatMakesNoSenseIsRefused)
{
  const auto has = [](const std::string& message, const char* part) {
    EXPECT_NE(message.find(part), std::string::npos) << message;
  };
  has(problem_with("{"), "written.dialogue.json");
  has(problem_with("[]"), "not a dialogue");
  has(problem_with(R"({"format": "lvl-song"})"), "not a dialogue");
  has(problem_with(R"({"format": "lvl-dialogue", "version": 2})"), "version 2");
  has(problem_with_nodes(""), "no steps");
  has(problem_with_nodes(R"("b": {"type": "end"})"), "'start' is 'a'");
  has(problem_with_nodes(R"("a": {"type": "sing"})"), "step 'a'");
  has(problem_with_nodes(R"("a": {"type": "say", "next": "b"})"), "'next' is 'b'");
  has(problem_with_nodes(R"("a": {"type": "remember", "fact": "g", "add": 1})"), "no fact 'g'");
  has(problem_with_nodes(R"("a": {"type": "remember", "fact": "f"})"), "'add' or 'set'");
  has(problem_with_nodes(R"("a": {"type": "branch", "cases": [{"if": {"op": "<"}}]})"), "either a fact or visits");
  has(problem_with_nodes(R"("a": {"type": "say", "text": ")" + std::string(1024, 'x') + "\"}"), "more than 1023");
  // Saving would take it out of the file
  has(problem_with_nodes(R"("a": {"type": "say", "mood": "bright"})"), "'mood'");
  EXPECT_EQ(problem_with_nodes(R"("a": {"type": "say"}, "b": {"type": "end"})"), "");
  // With nothing said of where they are, they are not all in one place
  EXPECT_NE(d.nodes[0].y + d.nodes[0].x, d.nodes[1].y + d.nodes[1].x);
}

TEST_F(DialogueTest, TakingAStepOutLeavesTheRestRight)
{
  ASSERT_TRUE(load_dialogue(kKeeper, d, arena).ok);
  const std::size_t before = d.node_count;
  // One branch asks how often it has been said
  EXPECT_EQ(remove_node(d, node("hello")), 1U);
  EXPECT_EQ(d.node_count, before - 1);
  const Node& met = d.nodes[node("met")];
  EXPECT_EQ(met.exits[1].condition.subject, Subject::kNothing);
  EXPECT_EQ(met.exits[1].next.node(), node("again"));
  EXPECT_EQ(met.next.node(), kNone);
  EXPECT_EQ(d.nodes[node("ask")].exits[3].next.node(), node("bye"));
  EXPECT_EQ(d.nodes[d.start].name.view(), "met");
  remove_node(d, node("met"));
  EXPECT_LT(d.start, d.node_count);
  while (d.node_count > 1)
  {
    remove_node(d, d.node_count / 2);
  }
  remove_node(d, 0);
  EXPECT_EQ(d.node_count, 1U);
}

TEST_F(DialogueTest, NamesAreOneOfAKind)
{
  start_dialogue(d);
  const std::size_t second = add_node(d, NodeType::kSay, 0.0F, 0.0F);
  EXPECT_EQ(d.nodes[second].name.view(), "say_2");
  EXPECT_FALSE(rename_node(d, second, "say").ok);
  EXPECT_FALSE(rename_node(d, second, "").ok);
  EXPECT_TRUE(rename_node(d, second, "say_2").ok);
  EXPECT_TRUE(rename_node(d, second, "greeting").ok);
  const std::size_t copied = duplicate_node(d, second);
  EXPECT_EQ(d.nodes[copied].name.view(), "greeting_2");
}

TEST_F(DialogueTest, AFactGoesOnlyOnceNothingHasToDoWithIt)
{
  start_dialogue(d);
  const std::size_t a = add_fact(d);
  const std::size_t b = add_fact(d);
  ASSERT_TRUE(rename_fact(d, b, "trust").ok);
  EXPECT_FALSE(rename_fact(d, a, "trust").ok);
  const std::size_t branch = add_node(d, NodeType::kBranch, 0.0F, 0.0F);
  Condition& asks = d.nodes[branch].exits[0].condition;
  asks = Condition{.subject = Subject::kFact, .index = static_cast<std::uint16_t>(b)};
  EXPECT_FALSE(remove_fact(d, b).ok);
  EXPECT_TRUE(remove_fact(d, a).ok);
  EXPECT_EQ(d.facts[asks.index].name.view(), "trust");
}

TEST_F(DialogueTest, AnswersAreMovedAndTakenOut)
{
  start_dialogue(d);
  Node& choose = d.nodes[add_node(d, NodeType::kChoose, 0.0F, 0.0F)];
  while (add_exit(choose))
  {
  }
  ASSERT_EQ(choose.exit_count, kMaxExits);
  const auto texts = [&choose] {
    std::string all;
    for (std::size_t i = 0; i < choose.exit_count; ++i)
    {
      all += choose.exits[i].text.view();
    }
    return all;
  };
  for (std::size_t i = 0; i < kMaxExits; ++i)
  {
    choose.exits[i].text.assign(std::string(1, static_cast<char>('a' + i)));
  }
  move_exit(choose, 0, 2);
  EXPECT_EQ(texts(), "bcadefgh");
  move_exit(choose, 7, 1);
  EXPECT_EQ(texts(), "bhcadefg");
  remove_exit(choose, 0);
  EXPECT_EQ(texts(), "hcadefg");
  EXPECT_EQ(port_count(choose), 7U);
}

TEST_F(DialogueTest, WhatIsMostLikelyNotMeantIsSaid)
{
  start_dialogue(d);
  EXPECT_EQ(problems("says nothing"), 1U);
  d.nodes[0].text.assign("caf\xC3\xA9");
  EXPECT_EQ(problems("no letter for"), 1U);
  d.nodes[0].text.assign("Said.");
  EXPECT_EQ(problems(""), 0U);

  const std::size_t remember = add_node(d, NodeType::kRemember, 0.0F, 0.0F);
  EXPECT_EQ(problems("never come to"), 1U);
  d.nodes[0].next = Link{remember};
  const std::size_t branch = add_node(d, NodeType::kBranch, 0.0F, 0.0F);
  d.nodes[remember].next = Link{branch};
  d.nodes[branch].next = Link{remember};
  d.nodes[branch].exits[0].next = Link{1U};
  EXPECT_EQ(problems("nothing said"), 2U);
  EXPECT_EQ(problems("always so"), 1U);
  // By way of something that is said it is as it should be
  d.nodes[branch].next = Link{0U};
  EXPECT_EQ(problems("nothing said"), 0U);

  Node& choose = d.nodes[add_node(d, NodeType::kChoose, 0.0F, 0.0F)];
  choose.exits[0].text.assign("Once.");
  EXPECT_EQ(problems("no answer left"), 0U);
  choose.exits[0].once = true;
  EXPECT_EQ(problems("no answer left"), 1U);
}

TEST_F(DialogueTest, ArrangedStepsAreNotOverEachOther)
{
  ASSERT_TRUE(load_dialogue(kKeeper, d, arena).ok);
  static_cast<void>(add_node(d, NodeType::kSay, 0.0F, 0.0F));
  arrange(d);
  for (std::size_t a = 0; a < d.node_count; ++a)
  {
    for (std::size_t b = a + 1; b < d.node_count; ++b)
    {
      const Node& p = d.nodes[a];
      const Node& q = d.nodes[b];
      const bool apart = p.x + kNodeWidth <= q.x or q.x + kNodeWidth <= p.x or p.y + node_height(p) <= q.y or
        q.y + node_height(q) <= p.y;
      EXPECT_TRUE(apart) << p.name << " and " << q.name;
    }
  }
}

TEST_F(DialogueTest, EverythingCanBeUndone)
{
  History h;
  create(h, arena, sizeof(Dialogue) + kMaxNodes * sizeof(Node));
  start_dialogue(d);
  reset(h, d);
  EXPECT_FALSE(h.modified());
  EXPECT_FALSE(undo(h, d));
  const std::size_t added = add_node(d, NodeType::kSay, 0.0F, 0.0F);
  commit(h, d, "Add");
  remove_node(d, 0);
  commit(h, d, "Delete");
  mark_saved(h);
  EXPECT_FALSE(h.modified());
  ASSERT_TRUE(undo(h, d));
  EXPECT_TRUE(h.modified());
  EXPECT_EQ(d.node_count, 3U);
  EXPECT_EQ(d.nodes[added].name.view(), "say_2");
  ASSERT_TRUE(undo(h, d));
  EXPECT_EQ(d.node_count, 2U);
  ASSERT_TRUE(redo(h, d));
  ASSERT_TRUE(redo(h, d));
  EXPECT_FALSE(redo(h, d));
  EXPECT_FALSE(h.modified());
  // As far back as there is room for
  for (int n = 0; n < 1000; ++n)
  {
    d.nodes[0].value = n;
    commit(h, d, "Change");
  }
  EXPECT_TRUE(h.can_undo());
  while (undo(h, d))
  {
  }
  EXPECT_GT(d.nodes[0].value, 700);
}

}  // namespace
