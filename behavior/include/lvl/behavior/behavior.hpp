/**
 * @copyright 2027-present Brian Cairl
 *
 * @file behavior.hpp
 *
 * What an object does by itself: a tree of steps, which the game goes through from the top in every tick (its
 * system/behavior.hpp).
 *
 * Each step works out, fails, or is still under way, and the ones above it go by that. Steps come in three kinds: those
 * with any number of others under them, which say in what order and how many of them are done; those with one, which
 * say when and for how long that is; and those with none, which are something to do.
 *
 * A step is under one other at most, and the ones under it are in the order that they are on the canvas, from left to
 * right. So moving one past another is what changes which comes first.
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

namespace lvl::behavior
{

inline constexpr std::size_t kMaxNodes = 256;
inline constexpr std::size_t kMaxFacts = 64;
/// As many as the game takes: under one step, and one under another
inline constexpr std::size_t kMaxChildren = 32;
inline constexpr std::size_t kMaxDepth = 32;
/// No step
inline constexpr std::size_t kNone = static_cast<std::size_t>(-1);

/// In the order of the game's BehaviorNodeType
enum class NodeType : std::uint8_t
{
  kSequence,
  kFirst,
  kAll,
  kRandom,
  kIf,
  kOn,
  kRepeat,
  kFor,
  kCooldown,
  kOnce,
  kSteady,
  kWait,
  kTarget,
  kForget,
  kFace,
  kFollow,
  kFlee,
  kAttack,
  kGo,
  kPatrol,
  kTalk,
  kGive,
  kDrop,
  kInteract,
  kRemember,
  kSignal,
  kSwitch,
  kHurt,
  kHeal,
};
inline constexpr std::size_t kNodeTypeCount = 29;

enum class Kind : std::uint8_t
{
  /// Any number of steps under it
  kComposite,
  /// One at most
  kDecorator,
  /// None: it is something to do
  kAction,
};

/// Who a step is about. In the order of the game's BehaviorWho
enum class Who : std::uint8_t
{
  kTarget,
  kSelf,
  kAttacker,
  kCause,
  kPlayer,
  kSeen,
  kSeenPlayer,
  kSeenAny,
  kCarrier,
  kObject,
};
inline constexpr std::size_t kWhoCount = 10;

/// What a condition is about. In the order of the game's BehaviorCheck
enum class Check : std::uint8_t
{
  kHealth,
  kStamina,
  kFact,
  kDialogueFact,
  kDialogueVisits,
  kDistance,
  kPlaceDistance,
  kTemperature,
  kHour,
  kChance,
  kAnyone,
  kSees,
  kCarries,
  kNight,
  kRaining,
  kSnowing,
  kSeason,
  kWorld,
};
inline constexpr std::size_t kCheckCount = 18;

/// What can happen. In the order of the game's BehaviorEvent
enum class Event : std::uint8_t
{
  kHurt,
  kDied,
  kItemGained,
  kItemLost,
  kPickedUp,
  kPutDown,
  kInteracted,
  kTalkBegan,
  kTalkEnded,
  kSignal,
  kEnteredWorld,
  kEnteredRegion,
  kTired,
  kRested,
  kBumped,
  kDay,
  kNight,
  kRain,
  kRainStopped,
  kSnow,
  kSnowStopped,
  kTemperatureAbove,
  kTemperatureBelow,
  kBecomes,
};
inline constexpr std::size_t kEventCount = 24;

enum class Comparison : std::uint8_t
{
  kEqual,
  kNotEqual,
  kLess,
  kLessOrEqual,
  kGreater,
  kGreaterOrEqual,
};

/// What a static is made to be
enum class Switch : std::uint8_t
{
  kOther,
  kOpen,
  kShut,
};

/// Which of its members a step has a use for, one bit each
enum class Field : std::uint32_t
{
  /// <code>check</code>, and whether it is the other way round
  kCheck = 1U << 0U,
  /// What that is held against
  kComparison = 1U << 1U,
  kValue = 1U << 2U,
  kEvent = 1U << 3U,
  /// What is meant by which goes by the step: see <code>text_label</code>
  kText = 1U << 4U,
  kWho = 1U << 5U,
  kWaits = 1U << 6U,
  kFast = 1U << 7U,
  kState = 1U << 8U,
  /// Whether a fact is added to or set, and whose it is
  kChange = 1U << 9U,
  kSeconds = 1U << 10U,
  kMore = 1U << 11U,
  kNear = 1U << 12U,
  kFar = 1U << 13U,
  kRepeats = 1U << 14U,
};

struct Fields
{
  std::uint32_t bits = 0;

  [[nodiscard]] bool has(Field field) const { return (bits & static_cast<std::uint32_t>(field)) != 0; }
};

struct Node
{
  /// What the file, and a saved game, know it by
  Name name;
  NodeType type = NodeType::kSequence;
  /// The step that it is under, or 0xFFFF
  std::uint16_t parent = 0xFFFF;
  Check check = Check::kHealth;
  Comparison comparison = Comparison::kGreaterOrEqual;
  Event event = Event::kHurt;
  Who who = Who::kTarget;
  Switch state = Switch::kOther;
  bool negated = false;
  bool waits = false;
  bool fast = false;
  bool adds = true;
  bool of_dialogue = false;
  /// Goes along its path over and over again, rather than once
  bool repeats = true;
  /// A fact, a thing, a place, a path, a static, a signal, a season, a level, or a step of a dialogue
  FixedString<128> text;
  /// Whom it is about, where that is somebody in particular
  Name object;
  float value = 0.0F;
  float seconds = 0.0F;
  float more = 0.0F;
  float near = 0.0F;
  float far = 0.0F;
  /// Where it is on the canvas
  float x = 0.0F;
  float y = 0.0F;

  [[nodiscard]] std::size_t above() const { return (parent == 0xFFFF) ? kNone : parent; }
};

/// A number of the object's own, which its steps can change and ask for
struct Fact
{
  Name name;
  std::int32_t initial = 0;
};

/// There is always at least one step, other than in one that has only been created
struct Behavior
{
  std::span<Node> nodes;
  std::size_t node_count = 0;
  std::array<Fact, kMaxFacts> facts = {};
  std::size_t fact_count = 0;
  /// The step at the top, which is under none
  std::size_t root = 0;

  [[nodiscard]] std::span<Node> all_nodes() { return nodes.first(node_count); }
  [[nodiscard]] std::span<const Node> all_nodes() const { return nodes.first(node_count); }
  [[nodiscard]] std::span<const Fact> all_facts() const { return std::span{facts}.first(fact_count); }
};

/// Gives a behavior room for <code>kMaxNodes</code> steps
void create(Behavior& behavior, memory::Arena& arena);

/// Makes it what a new one is: the first thing that works out, of nothing yet but waiting
void start_behavior(Behavior& behavior);

void copy(const Behavior& from, Behavior& to);

/**
 * @name What things are called, and what they are for
 * @{
 */
