/**
 * @copyright 2027-present Brian Cairl
 *
 * @file dialogue.hpp
 *
 * What two characters say to each other: a graph of steps, which the game goes through (its system/dialogue.hpp).
 *
 * A dialogue is the same for whoever has it. What has come of it between two characters, which is where they are, what
 * was said and what its facts have come to, is kept by the game for each two of them, and is what its conditions ask.
 *
 * Steps and facts are referred to by where they are in their arrays, so that renaming one is nothing to the others.
 * Everything here that takes one out sees to it that what referred to it is still right.
 */
#pragma once

// C++ Standard Library
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

// LVL
#include "lvl/core/fixed_string.hpp"
#include "lvl/core/json.hpp"
#include "lvl/core/memory.hpp"
#include "lvl/core/status.hpp"

namespace lvl::dialogue
{

inline constexpr std::size_t kMaxNodes = 256;
inline constexpr std::size_t kMaxFacts = 64;
/// As many answers as the game has room for. A branch has no more cases, though it could.
inline constexpr std::size_t kMaxExits = 8;
/// No step
inline constexpr std::size_t kNone = static_cast<std::size_t>(-1);

enum class NodeType : std::uint8_t
{
  /// One of the two says something
  kSay,
  /// The player picks an answer
  kChoose,
  /// Goes on by the first of its cases that is so, or else by the last way out
  kBranch,
  /// A fact is changed
  kRemember,
  /// The game is told of something
  kEvent,
  /// One of the two gives the other something of what they carry
  kGive,
  /// It is over, and where it leads to is where the two start the next time
  kEnd,
};
inline constexpr std::size_t kNodeTypeCount = 7;

enum class Speaker : std::uint8_t
{
  /// Whoever has the dialogue
  kNpc,
  /// Whoever they have it with
  kPlayer,
};

enum class Comparison : std::uint8_t
{
  kEqual,
  kNotEqual,
  kLess,
  kLessOrEqual,
  kGreater,
  kGreaterOrEqual,
};

enum class Subject : std::uint8_t
{
  /// It is always so
  kNothing,
  /// What a fact has come to
  kFact,
  /// How often the two have been at a step
  kVisits,
};

/// What has to be so for an answer to be there, or for a case to be taken
struct Condition
{
  Subject subject = Subject::kNothing;
  Comparison comparison = Comparison::kGreaterOrEqual;
  /// The fact or step
  std::uint16_t index = 0;
  std::int32_t value = 1;

  friend bool operator==(const Condition&, const Condition&) = default;
};

/// Where a step leads to, which may be nowhere: then it is over
struct Link
{
  std::uint16_t to = 0xFFFF;

  Link() = default;
  explicit Link(std::size_t node) : to{static_cast<std::uint16_t>((node == kNone) ? 0xFFFFU : node)} {}

  [[nodiscard]] std::size_t node() const { return (to == 0xFFFF) ? kNone : to; }

  friend bool operator==(const Link&, const Link&) = default;
};

/// An answer, or a case of a branch
struct Exit
{
  /// An answer's
  FixedString<192> text;
  Condition condition;
  Link next;
  /// An answer's: whether it is gone once it has been given
  bool once = false;

  friend bool operator==(const Exit&, const Exit&) = default;
};

struct Node
{
  /// What the file, and a saved game, know it by
  Name name;
  NodeType type = NodeType::kSay;
  Speaker speaker = Speaker::kNpc;
  /// What is said
  FixedString<1024> text;
  /// What the game is told of, and what about it
  Name event;
  FixedString<128> argument;
  /// The object that is given, by name. Where it is the player who gives, nothing is for them to pick something
  Name item;
  /// The fact that is changed, and whether by <code>value</code> or to it
  std::uint16_t fact = 0;
  bool adds = true;
  std::int32_t value = 1;
  /// Where it goes on. Of a branch, where none of its cases is so; of an end, for the next time.
  Link next;
  /// Where it goes on if nothing was given
  Link otherwise;
  std::array<Exit, kMaxExits> exits = {};
  std::uint8_t exit_count = 0;
  /// Where it is on the canvas
  float x = 0.0F;
  float y = 0.0F;
};

struct Fact
{
  Name name;
  /// What it is before anything has changed it
  std::int32_t initial = 0;
};

/// There is always at least one step, other than in one that has only been created
struct Dialogue
{
  std::span<Node> nodes;
  std::size_t node_count = 0;
  std::array<Fact, kMaxFacts> facts = {};
  std::size_t fact_count = 0;
  /// Where two that have never spoken start
  std::size_t start = 0;

