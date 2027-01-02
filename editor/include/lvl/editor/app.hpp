/**
 * @copyright 2026-present Brian Cairl
 *
 * @file app.hpp
 *
 * Editor state. All of it lives in one memory block reserved at startup (see Memory): two document
 * arenas (the open level, and a spare that loads go into, swapped on success), two asset arenas for
 * decoded atlases (swapped on reload), the undo ring, a per-frame scratch arena, the main thread's
 * JSON arena and a jobs arena split between background-job workers.
 */
#pragma once

// C++ Standard Library
#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <variant>

// Dear ImGui
#include <imgui.h>

// LVL
#include "lvl/audio/font_file.hpp"
#include "lvl/audio/history.hpp"
#include "lvl/audio/notes.hpp"
#include "lvl/audio/output.hpp"
#include "lvl/behavior/behavior.hpp"
#include "lvl/behavior/history.hpp"
#include "lvl/core/fixed_string.hpp"
#include "lvl/core/image.hpp"
#include "lvl/core/jobs.hpp"
#include "lvl/core/memory.hpp"
#include "lvl/dialogue/dialogue.hpp"
#include "lvl/dialogue/history.hpp"
#include "lvl/editor/jobs.hpp"
#include "lvl/editor/platform.hpp"
#include "lvl/editor/style.hpp"
#include "lvl/editor/undo.hpp"
#include "lvl/level/frame_edit.hpp"
#include "lvl/level/level.hpp"
#include "lvl/level/merge.hpp"
#include "lvl/level/sprite.hpp"
#include "lvl/level/squash.hpp"
#include "lvl/procgen/fill.hpp"
#include "lvl/procgen/noise.hpp"
#include "lvl/procgen/scatter.hpp"
#include "lvl/procgen/shape.hpp"
#include "lvl/procgen/steps.hpp"
#include "lvl/procgen/watershed.hpp"
#include "lvl/project/paths.hpp"
#include "lvl/render/compose.hpp"
#include "lvl/sound/song.hpp"
#include "lvl/sound/soundfont.hpp"
#include "lvl/vcs/git.hpp"

namespace lvl::editor
{

inline constexpr std::size_t kMaxTileSets = 64;
inline constexpr std::size_t kMaxLayers = 64;
/// Tile indices are 16 bits, and slicing caps a tileset at this many tiles
inline constexpr std::size_t kMaxTiles = 0xFFFF;

struct MemoryConfig
{
  /// Total bytes reserved at startup (the editor's one large allocation)
  std::size_t total = 2048UL << 20;
};

struct Memory
{
  memory::Arena root;
  std::array<memory::Arena, 2> documents;
  /**
   * @brief The open project and a spare, paired with the documents
   *
   * A load interns the file's catalogs, seasons, tilesets and rule sets into the project, so a
   * failed load would leave it half-filled. The spare is swapped in on success, exactly as the
   * documents are.
   */
  std::array<memory::Arena, 2> projects;
  std::array<memory::Arena, 2> assets;
  memory::Arena undo;
  memory::Arena frame;
  memory::Arena json;
  /// The split tool's paint mask, which has to survive between frames while it is painted
  memory::Arena split;
  /// The mask being painted for the sprites of a sheet, which has to survive between frames as well
  memory::Arena sprite_mask;
  /// The ground being painted on the sprites of a sheet, likewise
  memory::Arena sprite_split;
  /// Decoded sprite atlases, kept between frames while a sheet is being edited (see SpriteAssets)
  memory::Arena sprites;
  /// The project's version history as last read, kept between frames (see VersionWindow)
  memory::Arena vcs;
  /// Everything there is to hear, divided up into the three below
  memory::Arena sound;
  /// The open song, its undo steps, and what is copied and dragged of it
  memory::Arena songs;
  /// The project's soundfont, as it is played
  memory::Arena soundfont;
  /// The sound device's, and what plays on it
  memory::Arena output;
  /// What the soundfont tool has read of the font it picks from, and the instrument that it plays
  memory::Arena font_tool;
  /// The open dialogue and its undo steps
  memory::Arena dialogue;
  /// The open behavior and its undo steps
  memory::Arena behavior;
  memory::Arena jobs;
};

enum class Tool : std::uint8_t
{
  kPan,
  kPaint,
  /// Paint centers and let the tile adjacency rules re-fill around them
  kAutoTile,
  kErase,
  kFill,
  kRect,
  kPick,
  kSelect,
  kPortal,
  kMarker,
  kPathNode,
  kPathEdge,
  /// Drag a rectangle to make a region, or to redraw the one App::region_redraw names
  kRegion,
  /// Place a game object (a character, an item, a tree, a light) -- what, App::game_object says
  kObject,
};

/// How a scalar (height/water) brush changes cells
enum class ScalarMode : std::uint8_t
{
  kSet,
  kRaise,
  kLower,
  kSmooth,
  kFlatten,
};

struct Brush
{
  /// Cells from the center (0 = one cell)
  int radius = 0;
  ScalarMode scalar_mode = ScalarMode::kRaise;
  /// Scalar brushes: amount per application (raise/lower) or blend factor (smooth/flatten)
  float strength = 0.05F;
  /// Scalar brushes: value for kSet
  float value = 0.5F;
  /// Smooth brush: cells from the center of the kernel each cell is averaged over (1 = 3x3)
  int smooth_radius = 1;
};

/// Which kind of tile adjacency rules the rules window is editing
enum class RulesMode : std::uint8_t
{
  /// What may sit next to what, per direction (level::WfcRules), for the WFC generator
  kWfc,
  /// Terrains keyed on the pattern of like neighbors (level::AutoTileRules), for auto-tiled painting
  kAutoTile,
  /// Terrains keyed on the difference in height level (level::StepRules), for terraced ground
  kSteps,
};

/**
 * @brief Settings of auto-tiled painting (the Auto tool)
 *
 * The tool paints the palette tile (or stamp) as the middle of a shape and tiles the border around
 * it from the level's rules: from the terrain the painted tile belongs to
 * (lvl::level::AutoTileRules, which is what prescribes edges and inner/outer corners), or, for a
 * tile with no terrain, by scoring the WFC adjacencies around the stroke. These settings are the
 * fallback's; a terrain carries its own border width. See lvl::procgen::autotile.
 */
struct AutoTile
{
  /// WFC fallback: cells around the painted ones the rules may re-fill
  int radius = 2;
  /// WFC fallback: relaxation sweeps (each carries the rules one cell further outward)
  int iterations = 4;
};

/// What the last auto-tiled stroke did (the viewport's status line)
struct AutoTileStatus
{
  /// Whether a terrain tiled the stroke, or the WFC fallback scored it
  bool terrain = false;
  FixedString<64> name;
  std::size_t cells = 0;
  std::size_t changed = 0;
  /// Cells the rules could not fill (no tile for the pattern / no tile satisfies the adjacencies)
  std::size_t trouble = 0;
};

/// What painting writes, per layer kind
struct Paint
{
  level::TileRef tile = {0, 0};
  /// Tile stamp: a rectangle of tiles from the palette (width/height 1 = single tile)
  int stamp_width = 1;
  int stamp_height = 1;
  level::SemanticId semantic = 1;
  level::MaterialId material = 1;
  std::uint8_t collision = level::collision::kSolid;
  /// Height level painted onto a level layer (the terraces the step tiles are drawn from)
  std::uint16_t level = 1;
};

/**
 * @brief The tiles selected in the tileset palette: one bit per tile of one tileset
 *
 * A plain click or drag in the palette selects one tile or a rectangle of them (the paint stamp);
 * ctrl+click toggles tiles and shift+click extends from the anchor, which is how several tiles are
 * picked for a batch metadata edit or for WFC rules taken from the palette layout.
 */
struct TileSelection
{
  /// Tileset the selection belongs to
  std::size_t tileset = 0;
  /// Number of selected tiles
  std::size_t count = 0;
  /// Tile a shift+click extends the selection from (the last one clicked)
  level::TileIndex anchor = 0;
  std::bitset<kMaxTiles> tiles;

  [[nodiscard]] bool has(level::TileIndex tile) const { return tile < kMaxTiles and tiles.test(tile); }
  [[nodiscard]] bool has(std::size_t set, level::TileIndex tile) const { return set == tileset and has(tile); }

  void clear()
  {
    tiles.reset();
    count = 0;
  }

  /// Selects (or deselects) one tile
  void set(level::TileIndex tile, bool on)
  {
    if (tile >= kMaxTiles or tiles.test(tile) == on)
    {
      return;
    }
    tiles.set(tile, on);
    count = on ? (count + 1) : (count - 1);
  }

  /// Moves the selection to tileset <code>set</code>, emptying it if it belonged to another one
  void retarget(std::size_t set)
  {
    if (set != tileset)
    {
      clear();
      tileset = set;
    }
  }
};

/**
 * @brief The tile group chosen in the Tilesets panel, which the paint tool stamps as one thing
 *
 * A group is the third thing a stamp can be, after the palette selection and App::paint's tile or
 * rectangle, and it wins over both -- so which of them is stamped is never ambiguous: choosing a
 * group empties the palette selection, and clicking in the palette clears the group.
 */
struct GroupSelection
{
  /// Tileset the group belongs to
  std::size_t tileset = 0;
  /// Group within that tileset, or kNoGroup for none
  level::GroupId group = level::kNoGroup;

