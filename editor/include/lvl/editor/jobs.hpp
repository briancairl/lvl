/**
 * @copyright 2026-present Brian Cairl
 *
 * @file jobs.hpp
 *
 * The editor's background jobs. Each runs off the UI thread (in parallel internally where it
 * helps) while a modal progress dialog blocks editing, so it may read the document without locks.
 * Results are applied to the document on the UI thread once the job is done (see app.cpp).
 *
 * Every job gets its working memory from the jobs arena, split per worker when the job starts and
 * reclaimed wholesale when it has been applied.
 */
#pragma once

// C++ Standard Library
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <variant>

// LVL
#include "lvl/audio/font_file.hpp"
#include "lvl/core/fixed_string.hpp"
#include "lvl/core/image.hpp"
#include "lvl/core/jobs.hpp"
#include "lvl/core/memory.hpp"
#include "lvl/core/status.hpp"
#include "lvl/level/accumulation.hpp"
#include "lvl/level/io.hpp"
#include "lvl/level/level.hpp"
#include "lvl/level/merge.hpp"
#include "lvl/level/sprite_ground.hpp"
#include "lvl/procgen/noise.hpp"
#include "lvl/procgen/watershed.hpp"
#include "lvl/procgen/wfc.hpp"
#include "lvl/project/project.hpp"
#include "lvl/render/compose.hpp"
#include "lvl/vcs/git.hpp"

namespace lvl::editor
{

inline constexpr std::size_t kMaxWorkers = 8;
inline constexpr std::size_t kMaxJobTileSets = 64;
/// Member levels one job can work through; the project's own limit is project::kMaxLevels
inline constexpr std::size_t kMaxJobLevels = 256;

/// Memory for one job: per-worker arenas (for level I/O) plus one general arena
struct JobMemory
{
  std::array<level::IoWorker, kMaxWorkers> workers;
  std::size_t worker_count = 0;
  memory::Arena general;

  /**
   * @brief An IoContext over this memory, with the general arena shared by the workers
   *
   * Level I/O and the general arena's other users (atlas decoding, generator results) are separate
   * phases of a job, never concurrent: a load decodes atlases only once the level is in, and
   * load_atlases clears the arena first.
   */
  [[nodiscard]] level::IoContext context(jobs::Progress* progress)
  {
    return level::IoContext{
      .workers = workers.data(), .worker_count = worker_count, .shared = &general, .progress = progress};
  }
};

/// Splits <code>arena</code> (cleared first) into a JobMemory
void partition(memory::Arena& arena, JobMemory& out);

/// Decoded atlas images for a set of tilesets
struct AtlasImages
{
  std::array<image::Image, kMaxJobTileSets> images = {};
  std::array<Status, kMaxJobTileSets> status = {};
  std::size_t count = 0;
};

/// Decodes every tileset's atlas into <code>dest</code> (in parallel); missing images are reported per tileset
void load_atlases(
  const project::Project& project,
  memory::Arena& dest,
  JobMemory& memory,
  AtlasImages& out,
  jobs::Progress* progress);

struct SaveLevelJob
{
  const project::Project* project = nullptr;
  const level::Level* level = nullptr;
  Path path;
  /**
   * @brief How much of what the level draws on goes into the file
   *
   * A member of a project on disk is written in project scope, so the manifest stays the one
   * authority for the catalogs, seasons, tilesets and rules its cells name and the project's levels
   * cannot drift apart. A level with no project folder is written standalone, which is what a level
   * file has always been and what a file handed to someone else has to be.
   */
  level::LevelScope scope = level::LevelScope::kStandalone;
  /// Where its cells go: for a member of a project, a file of their own beside it
  level::CellStorage cells = level::CellStorage::kDefault;
  JobMemory* memory = nullptr;
  Status result;
  /**
   * @brief How the sectored export went, and where its index is
   *
   * Only made for a member of a project that has a <code>sector_size</code>, and only once the level
   * itself is safely written. It is a separate outcome because it is a separate thing: a failed
   * export has not lost any work, so it must not make the save read as having failed.
   */
  Status sectors_result;
  Path sectors;