  [[nodiscard]] std::span<Node> all_nodes() { return nodes.first(node_count); }
  [[nodiscard]] std::span<const Node> all_nodes() const { return nodes.first(node_count); }
  [[nodiscard]] std::span<const Fact> all_facts() const { return std::span{facts}.first(fact_count); }
};

/// Gives a dialogue room for <code>kMaxNodes</code> steps
void create(Dialogue& dialogue, memory::Arena& arena);

/// Makes it what a new one is: somebody saying nothing yet, and an end
void start_dialogue(Dialogue& dialogue);

void copy(const Dialogue& from, Dialogue& to);

/// What a step of this type is called
[[nodiscard]] const char* type_label(NodeType type);

/**
 * @name The ways out of a step
 *
 * One for each answer of a choice; one for each case of a branch, and one more; two where something is given, which are
 * for when it was and for when it was not; and one for anything else.
 * @{
 */
[[nodiscard]] std::size_t port_count(const Node& node);
/// Whether there is a line on the canvas for each, rather than the one being level with the title
[[nodiscard]] bool has_port_rows(const Node& node);
[[nodiscard]] Link& link_of(Node& node, std::size_t port);
[[nodiscard]] const Link& link_of(const Node& node, std::size_t port);
/** @} */

[[nodiscard]] std::size_t find_node(const Dialogue& dialogue, std::string_view name);
[[nodiscard]] std::size_t find_fact(const Dialogue& dialogue, std::string_view name);

/// Adds a step, named after what it is; <code>kNone</code> if there is no room. One that remembers needs a fact to, and
/// is given one if there is none.
std::size_t add_node(Dialogue& dialogue, NodeType type, float x, float y);

/// Adds one just like it, beside it
std::size_t duplicate_node(Dialogue& dialogue, std::size_t node);

/**
 * @brief Takes a step out, other than the last there is
 *
 * What led to it leads nowhere, and what depended on having been there depends on nothing. Gives how many of the latter
 * there were.
 */
std::size_t remove_node(Dialogue& dialogue, std::size_t node);

/// Fails if the name is empty or another's
Status rename_node(Dialogue& dialogue, std::size_t node, std::string_view name);

/// Adds an answer or a case; false if there is no room
bool add_exit(Node& node);
void remove_exit(Node& node, std::size_t exit);
void move_exit(Node& node, std::size_t from, std::size_t to);

/// Adds a fact, under a name that is not taken; <code>kNone</code> if there is no room
std::size_t add_fact(Dialogue& dialogue);
/// Fails if something changes it or depends on it
Status remove_fact(Dialogue& dialogue, std::size_t fact);
Status rename_fact(Dialogue& dialogue, std::size_t fact, std::string_view name);

/// The size of a step on the canvas: a title, as many lines of what it says, and a row for each of several ways out
inline constexpr float kNodeWidth = 220.0F;
inline constexpr float kTitleHeight = 24.0F;
inline constexpr float kLineHeight = 17.0F;
inline constexpr std::size_t kTextLines = 3;
[[nodiscard]] float node_height(const Node& node);
/// How far down the side of a step one of its ways out is
[[nodiscard]] float port_y(const Node& node, std::size_t port);

/// Lays the steps out from left to right in the order that they come, from the start
void arrange(Dialogue& dialogue);

/// Something about a dialogue that is most likely not meant, though the game goes through it all the same
struct Problem
{
  std::size_t node = kNone;
  FixedString<160> text;
};

/// Looks for those, as far as there is room for them; gives how many there are of that
std::size_t check(const Dialogue& dialogue, std::span<Problem> problems);

}  // namespace lvl::dialogue

namespace lvl
{

template <> struct EnumNames<dialogue::NodeType>
{
  static constexpr std::array<std::string_view, 7> kNames =
    {"say", "choose", "branch", "remember", "event", "give", "end"};
};

template <> struct EnumNames<dialogue::Speaker>
{
  static constexpr std::array<std::string_view, 2> kNames = {"npc", "player"};
};

template <> struct EnumNames<dialogue::Comparison>
{
  static constexpr std::array<std::string_view, 6> kNames = {"==", "!=", "<", "<=", ">", ">="};
};

}  // namespace lvl