  [[nodiscard]] bool active() const { return group != level::kNoGroup; }

  void clear() { group = level::kNoGroup; }
};

/**
 * @brief What the viewport does with the ground split out of a tile (TileInfo::beneath_tile)
 *
 * The editor draws a tile and its ground part together, which is right -- the map should look as
 * it did before the cut -- and leaves a correct split looking like nothing happened at all. The
 * other two states are how a split is seen, and they answer different questions: whether the cut
 * took and where it landed (colour it), and whether it took the right pixels (take it away, and
 * what is left is the half that will sort among the game's objects).
 */
enum class SplitParts : std::uint8_t
{
  /// Under the tile they came from, as a game draws them beneath its objects
  kDrawn,
  /// Coloured where they lie, so a split can be seen to have happened
  kColoured,
  /// Not drawn at all, leaving the half that stands up off the ground
  kHidden,
};

struct View
{
  /// Cell at the viewport's top-left corner
  float x = 0.0F;
  float y = 0.0F;
  /// Screen pixels per cell
  float cell_pixels = 32.0F;
  bool grid = true;
  bool objects = true;
  /// Season whose tile variants are shown
  std::size_t season = 0;
  bool tint = false;
  /// How the viewport treats the ground split out of tiles -- see SplitParts
  SplitParts split_parts = SplitParts::kDrawn;
  /// Draw the ground as deep in snow as its tiles' masks let it be
  bool snow = false;
  /**
   * @brief Run the animated layers' tile cycles in the viewport, and flicker the lights that do
   *
   * Off by default, and off is the truth: a level's cells hold frame 0, and that is what every
   * still of the map is. This plays Layer::animation_fps so the design can be SEEN -- a rate and
   * a list of frames are otherwise only visible by running the game.
   */
  bool animate = false;
  /// Request to fit the map in the viewport on the next frame
  bool fit = true;
  /// Request to put (center_x, center_y), in cells, at the middle of the viewport on the next frame
  bool center = false;
  float center_x = 0.0F;
  float center_y = 0.0F;
  /// Where on the screen the canvas was as of the last frame it was drawn, and its size, in pixels
  float canvas_x = 0.0F;
  float canvas_y = 0.0F;
  float canvas_w = 0.0F;
  float canvas_h = 0.0F;
};

/// How a mask is painted over some art: what the Split ground and Sprite snow masks windows have in common
struct MaskBrush
{
  /// Zoom of what is painted on, in screen pixels per pixel of the art
  float zoom = 8.0F;
  /// Brush radius in pixels of the art (0 paints one pixel)
  int brush = 1;
  /// How much of the snow is taken away where a mask for it is painted, in [0, 1]
  float strength = 1.0F;
  /// How near a colour has to be to the one clicked for "pick similar" to take it, in [0, 1]
  float tolerance = 0.12F;
  /// Pick similar colours rather than paint with the brush
  bool picking = false;
  /// A pick takes only the splash of colour the click lands in, rather than every pixel of that
  /// colour in the working set. On by default: matching everywhere also takes the leaf highlights
  /// that happen to share a colour with the grass
  bool contiguous = true;
  /// Draw the mask over the art
  bool overlay = true;
};

/// Widest/tallest a tile the split tool will work on, in pixels
inline constexpr int kMaxSplitTileExtent = 128;

/// Most tiles one split works on at a time
inline constexpr std::size_t kMaxSplitTiles = 256;

/// What the split tool's brush says of the tiles it is used on
enum class SplitMode : std::uint8_t
{
  /// The ground is cut out of the tiles
  kGround,
  /// The tiles are given masks for the snow that lies on them (TileInfo::accumulation_mask)
  kAccumulation,
};

/**
 * @brief The split tool: which tiles are being cut in two, and the mask saying where
 *
 * TileInfo::beneath is enough for a tile that is flat ground entire, and in a real tileset almost
 * none are: a tree's bottom row is leaves and trunk drawn OVER the pale skirt of grass the tree
 * stands on, in the same sixteen pixels. So the ground has to come out of the art, and this is
 * what takes it out -- the user paints over the ground pixels of the tiles they picked in the
 * palette, and the split writes a new atlas with those pixels moved into tiles of their own and
 * erased where they were, then points each tile at the one holding its ground (TileInfo::
 * beneath_tile).
 *
 * The new tiles are APPENDED to the atlas, as whole rows below the last one, because the tile
 * index of a cell is its position in the slicing grid: appending leaves every existing index
 * where it is, so not one level that already names these tiles has to be rewritten.
 *
 * The same window and brush paint the other thing about a tile that only an eye can say: where on it
 * snow stays (<code>SplitMode</code>).
 */
struct SplitTiles : MaskBrush
{
  bool open = false;
  SplitMode mode = SplitMode::kGround;
  /// Tileset the working set belongs to
  std::size_t tileset = 0;
  /// The tiles being split, taken from the palette selection
  std::array<level::TileIndex, kMaxSplitTiles> tiles = {};
  std::size_t count = 0;
  /// Tile size the mask was taken at; a re-slice since then invalidates the working set
  int tile_width = 0;
  int tile_height = 0;
  /**
   * @brief One byte per pixel of each tile of the working set, non-zero where the ground is, or how
   *        much of the snow stays there
   *
   * <code>count * tile_width * tile_height</code> bytes in Memory::split, laid out tile by tile
   * in the order <code>tiles</code> lists them.
   */
  std::uint8_t* mask = nullptr;

  [[nodiscard]] std::size_t mask_bytes() const
  {
    return count * static_cast<std::size_t>(tile_width) * static_cast<std::size_t>(tile_height);
  }
};

/**
 * @brief What is painted over the sprites of a sheet: a byte for each pixel of its atlas, an animation at a time
 *
 * The sheet and the animation are held by name, as everything naming one does. What the bytes mean goes by
 * <code>mode</code>, as they do for tiles.
 */
struct SpritePaint : MaskBrush
{
  explicit SpritePaint(SplitMode painted) : mode{painted} {}

  const SplitMode mode;
  Name sheet;
  Name sequence;
  /// The project and the atlas it was taken from; it is let go of when they are others
  Path root;
  Path atlas;
  int width = 0;
  int height = 0;
  /// <code>width * height</code> bytes in an arena of its own, or null while no sheet is held
  std::uint8_t* amounts = nullptr;
  /// What is painted has not been written
  bool modified = false;
  /// Goes up with everything that is painted
  std::uint32_t strokes = 0;
};

/**
 * @brief The Sprite snow masks window: where on the sprites of a sheet snow stays
 *
 * 0 is no snow and 255 all of it, as in the file, so that a sheet with no mask yet is one with 0 all over: an
 * animation nobody has given any snow is left without. The bytes are in Memory::sprite_mask.
 */
struct SpriteMask : SpritePaint
{
  SpriteMask() : SpritePaint{SplitMode::kAccumulation} {}

  bool open = false;
  /// The mask the sheet named when it was taken
  Path mask;
};

/**
 * @brief The split tool working on the sprites of a sheet rather than on tiles
 *
 * 1 is ground, which is cut out of every sequence drawn from that pixel (level/sprite_ground.hpp). The bytes are in
 * Memory::sprite_split.
 */
struct SpriteSplit : SpritePaint
{
  SpriteSplit() : SpritePaint{SplitMode::kGround} {}

