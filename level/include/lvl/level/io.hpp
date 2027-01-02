/**
 * @copyright 2026-present Brian Cairl
 *
 * @file io.hpp
 *
 * Saving/loading levels and their standalone parts (tilesets, WFC rules, path graphs) as JSON (the
 * human-readable source of truth) or binary (a compact translation of the same data). The format is
 * picked from the file extension: ".lvlb"/".bin" for binary, anything else is JSON.
 *
 * Level files are saved/loaded in parallel: each layer's data plane is encoded/decoded by a worker
 * with its own JSON and scratch arenas, while the rest of the document is handled on the calling
 * thread. In JSON, layers are written last, so the loader can find each layer's text and parse the
 * layers concurrently; in binary, each layer is a length-prefixed chunk.
 *
 * In JSON, catalog entries, tilesets and seasons are referenced by name (so standalone files can be
 * moved between levels); tile cells are numbers: -1 for empty, else <code>tileset * 65536 + tile</code>.
 */
#pragma once

// C++ Standard Library
#include <cstddef>

// LVL
#include "lvl/core/jobs.hpp"
#include "lvl/core/memory.hpp"
#include "lvl/core/status.hpp"
#include "lvl/level/level.hpp"
#include "lvl/project/game_objects.hpp"
#include "lvl/project/project.hpp"

