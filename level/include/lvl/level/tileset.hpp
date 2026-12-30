/**
 * @copyright 2026-present Brian Cairl
 *
 * @file tileset.hpp
 *
 * A tileset is an atlas image sliced into equally-sized tiles (the slicer parameters), plus
 * metadata per tile: semantic type, material, collision mask, free-form properties, and seasonal
 * alternates (a different tile and/or material to use during a named season).
 *
 * A tileset also carries named tile groups: a house, a tree or a rock drawn across several tiles,
 * stamped onto the map as one thing. They belong to the tileset rather than to a level or a rule
 * set because every tile they name is one of that tileset's -- so a group travels with the atlas it
 * was cut from, is written by the standalone tileset file a project saves, and goes away with the
 * tileset without any level or rule set having to be renumbered.
 */
#pragma once

// C++ Standard Library
#include <array>
#include <cstdint>
#include <limits>

// LVL
#include "lvl/core/fixed_string.hpp"
#include "lvl/core/memory.hpp"
#include "lvl/core/status.hpp"
#include "lvl/level/types.hpp"

namespace lvl::level
{

/// How an atlas image is cut into tiles
struct SliceParams
{
  /// Tile size, in pixels
  int tile_width = 16;
  int tile_height = 16;
  /// Pixels skipped at the image's left/top edge
  int margin_x = 0;
  int margin_y = 0;
  /// Pixels between adjacent tiles
  int spacing_x = 0;
  int spacing_y = 0;
  /// Grid of tiles to take (0 = as many as fit the image)
  int columns = 0;
  int rows = 0;
};

/// Pixel rectangle of one tile within its atlas
struct TileRect
{
  int x = 0;
  int y = 0;
  int width = 0;
  int height = 0;
};

/// No tile: a group cell that stamps nothing, or a tile with no ground part split out of it
inline constexpr TileIndex kNoTileIndex = std::numeric_limits<TileIndex>::max();

/// Metadata of one tile
struct TileInfo
{
  /// Optional name ("grass_a", "cliff_nw", ...)
  Name name;
  SemanticId semantic = kNoSemantic;
  MaterialId material = kNoMaterial;
  std::uint8_t collision = collision::kNone;
  /// Excluded from palettes/procedural generation
  bool hidden = false;
  /// How often a scattered fill picks this tile, relative to the others it is scattered with
  /// (see procgen::fill_masked); 0 keeps it out of a scatter without hiding it
  float scatter_weight = 1.0F;
  /**
   * @brief Pixels BELOW this tile's own bottom edge at which the thing it belongs to meets the
   *        ground -- what a game sorts it by on a z-sorted layer
   *
   * A drawn thing is sorted by where it touches the ground: a character by its feet, a tree by
   * the base of its trunk. For a sprite that is one object, that is its own bottom edge, and 0 is
   * right. For a tile it usually is not: a tree three cells tall is three tiles, and sorting each
   * by its own bottom edge gives the object three different depths sixteen pixels apart, so a
   * character standing behind it is drawn in front of the rows above their feet and behind the
   * rows below -- their head pops out through the canopy.
   *
   * So the rows of one object share a baseline by each saying how far below itself that baseline
   * lies: 32, 16 and 0 for the three rows of that tree. (Godot's per-tile "Y Sort Origin" is the
   * same idea measured from the other edge.) <code>apply_group_baselines</code> fills these in
   * from a tile group's footprint, which is where the row of each tile is already known.
   *
   * 0 -- the default, and what every tile of a file written before this existed reads as -- means
   * the tile's own bottom edge, which is what a single-cell tile wants and what the whole tileset
   * did before.
   */
  std::int16_t y_sort_offset = 0;
  /**
   * @brief Drawn beneath the game's objects even where its layer is z-sorted
   *
   * A z-sorted layer is sorted as a whole, and that is the right unit for the tiles that stand up
   * off the ground -- a trunk, a wall, a canopy. It is the wrong unit for the parts of those same
   * objects that lie ON the ground: the skirt of grass around a tree's base, a doorstep, the shadow
   * under a rock. Those are drawn at the object's own baseline, so a character standing on them
   * sorts behind them and is hidden by ground they are standing on.
   *
   * Splitting them onto an unsorted layer would work and is a poor way to author it: it is the same
   * object, taken from the palette as one group, and it would have to be stamped twice onto two
   * layers kept in step by hand. So the exception is per tile instead, and the tiles that are flat
   * ground say so.
   *
   * This is an override of the layer's flag, not a second depth: such a tile is drawn in the pass
   * beneath the objects, where the layer's own order against the other layers still settles it.
   */
  bool beneath = false;
  /**
   * @brief The ground part of this tile, cut out into a tile of its own and drawn beneath the
   *        game's objects at the same cell
   *
   * <code>beneath</code> covers a tile that is flat ground entire. It cannot cover the commoner
   * case, which is a tile that is flat ground AND something standing up off it in the same
   * sixteen pixels: in the tilesets these sprites come from, a tree's bottom row is leaves and
   * trunk drawn over the pale skirt of grass the tree stands on, and the two are one image. Marked
   * <code>beneath</code>, the leaves go under the character too; left alone, the skirt is painted
   * over the feet of a character standing on it.
   *
   * So the ground pixels are cut out of the atlas into a tile of their own (the editor's split
   * tool does this), and the tile they came from names it here. A game draws that tile at the same
   * cell in the pass beneath its objects and this tile in the sorted pass, which is the one thing
   * a single tile cannot otherwise say: the same sixteen pixels at two depths.
   *
   * The ground tile is one of THIS tileset's, so a tileset handed to another project takes the
   * halves of its tiles with it -- which is also why the split appends rows to the atlas rather
   * than writing a second one: appending preserves every existing index, so no level that already
   * names these tiles has to be rewritten.
   *
   * <code>kNoTileIndex</code>, the default, means nothing was split out of this tile.
   */
  TileIndex beneath_tile = kNoTileIndex;
  /**
   * @brief The tile of this tileset that says how much of the snow falling on this one stays, pixel by pixel
   *
   * The game draws the snow lying on the ground over the flat tiles. A mask is what keeps it off the face
   * of a cliff and leaves it on the ledge: where the mask is opaque white it lies as it does on open
   * ground, where it is black or transparent there is none, and in between it takes that much more snow
   * to turn white (<code>accumulation_at</code>). It only ever makes it less.
   *
   * It is a tile of the same tileset, for the reasons <code>beneath_tile</code> is, and any number of tiles
   * may share one. The mask is the tile's as DRAWN, so a seasonal alternate has its own or none.
   *
   * <code>kNoTileIndex</code>, the default, is a tile that keeps all of it.
   */
  TileIndex accumulation_mask = kNoTileIndex;
};

/// A free-form key/value property of a tile ("damage" = "5", "animated" = "water", ...)
struct TileProperty
{
  TileIndex tile = 0;
  Name key;
  Name value;
};

/// During season <code>season</code>, tile <code>tile</code> is drawn as <code>alternate</code> (same tileset)
/// and, if set, uses <code>material</code> instead of its own
struct SeasonalVariant
{
  TileIndex tile = 0;
  /// Season name (matched against the project's seasons, so tilesets work across projects)
  Name season;
  TileIndex alternate = 0;
  MaterialId material = kNoMaterial;
};

/// Most frames one tile's animation cycle may hold
inline constexpr std::size_t kMaxAnimationFrames = 8;

/**
 * @brief The cycle a tile is drawn through on an animated layer
 *
 * A seasonal variant says a tile is drawn as another one during a season; this says it is drawn as
 * each of several in turn, over and over. Waves on water, flowers moving in wind, a torch: art that
 * is a handful of frames rather than a still.
 *
 * The frames belong to the TILESET rather than to the layer that animates, for the same reason the
 * seasonal variants do: they are a property of the art. A wave tile's three frames are the same
 * three wherever it is painted, they travel with the atlas in the standalone tileset file, and
 * removing the tileset takes them with it.
 *
 * <code>frames[0]</code> is <code>tile</code> itself -- the tile as painted is frame 0, which is
 * what a level's cells hold and what a game with no animation draws. An entry with fewer than two
 * frames is no animation at all and is dropped on load.
 *
 * The RATE is not here. It is on the layer (<code>Layer::animation_fps</code>), because a layer
 * animates as one thing: every wave of an ocean moves together, and a tile shared between a fast
 * layer and a slow one must be able to do both.
 */
struct TileAnimation
{
  /// The tile as painted, which is frame 0 and what the cycle is found by
  TileIndex tile = 0;
  /// Frames in use, 2..kMaxAnimationFrames
  std::uint8_t count = 0;
  std::array<TileIndex, kMaxAnimationFrames> frames = {};
};

/// Index of a tile group within a tileset
using GroupId = std::uint16_t;

inline constexpr GroupId kNoGroup = std::numeric_limits<GroupId>::max();

/// Widest/tallest a group may be, in cells
inline constexpr int kMaxGroupExtent = 64;

/**
 * @brief A named group of tiles stamped onto the map as one thing: a house, a tree, a rock
 *
 * The footprint is a rectangle, and its cells are <code>size.count()</code> tile indices in
 * row-major order living in the tileset's one flat <code>group_cells</code> table, which this entry
 * spans into -- the same shape the project's level index uses for its object names, so adding a
 * group does not leave the last block behind in a bump arena. A cell holding
 * <code>kNoTileIndex</code> is a hole: a tree's bounding box has corners the tree does not fill,
 * and stamping must leave what is under them alone rather than erase it.
 */
struct TileGroup
{
  /// Unique within the tileset; this is what a scatter profile names
  Name name;
  /**
   * @brief Folder this group is filed under, '/'-separated ("nature/trees"); empty is the top level
   *
   * Organisation only, so that a tileset with a hundred groups can be picked through as a tree. It
   * is deliberately **not** part of the group's identity: a group is found by name
   * (<code>find_group</code>) and a scatter profile names it, so re-filing a group does not break
   * what points at it.
   */
  Name folder;
  /// Footprint, in cells
  Extents size;
  /// Offset of this group's first cell in <code>TileSet::group_cells</code>
  std::uint32_t first = 0;
};

/**
 * @brief A metadata change for one or more tiles: only the fields whose flag is set are applied
 *
 * What the editor's batch edit of a palette selection does to every selected tile.
 */
struct TileEdit
{
  bool set_semantic = false;
  SemanticId semantic = kNoSemantic;
  bool set_material = false;
  MaterialId material = kNoMaterial;
  bool set_collision = false;
  std::uint8_t collision = collision::kNone;
  bool set_hidden = false;
  bool hidden = false;
  bool set_scatter_weight = false;
  float scatter_weight = 1.0F;
  bool set_beneath = false;
  bool beneath = false;
  bool set_beneath_tile = false;
  TileIndex beneath_tile = kNoTileIndex;
  bool set_accumulation_mask = false;
  TileIndex accumulation_mask = kNoTileIndex;
  /// Sets property <code>property_key</code> to <code>property_value</code>
  bool set_property = false;
  /// Removes property <code>property_key</code>
  bool clear_property = false;
  Name property_key;
  Name property_value;
};

struct TileSet
{
  explicit TileSet(memory::Arena& arena) :
      tiles{memory::ArenaAllocator<TileInfo>{arena}},
      properties{memory::ArenaAllocator<TileProperty>{arena}},
      seasonal{memory::ArenaAllocator<SeasonalVariant>{arena}},
      animations{memory::ArenaAllocator<TileAnimation>{arena}},
      groups{memory::ArenaAllocator<TileGroup>{arena}},
      group_cells{memory::ArenaAllocator<TileIndex>{arena}}
  {}