  /// The Split ground window is on sprites
  bool chosen = false;
  /// What a split would come to, and after how many strokes and for how many frame groups it was worked out
  bool planned = false;
  std::uint32_t planned_strokes = 0;
  std::size_t planned_groups = 0;
  Status status = Status::okay();
  std::size_t groups = 0;
  std::size_t sequences = 0;
  int atlas_height = 0;
};

/**
 * @brief How many sprite atlases are kept decoded at once
 *
 * A sprite atlas is as large as a tileset's (gft's biggest decodes to ~14 MiB) and nothing draws
 * from one unless a sprite window is open, so they are loaded on demand into an arena of their own.
 * When the next one will not fit, the arena is cleared and only what is being looked at is read
 * back: a sprite atlas is never on a hot path, and the alternative to clearing is an assert.
 */
inline constexpr std::size_t kResidentSpriteAtlases = 4;

/// A decoded sprite atlas and its texture, for the sprite windows to draw
struct SpriteAtlas
{
  /// Which of the project's sheets this is, or kMaxSpriteSheets for an empty slot
  std::size_t sheet = static_cast<std::size_t>(-1);
  image::Image image = {};
  Texture texture = {};
  Status status = Status::okay();
  /// What is wrong with the mask for the snow that the sheet names, if anything is
  Status mask = Status::okay();
};

/// Most atlas images whose sprites the map can show at once
inline constexpr std::size_t kSpriteTextures = 32;

/**
 * @brief An atlas image on the GPU alone, for the sprites of placed objects
 *
 * Apart from <code>SpriteAtlas</code>, which keeps the pixels as well and so holds only a few: a level
 * may have objects from more sheets than that, and letting them push each other out would decode every
 * one of them every frame. Found by the image's path, since several sheets may cut the same one.
 */
struct SpriteTexture
{
  /// Empty for a free slot
  Path atlas;
  /// Empty for the atlas itself, and otherwise the mask that says how much snow lies on what it draws, which
  /// is then what the texture is of
  Path mask;
  Texture texture = {};
  /// It would not load; kept so that it is tried, and logged, once
  bool failed = false;
};

/// A box about an object's position, in world pixels
struct GroundBox
{
  float left = 0.0F;
  float top = 0.0F;
  float width = 0.0F;
  float height = 0.0F;
};

/// How an object is drawn: the first frame of what it does standing still
struct ObjectLook
{
  /// Null while there is nothing to draw it with
  const Texture* texture = nullptr;
  /// The most snow that lies on it, laid out like <code>texture</code>; null while it is not shown or has none
  const Texture* snow = nullptr;
  /// Corners in the texture, already flipped
  ImVec2 uv0;
  ImVec2 uv1;
  ImU32 tint = IM_COL32_WHITE;
  /// Half its size, in world pixels, and the ground it stands on; meaningful only if <code>sized</code>
  ImVec2 half;
  GroundBox ground;
  /// The ground that was cut out of it has a picture of its own, and its corners in the texture, flipped alike
  bool has_beneath = false;
  ImVec2 beneath0;
  ImVec2 beneath1;
  /// How far from where it stands it is drawn, in world pixels, which moves nothing else of it
  ImVec2 offset;
  bool sized = false;
  /// Its type and animations are there, which is most of what can be wrong with one
  bool well_formed = false;
};

/**
 * @brief What <code>look_of</code> has worked out this frame, for the thousands of objects that look alike
 *
 * Keyed on the strings that decide it, by address, since a project keeps one copy of each
 * (project::intern_text). Two that fall on one entry take turns with it, which costs time and nothing else.
 */
struct LookCache
{
  struct Entry
  {
    const char* type = nullptr;
    const char* animations = nullptr;
    const char* action = nullptr;
    ObjectLook look;
    std::size_t season = 0;
    int frame = -1;
    level::GameObjectKind kind = level::GameObjectKind::kObject;
  };
  std::array<Entry, 251> entries = {};
};

/// Text being typed for a field of a game object, kept out of the project until it is done with
struct TextEdit
{
  std::size_t object = level::kNoGameObject;
  Text level::GameObject::*field = nullptr;
  FixedString<level::kMaxObjectDescription + 1> text;
};

/// The Game objects window, and what the Object tool places
struct GameObjectWindow
{
  bool open = false;
  /// The object selected, which counts only while no entity is (see <code>selected_game_object</code>)
  std::size_t selected = level::kNoGameObject;
  /// What the Object tool places: everything but its name (empty to be named for it), level and position
  level::GameObject prototype = level::make_game_object(level::GameObjectKind::kObject, "NonPlayer");
  /// List every level's rather than the open one's
  bool all_levels = false;
  /// The name being typed, and for which object
  Name rename;
  std::size_t renaming = level::kNoGameObject;
  TextEdit text;
  /// Only what has this in its name, type, folder or animations is listed
  FixedString<64> filter;
  /// A folder's name being typed, in a menu
  Name new_group;
  /// The object last brought into view in the listing; another selected since is scrolled to
  std::size_t shown = level::kNoGameObject;
  /// How many rows the listing had when it was last drawn
  std::size_t rows = 0;
  /// The open level's name before it was edited, for the objects in it to follow
  Name level_was;
  /// And a path graph's, for those that go along it
  Name graph_was;
  /// The tool as of the last frame: choosing the Object tool opens the window
  Tool last_tool = Tool::kPaint;
};

/**
 * @brief The Sprite sheets window: which sheet, sequence and frame are being looked at
 *
 * A window of its own rather than a panel section, for the reason the Tile groups window is one:
 * the atlas, the sequence list, the chosen sequence's frames and the playback together grow taller
 * than any panel can spare.
 */
struct SpriteWindow
{
  bool open = false;
  /// Which of the project's sheets is open
  std::size_t sheet = 0;
  /// Which of that sheet's sequences is selected
  std::size_t sequence = 0;
  /// Which of that sequence's frames is selected (for the aabb and sorting it draws)
  std::size_t frame = 0;
  /// The frame the atlas was last scrolled to, by the names of its sheet and sequence, so that it is done once
  /// when another is selected and can be scrolled away from
  Name shown_sheet;
  Name shown_sequence;
  std::size_t shown_frame = 0;
  /// Zoom of the atlas view, in screen pixels per atlas pixel
  float zoom = 1.0F;
  /// Box every sequence's frames on the atlas, each in a colour of its own
  bool show_sequences = true;
  /// Draw the selected frame's collision box and its sorting baseline
  bool show_aabb = true;
  /// Play the selected sequence rather than holding it on the selected frame
  bool playing = false;
  /// Frames a second the preview runs at; an approximation of gft's own animation tick
  float fps = 12.0F;
  /// Seconds into the preview, carried between frames
  float elapsed = 0.0F;
  /// A rectangle is being dragged out on the atlas, from this pixel of it
  bool dragging = false;
  int drag_x = 0;
  int drag_y = 0;
  /// The rectangle last drawn, which is what the next sequence is cut from (empty for the whole atlas), and
  /// the sheet it was drawn on, by name
  level::PixelRect drawn;
  Name drawn_on;
  /// One was just drawn, so the next thing wanted is a name for the sequence
  bool ask_name = false;
  /// The sequence, by name, one of whose groups the next rectangle drawn is for (empty for none), and which
  /// of its groups that is
  Name redrawing;
  std::size_t redrawing_group = 0;
  /// Name the next sequence taken from a dragged rectangle gets
  Name new_sequence;
  /// Rows and columns that rectangle is cut into (1x1 is a single frame)
  int new_rows = 1;
  int new_cols = 1;
  /// The sequence the "Rename sequence" prompt is open for (a row's context menu opens it), or
  /// `level::kNoSequence` while it is closed
  std::size_t renaming = level::kNoSequence;
  /// What that sequence is being renamed to; a field of its own because a rename rewrites every
  /// binding naming the sequence, so it happens when it is asked for rather than per keystroke
  Name rename;
  /// The motion a repeated frame is given: what one starts out with, and what "Fill" writes
  level::FrameMotion motion;
  /// The file an imported sheet came from while its mask for the snow is still to be looked for, which waits
  /// for what is asked about its atlas to be answered
  Path adopting;
};

/// What of the box and baseline is being dragged: a set of edges of one or the other
struct BoxGrip
{
  static constexpr std::uint8_t kLeft = 1;
  static constexpr std::uint8_t kRight = 2;
  static constexpr std::uint8_t kTop = 4;
  static constexpr std::uint8_t kBottom = 8;
  /// Every edge, which is moving the box
  static constexpr std::uint8_t kAll = 15;

  /// The sorting reach, whose bottom edge is the baseline, rather than the collision box
  bool reach = false;
  std::uint8_t edges = 0;
};

/**
 * @brief The Boxes and baselines window: the frames being given one collision box and one baseline
 *
 * The animations are held by name, as everything naming a sequence does, so that one renamed, deleted
 * or moved along by another is not mistaken for its neighbor.
 */
struct BoxWindow
{
  /// Most animations edited together
  static constexpr std::size_t kMaxTicked = 512;
  static constexpr float kMinZoom = 1.0F;
  static constexpr float kMaxZoom = 24.0F;

