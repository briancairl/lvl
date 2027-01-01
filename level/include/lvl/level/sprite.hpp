/**
 * @copyright 2026-present Brian Cairl
 *
 * @file sprite.hpp
 *
 * Animated sprites, in gft's own shape rather than a shape of lvl's own.
 *
 * lvl authors the two files gft already reads, so that what the editor writes is what the game
 * loads with no translation step in between:
 *
 * - A <b>sprite sheet</b> is an atlas image plus named <b>sequences</b> of frames cut from it. A
 *   sequence's name is global to the game (gft keys its sprite cache on it), which is why
 *   <code>project::find_sequence</code> searches every sheet and why two sheets defining one name
 *   is reported: in gft it is an assert.
 * - An <b>animation set</b> binds a sequence to each action an object performs ("Move" facing
 *   "Down"), or to each activity state of a static object. That is the half nothing could edit
 *   before: 15 actions x 8 directions is 120 cells of hand-typed sequence names, where a typo is a
 *   sprite that silently never plays.
 *
 * The model carries every field the files do, because a field lvl does not carry is a field a save
 * would delete. Neither file has a "format" or "version" key -- they are gft's files, not lvl's --
 * so they are told apart by what they contain, and lvl adds nothing to them but a sheet's version.
 */
#pragma once

// C++ Standard Library
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

// LVL
#include "lvl/core/fixed_string.hpp"
#include "lvl/core/memory.hpp"

namespace lvl::level
{

/// Most sequences one sheet may hold
inline constexpr std::size_t kMaxSpriteSequences = 256;
/// Most frame groups one sheet may hold, across all of its sequences
inline constexpr std::size_t kMaxFrameGroups = 2048;
/// Most per-frame speeds one sheet may hold, across all of its groups
inline constexpr std::size_t kMaxFrameSpeeds = 4096;
/// Most offsets one sheet may hold, across all of its repeated frames
inline constexpr std::size_t kMaxFrameOffsets = 4096;
/// Most bindings one animation set may hold (120 is the whole action x direction grid)
inline constexpr std::size_t kMaxAnimationBindings = 1024;

/// A pixel rectangle of an atlas: a frame's <code>rect</code>, or its <code>aabb</code>
struct PixelRect
{
  int x = 0;
  int y = 0;
  int w = 0;
  int h = 0;