  void run(jobs::Progress& progress);
};

struct LoadLevelJob
{
  /// Interned into: the spare project, or the open one when switching within a project
  project::Project* project = nullptr;
  /// Loaded into (the spare document)
  level::Level* level = nullptr;
  /// Atlases decoded into (the spare asset arena); unused when keep_project is set
  memory::Arena* assets = nullptr;
  Path path;
  /**
   * @brief The project is already the right one, so <code>finish_job</code> must not swap it
   *
   * Set when switching to another member of the open project, when opening a project (whose
   * manifest has already been read into the live project), and when opening a level file that was
   * found inside a project's folder. The file is a member in each case, so it carries none of the
   * shared sections and the project it is read into is left as it is.
   */
  bool keep_project = false;
  /**
   * @brief Decode the tilesets' atlases as part of the load
   *
   * Off for a switch within a project, where the tilesets are the same objects they were: not
   * re-decoding the atlases on every switch is most of the point of the project owning them. On
   * when opening a level or a project, where they are new.
   *
   * It is only what the caller expects, though: a file in the tree may still turn out to carry its
   * own shared sections (one recorded as a member by "Add a level...", say), and loading it
   * replaces the project's tilesets whatever the caller assumed. <code>carried</code> is what
   * really happened, and the run decodes on either.
   */
  bool decode_atlases = true;
  JobMemory* memory = nullptr;
  AtlasImages atlases;
  /// The scope the file turned out to be written in; kStandalone means it replaced the tilesets
  level::LevelScope carried = level::LevelScope::kProject;
  Status result;

  void run(jobs::Progress& progress);
};

/**
 * @brief Rebuilds the project's index by reading every member level
 *
 * What the index says about a level is only as fresh as the last time this editor saved it, so a
 * project whose files have been changed elsewhere -- by a merge, or by another editor -- needs them
 * read again. Each member is loaded in turn and then thrown away, since all that is wanted is its
 * grid size and its portal and marker names: only one level is ever resident, and that stays true
 * here. Reading the whole level to learn so little is wasteful, and a cheaper "headers only" read
 * is possible in both formats -- the loaders already parse everything but the cells as their first
 * step -- but it would be new I/O surface, so it is left for when a rescan is slow enough to matter.
 *
 * The results are a flat <code>LevelObjects</code>-shaped span per member, which
 * <code>finish_job</code> writes into the project on the UI thread. The open project is read, never
 * written, while the job runs.
 *
 * It reads each member with a plain <code>load_level</code> into the <b>spare</b> document and
 * project -- the staging pair a load already uses -- rather than carving a document out of the job
 * arena. They are the right size by construction, which a fraction of the job arena is not: a level
 * that fits a document arena would not be guaranteed to fit, and exhausting an arena is an assert,
 * not a <code>Status</code>. Only one job runs at a time, so nothing else is staging into them.
 */
struct RescanProjectJob
{
  const project::Project* project = nullptr;
  /// The spare document and project, which each member is read into in turn and then reset
  level::Level* scratch = nullptr;
  project::Project* scratch_project = nullptr;
  JobMemory* memory = nullptr;
  /// One per member, in index order: what that level turned out to hold
  struct Member
  {
    level::Extents extents = {0, 0};
    std::uint32_t portals_begin = 0;
    std::uint32_t portal_count = 0;
    std::uint32_t markers_begin = 0;
    std::uint32_t marker_count = 0;
    bool read = false;
  };
  std::array<Member, kMaxJobLevels> members = {};
  std::size_t member_count = 0;
  /// The names the spans point into, in the job's general arena
  Name* names = nullptr;
  std::size_t name_count = 0;
  /// How many members could not be read, and the first reason why
  std::size_t failed = 0;
  Status result;