namespace lvl::level
{

enum class FileFormat
{
  kJson,
  kBinary,
};

/**
 * @brief How much of what a level draws on is written into its own file
 *
 * A level references its project's catalogs, seasons, tilesets and rule sets by id, so a file has to
 * say which of them it carries.
 *
 * - <code>kStandalone</code> writes them all, so the file reads back on its own, into a project it
 *   fills in as it goes. This is what <code>//tools:lvl_convert</code> emits and what exporting a
 *   level writes, and it is the default: a file handed to someone else should work.
 * - <code>kProject</code> writes only what the level itself owns -- its settings, path graphs,
 *   objects and layers. The project's manifest carries the rest, so the file is smaller and a
 *   project's levels cannot drift apart. Loading one needs a project that already holds the shared
 *   data; its cells are read as the project ids they are.
 *
 * In binary the two are different file kinds (<code>binary::Kind::kLevel</code> and
 * <code>kProjectLevel</code>), so a reader knows which it has before decoding.
 */
enum class LevelScope
{
  kStandalone,
  kProject,
};

/**
 * @brief Where the cells of a level's layers, or of a sector's, are when it is saved as JSON
 *
 * - <code>kInline</code> is in the JSON, as an array of numbers for each layer.
 * - <code>kLinked</code> is in a binary file beside it (see <code>core/grid_blob.hpp</code>), which the JSON links
 *   to where it would have that array. A large level is a fraction of the size, and is read and written in a
 *   fraction of the time. The two files are one level: neither is any use without the other.
 * - <code>kDefault</code> is linked for what a project has, its member levels and their sectors, and inline for a
 *   standalone file, which has to be all there is to it.
 *
 * Loading takes either, layer by layer, and <code>//tools:lvl_convert --cells</code> makes the one into the other.
 */
enum class CellStorage
{
  kDefault,
  kInline,
  kLinked,
};

/// Format implied by <code>path</code>'s extension
FileFormat format_of(const char* path);

/// Per-thread memory for (de)serialization work
struct IoWorker
{
  /// Installed as the thread's JSON arena while the worker runs
  memory::Arena json;
  /// File buffers, encoded layer text/bytes
  memory::Arena scratch;
};

/// Where (de)serialization gets its working memory and reports progress
struct IoContext
{
  /// At least one worker; worker 0 is used by the calling thread
  IoWorker* workers = nullptr;
  std::size_t worker_count = 0;
  /**
   * @brief Optional arena for the buffers whose size follows the level's, not the worker count's
   *
   * A whole file's bytes when loading, and a layer's encoded text when saving. It is shared by the
   * workers but carved up only by the calling thread, so bump allocation stays single-threaded.
   * Worker 0's scratch is used when none is given, which caps a level at one worker's share.
   */
  memory::Arena* shared = nullptr;
  /// Optional
  jobs::Progress* progress = nullptr;
};

/**
 * @brief Saves a whole level
 *
 * The catalogs, seasons, tilesets and rule sets a level draws on belong to its
 * <code>project</code>, not to the level. <code>scope</code> says whether they are written into the
 * level's own file as well. <code>cells</code> is where the cells of a JSON file go.
 *
 * Whenever this fails or is cut short, what was at <code>path</code> before is still there and still opens: linked
 * cells go into a file that is named after them, never over the one that the JSON there links to, and the JSON is
 * replaced as a whole. Only then are the cells it had before removed, unless something else in the folder links to
 * them (<code>grid_blob::remove_unlinked</code>).
 */
Status save_level(
  const char* path,
  const project::Project& project,
  const Level& level,
  IoContext& ctx,
  LevelScope scope = LevelScope::kStandalone,
  CellStorage cells = CellStorage::kDefault);

/**
 * @brief Loads a whole level into <code>level</code> (which is reset first)
 *
 * Either scope is accepted: a file that carries the shared sections replaces the project's with
 * them, and one that does not leaves the project alone.
 *
 * On failure <code>level</code> holds a partial document, and <code>project</code> may hold
 * entries interned from the file; load into a spare of each and swap both on success.
 *
 * <code>carried</code>, when given, is set to the scope the file turned out to be written in --
 * <code>kStandalone</code> if it carried the shared sections and so replaced the project's, and
 * <code>kProject</code> if it left them alone. A caller that holds anything derived from those
 * sections, such as the editor's decoded atlases, has to know which happened.
 */
Status
load_level(const char* path, project::Project& project, Level& level, IoContext& ctx, LevelScope* carried = nullptr);

/// Name of the file a level's sectored export is opened through, in the export's folder
inline constexpr const char* kSectorIndexName = "index.json";

/// Side of a sector, in cells, when the user has not chosen one
inline constexpr int kDefaultSectorSize = 640;

/**
 * @brief Writes a level cut into square sectors, for a game that keeps only some of it in memory
 *
 * This is an export, not another way to save a level: nothing here is ever read back into the
 * editor, whose document always holds the whole level. <code>directory</code> (made if it is not
 * there) gets one file per sector, <code>&lt;column&gt;_&lt;row&gt;.json</code>, and
 * <code>kSectorIndexName</code>, which holds everything that is not a cell: the settings, objects
 * and path graphs exactly as a project-scope level file has them, and the header of every layer.
 *
 * Only what a game reads is written -- the visible tile layers, the collision and height-level layers
 * whether visible or not, and then what the game's weather starts from: the first layer of each kind
 * of starting moisture that says anything, in whole steps of <code>kMoistureSteps</code>, and last of
 * all the first heightmap, in whole steps over the range its header gives. A sector's layers name theirs by position in
 * the index and hold their cells as runs, <code>[value, count, value, count, ...]</code> in row order, with a layer
 * that is empty over the whole sector left out. Runs are what make this bearable for a large level: a terraced map is
 * mostly long stretches of one tile. Linked, as they are unless <code>cells</code> says otherwise, they are in
 * <code>&lt;column&gt;_&lt;row&gt;.grid</code>, and <code>"runs"</code> is where in that. Each tile layer's header also
 * lists the distinct cells it holds anywhere (its "palette"), so a reader knows every tile a layer can ever show it
 * before it has read a single sector.
 *
 * A level whose size is not a multiple of <code>sector_size</code> has narrower sectors in its last
 * column and row; each says its own size.
 *
 * The old index is removed before anything is written and the new one is written last, so an export
 * that was interrupted has no index rather than one describing a mixture of two levels. Sector files
 * a smaller level no longer has are removed.
 */
Status save_sectors(
  const char* directory,
  const project::Project& project,
  const Level& level,
  int sector_size,
  IoContext& ctx,
  CellStorage cells = CellStorage::kDefault);

/// Saves tileset <code>id</code> (with the project catalog entries it references)
Status save_tileset(const char* path, const project::Project& project, TileSetId id, IoContext& ctx);

/// Loads a tileset file and appends it to <code>level</code> (interning its catalog entries into
/// <code>project</code>)
Status load_tileset(const char* path, project::Project& project, IoContext& ctx, TileSetId& id);

/// Saves rule set <code>index</code> (WFC, auto-tiling and height steps together)
Status save_wfc_rules(const char* path, const project::Project& project, std::size_t index, IoContext& ctx);

/**
 * @brief Reads a rule-set file into the project, and says which set it landed in
 *
 * The file names the set it holds, so it replaces the project's set of that name or becomes a new
 * one -- reading the same file twice does not leave two. Its tilesets must already be in the
 * project, by name.
 */
Status load_wfc_rules(const char* path, project::Project& project, IoContext& ctx, std::size_t& index);

/// Saves scatter profile <code>index</code> (with the catalog entry its ground type names)
Status save_scatter(const char* path, const project::Project& project, std::size_t index, IoContext& ctx);

/**
 * @brief Reads a scatter-profile file into the project, and says which profile it landed in
 *
 * The file names the profile it holds, so it replaces the project's profile of that name or becomes
 * a new one -- reading the same file twice does not leave two. Its objects name their tileset and
 * group rather than indexing them, so the file needs no tileset to be in the project already; an
 * object naming one that is not there is kept as written and shows as dangling.
 */
Status load_scatter(const char* path, project::Project& project, IoContext& ctx, std::size_t& index);

/**
 * @brief Saves sprite sheet <code>index</code> in gft's own sprite format
 *
 * Unlike every other part of a project this is not an lvl format: it is the file gft already reads,
 * carrying no "format" or "version" key, so what lvl writes is what a person would have written by
 * hand. There is therefore no binary counterpart -- gft reads only JSON.
 */
Status save_sprite_sheet(const char* path, const project::Project& project, std::size_t index, IoContext& ctx);

/**
 * @brief Reads a gft sprite sheet into the project, and says which sheet it landed in
 *
 * The format has no name field, so the sheet is named after its file: reading the same file twice
 * replaces the sheet rather than leaving two.
 */
Status load_sprite_sheet(const char* path, project::Project& project, IoContext& ctx, std::size_t& index);

/// Saves animation set <code>index</code> in gft's own animation format (see save_sprite_sheet)
Status save_animation_set(const char* path, const project::Project& project, std::size_t index, IoContext& ctx);

/**
 * @brief Reads a gft animation file into the project, and says which set it landed in
 *
 * Whether it holds an object's actions or a static object's activity states follows from its own
 * keys, since the two shapes differ in depth. A binding naming an action or direction this build of
 * lvl does not know is kept as the file had it rather than dropped.
 */
Status load_animation_set(const char* path, project::Project& project, IoContext& ctx, std::size_t& index);

/**
 * @brief Saves the project's game objects in the shape gft's own config has them (see game_object.hpp)
 *
 * gft's format, as a sprite sheet is: no "format" key, and JSON only.
 */
Status save_game_objects(const char* path, const project::Project& project, IoContext& ctx);

/**
 * @brief Reads game objects into the project: a file of its own, or any gft config that has some
 *
 * One of a name and kind the project already has replaces it, so reading a file twice leaves one of
 * each, and the project is untouched if anything in the file is wrong. What a thing says that lvl
 * does not know is kept, and so is a reference that names nothing.
 */
Status
load_game_objects(const char* path, project::Project& project, IoContext& ctx, project::GameObjectImport& imported);

/// Saves the level's path graphs (graphs, nodes and edges)
Status save_paths(const char* path, const Level& level, IoContext& ctx);

/// Replaces the level's path graphs with a file's
Status load_paths(const char* path, Level& level, IoContext& ctx);

}  // namespace lvl::level