  [[nodiscard]] bool empty() const { return w <= 0 or h <= 0; }
};

[[nodiscard]] inline bool operator==(const PixelRect& a, const PixelRect& b)
{
  return a.x == b.x and a.y == b.y and a.w == b.w and a.h == b.h;
}

[[nodiscard]] inline bool operator!=(const PixelRect& a, const PixelRect& b) { return !(a == b); }

/**
 * @brief How far a frame's drawn object reaches around the point it sits at, for depth sorting
 *
 * gft sorts a drawable by <code>position.y + y_offset_max</code>, so this is where the thing meets
 * the ground relative to the frame's centre -- the sprite counterpart of
 * <code>TileInfo::y_sort_offset</code>.
 */
struct FrameSorting
{
  float x_offset_min = 0.0F;
  float x_offset_max = 0.0F;
  float y_offset_min = 0.0F;
  float y_offset_max = 0.0F;
};

/// How a frame group lays its frames out across the atlas
enum class FrameLayout : std::uint8_t
{
  /// One frame, exactly <code>rect</code>
  kSingle,
  /// <code>rows</code> x <code>cols</code> frames, each <code>rect</code>-sized, stepping right then down
  kGrid,
  /// The one frame <code>rect</code> again and again, drawn a way off each time: a frame for each offset
  kRepeat,
};

/**
 * @brief How far from where its object stands a frame is drawn, in the frame's own pixels
 *
 * +x is right and +y is down, whichever way the frame is flipped. Only the picture moves: the
 * collision box and the baseline stay where the object is, so something bobbing in the air is still
 * touched, and still stood behind, where its shadow would be. A frame's <code>speed</code> is the
 * other thing, which moves the object itself.
 */
struct FrameOffset
{
  float x = 0.0F;
  float y = 0.0F;
};

[[nodiscard]] inline bool operator==(const FrameOffset& a, const FrameOffset& b) { return a.x == b.x and a.y == b.y; }

/**
 * @brief A run of frames cut from the atlas on one lattice
 *
 * A sequence is a list of these rather than a list of frames because that is how the art is cut: a
 * walk cycle is one row of six, and gft reads exactly that. <code>start</code> skips that many
 * frames of the lattice and <code>stop</code> caps the run (both 0 means "all of them"), which is
 * how a sheet takes part of a row.
 *
 * The frames of one group share their <code>aabb</code>, flags and sorting, since they are one
 * motion drawn several times. Only <code>speeds</code> is per frame -- a swing moves the character
 * on some of its frames and not others -- and, for a repeated frame, <code>offsets</code>, which are
 * all there is to tell its frames apart.
 * <code>edit_frames</code> cuts a grid up where some of its frames are to differ (frame_edit.hpp).
 */
struct FrameGroup
{
  FrameLayout layout = FrameLayout::kSingle;
  /// Frame 0's rectangle; every other frame of a grid is this stepped by its own size
  PixelRect rect;
  /// Collision box, in pixels from the frame's own top-left corner
  PixelRect aabb;
  bool flip_x = false;
  bool flip_y = false;
  /// Written only when <code>has_sorting</code>, so a file that said nothing keeps saying nothing
  FrameSorting sorting;
  bool has_sorting = false;
  /// One linear speed for every frame of the group
  float speed = 0.0F;
  bool has_speed = false;
  /// kGrid only
  std::uint16_t rows = 1;
  std::uint16_t cols = 1;
  std::uint16_t start = 0;
  std::uint16_t stop = 0;
  /// Per-frame speeds, spanning <code>SpriteSheet::speeds</code> (kGrid only; empty for none)
  std::uint32_t speeds_first = 0;
  std::uint32_t speeds_count = 0;
  /// One offset per frame, spanning <code>SpriteSheet::offsets</code> (kRepeat only, which has at least one)
  std::uint32_t offsets_first = 0;
  std::uint32_t offsets_count = 0;
  /**
   * @brief Where on the atlas the ground that was cut out of these frames is (sprite_ground.hpp)
   *
   * The corner of frame 0's, which is as big as the frame; those of the others step from it as the frames do
   * from <code>rect</code>. A game draws it beneath its objects and the frame among them, so it is to a sprite
   * what <code>TileInfo::beneath_tile</code> is to a tile. Only if <code>has_beneath</code>.
   */
  int beneath_x = 0;
  int beneath_y = 0;
  bool has_beneath = false;
};

/// A named run of frames; its groups are <code>count</code> entries of the sheet's <code>groups</code>
struct SpriteSequence
{
  /// Unique across the WHOLE project: this is what an animation binding names
  Name name;
  std::uint32_t first = 0;
  std::uint32_t count = 0;
};

/**
 * @brief An atlas image and the sequences cut from it (one gft sprite-sheet file)
 *
 * <code>groups</code>, <code>speeds</code> and <code>offsets</code> are flat tables the sequences and groups
 * span into, always packed and in the order they are listed -- the same shape a tileset's tile groups use, so
 * adding a sequence reuses the block rather than leaving the last one behind in a bump arena.
 *
 * The sheet's <code>name</code> is its file name's stem and is not stored in the file, since gft's
 * format has no name field: renaming a sheet is saving it under another name.
 */
/**
 * @brief The shape lvl writes a sprite sheet in
 *
 * The one deliberate addition to gft's format, and it is a `version` key and nothing else. The rule
 * these files otherwise keep is that one lvl writes is indistinguishable from one a person wrote;
 * this is the exception, taken so that a change to the shape can be migrated on read rather than
 * guessed at from the content. gft reads only `atlas` and the items of `sequences`, so the key is
 * invisible to the game.
 *
 * A file with no `version` is `kUnversionedSpriteSheet`: gft's own sheets, every sheet a person
 * wrote, and every one lvl wrote before the key existed. Those are version 0 by absence rather than
 * by being a different shape -- 0 and 1 hold the identical data -- so nothing has to move to read
 * one, which is exactly why the key has to exist now, before a shape really does change.
 */
inline constexpr std::uint32_t kSpriteSheetVersion = 1;

/// What a sheet file with no `version` key is read as
inline constexpr std::uint32_t kUnversionedSpriteSheet = 0;

struct SpriteSheet
{
  explicit SpriteSheet(memory::Arena& arena) :
      sequences{memory::ArenaAllocator<SpriteSequence>{arena}},
      groups{memory::ArenaAllocator<FrameGroup>{arena}},
      speeds{memory::ArenaAllocator<float>{arena}},
      offsets{memory::ArenaAllocator<FrameOffset>{arena}}
  {}