  void run(jobs::Progress& progress);
};

/**
 * @brief Renumbers the catalogs of every member level, so the retired entries can be dropped
 *
 * The one thing that moves a catalog id (see project::plan_compaction). Every member but the open
 * one is loaded, rewritten and saved here, through the spare document and project for the same
 * reason as the rescan above; the open one is done on the UI thread, because it is the document and
 * a job may not touch it. If a member cannot be read or written the job stops and says which, and
 * the entries are not dropped -- so the ids on disk and the ids in the project still agree.
 *
 * A member is written back in <b>project scope</b>, whatever it was read in: the plan is the
 * project's, so the cells come out holding the project's new ids, and a file that carried its own
 * copy of the catalogs would be left naming the old ones beside them. The manifest is the authority
 * for a member, which is what kProject is for.
 */
struct CompactCatalogsJob
{
  const project::Project* project = nullptr;
  /**
   * @brief Where every catalog entry goes, built by the job from the project's retired flags
   *
   * In the job rather than passed in, because the same plan has to rewrite the members here and the
   * open level in <code>finish_job</code>, and a plan built on the UI thread would have to live
   * somewhere until then -- the frame arena is cleared every frame. Its vectors come from the job's
   * general arena, which outlives the job itself; the object is placement-new'd into
   * <code>plan_storage</code> and never destroyed, since the arena is reclaimed wholesale.
   */
  project::CatalogPlan* plan = nullptr;
  alignas(project::CatalogPlan) unsigned char plan_storage[sizeof(project::CatalogPlan)] = {};
  /// Skipped, because it is the resident document: the UI thread applies the plan to it
  Name skip;
  /// The spare document and project, as the rescan uses them
  level::Level* scratch = nullptr;
  project::Project* scratch_project = nullptr;
  JobMemory* memory = nullptr;
  /// How many members were rewritten, and where it stopped if it did
  std::size_t rewritten = 0;
  Path stopped_on;
  Status result;

  void run(jobs::Progress& progress);
};

/**
 * @brief Exports every member level in sectors, for when the project has just been set to
 *
 * Saving a level exports it, so this is only for the levels that were saved before: turning sectors
 * on, or choosing another size, leaves all of them behind at once. Each member is read from its file
 * into the spare document, the open one included -- so what is exported is always what is saved, and
 * edits the user has not saved wait for the save as they would anyway.
 */
struct ExportSectorsJob
{
  const project::Project* project = nullptr;
  /// The spare document and project, as the rescan uses them
  level::Level* scratch = nullptr;
  project::Project* scratch_project = nullptr;
  JobMemory* memory = nullptr;
  /// Each member's index, in the order the project lists them; empty where it could not be exported
  std::array<Path, kMaxJobLevels> sectors = {};
  std::size_t member_count = 0;
  std::size_t failed = 0;
  /// The first failure
  Status result;

  void run(jobs::Progress& progress);
};

struct ReloadAtlasesJob
{
  /// Holds the tilesets whose atlases are decoded
  const project::Project* project = nullptr;
  memory::Arena* assets = nullptr;
  JobMemory* memory = nullptr;
  AtlasImages atlases;

  void run(jobs::Progress& progress);
};

struct ExportJob
{
  const project::Project* project = nullptr;
  const level::Level* level = nullptr;
  render::Atlases atlases;
  render::ComposeOptions options;
  /// Mini-preview instead of the full map
  bool minimap = false;
  /**
   * @brief One layer, one pixel per cell, instead of the map
   *
   * <code>project::kNoLevel</code> when the whole map is wanted. One pixel per cell is cheap enough
   * that this could be done on the UI thread, but it goes through the same job as the other exports
   * so that one path reports progress, errors and the modal.
   */
  std::size_t layer = static_cast<std::size_t>(-1);
  int max_size = 256;
  Path path;
  JobMemory* memory = nullptr;
  Status result;

  void run(jobs::Progress& progress);
};

struct HeightmapJob
{
  procgen::HeightmapParams params;
  std::uint64_t seed = 1;
  level::Extents extents;
  Path seed_image;
  JobMemory* memory = nullptr;
  /// Result (in the job's general arena)
  level::Grid<float> height;
  Status result;

  void run(jobs::Progress& progress);
};

struct WatershedJob
{
  procgen::WatershedParams params;
  std::uint64_t seed = 1;
  /// Inputs copied in, results written back by the UI thread (in the job's general arena)
  level::Grid<float> height;
  level::Grid<float> water;
  level::Grid<std::uint16_t> semantic;
  bool semantics = false;
  std::uint16_t river_id = 0;
  std::uint16_t lake_id = 0;
  std::uint16_t tunnel_id = 0;
  JobMemory* memory = nullptr;
  procgen::WatershedResult summary;

