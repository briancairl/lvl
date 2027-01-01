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
 * <b>Carrying is a tree.</b> An object's <code>equipment</code> names what it carries and a static's what
 * is in it, only objects are carried, and each by at most one other thing. Where something carried is
 * -- which level, which spot -- is its carrier's business all the way up, so
 * <code>root_of</code> is what to ask before drawing or listing one.
 */
#pragma once

// C++ Standard Library
#include <cstddef>
#include <cstdint>
#include <string_view>

// LVL
#include "lvl/core/fixed_string.hpp"
#include "lvl/core/memory.hpp"
#include "lvl/core/status.hpp"
#include "lvl/level/game_object.hpp"
#include "lvl/project/project.hpp"

namespace lvl::project
{

/**
 * @brief <code>text</code> as the project keeps it, which is one copy however often it is asked for
 *
 * Never taken out again, short of the project being reset: the strings of an object that has gone are
 * nearly always another's as well.
 */
[[nodiscard]] Text intern_text(Project& project, std::string_view text);

/// Whether there is memory left to keep another <code>size</code> characters, for text a file brings
[[nodiscard]] bool can_intern_text(const Project& project, std::size_t size);

/// Rebuilds <code>Project::game_object_index</code>, for whoever changed a name or a slot directly
void index_game_objects(Project& project);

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
///
/// <code>hint</code>, when given, is where the counting starts and is left at the number after the one
/// used, so that naming thousands from one base does not count past all the earlier ones each time.
[[nodiscard]] Name unique_game_object_name(
  const Project& project,
  level::GameObjectKind kind,
  std::string_view base,
  std::size_t* hint = nullptr);

/// Adds <code>object</code>; its index, or <code>level::kNoGameObject</code> if it has no name, the
/// name is taken, or the project is full
///
/// With <code>index_carrying</code> off, who carries what is not worked out: for a run of them, after which
/// the caller does it once with <code>index_game_objects</code>.
std::size_t add_game_object(Project& project, const level::GameObject& object, bool index_carrying = true);

/**
 * @brief Removes game object <code>index</code>
 *
 * Whoever carried it no longer does. What it carried is left where it stood, in the level it was
 * in, rather than removed with it.
 */
void remove_game_object(Project& project, std::size_t index);

/// The same for every object whose entry in <code>doomed</code> is not 0, at once; returns how many went
///
/// <code>doomed</code> is parallel to the project's objects.
std::size_t remove_game_objects(Project& project, const memory::Vector<std::uint8_t>& doomed);

/**
 * @brief A copy of game object <code>index</code> and of everything it carries, under names of their own
 *
 * The things carried are copied because a thing is carried by one object at a time: a copy naming
 * the originals would be two objects holding one sword. The copy itself is carried by nobody, and
 * starts where it is put: a marker it was to be moved to is the original's. Returns
 * its index, or <code>level::kNoGameObject</code> if the project has no room for all of them.
 */
std::size_t duplicate_game_object(Project& project, std::size_t index);

/**
 * @brief Renames game object <code>index</code>, and the equipment slot and scatter profiles naming it
 *
 * Refused for an empty name, one too long, and one another object of its kind has.
 */
Status rename_game_object(Project& project, std::size_t index, std::string_view name);

/// Reassigns every game object of level <code>from</code> to level <code>to</code>; returns how many
std::size_t rename_object_level(Project& project, std::string_view from, std::string_view to);

/// Has every game object of level <code>level</code> that goes along path <code>from</code> go along <code>to</code>;
/// returns how many
std::size_t rename_object_path(Project& project, std::string_view level, std::string_view from, std::string_view to);

/// How many game objects of level <code>level</code> go along its path <code>path</code>
[[nodiscard]] std::size_t count_on_path(const Project& project, std::string_view level, std::string_view path);

/// The object or static that has game object <code>index</code>, or <code>level::kNoGameObject</code>
[[nodiscard]] std::size_t carrier_of(const Project& project, std::size_t index);

/// The object at the top of the tree <code>index</code> is carried in: itself, if nothing carries it
[[nodiscard]] std::size_t root_of(const Project& project, std::size_t index);

/**
 * @brief How many slots game object <code>index</code> has to fill
 *
 * A static has the same few whatever it is (<code>level::kStaticItemSlots</code>). For an object it is
 * what its type has, plus what its attributes and those of everything it carries unlock, up to what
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

/// Empties slot <code>slot</code> of object <code>carrier</code>, leaving what was in it where it is
void clear_equipment_slot(Project& project, std::size_t carrier, std::size_t slot);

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
 *
 * What it plays during <code>season</code> comes first wherever that says, and what it plays during
 * another only where there is nothing else at all. With no season it is what it shows all year.
 */
[[nodiscard]] RestSprite
rest_sprite(const Project& project, const level::GameObject& object, std::string_view season = {});

/**
 * @brief Points every object whose animations are a file of the game's at the set made from it
 *
 * gft's config names an animation file by path ("assets/animation/red.json"). Once the project holds
 * the set of that name the object names that instead, which is what lets lvl draw it and what makes
 * an edit to the set reach the object. Returns how many changed.
 */
std::size_t adopt_animations(Project& project);

/// The first thing wrong with game object <code>index</code> -- a level, animation set, type or
/// carried object that is not there, more carried than it has slots for, or floating text the game has
/// no letters for -- or an empty string
///
/// <code>unsaved_level</code> is a level that is there without being a member yet, if there is one.
[[nodiscard]] FixedString<192>
check_game_object(const Project& project, std::size_t index, std::string_view unsaved_level = {});

/// Makes room for <code>count</code> more objects at once, which costs less memory than growing into it;
/// false if the project may not hold that many or there is no memory for them
bool reserve_game_objects(Project& project, std::size_t count);

/// Which of a file's objects <code>level::load_game_objects</code> brought in
struct GameObjectImport
{
  std::size_t added = 0;
  /// Already in the project under that name, and replaced
  std::size_t replaced = 0;
};

}  // namespace lvl::project