  Name name;
  /// The shape the file this was read from was written in (see kSpriteSheetVersion)
  std::uint32_t version = kSpriteSheetVersion;
  /// Atlas image, relative to the project root (see project::resolve)
  Path atlas;
  /// An image as big as the atlas that says how much of the snow stays at each pixel of what stands still and
  /// is drawn from it, relative to the root as well; empty for none, on which no snow lies (accumulation.hpp)
  Path accumulation_mask;
  /// Atlas size in pixels, known once it has been loaded
  int image_width = 0;
  int image_height = 0;
  memory::Vector<SpriteSequence> sequences;
  memory::Vector<FrameGroup> groups;
  memory::Vector<float> speeds;
  memory::Vector<FrameOffset> offsets;
};

/// A project's sprite sheets, in the order its manifest lists them
using SpriteSheets = memory::Vector<SpriteSheet>;

/**
 * @brief Bring a sheet read from an older file up to <code>kSpriteSheetVersion</code>
 *
 * The one place a shape change is answered, so a loader never decides for itself what an older
 * file meant. Today it has nothing to move: version 0 and version 1 hold the identical data, 0
 * being only the absence of the key, so this stamps the current version and reports that nothing
 * changed. A future version appends its step here.
 *
 * A sheet whose version is *newer* than this build is left exactly as it was read and reported by
 * the loader, since lvl cannot know what a later shape means and guessing would lose it.
 *
 * @return whether anything in the sheet actually moved
 */
bool migrate_sprite_sheet(SpriteSheet& sheet);

/// The rectangle dragged from one pixel of an atlas to another, both of them in it, as far as it is on the atlas
[[nodiscard]] PixelRect dragged_rect(int from_x, int from_y, int to_x, int to_y, int atlas_width, int atlas_height);

/**
 * @brief The first frame of the lattice of <code>rows</code> x <code>cols</code> that <code>area</code> is cut into
 *
 * The rest step right and down from it by its own size, as a grid's do. The frames are of whole pixels, the
 * nearest size to what the area divides into (the even one, as frames mostly are, of two as near), so one drawn a pixel
 * or two off still gives the frames that were meant. They never reach past the atlas; empty where not even frames of
 * one pixel would fit on it.
 */
[[nodiscard]] PixelRect lattice_frame(const PixelRect& area, int rows, int cols, int atlas_width, int atlas_height);

/// The part of the atlas that <code>group</code> is cut from: from <code>rect</code>'s corner to the furthest edges of
/// the frames it yields, or empty if it yields none
[[nodiscard]] PixelRect frame_lattice(const FrameGroup& group);

/**
 * @brief Cuts the frames of <code>group</code> from <code>rect</code> on instead
 *
 * The ground that was cut out of them goes along for as long as they are still cut from some of where they
 * were, and is let go of once they are not, as it is then the ground of something else.
 */
void set_group_rect(FrameGroup& group, const PixelRect& rect);

/// How many frames <code>group</code> yields (gft's getFrameCount)
[[nodiscard]] std::size_t frame_count(const FrameGroup& group);

/// One frame of a sequence: where it is on the atlas and how it is drawn
struct SpriteFrame
{
  PixelRect rect;
  PixelRect aabb;
  bool flip_x = false;
  bool flip_y = false;
  float speed = 0.0F;
  /// Where it is drawn from where its object stands; zero for all but a repeated frame
  FrameOffset offset;
  /// Where its ground is, which is drawn beneath everything that stands; empty where none was cut out of it
  PixelRect beneath;
  /// The group it came from, for the editor's "which group is this frame?"
  std::uint32_t group = 0;
};

/// How many frames <code>sequence</code> yields in all
[[nodiscard]] std::size_t frame_count(const SpriteSheet& sheet, const SpriteSequence& sequence);

/**
 * @brief Frame <code>index</code> of <code>sequence</code>, walking its groups' lattices
 *
 * Every consumer goes through this -- the atlas overlay, the playback preview, the animation
 * window's thumbnail -- so what the editor draws cannot drift from what gft loads. Returns false
 * for an index past the end.
 */
bool sequence_frame(const SpriteSheet& sheet, const SpriteSequence& sequence, std::size_t index, SpriteFrame& out);

/// Index of the sequence named <code>name</code>, or <code>kNoSequence</code>
inline constexpr std::size_t kNoSequence = static_cast<std::size_t>(-1);
[[nodiscard]] std::size_t find_sequence(const SpriteSheet& sheet, std::string_view name);

/**
 * @brief Adds a sequence named <code>name</code> holding <code>groups</code>; returns its index
 *
 * Replaces the sequence of that name, so one whose cut changed does not strand its old groups.
 * <code>kNoSequence</code> when the name is empty, the sheet is full, or the groups will not fit.
 *
 * A group's <code>speeds_first</code> indexes <code>speeds</code>, the caller's own flat table; the
 * values are copied into the sheet's and the spans re-pointed, so a caller never has to know where
 * in the sheet its frames will land. <code>offsets</code> is the same for <code>offsets_first</code>.
 */
std::size_t set_sequence(
  SpriteSheet& sheet,
  std::string_view name,
  const FrameGroup* groups,
  std::size_t count,
  const float* speeds = nullptr,
  std::size_t speed_count = 0,
  const FrameOffset* offsets = nullptr,
  std::size_t offset_count = 0);

/**
 * @brief Gives group <code>group</code> of the sheet these offsets in place of the ones it has
 *
 * Makes it a repeated frame with as many frames as there are offsets, keeping its rectangle and
 * everything else its frames share but the speeds of a grid it was; none at all makes it the single
 * frame it repeated. The later groups' spans move along. <code>offsets</code> may not point into the sheet's own table.
 *
 * @return false, with the sheet untouched, if there is no such group or no room for them
 */
bool set_frame_offsets(SpriteSheet& sheet, std::size_t group, const FrameOffset* offsets, std::size_t count);

/// How far the frames of a sequence are ever drawn from where its object stands: the least box holding
/// that place (0, 0) and every offset, which is what a view of it playing has to make room for
void offset_bounds(const SpriteSheet& sheet, const SpriteSequence& sequence, FrameOffset& low, FrameOffset& high);

/// The path a repeated frame is moved along, there and back, so that it can be played over and over
enum class MotionPath : std::uint8_t
{
  /// To one side and then as far to the other: a thing swaying, or floating up and down
  kSway,
  /// Out to one side and back, quickest where it starts: a thing hopping
  kHop,
  /// Around an ellipse
  kCircle,
};

/// A motion to work the offsets of a repeated frame out from, rather than have them typed one by one
struct FrameMotion
{
  MotionPath path = MotionPath::kSway;
  /// How many frames it takes to come back to where it started
  int frames = 8;
  /// How far it goes each way (up is negative)
  float x = 0.0F;
  float y = -2.0F;
  /// Keep to whole pixels, which is what keeps pixel art from being drawn between them
  bool whole = true;
};

/// Where <code>motion</code> has the frame drawn the <code>index</code>th time it is shown
[[nodiscard]] FrameOffset motion_offset(const FrameMotion& motion, std::size_t index);

/// Removes sequence <code>index</code>, compacting the tables the later sequences span
void remove_sequence(SpriteSheet& sheet, std::size_t index);

/**
 * @brief Drops every sequence unless they span the group, speed and offset tables exactly
 *
 * The backstop a file goes through: the tables are always written packed and in the order the
 * sequences are listed, so a file whose sequences do not span them cannot say which groups are
 * whose -- and one sequence playing another's frames is worse than a sheet with no sequences.
 * Returns how many were dropped.
 */
std::size_t validate_sequences(SpriteSheet& sheet);

// -------------------------------------------------------------------------------------------------
// Action vocabulary
// -------------------------------------------------------------------------------------------------

/**
 * @brief What an object may be doing, mirroring gft's action::type
 *
 * gft/game/include/gft/game/action.hpp is the authority; these are its names verbatim, since they
 * are the keys of an animation file. lvl cannot depend on the gft repo, so a gft that gains an
 * action needs a line here to get a row in the grid -- and until it does, a file naming that action
 * is still kept verbatim (see AnimationBinding), so nothing is lost in the meantime.
 */
inline constexpr std::array<std::string_view, 15> kActionNames = {
  "Idle",
  "IdleAlt",
  "Move",
  "Fast",
  "Slow",
  "Dying",
  "Stopping",
  "Interact",
  "TakeDamage",
  "LoadRangedWeapon1",
  "HoldRangedWeapon1",
  "FireRangedWeapon1",
  "StartMeleeWeapon1",
  "Swing1MeleeWeapon1",
  "Swing2MeleeWeapon1"};

/// Which way an object faces, mirroring gft's action::direction (same order)
inline constexpr std::array<std::string_view, 8> kDirectionNames =
  {"Up", "Down", "Right", "Left", "UpRight", "UpLeft", "DownRight", "DownLeft"};

/**
 * @brief The suffix each direction's sequence is usually named with
 *
 * Every animation file in gft names its sequences "<stem>_<suffix>" ("red_walk_down_right"), which
 * is what lets a whole row of the grid be filled from one stem instead of typed eight times.
 * Parallel to <code>kDirectionNames</code>.
 */
inline constexpr std::array<std::string_view, 8> kDirectionSuffixes =
  {"up", "down", "right", "left", "up_right", "up_left", "down_right", "down_left"};

/// What a static object may be doing, mirroring gft's action::activity (same order)
inline constexpr std::array<std::string_view, 5> kActivityNames =
  {"Disabled", "Inactive", "TransitionToActive", "Active", "TransitionToInactive"};

/// Index of <code>name</code> in <code>names</code>, or <code>names.size()</code>
template <std::size_t N>
[[nodiscard]] std::size_t name_index(const std::array<std::string_view, N>& names, std::string_view name)
{
  for (std::size_t i = 0; i < N; ++i)
  {
    if (names[i] == name)
    {
      return i;
    }
  }
  return N;
}

/// What one bound animation plays and how, mirroring gft's data::Animation (defaults included)
struct AnimationEntry
{
  /// The sequence it plays, by name (empty for none)
  Name frames;
  bool reversed = false;
  float frame_scaling = 1.0F;
  /// Frames per animation tick of the game's; 1 is the game's own rate
  std::uint32_t frame_multiplier = 1;
  /// 0xRRGGBBAA, which is how gft reads it (and not how a weather effect's is written); 0xFFFFFFFF is untinted
  std::uint32_t frame_tint = 0xFFFFFFFFU;