  bool open = false;
  /// The animation set whose sequences are listed (empty for every sequence)
  Name set;
  /// Only sequences whose names hold this are listed
  Name filter;
  std::array<Name, kMaxTicked> ticked = {};
  std::size_t ticked_count = 0;
  /// Which of their frames are edited
  level::FramePick pick;
  /// Where a shift+click picks from
  std::size_t anchor = 0;
  float zoom = 5.0F;
  /// Draw every picked frame over the others rather than only the first
  bool overlay = true;
  /// What is being dragged, whether it has moved yet, where from, and what it was
  BoxGrip grip;
  bool gripped = false;
  float grip_x = 0.0F;
  float grip_y = 0.0F;
  level::FrameSummary grip_from;
};

/**
 * @brief The Object animations window: which set and which cell of its grid are being edited
 *
 * The grid is the 15 actions down by the 8 directions across (or the 5 activity states, for a
 * static object), and the selected cell's own fields sit beside it rather than as more columns.
 */
/**
 * @brief The Version control window: the project folder's history, kept in git
 *
 * The snapshot is read synchronously -- a status, a log and the remotes, a few small processes --
 * whenever the window is drawn while <code>stale</code>, and kept in <code>Memory::vcs</code>
 * between frames. Anything that writes to the project folder or the repository marks it stale, so
 * it is never more than a frame behind what the editor itself did. Changing the history is a
 * GitJob, since a push waits on the network.
 */
struct VersionWindow
{
  bool open = false;
  /// Re-read the history before it is next drawn
  bool stale = true;
  /// The project folder the snapshot is of; a different one makes it stale
  Path root;
  /// Arrays in Memory::vcs
  vcs::Snapshot snapshot;
  /// Why the last read failed, if it did
  Status status;
  /// What the next version is to be called
  FixedString<2048> message;
  /// The remote added from the window
  Name remote_name = "origin";
  Path remote_url;
  /// Leave artifacts/ out of a repository made here
  bool ignore_artifacts = true;
  /// Which commit of the history is chosen, if any
  std::size_t selected = static_cast<std::size_t>(-1);
  /// A restore waiting on its confirmation: the commit's hash, empty when none is
  FixedString<41> restore;
  FixedString<160> restore_subject;
  /// Reopen the project once the job in flight has finished (a restore rewrote its files)
  bool reopen_after_job = false;
};

/**
 * @brief The Weather window's own state
 *
 * Which effect and which pattern are being edited, and whether the viewport is showing the chosen
 * effect tiled over the map -- which is the only way to see what a repeat, a drift and an opacity
 * really come to, short of running the game.
 */
struct WeatherWindow
{
  bool open = false;
  /// Which of the project's effects is selected
  std::size_t effect = 0;
  /// Which of the project's patterns is selected, and which of its tiers
  std::size_t pattern = 0;
  std::size_t tier = 0;
  /// Draw the selected effect tiled over the viewport
  bool preview = false;
  /// The `rain_shed` the preview stands at, so the tier lookup can be seen answering
  int shed = 20;
  /// Names being typed into the "add" fields
  Name new_effect;
  Name new_pattern;
};

struct AnimationWindow
{
  bool open = false;
  /// Which of the project's animation sets is open
  std::size_t set = 0;
  /// Selected cell, as indices into kActionNames/kActivityNames and kDirectionNames
  std::size_t action = 0;
  std::size_t direction = 0;
  /// The season whose animations are shown and edited, in an object's properties too; empty for all year
  Name season;
  /// Play the selected cell's sequence rather than showing its first frame
  bool playing = false;
  float fps = 12.0F;
  float elapsed = 0.0F;
  /**
   * @brief The stem a row (or the whole grid) is filled from
   *
   * Every animation file in gft names its sequences "<stem>_<direction suffix>", so one stem fills
   * eight cells -- which is what makes a grid of 120 bearable to author at all.
   */
  Name fill_stem;
  /// What the last fill bound, for the window to report
  std::size_t filled = 0;
  std::size_t fill_missing = 0;
  /// What the "New set" prompt makes: an object's, or a static's
  int new_kind = 0;
};

/// Atlas images (in the current asset arena) and their GPU textures/average colors
struct Assets
{
  std::size_t current = 0;
  std::array<image::Image, kMaxTileSets> images = {};
  std::array<Texture, kMaxTileSets> textures = {};
  /// The atlases read as masks: the snow that each pixel of them stands for. Made when first drawn
  std::array<Texture, kMaxTileSets> snow = {};
  std::array<bool, kMaxTileSets> snow_ready = {};
  /// The same for the tiles that stand among the objects, at the place of each tile and only where there is any of
  /// it. Made again when <code>standing_snow_key</code> is not that of the masks the tiles have (0 for not made)
  std::array<Texture, kMaxTileSets> standing_snow = {};
  std::array<std::uint64_t, kMaxTileSets> standing_snow_key = {};
  std::array<memory::Vector<image::Rgba>, kMaxTileSets> tile_colors = {};
  /// Status of each atlas load (shown in the tileset panel)
  std::array<Status, kMaxTileSets> status = {};

  [[nodiscard]] render::Atlases atlases(std::size_t count) const
  {
    return render::Atlases{.images = images.data(), .tile_colors = tile_colors.data(), .count = count};
  }
};

/// Per-layer overlay textures (one texel per cell), rebuilt when marked dirty
struct Overlays
{
  std::array<Texture, kMaxLayers> textures = {};
  std::array<bool, kMaxLayers> dirty = {};
  bool all_dirty = true;
};

/// Settings of the procedural generators (persist across runs within a session)
struct Generators
{
  std::size_t height_layer = 0;
  procgen::HeightmapParams heightmap;
  Path seed_image;
  procgen::WatershedParams watershed;
  bool watershed_semantics = true;
  float wfc_water_threshold = 1e-3F;
  int wfc_attempts = 10;
  bool wfc_keep_existing = true;
  bool wfc_use_height = true;
  bool wfc_use_water = true;
  bool wfc_use_semantic = false;
  /// Whether rules taken from the palette layout also forbid what it does not show
  level::LayoutMode wfc_layout = level::LayoutMode::kAllow;
  /// Region for WFC (width 0 = whole map); set with the select tool
  int region_x = 0;
  int region_y = 0;
  int region_w = 0;
  int region_h = 0;

  /// Masked fill (Generate > Fill): the tile layer written, and the layers that mask it
  std::size_t fill_layer = 0;
  std::size_t fill_band_layer = 0;
  std::size_t fill_id_layer = 0;
  bool fill_use_band = true;
  bool fill_use_id = false;
  float fill_lo = 0.0F;
  float fill_hi = 1.0F;
  int fill_id = 0;
  bool fill_only_empty = false;
  /// With two or more tiles selected, scatter them rather than filling with the first
  bool fill_scatter = true;
  /// Whether the fill honours the select tool's region, as WFC does
  bool fill_region = true;
  /// What the last fill did, so the panel can report it
  procgen::FillResult fill_result;

  /// Scattered objects (Generate > Scatter): the profile being used and the layers it reads
  std::size_t scatter_profile = 0;
  std::size_t scatter_layer = 0;
  std::size_t scatter_band_layer = 0;
  std::size_t scatter_id_layer = 0;
  std::size_t scatter_level_layer = 0;
  std::size_t scatter_collision_layer = 0;
  /// Name the next profile gets
  Name scatter_name;
  /// What the last scatter did, so the panel can report it
  procgen::ScatterResult scatter_result;
  /// Of those, how many were game objects, and how many of an earlier run's they took the place of
  std::size_t scatter_stood = 0;
  std::size_t scatter_replaced = 0;
  /// Take away what the profile stood in this level before, so that running it again is not running it twice
  bool scatter_replace = true;
  /// The game object the "Add" button beside the picker adds
  Name scatter_pick;
  level::GameObjectKind scatter_pick_kind = level::GameObjectKind::kStatic;
  /// The folder of the profile being renamed, for what is filed there to follow
  FixedString<96> scatter_group_was;
  /// Bring the Scatter tab to the front when the panel is next drawn
  bool show_scatter = false;

  /// Height steps (Generate > Height steps): the layers it reads and writes
  std::size_t step_height_layer = 0;
  std::size_t step_level_layer = 0;
  std::size_t step_tile_layer = 0;
  std::size_t step_collision_layer = 0;
  procgen::TerraceParams terrace;
  procgen::TidyParams tidy;
  /// Whether cutting the levels tidies them straight after
  bool step_tidy = true;
  procgen::TidyResult tidy_result;
  procgen::StepCollision step_collision = procgen::StepCollision::kBelow;
  bool step_keep_untermed = true;
  /// Whether the tiles are redrawn whenever the levels are recut
  bool step_tile_after_terrace = true;
  procgen::TerraceResult terrace_result;
  procgen::StepFillResult step_result;

  /**
   * @brief Shaping the heightmap by hand (the Layers panel, while a heightmap is selected)
   *
   * A mound stamped over the map or over the select tool's region, and a smoothing pass over the
   * same. Both act on the *selected* layer rather than on <code>height_layer</code>, because they
   * are what the Layers panel offers for the layer in front of the user -- the Generate panel's own
   * heightmap tab is about making one from noise.
   */
  procgen::PyramidParams pyramid;
  procgen::SmoothParams smooth;
  /// Whether the two honour the select tool's region, as the fill does
  bool shape_region = true;
  procgen::ShapeResult pyramid_result;
  procgen::SmoothResult smooth_result;
};

/// Most layers Edit > Refresh semantics from tiles can choose between
inline constexpr std::size_t kMaxDeriveLayers = 128;

/**
 * @brief What Edit > Refresh semantics from tiles squashes (App::derive)
 *
 * The tile layers are chosen rather than taken as read, because the layers that say what the ground
 * *is* are rarely all of them: the cliff faces of a height-stepped map are drawn over the ground
 * they stand on without replacing what it is. Which of them wins is not a choice -- it follows the
 * level's layer order, so the one on top does (see <code>level::derive_semantics</code>).
 */
struct SemanticDerive
{
  /// The semantic layer written
  std::size_t layer = 0;
  /// Which tile layers are ticked, by layer index
  std::bitset<kMaxDeriveLayers> layers;
  /// Leave the cells no ticked layer gives a semantic type for, rather than clearing them
  bool keep_unmatched = false;
  /// Cells the last run changed, so the menu can report it
  std::size_t changed = 0;
  /// Whether a run has happened, so "0 cells changed" can be told from "not run yet"
  bool ran = false;

  [[nodiscard]] bool has(std::size_t index) const { return index < kMaxDeriveLayers and layers.test(index); }

  [[nodiscard]] std::size_t count() const { return layers.count(); }
};

/**
 * @brief What Edit > Refresh collision from tiles writes (App::collision)
 *
 * No layers to choose, unlike the semantic derivation: a cell's collision is the union of every
 * visible tile layer's, so there is nothing for the user to pick between. What there is to choose is
 * what happens to collision the tiles do not account for, which is the mode.
 */
struct CollisionRefresh
{
  /// The collision layer written
  std::size_t layer = 0;
  /// Replace what the layer holds, or only add to it
  level::CollisionDerive mode = level::CollisionDerive::kReplace;
  /// Cells the last run changed, so the dialog can report it
  std::size_t changed = 0;
  /// Whether a run has happened, so "0 cells changed" can be told from "not run yet"
  bool ran = false;
};

/**
 * @brief What Edit > Squash tile layers makes one of (App::squash)
 *
 * The plan is what the choice would do, counted when it changes rather than every frame: it reads
 * every cell of every chosen layer.
 */
struct LayerSquash
{
  /// The dialog is up
  bool open = false;
  /// Which tile layers are ticked, by layer index
  std::bitset<kMaxLayers> layers;
  level::SquashPick pick = level::SquashPick::kTopVisible;
  /**
   * @brief Draw a new tile for every stack that shows through itself, so the map looks as it did
   *
   * Takes the place of <code>pick</code>. Off to begin with, since it adds tiles to the project's atlas.
   */
  bool preserve = false;
  /// Hide the layers it reads rather than removing them
  bool keep = false;
  /// The choice has changed since the plan was counted
  bool stale = true;
  level::SquashResult plan;
  /// The same while <code>preserve</code> is on, and why it could not be counted if it was not
  level::MergeSummary merge;
  Status merge_status;