  void run(jobs::Progress& progress);
};

struct WfcJob
{
  /// Holds the adjacency rules the solver works to
  const project::Project* project = nullptr;
  /// Which of the project's rule sets, taken from the open level when the job is prepared
  std::size_t rules = 0;
  procgen::WfcConstraints constraints;
  procgen::WfcParams params;
  /// Target layer's tiles (copied in; written back by the UI thread)
  level::Grid<level::TileRef> tiles;
  std::size_t layer = 0;
  JobMemory* memory = nullptr;
  procgen::WfcResult result;

  void run(jobs::Progress& progress);
};

/// The (at most one) running job
/**
 * @brief Writes a new atlas with the masked pixels of some tiles moved into tiles of their own
 *
 * The ground part of a tile cannot be told from the rest of it by anything but the eye, so the
 * mask comes from the editor (App::split). What this does is mechanical: for each tile that has
 * any masked pixel, take a fresh tile at the end of the atlas, move the masked pixels into it and
 * clear them where they were, then report which index each one got so the caller can point the
 * tile at it (TileInfo::beneath_tile).
 *
 * The new tiles are whole rows APPENDED below the last one. A tile's index is its place in the
 * slicing grid, so appending moves no existing tile: every level that already names them keeps
 * naming the same art. That is the whole reason the ground goes into the same atlas rather than a
 * tileset of its own.
 *
 * It is a job because the atlas is sized by the user's art -- a copy of a few thousand by a few
 * thousand pixels, plus what the PNG encoder wants -- which is more than the UI thread should
 * carve up or stall on.
 */
struct SplitTilesJob
{
  /// The atlas as the editor currently holds it decoded
  image::Image source;
  level::SliceParams slice;
  /// The tiles to split, and one byte per pixel of each (non-zero = ground), tile by tile
  const level::TileIndex* tiles = nullptr;
  const std::uint8_t* mask = nullptr;
  std::size_t tile_count = 0;
  /// Where the new atlas is written
  Path path;
  JobMemory* memory = nullptr;
  /// Per entry of <code>tiles</code>, the index its ground part got, or level::kNoTileIndex for a
  /// tile the mask left untouched (in the job's general arena)
  level::TileIndex* created = nullptr;
  /// Size of the atlas written, which is what the tileset must be re-sliced for
  int image_width = 0;
  int image_height = 0;
  /// How many tiles were actually split
  std::size_t split_count = 0;
  Status result;

  void run(jobs::Progress& progress);
};

/**
 * @brief Writes the atlas with the masks painted for some tiles in it (<code>level::draw_accumulation_masks</code>)
 *
 * The tileset is only read. It is given the masks when the result is applied, so an atlas that could not be
 * written leaves everything as it was.
 */
struct AccumulationMasksJob
{
  const level::TileSet* tileset = nullptr;
  /// The atlas as the editor holds it decoded
  image::Image source;
  /// The tiles, and how much snow stays at each pixel of each, tile by tile
  const level::TileIndex* tiles = nullptr;
  const std::uint8_t* amounts = nullptr;
  std::size_t tile_count = 0;
  /// Where the atlas is written
  Path path;
  JobMemory* memory = nullptr;
  /// Set by <code>run</code>, in the job's general arena
  level::AccumulationMasks masks;
  Status result;

  void run(jobs::Progress& progress);
};

/// Writes the mask for the snow on a sprite sheet: an image as big as its atlas, of how much stays at each pixel
struct SpriteMaskJob
{
  const std::uint8_t* amounts = nullptr;
  int width = 0;
  int height = 0;
  Path path;
  JobMemory* memory = nullptr;
  Status result;

  void run(jobs::Progress& progress);
};

/**
 * @brief Writes the atlas of a sprite sheet with the painted ground moved to the bottom of it
 *
 * What <code>SplitTilesJob</code> is for tiles (<code>level::plan_sprite_ground</code>), and with it the mask for the
 * snow on the sheet, if it has one, which has to stay as big as the atlas. The sheet is only read: it is changed when
 * the result is applied, so an atlas that could not be written leaves it as it was.
 */
struct SplitSpritesJob
{
  const level::SpriteSheet* sheet = nullptr;
  /// The atlas there is. Read again here, as the decoded ones make room for each other while the map is drawn
  Path source;
  /// A byte for each pixel of an atlas this big, not 0 where there is ground
  const std::uint8_t* mask = nullptr;
  int width = 0;
  int height = 0;
  /// Where the atlas is written
  Path path;
  /// The mask for snow there is, and where the new one goes; both empty for none
  Path snow_source;
  Path snow_path;
  JobMemory* memory = nullptr;
  /// Set by <code>run</code>, in the job's general arena
  std::optional<level::SpriteGroundPlan> plan;
  Status result;