  /// True when nothing but <code>frames</code> is set, which is written as a bare string
  [[nodiscard]] bool terse() const
  {
    return !reversed and frame_scaling == 1.0F and frame_multiplier == 1 and frame_tint == 0xFFFFFFFFU;
  }
};

/**
 * @brief One cell of an animation set: an action (and direction) and what it plays
 *
 * The action and direction are held as NAMES rather than as indices into the tables above, which is
 * what makes a file lossless: one naming an action this build of lvl does not know is kept and
 * shown rather than dropped on the next save. An empty <code>direction</code> is an activity
 * binding (a static object's).
 *
 * An empty <code>season</code> is what it plays all year, and one naming a season is what it plays
 * instead during that one. Seasons are matched by name, as a tile's variants are.
 */
struct AnimationBinding
{
  Name action;
  Name direction;
  AnimationEntry entry;
  Name season = {};
};

/// Which vocabulary an animation set's bindings are keyed on
enum class AnimationKind : std::uint8_t
{
  /// Action x direction: a character, a creature, anything that faces a way (gft's ObjectAnimationData)
  kObject,
  /// Activity states: a door, a waterfall, anything with no facing (gft's StaticAnimationData)
  kStatic,
};

/**
 * @brief An object's animations (one gft animation file)
 *
 * Its <code>name</code> is its file name's stem, as a sheet's is.
 */
struct AnimationSet
{
  explicit AnimationSet(memory::Arena& arena) : bindings{memory::ArenaAllocator<AnimationBinding>{arena}} {}