[[nodiscard]] const char* type_label(NodeType type);
[[nodiscard]] const char* type_help(NodeType type);
[[nodiscard]] const char* who_label(Who who);
[[nodiscard]] const char* check_label(Check check);
[[nodiscard]] const char* event_label(Event event);
/// What <code>Node::text</code> is of a step that has a use for it
[[nodiscard]] const char* text_label(const Node& node);
/** @} */

[[nodiscard]] Kind kind_of(NodeType type);

/// Whether a condition is about a number, rather than being so or not
[[nodiscard]] bool is_number(Check check);

[[nodiscard]] Fields fields_of(const Node& node);

/// Has all that a step could use but its name, its place and whom it is under be what the game would take it to be
void set_defaults(Node& node);
/// The same once its condition is about something else, or something else is waited for, for all that goes by that
void check_changed(Node& node);
void event_changed(Node& node);

/// What a step does in so many words, without what it is called; empty where that says it all
[[nodiscard]] FixedString<192> summary(const Node& node);

/// Whether a step has a name that somebody gave it, rather than the one that it was added under
[[nodiscard]] bool is_named(const Node& node);

[[nodiscard]] std::size_t find_node(const Behavior& behavior, std::string_view name);
[[nodiscard]] std::size_t find_fact(const Behavior& behavior, std::string_view name);

/// Those under a step, in order
struct Children
{
  std::array<std::uint16_t, kMaxNodes> nodes = {};
  std::size_t count = 0;

  [[nodiscard]] const std::uint16_t* begin() const { return nodes.data(); }
  [[nodiscard]] const std::uint16_t* end() const { return nodes.data() + count; }
};
[[nodiscard]] Children children_of(const Behavior& behavior, std::size_t node);