  void run(jobs::Progress& progress);
};

/**
 * @brief Draws the tiles that squashing layers without changing the map's look needs
 *
 * What is behind the squash dialog's "Preserve the look" (see <code>level::plan_merge</code>). The
 * atlas with the new tiles is written to <code>path</code>; one that needs none is not written.
 * The level and the project are only read. The squash itself is done when the result is applied, so an
 * atlas that could not be written leaves everything as it was.
 */
struct MergeTilesJob
{
  const project::Project* project = nullptr;
  const level::Level* level = nullptr;
  /// The atlases as the editor holds them decoded, by tileset
  const image::Image* atlases = nullptr;
  std::size_t atlas_count = 0;
  /// The layers to squash (in the job's general arena)
  const std::size_t* layers = nullptr;
  std::size_t layer_count = 0;
  /// Hide those layers rather than removing them
  bool keep = false;
  /// Where the grown atlas goes, by the tileset it would belong to (in the job's general arena)
  const Path* paths = nullptr;
  JobMemory* memory = nullptr;
  /// Set by <code>run</code>, in the job's general arena
  std::optional<level::MergePlan> plan;
  std::optional<level::MergedTiles> tiles;
  Status result;

  void run(jobs::Progress& progress);
};

/**
 * @brief Writes a soundfont of the instruments that are picked from another
 *
 * A job as the other may be far bigger than lvl's memory is, and is read from its file as it goes.
 */
struct ExportFontJob
{
  const audio::FontFile* font = nullptr;
  /// One for each of its presets
  std::span<const std::uint8_t> picked;
  Path path;
  JobMemory* memory = nullptr;
  /// How many of them it came to, and how big the file is
  std::size_t presets = 0;
  std::size_t size = 0;
  Status result;

  void run(jobs::Progress& progress);
};

/// What a GitJob does to the project's repository
enum class GitOperation : std::uint8_t
{
  kInit,
  kCommit,
  kPush,
  kAddRemote,
  kRestore,
};

/**
 * @brief One change to the project's version history (see vcs/git.hpp)
 *
 * A job, unlike reading the history, because these can take a while for reasons that have nothing
 * to do with the project's size: a push waits on the network, a commit runs the user's hooks. The
 * progress dialog's Cancel ends git and anything it started. The project folder is the job's input,
 * not the document, so this reads nothing the UI thread could be changing.
 */
struct GitJob
{
  GitOperation operation = GitOperation::kCommit;
  /// The project folder
  Path root;
  /// kCommit: what changed
  FixedString<2048> message;
  /// kInit: leave artifacts/ out of the history
  bool ignore_artifacts = true;
  /// kAddRemote: the remote to add; kPush: where to push a branch that has no upstream yet
  Name remote;
  Path url;
  /// kPush: the branch's state when the push was asked for (its arrays are not used)
  vcs::Snapshot state;
  /// kRestore: the version to put the project's files back to
  FixedString<41> hash;
  JobMemory* memory = nullptr;
  Status result;
  /// What git said was done, for the log
  FixedString<512> summary;

  void run(jobs::Progress& progress);
};

using JobSlot = std::variant<
  std::monostate,
  jobs::Background<SaveLevelJob>,
  jobs::Background<LoadLevelJob>,
  jobs::Background<ReloadAtlasesJob>,
  jobs::Background<ExportJob>,
  jobs::Background<HeightmapJob>,
  jobs::Background<WatershedJob>,
  jobs::Background<WfcJob>,
  jobs::Background<RescanProjectJob>,
  jobs::Background<CompactCatalogsJob>,
  jobs::Background<ExportSectorsJob>,
  jobs::Background<SplitTilesJob>,
  jobs::Background<AccumulationMasksJob>,
  jobs::Background<SpriteMaskJob>,
  jobs::Background<SplitSpritesJob>,
  jobs::Background<MergeTilesJob>,
  jobs::Background<ExportFontJob>,
  jobs::Background<GitJob>>;

}  // namespace lvl::editor