  /// The pick that says which layers are read
  [[nodiscard]] level::SquashPick reading() const { return preserve ? level::SquashPick::kTopVisible : pick; }
};

/// What a delete button removes
enum class DeleteKind : std::uint8_t
{
  kNone,
  kLayer,
  kSemantic,
  kMaterial,
  kSeason,
  kGraph,
  /// A portal, marker or path node (by entity)
  kObject,
  /// A tile property (index within tileset <code>owner</code>)
  kProperty,
  /// An auto-tiling terrain
  kTerrain,
  /// A height-step terrain
  kStepTerrain,
  /// A member level, which leaves its file on disk
  kLevelMember,
  /// A rule set of the project
  kRuleSet,
  /// A tile group (index within tileset <code>owner</code>)
  kTileGroup,
  /// A scatter profile of the project
  kScatterProfile,
  /// One object of scatter profile <code>owner</code>
  kScatterObject,
  /// A sprite sheet of the project
  kSpriteSheet,
  /// One sequence of sprite sheet <code>owner</code>
  kSpriteSequence,
  /// An animation set of the project
  kAnimationSet,
  /// One binding of animation set <code>owner</code>
  kAnimationBinding,
  kWeatherEffect,
  kWeatherPattern,
  kWeatherTier,
  /// A game object of the project
  kGameObject,
  /// Everything filed in a folder of game objects of kind <code>index</code>
  kGameObjectGroup,
  /// A soundfont (<code>file</code>), and its file if that is the project's own
  kSoundfont,
};

/// A delete waiting for confirmation (or, when confirmed, for the end of the frame)
struct PendingDelete
{
  DeleteKind kind = DeleteKind::kNone;
  std::size_t index = 0;
  std::size_t owner = 0;
  level::Entity entity = level::kNullEntity;
  /// e.g. "material 'snow'"
  FixedString<128> what;
  /// What else changes, e.g. "312 cells and 4 tiles use it; they become 'none'."
  FixedString<256> detail;
  /// The folder kGameObjectGroup empties, and whether in every level rather than the open one
  Text group;
  bool every_level = false;
  /// The soundfont, as the project stores it
  Path file;
  bool confirmed = false;
};

/**
 * @brief A row of the Layers panel picked up by a long press, to be dropped elsewhere in the list
 *
 * The press has to be held (kLayerLongPressSeconds) before the row comes loose, so a click still
 * only selects and a quick flick across the list never reorders it by accident -- reordering
 * clears the undo history, so it must be meant.
 */
struct LayerDrag
{
  /// The layer being carried; meaningful only while `active`
  std::size_t from = 0;
  bool active = false;
};

/// How long a Layers panel row is held before it can be dragged
inline constexpr float kLayerLongPressSeconds = 0.4F;

/// Which panels are open
struct Panels
{
  bool layers = true;
  bool tilesets = true;
  bool tile_meta = true;
  bool catalogs = true;
  bool generate = true;
  bool objects = true;
  bool minimap = true;
  bool log = true;
  bool style = false;
  bool demo = false;
  /// The tile adjacency rules window (the rule tiles and their allowed neighbors)
  bool adjacency = false;
  /// The pop-out neighbor editor
  bool neighbors = false;
  /// The tileset's tile groups: the folder tree, the chosen group and how one is made
  bool tile_groups = false;
  /// The project: its member levels, its tilesets and its rule sets
  bool project = true;
};

/**
 * @brief The UI layout kept between sessions (see layout.cpp)
 *
 * Where the windows are docked is ImGui's own state; which of them are open is the editor's
 * (<code>Panels</code> and the windows' own <code>open</code> flags), and ImGui does not save that.
 * Both go into one file, so a window closed in one session stays closed in the next.
 */
struct Layout
{
  /// Which windows were open when the layout was last read or written, one bit each; a change
  /// is what tells ImGui the layout needs writing, since it cannot see these flags itself
  std::uint32_t saved_windows = 0;
  /// View > Reset layout: dock the windows as on a first run and open the ones open by default
  bool reset = false;
};

/**
 * @brief What the tileset palette draws over its tiles
 *
 * Tile metadata is edited one tile at a time (or a selection at a time), so "which tiles have I not
 * given a material yet?" is otherwise a question answered by clicking through the atlas. Each
 * overlay is drawn over the tile at <code>opacity</code>, and a tile the overlay has nothing to say
 * about is marked as unassigned rather than left bare -- the point is that the gaps are obvious.
 *
 * The overlays enabled divide the tile into equal stripes, in the order of the fields below, so
 * several can be read at once.
 */
struct PaletteOverlay
{
  /// The tile's collision mask: its solid quadrants, and a ring when it carries any of the flags
  bool collision = false;
  /// The tile's semantic type, in that catalog entry's color
  bool semantic = false;
  /// The tile's material, in that catalog entry's color
  bool material = false;
  /// How strongly an overlay is drawn over the atlas, [0, 1]
  float opacity = 0.6F;

  [[nodiscard]] constexpr bool any() const { return collision or semantic or material; }
  [[nodiscard]] constexpr int count() const
  {
    return static_cast<int>(collision) + static_cast<int>(semantic) + static_cast<int>(material);
  }
};

/// What the modal file dialog is for
enum class FileAction : std::uint8_t
{
  kNone,
  /// A new project: the manifest is saved where the user puts it, and that folder is the root
  kNewProject,
  kOpenProject,
  kSaveProjectAs,
  kOpenLevel,
  kSaveLevel,
  /// A level file brought into the open project as a member (copied into levels/ by the save)
  kAddLevel,
  kLoadTileSet,
  kSaveTileSet,
  kAtlasImage,
  kSeedImage,
  /// An ambient track for a region (assets/audio), imported like an atlas
  kRegionTrack,
  /// What one event sounds like on a material (assets/audio), imported the same way
  kMaterialSound,
  /// What a weather effect sounds like while it falls (assets/audio), imported the same way
  kWeatherSound,
  /// A song or sound of the Songs window
  kOpenSong,
  kSaveSong,
  /// A MIDI file, to be made into a song
  kImportMidi,
  /// The soundfont the project's songs are played with
  kSoundfont,
  /// One to pick instruments from, which the project does not get
  kPickFromFont,
  /// Those that are picked, as a soundfont of their own
  kExportSoundfont,
  kLoadWfc,
  kSaveWfc,
  kLoadScatter,
  kSaveScatter,
  /// A gft sprite sheet brought into the project (sprites/)
  kLoadSpriteSheet,
  kSaveSpriteSheet,
  /// A gft animation file brought into the project (animation/)
  kLoadAnimation,
  kSaveAnimation,
  /// Game objects (objects/), from a file of them or a gft config that has some
  kLoadObjects,
  kSaveObjects,
  /// A sprite sheet's atlas image (assets/atlases), imported like a tileset's
  kSpriteAtlas,
  /// The image that says where on a sheet's sprites snow stays, imported like its atlas
  kSpriteSnowMask,
  kLoadPaths,
  kSavePaths,
  kExportPng,
  kExportMinimap,
  /// The selected layer as a PNG, one pixel per cell (what its overlay draws)
  kExportLayerImage,
  kSaveStyle,
  kLoadStyle,
};

/**
 * @brief A file chosen from outside the project, waiting for the user to say what to do with it
 *
 * Everything a project needs should live inside its folder, so the whole folder can be moved,
 * copied or committed as one thing. Choosing an atlas or a seed image from elsewhere therefore asks
 * first rather than storing the outside path quietly. <code>project::plan_copy</code> has already
 * worked out exactly what copying would do, so the prompt can say it before anything is written.
 *
 * A file already inside the tree never gets here: it is simply relativized.
 */
struct PendingImport
{
  /// What wanted the file; kNone when nothing is pending
  FileAction action = FileAction::kNone;
  /// What the user picked, as the dialog gave it
  Path source;
  /// Where a copy would land and what copying would do (see project::plan_copy)
  project::CopyPlan plan;
};

/// The most recently opened or saved levels (File > Open recent), newest first
struct RecentFiles
{
  /// How many paths are kept; the oldest falls off the list
  static constexpr std::size_t kCapacity = 10;
  Path paths[kCapacity];
  std::size_t count = 0;
  /// The list has been read from the user's config
  bool loaded = false;
};

/// State of the file dialog (ImGuiFileDialog; see editor/src/file_dialog.cpp)
struct FileDialog
{
  FileAction action = FileAction::kNone;
  /// Folder the dialog opens in (the last one used)
  Path directory = ".";
  /// Bookmarks have been loaded from the user's config
  bool places_loaded = false;
};

/// What the mouse is doing in the piano roll, from when a button goes down to when it is let go
enum class RollDrag : std::uint8_t
{
  kNone,
  /// Making a note, as long as it is dragged
  kDraw,
  kMove,
  /// By their ends
  kResize,
  /// Picking whatever is in a box
  kBox,
  kErase,
  /// How hard notes are struck, in the strip under them
  kVelocity,
  /// Where playing starts, on the ruler
  kSeek,
  /// Turning the steps of a pattern on or off
  kSteps,
  /// Moving a point of a curve, taking them out, or moving what is seen, in the lane under the notes
  kCurve,
  kCurveErase,
  kCurvePan,
  /// Moving what is seen, not the notes
  kPan,
};

/// How the piano roll is looked at and drawn in
struct PianoRoll
{
  /// The tick at its left edge, and the pitch at its top
  float left = 0.0F;
  float top = 84.0F;
  /// Pixels of a beat, and of a pitch
  float beat_width = 48.0F;
  float row_height = 12.0F;
  /// What notes are drawn on and moved by, in ticks
  std::int32_t grid = sound::kTicksPerBeat / 4;
  /// Of the next note drawn: those of the last one that was
  std::int32_t length = sound::kTicksPerBeat / 2;
  int velocity = 100;
  /// Keep the playhead in view
  bool follow = true;

