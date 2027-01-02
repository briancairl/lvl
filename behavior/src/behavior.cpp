/**
 * @copyright 2027-present Brian Cairl
 *
 * @file behavior.cpp
 */

// C++ Standard Library
#include <algorithm>
#include <cmath>

// LVL
#include "lvl/behavior/behavior.hpp"
#include "lvl/core/logging.hpp"

namespace lvl::behavior
{
namespace
{

constexpr float kColumnGap = 24.0F;
constexpr float kRowGap = 46.0F;

static_assert(EnumNames<NodeType>::kNames.size() == static_cast<std::size_t>(NodeType::kHeal) + 1);
static_assert(EnumNames<Who>::kNames.size() == static_cast<std::size_t>(Who::kObject) + 1);
static_assert(EnumNames<Check>::kNames.size() == static_cast<std::size_t>(Check::kWorld) + 1);
static_assert(EnumNames<Event>::kNames.size() == static_cast<std::size_t>(Event::kBecomes) + 1);

/// The first of "wait", "wait_2", ... that <code>taken</code> does not say is
template <typename TakenT> [[nodiscard]] Name free_name(std::string_view like, TakenT&& taken)
{
  Name name{like};
  for (int n = 2; taken(name.view()); ++n)
  {
    name.assign(format<64>("%.*s_%d", static_cast<int>(std::min<std::size_t>(like.size(), 56)), like.data(), n));
  }
  return name;
}

[[nodiscard]] Name free_node_name(const Behavior& b, std::string_view like)
{
  return free_name(like, [&b](std::string_view name) { return find_node(b, name) != kNone; });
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

/// Whether a step has to do with a fact of the object's own, which its text is the name of then
[[nodiscard]] bool has_fact(const Node& node)
{
  return (node.type == NodeType::kRemember and !node.of_dialogue) or
    (fields_of(node).has(Field::kCheck) and node.check == Check::kFact);
}

[[nodiscard]] bool has_who(Check check)
{
  switch (check)
  {
  case Check::kHealth:
  case Check::kStamina:
  case Check::kDialogueFact:
  case Check::kDialogueVisits:
  case Check::kDistance:
  case Check::kPlaceDistance:
  case Check::kAnyone:
  case Check::kSees:
  case Check::kCarries:
  case Check::kWorld:
    return true;
  default:
    return false;
  }
}

[[nodiscard]] bool has_text(Check check)
{
  switch (check)
  {
  case Check::kFact:
  case Check::kDialogueFact:
  case Check::kDialogueVisits:
  case Check::kPlaceDistance:
  case Check::kCarries:
  case Check::kSeason:
  case Check::kWorld:
    return true;
  default:
    return false;
  }
}

/// Whom the game takes a condition to be about where it does not say
[[nodiscard]] Who usual_who(Check check)
{
  switch (check)
  {
  case Check::kHealth:
  case Check::kStamina:
  case Check::kCarries:
  case Check::kPlaceDistance:
    return Who::kSelf;
  case Check::kDialogueFact:
  case Check::kDialogueVisits:
  case Check::kSees:
    return Who::kPlayer;
  default:
    return Who::kTarget;
  }
}

/// The same of something to do
[[nodiscard]] Who usual_who(NodeType type)
{
  switch (type)
  {
  case NodeType::kTarget:
    return Who::kSeen;
  case NodeType::kTalk:
  case NodeType::kGive:
  case NodeType::kRemember:
    return Who::kPlayer;
  case NodeType::kHeal:
    return Who::kSelf;
  default:
    return Who::kTarget;
  }
}

/// Of whom a step is, as part of a sentence
[[nodiscard]] FixedString<80> who_of(const Node& node)
{
  return (node.who == Who::kObject) ? FixedString<80>{node.object.empty() ? "(nobody)" : node.object.view()}
                                    : FixedString<80>{who_label(node.who)};
}

/// The same where it is somebody who is, or has, something
[[nodiscard]] FixedString<80> subject_of(const Node& node)
{
  return (node.who == Who::kSelf) ? FixedString<80>{"it"} : who_of(node);
}

[[nodiscard]] FixedString<96> owner_of(const Node& node)
{
  return (node.who == Who::kSelf) ? FixedString<96>{"its"} : FixedString<96>{format<96>("%s's", who_of(node).c_str())};
}

[[nodiscard]] FixedString<192> condition_summary(const Node& node)
{
  const auto who = subject_of(node);
  const auto whose = owner_of(node);
  const char* const text = node.text.empty() ? "(nothing)" : node.text.c_str();
  const char* const op = enum_name(node.comparison).data();
  const double value = node.value;
  const char* const no = node.negated ? "not: " : "";
  switch (node.check)
  {
  case Check::kHealth:
    return format<192>("%s%s health %s %g%%", no, whose.c_str(), op, value);
  case Check::kStamina:
    return format<192>("%s%s stamina %s %g%%", no, whose.c_str(), op, value);
  case Check::kFact:
    return format<192>("%s%s %s %g", no, text, op, value);
  case Check::kDialogueFact:
    return format<192>("%s%s, with %s, %s %g", no, text, who_of(node).c_str(), op, value);
  case Check::kDialogueVisits:
    return format<192>("%sbeen at '%s' with %s %s %g", no, text, who_of(node).c_str(), op, value);
  case Check::kDistance:
    return format<192>("%s%s is %s %g away", no, who.c_str(), op, value);
  case Check::kPlaceDistance:
    return format<192>("%s%s is %s %g from %s", no, who.c_str(), op, value, text);
  case Check::kTemperature:
    return format<192>("%stemperature %s %g C", no, op, value);
  case Check::kHour:
    return format<192>("%shour %s %g", no, op, value);
  case Check::kChance:
    return format<192>("%s%g%% of the time", no, value);
  case Check::kAnyone:
    return format<192>("there is %s%s", node.negated ? "no " : "", who_of(node).c_str());
  case Check::kSees:
    return format<192>("%s %s", node.negated ? "does not see" : "sees", who_of(node).c_str());
  case Check::kCarries:
    return format<192>("%s %s %s", who.c_str(), node.negated ? "does not have" : "has", text);
  case Check::kNight:
    return FixedString<192>{node.negated ? "it is day" : "it is night"};
  case Check::kRaining:
    return FixedString<192>{node.negated ? "it does not rain" : "it rains"};
  case Check::kSnowing:
    return FixedString<192>{node.negated ? "it does not snow" : "it snows"};
  case Check::kSeason:
    return format<192>("it is %s%s", node.negated ? "not " : "", text);
  case Check::kWorld:
    return format<192>("%s is %sin %s", who.c_str(), node.negated ? "not " : "", text);
  }
  return {};
}

/// How many steps are on the longest way down from one
[[nodiscard]] std::size_t depth_below(const Behavior& b, std::size_t node)
{
  std::size_t deepest = 0;
  for (std::size_t n = 0; n < b.node_count; ++n)
  {
    std::size_t depth = 1;
    std::size_t at = n;
    while (at != node and at != kNone)
    {
      at = b.nodes[at].above();
      ++depth;
    }
    deepest = (at == node) ? std::max(deepest, depth) : deepest;
  }
  return deepest;
}

[[nodiscard]] std::size_t depth_of(const Behavior& b, std::size_t node)
{
  std::size_t depth = 0;
  for (std::size_t at = node; at != kNone; at = b.nodes[at].above())
  {
    ++depth;
  }
  return depth;
}

/// Has what referred to steps after one that is gone be right
void forget_node(Behavior& b, std::size_t node)
{
  for (Node& each : b.all_nodes())
  {
    const std::size_t above = each.above();
    if (above != kNone)
    {
      each.parent = static_cast<std::uint16_t>((above == node) ? 0xFFFFU : (above > node) ? above - 1 : above);
    }
  }
}

}  // namespace

void create(Behavior& behavior, memory::Arena& arena)
{
  behavior.nodes = {memory::allocate<Node>(arena, kMaxNodes, Node{}), kMaxNodes};
}

void start_behavior(Behavior& behavior)
{
  behavior.node_count = behavior.fact_count = behavior.root = 0;
  const std::size_t root = add_node(behavior, NodeType::kFirst, 0.0F, 0.0F);
  const std::size_t wait = add_node(behavior, NodeType::kWait, 0.0F, 0.0F);
  static_cast<void>(put_under(behavior, wait, root));
  arrange(behavior);
}

void copy(const Behavior& from, Behavior& to)
{
  const std::span<Node> nodes = to.nodes;
  std::copy(from.nodes.begin(), from.nodes.begin() + static_cast<std::ptrdiff_t>(from.node_count), nodes.begin());
  to = from;
  to.nodes = nodes;
}

const char* type_label(NodeType type)
{
  constexpr std::array<const char*, kNodeTypeCount> kLabels = {
    "Sequence", "First that works", "All at once", "Any one", "If",     "When",
    "Repeat",   "For a while",      "Cooldown",    "Once",    "Steady", "Wait",
    "Target",   "Forget",           "Face",        "Follow",  "Flee",   "Attack",
    "Go to",    "Patrol",           "Talk",        "Give",    "Drop",   "Interact",
    "Remember", "Signal",           "Switch",      "Hurt",    "Heal"};
  return kLabels[static_cast<std::size_t>(type)];
}

const char* type_help(NodeType type)
{
  constexpr std::array<const char*, kNodeTypeCount> kHelp = {
    "Does what is under it one after another, from left to right, for as long as each works out. It fails where one of "
    "them does.",
    "Does the first of what is under it that works out, from left to right. While one is under way, one further to the "
    "left takes over once its condition comes to be met, or what it waits for happens.",
    "Does all that is under it at once. It is done when each is, and fails as soon as one does.",
    "Does any one of what is under it, chosen anew each time.",
    "Does what is under it for as long as its condition is met, and fails where it is not. With nothing under it, it "
    "is "
    "only the question.",
    "Does what is under it, to its end, each time that something happens.",
    "Does what is under it again and again: so many times, or until it fails.",
    "Does what is under it for so long at most.",
    "Once it is over, it is not done again for so long.",
    "Does what is under it once, and never again.",
    "Only looks at what is under it once the object has kept doing the same for so long, for it not to waver.",
    "Stands still for so long.",
    "Has somebody be whom the object is after. Fails if there is nobody like that.",
    "Is after nobody anymore, and holds nothing against anybody.",
    "Turns to somebody.",
    "Walks up to somebody, and runs if they are far away. It is done once they are near.",
    "Runs from somebody, until they are far enough away.",
    "Keeps between two distances of somebody, and uses what it has in a slot for as long as it does. It is done once "
    "they are dead.",
    "Finds its way to a place or to somebody, around what is in the way. Fails if there is none.",
    "Goes along a path from the nearest node on, and around what is in the way. One that is named here is the object's "
    "from then on, and with none it is the one that the object has. It is done at the end of one that is not to "
    "repeat, "
    "and fails if there is none.",
    "Begins the dialogue that it has with the player, and is done once that is over. Fails if they are too far apart.",
    "Gives somebody something that it has on it. Fails if it has not, or if there is no room for it.",
    "Puts down something that it has on it, or everything.",
    "Interacts with what is in front of it, as the player does.",
    "Changes a fact: one of its own, or one of the dialogue that it has with somebody.",
    "Calls out. Whoever has a When for a signal by that name hears it.",
    "Opens or shuts a door, or another static.",
    "Takes health from somebody.",
    "Gives health to somebody."};
  return kHelp[static_cast<std::size_t>(type)];
}

const char* who_label(Who who)
{
  constexpr std::array<const char*, kWhoCount> kLabels = {
    "its target",
    "itself",
    "its attacker",
    "whoever caused it",
    "the player",
    "the closest it sees",
    "the player, if seen",
    "anything it sees",
    "who carries it",
    "the object"};
  return kLabels[static_cast<std::size_t>(who)];
}

const char* check_label(Check check)
{
  constexpr std::array<const char*, kCheckCount> kLabels = {
    "Health (%)",
    "Stamina (%)",
    "Fact",
    "Fact of a dialogue",
    "Been at a step of a dialogue",
    "Distance",
    "Distance to a place",
    "Temperature (C)",
    "Hour of the day",
    "Chance (%)",
    "There is somebody",
    "Sees",
    "Has an item",
    "Night",
    "Rain",
    "Snow",
    "Season",
    "Is in a level"};
  return kLabels[static_cast<std::size_t>(check)];
}

const char* event_label(Event event)
{
  constexpr std::array<const char*, kEventCount> kLabels = {
    "It is hurt",
    "It dies",
    "It gets an item",
    "It loses an item",
    "It is picked up",
    "It is put down",
    "It is interacted with",
    "A talk begins",
    "A talk ends",
    "A signal, or a dialogue's event",
    "It comes into a level",
    "It comes into a region",
    "It is out of breath",
    "It is rested",
    "It bumps into something",
    "Day breaks",
    "Night falls",
    "It starts to rain",
    "It stops raining",
    "It starts to snow",
    "It stops snowing",
    "It gets warmer than",
    "It gets colder than",
    "A condition comes to be met"};
  return kLabels[static_cast<std::size_t>(event)];
}

const char* text_label(const Node& node)
{
  if (fields_of(node).has(Field::kCheck))
  {
    switch (node.check)
    {
    case Check::kDialogueVisits:
      return "Step";
    case Check::kPlaceDistance:
      return "Place";
    case Check::kCarries:
      return "Item";
    case Check::kSeason:
      return "Season";
    case Check::kWorld:
      return "Level";
    default:
      return "Fact";
    }
  }
  switch (node.type)
  {
  case NodeType::kOn:
    return (node.event == Event::kSignal) ? "Signal" : "Item";
  case NodeType::kGo:
    return "Place";
  case NodeType::kPatrol:
    return "Path";
  case NodeType::kRemember:
    return "Fact";
  case NodeType::kSignal:
    return "Signal";
  case NodeType::kSwitch:
    return "Static";
  default:
    return "Item";
  }
}

Kind kind_of(NodeType type)
{
  return (type <= NodeType::kRandom) ? Kind::kComposite
    : (type <= NodeType::kSteady)    ? Kind::kDecorator
                                     : Kind::kAction;
}

bool is_number(Check check) { return check <= Check::kHour; }

Fields fields_of(const Node& node)
{
  Fields out;
  const auto use = [&out](auto... fields) { ((out.bits |= static_cast<std::uint32_t>(fields)), ...); };
  const auto use_condition = [&] {
    use(Field::kCheck);
    if (is_number(node.check))
    {
      use(Field::kComparison, Field::kValue);
    }
    if (node.check == Check::kChance)
    {
      use(Field::kValue);
    }
    if (has_who(node.check))
    {
      use(Field::kWho);
    }
    if (has_text(node.check))
    {
      use(Field::kText);
    }
  };
  switch (node.type)
  {
  case NodeType::kSequence:
  case NodeType::kFirst:
  case NodeType::kAll:
  case NodeType::kRandom:
  case NodeType::kOnce:
  case NodeType::kForget:
  case NodeType::kInteract:
    break;
  case NodeType::kPatrol:
    use(Field::kText);
    if (!node.text.empty())
    {
      // That of the one that the object has is the object's
      use(Field::kRepeats);
    }
    break;
  case NodeType::kIf:
    use_condition();
    use(Field::kWaits);
    break;
  case NodeType::kOn:
    use(Field::kEvent, Field::kSeconds, Field::kWaits);
    if (node.event == Event::kBecomes)
    {
      use_condition();
    }
    else if (node.event == Event::kTemperatureAbove or node.event == Event::kTemperatureBelow)
    {
      use(Field::kValue);
    }
    else if (node.event == Event::kSignal or node.event == Event::kItemGained or node.event == Event::kItemLost)
    {
      use(Field::kText);
    }
    break;
  case NodeType::kRepeat:
    use(Field::kValue);
    break;
  case NodeType::kFor:
  case NodeType::kCooldown:
  case NodeType::kSteady:
    use(Field::kSeconds);
    break;
  case NodeType::kWait:
    use(Field::kSeconds, Field::kMore);
    break;
  case NodeType::kTarget:
  case NodeType::kFace:
  case NodeType::kTalk:
    use(Field::kWho);
    break;
  case NodeType::kFollow:
    use(Field::kWho, Field::kNear, Field::kFar);
    break;
  case NodeType::kFlee:
    use(Field::kWho, Field::kFar);
    break;
  case NodeType::kAttack:
    use(Field::kWho, Field::kNear, Field::kFar, Field::kValue);
    break;
  case NodeType::kGo:
    use(Field::kText, Field::kNear, Field::kFast);
    if (node.text.empty())
    {
      use(Field::kWho);
    }
    break;
  case NodeType::kGive:
    use(Field::kWho, Field::kText);
    break;
  case NodeType::kDrop:
    use(Field::kText);
    break;
  case NodeType::kRemember:
    use(Field::kText, Field::kChange, Field::kValue);
    if (node.of_dialogue)
    {
      use(Field::kWho);
    }
    break;
  case NodeType::kSignal:
    use(Field::kText, Field::kFar);
    break;
  case NodeType::kSwitch:
    use(Field::kText, Field::kState);
    break;
  case NodeType::kHurt:
  case NodeType::kHeal:
    use(Field::kWho, Field::kValue);
    break;
  }
  return out;
}

void set_defaults(Node& node)
{
  Node made;
  made.name = node.name;
  made.type = node.type;
  made.parent = node.parent;
  made.x = node.x;
  made.y = node.y;
  made.who = usual_who(node.type);
  switch (node.type)
  {
  case NodeType::kIf:
    made.who = usual_who(made.check);
    break;
  case NodeType::kOn:
  case NodeType::kWait:
    made.seconds = 1.0F;
    break;
  case NodeType::kFor:
    made.seconds = 5.0F;
    break;
  case NodeType::kCooldown:
    made.seconds = 10.0F;
    break;
  case NodeType::kSteady:
    made.seconds = 0.5F;
    break;
  case NodeType::kFollow:
    made.near = 32.0F;
    made.far = 64.0F;
    break;
  case NodeType::kFlee:
    made.far = 128.0F;
    break;
  case NodeType::kAttack:
    made.near = 64.0F;
    made.far = 72.0F;
    made.value = 1.0F;
    break;
  case NodeType::kGo:
    made.near = 24.0F;
    break;
  case NodeType::kHurt:
  case NodeType::kHeal:
    made.value = 10.0F;
    break;
  default:
    break;
  }
  node = made;
}

void check_changed(Node& node)
{
  node.comparison = Comparison::kGreaterOrEqual;
  node.value = 0.0F;
  node.text.clear();
  node.object.clear();
  node.who = usual_who(node.check);
}

void event_changed(Node& node)
{
  node.check = Check::kHealth;
  node.negated = false;
  check_changed(node);
  if (node.event != Event::kBecomes)
  {
    node.who = usual_who(node.type);
  }
}

FixedString<192> summary(const Node& node)
{
  const auto who = who_of(node);
  const char* const text = node.text.empty() ? "(nothing)" : node.text.c_str();
  switch (node.type)
  {
  case NodeType::kSequence:
  case NodeType::kFirst:
  case NodeType::kAll:
  case NodeType::kRandom:
  case NodeType::kOnce:
  case NodeType::kForget:
  case NodeType::kInteract:
    return {};
  case NodeType::kPatrol:
    return node.text.empty() ? FixedString<192>{"the path it has"}
                             : format<192>("along '%s'%s", text, node.repeats ? "" : ", once");
  case NodeType::kIf:
    return condition_summary(node);
  case NodeType::kOn:
    switch (node.event)
    {
    case Event::kBecomes:
      return condition_summary(node);
    case Event::kTemperatureAbove:
    case Event::kTemperatureBelow:
      return format<192>("%s %g C", event_label(node.event), static_cast<double>(node.value));
    case Event::kSignal:
      return format<192>("signal '%s'", text);
    case Event::kItemGained:
    case Event::kItemLost:
      return node.text.empty()
        ? FixedString<192>{event_label(node.event)}
        : format<192>("it %s %s", (node.event == Event::kItemGained) ? "gets" : "loses", node.text.c_str());
    default:
      return FixedString<192>{event_label(node.event)};
    }
  case NodeType::kRepeat:
    return (node.value > 0.0F) ? format<192>("%g times", static_cast<double>(node.value))
                               : FixedString<192>{"until it fails"};
  case NodeType::kFor:
  case NodeType::kCooldown:
  case NodeType::kSteady:
    return format<192>("%g s", static_cast<double>(node.seconds));
  case NodeType::kWait:
    return (node.more > 0.0F)
      ? format<192>("%g to %g s", static_cast<double>(node.seconds), static_cast<double>(node.seconds + node.more))
      : format<192>("%g s", static_cast<double>(node.seconds));
  case NodeType::kTarget:
  case NodeType::kFace:
  case NodeType::kFollow:
  case NodeType::kFlee:
  case NodeType::kTalk:
    return FixedString<192>{who.view()};
  case NodeType::kAttack:
    return format<192>("%s, slot %g", who.c_str(), static_cast<double>(node.value));
  case NodeType::kGo:
    return FixedString<192>{node.text.empty() ? who.view() : node.text.view()};
  case NodeType::kGive:
    return format<192>("%s to %s", text, who.c_str());
  case NodeType::kDrop:
    return FixedString<192>{node.text.empty() ? std::string_view{"everything"} : node.text.view()};
  case NodeType::kRemember: {
    const auto change = node.adds ? format<192>("%s %+g", text, static_cast<double>(node.value))
                                  : format<192>("%s = %g", text, static_cast<double>(node.value));
    const FixedString<192> kept{change};
    return node.of_dialogue ? FixedString<192>{format<192>("%s, with %s", kept.c_str(), who.c_str())} : kept;
  }
  case NodeType::kSignal:
    return format<192>("'%s'", text);
  case NodeType::kSwitch:
    return format<192>(
      "%s %s",
      (node.state == Switch::kOpen)     ? "open"
        : (node.state == Switch::kShut) ? "shut"
                                        : "open or shut",
      text);
  case NodeType::kHurt:
  case NodeType::kHeal:
    return format<192>("%s by %g", who.c_str(), static_cast<double>(node.value));
  }
  return {};
}

bool is_named(const Node& node)
{
  std::string_view left = node.name.view();
  const std::string_view type = enum_name(node.type);
  if (!left.starts_with(type))
  {
    return true;
  }
  left.remove_prefix(type.size());
  return !left.empty() and (left.front() != '_' or left.find_first_not_of("0123456789", 1) != std::string_view::npos);
}

std::size_t find_node(const Behavior& behavior, std::string_view name)
{
  const auto nodes = behavior.all_nodes();
  const auto itr = std::ranges::find(nodes, name, [](const Node& node) { return node.name.view(); });
  return (itr == nodes.end()) ? kNone : static_cast<std::size_t>(itr - nodes.begin());
}

std::size_t find_fact(const Behavior& behavior, std::string_view name)
{
  const auto facts = behavior.all_facts();
  const auto itr = std::ranges::find(facts, name, [](const Fact& fact) { return fact.name.view(); });
  return (itr == facts.end()) ? kNone : static_cast<std::size_t>(itr - facts.begin());
}

Children children_of(const Behavior& behavior, std::size_t node)
{
  Children out;
  for (std::size_t n = 0; n < behavior.node_count; ++n)
  {
    if (behavior.nodes[n].above() == node and node != kNone)
    {
      out.nodes[out.count++] = static_cast<std::uint16_t>(n);
    }
  }
  std::stable_sort(out.nodes.begin(), out.nodes.begin() + static_cast<std::ptrdiff_t>(out.count), [&](auto l, auto r) {
    return behavior.nodes[l].x < behavior.nodes[r].x;
  });
  return out;
}

bool is_under(const Behavior& behavior, std::size_t node, std::size_t above)
{
  while (node != kNone and node != above)
  {
    node = behavior.nodes[node].above();
  }
  return node != kNone;
}

std::size_t add_node(Behavior& behavior, NodeType type, float x, float y)
{
  if (behavior.node_count >= kMaxNodes)
  {
    return kNone;
  }
  const Name name = free_node_name(behavior, enum_name(type));
  Node& node = behavior.nodes[behavior.node_count];
  node = Node{};
  node.name = name;
  node.type = type;
  set_defaults(node);
  node.x = x;
  node.y = y;
  if (type == NodeType::kRemember)
  {
    if (behavior.fact_count == 0)
    {
      static_cast<void>(add_fact(behavior));
    }
    node.text.assign(behavior.facts[0].name.view());
    node.value = 1.0F;
  }
  return behavior.node_count++;
}

std::size_t duplicate_tree(Behavior& behavior, std::size_t node)
{
  LVL_ASSERT_LT(node, behavior.node_count);
  const std::size_t before = behavior.node_count;
  std::array<std::uint16_t, kMaxNodes> copies = {};
  std::size_t count = 0;
  for (std::size_t n = 0; n < before; ++n)
  {
    count += is_under(behavior, n, node) ? 1 : 0;
  }
  if (before + count > kMaxNodes)
  {
    return kNone;
  }
  for (std::size_t n = 0; n < before; ++n)
  {
    if (is_under(behavior, n, node))
    {
      const Name name = free_node_name(behavior, behavior.nodes[n].name.view());
      copies[n] = static_cast<std::uint16_t>(behavior.node_count);
      Node& copied = behavior.nodes[behavior.node_count++];
      copied = behavior.nodes[n];
      copied.name = name;
      copied.x += 30.0F;
      copied.y += 30.0F;
    }
  }
  for (std::size_t n = before; n < behavior.node_count; ++n)
  {
    Node& copied = behavior.nodes[n];
    copied.parent = (n == copies[node]) ? std::uint16_t{0xFFFF} : copies[copied.parent];
  }
  return copies[node];
}

void remove_node(Behavior& behavior, std::size_t node)
{
  LVL_ASSERT_LT(node, behavior.node_count);
  if (behavior.node_count < 2)
  {
    return;
  }
  const auto nodes = behavior.nodes.begin();
  const auto at = [&nodes](std::size_t i) { return nodes + static_cast<std::ptrdiff_t>(i); };
  std::copy(at(node + 1), at(behavior.node_count), at(node));
  --behavior.node_count;
  forget_node(behavior, node);
  if (behavior.root == node)
  {
    // Whatever is at the top of something else then. There is one, as none is under itself
    std::size_t top = 0;
    while (behavior.nodes[top].above() != kNone)
    {
      ++top;
    }
    behavior.root = top;
  }
  else if (behavior.root > node)
  {
    --behavior.root;
  }
}

void remove_tree(Behavior& behavior, std::size_t node)
{
  LVL_ASSERT_LT(node, behavior.node_count);
  std::array<bool, kMaxNodes> gone = {};
  for (std::size_t n = 0; n < behavior.node_count; ++n)
  {
    gone[n] = is_under(behavior, n, node);
  }
  // From the last, for those before it to be where they were
  for (std::size_t n = behavior.node_count; n-- > 0;)
  {
    if (gone[n])
    {
      remove_node(behavior, n);
    }
  }
}

Status put_under(Behavior& behavior, std::size_t node, std::size_t above)
{
  LVL_ASSERT_LT(node, behavior.node_count);
  if (above == kNone or behavior.nodes[node].above() == above)
  {
    behavior.nodes[node].parent = static_cast<std::uint16_t>((above == kNone) ? 0xFFFFU : above);
    return Status::okay();
  }
  LVL_ASSERT_LT(above, behavior.node_count);
  const char* const name = behavior.nodes[node].name.c_str();
  const char* const to = behavior.nodes[above].name.c_str();
  const Kind kind = kind_of(behavior.nodes[above].type);
  if (kind == Kind::kAction)
  {
    return Status::error("'%s' is something to do, and has nothing under it", to);
  }
  if (is_under(behavior, above, node))
  {
    return Status::error("'%s' is under '%s' already", to, name);
  }
  if (node == behavior.root)
  {
    return Status::error("'%s' is where it starts, and is under nothing", name);
  }
  if (depth_of(behavior, above) + depth_below(behavior, node) > kMaxDepth)
  {
    return Status::error("that would be more than %zu steps one under another", kMaxDepth);
  }
  const Children there = children_of(behavior, above);
  if (kind == Kind::kComposite and there.count >= kMaxChildren)
  {
    return Status::error("'%s' has room for %zu steps under it", to, kMaxChildren);
  }
  if (kind == Kind::kDecorator)
  {
    for (const std::uint16_t each : there)
    {
      behavior.nodes[each].parent = 0xFFFF;
    }
  }
  behavior.nodes[node].parent = static_cast<std::uint16_t>(above);
  return Status::okay();
}

void set_root(Behavior& behavior, std::size_t node)
{
  LVL_ASSERT_LT(node, behavior.node_count);
  behavior.nodes[node].parent = 0xFFFF;
  behavior.root = node;
}

Status rename_node(Behavior& behavior, std::size_t node, std::string_view name)
{
  LVL_RETURN_IF_ERROR(check_name(name, find_node(behavior, name), node, "step"));
  behavior.nodes[node].name.assign(name);
  return Status::okay();
}

std::size_t add_fact(Behavior& behavior)
{
  if (behavior.fact_count >= kMaxFacts)
  {
    return kNone;
  }
  const Name name =
    free_name("fact", [&behavior](std::string_view taken) { return find_fact(behavior, taken) != kNone; });
  behavior.facts[behavior.fact_count] = Fact{.name = name, .initial = 0};
  return behavior.fact_count++;
}

Status remove_fact(Behavior& behavior, std::size_t fact)
{
  LVL_ASSERT_LT(fact, behavior.fact_count);
  const std::string_view name = behavior.facts[fact].name.view();
  for (const Node& node : behavior.all_nodes())
  {
    if (has_fact(node) and node.text == name)
    {
      return Status::error("'%s' has to do with '%s'", node.name.c_str(), behavior.facts[fact].name.c_str());
    }
  }
  const auto begin = behavior.facts.begin();
  std::copy(begin + fact + 1, begin + behavior.fact_count, begin + fact);
  --behavior.fact_count;
  return Status::okay();
}

Status rename_fact(Behavior& behavior, std::size_t fact, std::string_view name)
{
  LVL_RETURN_IF_ERROR(check_name(name, find_fact(behavior, name), fact, "fact"));
  const Name before = behavior.facts[fact].name;
  for (Node& node : behavior.all_nodes())
  {
    if (has_fact(node) and node.text == before.view())
    {
      node.text.assign(name);
    }
  }
  behavior.facts[fact].name.assign(name);
  return Status::okay();
}

float node_height(const Node& node)
{
  const float lines = (is_named(node) ? 1.0F : 0.0F) + (summary(node).empty() ? 0.0F : 2.0F);
  return kTitleHeight + ((lines == 0.0F) ? 6.0F : 8.0F + lines * kLineHeight);
}

void arrange(Behavior& behavior)
{
  std::array<float, kMaxNodes> x = {};
  std::array<float, kMaxNodes> y = {};
  float next = 0.0F;
  // Each is over the middle of those under it, and those with none are next to each other
  const auto place = [&](const auto& self, std::size_t node, float top) -> void {
    y[node] = top;
    const Children under = children_of(behavior, node);
    const float below = top + node_height(behavior.nodes[node]) + kRowGap;
    for (const std::uint16_t each : under)
    {
      self(self, each, below);
    }
    if (under.count == 0)
    {
      x[node] = next;
      next += kNodeWidth + kColumnGap;
    }
    else
    {
      x[node] = 0.5F * (x[under.nodes[0]] + x[under.nodes[under.count - 1]]);
    }
  };
  place(place, behavior.root, 0.0F);
  for (std::size_t n = 0; n < behavior.node_count; ++n)
  {
    if (n != behavior.root and behavior.nodes[n].above() == kNone)
    {
      next += 2.0F * kColumnGap;
      place(place, n, 0.0F);
    }
  }
  for (std::size_t n = 0; n < behavior.node_count; ++n)
  {
    behavior.nodes[n].x = std::round(x[n]);
    behavior.nodes[n].y = std::round(y[n]);
  }
}

std::size_t check(const Behavior& behavior, std::span<Problem> problems)
{
  std::size_t count = 0;
  const auto add = [&](std::size_t node, const char* text) {
    if (count < problems.size())
    {
      problems[count++] =
        Problem{.node = node, .text = format<192>("'%s' %s", behavior.nodes[node].name.c_str(), text)};
    }
  };
  for (std::size_t n = 0; n < behavior.node_count; ++n)
  {
    const Node& node = behavior.nodes[n];
    const Fields fields = fields_of(node);
    const Children under = children_of(behavior, n);
    if (node.above() == kNone and n != behavior.root)
    {
      add(n, "is under nothing, so it is never come to");
    }
    const bool alone = node.type == NodeType::kIf or node.type == NodeType::kOn;
    if (kind_of(node.type) != Kind::kAction and !alone and under.count == 0)
    {
      add(n, "has nothing under it");
    }
    if (node.type == NodeType::kFirst)
    {
      for (std::size_t i = 0; i + 1 < under.count; ++i)
      {
        const Node& each = behavior.nodes[under.nodes[i]];
        if ((each.type == NodeType::kIf or each.type == NodeType::kOn) and each.waits)
        {
          add(under.nodes[i], "waits rather than fails, so what is to the right of it is never come to");
        }
      }
    }
    // Everything may be meant by nothing, where that is so for the game as well
    const bool optional = node.type == NodeType::kGo or node.type == NodeType::kDrop or
      node.type == NodeType::kPatrol or
      (node.type == NodeType::kOn and (node.event == Event::kItemGained or node.event == Event::kItemLost));
    if (fields.has(Field::kText) and node.text.empty() and !optional)
    {
      add(n, format<64>("does not say which %s it is about", text_label(node)));
    }
    else if (has_fact(node) and find_fact(behavior, node.text.view()) == kNone)
    {
      add(n, "is about a fact that there is none of, and the game does not start with it");
    }
    if (fields.has(Field::kWho) and node.who == Who::kObject and node.object.empty())
    {
      add(n, "does not say whom it is about");
    }
    if (node.type == NodeType::kAttack and node.near > node.far)
    {
      add(n, "is to be further off than it may be, and the game does not start with it");
    }
  }
  return count;
}

}  // namespace lvl::behavior