  Name name;
  AnimationKind kind = AnimationKind::kObject;
  /// Drawn where the object is previewed rather than played; written only when it has one
  AnimationEntry preview;
  bool has_preview = false;
  memory::Vector<AnimationBinding> bindings;
};

/// A project's animation sets, in the order its manifest lists them
using AnimationSets = memory::Vector<AnimationSet>;

inline constexpr std::size_t kNoBinding = static_cast<std::size_t>(-1);

/**
 * @brief Index of the binding for <code>action</code> facing <code>direction</code>, or <code>kNoBinding</code>
 *
 * The one of exactly <code>season</code>, which is the one for all year when that is empty. What is
 * played during a season is <code>binding_in_season</code>.
 */
[[nodiscard]] std::size_t find_binding(
  const AnimationSet& set,
  std::string_view action,
  std::string_view direction,
  std::string_view season = {});

/**
 * @brief Index of the binding played during <code>season</code>, or <code>kNoBinding</code>
 *
 * The season's own where it has one that names a sequence, and otherwise the one for all year: a
 * season only has to say what is different about it.
 */
[[nodiscard]] std::size_t binding_in_season(
  const AnimationSet& set,
  std::string_view action,
  std::string_view direction,
  std::string_view season);

/**
 * @brief Binds <code>entry</code> to <code>action</code> facing <code>direction</code>, during <code>season</code>
 *
 * Replaces the binding of that cell, or adds one. False when the action is unnamed or the set is
 * full.
 */
bool set_binding(
  AnimationSet& set,
  std::string_view action,
  std::string_view direction,
  const AnimationEntry& entry,
  std::string_view season = {});

/// Removes the binding of that cell, if there is one
void clear_binding(
  AnimationSet& set,
  std::string_view action,
  std::string_view direction,
  std::string_view season = {});

/// True when the binding's action (and direction) are ones this build of lvl knows
[[nodiscard]] bool known_binding(const AnimationSet& set, const AnimationBinding& binding);

}  // namespace lvl::level