  RollDrag drag = RollDrag::kNone;
  /// Where the drag began, and which end of the note taken hold of it goes by
  float drag_tick = 0.0F;
  float drag_pitch = 0.0F;
  std::int32_t grabbed = 0;
  /// Whether the mouse has gone far enough since for it to be a drag, and not a click
  bool dragged = false;
  /// The notes as they were then: whatever has been dragged so far is done to these
  std::span<audio::PickedNote> before;
  std::size_t before_count = 0;
  /// Which note was last heard while dragging, so that it is once
  int heard = -1;
  /// Whether a drag over the steps of a pattern turns them on or off
  bool step_on = false;

  /// Copied notes, beginning at 0
  std::span<audio::PickedNote> copied;
  std::size_t copied_count = 0;
  /// How far apart pasting it again and again puts it
  std::int32_t copied_length = 0;

  /// Where the notes were drawn when they last were, on the screen: from the first pixel of tick <code>left</code>
  float origin_x = 0.0F;
  float origin_y = 0.0F;
  /// The size of a step's square, when it was those that were drawn
  float step_width = 0.0F;
  float step_height = 0.0F;
};

/// The lane under the notes, with the curve of one parameter. It is as far along and as wide as the notes are.
struct CurveLane
{
  bool shown = false;
  /// Which parameter of which element
  std::size_t element = sound::kNoElement;
  std::size_t param = 0;
  /// Whether it is the second one that is drawn in, if there is one: what the game turns the first into
  bool second = false;
  /// The point that is being moved
  std::size_t grabbed = 0;
  /// Where it was when it was last drawn, on the screen: where the parameter is at the most it can be, and the least
  float origin_x = 0.0F;
  float top = 0.0F;
  float bottom = 0.0F;
};

/// The instrument graph's canvas
struct SongGraph
{
  /// Where the top left of the canvas is, in its units
  float x = -20.0F;
  float y = -20.0F;
  /// The element a wire is being drawn from, or whose place is being changed
  std::size_t wiring = sound::kNoElement;
  std::size_t moving = sound::kNoElement;
  /// Where that one was when it was taken hold of
  float from_x = 0.0F;
  float from_y = 0.0F;
  /// Where the canvas was when it was last drawn, on the screen
  float origin_x = 0.0F;
  float origin_y = 0.0F;
};

/// Something that replaces the open song, which waits for an answer if that has changes
enum class SongRequest : std::uint8_t
{
  kNone,
  kNewSong,
  kNewSound,
  kOpen,
  kImportMidi,
  kClose,
};

/**
 * @brief The Songs window: the song or sound that is open in it
 *
 * A sound is a song that plays once. Either is a document of its own, neither the level's nor in the project's
 * manifest: it has a file, changes that are unsaved, and undo steps, and it stays open whatever level is.
 */
struct SongWindow
{
  bool open = false;
  /// As of the last frame it was drawn, as the shortcuts go by it
  bool focused = false;
  /// Whether its notes were on screen then, for the keys that change them
  bool notes_shown = false;
  /// Whether there is one
  bool loaded = false;
  sound::Song song;
  /// Where it is kept, not relative to the project; empty until it has been saved
  Path path;
  audio::History history;
  /// It was changed since the last undo step. The step is made once whatever is changing it is let go.
  bool changed = false;
  FixedString<48> change;

  std::size_t scene = 0;
  /// Selected
  std::size_t element = 0;
  /// The last selected that plays notes, which are the ones shown
  std::size_t notes = 0;
  audio::NotePick pick;
  PianoRoll roll;
  CurveLane curve;
  SongGraph graph;
  /// A tick to start playing from
  std::int32_t cursor = 0;
  /// Of a sound, the one to play next, and whether that is another each time
  int variant = 0;
  bool each_in_turn = true;
  /// The name being typed for the selected element or scene
  Name name;
  /// Has the tab with the notes, or else the one with the wires, come to the front
  bool show_notes = false;
  bool show_wires = false;
  bool show_game = false;
  /// Whether the last of those was on screen as of the last frame
  bool game_shown = false;

  /// What the song goes by instead of a game, and whether it goes by its rules for its scenes. No part of it.
  sound::GameSignals signals = sound::default_game_signals();
  bool follow_rules = true;

  /// What was asked for, while there is something to be saved first
  SongRequest request = SongRequest::kNone;
  Path requested;
  /// What was last done, or why it was not
  FixedString<256> message;
};

/// The canvas that the steps of a dialogue are on
struct DialogueGraph
{
  /// Where the top left of the canvas is, in its units, and how many pixels one of those is
  float x = -40.0F;
  float y = -40.0F;
  float zoom = 1.0F;
  /// The step that a wire is being drawn from, and by which of its ways out
  std::size_t wiring = dialogue::kNone;
  std::size_t port = 0;
  /// The step whose place is being changed, and where it was when it was taken hold of
  std::size_t moving = dialogue::kNone;
  float from_x = 0.0F;
  float from_y = 0.0F;
  /// The step that the menu is of, or where on the canvas one that adds a step was opened
  std::size_t menu = dialogue::kNone;
  float menu_x = 0.0F;
  float menu_y = 0.0F;
  /// Where the canvas was when it was last drawn, on the screen
  float origin_x = 0.0F;
  float origin_y = 0.0F;
  float width = 0.0F;
  float height = 0.0F;
};

/// The dialogues, or the behaviors, that the project's folder for them has
struct DialogueFiles
{
  static constexpr std::size_t kCapacity = 256;
  std::span<Path> paths;
  std::size_t count = 0;
  /// The project they are of
  Path root;
  bool stale = true;
};

/**
 * @brief The Dialogues window: the dialogue that is open in it
 *
 * It is a document of its own, as a song is: it has a file, changes that are unsaved, and undo steps. It has a file
 * from the start, as a new one is made in the project under the name it is given.
 */
struct DialogueWindow
{
  bool open = false;
  /// As of the last frame it was drawn, as the shortcuts go by it
  bool focused = false;
  /// Whether there is one
  bool loaded = false;
  dialogue::Dialogue dialogue;
  /// What a file is read into first, so that one that is wrong leaves the open one alone
  dialogue::Dialogue beside;
  /// Where it is kept, not relative to the project
  Path path;
  dialogue::History history;
  /// It was changed since the last undo step. The step is made once whatever is changing it is let go.
  bool changed = false;
  FixedString<48> change;
  /// Selected
  std::size_t node = 0;
  DialogueGraph graph;
  /// A file to open, or nothing for closing the open one, while there is something to be saved first
  bool requested = false;
  Path request;
  /// Names being typed: of the selected step, of a fact, and of a file to make
  Name step_name;
  Name fact_name;
  std::size_t fact_named = dialogue::kNone;
  Name file_name;
  std::array<dialogue::Problem, 64> problems;
  std::size_t problem_count = 0;
  /// What was last done, or why it was not
  FixedString<256> message;
  DialogueFiles files;
};

/// The canvas that the steps of a behavior are on
struct BehaviorGraph
{
  /// Where the top left of the canvas is, in its units, and how many pixels one of those is
  float x = 0.0F;
  float y = 0.0F;
  float zoom = 1.0F;
  /// It is to show all there is once it is drawn, which is when it is known how large it is
  bool show_all = false;
  /// The step that a wire is being drawn from, and whether that is for what it is to be under
  std::size_t wiring = behavior::kNone;
  bool upwards = false;
  /// The step whose place is being changed, and where it was when it was taken hold of
  std::size_t moving = behavior::kNone;
  float from_x = 0.0F;
  float from_y = 0.0F;
  /// The step that the menu is of, or where on the canvas one that adds a step was opened
  std::size_t menu = behavior::kNone;
  float menu_x = 0.0F;
  float menu_y = 0.0F;
  /// Where the canvas was when it was last drawn, on the screen
  float origin_x = 0.0F;
  float origin_y = 0.0F;
  float width = 0.0F;
  float height = 0.0F;
};

/// What the dialogues of whoever has the open behavior know, for its steps to be about
struct BehaviorHints
{
  static constexpr std::size_t kCapacity = 256;
  /// Names of one kind, each of them once
  struct Names
  {
    std::span<Name> names;
    std::size_t count = 0;
    /// There are more than there is room for, so one that is not among them may be there all the same
    bool full = false;