  Name name;
  /// Atlas image path (relative paths are resolved against the working directory)
  Path image;
  SliceParams slice;
  /// Atlas size in pixels (known once the image has been loaded; used to slice)
  int image_width = 0;
  int image_height = 0;
  /// One entry per sliced tile
  memory::Vector<TileInfo> tiles;
  memory::Vector<TileProperty> properties;
  memory::Vector<SeasonalVariant> seasonal;
  /// Tiles that are drawn through a cycle of frames on an animated layer
  memory::Vector<TileAnimation> animations;
  /// Named multi-tile stamps; each one spans into <code>group_cells</code>
  memory::Vector<TileGroup> groups;
  /// Every group's cells, back to back in the order the groups are listed
  memory::Vector<TileIndex> group_cells;
};

/// A project's tilesets, indexed by <code>TileSetId</code>; a level names them, the project owns them
using TileSets = memory::Vector<TileSet>;

/// Number of tile columns/rows <code>params</code> yields for an image of the given size
Extents slice_grid(const SliceParams& params, int image_width, int image_height);

/// Pixel rectangle of tile <code>index</code> under <code>params</code>
TileRect tile_rect(const SliceParams& params, int image_width, int image_height, TileIndex index);

/// Re-slices <code>tileset</code> for its current image size, keeping metadata of tiles that remain
void reslice(TileSet& tileset);

/// Tile <code>tile</code> as drawn during <code>season</code> (itself if it has no variant then)
TileIndex seasonal_tile(const TileSet& tileset, TileIndex tile, std::string_view season);

/// The animation of <code>tile</code>, or nullptr where it has none
const TileAnimation* find_animation(const TileSet& tileset, TileIndex tile);

/**
 * @brief The animation <code>tile</code> is a frame OF, or nullptr where it is in none
 *
 * A cycle is keyed by its first frame, because frame 0 is the tile a level's cells hold. That is
 * the right key for drawing and the wrong one for asking "what cycle is this tile part of?" --
 * which is what someone pointing at one of the later frames is asking.
 */
const TileAnimation* find_animation_with_frame(const TileSet& tileset, TileIndex tile);

/**
 * @brief Tile <code>tile</code> drawn at animation frame <code>frame</code>
 *
 * <code>frame</code> counts up without bound and wraps on the cycle's own length, so one counter
 * drives tiles whose cycles are different lengths and they stay in step at frame 0. A tile with no
 * animation is itself, whatever the frame -- which is what makes it safe to call for every cell.
 */
TileIndex animation_frame(const TileSet& tileset, TileIndex tile, std::size_t frame);

/// Adds or replaces the animation of <code>frames[0]</code>; fewer than 2 frames removes it
void set_animation(TileSet& tileset, const TileIndex* frames, std::size_t count);

/**
 * @brief Moves one frame of animation <code>index</code> to another place in the cycle
 *
 * The order a cycle runs in is not the order its frames sit in the atlas, and the palette can
 * only offer the second: it selects by tile index. So the cycle is cut from the palette and then
 * put in order here, which is also the only way to say a cycle that is not a simple loop -- a
 * ping-pong needs a frame twice, and the order is what says which.
 *
 * <code>tile</code> is kept equal to <code>frames[0]</code>, because frame 0 is what a level's
 * cells hold and what the cycle is found by. Moving a different frame into first place therefore
 * re-keys the cycle: the cells painted with the old first frame stop animating, and the ones
 * painted with the new one start. That is a real change rather than a reordering, so it is
 * **refused** where another cycle already keys on that tile -- two cycles claiming one tile is a
 * silent coin toss over which one a cell runs.
 *
 * @return false if nothing moved (a bad index, or a re-key onto a tile already claimed)
 */
bool move_animation_frame(TileSet& tileset, std::size_t index, std::size_t from, std::size_t to);

/// Inserts <code>frame</code> into animation <code>index</code> at <code>at</code> (clamped to the
/// end). A frame may appear twice, which is how a ping-pong is said. False if it is full.
bool insert_animation_frame(TileSet& tileset, std::size_t index, std::size_t at, TileIndex frame);

/// Removes frame <code>at</code> from animation <code>index</code>; leaving fewer than two frames
/// removes the whole cycle, since a cycle of one is a still
void erase_animation_frame(TileSet& tileset, std::size_t index, std::size_t at);

/// Removes the animation of <code>tile</code>, if it has one
void remove_animation(TileSet& tileset, TileIndex tile);

/// Material of <code>tile</code> during <code>season</code>
MaterialId seasonal_material(const TileSet& tileset, TileIndex tile, std::string_view season);

/**
 * @brief Precomputes the drawn tile for every tile of <code>tileset</code> during <code>season</code>
 *
 * Fills <code>out</code> (size = tile count) so renderers do one lookup per cell.
 */
void resolve_season(const TileSet& tileset, std::string_view season, memory::Vector<TileIndex>& out);

/// Sets (or replaces) a seasonal variant; <code>alternate == tile</code> and no material removes it
void set_seasonal_variant(TileSet& tileset, const SeasonalVariant& variant);

/// Value of property <code>key</code> of <code>tile</code>, or nullptr
const Name* find_property(const TileSet& tileset, TileIndex tile, std::string_view key);

/// Sets (replacing it, if there is one) property <code>key</code> of <code>tile</code>
void set_property(TileSet& tileset, TileIndex tile, std::string_view key, std::string_view value);

/// Removes property <code>key</code> of <code>tile</code>, if there is one
void remove_property(TileSet& tileset, TileIndex tile, std::string_view key);

/// Index of the group named <code>name</code>, or <code>kNoGroup</code>
GroupId find_group(const TileSet& tileset, std::string_view name);

/// First of group <code>group</code>'s cells, or nullptr if its span does not fit the cell table
const TileIndex* group_cells_of(const TileSet& tileset, const TileGroup& group);

/// Tile at <code>(x, y)</code> of <code>group</code>, or <code>kNoTileIndex</code> for a hole or an outside cell
TileIndex group_cell(const TileSet& tileset, const TileGroup& group, int x, int y);

/**
 * @brief Adds the group <code>name</code>, or replaces the one of that name, from row-major <code>cells</code>
 *
 * <code>cells</code> holds <code>size.count()</code> entries; <code>kNoTileIndex</code>, and any
 * index past the tileset's last tile, is a hole. Returns the group's index, or
 * <code>kNoGroup</code> if the name is empty, the footprint is empty or larger than
 * <code>kMaxGroupExtent</code>, every cell is a hole, or the tileset already holds
 * <code>kNoGroup</code> groups.
 *
 * Replacing a group keeps the folder it was filed under: re-taking it from the palette is a change
 * to its tiles and should not un-file it.
 */
GroupId set_group(TileSet& tileset, std::string_view name, Extents size, const TileIndex* cells);

/// Removes group <code>index</code>, compacting the cell table the later groups span into
void remove_group(TileSet& tileset, GroupId index);

/**
 * @brief A group folder made tidy: each '/'-separated segment trimmed of spaces, empty ones dropped
 *
 * "/nature//trees/ " is "nature/trees". A folder is typed by hand and the tree splits it on '/', so
 * an empty segment would be a folder with no name, and a trailing '/' a folder nobody can see.
 */
Name normalize_folder(std::string_view folder);

/// Whether <code>folder</code> is <code>ancestor</code> or lies inside it (every folder is in the top level, "")
bool in_folder(std::string_view folder, std::string_view ancestor);

/**
 * @brief Files group <code>index</code> under <code>folder</code>, made tidy by <code>normalize_folder</code>
 *
 * Organisation only: the group keeps its name, its tiles and its index, so a scatter profile naming
 * it and a stamp that has it chosen both still find it. False if there is no such group.
 */
bool file_group(TileSet& tileset, GroupId index, std::string_view folder);

/**
 * @brief Moves folder <code>from</code>, and every folder inside it, into folder <code>into</code>
 *
 * The folder keeps its own last segment, so moving "nature/trees" into "props" files its groups
 * under "props/trees" and those of "nature/trees/oaks" under "props/trees/oaks" -- dragging a folder
 * onto another in a tree means exactly that. <code>into</code> empty is the top level.
 *
 * Refused, with nothing moved, for an empty <code>from</code> (the top level is not a folder to
 * move), for <code>into</code> being <code>from</code> or inside it (a folder cannot go inside
 * itself), and where any moved group's new folder would not fit a <code>Name</code>: a folder
 * truncated would be a different folder, so the move is all or nothing.
 *
 * @param[out] moved  how many groups were re-filed, if not null
 */
Status move_group_folder(TileSet& tileset, std::string_view from, std::string_view into, std::size_t* moved = nullptr);

/**
 * @brief Gives every tile of group <code>index</code> the baseline of the group's bottom row
 *
 * A group's footprint already says which row each of its tiles sits on, which is exactly what
 * <code>TileInfo::y_sort_offset</code> needs and the one thing tedious to work out by hand. The
 * offsets are written onto the TILES, so a tile used by two groups at different heights takes
 * the last one applied -- the cost of the offset living on the tile rather than on a placement,
 * and the same trade other editors make.
 *
 * Holes are skipped. Call it after <code>set_group</code>; it is deliberately separate, so taking
 * a group from the palette is still just the tiles it names.
 */
void apply_group_baselines(TileSet& tileset, GroupId index);

/**
 * @brief Makes <code>tileset</code>'s groups consistent with its cell table and its tile count
 *
 * A cell naming a tile the tileset does not have becomes a hole. The cell table is always written
 * packed and in the order the groups are listed, so a file whose groups do not span it exactly
 * cannot say which cells are whose -- and a group reading another group's cells is worse than a
 * tileset with no groups, so all of them are dropped. Returns how many.
 */
std::size_t validate_groups(TileSet& tileset);

/// Applies <code>edit</code> to <code>count</code> tiles, skipping indices past the end; returns how many were edited
std::size_t apply_edit(TileSet& tileset, const TileEdit& edit, const TileIndex* tiles, std::size_t count);

template <typename S> void serialize(S& s, SliceParams& p)
{
  s.value4b(p.tile_width);
  s.value4b(p.tile_height);
  s.value4b(p.margin_x);
  s.value4b(p.margin_y);
  s.value4b(p.spacing_x);
  s.value4b(p.spacing_y);
  s.value4b(p.columns);
  s.value4b(p.rows);
}

bool load(json::Reader& r, const Json& j, SliceParams& p);
void save(Json& j, const SliceParams& p);

}  // namespace lvl::level