/// Whether the one is under the other, however far, or is it
[[nodiscard]] bool is_under(const Behavior& behavior, std::size_t node, std::size_t above);

/// Adds a step, named after what it is and under none; <code>kNone</code> if there is no room
std::size_t add_node(Behavior& behavior, NodeType type, float x, float y);

/// Adds a copy of a step and of all that is under it, beside it and under none; <code>kNone</code> if there is no room
std::size_t duplicate_tree(Behavior& behavior, std::size_t node);

/// Takes a step out, other than the last there is. What was under it is under none then.
void remove_node(Behavior& behavior, std::size_t node);
/// The same, with all that is under it. If that is everything there is, one is left.
void remove_tree(Behavior& behavior, std::size_t node);

/// Puts a step under another, or under none for <code>kNone</code>. Where there is room for one only, that is let go
/// of. Fails if it is no place for it.
Status put_under(Behavior& behavior, std::size_t node, std::size_t above);

/// Has a step be the one at the top, which takes it out from under any other
void set_root(Behavior& behavior, std::size_t node);

/// Fails if the name is empty or another's
Status rename_node(Behavior& behavior, std::size_t node, std::string_view name);

/// Adds a fact, under a name that is not taken; <code>kNone</code> if there is no room
std::size_t add_fact(Behavior& behavior);
/// Fails if a step has to do with it
Status remove_fact(Behavior& behavior, std::size_t fact);
/// Has the steps that have to do with it go by the new name
Status rename_fact(Behavior& behavior, std::size_t fact, std::string_view name);

/// The size of a step on the canvas: a title, its name if it was given one, and what it does in two lines at most
inline constexpr float kNodeWidth = 172.0F;
inline constexpr float kTitleHeight = 24.0F;
inline constexpr float kLineHeight = 16.0F;
[[nodiscard]] float node_height(const Node& node);

/// Lays the steps out from the top down, each over the middle of those under it, which stay in order
void arrange(Behavior& behavior);

/// Something about a behavior that is most likely not meant
struct Problem
{
  std::size_t node = kNone;
  FixedString<192> text;
};

/// Looks for those, as far as there is room for them; gives how many there are of that
std::size_t check(const Behavior& behavior, std::span<Problem> problems);

}  // namespace lvl::behavior

namespace lvl
{

template <> struct EnumNames<behavior::NodeType>
{
  static constexpr std::array<std::string_view, behavior::kNodeTypeCount> kNames = {
    "sequence", "first", "all",    "random",   "if",       "on",     "repeat", "for",    "cooldown", "once",
    "steady",   "wait",  "target", "forget",   "face",     "follow", "flee",   "attack", "go",       "patrol",
    "talk",     "give",  "drop",   "interact", "remember", "signal", "switch", "hurt",   "heal"};
};

template <> struct EnumNames<behavior::Who>
{
  static constexpr std::array<std::string_view, behavior::kWhoCount> kNames =
    {"target", "self", "attacker", "cause", "player", "seen", "seen_player", "seen_any", "carrier", "object"};
};

template <> struct EnumNames<behavior::Check>
{
  static constexpr std::array<std::string_view, behavior::kCheckCount> kNames = {
    "health",
    "stamina",
    "fact",
    "dialogue_fact",
    "dialogue_visits",
    "distance",
    "place_distance",
    "temperature",
    "hour",
    "chance",
    "anyone",
    "sees",
    "carries",
    "night",
    "raining",
    "snowing",
    "season",
    "world"};
};

template <> struct EnumNames<behavior::Event>
{
  static constexpr std::array<std::string_view, behavior::kEventCount> kNames = {
    "hurt",
    "died",
    "item_gained",
    "item_lost",
    "picked_up",
    "put_down",
    "interacted",
    "talk_began",
    "talk_ended",
    "signal",
    "entered_world",
    "entered_region",
    "tired",
    "rested",
    "bumped",
    "day",
    "night",
    "rain",
    "rain_stopped",
    "snow",
    "snow_stopped",
    "temperature_above",
    "temperature_below",
    "becomes"};
};

template <> struct EnumNames<behavior::Comparison>
{
  static constexpr std::array<std::string_view, 6> kNames = {"==", "!=", "<", "<=", ">", ">="};
};

template <> struct EnumNames<behavior::Switch>
{
  static constexpr std::array<std::string_view, 3> kNames = {"other", "open", "shut"};
};

}  // namespace lvl