    [[nodiscard]] std::span<const Name> all() const { return names.first(count); }
  };
  Names facts;
  Names steps;
  Names events;
  /// Whether anybody who has the behavior has a dialogue
  bool any = false;
};

/**
 * @brief The Behaviors window: the behavior that is open in it, which is a document as a dialogue is
 */
struct BehaviorWindow
{
  bool open = false;
  /// As of the last frame it was drawn, as the shortcuts go by it
  bool focused = false;
  /// Whether there is one
  bool loaded = false;
  behavior::Behavior behavior;
  /// What a file is read into first, so that one that is wrong leaves the open one alone
  behavior::Behavior beside;
  /// Where it is kept, not relative to the project
  Path path;
  behavior::History history;
  /// It was changed since the last undo step. The step is made once whatever is changing it is let go.
  bool changed = false;
  FixedString<48> change;
  /// Selected
  std::size_t node = 0;
  BehaviorGraph graph;
  BehaviorHints hints;
  /// A file to open while there is something to be saved first
  bool requested = false;
  Path request;
  /// Names being typed: of the selected step, of a fact, and of a file to make
  Name step_name;
  Name fact_name;
  std::size_t fact_named = behavior::kNone;
  Name file_name;
  std::array<behavior::Problem, 64> problems;
  std::size_t problem_count = 0;
  /// What was last done, or why it was not
  FixedString<256> message;
  DialogueFiles files;
};

/// The songs and sounds that the project's folders have
struct SongFiles
{
  static constexpr std::size_t kCapacity = 512;
  std::span<Path> paths;
  std::size_t count = 0;
  /// The project they are of
  Path root;
  bool stale = true;
};

/// The soundfonts that the project's folder for them has, whether or not it plays with them
struct SoundfontFiles
{
  struct Entry
  {
    /// Relative to the project
    Path path;
    std::size_t bytes = 0;
  };
  static constexpr std::size_t kCapacity = 32;
  std::array<Entry, kCapacity> entries;
  std::size_t count = 0;
  /// The project they are of
  Path root;
  bool stale = true;
};

/// The Soundfonts window, which makes small soundfonts of big ones
struct FontTool
{
  bool open = false;
  /// Whether there is a font to pick from, and why there is none if it would not be read
  bool loaded = false;
  FixedString<256> problem;
  audio::FontFile font;
  /// One for each of its instruments, not 0 if it is picked
  std::span<std::uint8_t> picked;
  /// The instruments by bank and program
  std::span<std::uint16_t> order;
  Name filter;
  /// Have the project play with what is exported
  bool use = false;

  /// What exporting comes to, worked out again once <code>stale</code>
  bool stale = true;
  std::size_t count = 0;
  std::size_t size = 0;

  /// The one that the keys play, and the last key that was
  std::size_t selected = audio::kNoPreset;
  int key = 60;
  /// A font of just that instrument, and of it only what that key plays
  memory::Arena tried;
  sound::Heap heap;
  sound::Soundfont sound;
  bool sounds = false;

  /// What was last done
  FixedString<256> message;
  /// An exported one that the project is to play with, once the job that wrote it is over
  Path to_use;
};

/// What is heard, and what it is played with
struct SoundPlayer
{
  audio::Output* output = nullptr;
  float volume = 0.8F;
  /// The loudest it has been, falling away
  float peak = 0.0F;
  /// For a note tried out, or a song that a slot of the level names
  sound::Song beside;
  /// What plays, if it is a file
  Path playing;
  /// Which of a sound's variants a slot's play button plays next
  int variant = 0;
  /// The one chosen from a slot's list
  Path chosen;

  sound::Heap heap;
  sound::Soundfont font;
  bool font_loaded = false;
  /// The one that is loaded, or that would not
  Path font_path;
  FixedString<256> font_problem;
  SoundfontFiles fonts;
  SongFiles files;
};

struct App
{
  MemoryConfig config;
  Memory memory;

  /// The open document and the spare one (loads go into the spare and are swapped in on success)
  level::Level* level = nullptr;
  level::Level* spare = nullptr;
  alignas(level::Level) unsigned char level_storage[2][sizeof(level::Level)];

  /// The open level's project, and its spare; swapped together with the document
  project::Project* project = nullptr;
  project::Project* spare_project = nullptr;
  alignas(project::Project) unsigned char project_storage[2][sizeof(project::Project)];

  /// The open level's file, and whether it has unsaved changes
  Path path;
  bool modified = false;

  /**
   * @brief The open project's manifest, and whether the project has unsaved changes
   *
   * Empty while the project is one synthesized around a bare level file, which is what opening a
   * level with no project beside it gives. The two dirty flags are separate because the two things
   * are saved separately: editing a tileset or a rule set is a change to the project, not to the
   * level that happens to be open.
   */
  Path project_path;
  bool project_modified = false;

  /// An asset chosen from outside the project, waiting on the copy-in prompt
  PendingImport pending_import;

  Assets assets;
  Overlays overlays;
  UndoStack undo;

  View view;
  Tool tool = Tool::kPaint;
  Brush brush;
  Paint paint;
  AutoTile auto_tile;
  std::size_t layer = 1;
  /// A Layers panel row being dragged to a new place in the stack
  LayerDrag layer_drag;
  std::size_t tileset = 0;
  /// Tile selected in the tileset panel (for metadata editing)
  level::TileIndex tile = 0;
  /// The tile the palette was last scrolled to, so that it is done once when another is selected and can be
  /// scrolled away from; empty to have it done again
  level::TileRef palette_shown = level::kEmptyTile;
  /// Tiles selected in the palette (batch metadata edits, WFC rules from the palette layout)
  TileSelection selection;
  /// What the batch metadata edit applies to the selected tiles
  level::TileEdit batch;
  /// What the split tool is working on -- see SplitTiles
  SplitTiles split;
  /// The Sprite sheets window, and the atlases it has decoded
  SpriteWindow sprite;
  SpriteMask sprite_mask;
  SpriteSplit sprite_split;
  BoxWindow box;
  std::array<SpriteAtlas, kResidentSpriteAtlases> sprite_atlases = {};
  /// The Object animations window
  AnimationWindow animation;
  /// The Game objects window, and the atlases what is placed is drawn from
  GameObjectWindow game_object;
  std::array<SpriteTexture, kSpriteTextures> sprite_textures = {};
  LookCache looks;
  /// The Weather window
  WeatherWindow weather;
  /// The Songs window, and what there is to hear
  SongWindow song;
  SoundPlayer sound;
  FontTool font_tool;
  /// The Dialogues window
  DialogueWindow dialogue;
  /// The Behaviors window
  BehaviorWindow behavior;
  VersionWindow version;
  /**
   * @brief The member Open project should open first, rather than the project's first member
   *
   * Set by a restore, which reopens the project it rewrote: the level that was open is what the user
   * was looking at, so it is what comes back if it still exists. Cleared once used.
   */
  Name reopen_level;
  /// The marker type being typed into the Objects panel, to add to the project's list
  Name new_marker_type;
  /// Which animation cycle, and which frame of it, the Tilesets panel's arrows move. The order a
  /// cycle runs in is not the order its frames sit in the atlas, and the palette can only offer
  /// the second, so the cycle is cut from the palette and then put in order one frame at a time.
  std::size_t animation_cycle = static_cast<std::size_t>(-1);
  std::size_t animation_frame = 0;
  /// A finished job asked for the atlases to be decoded again; done at the tail of finish_job,
  /// since starting a job needs the slot the finished one still holds
  bool reload_atlases_after_job = false;
  /// What Edit > Refresh semantics from tiles reads and writes
  SemanticDerive derive;
  /// What Edit > Refresh collision from tiles writes
  CollisionRefresh collision;
  /// What Edit > Squash tile layers reads, and how
  LayerSquash squash;
  /// The tile group the paint tool stamps, if one is chosen
  GroupSelection group;
  /// Name the next group taken from the palette selection gets
  FixedString<64> group_name;
  /// Folder the next group is filed under ('/'-separated; empty is the top level)
  FixedString<64> group_folder;
  /// Shift+G in the Tilesets panel: the New group prompt is up (the fields without the listing)
  bool new_group_prompt = false;
  /// The group of the open tileset the "Rename tile group" prompt is open for (a row's context menu
  /// opens it), or kNoGroup while it is closed
  level::GroupId group_renaming = level::kNoGroup;
  /// What that group is being renamed to; applied when asked for rather than per keystroke, since a
  /// rename rewrites the scatter objects naming the group and must not collide on the way
  Name group_rename;
  /// The "New folder" field of a group row's "Move to" menu
  Name group_new_folder;
  /// Selected object (portal, region, marker or path node)
  level::Entity entity = level::kNullEntity;
  /**
   * @brief The region track whose file the open dialog (and the copy prompt after it) will fill
   *
   * Remembered rather than passed along, because both outlive the frame whose row was clicked.
   */
  level::Entity track_target = level::kNullEntity;
  /// The material and the event whose sound they will fill, remembered for the same reason; kNoMaterial for none
  level::MaterialId sound_material = level::kNoMaterial;
  level::MaterialEvent sound_event = level::MaterialEvent::kCollisionHard;
  /// The region the Region tool's next rectangle redraws; kNullEntity makes a new region instead
  level::Entity region_redraw = level::kNullEntity;
  /**
   * @brief Whether the object properties window is up
   *
   * It shows whatever is selected (<code>entity</code>) rather than an object of its own, so one
   * window serves a marker, a portal, a region and a path node, and clicking down the Objects
   * panel's lists walks the properties along with it. A path node has no row in that panel at
   * all, so following the selection is also what keeps it reachable from the viewport.
   */
  bool properties_window = false;
  level::GraphId graph = 0;
  /// First node of an edge being drawn
  level::Entity edge_start = level::kNullEntity;
  /// Path preview: the route from this node to the selected one is highlighted
  level::Entity route_from = level::kNullEntity;

