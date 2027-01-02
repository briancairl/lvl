/**
 * @copyright 2026-present Brian Cairl
 *
 * @file internal.hpp
 *
 * Declarations shared by the editor's UI translation units.
 */
#pragma once

// C++ Standard Library
#include <limits>
#include <string_view>
#include <utility>

// Dear ImGui
#include <imgui.h>

// LVL
#include "lvl/core/format.hpp"
#include "lvl/editor/app.hpp"
#include "lvl/level/objects.hpp"
#include "lvl/project/project.hpp"

namespace lvl::editor
{

/**
 * @brief Whether the wave-function-collapse features are offered in the UI
 *
 * WFC is held back while how it works is being reconsidered, so nothing in the UI reaches it: the
 * Generate panel's WFC tab, the adjacency rules window's WFC tab and the pop-out neighbor editor
 * are not drawn, and the Auto tool paints only with an auto-tiling terrain rather than falling back
 * to scoring the adjacencies. Everything behind them -- level::WfcRules, procgen::solve, the rules
 * file that carries the adjacencies beside the terrains, and the tests over all of it -- is
 * untouched, so turning this back on is the one edit it takes.
 *
 * It is a plain <code>bool</code> rather than a preprocessor switch so that the code it guards goes
 * on being compiled.
 */
inline constexpr bool kWfcUi = false;

/// True while a background job runs. Jobs read the document without locks, so panels that could
/// write to it (even unchanged values) must not run their bodies then.
inline bool busy(const App& app) { return !std::holds_alternative<std::monostate>(app.job); }

/// Ends a panel early while busy (keeps its window, so the dock layout doesn't change); returns true if so
inline bool skip_while_busy(const App& app)
{
  if (!busy(app))
  {
    return false;
  }
  ImGui::TextDisabled("Working...");
  ImGui::End();
  return true;
}

/**
 * @brief The rule set the open level auto-tiles with
 *
 * The one its <code>rules</code> names, or the project's first (see
 * <code>project::rules_of</code>). Non-const from a const <code>App&</code> because the App holds
 * the project by pointer, as every other panel reaches it.
 */
[[nodiscard]] inline project::RuleSet& rule_set(const App& app)
{
  return app.project->rules[project::rules_of(*app.project, *app.level)];
}

/**
 * @brief Whether <code>portal</code>'s destination can be followed
 *
 * The project's index answers for a sibling level without loading it. A destination that is this
 * level is answered from the live registry instead, because the index is only as fresh as the last
 * save and a portal made this session is not in it yet. With neither a level nor a portal it is only
 * arrived at, which is nothing to fix. With a level and no portal it leads nowhere, whatever it looks like.
 */
[[nodiscard]] inline project::LinkState portal_link_of(const App& app, const level::Portal& portal)
{
  const bool self = portal.target_level.empty() or portal.target_level == app.level->settings.name;
  if (portal.target_portal.empty())
  {
    if (portal.target_level.empty())
    {
      return project::LinkState::kSelf;
    }
    return self ? project::LinkState::kNoPortal : project::portal_link(*app.project, portal.target_level.view(), {});
  }
  if (self)
  {
    return (level::find_portal(app.level->registry, portal.target_portal.view()) != level::kNullEntity)
      ? project::LinkState::kSelf
      : project::LinkState::kUnknownPortal;
  }
  return project::portal_link(*app.project, portal.target_level.view(), portal.target_portal.view());
}

/// What is missing from a link that does not resolve, for the tooltip
[[nodiscard]] inline const char* link_message(project::LinkState link, const level::Portal& portal)
{
  switch (link)
  {
  case project::LinkState::kUnknownLevel:
    return format<160>("This project has no level named '%s'.", portal.target_level.c_str());
  case project::LinkState::kUnknownPortal:
    return format<160>(
      "Level '%s' has no portal named '%s'. Its portals are known from when it was last saved.",
      portal.target_level.c_str(),
      portal.target_portal.c_str());
  case project::LinkState::kNoPortal:
    return format<160>(
      "Leads nowhere: choose which portal of level '%s' it comes out of.", portal.target_level.c_str());
  case project::LinkState::kResolved:
  case project::LinkState::kSelf:
    break;
  }
  return "";
}

/// Whether <code>part</code> is somewhere in <code>text</code>, in whichever case
[[nodiscard]] bool contains_no_case(std::string_view text, std::string_view part);

/**
 * @brief What is wrong with the door <code>portal</code> names, or an empty string
 *
 * A door that is not there leaves the way open in the game, and one that has nothing to show for being open
 * never does.
 */
[[nodiscard]] FixedString<192> door_problem(const App& app, const level::Portal& portal);

/// The first thing wrong with <code>portal</code>, its link before its door, or an empty string
[[nodiscard]] FixedString<192> portal_problem(const App& app, const level::Portal& portal);

/// Points <code>portal</code> at member <code>entry</code>, and at the portal there if it has just the one
inline void aim_portal(const project::Project& project, const project::LevelEntry& entry, level::Portal& portal)
{
  portal.target_level = entry.name;
  portal.target_portal.clear();
  if (entry.portal_count == 1)
  {
    portal.target_portal = project::portals_of(project, entry)[0];
  }
}

/// The job memory of the running job (valid while a job runs)
JobMemory& job_memory(App& app);

/// Starts a background job of type <code>JobT</code> (if none is running); returns it to fill in first
template <typename JobT> JobT* prepare_job(App& app)
{
  if (!std::holds_alternative<std::monostate>(app.job))
  {
    report(app, Status::error("another operation is still running"));
    return nullptr;
  }
  partition(app.memory.jobs, job_memory(app));
  auto& bg = app.job.template emplace<jobs::Background<JobT>>();
  bg.job().memory = &job_memory(app);
  return &bg.job();
}

/// Launches the job prepared by <code>prepare_job</code>
void start_job(App& app);

/// Opens the file dialog for <code>action</code>
void open_file_dialog(App& app, FileAction action);

/**
 * @brief Raises the copy-into-project prompt for an asset the project already references
 *
 * How the Project panel's "Copy in" works: the same prompt the import dialogs raise, so a project
 * that was built with references pointing outside can be made self-contained afterwards.
 */
void copy_asset_into_project(App& app, FileAction action, std::string_view path);

/// What was asked for of an audio file by the controls of <code>audio_file_field</code>
enum class AudioRequest : std::uint8_t
{
  kNone,
  /// Another file: open the dialog
  kChoose,
  /// The same file, copied into the project
  kCopyIn,
  /// No file
  kClear,
  /// The song or sound in <code>App::sound.chosen</code>
  kMade,
};

/// What a place for an audio file plays
enum class AudioUse : std::uint8_t
{
  /// Something that goes on, for which a song is made
  kTrack,
  /// Something that plays once, for which a sound is made
  kSound,
};

/**
 * @brief Draws the button that names the audio file <code>path</code>, and what else can be done with it
 *
 * The name is red where no such file is there, since the game will not start without a sound it is told of.
 * One outside the project has a "Copy in" button. <code>none</code> is what the button says when there is no file.
 * One that is there can be heard, and one made in the Songs window opened in it. The caller pushes an id around it, and
 * does what is asked for.
 */
AudioRequest audio_file_field(App& app, const Path& path, const char* none, AudioUse use);

// Sound (sound.cpp)

/// Divides up the memory there is for sound. The device itself is opened when there is first something to hear.
void create_sound(App& app);
void destroy_sound(App& app);

/// Once a frame
void update_sound(App& app);

/// The project's soundfont, read in if it has not been, or nullptr: see <code>SoundPlayer::font_problem</code>
const sound::Soundfont* soundfont(App& app);

/// Forgets the soundfont as it was read, to read it again when it is next needed
void reload_soundfont(App& app);

/// Makes a file the project's soundfont, or nothing
void set_soundfont(App& app, std::string_view stored);

/// The soundfonts in the project's folder for them, by name. It is looked at again once
/// <code>SoundfontFiles::stale</code>
std::span<const SoundfontFiles::Entry> soundfont_files(App& app);

/// Asks whether to remove a soundfont, given as the project stores it
void request_delete_soundfont(App& app, std::string_view stored);

/**
 * @brief Has the project no longer play with a soundfont, if it did, and deletes its file
 *
 * Only a file in the project's own folder for them is deleted. One that is linked in place is somebody else's.
 */
void remove_soundfont(App& app, std::string_view stored);

/// Gathers what the project's songs, sounds and MIDI files play of its soundfont. Fails if one cannot be read, as what
/// it plays would be missing.
Status project_font_use(App& app, audio::FontUse& use);

/// The button that names the soundfont, and what can be done with it
void soundfont_field(App& app);

/// Plays a sound file of any kind, given as the project stores it, in place of whatever is playing. False if it cannot.
bool play_file(App& app, std::string_view stored);
void stop_file(App& app);

/// Looks at which songs and sounds there are, if that may have changed (<code>SongFiles::stale</code>)
void refresh_song_files(App& app);

/// If the open song is playing, goes on with it as it is now
void sync_song(App& app);

/// The button that plays the open song or stops it; true when it is pressed
bool transport_button(App& app);

// The Soundfonts window, which picks instruments from one to make a smaller one (font_tool.cpp)

/// The window, if it is open
void font_tool_window(App& app);

/// Opens it on a font, with nothing picked, or with what the project plays
void open_font_tool(App& app, const char* path, bool pick_what_is_played);

/// Picks what the project's songs, sounds and MIDI files play, in place of what was
void pick_what_is_played(App& app);

/// Plays a note of one of its instruments
void try_font_preset(App& app, std::size_t preset, int key);

/// A file name for what is picked
[[nodiscard]] FixedString<160> font_tool_name(const App& app);

/// Writes what is picked to a file
void export_soundfont(App& app, const char* path);
void finish_font_export(App& app, const ExportFontJob& job, bool cancelled);

/// Before the output goes
void destroy_font_tool(App& app);

// Songs (songs.cpp)

/// The Songs window, if it is open
void songs_window(App& app);

/// Whether the open song has changes that its file does not
[[nodiscard]] bool song_modified(const App& app);

/// Makes a new song, or opens one, asking first about what is unsaved of the one that is open
void request_song(App& app, SongRequest request, std::string_view path = {});

/// Asks that, once a frame
void song_prompt(App& app);

/// Whether the open song can be saved without asking where
[[nodiscard]] bool song_has_place(const App& app);

/// Where in the project the open song would go, relative to its root, under a name that is not taken
Status song_file(const App& app, Path& out);

/// Saves the open song, if there is one. False if it was not: that failed, or the user is being asked where to.
bool save_song(App& app);
bool save_song_as(App& app, std::string_view path);

/// Goes on with whatever was waiting for it to be saved
void song_saved(App& app);

/// Reads the open song again, as its file has been replaced, or closes it if that has gone
void reread_song(App& app);

/// What the keys do while the Songs window has the focus; true if they are not to do anything else
bool song_shortcuts(App& app);

// Dialogues (dialogues.cpp)

/// Takes the memory for them, once
void create_dialogues(App& app);

/// The Dialogues window, if it is open
void dialogues_window(App& app);

/// Whether the open dialogue has changes that its file does not
[[nodiscard]] bool dialogue_modified(const App& app);

/// Opens a dialogue, asking first about what is unsaved of the one that is open. <code>path</code> is not relative to
/// the project.
void request_dialogue(App& app, std::string_view path);

/// Asks that, once a frame
void dialogue_prompt(App& app);

/// Makes a new one in the project, and gives its path relative to that. Fails if there is one of that name.
Status make_dialogue(App& app, std::string_view name, Path& relative);

/// Saves the open one, if there is one; false if that failed
bool save_dialogue(App& app);

/// Reads the open one again, as its file has been replaced, or closes it if that has gone
void reread_dialogue(App& app);

/// What the keys do while the Dialogues window has the focus; true if they are not to do anything else
bool dialogue_shortcuts(App& app);

/// The dialogues there are, relative to the project, looked at again if that may have changed
/// (<code>DialogueFiles::stale</code>)
[[nodiscard]] std::span<const Path> dialogue_files(App& app);

/// What a character has to say, and to whom; true if that was changed
bool object_dialogues(App& app, std::size_t index);

// Behaviors (behaviors.cpp)

/// Takes the memory for them, once
void create_behaviors(App& app);

/// The Behaviors window, if it is open
void behaviors_window(App& app);

/// Whether the open behavior has changes that its file does not
[[nodiscard]] bool behavior_modified(const App& app);

/// Opens a behavior, asking first about what is unsaved of the one that is open. <code>path</code> is not relative to
/// the project.
void request_behavior(App& app, std::string_view path);

/// Asks that, once a frame
void behavior_prompt(App& app);

/// Makes a new one in the project, and gives its path relative to that. Fails if there is one of that name.
Status make_behavior(App& app, std::string_view name, Path& relative);

/// Saves the open one, if there is one; false if that failed
bool save_behavior(App& app);

/// Reads the open one again, as its file has been replaced, or closes it if that has gone
void reread_behavior(App& app);

/// What the keys do while the Behaviors window has the focus; true if they are not to do anything else
bool behavior_shortcuts(App& app);

/// The behaviors there are, relative to the project, looked at again if that may have changed
/// (<code>DialogueFiles::stale</code>)
[[nodiscard]] std::span<const Path> behavior_files(App& app);

/// What an object does by itself; true if that was changed
bool object_behavior(App& app, std::size_t index);

/// Whether the open song, dialogue or behavior has changes: what is saved by itself, whatever level is open
[[nodiscard]] inline bool documents_modified(const App& app)
{
  return song_modified(app) or dialogue_modified(app) or behavior_modified(app);
}

/// The sounds of one material of the project, as the catalogs panel shows them; true if one was changed
bool material_sounds(App& app, level::MaterialId id);

/// True while the file dialog is open
bool file_dialog_open();

/**
 * @brief The folder the open dialog is showing (empty when none is open)
 *
 * Valid once the dialog has drawn a frame. The scripted session checks with it that each kind of
 * file opens where it belongs in the project tree (see <code>Setup::folder</code>).
 */
Path file_dialog_directory();

/// Closes the file dialog without running its action
void close_file_dialog(App& app);

/// Writes the file dialog's bookmarks to the user's config
void save_file_dialog_places(App& app);

/// Name of the UI layout file in the user's config (see config_path)
inline constexpr std::string_view kLayoutFile = "layout.ini";

/**
 * @brief Reads the UI layout the last session left: where the windows are docked and which are open
 *
 * Call once, after the ImGui context exists and before the first frame. Registers the settings
 * section that carries which windows are open, so it must run before anything else reads an .ini.
 * A missing file is a first run and leaves the defaults; a file that will not read is logged and
 * ignored, since a layout is never worth refusing to start over.
 */
void load_layout(App& app);

/**
 * @brief Writes the UI layout to the user's config once ImGui says it has changed (or always, with
 *        <code>force</code>)
 *
 * Called every frame. A window opened or closed marks the layout changed, so it is written a few
 * seconds later as ImGui writes a moved splitter.
 */
void save_layout(App& app, bool force = false);

/// Puts back the default set of open windows (the docking is rebuilt by the caller)
void reset_layout_windows(App& app);

/// Which windows are open, one bit each, in the order the layout file lists them
std::uint32_t layout_windows(App& app);

/**
 * @brief Applies the open-window section of an .ini's text to the App, as loading it does
 *
 * Only that section is read, so it can be called mid-frame -- loading a whole .ini there would
 * replace the docking under windows already drawn. The scripted session uses it to check that what
 * <code>save_layout</code> writes is what <code>load_layout</code> reads back.
 *
 * @return whether the text had the section
 */
bool read_layout_windows(App& app, std::string_view ini);

/// Reads the recent levels from the user's config (once; later calls do nothing)
void load_recent_files(App& app);

/// Puts <code>path</code> at the front of the recent levels and writes the list to the user's config
void remember_recent_file(App& app, std::string_view path);

/// Drops <code>path</code> from the recent levels (a load of it failed), and writes the list
void forget_recent_file(App& app, std::string_view path);

/// Empties the recent levels, and writes the list
void clear_recent_files(App& app);

/// The File > Open recent submenu (opens the level it is given, or clears the list)
void recent_files_menu(App& app);

/// Runs <code>action</code> on <code>path</code> (after the dialog closes, or from the command line)
void file_action(App& app, FileAction action, const char* path);

// Panels and windows (one ImGui window each)
void viewport_window(App& app);
/**
 * @brief The topmost tile layer that shows something at a cell, or the layer count if none does
 *
 * Hidden layers, layers at zero opacity and tiles all but transparent there (by the mean coverage of
 * the tile as drawn in the season, its ground part included) are looked through, so the answer is
 * the layer whose tile is what the cell looks like.
 */
std::size_t top_tile_layer(const App& app, level::Cell c);

/// Mean coverage [0, 255] of a tile as drawn in the season, with the ground part split out of it if
/// <code>with_ground</code>. A tile whose atlas has not loaded counts as covering its cell.
int tile_coverage(const App& app, level::TileRef t, bool with_ground);

/// Makes <code>t</code> the palette's chosen tile and the paint stamp (the eyedropper, and
/// Alt+right-click on the map)
void pick_tile_into_palette(App& app, level::TileRef t);

/// The Rect tool's commit: writes the paint value (or erases, with <code>erase</code>) over the
/// cells from <code>a</code> to <code>b</code> of the selected layer, as one undoable edit
void paint_rect(App& app, level::Cell a, level::Cell b, bool erase);
void layers_panel(App& app);
/// Moves layer `from` to index `to` (the arrow buttons and a dropped row), keeping it selected
void reorder_layer(App& app, std::size_t from, std::size_t to);
/**
 * @brief Adds a layer of the ground parts of the split tiles on tile layer <code>source</code>
 *
 * The Layers panel's "New layer from ground parts" (see <code>level::add_ground_layer</code>). The
 * new layer is selected. A layer with no split tiles is reported and nothing is added; otherwise the
 * undo history is cleared, as adding a layer always does.
 */
void add_ground_layer(App& app, std::size_t source);

/// Raises the "Squash tile layers" dialog with every visible, unlocked tile layer ticked
void open_squash(App& app);

/**
 * @brief Squashes the tile layers <code>App::squash</code> names into one (see <code>level::squash_layers</code>)
 *
 * What the dialog's button runs. The result is selected, the undo history is cleared, as any change
 * to the layers themselves does, and the dialog is put away. Fewer than two layers to read is
 * reported and changes nothing.
 *
 * With <code>preserve</code> on it starts a <code>MergeTilesJob</code> instead, and the squash is done by
 * <code>apply_merge</code> once the atlas is written.
 */
void squash_tile_layers(App& app);

/// Puts a finished job's merged tiles in the project and squashes the layers it was run for
void apply_merge(App& app, MergeTilesJob& job);

/// The dialog itself, while <code>App::squash</code> says it is open
void squash_popup(App& app);
/**
 * @brief The layer index a row dropped at `y` lands on
 *
 * `row_bottom` holds the bottom edge of each of `rows` rows in the order they are drawn, which is
 * top layer first; above the first row is the top layer and below the last is layer 0.
 */
std::size_t layer_drop_target(const float* row_bottom, std::size_t rows, float y);
void tilesets_panel(App& app);
/// The chosen tileset's tile groups: a window of its own, since the tree and the preview grow
void tile_groups_panel(App& app);
void tile_meta_panel(App& app);
void catalogs_panel(App& app);
void project_panel(App& app);
void objects_panel(App& app);
/// The properties of whatever is selected, in a window of its own (App::properties_window)
void object_properties_window(App& app);
/// Selects an object and asks the viewport to center on it (on an area object, its middle)
void center_view_on(App& app, level::Entity e);
/**
 * @brief What the Region tool does with a rectangle dragged from cell `a` to cell `b`
 *
 * Both corners are included and the rectangle is clipped to the map. It redraws App::region_redraw
 * when that is a region (and then clears it), and otherwise makes a new region. Returns the region,
 * now selected, or kNullEntity when the rectangle lies wholly off the map.
 */
level::Entity commit_region_rect(App& app, level::Cell a, level::Cell b);
void generate_panel(App& app);
void minimap_panel(App& app);
void log_panel(App& app);
void file_dialog(App& app);
void style_panel(App& app);
/// The tile adjacency rules window: the rule tiles, their constraints and their allowed neighbors
void adjacency_window(App& app);
/// How a palette block of this shape is read for a height-step terrain, as the toggles in the
/// rules window's Height steps tab say (a 3x6 block may be gft's alternating rows or one nine-slice
/// over the other, and either size may put the step-ups first or second)
[[nodiscard]] level::StepArrangement step_arrangement(const App& app, level::StepLayout shape);
/// Takes an auto-tiling terrain's tiles from a palette layout, read as the Auto-tiling tab's
/// toggles say (<code>App::terrain_layout</code>); logs what it took and reports a layout holding
/// nothing it understands. Returns how many tiles were taken
std::size_t take_terrain_layout(App& app, level::AutoTerrain& terrain, const level::Grid<level::TileRef>& layout);
/// The pop-out neighbor editor: drag tiles into the eight sides around a rule tile
void neighbors_window(App& app);

/**
 * @brief Tooltip showing how rule tile <code>b</code> lines up <code>direction</code> of rule tile
 *        <code>a</code>, whether the rules allow it, and <code>hint</code> (if any)
 *
 * @return false if previews are off (App::wfc_preview), so the caller can show its own tooltip
 */
bool wfc_pair_tooltip(
  const App& app,
  level::WfcTileId a,
  level::WfcTileId b,
  level::Direction direction,
  const char* hint = nullptr);

/// Generators (as the Generate panel's buttons): start their background jobs with the current settings
void start_heightmap(App& app);
void start_watershed(App& app);
void start_wfc(App& app, std::size_t target_layer);

/// Rectangle of palette cells (of tileset <code>columns</code> wide) the selected tiles span
struct SelectionBounds
{
  int x = 0;
  int y = 0;
  int width = 0;
  int height = 0;
  /// Columns of the palette the rectangle is in (so cell (x, y) is tile <code>y * columns + x</code>)
  int columns = 0;
};

/// Number of tiles selected in the open tileset's palette
inline std::size_t selection_size(const App& app)
{
  return (app.selection.tileset == app.tileset) ? app.selection.count : 0;
}

/// Tile grid a tileset's atlas slices into (0 x 0 if it has no image yet)
level::Extents palette_grid(const App& app, std::size_t tileset);

/// The split tool's window (View > Split ground) -- see split.cpp, and sprite_split.cpp for its sprites
void split_window(App& app);

/**
 * @brief Where an atlas made out of <code>image</code> is written: beside it, with <code>suffix</code> before its
 * extension
 *
 * Over <code>image</code> itself if <code>over</code>, for one the editor made in the first place. Never over an image
 * that another tileset or sprite sheet of the project than <code>owner</code> draws from.
 */
void derived_atlas(const App& app, const Path& image, std::string_view suffix, bool over, const void* owner, Path& out);

/**
 * @name The split tool on sprites -- see sprite_split.cpp
 * @{
 */
/// What the window shows while it is on sprites
void sprite_split_section(App& app);

/// Opens it on the sheet and the animation chosen in the Sprite sheets window
void open_sprite_split(App& app);

/// Takes a sheet with no ground painted on it, letting go of what is painted; the first animation if none is named
void take_sprite_split(App& app, std::string_view sheet, std::string_view sequence);

/// Unpaints the whole of the sheet
void clear_sprite_split(App& app);

/// Starts the job that writes the atlas with the ground at the bottom of it
void split_sprites(App& app);

/// Has the sheet use that atlas, and say where the ground in it is
void finish_sprite_split(App& app, const SplitSpritesJob& job);
/** @} */

/// Takes the palette selection as the split tool's working set, with nothing painted yet or the masks for snow
/// that the tiles have, going by the mode
Status take_split_selection(App& app);

/// Changes what the tool is for. The tiles it holds stay, and what was painted on them goes
void set_split_mode(App& app, SplitMode mode);

/// What the split tool draws over a pixel with <code>value</code> in its mask: nothing where nothing is painted
ImU32 split_tint(SplitMode mode, std::uint8_t value);

/// The zoom, the brush and picking by colour, for a window that masks are painted in
void mask_brush_controls(MaskBrush& brush, SplitMode mode);

/// Opens the tool for painting where on the selected tiles snow stays
void open_accumulation_masks(App& app);

/// Starts the job that writes the masks for snow into the atlas
void write_accumulation_masks(App& app);

/// Drops the split tool's working set and its mask
void clear_split(App& app);

/// Unpaints the split tool's mask, keeping the working set: no ground, or all of the snow
void clear_split_mask(App& app);

/// Takes (or takes back) the pixels like the one clicked -- the splash it is in, or all of them
void pick_similar(App& app, std::size_t tile, int x, int y, bool add);

/// Paints (or takes away) the ground mask of one tile of the split tool's working set
void paint_split_mask(App& app, std::size_t tile, int x, int y, bool add);

/// Starts the job that writes the split atlas
void split_tiles(App& app);

/// The Sprite sheets window (View > Sprite sheets) -- see sprites.cpp
void sprite_window(App& app);

/// The Object animations window (View > Object animations) -- see animation.cpp
void animation_window(App& app);

/**
 * @name Boxes and baselines (View > Boxes and baselines) -- see boxes.cpp
 *
 * The commands the window, the buttons that open it and the scripted session share.
 * @{
 */
void boxes_window(App& app);

/// Opens the window on what an animation set plays (empty for every animation), with nothing ticked
void open_boxes(App& app, std::string_view set);

[[nodiscard]] bool is_ticked(const App& app, std::string_view name);
void tick_sequence(App& app, std::string_view name, bool on);

/// Ticks every direction of the animation a sequence is one direction of (level::sequence_stem)
void tick_like(App& app, std::string_view name);

/// What a click on a frame does to the ones picked: plain, with Ctrl, and with Shift
enum class PickMode : std::uint8_t
{
  kOnly,
  kToggle,
  kExtend,
};

/// Picks frame <code>frame</code> of an animation <code>length</code> long, and its like in the others
void pick_frame(App& app, std::size_t frame, std::size_t length, PickMode mode);

/// What the picked frames of the ticked animations have in common
[[nodiscard]] level::FrameSummary summarize_boxes(const App& app);

/// Writes an edit to the picked frames of every ticked animation; returns how many are now different
std::size_t edit_boxes(App& app, const level::FrameEdit& edit);

/// The edit that drags <code>grip</code> of what was <code>from</code> by whole pixels of the art.
/// Dragging any part of the collision box gives the frames the whole of it, whatever theirs were.
[[nodiscard]] level::FrameEdit drag_grip(const level::FrameSummary& from, const BoxGrip& grip, int dx, int dy);
/** @} */

/**
 * @name Game objects (View > Game objects) -- see game_objects.cpp, game_object_list.cpp and
 *       game_object_fields.cpp
 *
 * The commands the window, the viewport and the scripted session share, so that a click and a check
 * of it are one path. Each marks the project modified, since the objects are the project's.
 * @{
 */
void game_objects_window(App& app);

/// The fields of game object <code>index</code>, in the Object properties window
void game_object_fields(App& app, std::size_t index);

/// The part of those that is what it carries, as a tree to rearrange
void equipment_section(App& app, std::size_t index);

/// The menu a right click on the selected object opens on the map, once <code>kMapMenu</code> is open
inline constexpr const char* kMapMenu = "game_object_menu";
void game_object_map_menu(App& app);

/// The menu a right click on the map opens with the Select tool, where there is no game object
inline constexpr const char* kToolMenu = "tool_menu";
/// What is in it: every other tool that can do something with the selected layer
void tool_menu_items(App& app);
/// Whether <code>tool</code> can: those that write cells need one that is not locked, and Auto one of tiles. The
/// ones that have nothing to do with layers always can
bool tool_suits_layer(const App& app, Tool tool);

/// Combos of the types gft has for a kind, and of the project's animation sets a kind can play; each
/// keeps what it is given that is neither, in red
bool game_object_type_combo(const char* label, level::GameObjectKind kind, Text& type);
bool game_object_animations_combo(App& app, const char* label, level::GameObjectKind kind, Text& animations);
bool light_fields(level::LightData& light);

/// The name objects of the open level are assigned to: the member's, or the level's own until it is one
[[nodiscard]] Name open_level_name(const App& app);

/// The game object selected, or level::kNoGameObject; selecting a marker or portal deselects it
[[nodiscard]] std::size_t selected_game_object(const App& app);
void select_game_object(App& app, std::size_t index);

/// What is wrong with game object <code>index</code>, or an empty string
[[nodiscard]] FixedString<192> game_object_problem(const App& app, std::size_t index);
/// The same with <code>open_level_name</code> already looked up, for whoever asks about many
[[nodiscard]] FixedString<192> game_object_problem(const App& app, std::size_t index, const Name& here);

/// No path graph
inline constexpr level::GraphId kNoGraph = std::numeric_limits<level::GraphId>::max();

/// The path graph <code>object</code> goes along, or <code>kNoGraph</code>; also if it is not in <code>here</code>, the
/// open level
[[nodiscard]] level::GraphId path_of(const App& app, const level::GameObject& object, const Name& here);

/// What is wrong with the path <code>object</code> goes along, or an empty string
///
/// The game goes along one from end to end, so one that is no single line or loop has parts nobody gets to.
[[nodiscard]] FixedString<192> path_problem(const App& app, const level::GameObject& object, const Name& here);

/// "RangedWeapon1" as "ranged_weapon1": what an object of a type is called until it is given a name
[[nodiscard]] Name object_type_name(std::string_view type);

/// Says that the project has no room for another object
void report_full(App& app);

/// Selects game object <code>index</code> and asks the viewport to center on it
void center_view_on_object(App& app, std::size_t index);

/// Places another of <code>GameObjectWindow::prototype</code> in the open level, at a point in cells, and
/// selects it; its index, or level::kNoGameObject if the project is full
std::size_t place_game_object(App& app, float cell_x, float cell_y);

/// Makes a new one in the middle of the view, selected and with its properties open
std::size_t create_game_object(App& app, level::GameObjectKind kind, std::string_view type);

/// Has the Object tool place more of what game object <code>index</code> is, without what it carries
void place_more_like(App& app, std::size_t index);

/// Puts the Object tool down, for the Select tool: there is nothing under the cursor to place any more
void stop_placing(App& app);

/// Copies game object <code>index</code>, and all it carries, to one cell beside it
std::size_t duplicate_game_object(App& app, std::size_t index);

/// project::equip and project::rename_game_object, reporting a refusal. A static that is the door of a portal of
/// the open level is still so under its new name
bool equip_game_object(App& app, std::size_t carrier, std::size_t child, std::size_t slot);
bool rename_game_object(App& app, std::size_t index, std::string_view name);

void request_delete_game_object(App& app, std::size_t index);

/// Removes every object whose entry in <code>doomed</code> is not 0, keeping the selection on what it was on
std::size_t remove_game_objects(App& app, const memory::Vector<std::uint8_t>& doomed);

/// Which objects of a kind are filed in a folder, one byte each: those in the open level, or everywhere
memory::Vector<std::uint8_t> group_members(
  const App& app,
  memory::Arena& arena,
  level::GameObjectKind kind,
  std::string_view group,
  bool every_level,
  std::size_t& count);
void move_to_group(App& app, std::size_t index, std::string_view group);
/// Refiles all of a folder's objects under another; returns how many
std::size_t
rename_group(App& app, level::GameObjectKind kind, std::string_view from, std::string_view to, bool every_level);

/// Puts text being typed for an object into the project (see TextEdit)
void commit_text_edit(App& app);

/// Lets go of everything the editor holds that is of the project's objects, when the project is replaced
void forget_game_objects(App& app);

/// Makes object <code>index</code> an animation set of its own, a copy of set <code>copied</code> if there is one;
/// its index, or project::kNoAnimationSet
std::size_t give_animation_set(App& app, std::size_t index, std::size_t copied);

/// Opens the Object animations window on a set
void edit_animation_set(App& app, std::size_t set);

/// Has every state of a static's animation set show one sequence, during one season or all year
void fill_static_animations(App& app, level::AnimationSet& set, const Name& sequence, std::string_view season = {});

/// The combo of which season's animations are edited (AnimationWindow::season), with all year first
void animation_season_combo(App& app);

/// Adds object <code>index</code> to the chosen scatter profile, making one if there is none, and shows it
bool scatter_game_object(App& app, std::size_t index);

/// The folder what a scatter profile stood on the map is filed in
[[nodiscard]] FixedString<96> scatter_group(std::string_view profile);

/// Whether an object stands in a level by itself, rather than being carried
[[nodiscard]] bool stands_in(const project::Project& project, std::size_t index, const Name& level);

/// Whether object <code>a</code> is drawn before <code>b</code>: furthest back first, and lights over it all
[[nodiscard]] bool drawn_before(const project::Project& project, std::size_t a, std::size_t b);

/// What an object looks like, worked out once a frame for all that look alike
///
/// Good until the next call. An editor with ten thousand trees asks this ten thousand times a frame.
const ObjectLook& look_of(App& app, const level::GameObject& object);

/// The ground an object stands on, about its position, in world pixels: what the game collides with, or
/// all of its sprite where that has no such box
[[nodiscard]] GroundBox ground_box(App& app, const level::GameObject& object);

/// The topmost game object of the open level drawn over a point in cells, or level::kNoGameObject
[[nodiscard]] std::size_t game_object_at(App& app, float cell_x, float cell_y);

/// What stands in the open level and reaches the box of it between two cells, in <code>drawn_before</code> order
memory::Vector<std::size_t> game_object_draw_order(App& app, memory::Arena& arena, ImVec2 lo, ImVec2 hi);

/// What share of its light an object is giving off this frame: 1 unless it flickers and View > Animate is on
[[nodiscard]] float light_shown(const App& app, const level::GameObject& object);

/**
 * @brief Draws an object as the game first would, with the reach of its light
 *
 * The first frame of the sequence it stands still in, or a box where there is none to draw.
 *
 * @param center   where it stands, on the screen
 * @param scale    screen pixels per world pixel
 * @param outline  drawn around it unless 0
 */
void draw_game_object(
  App& app,
  const level::GameObject& object,
  ImDrawList* draw,
  ImVec2 center,
  ImVec2 scale,
  float alpha,
  ImU32 outline);

/**
 * @brief Draws the ground that was cut out of the object's sprite, if any was, as View > Ground parts has it
 *
 * Apart from the object, since it goes beneath all that stand there and not only its own.
 */
void draw_game_object_ground(
  App& app,
  const level::GameObject& object,
  ImDrawList* draw,
  ImVec2 center,
  ImVec2 scale,
  float alpha);

/// The corners of a part of an atlas <code>width</code> by <code>height</code> as a texture's, the other way round if
/// flipped
void texture_corners(
  const level::PixelRect& rect,
  bool flip_x,
  bool flip_y,
  int width,
  int height,
  ImVec2& uv0,
  ImVec2& uv1);

/// The floating text of game object <code>index</code>, as it is being typed if it is; empty if it can have none
[[nodiscard]] std::string_view floating_text_of(const App& app, std::size_t index);

/// Draws <code>text</code> in the box the game floats above a static that stands at <code>center</code> on the
/// screen, <code>scale</code> screen pixels to a world pixel
void draw_floating_text(std::string_view text, ImDrawList* draw, ImVec2 center, ImVec2 scale);

/// The same still as an item <code>height</code> pixels square, or a mark for its kind where there is none
void game_object_image(App& app, const level::GameObject& object, float height);

/// The texture of the image an atlas path names, uploaded once; nullptr while it cannot be
const Texture* sprite_texture(App& app, const Path& atlas);

/// The most snow that lies on what is drawn from <code>atlas</code>, going by <code>mask</code>; as above
const Texture* sprite_snow_texture(App& app, const Path& atlas, const Path& mask);

/// Forgets which atlases the placed objects are drawn from, so that each is read again
void release_sprite_textures(App& app);
/** @} */

/// What View > Ground parts paints the ground that was cut out of things: a colour nothing in these tilesets is
inline constexpr ImU32 kSplitPartTint = IM_COL32(255, 110, 210, 255);

/// What View > Full snow lies over things, on the ground and on what stands there
inline constexpr ImU32 kFullSnow = IM_COL32(236, 243, 252, 235);

/// The Weather window (View > Weather)
void weather_window(App& app);

/// The Version control window (View > Version control) -- see version.cpp
void version_window(App& app);

/// Re-reads the project folder's version history into the window (synchronously: a few small processes)
void refresh_version(App& app);

/**
 * @name Version control commands
 *
 * What the window's buttons do, from what the window holds (its message, its remote fields, the
 * version chosen to restore); each starts a GitJob. The scripted session calls these, so the code
 * it exercises is the code a click runs.
 * @{
 */
void init_version(App& app);
void commit_version(App& app);
void add_version_remote(App& app);
void push_version(App& app);
/// Restores <code>VersionWindow::restore</code>; refused while the editor has unsaved changes
void restore_version(App& app);
/** @} */

/// What Ctrl+S does: the manifest (when there is a project folder), then the level
void save_open(App& app);

/// One axis of a weather effect's screen tiling: where the repeat starts, and where it stops
struct WeatherSpan
{
  float from = 0.0F;
  float to = 0.0F;
};

/**
 * @brief The span one axis of a weather effect's tiling covers
 *
 * A free function rather than two lines inside `draw_weather`, because the axis that does *not*
 * tile is the case nothing on screen tells you about: a band drawn one tile off the canvas looks
 * exactly like an effect that is simply not drawing, so the scripted session checks the numbers
 * (steps 80-81) instead of the pixels.
 *
 * @param origin  the canvas edge on this axis
 * @param size    how far the canvas reaches from it
 * @param tile    the frame's size on this axis, plus the effect's spacing
 * @param offset  the drift's phase, within [0, tile)
 * @param tiled   whether the effect repeats along this axis at all
 */
WeatherSpan weather_span(float origin, float size, float tile, float offset, bool tiled);

/// The combo over every sequence the project's sheets define, plus <code>none</code> and whatever is named
bool sequence_combo(App& app, const char* label, Name& frames, const char* none = "(none)");

/**
 * @brief Renames sequence <code>sequence</code> of the open sheet, and every binding naming it
 *
 * `project::rename_sequence` with the editor's half: the refusal is reported, and a rename marks
 * the project modified and says how many bindings and effects followed it. See sprites.cpp.
 */
bool rename_sequence(App& app, std::size_t sequence, std::string_view name);

/**
 * @brief Binds a row of the animation grid (or every row) from <code>App::animation.fill_stem</code>
 *
 * Every animation file in gft names its sequences "&lt;stem&gt;_&lt;direction suffix&gt;", so one
 * stem answers a whole row -- which is what makes a grid of 120 cells bearable to author. Only
 * where the sequence really exists: a stem that names nothing for a direction leaves that cell as
 * it was and is counted in <code>fill_missing</code>, rather than filling the grid with names that
 * resolve to nothing. It is the row of the season being edited (<code>App::animation.season</code>).
 */
void fill_animation_row(App& app, level::AnimationSet& set, std::size_t row, bool whole_grid);

/**
 * @brief The decoded atlas of sprite sheet <code>sheet</code>, read in if it is not resident
 *
 * nullptr only when there is no such sheet; a slot whose <code>status</code> is an error is the
 * report that the image would not load, which the windows draw in red rather than logging.
 */
SpriteAtlas* sprite_atlas(App& app, std::size_t sheet);

/// A checkerboard under the art, so what is transparent reads as transparent rather than as the window
void checkerboard(ImDrawList* draw, const ImVec2& p0, const ImVec2& p1);

/**
 * @name The Sprite snow masks window (View > Sprite snow masks) -- see sprite_mask.cpp
 * @{
 */
void sprite_mask_window(App& app);

/// Opens it on the sheet and the animation chosen in the Sprite sheets window
void open_sprite_mask(App& app);

/// Takes a sheet and the mask it has, letting go of what is painted; the first animation if none is named
void take_sprite_mask(App& app, std::string_view sheet, std::string_view sequence);

/// Gives all of the snow to the animation in the window, or none
void set_sprite_snow(App& app, bool lies);

/**
 * @brief Paints a mask at a pixel of the atlas, which has to be in a frame of the animation in the window
 *
 * With the brush, or over the pixels of the same colour, going by what the window is set to.
 * <code>add</code> keeps snow off, and otherwise gives it back.
 */
void paint_sprite_mask(App& app, int x, int y, bool add);

/// Where the mask for the snow on a sheet goes, relative to the project's root: over one that was painted here, or a
/// file of its own
Status sprite_snow_file(const App& app, const level::SpriteSheet& sheet, Path& out);

/// Starts the job that writes the mask, or takes it from the sheet where there is no snow left in it
void write_sprite_mask(App& app);

/// Has the sheet use the mask once it is written
void finish_sprite_mask(App& app, const SpriteMaskJob& job);
/** @} */

/// Drops every decoded sprite atlas and rewinds the arena they live in
void release_sprite_atlases(App& app);

/**
 * @brief Draws one frame of <code>sequence</code> as an ImGui item <code>height</code> pixels tall, tinted
 *
 * Where its frames are offset the item is all the room they move in, and stays that size, so that a
 * sequence that is played is seen to move rather than to be resized.
 */
void sprite_frame_image(
  const SpriteAtlas& atlas,
  const level::SpriteSheet& sheet,
  const level::SpriteSequence& sequence,
  const level::SpriteFrame& frame,
  float height,
  std::uint32_t tint);

/**
 * @brief Changes how frame group <code>group</code> of the open sheet gives its frames
 *
 * A group made a repeated frame repeats the first one it had, moved along
 * <code>App::sprite.motion</code>; one that was keeps its frame and loses its offsets.
 *
 * @return false, reported and with nothing changed, if the sheet has no room for the offsets
 */
bool set_frame_layout(App& app, std::size_t group, level::FrameLayout layout);

/**
 * @brief Has the next rectangle drawn on the atlas be where frame group <code>group</code> of the open sheet is cut
 *
 * It is for the one rectangle only, and is forgotten if another sequence is selected first.
 */
void redraw_frame_group(App& app, std::size_t group);

/**
 * @brief Takes a rectangle drawn on the atlas of the open sheet
 *
 * It is cut into the rows and columns of the group waiting for one (redraw_frame_group), or else kept as
 * what the next sequence is cut from. A collision box that was the whole frame goes on being that.
 *
 * @return false, with nothing changed, if it is empty or too small to cut
 */
bool take_drawn_rect(App& app, const level::PixelRect& area);

/// Cuts the sequence <code>App::sprite.new_sequence</code> names, and its rows and columns, out of the rectangle
/// that was drawn, or of the whole atlas where none was, and selects it; false, reported, if it cannot be
bool cut_sequence(App& app);

/// Gives a repeated frame of the open sheet the offsets of <code>motion</code> in place of its own
bool set_frame_motion(App& app, std::size_t group, const level::FrameMotion& motion);

/// What can be done with one of the times a repeated frame is shown, besides moving it
enum class OffsetEdit : std::uint8_t
{
  kEarlier,
  kLater,
  /// Shown once more, straight after
  kDuplicate,
  kRemove,
};

/**
 * @brief Does <code>edit</code> to the <code>index</code>th offset of a repeated frame of the open sheet
 *
 * @return false, with nothing changed, for one that cannot be done: the first cannot come earlier, and
 *         the last one left cannot be removed
 */
bool edit_frame_offset(App& app, std::size_t group, std::size_t index, OffsetEdit edit);

/**
 * @brief The colour a name is drawn and boxed in, from a fixed set
 *
 * Follows the name rather than an index, so a thing keeps its colour when another is added before
 * it or removed -- which is what makes the colour worth reading as an identity. None of them is
 * the selection's yellow, since both are drawn over the same art.
 */
ImU32 name_color(std::string_view name);

/// The selected tiles, in index order, in <code>arena</code>
memory::Vector<level::TileIndex> selected_tiles(const App& app, memory::Arena& arena);

/// The WFC rule tiles whose tile is selected in the palette, in <code>arena</code>
memory::Vector<level::WfcTileId> selected_rule_tiles(const App& app, memory::Arena& arena);

/// Palette rectangle the selected tiles span; false if nothing is selected
bool selection_bounds(const App& app, SelectionBounds& out);

/// Draws the selected tiles as the palette lays them out, in a child of at most <code>max_rows</code> rows
void selection_preview(const App& app, float thumb, int max_rows);

/**
 * @brief Fills the cells of a tile layer that the Generate panel's mask lets through
 *
 * The mask (a band of a scalar layer, a semantic ground type, a region, whether to spare cells that
 * already hold a tile) comes from <code>App::generators</code>, and the scatter from the level's
 * seed. Takes an undo snapshot and records what it did in <code>Generators::fill_result</code>.
 */
/// Generate > Height steps: cuts the heightmap into whole levels (and redraws the tiles, if asked)
void apply_terrace(App& app);

/// Index of the tile layer height level <code>height_level</code> is drawn into, or layers.size()
std::size_t step_layer_of(const level::Level& level, int height_level);

/// Levels the level layer uses (its highest plus one), or 0 if it is not one
int step_level_count(const level::Level& level, std::size_t level_layer);

/// Adds a tile layer for every height level that has none, lowest first
void add_step_layers(App& app);

/**
 * @brief Generate > Height steps: draws the cliffs between the levels, and blocks them if asked
 *
 * One tile layer per height level, found by <code>step_layer_of</code>: a cliff tile is transparent
 * where the terrace below shows through it, so they are composited rather than flattened. The
 * terrain whose band holds a level only says which tiles that level is drawn in, so one terrain
 * covering every level is the ordinary case. The collision mask stays a single flat layer, since it
 * comes from the levels and not from any one terrace.
 */
void apply_steps(App& app);

/**
 * @brief Redraws the step tiles after the level layer <code>layer</code> was edited by hand
 *
 * Called once a stroke, a fill or a rectangle on a level layer is done. The levels are what the
 * step tiles are drawn from, so a hand edit that left them stale would show cliffs where the
 * levels no longer have one. It does what cutting the heightmap does and follows the same
 * "Redraw the tiles too" setting: adds the layers of any level the edit introduced, then draws.
 * Only the level layer the Height steps tab draws from counts (one is adopted if that names none);
 * an edit to another level layer, or a rule set with no step terrains, draws nothing.
 */
void levels_edited(App& app, std::size_t layer);

/**
 * @brief Stamps a mound onto the scalar layer <code>layer</code> (the Layers panel's Heightmap tools)
 *
 * The shape, the heights and how it combines with what is there come from
 * <code>Generators::pyramid</code>, and the rectangle from the select tool's region when
 * <code>Generators::shape_region</code> is on. One undoable layer edit, like a fill; what it did is
 * recorded in <code>Generators::pyramid_result</code>.
 */
void stamp_pyramid(App& app, std::size_t layer);

/**
 * @brief Smooths the scalar layer <code>layer</code> (the Layers panel's Heightmap tools)
 *
 * Box-blurs it with <code>Generators::smooth</code>, over the select tool's region when
 * <code>Generators::shape_region</code> is on. One undoable layer edit; what it did is recorded in
 * <code>Generators::smooth_result</code>.
 */
void smooth_heights(App& app, std::size_t layer);

void apply_fill(App& app, std::size_t layer, const level::TileRef* tiles, const float* weights, std::size_t count);

/**
 * @brief Scatters the chosen profile's objects over the target tile layer (Generate > Scatter)
 *
 * Resolves the profile's objects (which it names, so one whose tileset or group has gone is
 * dropped), builds the <code>procgen::ScatterMask</code> from the layers the panel chose, takes the
 * undo snapshot and records what it did in <code>Generators::scatter_result</code>.
 */
void apply_scatter(App& app);

/**
 * @brief Squashes the tile layers <code>App::derive</code> names into its semantic layer
 *
 * What Edit > Refresh semantics from tiles runs. Takes the undo snapshot, adds a semantic layer if
 * the level has none, and records how many cells changed in <code>SemanticDerive::changed</code>.
 */
void refresh_semantics(App& app);

/**
 * @brief Sets the side of the sectors the project's levels are exported in, or 0 to stop exporting
 *
 * Takes effect a level at a time as each is saved, or for all of them with
 * <code>export_all_sectors</code>. Turning it off forgets the exports there are: the game then loads
 * whole levels again rather than sectors nothing is keeping up to date.
 */
void set_sector_size(App& app, int size);

/// What the Project panel lets a sector's side be. Below this a level becomes a folder of tiny files
/// that the game is always loading, and above it the nine it holds are most of any world.
inline constexpr int kMinSectorSize = 32;
inline constexpr int kMaxSectorSize = 4096;

/// Starts exporting every member level in sectors, from its file on disk
void export_all_sectors(App& app);

/**
 * @brief Edit > Refresh collision from tiles: the union of the visible tile layers' collision masks
 *
 * Adds a collision layer if the level has none, and records how many cells changed in
 * <code>CollisionRefresh::changed</code>. <code>CollisionRefresh::mode</code> says whether what the
 * layer already holds is replaced or only added to.
 */
void refresh_collision(App& app);

/**
 * @brief A "Deselect all" button (disabled with nothing selected); empties the palette selection
 *
 * <code>id</code> says who is drawing it, since several batch contexts draw one and two of them
 * share a window; it never shows, so it is a word for the section rather than a label.
 */
bool deselect_all_button(App& app, const char* id);

/// Fills <code>out</code> (an arena-backed grid) with the selected tiles as the palette lays them
/// out, empty where a cell of the rectangle is not selected; false if nothing is selected
bool palette_layout(const App& app, level::Grid<level::TileRef>& out);

/**
 * @brief The tiles one application of the paint tool writes, laid out as the palette has them
 *
 * A chosen tile group (App::group) is stamped first of all, since it is a thing the user named;
 * then, with two or more tiles selected in the palette, the selection's layout (so a multi-tile
 * object keeps its shape; cells the selection skips are left alone), otherwise the paint stamp: one
 * tile, or the rectangle a palette drag picked. False if there is no tile to paint with.
 */
bool paint_stamp(const App& app, level::Grid<level::TileRef>& out);

/// The chosen tile group (<code>App::group</code>), or nullptr if none is chosen or it has gone
const level::TileGroup* chosen_group(const App& app);

/// Fills <code>out</code> with the chosen tile group's cells; false if none is chosen
bool group_stamp(const App& app, level::Grid<level::TileRef>& out);

/**
 * @brief Chooses the group <code>group</code> of the open tileset to be stamped, or clears the choice
 *
 * A group and the palette selection are two answers to "what does a stamp write?", so choosing one
 * empties the other, and choosing a group reaches for the paint tool as a palette click does.
 */
void choose_group(App& app, level::GroupId group);

/// Segment <code>i</code> of a '/'-separated path, or empty past the end
std::string_view path_segment(std::string_view path, std::size_t i);

/// How many '/'-separated segments <code>path</code> has (none for an empty path)
std::size_t path_segments(std::string_view path);

/**
 * @brief The tileset's groups in the order a folder tree draws them: by folder, then by name
 *
 * Returned in <code>arena</code>. Sorting by the folder string puts a folder's own groups before
 * its subfolders' ("nature" < "nature/trees"), which is what lets <code>group_tree</code> walk the
 * order once instead of building a tree of nodes.
 */
memory::Vector<level::GroupId> group_order(const level::TileSet& tileset, memory::Arena& arena);

/// The first <code>n</code> '/'-separated segments of <code>path</code> ("a/b/c", 2 -> "a/b")
std::string_view path_prefix(std::string_view path, std::size_t n);

/**
 * @brief Every folder the tileset's groups are filed under, and every folder those lie in, sorted
 *
 * "nature/trees" lists "nature" too, since that is a folder in the tree whether or not a group sits
 * in it directly. Returned in <code>arena</code>, as views into the groups' folder names, so they
 * hold only until a group is re-filed. The top level is not listed.
 */
memory::Vector<std::string_view> group_folders(const level::TileSet& tileset, memory::Arena& arena);

/**
 * @brief Draws <code>count</code> groups of <code>order</code> as a folder tree, leaves through <code>fn</code>
 *
 * <code>fn(level::GroupId)</code> draws one group's own row, so the Tile groups window and the
 * Scatter tab share the tree and differ only in what a leaf looks like. <code>folder(path)</code> is
 * called right after each folder's tree node is submitted, with the folder's whole path, so a caller
 * can hang a drag source, a drop target or a menu on that node; the Scatter tab passes nothing.
 * <code>depth</code> is how many of the folder's segments have already been consumed, so a call
 * starts at 0; the run of groups at each segment is contiguous because <code>order</code> is sorted,
 * which is the whole trick.
 */
template <typename Fn, typename FolderFn>
void group_tree(
  const level::TileSet& tileset,
  const level::GroupId* order,
  std::size_t count,
  std::size_t depth,
  Fn&& fn,
  FolderFn&& folder)
{
  std::size_t i = 0;
  // A folder's own groups come first, then each subfolder as one run
  while (i < count and path_segments(tileset.groups[order[i]].folder.view()) == depth)
  {
    fn(order[i]);
    ++i;
  }
  while (i < count)
  {
    const std::string_view segment = path_segment(tileset.groups[order[i]].folder.view(), depth);
    std::size_t end = i;
    while (end < count and path_segment(tileset.groups[order[end]].folder.view(), depth) == segment)
    {
      ++end;
    }
    const bool open =
      ImGui::TreeNode(format<128>("%.*s##folder%zu_%zu", static_cast<int>(segment.size()), segment.data(), depth, i));
    folder(path_prefix(tileset.groups[order[i]].folder.view(), depth + 1));
    if (open)
    {
      group_tree(tileset, order + i, end - i, depth + 1, fn, folder);
      ImGui::TreePop();
    }
    i = end;
  }
}

/// <code>group_tree</code> with nothing hung on the folder nodes
template <typename Fn>
void group_tree(
  const level::TileSet& tileset,
  const level::GroupId* order,
  std::size_t count,
  std::size_t depth,
  Fn&& fn)
{
  group_tree(tileset, order, count, depth, std::forward<Fn>(fn), [](std::string_view) {});
}

/**
 * @brief Renames group <code>group</code> of the open tileset, carrying every scatter object naming it along
 *
 * The model does the work (<code>project::rename_group</code>); this reports a refusal, marks the
 * project modified and says how many scatter objects followed, since they are in another panel.
 */
bool rename_group(App& app, level::GroupId group, std::string_view name);

/// Files group <code>group</code> of the open tileset under <code>folder</code> (tidied); what the
/// row's "Move to" menu and a drop of the row onto a folder both do
bool move_group(App& app, level::GroupId group, std::string_view folder);

/// Moves folder <code>from</code> of the open tileset, and every folder inside it, into
/// <code>into</code> (see <code>level::move_group_folder</code>); what a dropped folder does
bool move_group_folder(App& app, std::string_view from, std::string_view into);

/// Footprint of <code>paint_stamp</code>, without building it (for the cursor's hover preview)
level::Extents stamp_extents(const App& app);

/// Auto-tiling terrain the tile being painted belongs to, or <code>level::kNoTerrain</code>
level::TerrainId auto_tile_terrain(const App& app);

/**
 * @brief Tiles the cells one stroke of the Auto tool painted, from whichever rules apply
 *
 * The tile being painted decides which: the auto-tiling terrain it belongs to
 * (<code>auto_tile_terrain</code>), which prescribes edges and inner/outer corners, or else the WFC
 * adjacency rules, scored against each cell's neighbors, as the fallback. Records what the stroke
 * did in <code>App::auto_tile_status</code>; <code>layer</code> must be a tile layer.
 */
void auto_tile_stroke(App& app, std::size_t layer, const level::Cell* painted, std::size_t count);

/// A small delete button for the start of a row; returns true when clicked
bool delete_button(const char* tooltip);

/// Asks to delete something: a confirmation dialog follows, or with Shift held it is deleted at the
/// end of the frame (never while a panel is iterating over what's being deleted)
void request_delete(App& app, const PendingDelete& request);

/// Shows the confirmation dialog and applies confirmed deletes (once per frame, after the panels)
void process_deletes(App& app);

/// Texture and UV rectangle of a tile; false if it has no loaded texture
bool tile_uv(const App& app, level::TileRef tile, ImTextureID& texture, ImVec2& uv0, ImVec2& uv1);

/// Draws tile <code>tile</code> of tileset <code>ts</code> as an ImGui image of the given size
void tile_image(const App& app, level::TileRef tile, float size);

/**
 * @brief Scrolls the window being drawn so that <code>from</code>..<code>to</code>, on screen, is in the middle of it
 *
 * Along each axis only if it is not all in view, and never the windows around it.
 *
 * @return false if the window is not being drawn, so that it is still to be done
 */
bool scroll_into_view(const ImVec2& from, const ImVec2& to);

/**
 * @brief Draws tile group <code>group</code> of tileset <code>tileset</code> as one picture, as it is stamped
 *
 * The cells are drawn edge to edge at the tiles' own aspect, each over the ground part split out
 * of it, so a house looks like the house in the atlas; a hole is left empty. The whole picture is
 * scaled to fit <code>max_extent</code> pixels on its longer side, at no more than
 * <code>max_cell</code> pixels a cell, so a large group still fits a tooltip and a small one is not
 * blown up into a blur. Draws nothing, and returns false, if the tileset has no loaded texture.
 */
bool group_image(const App& app, std::size_t tileset, const level::TileGroup& group, float max_extent, float max_cell);

/// ImGui texture id of a texture
inline ImTextureID texture_id(const Texture& t) { return static_cast<ImTextureID>(t.id); }

/// Combo box over a serialized enum's names; returns true if changed
template <typename EnumT> bool enum_combo(const char* label, EnumT& value)
{
  bool changed = false;
  if (ImGui::BeginCombo(label, enum_name(value).data()))
  {
    for (std::size_t i = 0; i < EnumNames<EnumT>::kNames.size(); ++i)
    {
      if (ImGui::Selectable(EnumNames<EnumT>::kNames[i].data(), static_cast<std::size_t>(value) == i))
      {
        value = static_cast<EnumT>(i);
        changed = true;
      }
    }
    ImGui::EndCombo();
  }
  return changed;
}

/// Combo box over a catalog (semantics/materials); returns true if changed
template <typename CatalogT> bool catalog_combo(const char* label, const CatalogT& catalog, std::uint16_t& id)
{
  bool changed = false;
  const char* preview = (id < catalog.size()) ? catalog[id].name.c_str() : "?";
  if (ImGui::BeginCombo(label, preview))
  {
    for (std::size_t i = 0; i < catalog.size(); ++i)
    {
      // A retired entry keeps its id so the cells still holding it mean something, but nothing new
      // should be given it
      if (catalog[i].retired)
      {
        continue;
      }
      ImGui::PushID(static_cast<int>(i));
      const auto& c = catalog[i].color;
      ImGui::ColorButton(
        "##c",
        ImVec4{c.r / 255.0F, c.g / 255.0F, c.b / 255.0F, c.a / 255.0F},
        ImGuiColorEditFlags_NoTooltip,
        ImVec2{14, 14});
      ImGui::SameLine();
      if (ImGui::Selectable(catalog[i].name.c_str(), i == id))
      {
        id = static_cast<std::uint16_t>(i);
        changed = true;
      }
      ImGui::PopID();
    }
    ImGui::EndCombo();
  }
  return changed;
}

/**
 * @brief One row of a batch edit: the checkbox saying whether the field is applied, then the field
 *
 * The field is drawn disabled while the checkbox is off. Returns true when the checkbox changed.
 */
template <typename BodyT> bool batch_field(const char* id, bool& on, BodyT&& body)
{
  const bool toggled = ImGui::Checkbox(id, &on);
  ImGui::SameLine();
  ImGui::BeginDisabled(!on);
  body();
  ImGui::EndDisabled();
  return toggled;
}

/// Edits an image::Rgba with an ImGui color picker; returns true if changed
bool color_edit(const char* label, image::Rgba& color);

/**
 * @brief A small "?" button that shows <code>text</code> in a pop-up when clicked, and only then
 *
 * How a panel explains itself: what it is for and how to use it live behind this rather than as
 * text in the panel, so the panel shows its controls and its state and nothing else. Status,
 * results and warnings are not descriptions and stay visible. <code>id</code> scopes the button
 * and its pop-up, since one window may hold several. The text is drawn as is, not formatted.
 * Returns true while the pop-up is open.
 */
bool info_button(const char* id, const char* text);

/// <code>ImGui::SeparatorText(label)</code> with an <code>info_button</code> at the right end of its
/// line, scoped by the label (by what follows "###" in it, when the label carries a count that
/// changes); returns true while the pop-up is open
bool info_header(const char* label, const char* text);

/// Text input over a FixedString; returns true if changed
template <std::size_t N> bool input_text(const char* label, FixedString<N>& s)
{
  return ImGui::InputText(label, s.data, N);
}

}  // namespace lvl::editor
