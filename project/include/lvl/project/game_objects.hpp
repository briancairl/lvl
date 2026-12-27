/**
 * @copyright 2026-present Brian Cairl
 *
 * @file game_objects.hpp
 *
 * What a project knows how to do with its game objects (level/game_object.hpp): find and name them,
 * hand them to each other, and say what is wrong with one.
 *
 * Objects refer to each other, to levels and to animation sets by name, as everything a project
 * holds does. Renaming one therefore rewrites whatever names it, and one that names nothing is kept
 * and reported (<code>check_game_object</code>) rather than cleared.
 *
 * <b>Carrying is a tree.</b> An object's <code>equipment</code> names what it carries, an object is
 * carried by at most one other, and only objects carry or are carried. Where something carried is
 * -- which level, which spot -- is its carrier's business all the way up, so
 * <code>root_of</code> is what to ask before drawing or listing one.
 */
#pragma once

// C++ Standard Library
#include <cstddef>
#include <string_view>

// LVL
#include "lvl/core/fixed_string.hpp"
#include "lvl/core/status.hpp"
#include "lvl/level/game_object.hpp"
#include "lvl/project/project.hpp"

namespace lvl::project
{

/// Index of the game object of <code>kind</code> named <code>name</code>, or <code>level::kNoGameObject</code>
///
/// Names are unique among a kind and not across them: gft keeps the three in tables of their own.
[[nodiscard]] std::size_t find_game_object(const Project& project, level::GameObjectKind kind, std::string_view name);

/**
 * @brief <code>base</code>, or <code>base_1</code>, <code>base_2</code>... -- the first one no object of that kind has
 *
 * A number already on the end of <code>base</code> is counted on from rather than added to, so
 * another "arrow_bundle_0" is "arrow_bundle_1".
 */
[[nodiscard]] Name unique_game_object_name(const Project& project, level::GameObjectKind kind, std::string_view base);

/// Adds <code>object</code>; its index, or <code>level::kNoGameObject</code> if it has no name, the
/// name is taken, or the project is full
std::size_t add_game_object(Project& project, const level::GameObject& object);

/**
 * @brief Removes game object <code>index</code>
 *
 * Whoever carried it no longer does. What it carried is left where it stood, in the level it was
 * in, rather than removed with it.
 */
void remove_game_object(Project& project, std::size_t index);

/**
 * @brief A copy of game object <code>index</code> and of everything it carries, under names of their own
 *
 * The things carried are copied because a thing is carried by one object at a time: a copy naming
 * the originals would be two objects holding one sword. The copy itself is carried by nobody. Returns
 * its index, or <code>level::kNoGameObject</code> if the project has no room for all of them.
 */
std::size_t duplicate_game_object(Project& project, std::size_t index);

/**
 * @brief Renames game object <code>index</code>, and the equipment slot naming it
 *
 * Refused for an empty name, one too long, and one another object of its kind has.
 */
Status rename_game_object(Project& project, std::size_t index, std::string_view name);

/// Reassigns every game object of level <code>from</code> to level <code>to</code>; returns how many
std::size_t rename_object_level(Project& project, std::string_view from, std::string_view to);

/// The object carrying game object <code>index</code>, or <code>level::kNoGameObject</code>
[[nodiscard]] std::size_t carrier_of(const Project& project, std::size_t index);

/// The object at the top of the tree <code>index</code> is carried in: itself, if nothing carries it
[[nodiscard]] std::size_t root_of(const Project& project, std::size_t index);

/**
 * @brief How many equipment slots object <code>index</code> has to fill
 *
 * What its type has, plus what its attributes and those of everything it carries unlock, up to what
 * its type allows -- gft's getObjectEquipmentUnlockedCapacity.
 */
[[nodiscard]] std::size_t equipment_slots(const Project& project, std::size_t index);

/// Whether object <code>carrier</code> can be handed object <code>child</code>, and if not, why
[[nodiscard]] Status can_equip(const Project& project, std::size_t carrier, std::size_t child);

/**
 * @brief Hands object <code>child</code> to object <code>carrier</code>, at slot <code>slot</code> (past the end
 * appends)
 *
 * Taken from whoever had it. Handing it to the carrier it already has moves it to that slot.
 */
Status equip(Project& project, std::size_t carrier, std::size_t child, std::size_t slot = level::kMaxEquipment);

/// Takes object <code>child</code> from its carrier and leaves it where the carrier stands
void unequip(Project& project, std::size_t child);

/// What an object looks like standing still: a sequence, and how its animation set plays it
struct RestSprite
{
  SequenceRef sequence;
  level::AnimationEntry entry;

  [[nodiscard]] bool found() const { return sequence.found(); }
};

/**
 * @brief The sprite game object <code>index</code> is first drawn with
 *
 * An object starts idle and facing down and a static starts in its <code>action</code>, so that is
 * the binding shown. Where the set has no such binding, or it names no sequence of the project, the
 * nearest that does is used -- idle any way round, then the set's preview, then anything -- since a
 * placement drawn slightly wrong is more use than one not drawn.
 */
[[nodiscard]] RestSprite rest_sprite(const Project& project, const level::GameObject& object);

/**
 * @brief Points every object whose animations are a file of the game's at the set made from it
 *
 * gft's config names an animation file by path ("assets/animation/red.json"). Once the project holds
 * the set of that name the object names that instead, which is what lets lvl draw it and what makes
 * an edit to the set reach the object. Returns how many changed.
 */
std::size_t adopt_animations(Project& project);

/// The first thing wrong with game object <code>index</code> -- a level, animation set, type or
/// carried object that is not there, or more carried than it has slots for -- or an empty string
///
/// <code>unsaved_level</code> is a level that is there without being a member yet, if there is one.
[[nodiscard]] FixedString<192>
check_game_object(const Project& project, std::size_t index, std::string_view unsaved_level = {});

/// Which of a file's objects <code>level::load_game_objects</code> brought in
struct GameObjectImport
{
  std::size_t added = 0;
  /// Already in the project under that name, and replaced
  std::size_t replaced = 0;
};

}  // namespace lvl::project