  Generators generators;
  /// Adjacency rules: the tile whose constraints and neighbors are being edited
  level::WfcTileId wfc_tile = 0;
  /// Adjacency rules: hovering a neighbor previews how the two tiles would line up
  bool wfc_preview = true;
  /// What the batch edit applies to the constraints of the selected rule tiles
  level::WfcTileEdit wfc_batch;
  /// Which kind of rules the rules window is editing (never kWfc while kWfcUi is off)
  RulesMode rules_mode = RulesMode::kAutoTile;
  /// Auto-tiling rules: the terrain being edited
  level::TerrainId terrain = 0;
  /// Auto-tiling rules: how a palette block is read -- which side of the nine-slice its inner
  /// corners are on, and which way they face; a block's shape cannot say either
  level::AutoTileArrangement terrain_layout;
  /// Height-step rules: the terrain being edited
  level::StepTerrainId step_terrain = 0;
  /// Height-step rules: how a 6x3 palette block is read (which nine-slice is on the left)
  level::StepOrder step_wide_order = level::StepOrder::kUpsFirst;
  /// Height-step rules: how a 3x6 palette block is read (gft's alternating rows, or one nine-slice
  /// over the other); the size alone cannot tell them apart
  level::StepArrangement step_tall = {level::StepLayout::kStacked, level::StepOrder::kUpsFirst};
  /// What the last auto-tiled stroke did
  AutoTileStatus auto_tile_status;

  render::ComposeOptions export_options;
  int minimap_size = 256;
  image::Image minimap;
  Texture minimap_texture;
  bool minimap_dirty = true;

  Panels panels;
  /// Where the windows are docked and which are open, kept between sessions
  Layout layout;
  /// What the tileset palette draws over its tiles (collision, semantic type, material)
  PaletteOverlay palette_overlay;
  /// The style as last loaded/saved/applied from a preset ("Revert" in the style editor)
  style::Profile style_reference;
  FileDialog dialog;
  RecentFiles recent;
  JobSlot job;
  JobMemory job_memory;
  PendingDelete pending_delete;
  /// Last error shown in a popup
  FixedString<512> error;
  bool show_error = false;

  /// Exit after this many frames (headless tests); 0 = run until closed
  std::size_t max_frames = 0;
  /// The main loop ends after the current frame
  bool exit = false;
  /// The unsaved-changes prompt is up
  /**
   * @brief What one scripted step records for the next one to check (see app.cpp's smoke())
   *
   * The steps run one per idle frame, with a job in between, so a step that wants to compare
   * against what things were before it has to leave the value somewhere.
   */
  struct SmokeCheck
  {
    std::size_t tilesets = 0;
    std::size_t semantics = 0;
    std::size_t materials = 0;
    std::size_t assets = 0;
    /// Ambient tracks a region held, for the step that checks deleting it took them with it
    std::size_t tracks = 0;
    /// The manifest that was open, for a step that checks a load did not change which project it is
    Path project_path;
    /// The level a step expects the next one to have switched to
    Name level_name;
    /// Where a step of the dialogue was before it is dragged
    float dialogue_x = 0.0F;
    /// The same of a step of the behavior, and of the one under it
    float behavior_x = 0.0F;
    float behavior_under_x = 0.0F;
  } smoke_check;

  /**
   * @brief The start-up prompt is up: open a recent project, or make one
   *
   * Set when the editor starts with nothing named on the command line, which is the one moment the
   * user has not yet said what they are working on. Dismissing it leaves the blank level the editor
   * has always started with, so the prompt is a shortcut and never a gate.
   */
  bool welcome = false;

  /// A menu or a dialog was up as of the last frame, so an Escape is for that (see app.cpp's shortcuts())
  bool popup_open = false;

  /// The sector size being typed in the Project panel, until the edit is done
  int sector_size_edit = 0;

  /**
   * @brief A finished save changed the level index, so the manifest has to be written
   *
   * Saving a level into the project tree is what makes it a member, and the index that records
   * which file holds which level lives only in the manifest. The save runs as a job, so the write
   * cannot happen while its result is being applied -- the job slot is still taken. finish_job
   * clears the slot and then acts on this.
   */
  bool save_manifest = false;

  bool confirm_exit = false;
  /**
   * @brief The member level a switch is waiting on, while the open one has unsaved changes
   *
   * <code>project::kNoLevel</code> when nothing is pending. Switching goes through the same prompt
   * quitting does, for the same reason: the open document is about to be replaced.
   */
  std::size_t switch_to = static_cast<std::size_t>(-1);
  /// Switch once the save in flight succeeds (as exit_after_save does for quitting)
  bool switch_after_save = false;
  /**
   * @brief A new level is waiting on the unsaved-changes prompt, in place of a member to switch to
   *
   * Starting a new level replaces the open document just as switching does, so it goes through the
   * same prompt; <code>new_settings</code> is what the New level dialog asked for.
   */
  bool new_after_save = false;
  level::Settings new_settings;
  /// Exit once the level save in progress (or about to be chosen in the save dialog) succeeds
  bool exit_after_save = false;
  /// Set by "Save and quit" while a place for the open song is being chosen: goes on with quitting once it has one
  bool exit_after_song = false;
  /// Whether the title says that the open song, dialogue or behavior has changes
  bool documents_in_title = false;
  /// Scripted smoke test: drives generators, undo, save/load and exports through the UI code paths
  bool smoke = false;
  int smoke_step = 0;
  /// The scripted session's marker, carried from the step that makes it to the one that checks it
  level::Entity smoke_marker = level::kNullEntity;
  /// What the scripted session noted before the split, to check the atlas and the tileset grew
  std::size_t smoke_tiles_before = 0;
  int smoke_atlas_height = 0;
  Path smoke_sprite_atlas;
  std::size_t smoke_split_opaque = 0;
  /// The tile layer the scripted session made a ground layer from
  std::size_t smoke_ground_source = 0;
  /// The lowest of the tile layers the scripted session squashes
  std::size_t smoke_squash_base = 0;
  /// Tiles the tileset had before the scripted session merged some
  std::size_t smoke_tile_count = 0;
  std::size_t frame_count = 0;
};

/// Reserves memory, creates an empty document; optionally opens <code>path</code>
Status initialize(App& app, const MemoryConfig& config, const char* path);

/// Releases everything (GPU textures; memory)
void shutdown(App& app);

/// Runs one frame of UI
void frame(App& app);

/// Shows an error popup (and logs it)
void report(App& app, const Status& status);

/**
 * @brief Asks to quit: exits right away if there are no unsaved changes (or <code>force</code>);
 *        otherwise shows the unsaved-changes prompt (Save / Don't save / Cancel)
 */
void request_exit(App& app, bool force = false);

/// Saves the level (asking where if it has no path yet), then exits if that succeeds
void save_and_exit(App& app);

/**
 * @brief Opens member level <code>index</code> of the open project in place of the open one
 *
 * Immediately when the open level has no unsaved changes; otherwise through the same prompt
 * quitting uses, since the open document is about to be replaced either way.
 */
void request_switch(App& app, std::size_t index);

/// Saves the level (asking where if it has no path yet), then switches if that succeeds
void save_and_switch(App& app);

/**
 * @brief Marks something that the levels of a project share as changed: a tileset, a rule set, a season or an entry
 * of a catalog
 *
 * The manifest is what holds them, so it has to be written. The open level is marked too: where there is no project
 * folder its file is what carries them, and saving that is then all there is to do.
 */
void shared_data_modified(App& app);

/// Marks every overlay (and the minimap) as needing an update
void invalidate_view(App& app);

/// Marks one layer's overlay (and the minimap) as needing an update
void invalidate_layer(App& app, std::size_t layer);

/**
 * @brief Starts a new empty level that shares nothing with the open one
 *
 * The project is emptied with it and the manifest is forgotten, so the next save cannot write the
 * empty project over the one on disk. A new level *in* the open project is request_new_level.
 */
void new_level(App& app, const level::Settings& settings);

/**
 * @brief What File > New does: a new member of the open project, or a bare level without one
 *
 * With a project open the project is kept and the level is saved into its levels/ folder at once,
 * so it is listed as a member. The open level's unsaved changes go through the same prompt
 * switching uses.
 */
void request_new_level(App& app, const level::Settings& settings);

/// Reloads every tileset's atlas image into a fresh asset arena (in parallel)
void reload_atlases(App& app);

/// Season name shown in the view
std::string_view view_season(const App& app);

/// Creates a small demo level: a code-generated atlas (written next to the working directory),
/// catalogs, two seasons, WFC rules and a generated terrain
void demo_level(App& app);

}  // namespace lvl::editor
