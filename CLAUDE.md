# lvl

A 2D tile-based game level editor, written in C++20 and built with Bazel. The UI is Dear ImGui:
GLFW + OpenGL 3.3 natively, and Emscripten's GLFW port + WebGL2 in the browser. Level objects live in
an EnTT registry. This file gives context to anyone, human or AI, working on the code. Read it before
making architectural decisions.

## Core tenets

These follow the conventions of `briancairl/gft`, the game these levels are made for. New code must
keep them.

1. **Memory is reserved up front, in arenas.** The editor makes one large allocation (`--memory`,
   default 2 GiB natively / 640 MiB on the web) and carves fixed sub-arenas out of it. Exhausting an
   arena is an assert failure, never a silent heap fallback; operations sized by user input (exports,
   file reads) check first and return a `Status`.
2. **Human-readable formats are the source of truth.** Everything round-trips through JSON. Binary
   is always a *translation* of the same data, and `//tools:lvl_convert` converts either way (the
   JSON → binary → JSON round trip is byte-for-byte stable and tested). **The cells of large grids are
   the exception**: those of a project's levels, and of their sectors, are in binary files that the JSON
   links to ("Cells in binary files"). Everything about a grid but its cells is JSON, the cells may
   always be JSON as well, and `lvl_convert --cells=inline` makes them so, as stable and as tested.
3. **No virtual dispatch.** No `virtual`/`override`/`std::function` in first-party code. Closed sets
   of shapes use `std::variant` + `lvl::overloaded{...}`, a closed `enum` + `switch`, or templates.
   The only function pointers are ones third-party APIs demand (`glfwSetErrorCallback`). Third-party
   libraries may have their own virtual internals (ImGuiFileDialog does); first-party code only calls
   into them.
4. **No exceptions.** First-party targets build with `-fno-exceptions` (`LVL_COPTS`,
   `//bazel:copts.bzl`). Invariant violations use `LVL_ASSERT*`/`LVL_FAIL`, which log the condition,
   the operand values and an explanation, then `std::abort()` (they are not compiled out). Failures
   caused by the user, such as missing files, malformed JSON or images that won't fit, return a
   `lvl::Status`, which is logged and shown in an error popup.
5. **Data-oriented.** Layers are flat planes (`Grid<T>`). Algorithms (noise, watershed, WFC,
   rendering, I/O) are free functions over plain data, and editor systems are free functions over
   `App`.

## How the tenets are upheld

### Memory

`lvl::memory::Arena` (`core/include/lvl/core/memory.hpp`) is gft's bump allocator, with these
additions:

- `push`/`pop` carve 64-byte-aligned sub-arenas.
- `Scope` marks an arena and rewinds it on destruction.
- The newest block can grow or be released in place (`try_resize_bytes`/`release_bytes`).
- `ArenaAllocator<T>` is a stateful std allocator; `memory::Vector<T>` is a `std::vector` that uses
  it.
- Peak usage and a label are tracked for diagnostics.

The editor's layout (`editor/src/app.cpp`, `reserve_memory`):

| arena | use |
|---|---|
| `documents[2]` | the open `level::Level` and a spare. Loads go into the spare and are swapped in on success; `level::reset()` rewinds a document wholesale |
| `projects[2]` | the `project::Project` the open level draws on (catalogs, seasons, tilesets, rule sets) and a spare. A load interns the file's entries into the spare, which is swapped in with the document on success |
| `assets[2]` | decoded atlas images and average tile colors. Reloads decode into the other arena, then swap |
| `undo` | the undo ring (`editor::UndoStack`) |
| `frame` | per-frame scratch, cleared every frame (overlay rebuilds, file listings, mini-preview) |
| `sprites` | decoded sprite atlases, up to `kResidentSpriteAtlases` of them, read in on demand while a sprite window is open |
| `split`, `sprite_split`, `sprite_mask` | what is painted in the Split ground window, on tiles and on sprites, and in the Sprite snow masks window, which has to last between frames |
| `vcs` | the project folder's version history as last read (`vcs::Snapshot`: changes, commits, remotes), kept between frames for the Version control window and cleared on every refresh |
| `sound` | a fifth of everything, divided by `create_sound`: `songs` (the open song, its undo steps, the clipboard), `soundfont` (the project's file, which is played from there) and `output` (the device and its players) |
| `font_tool` | a fiftieth: the tables of the soundfont that the Soundfonts window picks from, and in what is left the one instrument that it plays |
| `dialogue` | a hundredth: the open dialogue and another that a file is read into, the list of those there are, and its undo steps in what is left |
| `behavior` | the same for the open behavior, and the names that its steps may be about |
| `json` | the UI thread's JSON arena |
| `jobs` | split per job by `editor::partition()` into one general arena plus a JSON and a scratch arena per worker; cleared after the job's result is applied. The general arena doubles as level I/O's shared arena (`IoContext::shared`), which is safe because a job's I/O and its other uses of that arena are separate phases |

The EnTT registry uses `ArenaAllocator` (`level::Registry`). Names and paths are inline
`FixedString`s (`Name`, `Path`), so documents never touch the heap. A game object's strings are the
exception: `lvl::Text` (`core/text.hpp`) is 8 bytes naming the one copy its project keeps of that string
(`project::intern_text`), since a wood is thousands of objects that say the same things.

**JSON** works as in gft. `lvl::Json` is an `nlohmann::basic_json` whose allocator draws from the
thread's installed JSON arena, inside a `json::Scope`. Two patches in `//third_party/patches` route
nlohmann's parser/serializer buffers and its value-destruction stack through that allocator. The
first patch is gft's; the second is new, because without it destroying nested values allocated on
the heap. `//core:json_memory_test` checks with a counting `operator new` that parse/edit/dump makes
zero heap allocations. The state is thread-local, so every I/O worker installs its own arena
(`level::io::with_json`).

**Images**: `core/src/image.cpp` compiles stb_image, stb_image_write and stb_image_resize2 with
`STBI_MALLOC` & co. routed into a thread-local scratch arena. Results are copied to a destination
arena, and the two must differ. Image sizes come from user files, so running out of either arena is
a `Status`, not an assert. `image::probe` reads a file's header and estimates the scratch a decode
needs (`Info::scratch_bytes`, checked against stb's real peak in `//core:image_test`). The stb
allocator refuses rather than asserts when scratch runs out. The one-arena `image::load(path, arena,
out)` reserves the pixels, then lends the rest of the arena to the decoder.

Atlas loading (`editor::load_atlases`) probes every atlas and reserves its pixels in the asset arena
first. It then decodes, in parallel, the atlases whose scratch fits side by side in the job's general
arena, each in its own sub-arena. Larger ones decode one at a time with the whole general arena.

**Bitsery** (binary) writes into arena-backed vectors and reads in place from the arena the file was
read into.

Known heap users, which are deliberately out of scope: Dear ImGui's and ImGuiFileDialog's internal
allocations, GL/GLFW, the system's sound library (miniaudio itself is given memory of ours), `std::thread` bookkeeping, and `std::filesystem` in the file dialog.

### Formats

- JSON loaders go through `json::Reader`. It type- and range-checks every value and records the first
  failure with the offending key, instead of letting nlohmann abort under `-fno-exceptions`.
- Floats are written as their shortest round-trip decimal (`json::shortest`).
- Each binary file starts with a header: magic `LVLB`, a kind, and the editor version
  (`core/include/lvl/core/binary.hpp`).
- **That version is the (de)serializer's context** (`binary::Version`), so a `serialize` overload can
  ask `binary::has_version(s, 300)` whether the file it is reading has a field that was appended
  later. Binary files are positional, so appending a field to a type moves no bytes but is simply
  not there in an older file; without the version the read would run off the end. Writing is always
  the newest shape, since it writes `kVersion`. That is what keeps every file an earlier editor
  wrote readable, and `//core:serialization_test` checks it against bytes with an older header.

## Layout

| package | contents |
|---|---|
| `//core` | `logging` (`LVL_LOG_*`, `LVL_ASSERT*`, thread-safe line buffering, log history for the UI), `types` (`FixedString`, `overloaded`), `text` (`Text`: a string stored once, elsewhere), `memory`, `file` (atomic `file::Writer`), `json`, `binary`, `grid_blob` (the cells of grids in a binary file that JSON links to), `jobs` (`parallel_for`, `Background<Job>`, `Progress`, seeded `random`), `image`, `process` (run a program from an argument vector, output captured into an arena, cancellable) |
| `//level` | `model`: `Level`, `Grid<T>`, `Layer` (`LayerKind` → plane type, plus `z_sorted`), tileset slicing and metadata (`TileInfo`, properties, `SeasonalVariant`, `TileGroup` multi-tile stamps), `WfcRules` (side adjacency, plus corner adjacency when `diagonals` is set), `AutoTileRules` (terrains keyed on a neighbor pattern), `StepRules` (terrains keyed on the difference in height level), EnTT objects (portals, regions and their ambient tracks, markers, path nodes/edges). A `Level` is now its settings, layers, path graphs and objects: the tilesets its cells name, the catalogs they index, the seasons it follows and all three kinds of tile rules belong to its `//project`. `for_each_id_cell`/`count_id_cells` and the four `clear_tileset_refs` overloads (one per `Level`/`WfcRules`/`AutoTileRules`/`StepRules`) are the primitives the project drives them through, and `derive_collision`/`derive_materials`/`derive_semantics` take the `TileSets` they read. `weather`: `WeatherEffect` (a sprite sequence tiled across the view, drifting, at an opacity and a rate) and `WeatherPattern` (the `rain_shed` tiers that say which effects draw in which season and what standing in them does), with `tier_at` the lookup a game reads. `sprite`: `SpriteSheet` (named frame sequences cut out of an atlas) and `AnimationSet` (which sequence a gft object plays for each action it performs), in gft's own shapes. `frame_edit`: one collision box and baseline written to some of the frames of many sequences (`FrameEdit`, `FramePick`, `edit_frames`, `summarize_frames`), cutting the grids they are in. `sprite_ground`: the ground cut out of a sheet's sprites (`plan_sprite_ground`, `draw_sprite_ground`, `move_accumulation_mask`, `apply_sprite_ground`, `adopt_ground`). `squash`: several tile layers made into one (`squash_layers`, `plan_squash`, `SquashPick`). `merge`: the same with new tiles drawn so the map looks as it did (`plan_merge`, `draw_merged`, `add_merged`, `squash_merged`, `grow_atlas`). `io`: level/tileset/rules/path files in JSON and binary, and sprite sheets / animation sets / game objects in gft's own JSON. `game_object`: `GameObject`, what stands in the levels, field for field as gft configures it |
| `//project` | `paths`: the folder tree a project owns (`Folder`, `subfolder`/`resolve`/`relativize`, `ensure_tree`, `plan_copy`/`apply_copy` for copying an asset in). `model`: `Project` (the tilesets its levels draw from, the `RuleSet`s they auto-tile with (`find_rules`/`add_rules`/`intern_rules`/`rules_of`/`remove_rules`), the seasons they follow and the semantic/material catalogs their cells index, the tileset/rule-set files it owns, the `ScatterProfile`s its levels are populated from (`find_scatter`/`add_scatter`/`remove_scatter`/`add_scatter_object`/`remove_scatter_object`/`validate_scatter`), the `WeatherEffect`s and `WeatherPattern`s its regions draw their weather from (`find_weather_effect`/`add_weather_effect`/`remove_weather_effect`, the four for patterns, `add_weather_tier`/`remove_weather_tier` and `weather_of`), the `SpriteSheet`s its objects are drawn from and the `AnimationSet`s that bind their actions to sequences (`find_sprite_sheet`/`add_sprite_sheet`/`intern_sprite_sheet`/`remove_sprite_sheet` and the four for sets, plus `find_sequence`/`duplicate_sequence`/`rename_sequence`), and a `LevelEntry` index of its member levels), `portal_link`. `game_objects`: the project's `GameObject`s and the tree they are carried in. `io`: the `project.json` manifest |
| `//procgen` | `noise` (heightmaps), `watershed` (erosion, flow routing, rivers/lakes/tunnels; a river's bed widens with the flow it gathers past the threshold and tapers into the terrain over its banks), `wfc` (solver), `autotile` (`paint_terrain`: a terrain and its border; `autotile`: the WFC-scored fallback), `fill` (`fill_masked`: a whole-map fill masked by the other layers), `scatter` (`scatter`: tile groups and footprints placed over an area, whole and clear of each other; `scatter_groups`: the same for groups alone), `steps` (`terrace`: a heightmap cut into whole levels; `tidy_levels`: squaring them into shapes the tiles can draw; `tile_steps`: the cliffs between them), `shape` (`apply_pyramid`: a mound stamped over a rectangle; `smooth_scalar`/`blurred_at`: a heightmap box-blurred) |
| `//audio` | what there is to hear, around `@lvl_sound` (the engine, a repository of its own that the game uses too). `song`: a song's file (`song_io`), its undo steps (`History`), its notes (`notes.hpp`) and its elements, wires and curves (`song_edit.hpp`). `font_file`: what is in a soundfont of any size, and another with only some of its instruments. `output`: what plays on the sound device, which with reading recordings is `@lvl_sound//playback`, where miniaudio is |
| `//dialogue` | what characters say to each other. `dialogue`: the graph of steps, its editing, its layout and what is wrong with it (`check`). `dialogue_io`: its file, which the game reads. `history`: its undo steps |
| `//behavior` | what objects do by themselves. `behavior`: the tree of steps, its editing, its layout, what each step says of itself (`summary`) and what is wrong with it (`check`). `behavior_io`: its file, which the game reads. `history`: its undo steps |
| `//render` | `preview` (`colorize`: a layer as one RGBA pixel per cell, used by the editor's overlays, the layer export and the mini-preview; a tile's pixel is its atlas tile's alpha-weighted mean color with its mean *coverage* as the alpha, so a part-transparent tile lets the layers under it through there as it does when drawn from the atlas), `compose` (full map PNG, mini-preview, `export_layer_png`) |
| `//editor` | `undo`, `jobs` (background jobs, incl. `RescanProjectJob` and `CompactCatalogsJob`), `style` (ImGui style profiles <-> JSON), `editor` (UI: `app.cpp` menus/jobs/dialogs/demo level, `viewport.cpp` canvas and tools, `panels.cpp`, `generate.cpp` the Generate panel's tabs (heightmap, water-shedding, WFC, fill, scatter, height steps), `panels.cpp` (including the Project panel: members, tilesets, rule sets), `adjacency.cpp` the Tile adjacency rules window, `neighbors.cpp` the pop-out drag-and-drop neighbor editor, `platform.cpp` window/GL/ImGui, `icon.hpp` the window's icon, `file_dialog.cpp` file dialogs, `recent.cpp` the recent levels, `layout.cpp` the UI layout kept between sessions, `deletion.cpp` delete buttons, `split.cpp` the Split ground window and its tiles, `sprite_split.cpp` its sprites, `squash.cpp` the Squash tile layers dialog, `sprites.cpp` the Sprite sheets window, `sprite_mask.cpp` the Sprite snow masks window (`sprite_paint.cpp` is painting on a sheet, which it shares with splitting sprites, and `mask_brush.hpp` what both share with the tiles), `animation.cpp` the Object animations window, `boxes.cpp` the Boxes and baselines window, `weather.cpp` the Weather window, `songs.cpp` the Songs window and the open song's file, `piano_roll.cpp` its notes, `song_curve.cpp` the curve under them, `song_graph.cpp` its wires, `song_game.cpp` what it does about the game and the "~" pop-up, `sound.cpp` playing things and the field that names an audio file, `font_tool.cpp` the Soundfonts window, `game_objects.cpp` what can be done to a game object and how one is drawn, `game_object_list.cpp` the Game objects window and the menu it shares with the map, `game_object_fields.cpp` an object's fields, `version.cpp` the Version control window, `web.cpp` browser file upload/download), `config` (`config_path`/`write_config`: per-user settings files), `lvl` binary, `web` (wasm) |
| `//vcs` | `git`: a project folder's history, kept in the user's own git and limited to the folder (`read_snapshot` and its parsers, `init`, `commit`, `add_remote`, `push`, `restore`) |
| `//tools` | `lvl_convert` |
| `//platform/web` | HTML shell, browser smoke test |
| `//third_party` | BUILD files and patches for `http_archive` dependencies |

### Level I/O and parallelism

`level::save_level`/`load_level` take an `IoContext`: workers, each with a JSON and a scratch arena,
an optional `Progress`, and an optional `shared` arena.

Buffers whose size follows the level's — a whole file's bytes, a layer's encoded text — come from
`shared`, not from a worker's arenas, because a worker's share of memory is `jobs / 2 / workers` and
has nothing to do with how big a level is. Only the calling thread carves `shared` up, so bump
allocation stays single-threaded. Without one, worker 0's scratch is used, which caps a level at one
worker's share.

- **JSON, saving**: layers are written last, one object per line, with their data arrays written as
  text directly. The document is written first, then the layers a *wave* at a time: the calling
  thread carves one sub-arena per layer of the wave out of `shared` (as many of the next layers as
  fit, at least one), workers encode into them in parallel, the wave is written in order and the
  memory reclaimed — so peak use is one wave's text, not the whole level's. `encoded_bound` sizes
  each buffer; it must never be short, since the buffer is its sub-arena's whole capacity and so
  cannot grow. A layer whose text will not fit on its own is encoded straight to the file through a
  `StreamSink`'s small fixed buffer instead (serially, since the writer is), so **no level is too
  big to save**; `encode_layer` is a template over the two sinks and writes the same bytes to either.
- **JSON, loading**: a scanner finds each layer's span, and the rest of the document is parsed on the
  calling thread (with `"layers": []`). Then the layer headers are read, also on the calling thread,
  because `add_layer` allocates the plane from the document arena, which is single-threaded. The
  workers then scan the cells straight into those planes — no staging copy, so nothing a worker holds
  is sized by the level. A layer's *data array* never goes through the DOM, as it is never written
  through one: a DOM of the cells costs several times what the cells do. Only the header is parsed,
  from the object with `"data": []` in place of the cells.
- **Linked cells** (see below) are read by the same workers, each from the file straight into the plane.
- **Binary**: a Bitsery metadata block, then raw per-layer chunks with FNV-1a checksums
  computed/verified in parallel. Loading reads the chunks in place, so the whole file stays resident
  in `shared`.

The one buffer still sized by the level is the file's own text when loading, which must fit `shared`.
Lifting that means a scanner that works from disk plus ranged reads, so for the very largest levels
JSON load, not save, is the wall.

#### Cells in binary files

Where a layer has `"data"`, and a sector's layer `"runs"`, JSON may have a link instead of an array
(`core/grid_blob.hpp`):

```json
"data": {"blob": "forest.9f3c21aa.grid", "bytes": 3844, "checksum": "0d4a1185", "encoding": "raw",
         "offset": 16, "size": [31, 31], "type": "i32"}
```

- **What a project has is saved this way**: its member levels, and the sectors made of them. A **standalone** file
  has its cells in it, being all there is to it, and so does a level that the browser hands over as a download
  (`SaveLevelJob::cells`). `level::CellStorage` is how to ask for either. **Loading takes both**, layer by layer, so
  every older file opens, and is saved with links the next time.
- The name is that of a file in the same folder, never a path. `"encoding"` is `"raw"`, or `"runs"` of a cell and how
  many times over (a u32), whichever is smaller. Tiles are `i32` (-1 for none), collision `u8`, ids and height levels
  `u16` and scalars `f32`; a sector's scalars are the whole steps that they always were there, as `u16`.
- **A level's is named after what is in it** (`name_for`), so saving never writes over the file that the JSON on disk
  links to. It is written first, then the JSON is renamed into place, and only then is the one before removed: cut
  short anywhere, there is a whole level on disk. The next save clears away what that left behind.
- **`remove_unlinked` removes only what nothing links to**: a name that this level could have given, which is nowhere
  in any other file of the folder. Somebody who copies a level's JSON beside it has two levels with the same cells.
- A level with the same cells has the same file, so a change to anything else is a change to the JSON alone. The two go
  into a version together and come back together, since those are of the whole project folder.
- A sector's is `<x>_<y>.grid`. It needs no such care: there is no index while sectors are being written.
- Nothing is staged on either side. A grid is *measured* first (its encoding, size and checksum, in parallel), so that
  links and the file's name are known before there is a file, and then written.
- **gft reads these** with a reader of its own, and its `core/grid_blob.hpp` has the same format. Changing it means
  changing both; each tests its own against the same bytes, put together by hand (`//core:grid_blob_test`).

Catalogs, seasons and tilesets are referenced by name in JSON. Standalone tileset/WFC/path files carry
the catalog entries they use and are remapped by name on load.

**`level::LevelScope` says how much of what a level draws on goes into its own file.** A level
references its project's catalogs, seasons, tilesets and rule sets by id, so the file has to say
which of them it carries.

- `kStandalone` writes them all, so the file reads back on its own into a project it fills in as it
  goes. It is the default, it is what `//tools:lvl_convert` emits and what exporting a level writes,
  and it is byte-for-byte what a level file has always been -- a file handed to someone else should
  work.
- `kProject` writes only what the level owns: its settings, path graphs, objects and layers. The
  manifest carries the rest, so the file is smaller and a project's levels cannot drift apart.
  Loading one needs a project that already holds the shared data, and its cells are read as the
  project ids they are.

Loading accepts either: a file that carries the shared sections **replaces** the project's with them
(each section, not just some -- that is why the JSON loader clears the tilesets as the seasons and
the three rule kinds already did), and one that does not leaves the project untouched. In binary the
two are different file kinds, `binary::Kind::kLevel` and `kProjectLevel`, so a reader knows which
shape the metadata block has before decoding it; `Meta::shared` carries that and is itself never
serialized.

### Sectors, for the game

A big level is more than a game should hold at once, so a project can export its levels in
**sectors**: squares of `Project::sector_size` cells (`sector_size` in the manifest, absent and 0 for
off; 640 when first turned on), of which gft keeps the 3x3 around the player. **Nothing about how lvl
holds or saves a level changes**: `levels/<name>.json` is still the source of truth, and
`sectors/<level file's stem>/` is made from it, as `artifacts/` is, and never read back.

- `index.json` (`"lvl-sectors"`) is everything about the level but its cells: settings, sector size
  and count, paths, portals, markers, regions, and the layers' headers, each tile layer with its
  `palette` -- the distinct cell codes (tileset * 65536 + tile) it uses, ascending, which is what lets
  the game build its tiles before reading any cell. Only what the game draws, collides with
  or seeds its weather from is there: visible tile layers, and collision and level layers and the
  first heightmap whether visible or not. A level layer has the `cell_range` of its cells over the
  whole level, which is what the game fits the heightmap onto.
- `<x>_<y>.json` (`"lvl-sector"`) is one sector's cells: per layer, `runs` of `value, count` in row
  order over the sector. A layer blank over the sector is left out, and the level's last column and
  row of sectors are only as big as what is left. **What only the game's weather wants comes last**: what it
  starts with (`humidity`, `accumulation`, `moisture`), in `steps` of a thousandth, and then the heightmap, so
  the game, which wants it once for its weather, stops short of it every other time. Its heights are
  whole numbers, 0 to `steps` over the `cell_range` its header gives; a flat one is left out. The `runs` are
  links into `<x>_<y>.grid` unless asked otherwise, and `"layer"` always comes before them.

`level::save_sectors` writes them, a sector per worker, removes the sectors of a previous export that
no longer exist, and writes the index last. The manifest names it (`LevelEntry::sectors`), which is
how gft knows to stream that level. **Saving a member level exports it too** while the project has a
sector size (`SaveLevelJob`), so what the game reads cannot fall behind the level; the Project panel's
"Sectors for the game" turns it on, sets the size, and exports every level at once
(`ExportSectorsJob`), as does `lvl_convert <project> --sectors[=N]`. The size to pick is a trade: the
game holds nine sectors, so 640 is 1920x1920 cells and saves nothing on a level smaller than that.
Unlike `artifacts/`, version control does not leave the folder out, since a game checked out from
the repository needs it.

The format is shared with another repository. Changing it means changing gft's
`data/sector_stream.cpp` and `data/lvl/level.cpp`, and regenerating its `sector_fixture`, which is
written by this exporter.

### Editor jobs

Long operations are concrete job types (`editor/include/lvl/editor/jobs.hpp`) with `run(Progress&)`,
held in `JobSlot` (a `std::variant` of `jobs::Background<...>`). `prepare_job<T>()` partitions the
jobs arena; `start_job()` launches the job. While it runs, a modal progress dialog with Cancel blocks
editing, so jobs may read the document without locks. `finish_job()` applies results on the UI thread
(with undo snapshots). Generators copy inputs into the job's arena and the UI thread copies results
back. On the web there are no pthreads, so jobs run synchronously.

### File dialogs

`editor/src/file_dialog.cpp` wraps aiekick/ImGuiFileDialog (features chosen with defines in
`//third_party:imgui_file_dialog.BUILD`). Each `FileAction` gets a title, file-type filters and, for
saves, a suggested name and overwrite confirmation. The places pane has three groups:
- **Places** (fixed, rebuilt on each open): Home (or `/work` in the browser), the working directory,
  the open level's folder and the settings folder.
- **Bookmarks**: user-editable, serialized to `config_path("file_dialog_places.txt")`.
- **Devices**.

**Each action says which of the project's folders its files belong in** (`Setup::folder`), so the
table in `file_dialog.cpp` is where "where does this kind of file live?" is answered: a level opens
in `levels/`, an atlas in `assets/atlases/`, a seed image in `assets/images/`, a tileset in
`tilesets/`, rules in `rules/`, a scatter profile in `scatter/`, game objects in `objects/`, path graphs in `paths/`, a region's ambient track and
what a material or a weather effect sounds like in `assets/audio/`, a song in `songs/`, a sound in `sounds/`, a dialogue in `dialogues/`, a behavior in `behaviors/`, a
soundfont in `assets/soundfonts/`, every PNG
export in `artifacts/`. The
folder is created on demand, so one the user deleted does not make the dialog open nowhere. Saving a
level offers `levels/` even when the open level's file is somewhere else, because a save into the
tree is what makes it a member; the name it already has is still what is suggested.

Only two actions belong to no folder of the open project: a **project manifest**, since putting one
somewhere is what *makes* a project there, so it cannot open inside one; and a **style profile**,
which is a per-user setting rather than part of any project. Those open where the dialog was last
used, and choosing a file elsewhere in one of the project actions does not move that remembered
folder. With no project folder yet every action falls back to the folder the open level lives in and
then to the working directory -- the behaviour before projects, and still what a bare level file
gets -- and every action updates the remembered folder again, since they all share it.

### Projects

A project is a **folder** with a fixed sub-folder tree, and everything it needs lives inside it, so
the whole folder can be moved, copied or committed as one thing. Its manifest is always
`project.json` in the root, which makes "is this a project folder?" one existence check
(`project::is_project_root`).

```
shoreline/                 the project root; its name is the project's default name
  project.json             the manifest
  levels/                  one file per level ("lvl-level"), and beside each the cells it links to (*.grid)
  tilesets/                one file per tileset ("lvl-tileset")
  rules/                   one file per rule set ("lvl-wfc": WFC + auto-tiling + height steps)
  scatter/                 one file per scatter profile ("lvl-scatter")
  sprites/                 one file per sprite sheet, in gft's own shape
  animation/               one file per animation set, in gft's own shape
  objects/                 objects.json: every game object of the project, in gft's own shape
  paths/                   exported/imported path graphs ("lvl-paths")
  assets/
    atlases/               tileset atlas images, copied in on import
    images/                heightmap seed images and layer image imports
    audio/                 what regions, materials and weather effects sound like, copied in on import
    soundfonts/            what the project's songs and MIDI files are played with
  songs/                   one file per song ("lvl-song", *.song.json)
  sounds/                  one file per sound made here (the same format, *.sound.json)
  dialogues/               one file per dialogue ("lvl-dialogue", *.dialogue.json)
  behaviors/               one file per behavior ("lvl-behavior", *.behavior.json)
  artifacts/               PNG exports: the full map, the mini-preview, layer images
  sectors/                 levels cut up for the game to stream, one folder each (made from levels/)
```

`project::Folder` names those folders and `subfolder`/`resolve`/`relativize` compose paths against
the root. Every path a project file stores is **relative to the root** with `/` separators, whatever
the platform; a path that stays absolute is one that points outside the tree, which is how a
deliberately external reference is expressed. Composing a path can overflow a `Path`, and the inputs
are the user's, so those functions return a `Status` rather than truncating: a truncated path would
name a different file. `ensure_tree` creates the whole tree and is idempotent.

**Assets are copied in, not linked.** Choosing an atlas or a seed image from outside the project
goes through `plan_copy`, which says where the copy would land (`assets/atlases/` or
`assets/images/`), whether it would be renamed around a different file of that name (`forest.png` ->
`forest-2.png`), and whether the identical bytes are already there — so the confirmation dialog can
say exactly what will happen before `apply_copy` does it.

`plan_copy` makes **both** the source and the root absolute against the working directory before it
compares them (`absolute_path`). Either can be relative -- a source is whatever the user gave, a
root is wherever the manifest was written -- and neither can be compared with the other until they
are in the same frame of reference. Resolving the source against the *root* instead reads
`forest.png` as `<root>/forest.png`, so an outside file looks like one already inside and is stored
under a path that names nothing.

**Every read of a stored asset path goes through `project::resolve` first**, because the path is
relative to the project *root* and the process working directory is wherever the editor was started
-- so the two are not the same folder and resolving against the wrong one simply fails to find the
file. `editor::load_atlases` resolves each tileset's atlas (for both the probe and the decode),
`//tools:lvl_convert` resolves it the same way, and the heightmap's seed image is resolved on the UI
thread before `HeightmapJob` starts, since a job has no project to resolve it against. `resolve`
passes an absolute path through unchanged, which is what a deliberately external reference is, and
with an empty root it leaves the path alone -- so a bare level file behaves as it always did. The
working directory is deliberately **not** changed to the root: a `chdir` would silently re-point the
recent-files list, the dialog's remembered folder and every relative path on the command line.

An atlas that will not load is not logged -- it draws red in the Tilesets panel -- so the scripted
session checks `App::assets::status` itself after the atlas it copied in is reloaded (smoke step
38), which is the one thing that would otherwise let this break again unnoticed.

`editor::request_import` is the gate: it plans the copy and, for a file outside the tree, records an
`App::pending_import` that `import_prompt` draws as a modal beside the other prompts — **Copy into
the project** (what Enter takes), **Link in place** or **Cancel**. Three cases never reach it: a
file already inside the tree is relativized and stored, a project with no folder yet has nowhere to
copy to so the path is stored as it is, and nothing is stored at all until the user answers.

What the prompt says comes from the plan rather than from a guess: "it will be copied to X", "a
different file of that name is already there, so the copy will be X-2", or "the same bytes are
already at X, which will be used". **Link in place** is deliberately offered, because a reference
may point outside on purpose — and the Project panel then lists every such reference in amber with a
**Copy in** button (`copy_asset_into_project`, the same prompt), which is how a project built with
outside references is made self-contained afterwards.

**The manifest is always JSON**, the one deliberate exception to "binary is a translation of the
same data": it is a few kilobytes of names, never on a hot path, and a fixed name is what makes the
existence check work. Levels, tilesets, rule sets and path graphs keep both formats. The manifest
never stores the project's own location — `Project::root` comes from where the file was read, and
`save_project` sets it from where the manifest is written, so writing one somewhere else moves the
project there and a moved folder still works.

**The tilesets and rule sets are not in the manifest; it names their files.** `save_project` writes
each one through the standalone `lvl-tileset` and `lvl-wfc` formats the editor already imports and
exports, and `load_project` reads them back. That is what those formats existing buys:
per-tileset and per-rule-set diffs stay small, and a project is a folder of files a person can read
rather than one large document. `Project::tileset_files`/`rule_files` are parallel to `tilesets` and
to `rules` — where each one is written and was read from. A part with no file yet gets one
from its name (`project_file`: anything a file name should not hold becomes `-`, so
`cliffs / rock!` gives `tilesets/cliffs-rock.tileset.json`), and that choice is recorded, so
renaming a tileset does not move its file or orphan the one the manifest already names.

They are read **in the order the manifest lists them**, because each one appends and so takes the
next id — the ids the member levels' cells hold. A tileset file that will not load therefore fails
the whole project instead of being skipped, since skipping it would shift every id after it.

**Only one level is ever resident**, because a level carries whole grid planes and a project may
hold many. The others are an index: a `LevelEntry` each, holding the name, the file, the grid size
and the names of the level's portals and markers. That is enough to list the project, to offer a
portal a destination, and to say whether a link still resolves (`portal_link` ->
`kResolved`/`kSelf`/`kUnknownLevel`/`kUnknownPortal`/`kNoPortal`) without loading one sibling. Opening a project
reads one small file. The portal/marker names live in one flat `object_names` table that each entry
spans into; it is reserved to `kMaxObjectNames` up front and never grown, so the rebuild every level
save does reuses the same block instead of leaving the old one behind in the bump arena.
`set_level_objects` is that rebuild, and `remove_level` compacts the table the same way.

Levels address each other **by name**, not by path, so moving a level's file within `levels/` does
not break the portals pointing at it. `Portal::target_level` is a `Name` into the index.

**A file still carries that field `Path`-wide**, because it held a path before projects and a path
does not fit a `Name`. `PortalRecord::target_level_field` is the wire form, and
`level::migrate_portal_targets` (called by both loaders, before `restore`) turns it into a member's
name: a string that already names a member is kept, a path is matched to the member whose file has
that name (`find_level_by_file_name`), and anything else is reduced to the file name's stem -- what
the level would have been called -- and logged as a **warning**. A portal that does not resolve is
something to fix in the editor, not a reason to refuse the file.

**The open level is a member, and the index follows it.** `editor::refresh_level_entry` runs
whenever a level is saved or loaded: it finds the member by name (how levels address each other),
falling back to the file so a level saved under a new name takes the new name rather than becoming a
second member, adds it if it is new, and rebuilds what the index says -- the grid size and the names
of its portals and markers, read from the live registry. It marks the project modified only when
the index now says something *different*, compared before the name table is rebuilt: it runs on
every load as well as every save, and loading a member re-reads what the manifest already said, so
a project must not report unsaved changes merely for having been opened. That is also what makes a bare level file
open as a single-member project, with no "no project" branch anywhere.

In the editor the two destination fields are **combos, not text boxes**, which is the point: a typed
path was indistinguishable from a working link. The target level is picked from the project's
members (plus "(this level)"), and the target portal from the live registry when the destination is
this level -- so a portal made this session is offered before any save -- or from that member's name
span otherwise, which is what a project knows about a level it has not loaded. `portal_link_of`
answers whether a link can be followed, `link_message` says what is missing, and a dangling portal
draws red in the objects list and in the viewport with that message as its tooltip. A value naming
nothing is still listed, red and disabled, so it can be seen and replaced rather than silently
dropped.

**A level with no portal is half a destination, and is as red as a dangling one** (`LinkState::kNoPortal`):
the game goes to a portal and never to a level as such, so it leads nowhere. It used to read as a working
link. Choosing a level therefore chooses its portal too where there is only one (`aim_portal`). A portal with
neither is only arrived at, and the list says so.

**Where the player ends up is the business of the portal they come out of**, as the way they face is
(`Portal::exit`): `Portal::arrival_offset`, in cells from the middle of its area (`arrival_of`), so it goes
along when the portal is moved. It is the middle until something else is said. A portal's properties have it as
numbers, with "In front" for a cell clear of it on the side it faces (`offset_in_front`); once it is not the
middle it is drawn as a point joined to the portal, and the selected portal's can be dragged. In JSON it is an
optional `"arrival_offset"`, left out at the middle, and in binary it is behind `binary::has_version(s, 2400)`.

**A portal may have a door** (`Portal::door`), which is a static of its level by name: the game lets nobody in while
that is anything but `Active`, and shuts it behind whoever comes *out of* the portal. It is an optional `"door"`
beside the offset, in both formats. It is chosen from the level's statics of type `Portal`, nearest first, or from
any of them by typing some of the name, and the selected portal is joined to its door on the map.

- `door_problem` says what is wrong with one: no such static, one in another level, or one that starts shut and has
  no `Active` animation, so never opens. The portal is then red as a dangling one is (`portal_problem` is both).
- Renaming the static takes the portals of the **open** level along (`editor::rename_game_object`). Those of
  another level are not in memory to be changed, and are red when it is next opened. Deleting it leaves them dangling.

**The Project panel** (View > Project) lists the members -- each with its grid size, portal count
and file, red when the file is not where the manifest says -- with Open, rename, and a delete button
that removes the member from the index and leaves its file on disk. The open level is shown as
"(open)" and renamed through its own settings rather than here, since it is the document. Below it
are the tilesets and the rule sets, each rule set with a delete button and the one this level uses
marked. "Add a level..." records an existing file as a member; "Rescan" runs `RescanProjectJob`.

**A member level is saved in project scope**, so the manifest stays the one authority for the
catalogs, seasons, tilesets and rules its cells name and the project's levels cannot drift apart. A
level with no project folder is saved standalone, as a level file has always been. That is also why
Ctrl+S writes the **manifest first and synchronously**, then starts the level save: a member's file
means nothing without the manifest, and writing it first keeps the two out of each other's way.

**And it is written again afterwards when the save changed the index**, because writing it first
cannot record what the save is about to do. Saving into the tree is what *makes* a level a member,
and the index -- which file holds which level, with its size and its portal and marker names -- lives
only in the manifest. Writing the manifest before the member exists leaves nothing on disk saying
the two belong together, so the level comes back a stranger to its project, and it is a
project-scope file, so the tilesets, catalogs and rules its cells name are not in it either. The
paths that never wrote a manifest at all -- Save As, and the Save button of the quit and switch
prompts -- lost the association the same way. So `add_member` reports whether the index now holds
anything different, and `finish_job` writes the manifest when it does and the project has a home on
disk. A plain re-save of an existing member changes nothing in the index and writes no manifest.

**That write, and the deferred switch, happen at the tail of `finish_job`, after the job slot is
cleared.** A finished job still occupies `App::job` while its result is applied, and both of these
need the slot: the manifest write goes through `small_io` and a switch starts a `LoadLevelJob`, and
`prepare_job`/`small_io` refuse while anything is in flight. "Save and switch" used to call
`switch_to_level` from inside that handler, so it saved and then reported "another operation is
still running" instead of switching. The manifest is written before the switch, since the switch's
job would otherwise displace it.

**Switching level** goes through `request_switch`, which uses the same prompt quitting does, since
the open document is about to be replaced either way (Save and switch / Discard and switch /
Cancel). The load itself is `LoadLevelJob` with `keep_project` set: a member carries none of the
shared sections, so it is read into the open project rather than the spare and `finish_job` does not
swap the project. `decode_atlases` is a separate flag because the two are separate questions: a
switch leaves the tilesets as the same objects, so **the atlases are not decoded again** -- not
re-decoding them on every switch is most of the point of the project owning them -- while opening a
project has just read new tilesets in and needs them. Both are one job, because only one job runs at
a time: opening a project reads the manifest synchronously and then loads its first member with
`decode_atlases` on, rather than starting an atlas job the level load would have displaced.

**Opening a level file opens the project it is in.** A member level is saved in project scope, so
its file carries none of the tilesets, catalogs or rules its cells name -- the manifest is the
authority for those. Reading such a file into a spare project, which is what every level open once
did, therefore gives a level with *no tilesets at all*: the commonest way to lose them, and reached
by File > Open (whose dialog opens in the project's own `levels/`), by Open recent and by naming the
file on the command line. So `FileAction::kOpenLevel` first asks which project the file belongs to.
`editor::enclosing_project` answers it by walking up from the file testing each folder with
`project::is_project_root` -- a project is where its manifest is, so that is one existence check per
level of the walk, and a path with no separator starts at the working directory. Three outcomes:
the file is in the project already open, so it loads as a member (`keep_project`, and the atlases
are already decoded); it is in a *different* project, whose manifest is read first through the same
`read_manifest` that File > Open project uses and then the level loads as a member with
`decode_atlases` on, since the tilesets are new; or it is in no project at all, which is the bare
standalone file that brings a project with it, as it always has.

**That last case clears `App::project_path`**, in `finish_job` where the spare project is swapped
in. Leaving the old manifest named there is what made the next Ctrl+S write a *member* file -- one
with its shared sections stripped out -- into a project that is no longer open, which is how a
standalone level loses its tilesets permanently rather than only for a session.

**`decode_atlases` is what the caller expected, not what happened.** A file in the tree may still
turn out to carry its own shared sections (one recorded by "Add a level..." before it was ever saved
as a member), and loading one *replaces* the project's tilesets whatever the caller assumed, leaving
the textures and tile colors describing tilesets that are gone. So `level::load_level` takes an
optional `LevelScope* carried` and says which shape the file turned out to be -- the `tilesets` key
in JSON, the `binary::Kind` in binary -- and `LoadLevelJob::run` decodes on `decode_atlases` **or**
`kStandalone`.

**Importing a tileset brings its atlas with it.** A tileset file stores its atlas path as the
project it was exported from stored it: relative to *that* root. Resolved against this project's
root it names a file that is not there, so the atlas drew red and the only way on was the "..."
button -- the import leaving half the job undone, since the file does say which image it wants. So
`editor::adopt_tileset_atlas` looks for it nearest first: as stored against this root (already
fine), then as stored and then by bare name beside the file the tileset came from, then as stored
against the project *that* file is in. The first candidate that exists goes through
`request_import`, so one inside this tree is stored relative to the root with nothing asked and one
outside raises the same copy-into-the-project prompt that choosing an atlas by hand does -- and the
reload is skipped while that prompt is up, since decoding a path about to be replaced would only
warn about a file that was never going to be the atlas. Nothing found leaves the stored path alone,
and the red status in the Tilesets panel is then the right report. Importing a tileset marks the
**project** modified as well as the level, since the tilesets are the project's.

**New project / Open project / Save project** are synchronous rather than jobs: a manifest and the
files it names are kilobytes and never on a hot path. What needs a job is the level that follows,
which is `LoadLevelJob` as it stands. A new project is made by choosing where `project.json` goes,
rather than by picking a folder: that needs no directory-picking mode and matches `save_project`,
which takes the project to be wherever its manifest is written.

**The dialog suggests a folder of its own**, `<level name>/project.json` rather than a bare
`project.json` (`project::project_file` slug-ifies the level's name, so any name the user gave it
makes a file name). The tree is created beside the manifest, so accepting a bare `project.json`
scatters `levels/`, `tilesets/`, `assets/` and the rest into whatever folder the dialog happened to
be in, which is recoverable only by hand. It is only a suggestion -- the folder can be renamed or
dropped in the name box like any other part of a save name.

**New project keeps the project the open level draws on** and gives it a home on disk -- it creates
the tree, names the project after the folder if it has no name yet, and writes the manifest. It
deliberately does *not* replace it with an empty one (which is what `project::create_project` does,
for a caller that wants that): making a project out of the level you have open must not throw away
the tilesets, catalogs and rules its cells name. The level is not a member until it is saved into
the tree.

`App::project_path` and `App::project_modified` sit beside `App::path` and `App::modified`. The two
pairs are separate because the two things are saved separately -- editing a tileset or a rule set
changes the project, not the level that happens to be open -- and the title's star, the quit prompt
and the browser's "leave site?" prompt all mean "either has changes".

**What the project's levels share is marked through `shared_data_modified`**: tilesets, rule sets, seasons and the
catalogs. It marks the open level always, and the project where there is a manifest to write. With no project folder
the level's own file is what carries them, and a project marked then would never be saved, nor its star go away.
Marking the level alone is what lost such an edit: "Save and quit" and "Save and switch" write the manifest only if
the project has changed.

### A new level in an open project

**File > New with a project open makes a new member of that project** (`request_new_level` ->
`new_member_level`), keeping the project exactly as it is -- its tilesets and their decoded atlases,
catalogs, rule sets and the other members -- and carrying the rule set the open level used on to
the new one. It is **saved into `levels/` at once**, as `levels/<name>.json` (or `-2`, `-3`... when
a file of that name is already there, since it might belong to a level the index does not list),
because saving into the tree is what makes a level a member: `finish_job` sees the index grow and
writes the manifest, so the project lists it without another Ctrl+S. The dialog says which file the
level will get and refuses a name a member already has -- members are addressed by name, and
`add_member` finds one by name first, so a second "untitled" would quietly take over the first
one's entry. The suggested name is made unique the same way (`unique_level_name`).

With no project open, New is what it always was: `new_level` empties the project with the level.
**`new_level` also forgets the manifest** (`App::project_path`), and that is the bug it fixes:
it used to empty the project and leave the old manifest named, so the next Ctrl+S -- which writes
the manifest first -- wrote an empty project over the one on disk, losing its tilesets, catalogs,
rules and member index. "New demo level" goes through `new_level` and is covered by the same
change.

**New goes through the unsaved-changes prompt** ("Save them before starting a new level?"), the
one switching uses, since the open document is about to be replaced either way:
`App::new_after_save` / `App::new_settings` stand beside `switch_to`, and the tail of `finish_job`
creates the level once a "Save and switch" save has gone through. It used to replace unsaved work
without asking. Cancelling the save dialog that prompt opened now cancels the switch or the new
level too, rather than leaving it armed for whatever the user saved next.

### Version control

A project is a folder of human-readable files with a fixed layout, which is what git is for -- so
the editor's version control is **the git the user already has**, driven from the
**Version control** window (View > Version control, or File > Version control...), rather than a
version store of lvl's own. `//vcs:git` is a thin, typed layer over it.

**Everything is limited to the project folder.** Every command is `git -C <root> ... -- .`: a
project may sit inside a larger repository -- a game's, beside its code -- and a commit made from
the editor must never sweep up anything outside it, nor a restore touch it. That is why a commit
is `git add -A -- .` **and** `git commit -- .`: the pathspec on the commit leaves anything the user
had staged elsewhere staged and uncommitted. The window says where the project sits in a larger
repository when it does.

**Credentials are the environment's.** A push uses whatever is already set up (an ssh agent, a
credential helper, `gh auth`); lvl does not ask for or store any. Prompting is turned off
(`GIT_TERMINAL_PROMPT=0`, and ssh in batch mode unless the user set `GIT_SSH_COMMAND`), so a
missing credential is an error message rather than a job waiting forever for a password nobody can
type. A branch with no upstream is pushed to the first remote with `-u ... HEAD`, and tracks it
from then on; the window adds a remote when there is none, since a fresh repository has none.

**git is run, never a shell.** `core/process` starts a program with `posix_spawnp` from an argument
vector, so a commit message or a remote URL is one argument whatever it holds, and the arguments
that are the user's are refused when git would read them as options. Standard input is `/dev/null`,
both streams are captured into buffers carved out of an arena up front (output past them is dropped
and reported, never grown into), and the program runs in its own process group so the progress
dialog's Cancel ends git **and** the ssh it started. In the browser there are no processes:
`process::kAvailable` is false, `run` returns an error, and the menu items are not drawn.

**Reading the history is synchronous; changing it is a job.** `vcs::read_snapshot` (a rev-parse, a
porcelain-v2 status, a log and the remotes, each parsed by a function the tests feed fixed text) runs
on the UI thread whenever the window draws while `VersionWindow::stale`, capturing into the frame
arena and keeping the parsed `Snapshot` in `Memory::vcs`. It is a few small processes, like the
synchronous manifest reads -- and it only runs while the window is open. Anything that may have
written into the project folder marks it stale: every finished job and every manifest write.
`GitJob` (`GitOperation::kInit`/`kCommit`/`kAddRemote`/`kPush`/`kRestore`) is what changes it,
since a push waits on the network and a commit runs the user's hooks.

The window shows the branch and how it stands against its upstream, the remote, **the changes since
the last version** (with a warning and a Save button while the editor has unsaved work, since that
is not in the files yet), a message box and Commit, and **the history** of versions that touched the
project. Starting version control writes a `.gitignore` leaving `artifacts/` out unless one exists
(the PNG exports are made from the levels, so versioning them only bloats every diff) -- a checkbox,
on by default.

**A restore rewrites the files, not the history.** Right-clicking a version offers to restore it:
`git restore --source=<hash> --staged --worktree -- .` puts the project's files back as they were
(files added since are removed, untracked ones left alone), as changes to commit -- so a restore is
itself a version, and undoing one is restoring the version before it. It is refused while the
editor has unsaved changes or the folder has uncommitted ones, since those would be lost, and the
confirmation (a modal opened at window level, since one cannot open inside a menu) says so. Once
it has run the tail of `finish_job` **reopens the project** from the restored files, coming back to
the level that was open if the restored project still has it (`App::reopen_level`, which
File > Open project consults once).

### Starting up

Started with nothing named on the command line, the editor raises a **start-up prompt**
(`editor::welcome_prompt`, `App::welcome`): the recent *projects* that are still on disk, each named
by its folder, plus **New project...** and **Open project...**. That is the one question start-up
has an answer to, and the manifest is always called the same thing, so reaching a project through
File > Open would otherwise have the user navigating to a folder to pick a file whose name they
already know.

It is deliberately an **escape rather than a gate**: **Not now** (and Escape) leaves the blank level
the editor has always started with, and New project turns that into a project at any time. It never
appears when a level, a manifest or a project folder was named, nor after `--demo`, because those
have already said what to work on. Choosing something clears `App::welcome` *before* the action
runs, so the file dialog does not open underneath the modal; a job in flight or an open dialog
clears it too, so the prompt cannot sit over the progress dialog.

The scripted session (`--smoke`) is **not** exempt: step 0 checks the prompt came up and that making
a level puts it away, so the one path a user takes is the path the test takes.

### Recent levels and projects

File > Open recent lists the last `RecentFiles::kCapacity` (10) levels **and projects** opened or
saved, newest first. A project is what you reopen, so opening or creating one records its manifest
beside the levels; the stored format is unchanged (one path per line), because a manifest is told
from a level by the same check the command line uses -- its file name is `project.json`. Such an
entry is listed by its *folder* (every manifest is called the same thing) and marked "(project)",
and choosing it opens the project, which goes on to load its first member. `editor/src/recent.cpp` keeps the list in `App::recent` (fixed `Path`s, so no heap) and
writes it to `config_path("recent_files.txt")` as one path per line whenever it changes; it is read
back the first time the menu is drawn or an entry is recorded. `finish_job` records a path once a
level load or save succeeds, and drops one whose load failed, so a file that has gone away leaves
the list when it is next tried; until then the menu shows it disabled. "Clear the list" empties it.
Choosing a level entry replaces the open document just as "Open..." does.

The positional command-line argument takes a level, a project manifest or a project **folder**, told
apart by whether there is a `project.json` to be found -- one existence check, because a project is
where its manifest is. `--project=DIR` is the same thing said explicitly, through the same code.

### The UI layout

Where every window is docked, and which windows are open, is kept between sessions in
`config_path("layout.ini")` (`editor/src/layout.cpp`); in the browser, whose file system is gone
with the tab, it is the page's `localStorage` (`web::stored_layout`/`store_layout`).

**ImGui is not let write the file itself** (`io.IniFilename` is null on every platform). It would
write `imgui.ini` into whatever folder the editor was started from -- for `bazel run` a runfiles
folder -- which is a different file for every way of starting it, so the layout seemed not to be
kept at all. `load_layout` reads the file once, before the first frame, and `save_layout` writes it
through `write_config` (atomic, and it makes the settings folder) whenever ImGui says the layout
has changed, and once more on the way out (`shutdown`). A layout found in `./imgui.ini` and nowhere
else is taken over once, so nobody loses the one they had.

**Which windows are open is the editor's half, and rides in the same file.** A panel being open is
an App flag (`App::panels`, and the `open` of the Split ground, Sprite sheets, Sprite snow masks, Object animations,
Boxes and baselines, Weather, Songs, Soundfonts, Dialogues, Behaviors, Version control and Game objects windows, and `App::properties_window`), which ImGui never sees -- so ImGui's own file alone
brings every closed panel back next session. A settings handler (one of the function pointers ImGui
demands) writes them as a `[lvl][Windows]` section, `key=0|1`, one key per window. The keys are
never renamed, and an unknown key or a malformed line is skipped, so a file from a build with more
or fewer windows still reads. ImGui does not know when one of those flags changes either, so
`save_layout` compares them with what was last read or written (`Layout::saved_windows`, a bit
each) and marks the layout dirty itself -- which writes it a few seconds later, as a moved splitter
is.

The dock tree is built by `dock_layout` only when the layout that was read has none (a first run).
**View > Reset layout** (`Layout::reset`) builds it again at the top of the next frame and puts the
default set of windows back (`reset_layout_windows`), which is the way out of a layout that has
gone wrong now that one outlives the session.

### Quitting

The main loop runs until `App::exit`. Every way of quitting goes through `request_exit()`: the
window's close button (the GLFW close flag is taken back with `cancel_close()` each frame), File >
Quit, and `--frames`/`--smoke`, which force it. With unsaved changes (`App::modified`) it shows the
"Unsaved changes" prompt instead: Save (`save_and_exit()`: exit once the save job succeeds; with no
path yet, via the save dialog, and cancelling that dialog cancels quitting), Quit without saving,
or Cancel. In the browser, `web::set_unsaved_changes()` arms the page's `beforeunload` "leave site?"
prompt while there are unsaved changes.

### Tile groups

A **tile group** is a named thing drawn across several tiles -- a house, a tree, a rock -- stamped
onto the map as one thing. A group lives **in the tileset** (`level::TileGroup`,
`level/tileset.hpp`), not in a level or a rule set, because every tile it names is one of that
tileset's: so it travels with the atlas it was cut from, it is written by the standalone
`lvl-tileset` file a project already saves each tileset through, and removing the tileset takes its
groups with it without any level or rule set having to be renumbered.

The footprint is a rectangle and its cells are `size.count()` tile indices in **row-major order in
the tileset's one flat `group_cells` table**, which each entry spans into -- the same shape the
project's level index uses for its object names, so adding a group does not leave the last block
behind in a bump arena. A cell holding `kNoTileIndex` is a **hole**: a tree's bounding box has
corners the tree does not fill, and stamping must leave what is under them alone rather than erase
it. `set_group` adds one (replacing the group of that name, so a footprint that changed size does
not strand its old cells), `remove_group` compacts the table the later groups span into, and
`validate_groups` is what a file goes through -- the table is always written packed and in the order
the groups are listed, so a file whose groups do not span it exactly cannot say which cells are
whose, and a group reading another group's cells is worse than a tileset with no groups, so all of
them are dropped. `reslice` keeps a group's shape and holes the cells whose tiles the atlas no
longer has, since re-slicing is how a tile size is corrected and the correction usually brings them
back.

**A group is filed under a folder** (`TileGroup::folder`, `/`-separated, empty for the top level),
so a tileset with a hundred groups can be picked through as a tree rather than scrolled. The folder
is organisation and deliberately **not** part of the group's identity: a group is found by name
(`find_group`) and a scatter profile names it, so re-filing one breaks nothing that points at it,
and `set_group` keeps the folder when it replaces a group -- re-taking it from the palette changes
its tiles, not where it belongs.

`editor::group_order` sorts the groups by folder and then by name, which puts a folder's own groups
before its subfolders' ("nature" < "nature/trees") and is what lets `group_tree` walk that order
once, recursing per path segment, instead of building a tree of nodes: the run of groups sharing a
segment is contiguous. The leaf row is a callback, so the Tile groups window and the Scatter tab
share the tree and differ only in what a leaf looks like.

**Groups are re-filed by dragging them, and renamed through a prompt.** In the Tile groups window a
group row or a whole folder node is dragged: onto a folder files it inside that folder, onto a group
files it beside that group, and onto the empty part of the list brings it to the top level. A
folder keeps its own name and takes every subfolder with it (`level::move_group_folder`:
"nature/trees" dropped on "props" is "props/trees"), and a folder dropped into itself is refused
rather than flattened. The top level is a custom drop target over the list's whole rect, which
works because ImGui hands a drop to the **smallest** target under the mouse -- so a refused drop on
a folder is still *claimed* there (with no highlight), or the background would take it and move the
folder to the top level instead. Drops are recorded while the tree is drawn and applied after it,
since `group_tree` finds where each folder's run ends by comparing folders mid-walk. `group_tree`
takes a second callback for that, called right after each folder's node with its whole path; the
Scatter tab passes nothing.

A group row's right-click menu has **Rename...** and **Move to**: every folder in the tree
(`editor::group_folders`, the ancestors of a folder included, since "nature" is a folder whether or
not a group sits in it directly), the top level, and a field for a new one, '/'-separated. A
folder only exists while a group is filed in it, so "new folder" means moving a group there. Every
folder written goes through `level::normalize_folder` (segments trimmed, empty ones dropped), since
a trailing '/' would be a folder nobody can see; the chosen group's Folder field tidies once
editing ends rather than per keystroke, which would eat the '/' before a subfolder. Renaming is
`project::rename_group`, which refuses a name the tileset already has and **rewrites every scatter
object naming the group** in that tileset, as `rename_sequence` does its bindings -- a scatter
profile names its group, so a rename that left it behind would be a delete. It is a prompt rather
than a field edited in place for the same reason the sequence rename is, so the chosen group's
section has a "Rename..." button instead of its old inline Name field, which could give two groups
one name.

In the editor they are the **Tile groups window** (View > Tile groups, or the "Tile groups..."
button in the Tilesets panel, which is what says how many the chosen tileset has): a window of its
own rather than a section of the Tilesets panel, because the tree, the chosen group's preview and
the "new group" fields together grow taller than the palette can spare -- and the palette is what
they are used beside, since a group is made out of the palette selection. It repeats the tileset
combo, so it stands on its own wherever it is docked, and choosing a tileset in either place is the
same `App::tileset`. **Making one comes first**: "From the palette selection" and the name and
folder it gets are at the top, since that is what the palette beside the window is for, and the
listing below them is a bordered child that **scrolls** (and can be dragged taller or shorter), so
a tileset with many groups does not push the chosen group's preview off the bottom. The listing is
the tree with a delete button per row, and under it the chosen group drawn as it will be stamped,
with its name and folder. Taking one from the palette is how a group is made -- the palette is
already how several tiles are picked and already how they are laid out, so the house in the atlas
is the house on the map, holes included.

**Shift+G in the Tilesets panel** asks for a group without leaving it: `App::new_group_prompt`
raises `new_group_popup`, the same name and folder fields and the same "add" with a preview of the
selection, and **no listing** -- the point is to name what is selected in the palette right now,
and the palette is in the window underneath. The key belongs to the Tilesets panel (it fires only
while that window or a child of it has focus) rather than to the global shortcuts, for the same
reason; the shortcut table now ignores a shifted key, so Shift+G is no longer also the Fill tool's
`G`. Choosing a group sets `App::group` (a
`GroupSelection`: a tileset and a `GroupId`), and **`paint_stamp` returns it before anything else**,
which is the whole of the stamping work: the paint tool, the hover footprint and the hover outline
of the cells a stamp writes all go through that one function. A group and the palette selection are
two answers to "what does a stamp write?", so choosing a group empties the selection, clicking in
the palette clears the group, and Ctrl+Shift+A clears both; the toolbar names the chosen group while
the Paint tool is active, since a stamp is not visible on the canvas until it is painted.

**The palette boxes them**, so which tiles a group is made of is visible without picking the group:
the Palette header's **Groups** toggle (beside the overlay toggles) draws each group's tiles as one
box in a color of its own, labelled with the group's name. The color follows the group's *name*,
through a small fixed set that deliberately leaves out the selection's yellow -- so a group keeps
its color when another is added before it or removed, which is what makes the box worth reading as
an identity, and a box is never mistaken for the selection drawn over the same tiles. A group's
cells are tile *indices* and need not sit together in the palette, so the box is drawn side by side
rather than as a bounding rectangle: a side is drawn wherever the palette cell next to it is not
the same group's. Tiles that do sit together come out as one box (an L-shaped group draws an L),
and ones that do not are boxed where they are instead of being joined by a rectangle that would
claim tiles belong when they do not. A hole in the footprint is not one of the group's tiles, so it
is not boxed either.

Groups are tileset data, so adding, renaming or removing one marks the **project** modified rather
than the level, and like the other tile metadata it is not undoable. Stamping is an ordinary layer
edit and is.

### Palette overlays

Tile metadata is edited one tile (or one selection) at a time, so "which tiles have I not given a
material yet?" is otherwise answered by clicking through the atlas. The Palette header's **Overlay**
toggles -- collision, semantic type, material, with one opacity slider -- draw that metadata over
the atlas itself (`App::palette_overlay`, a `PaletteOverlay`).

The overlays that are on divide each tile into **equal stripes**, in the order the struct declares
them, so several can be read at once; one alone takes the whole tile. A collision stripe fills the
quadrants the mask marks solid, in the quadrants' own places, and rings the stripe when the mask
carries any of the flags (platform/trigger/sight-blocker), which belong to no one quadrant. A
semantic or material stripe is the catalog entry's own color.

**A tile the overlay has nothing to say about is marked, not left bare**, since the gaps are the
point: the stripe is dimmed and struck through in pink. A *retired* catalog entry counts as a gap,
as it does everywhere else (`render::colorize` draws it transparent), rather than a color the user
can no longer pick. The stripes are colors, so while any overlay is on the palette's hover tooltip
names each one's entry, with "none" in pink where there is none.

The overlay draws **under** the slicing grid and the selection, so turning one on never hides what
is selected.

### Palette selection and batch tile edits

A plain click or drag in the tileset palette picks one tile or a rectangle of them (the paint stamp,
`App::paint`) as before. Ctrl+click toggles tiles and shift+click extends from the last one clicked,
which builds `App::selection` (a `TileSelection`: one bit per tile of one tileset, plus the anchor).
`editor/src/selection.cpp` reads it: `selected_tiles` (the indices, in an arena), `selection_bounds`
(the palette rectangle they span) and `palette_layout` (the selection as a `Grid<TileRef>` laid out
as in the palette). Every batch context draws the same `deselect_all_button` (the palette header,
Batch edit, and both WFC sections), and Edit > Deselect all tiles / Ctrl+Shift+A empties it from
anywhere.

With two or more tiles selected, the paint tool writes them all at once, in the relative positions
the palette gives them (a tree of 3x3 tiles stays a tree), so the selection is both what a batch
edit applies to and what painting stamps. `paint_stamp` builds that stamp — the selection's layout
when two or more tiles are selected, otherwise `App::paint`'s one tile or palette rectangle — and
`stamp_extents` is its footprint, for the cursor's hover preview. A cell the stamp leaves empty (a
hole in the selection) keeps what is under it. The stamp's top-left corner sits at the cursor, it is
built once per stroke application in the frame arena, and the brush radius applies only when the
stamp is a single tile. The eyedropper empties the selection, so the tile it picks is what paints.

With two or more tiles selected, "Batch edit" at the bottom of the Tile metadata panel writes
metadata to all of them at once: each field (semantic type, material, hidden, collision, snow mask, a
key/value property to set or a key to remove) is behind a checkbox saying whether it is applied, and
"Take from tile N" fills the fields from the tile shown above. `level::apply_edit(tileset, TileEdit,
tiles, count)` does the writing; like the single-tile fields, it is not undoable.

### Three kinds of tile adjacency rules

The **project** holds all three, as one `project::RuleSet`, and the "Tile adjacency rules" window has a tab
for each. They are one set because they are used as one: a terrain's border tiles, a cliff's step
tiles and the WFC tiles beside them all come from the same tileset. The set's name is `wfc.name` --
the one the rules file already carries -- so there is no second name to keep in step.

**A project holds a list of sets, and a level names the one it uses** (`Level::rules`), because its
levels differ by biome: a cave tileset and an overworld tileset want separate adjacency graphs,
separate terrains and separate cliff art. One global set would force every tile of every tileset
into one WFC graph, and "only what the layout shows" would then forbid cross-biome neighbours
between levels that never touch. A project always holds at least one set, as it always holds at
least one season, so `project::rules_of(project, level)` always resolves -- to the set the level
names, or the first when it names none or names one that has gone, which is what a level written
before the sets were plural gets. `editor::rule_set(app)` is that lookup for the open level, and is
what every panel reads.

`Level::rules` is deliberately **not** part of `Settings`: it is a reference to the project rather
than a setting of the level, and the two formats carry it differently. A standalone file carries its
rules, which name themselves, so the loader takes the level's set name from what it read and no new
field is needed; only a project-scope file has to say which set it means, and it does so at the
document's top level in JSON and in the `kProjectLevel`-only branch of the binary metadata block.
Both of those are places no file written before now has bytes in, so `Settings` keeps its layout and
every existing `.lvlb` still reads.

Reading a rule-set file interns the set **by name** (`project::intern_rules`), so reading the same
file twice does not leave two. The project's blank starting set is deliberately *not* taken over by
the first set read in: "the project has one empty set" cannot tell that set apart from one the user
has just added and not filled yet, so the second rules file read into a project would silently
replace the first. A project that has only ever had rules imported therefore keeps an unused set,
which the user can remove -- the cost of the other way round is losing a rule set without saying
so. For the same reason the manifest rebuilds `rule_files` from where the sets actually landed
rather than assuming they come back in order, and refuses two files holding a set of the same name.

- **WFC** (`level::WfcRules`): a permission relation on pairs, per direction -- what *may* sit next
  to what. The WFC generator solves it over a region.
- **Auto-tiling** (`level::AutoTileRules`, `level/auto_tile_rules.hpp`): terrains, each keying its
  tiles on the pattern of like neighbors around a cell.

- **Height steps** (`level::StepRules`, `level/step_rules.hpp`): terrains keyed on how a cell's
  height *level* compares with its neighbors', which is what draws a cliff.

They are not interchangeable, and the second exists because the first cannot prescribe inner and
outer corners. A WFC cell's legal tiles are the conjunction of independent per-direction
constraints, while picking a corner needs a predicate over the *joint* pattern of the eight
neighbors; in a real tileset the north-east and north-west outer corners and the north edge permit
the same tiles on every side, so no set of `allowed(a, b, d)` facts separates them. WFC is also
permissive and weight-random, while auto-tiling must be a function: one pattern, one tile.

A terrain's `NeighborMask` has one bit per `Direction`, set where the neighbor holds the same
terrain (Wang/blob tiling). `Neighborhood::kSides` counts the four sides (16 patterns, which a
nine-slice covers); `kBlob` also counts a corner wherever both of its sides are terrain (47
patterns), which is what tells inner from outer corners.

Several tiles may share a pattern: they are its *pool*, and a cell picks one by a hash of its
position, so a terrain's middle can be a handful of tiles that scatter over an area and stay put
when it is repainted (`resolve(terrain, mask, key)`, `add_variant`). Where a terrain has no tile for
a pattern, `resolve` falls back to the nearest one it does have, ranking **the four sides above the
corners** — a side counts for more than every corner together, since the sides are what place a
tile. Without that a thirteen-tile set answers an edge with a tile meant for another edge that
happens to share corners, which is the usual way auto-tiling looks subtly wrong.

`learn_from_layout` reads one palette selection: a 3x3 nine-slice, a 2x2 inner-corner block among
the tiles it did not take, and anything left over beside them as further middles — so the whole
thirteen-tile set is one selection (the blocks side by side), and the blocks can still be taken one
at a time. A layout of a single tile is the middle. `expand` is how far past what the user paints
the terrain reaches: 1 (the default) means painting a cell lays its middle tile and borders the ring
around it; 0 means the painted cells take the edge tiles themselves.

**A block's shape cannot say three things, so the Auto-tiling tab has toggles for them**
(`level::AutoTileArrangement`, held as `App::terrain_layout`, read through
`editor::take_terrain_layout`, which the tab's button and the scripted session both call):

- **Which side of the nine-slice the inner corners are on** (`InnerCornerSide`: right, left, below,
  above). A dragged rectangle selects every cell in it, spare tiles beside the 2x2 included, so
  with the inner corners on the left the first full 3x3 in reading order is the 2x2 and its spares
  plus a column of the nine-slice -- taken as the nine-slice without a word. The nine-slice is
  therefore searched for from the side *away* from the inner corners, so it is the 3x3 flush
  against that side; right and below are the plain reading order, which is what was always done.
- **Which end of the nine-slice they line up with** (`InnerCornerAlign`): beside it, its top or its
  bottom; above or below it, its left or its right, and the tab's labels follow the side. It is
  the same trap along the other axis: the spare cell beside the 2x2 is selected too, so a 2x2 lined
  up with the bottom, searched for from the top, is the spare tile and its own top row. The 2x2 is
  searched for from the end the toggle names.
- **Which way the inner corners face** (`InnerCornerFacing`). *Out*, the default: each tile is
  missing the corner it sits at in the block, so the four drawn together are a cross. *In*: each is
  missing the corner nearest the middle of the block, so the four drawn together are a small hole.
  Tilesets ship both, and read the wrong way every inner corner lands in the diagonally opposite
  slot. `inner_corner_mask` is the one table of the two.

The toggles are drawn before anything is selected, so they can be set first. The slots are a list
of patterns rather than a block, so there is no layout to redraw: they show where each tile landed.

Terrains follow tileset removal, and travel in the level files and in the standalone rules file
(which carries both kinds), remapped by tileset name.

### Height steps

Ground cut into whole levels, with a cliff wherever two levels meet. This mirrors how gft tiles its
worlds (`getSlopeFromBumpCode` in gft's `game/src/data/world.cpp`), so what the editor draws is what
the game will draw -- and since gft works the tiling out from the per-cell height it reads, what a
level really owes the game is the **levels**, not the tiles.

- **`LayerKind::kLevel`** is the integer height level per cell, an `IdGrid` plane like the semantic
  and material layers. `procgen::terrace` cuts a heightmap into it, either into a given number of
  bands or into bands of a given height (`TerraceMode`), over the heightmap's own range unless one
  is given. `skew` makes the bands a geometric series rather than equal ones: below 1 each band is
  thinner than the one below it, so the ground is cut finely towards the top and coarsely at the
  bottom, which is what gives a skyline more steps as it rises. By count the bands still divide the
  range exactly however they are skewed; by rate a skew below 1 makes them converge, so a tall
  enough map runs into `max_level`. It is an ordinary layer, so the levels can be touched up by
  hand and are saved. A level is painted like an id rather than a height (`Paint::level`), since
  the terraces are discrete and a brush's falloff would have nothing to round to; once a stroke,
  fill or rectangle on the level layer the steps are drawn from is done, `editor::levels_edited`
  adds the layers of any new level and redraws the steps, under the same "Redraw the tiles too"
  setting cutting does. It waits for the stroke to end because a cell's tile follows from all
  eight neighbors, so a half-painted stroke would draw cliffs the next cell takes away. Drawing
  also clears the `step <k>` layers of levels the cells have dropped out of, so lowering the top
  level leaves no cliffs standing.
- **`level::StepType`** is the vocabulary: 18 tiles, which are two nine-slices -- *outward* (the
  step-ups: the rim of ground standing above its neighbors, its edges, its convex corners and the
  flat middle) and *inward* (the step-downs: where that rim turns back on itself around a hole).
  A tileset may lay them out in any of three shapes (`level::StepLayout`): three across and six
  down with an outward row and an inward row alternating, which is how gft's own sheets hold them;
  six across and three down with the two nine-slices side by side; or three across and six down
  with one nine-slice over the other. `level::StepOrder` says which nine-slice comes first (left,
  or on top), and the two together are a `level::StepArrangement`, which `step_type_at` and
  `learn_step_layout` read a block through.

  **The size of a block cannot say which arrangement it is** -- gft's alternating rows and one
  nine-slice over the other are both 3x6, and either size may put the step-ups first or second --
  so the rules window's Height steps tab has **toggles** for it: "Step-ups left / right" for a 6x3
  block and "Alternating rows (gft) / Step-ups above / Step-ups beneath" for a 3x6 one
  (`App::step_wide_order`, `App::step_tall`, read through `editor::step_arrangement`). gft's
  alternating rows are offered only step-ups first, since that is the one order gft has. The
  toggles follow the shape the slots are drawn in, so they can be set before a block is taken, and
  the slots are drawn in that shape and order, so they sit as the tileset does.
- **`level::step_type_of`** is gft's table, ported. Each neighbor is *level with*, *below* or *above*
  this cell, and the tile follows from the whole eight-neighbor pattern. Every one of gft's cases
  leaves the "a neighbor is above me" group empty, so the table reduces to a map from "which
  neighbors are below me" to a tile, and a cell with anything above it is `kFlat`: **only the higher
  side of a step is drawn**, and the ground at the foot of a cliff stays plain. Patterns the table
  does not name are `kFlat` too, as they are in gft.
- **`procgen::tidy_levels`** squares the terraces off, and is what makes the rest work. The table
  names 20 of the 255 ways a cell's neighbors can stand below it, so a heightmap cut straight into
  levels is full of shapes with no tile: one-cell spurs and notches, and -- the larger half of it --
  45-degree boundaries, which a staircase with one-cell treads is. Morphology alone cannot remove
  those, since a diagonal edge is two cells wide everywhere.

  The pass works on the **upper sets** (the cells at level k or above), built from the top down and
  unioned with the terrace above *before* being cleaned, so they stay nested and their unions are
  squared off too. Each one gets an opening (spurs narrower than `min_feature` go), a closing
  (notches fill), a **snap** to a lattice of `min_feature` blocks where each block goes the way its
  cells vote, and a pass that fills blocks meeting only at a corner. A table-driven **repair**
  (`square_corners`) then backstops it, growing a terrace a cell at a time until `step_type_of` has
  an answer; `tile_steps` counts whatever is still left as `unexpressed`.

  **The band between one terrace and the next is held open too** (`terrace_ledge`). That band is
  the tread of the step and is what is actually seen; where it pinches to a single cell the two
  cliffs are drawn hard against each other, with no plain ground between them and nowhere for the
  border of the upper terrace to go -- which is wrong to look at and a pattern the auto-tiling has
  no answer for either. A single cell of a terrace jutting out anywhere is the same fault. So each
  upper set must contain the one above it grown by `min_feature` cells (never fewer than 2, since
  one of them is the cliff itself), which leaves at least one cell of plain ground between
  consecutive cliffs on every side and corner. `tile_steps` counts what is left as `pinched`,
  exactly as it counts `unexpressed`.

  The fix **grows the lower terrace** rather than cutting the upper one. Shrinking the terrace
  above leaves a notch that the repair fills straight back, so the two passes trade the cell
  forever; growing cascades downward only -- the band is itself at level k, so level k-1 must
  clear it in turn -- which is the stepped pyramid the rule is asking for. The grown set goes into
  the mask *before* the morphology, so the lattice squares the ledge off with everything else, and
  `Morphology::ledge` tops up afterwards whatever the opening or the vote took back; it runs in
  the repair's own bounded loop, since each answers the other and both only ever grow.

  It costs less of the terrain than it sounds. On a 64x64 Perlin map it moves 4% of the cells at
  three bands, 7% at five and 14% at eight, no peak is lost, and no cell moves by more than a
  level or two.

  **Voting a block at a time is the point.** The repair on its own cascades: raising a cell to fix
  a 45-degree boundary makes offenders of its neighbors, and a diagonal carries that along its
  whole length, so valleys flood -- on a 96x96 map of five terraces it moved half the cells and
  raised some by four levels. A block is decided once, by what was already there, so it cannot
  cascade: the same map moves 6% of its cells, none by more than one level.

  Two things it is honest about rather than promising. The lattice is anchored at the grid's origin
  (choosing a phase per terrace was tried and is worse, because terraces on different phases do not
  nest squarely), so a feature exactly `min_feature` wide lying across the blocks can still be
  voted away -- `min_feature` is a preference, not a guarantee. And the four inward corner tiles
  draw a single-cell notch perfectly well, so the repair may leave one that a two-cell smoothing
  would fill again: the repair alone is a fixed point, the whole pass with smoothing on is not.
- **`procgen::tile_steps`** draws a level layer with those tiles, **one tile layer per height
  level**. They have to be separate: a cliff tile is transparent where the terrace below shows
  through it, which is how these tilesets are cut, so the terraces are composited rather than
  flattened into one plane. Stacked in order, level 0 at the bottom, they come out right.

  Layer k draws the cells at level k or above: the middle of that ground flat, its rim edges and
  corners, and everything below it cleared, so re-running after the levels change leaves nothing
  behind. Level 0 therefore covers the whole map and is flat throughout, which is the opaque base
  the rest composite over. Within one layer the only question is whether a neighbor is part of the
  same ground, so no cell is ever "above" another: that is what the stacking expresses. Cells off
  the grid count as part of it, so the map's edge is not a cliff.

  **The layers follow the levels, not the terrains.** A terrain only says which tiles a level is
  drawn in (`level::step_terrain_at`), so one terrain covering every level is the ordinary case and
  several let the art change with height -- grass cliffs low down, rock higher up. Cells at a level
  no terrain covers are counted in `untermed` and left alone.

  In the editor a level's layer is the tile layer named `step <k>` (`editor::step_layer_of`), and
  `editor::add_step_layers` adds the missing ones lowest first. Cutting the heightmap into levels
  adds them and draws them in the one call, since it is the levels that say how many are wanted.

- **Only the tile visual is split.** The collision mask -- and any other per-cell data a level
  keeps, semantics and materials among them -- stays a single flat layer, because it follows from
  the levels rather than from any one terrace. It is optional and re-runnable: `StepCollision::kBelow` marks the cells
  at the foot of every cliff solid (leaving the ground on top walkable), `kAbove` marks its edge
  instead. Either
  way it sets `collision::kSolid` where a step is and clears it where there is none, leaving the
  other bits of the mask alone, so recutting the levels never leaves a wall where the cliff has
  gone.

Generate > Height steps runs the passes (`editor::apply_terrace`, which tidies as well unless that
is turned off, and `editor::apply_steps`), and recutting the levels redraws the tiles unless that is
turned off. The tidy's options are checkboxes there, "Terrace ledges" among them, and the panel
reports what the tidy moved, how many cells the tiles still cannot express, and how many cells have
a terrace drawn hard against the one above.

### Shaping a heightmap by hand

Noise makes terrain that looks like terrain, which is not the same thing as terrain the tiles can
draw. So once there is a heightmap, two operations are what shape it: a **mound** stamped over a
rectangle, and a **smoothing** pass over one (`//procgen:shape`). Both are free functions over the
one plane, instant even on a large map, and neither reads anything but the heightmap.

**`procgen::apply_pyramid`** writes a mound over a rectangle -- the whole grid, or the select tool's
region. The rectangle *is* the base: its center is the peak and its rim is `base`, and the distance
is normalized per axis, so an oblong rectangle gives an oblong mound. The base is the rectangle **as
asked for rather than as clipped**, so a mound running off the map is the part of one that fits
rather than a whole one squeezed into what is left.

`ShapeKind` is how the distance is measured, and that is the whole of the shape: Chebyshev gives a
square pyramid, Euclidean a cone, Manhattan a diamond. **The square one is the point.** The
Chebyshev distance is constant along a square ring, so a pyramid cut into levels is nested squares
-- which is exactly the shape `tidy_levels` would otherwise have to square off, and every corner of
it is one `level::step_type_of` has a tile for. `steps` cuts the slope into that many flat rings,
quantized to `steps + 1` heights with the innermost exactly `peak` and the outermost exactly `base`,
so a stepped pyramid is already the terraces it will be cut into; `//procgen:procgen_test` checks
that one terraced and tiled comes out with `unexpressed` and `pinched` both 0 and nothing for the
repair or the ledge rule to do. `plateau` is how far out the flat top reaches and `rounded` eases the
slope off at both ends.

`ShapeBlend` is how the mound meets what is already there, and all five are worth having:
`kReplace`, `kAdd`, `kMax` (so a mound never digs into higher ground), `kMin`, and `kMultiply` --
which scales the heights by the mound and is therefore the island falloff, written as a stamp.
Nothing is clamped: the heights a stamp writes are the ones asked for, since a layer's range is the
user's to set.

**`procgen::smooth_scalar`** box-blurs a region of the heightmap: `radius` cells each way, `amount`
of the way towards the mean, over `iterations` passes. Each pass reads what the last one left (a
copy of the whole plane in `scratch`, rewound on return), so no cell is blurred against neighbors
the same pass has already moved. Cells outside the region keep their heights **but are still read**,
which is what leaves no seam at the region's edge. Off-grid cells are left out of the mean rather
than counted as 0, so smoothing never pulls the map's edge down towards nothing.

A move smaller than a millionth of the value is **not written**, because the mean of equal values is
not exactly equal to them in floating point: without that, flat ground drifts and every pass over an
already-smooth map reports that it changed every cell.

`procgen::blurred_at` is one cell of that blur, and **the editor's smooth brush is the same
function**, so a stroke and a pass over the whole map cannot drift apart. The brush's kernel radius
is `Brush::smooth_radius`, which the viewport toolbar offers beside the mode while Smooth is chosen.

In the editor the two are the Layers panel's **Heightmap tools**, drawn only while the selected
layer is a heightmap -- that is the layer they both write, and the controls would mean nothing beside
a tile or a semantic layer. They sit there rather than in the Generate panel for the same reason the
Generate panel's heightmap tab is where noise lives: that tab *makes* a heightmap, while these two
are what is reached for with one already in front of the user. `editor::stamp_pyramid` and
`editor::smooth_heights` are the commands (`Generators::pyramid`/`smooth`, and `shape_region` for
whether they honour the select tool's rectangle); each is one undoable layer edit, not a job, as a
fill is.

### Auto-tiled painting

The Auto tool (toolbar, or T) paints a tile as the middle of a shape and tiles the border around it.
Which rules it uses depends on the tile being painted, and the toolbar says which:

- the tile belongs to a **terrain** (`terrain_of`): `procgen::paint_terrain`. The painted cells,
  plus the cells already holding one of the terrain's fully-surrounded tiles (its every tile when
  `expand` is 0), are the *core*; the terrain covers the core grown by `expand`, and every covered cell near
  the stroke takes the tile for the pattern of covered neighbors around it. So one painted cell lays
  down a whole nine-slice, and painting the next cell of a path turns the old corner into a straight
  edge -- the covered area follows from the core alone, so a stroke never has to remember what the
  last one did. Cells off the grid count as covered, so a terrain running off the map gets no border
  along the map's edge.
- **no terrain**: `procgen::autotile`, the fallback. It scores each WFC rule tile against its
  neighbors' adjacencies over a band of `App::auto_tile.radius` cells (the "Refill" slider), locking
  the painted cells and every cell holding a tile they hold, counting a locked neighbor
  `locked_weight` times an ordinary one and keeping what is there on a tie, over at most
  `iterations` nearest-first sweeps. It tidies a band against hard constraints but cannot prescribe
  corners, so the toolbar points at the Auto-tiling tab.

Both are local, greedy and deterministic rather than solvers: they never fail and are cheap enough
to run on every mouse-move of a stroke. Where the rules cannot fill a cell they say so (the status
line) rather than backtracking. Whole regions are still generated with `procgen::solve`.

### Scattered objects

The Generate panel's **Scatter** tab places **tile groups** and **game objects** over an area: the
object counterpart of a masked fill, and what makes either more than something you place by hand.

A fill decides every cell independently, which is right for ground cover and wrong for a thing: a
house is several tiles that only mean something together. So `procgen::scatter_groups`
(`procgen/scatter.hpp`) places a whole `level::TileGroup` at a time and **refuses a position where
any of its cells would not fit** -- half a house on the wrong ground is worse than no house. That is
also why it cannot be a per-cell function: where an object fits depends on where the others went, so
it walks candidate positions instead.

- **The criteria** are a `ScatterMask`, the same kind a `FillMask` holds plus two more: a band of a
  scalar layer, an id on a semantic (or material) layer, the cells that have no tile yet, a region
  -- the **collision mask**, so nothing lands in the walls or water the level already blocks
  (`blocked` says which bits count) -- and a **height level**, one terrace of a `kLevel` layer, so
  the trees go on the plateau and not down the cliff. Every test applies to every cell of the
  placement, which for the level test means nothing is ever placed straddling a cliff. It is a
  test of its own rather than the id test pointed at the level layer, so an object can be held to
  one terrace *and* one ground type.
- **No cell is ever written twice.** A candidate's solid cells must be clear of every box already
  placed, gaps included, so nothing is dropped into a tree's gap. A candidate's *own* gaps are not
  tested, so a later object's gap may sit over an earlier object's tile -- two trees interlocking
  through each other's gaps, which is what you want of them. `spacing` grows each box before it is
  marked, which is how a minimum clearance between objects falls out of the same one test.
- **Weights** work as the fill's do: twice the weight, twice the share, 0 keeps an object out, and
  weights that are all zero stand for 1 each.
- **A run is a function of the seed**, since the generator is drawn from in a fixed order, so
  scattering twice writes the same objects. Unlike a fill it is deliberately **not** stable under a
  changed mask -- a scatter is something you re-run, not something you narrow. `attempts` candidate
  positions per object is what ends a run on a full map rather than looping; the objects given up on
  are reported as `unplaced`.
- `scratch` holds one byte per cell (the room taken so far) and is rewound on return. An object
  naming a tileset or group that has gone, or one larger than the region, is skipped.

**A `project::ScatterProfile` is what the panel edits**, and it lives in the project, so "oaks and
pines on grass between these two heights, two cells apart" is written down once and saved with
everything else. Its objects are `count` entries of `Project::scatter_objects` starting at `first`
-- the same flat table the level index uses for its object names and a tileset uses for its group
cells, always packed and in the order the profiles are listed (`validate_scatter` is the backstop,
as `validate_groups` is for a tileset).

**A project holds as many profiles as it likes and one is edited and run at a time**, the way it
holds several rule sets. Each is **its own file**, which the manifest names (`Project::scatter_files`
parallel to `scatter`, `project::scatter_profile_file` choosing one from the profile's name and
recording it, so renaming the profile does not move its file), written and read through the
standalone `lvl-scatter` format in both JSON and binary (`level::save_scatter`/`load_scatter`,
`binary::Kind::kScatter`). That is the same bargain the tilesets and rule sets make: per-profile
diffs stay small, a profile can be handed to another project, and `project.json` stays a few
kilobytes of names.

Reading a profile file **interns it by name** (`project::intern_scatter`), so importing the same
file twice does not leave two -- and interning clears the profile's objects first, so the file's
objects are what it has rather than the file's on top of what was there. The manifest rebuilds
`scatter_files` from where the profiles actually landed rather than assuming they come back in
order, and refuses two files holding a profile of the same name. A profile file carries the catalog
entry its ground type names so another project can intern it, and nothing else: the objects name
their tileset and group, so no tileset has to come along, and an object naming one the reading
project does not have is kept as written and shows as dangling.

Each object **names** its tileset and group rather than indexing them, as a portal names its
destination level: a profile outlives what it was written against, and a tileset or group removed
renumbers the ones after it, so an index would quietly start placing something else. A name that
resolves to nothing draws red in the panel with its tooltip and is skipped by the scatter -- a thing
to fix, not a reason to refuse the project. The ground type is an **id**, as tile metadata's is,
because that survives the entry being renamed; it therefore moves with the rest in
`finish_compaction` and counts in `semantic_uses`.

`ScatterSettings` holds plain numbers rather than a `procgen` type, and deliberately does **not**
name the layers: a project's levels do not have the same layers in the same order, so a profile that
named them would mean different things in different levels. Which layer the band, the ground type
and the collision mask are read from is editor state (`Generators::scatter_*`), and
`editor::apply_scatter` builds the `ScatterMask` from the profile and those layers together.

**The height-level test refuses to run without a level layer**, where the ground type and the
collision mask are skipped. A profile is shared by every level of the project, and one held to a
terrace and run over a level that has none would drop its objects everywhere -- down every cliff
the profile exists to keep them off -- which is the quiet failure. The panel says so in amber
beside the checkbox, and also when no cell of the layer is at the level asked for, since a level
nothing is at places nothing and looks exactly like a scatter that is broken.

The level was appended to `ScatterSettings`, which is positional in binary, so it is
guarded by `binary::has_version(s, 1400)` and a 0.13 profile reads with the test off -- which is
what it had. In JSON it is an optional `"level"` key, omitted while the test is off. The
profile is written inline in the manifest (it is a handful of names and numbers), with the ground
type by name and every optional test omitted when it is off.

**Hovering an object's row previews it** -- and so does hovering a group in the "Add the group"
picker -- because a profile lists its objects by name, and a name says little about what lands on
the map. The picture is `editor::group_image`: the group's cells drawn edge to edge at the tiles' own
aspect, each over its split-out ground part as the viewport draws it, holes left empty, and scaled
to fit the tooltip without blowing a small group up into a blur.

A scatter of tiles is one undoable layer edit, not a job, as a fill is.

**An entry may name a game object instead** (`project::ScatterObject::object` and `kind`), and the
two may be mixed in one profile. What it places is a **copy of that object**: a tree set up once, with
its animations, collision and material, and stood all over the map as the ordinary statics the game
already loads. Nothing about a copy points back at the original.

- **Where one may stand is judged by the ground it stands on** (`editor::ground_box`: the collision box
  of its resting frame, or the whole sprite where that has none), not by its picture. A tree's canopy
  may hang over water its trunk could not stand in, and over the tree behind it. `procgen` is given that
  as a `ScatterObject::footprint` in cells and answers with `ScatterPlacement`s, knowing nothing of
  objects. What stands in the level already goes in as `ScatterMask::occupied`.
- **"Off the grid"** (`ScatterSettings::jitter`, on by default) stands a copy anywhere in the cells it was
  given, so a wood does not look planted in rows. It is the field appended in 0.18.
- **Copies are filed in a folder of their own**, `<profile> (scattered)` (`scatter_group`), which is how
  they are found again: running a profile again **replaces** what it stood in this level (a checkbox, on
  by default), and there is a button to take them away. Moving one to another folder keeps it. Renaming
  the profile takes its folders along. An object some profile names is never taken for a copy.
- Objects are the project's, so this half is **not undoable**; replacing is the way back. It is refused
  before anything is removed if the criteria cannot be met, and stops at `level::kMaxGameObjects`.
- An object is added to a profile from the tab's picker, or by **Scatter it...** in its own menu. Renaming
  it rewrites the entries naming it; deleting it leaves them dangling, red and skipped.

### Masked fills

The Generate panel's **Fill** tab writes tiles over the whole map, choosing the cells from the
layers the level already has rather than from a brush stroke: a band of a scalar layer (a heightmap,
or water depth) and a ground type on a semantic layer, intersected, optionally narrowed to the
Select tool's region and to the cells that have no tile yet. `procgen::fill_masked`
(`procgen/fill.hpp`) does the writing; `editor::apply_fill` builds the mask from `App::generators`,
takes the undo snapshot and is what the Fill button calls.

The tiles it writes are the palette selection, the same set the paint tool stamps. With one tile
every matched cell takes it; with several it **scatters** them, each cell picking one by a hash of
its position and the level's seed, weighted by `TileInfo::scatter_weight` -- how often a tile is
picked against the others it is scattered with (0 keeps it out; all-zero or absent weights stand
for 1 each, so an untouched tileset scatters evenly). The weight is ordinary tile metadata: it is
edited in the Tile metadata panel, in its batch edit, and in the Fill tab's own rows, which also
show what each weight comes to as a share, and it travels in the tileset. So the scatter is a function of the cell, not of the order cells
are visited: filling twice writes the same tiles, narrowing the mask and filling again leaves the
cells it still covers exactly as they were, and only the seed moves them. "Scatter the selection"
off fills with the first selected tile instead, which is the plain whole-map fill.

A fill is instant even on a large map, so it is not a job; it is one undoable layer edit.

### WFC is held back from the UI

`editor::kWfcUi` (`editor/src/internal.hpp`) is `false`, and nothing in the UI reaches
wave-function collapse while it is: the Generate panel's **WFC** tab, the adjacency rules window's
**WFC** tab and the pop-out **neighbor editor** (its View menu item with it) are not drawn, and the
Auto tool paints only with an auto-tiling terrain -- a tile with no terrain says so in the toolbar
rather than falling back to scoring the adjacencies. `App::rules_mode` therefore defaults to
`kAutoTile`, and the rules window moves a request for the WFC tab to it.

Everything behind the flag is untouched and still built: `level::WfcRules`, `procgen::solve`,
`procgen::autotile`, the rule file that carries the adjacencies beside the terrains (so importing
and exporting a rule set still round-trips them), the jobs, and every test over all of it. The
scripted session follows the flag rather than skipping the steps, so the code keeps being compiled
and exercised. It is a `constexpr bool` and not a preprocessor switch for that reason: turning WFC
back on is the one edit it takes.

### Tile adjacency rules

Both kinds of rules live in one window, `adjacency_window` (View > Tile adjacency rules,
`editor/src/adjacency.cpp`), above a tab bar; the rule set's name and the import/export of the file
that carries both are shared, and `App::rules_mode` is the tab (it is the source of truth, so
another panel or the scripted test can switch tabs).

The **WFC** tab (not drawn while `kWfcUi` is off) holds "Add palette tile(s)", the rules from the palette layout, the rule-tile strip,
the selected tile's constraints, the batch constraints and the allowed neighbors per direction. The
generators read `level::WfcRules`, so this is not a tab of the Generate panel; the Generate panel's
WFC tab shows how many tiles and adjacencies it holds and has an "Edit rules..." button that opens
and focuses the window.

The **Auto-tiling** tab holds the terrain list (each row with a `delete_button`), the selected
terrain's name, neighborhood and border, "From the palette layout", and a slot per pattern the
neighborhood distinguishes. A slot draws the tile it holds with a line along every side the terrain
does *not* continue through and a notch at every corner it does not reach, so the slot looks like
the situation it covers; clicking one puts the palette tile in it, ctrl+clicking adds another tile
to that pattern's pool (the slot then shows "xN"), right-clicking clears it, and a slot with no tile
is dark (`resolve` will use the nearest pattern's tile).

Under "Allowed neighbors", clicking a thumbnail toggles that neighbor; pressing the left button and
dragging across several sets all of them to what the first one became (allowed if it was forbidden,
and the other way round), so a whole row can be swept in one motion. The drag is kept in one
direction's row and ends when the button comes up.

### Batch WFC constraints

A rule tile counts as selected when its tile is in the palette selection; ctrl+clicking the rule
tile strip in the adjacency rules window toggles it there too (`selected_rule_tiles`). With two or more
selected, "Batch constraints" writes the ticked fields (weight, height band, water rule, semantic
type) to all of them through `level::apply_edit(WfcRules&, WfcTileEdit, ...)`, the counterpart of
the tile-metadata batch edit; `batch_field` draws one row of either.

### WFC rules from the palette layout

"From the palette layout" in the adjacency rules window turns the palette selection into adjacency rules:
every pair of selected tiles that sit next to each other in the palette may sit next to each other
on the map, in that direction (corners too when `WfcRules::diagonals` is on). "Allow what it shows"
merges those pairs into the rules; "Only what it shows"
(`level::LayoutMode::kExclusive`) makes them a hard constraint, forbidding every other tile on the
sides where the layout puts a neighbor — sides the layout says nothing about, and tiles it does not
contain, keep the rules they have. `level::constrain_from_layout` does both; its scratch arena must
not be the one the rules live in. "Add palette tile(s)" adds the selection, or the paint stamp when
nothing is selected.

### Neighbor editor

`neighbors_window` (View > Tile neighbors, or "Neighbor editor..." in the adjacency rules window) is a
floating window: a palette of the rule tiles, and a 3x3 grid with the edited tile in the middle and one
drop slot per `Direction`. Drag a tile from the palette into a slot to allow it there, between slots to
move it (Ctrl: copy), onto the palette or right-click it to forbid it, onto the middle to edit it next.
Each slot's context menu allows/clears everything or copies it to the other sides/corners. Corner slots
only count when `WfcRules::diagonals` is on; turning it on with no corner rules derives them from the
side rules (`level::derive_diagonals`), so an existing rule set stays solvable.

`Direction` has the four sides (values 0..3, also used by portals) then the four corners (4..7);
`kDirections` is the sides, `kDiagonals` the corners and `kNeighbors` all eight.

Wherever a neighbor is picked for a known direction — a tile in one of the slots, or one of the
thumbnails under "Allowed neighbors" in the adjacency rules window — hovering it shows `wfc_pair_tooltip`: the two
tiles drawn in the positions the rule would put them in (the edited one outlined yellow), and whether
the pair is allowed. The "Preview pairs" checkbox in either window turns it off (`App::wfc_preview`),
and the neighbor editor falls back to its plain text tooltip.

### Regions

**A region is a rectangle of the level with a climate identity and an acoustic character**
(`level::Region`), and it is what the game reads to decide what a *place* is: which biome it
follows, what weather falls in it (see "Full-screen weather"), what reverb and delay it gives the
ambience, and which tracks play in it. The composition
is `Position + Extent + Label + Region`, the same one a portal has, so a region is selected, dragged
and resized in the viewport exactly as a portal is -- which is why it is an entity rather than an
entry in a vector: it has an area the user manipulates.

**It is deliberately not the semantic layer.** Regions overlap on purpose -- a catch-all covering
the whole map, with a temple box and a tundra box inside it -- and the game *mixes* the overlapping
ones, weighting each by how near the player is to it. Per-cell semantics are exclusive, so they
cannot say that at all; and painting regions per cell would also mean a new per-cell plane and every
shared track duplicated per region. A rectangle maps onto what the game already holds.

**An ambient track is its own entity** (`level::RegionTrack`) referencing its region, the way
`PathEdge` references its endpoints and `PathNode` its graph, because a region has any number of
them and they are added and deleted one at a time. `destroy_region` takes a region's tracks with it,
as `destroy_path_node` takes its edges.

**An empty `season` means every season**, which is the point rather than a shortcut. The game's
per-season track table needs a track listed in every slot it should play in, and it sums volumes per
*track*, so one present in several slots holds a constant volume across a season transition instead
of fading. One row saying "every season" is therefore how always-on ambience is said once, and said
correctly; the game-side loader expands it into the slots it covers.

**`pick` never answers with a region, and `pick_region` is how one is taken.** A catch-all region is
usually the largest area on the map, so letting it compete with the portals and markers standing in
it would make them unselectable. The select tool reaches for a region only once nothing else was
hit, and `pick_region` returns the *smallest* containing one, so a box nested in the catch-all can
still be taken. The selected area object also draws a bottom-right handle the tool resizes by --
portals included, which had no viewport resize before.

In JSON a region's tracks are **nested under it** rather than listed flat with indices into the
regions, so a renumbering on save cannot hand the wrong region's ambience over; they are renumbered
per region on save exactly as path nodes are per graph, and the round-trip test deletes a region
between two others to check it. In binary they are **appended after the layer headers**, not beside
the other objects, because that block is positional and putting them where they belong by kind would
move every byte after them -- so a 0.4 file simply has none (`binary::has_version(s, 500)`).

**A region is drawn with the Region tool** (W, or "Draw a region" in the Objects panel): dragging a
rectangle over the map makes one covering exactly those cells, clipped to the map
(`commit_region_rect`). "Add region" still makes the whole-map catch-all, since that is the one a
level needs first. The same tool **redraws** a region: its right-click menu's "Draw its rectangle"
arms `App::region_redraw`, the toolbar says which region the next rectangle replaces, and the tool
goes back to Select once it has (Escape draws a new region instead).

**The Objects panel's rows have right-click menus** (`object_context_menu`): every portal, marker and
region can be centered on (`center_view_on`, which the viewport answers on its next frame through
`View::center`, since only it knows the canvas size) and deleted; a region also opens the **Region
properties** window (`App::region_window`, or a double-click on the row) -- its name, rectangle,
biome, acoustics and ambient tracks, the same `region_fields` the Selected section draws -- and is
redrawn from there. Portals and markers are separate sections, each pushing its list's name per
the id rule.

A region's tracks name files in **`assets/audio`** (`project::Folder::kAudio`), and choosing one
goes through the same `request_import` / `plan_copy` / `apply_copy` path an atlas does, so a project
stays movable as one folder.

**A region that is off the map is red** in the list (`level::is_off_map`), since its sound plays at no volume and
nothing else says so; the game logs it. That is where one went that was held as the mouse left the window, which ImGui
has at -FLT_MAX. `platform::begin_frame` therefore keeps the mouse where it was last seen for as long as a button is
held, and for the frame it is let go in, which goes for every drag there is.

**`lvl::procgen::Region` is a different thing** -- the rectangle a generator works over -- and the
two only meet in a file that imports both namespaces, where the procgen one is qualified.

### Layers the game draws among its objects

**`Layer::z_sorted` says a tile layer is drawn by depth among the game's objects rather than flat
beneath them all.** Layer order is draw order, which settles every tile layer against every other
one but says nothing about where the things standing on the map go: a ground or road layer is
beneath them all, while a layer of tree canopies, roofs or doorways has to occlude whatever is
behind it and be occluded by whatever is in front. That is a per-cell question answered by depth,
and no amount of layer ordering expresses it.

**It changes nothing in lvl**, which draws no objects to sort against. It is authored here anyway
because which layer a canopy lives on is a fact about the level rather than a setting of whichever
game reads it -- the same reason a region's biome is a level's business and not the game's. The
editor shows it as a "Z-sorted" checkbox on a tile layer, with the explanation in its tooltip,
since there is nothing to see in the viewport.

It is the one field appended to the **layer header** in binary, which is positional, so it is
guarded by `binary::has_version(s, 600)` and a 0.5 file's layers all read as flat -- which is what
they were. In JSON it is an ordinary optional key.

**`TileInfo::y_sort_offset` is what a sorted layer is sorted BY**, and the flag is not much use
without it. A drawn thing is sorted by where it touches the ground -- a character by its feet, a
tree by the base of its trunk -- and for a tile that is usually not its own bottom edge. A tree
three cells tall is three tiles, so sorting each by its own edge gives one object three depths a
tile apart: a character standing behind it comes out in front of the rows above their feet and
behind the rows below, and their head pops out through the canopy. The offset is how far **below
its own bottom edge** a tile's object meets the ground, so the rows of one object share a
baseline and sort as one thing: 32, 16 and 0 down that tree. Godot's per-tile "Y Sort Origin" is
the same idea measured from the other edge.

0 means the tile's own bottom edge, which is what a single-cell tile wants and what every tile of
an older file reads as. The offset lives on the **tile**, so a tile used by two objects at
different heights takes the last baseline applied -- the cost of not recording it per placement,
and the same trade other editors make.

**`apply_group_baselines` is what makes it bearable to author.** A tile group's footprint already
says which row each of its tiles is on, which is the one thing about a baseline that is tedious
by hand, so taking a group from the palette fills them in (holes excepted -- a hole is not one of
the group's tiles). It is a separate call rather than part of `set_group`, so the model function
still only does what it says. The Tile metadata panel has the field for anything hand-placed.

**`TileInfo::beneath` is the exception to the layer's flag**, for the parts of an object that lie
flat on the ground. A z-sorted layer is sorted as a whole, which is the right unit for the tiles
that stand up off the ground -- a trunk, a wall, a canopy -- and the wrong one for the skirt of
grass around a tree's base, a doorstep, the shadow under a rock. Those are drawn at the object's
own baseline, so a character standing on them sorts behind them and is hidden by ground they are
standing on. A tile that says `beneath` is drawn in the pass under the objects instead, where its
layer's order against the other layers still settles it -- so this is an override of the layer's
flag rather than a second depth.

Splitting those tiles onto an unsorted layer would work and is a poor way to author it: it is the
same object, taken from the palette as one group, and it would have to be stamped twice onto two
layers kept in step by hand. So the exception is per tile, which is also how it reaches a game:
it is read from the tile's metadata exactly as the baseline is. The Tile metadata panel has the
checkbox, and the **batch edit** carries it, since what gets marked is usually a whole row of
tiles at once.

### Sprites, in gft's own files

A tile layer says what the *ground* looks like. What stands on it -- a character walking, a sword
swinging -- is a **sprite**, and gft reads two files for one: a **sheet** of named frame sequences
cut out of an atlas, and an **animation set** binding each thing an object does to one of those
sequences. lvl authors both, and this is the one part of lvl that writes **somebody else's format**.

**The files are gft's, byte for byte.** A sheet is `{"atlas": "...", "sequences": {"<name>": [frame
groups]}}`; a set is `{"preview": ..., "animations": {"<Action>": {"<Direction>": entry}}}`, or
activity states instead for a static object. Neither carries a `format` or `version` key, and lvl
does not add one -- a file lvl writes has to be indistinguishable from one a person wrote, and one
gft already has has to read unchanged. So they are told apart by **content**: a sheet has
`"sequences"`, a set has `"animations"`, and a set's own keys say whether it is an object's or a
static object's (`is_static_file`). That is the second deliberate exception to "binary is a
translation of the same data" -- there is **no binary counterpart at all**, because gft reads only
JSON and a `.lvlb` sprite would be a file nothing could load.

**A sheet's name is its file name's stem** (`red.sprite.json` -> `red`, and gft's own
`front_movement.json` -> `front_movement`), because the format carries no name field and adding one
would break the first rule. Reading a file twice therefore interns over the sheet of that name
rather than beside it. A sheet is not renamed in the editor: its name is its file, and nothing
addresses a sheet by name anyway -- bindings and effects name *sequences*.

**The `version` key is the one thing lvl adds to gft's format**, and it is the third deliberate
exception beside the manifest's JSON and these files having no binary counterpart. The rule it
bends is "a file lvl writes is indistinguishable from one a person wrote"; it is bent so that a
change to the shape can be *migrated* on read rather than guessed at from the content, which is the
only other way and is a guess. gft reads `atlas` and the items of `sequences` and nothing else, so
the key is invisible to the game.

A file with no `version` is `kUnversionedSpriteSheet` (0): gft's own sheets, every sheet a person
wrote, and every one lvl wrote before the key existed. Version 0 and version 1 hold the **identical
data** -- 0 is the absence of the key, not a different shape -- so nothing has to move to read one,
which is exactly why the key has to exist now, before a shape really does change.
`level::migrate_sprite_sheet` is the one place a shape change is answered, so no loader decides for
itself what an older file meant; it runs *after* `validate_sequences`, so a future step only ever
sees a sheet whose tables already pack. A sheet whose version is **newer** than this build is read
as far as it is understood and keeps its own version rather than being stamped down to ours, since
that would claim it had been understood; the loader warns.

**`level::FrameGroup` is one lattice of frames**, not one frame, which is how gft writes a walk
cycle: `kSingle` carries one `rect`/`aabb`/`flags`, `kGrid` carries `rows`/`cols`/`start`/`stop` and
steps right then down from its `rect`. `frame_count` ports gft's `getFrameCount` exactly, and
**`sequence_frame(sheet, sequence, i, out)` is the one function every consumer goes through** -- the
atlas boxes, the sequence preview, the animation window's thumbnail -- so what the editor draws
cannot drift from what the game loads. The stored `aabb` is frame-local from the frame's own
top-left (gft re-centres it: `collider.top -= rect.height / 2`), so it is drawn straight over the
rect.

**`kRepeat` is one frame shown again and again, drawn a way off each time** (`FrameOffset`, one per
frame): a crystal bobbing, a sign swaying, without art for every step of it. In the file it is a third
type of element, `{"type": "repeat", "data": {<a single frame>}, "offsets": [{"x": 0, "y": -2}, ...]}`,
+x right and +y down in the frame's own pixels whichever way it is flipped. It needs at least one offset,
and is the only group with any. **Only the picture moves**: the collision box, the baseline and the ground
an object stands on stay where the object is, which is how it differs from `speed`, which moves the object
itself. The type was added to gft for this (`SpriteFrameOffset`): a gft from before it **asserts** on a
sheet using one, and an lvl from before it refuses the sheet. No other sheet reads any differently, so
`kSpriteSheetVersion` stayed as it was.

In the Sprite sheets window it is a **Layout**, "repeat", which keeps the first frame the group had and
starts it on a motion. `level::motion_offset` works one out (`FrameMotion`: a sway, a hop or a circle, how far,
over how many frames, on whole pixels or not), "Fill" writes it, and each offset can then be moved, repeated,
reordered or removed by hand (`set_frame_layout`, `set_frame_motion`, `edit_frame_offset`). `set_frame_offsets`
is the one thing that changes how many there are, since the later groups' spans follow. Previews make room for
the whole motion (`offset_bounds`), and the map draws and picks an object where its resting frame is offset
to. The weather ignores offsets, here and in gft: it has a drift of its own.

**A group may say where the ground that was cut out of it is** (`"beneath"`), which is the other key lvl adds: see
"Splitting the ground out of a sprite".

The sequences span the sheet's flat `groups` table, a group's per-frame speeds its flat `speeds`
table and a repeated frame's offsets its flat `offsets` table -- the same shape a tileset's groups
and the level index's object names use, always packed and in listing order, with `validate_sequences` the backstop that drops all of them rather
than let one sequence read another's frames. A **per-frame speed** is the one thing about a group
that is not uniform: a swing moves the character on some of its frames and not others.

**An `AnimationBinding` names its action and direction as strings, not indices.** lvl mirrors gft's
vocabulary as built-in tables (`kActionNames`, `kDirectionNames`, `kActivityNames`, with
`gft/game/include/gft/game/action.hpp` named in the header as the authority), because lvl must not
depend on the gft repo -- and names are what make a binding **lossless**: one naming an action this
build has no row for is kept exactly as the file had it and listed under **Other** in the window,
rather than dropped. A gft that gains an action still round-trips through an lvl that has not heard
of it.

**What is played can be something else in one season or another**, as a tile's art can (`AnimationBinding::season`,
a season's name, empty for all year). It goes for objects, by action and direction, and for statics, by state.
In the file it is an optional `"seasons"` beside `"animations"`, holding for each season what that holds for all:

```json
{"preview": "oak", "animations": {"Active": "oak"}, "seasons": {"winter": {"Active": "oak_bare"}}}
```

- **What a season says nothing of is as it is all year** (`binding_in_season`), so only what differs is said. An
  entry that names no sequence says nothing. `find_binding` is the exact one, for editing. The `preview` is the
  same all year, and the key is left out where no season differs.
- **A season is named**, as a region's weather names it. One the project does not have is kept, and listed under
  "Other". gft has four seasons and goes by their names in any case, with "autumn" as its fall; it drops others.
- gft reads the key as of its own change for this. One from before ignores it, and plays what is for all year.
- **The Season combo** (`animation_season_combo`, `AnimationWindow::season`) says which season is being edited, in
  the Object animations window and in a static's properties alike. What is dim there is as it is all year, and
  choosing "(as all year)" goes back to that. The stem fill and "In every state" are for the season chosen.
- **The map shows the season it is being viewed in** (`look_of`), as it does the tiles. The ground an object stands on
  is the one it has all year (`ground_of`), so what is scattered does not depend on what was being looked at.

**The manifest names the files**, `"sprites"` and `"animations"`, exactly as it names the tilesets'
and rule sets' -- so a project is still a folder of files a person can read, per-sheet diffs stay
small, and `project.json` stays a few kilobytes of names. `Project::sprite_files`/`animation_files`
are parallel to the parts, rebuilt from where the parts actually landed, and two files holding a
part of one name refuse the project.

**A sequence name is global to the game.** gft keys `Scene::sprite_data_cache` on it for the whole
scene and *asserts* when a second sheet claims one, so `project::duplicate_sequence` is checked and
reported -- in the Sprite sheets window, in the Project panel, and as a warning when the manifest
loads. Reporting it is the point: lvl is where it can still be fixed.

**An atlas is adopted on import.** A gft sprite file stores its atlas as the run directory sees it
(`assets/sprites/red/front_movement.png`), which names nothing under this project's root, so
`editor::adopt_sprite_atlas` looks for it nearest first -- its bare name beside the file, then as
stored beside the file, then against the project that file came out of -- and the first that exists
goes through the same `request_import` an atlas chosen by hand does. That is
`adopt_tileset_atlas`'s problem and its answer, for the same reason: the file does say which image it
wants, so an import that left the atlas red would be leaving half the job undone.

**The Sprite sheets window** (View > Sprite sheets, or Open in the Project panel) is the atlas with
**every sequence's frames boxed**, each in a colour keyed off its name (`name_color`, the fixed set
the palette's group boxes use, which deliberately leaves out the selection's yellow) -- which part of
a sheet is spoken for is otherwise invisible. The selected sequence is boxed in yellow, and the
selected frame also draws its `aabb` and a line at `sorting.y_offset_max`, which are the two things
otherwise visible only by running the game. Below it: the sequence list with a `delete_button` per
row, the per-group fields, and playback at an editor fps, labelled as an approximation of gft's tick
rather than a promise of it.

The atlas scrolls both ways, and **to the selected frame** when another is selected, as the palette does to the
chosen tile (`scroll_into_view`; `SpriteWindow::shown_*` and `App::palette_shown` say what that was last done for).
It is done once for each, so either can then be scrolled away from, and only if some of it is out of view. Playing
an animation does not scroll the atlas, and nor does a click in the palette move it from under the mouse.

**Frames are cut by drawing them.** Dragging over the atlas draws a rectangle, on whole pixels of it, and
`take_drawn_rect` is where every one ends up:

- **By itself it is what the next sequence is cut from**, all of its frames together: "rows" and "cols" beside the
  name say what it is cut into and are drawn over it as they change, the name field takes the keyboard, and Enter (or
  Cut) makes the sequence (`cut_sequence`). With nothing drawn the whole atlas is cut, as it always was. A click or
  Escape takes the rectangle away.
- **"Draw" beside a frame group's numbers has the next rectangle be that group's** (`redraw_frame_group`), for the one
  rectangle, as the Region tool redraws a region. A grid is drawn as a whole and keeps its rows and columns. A
  collision box that was all of the frame stays all of it; any other keeps its numbers. The group is held by its
  sequence's name, so selecting another forgets it.

`level::lattice_frame` is the size the frames come to: the nearest whole pixels, so that one drawn a pixel off still
gives the frames that were meant, and never past the edge of the atlas.

**The Object animations window** (View > Object animations) is the half nothing could edit before: a
grid of 15 action rows x 8 direction columns, each cell a **combo over the sequences the project's
sheets define** rather than a text box -- the same bargain the portal destination fields made, and
the whole point, since a typo there is not an error but a sprite that silently never plays. A cell
naming a sequence that is not there is drawn red and **kept**, with the reason as its tooltip.

**One stem fills a row**, which is what makes 120 cells bearable: every animation file in gft names
its sequences `<stem>_<direction suffix>` (`red_walk_down`, `red_walk_down_right`), so
`fill_animation_row` binds every direction whose sequence really exists and says how many it found
and how many named nothing -- the data already holds the answer, exactly as a tile group's footprint
already holds each row's baseline. A binding is never written for a sequence that is not there.

**The Boxes and baselines window** (View > Boxes and baselines, or the button in either window above)
is one collision box and one baseline for many frames at once. The Sprite sheets window edits a
frame group at a time, and a character is a hundred sequences over a dozen sheets: where its feet
are is one fact about all of them, and typing it a hundred times is how they came to disagree. So
this window is about **sequences, not sheets**. They are ticked by the name the directions of one
animation share (`level::sequence_stem`: `red_walk` is all eight), or as everything one animation set
plays, and what is dragged or typed goes to every frame that is picked of every one ticked.

- **Fields are measured from the frame's centre** (`level::FrameField`), collision box included,
  though a file stores that one from the corner. The centre is where the object stands, so the same
  numbers fit a 16x26 frame and a 64x64 one, which the stored numbers do not.
- **Only the fields that are set are written** (`FrameEdit`), so a baseline can be made one over
  frames whose boxes differ. Dragging any part of the *box* sets the whole of it, though: the one
  that is drawn is the one every frame gets. A field the picked frames differ in reads "mixed".
- **Some frames can be picked instead of all of them** (`FramePick`), and animations are of different
  lengths, so a pick says how it is read in the others (`FrameAlign`): `kNumber` is the same frame
  numbers, leaving out what a shorter one does not have; `kStretch` is the same part of the way
  through, so the last frame is every one's last.
- **How a sequence was cut does not matter.** The frames of a group share one box, so editing some of
  a grid's cuts it into smaller grids around them (`edit_frames`), and neighbouring grids that agree
  again are joined; a repeated frame is cut and joined the same way. The frames, their order, their
  speeds and their offsets never change by it. The pieces of a grid are grids rather than singles, and
  never use `start`/`stop`.
- Ticks are held **by name** (`BoxWindow::ticked`), as a binding holds a sequence, since the indices
  move when a sheet is edited; `rename_sequence` carries a tick along.
- The picked frames are drawn over one another, centred as the game places them, so a box that suits
  all of them can be seen to. The atlases come from `sprite_texture`, as the viewport's objects do:
  a character's sheets are more than `kResidentSpriteAtlases`, which would decode in turn forever.

It marks the project modified and is not undoable, as with the rest of a sheet. A box belongs to the
sequence, so every object playing it gets the change.

**Renaming a sequence takes everything playing it along** (`project::rename_sequence`): every
animation binding, every set's preview and every weather effect naming it is rewritten to the new
name, and the editor logs how many followed. A sequence is addressed by name from outside its sheet,
so a rename that left them behind would be a delete in all but name -- 120 cells to retype. The new
name is refused if **any** sheet of the project already defines it, since the name is global to the
game. In the Sprite sheets window it is **Rename...** in a sequence row's right-click menu, which
opens a "Rename sequence" prompt with the current name to edit (`SpriteWindow::renaming` says which
sequence it is for; the prompt is opened at the window's level, since a modal cannot open inside a
menu). It is a prompt and a button rather than a name edited in place: a rename rewrites the
bindings, and the names typed on the way to the one meant could collide with sequences that exist.

**Deleting a sequence leaves every binding naming it dangling**, rather than clearing them: a
sequence deleted by mistake is put back, and a binding that quietly emptied itself would not say
what it used to play. Sprites are the project's, so adding, editing or deleting one marks the
**project** modified rather than the level, and none of it is undoable -- as with the rest of the
tile and project metadata.

### Game objects

The characters, items, trees, doors and lights of the game are placed and configured here, and **gft
loads them as they are**. They are called *game objects* because "object" already means an entity of
one level in lvl (a portal, marker or region). Three kinds, gft's three tables: `kObject` (moves, is
carried or acts), `kStatic` (fixed in place) and `kLight` (`level::GameObject`,
`level/game_object.hpp`).

**They are the project's, and each is assigned to a level** (`GameObject::level`, by name). That is
what they are in the game: a sword carried from the forest into the cave is the same sword, and an
object stays loaded, exactly as it was left, while the player is somewhere else. The assignment says
where it starts; only what is in the player's level is drawn or acts. So they live in
`Project::game_objects`, editing one marks the **project** modified, and none of it is undoable.

**The file is gft's config shape** (`objects/objects.json`, named by the manifest's optional
`"objects"` key): `"objects"`, `"statics"` and `"light_emitters"`, each keyed by name, exactly as
`root.json` holds them -- which is also why Import reads gft's own `root.json`. No `format` key and no
binary counterpart, as with the sprites. **Nothing gft wrote is lost**: a key lvl has no field for is
kept as it was (`GameObject::extra`), a block that was absent stays absent (`std::optional`), and a
type, level or animation set naming nothing is kept, drawn red and explained
(`project::check_game_object`) rather than dropped.

**What is carried is a tree.** An object's equipment lists others **in slot order**, each is carried by
at most one, and never by itself however far up (`project::can_equip`). How many slots there are
follows from gft's per-type counts plus the bonus of what is equipped (`equipment_slots`). A carried
object is wherever its root carrier is, so it is not drawn on the map, and is written with its
carrier's level. Put down, it is left where the carrier stands. Deleting a carrier leaves what it
carried in its place.

**A static holds things the same way**, four at most whatever its type (`kStaticItemSlots`). It is the same
tree, index and `GameObject::equipment`, so all of the above goes for it, and only the key differs: gft has a
static's as `"items"`. Two types give them up in the game: a `Cache` drops them all when it is interacted with,
as a tree does when shaken, and a `Chest` opens a menu to take from and put in, so a new one starts
`Inactive`, which is shut (`starting_action`). In any other they stay for good, which the properties say.

**Its picture is the first frame of what it does standing still** (`project::rest_sprite`: gft's Idle
facing Down for an object, and for a static the state it starts in, Active unless it says, either in the season
asked for), through `level::sequence_frame` like every other
consumer of a sheet, and centred on the position as gft draws it. Atlases are decoded as they are
first drawn (`App::sprite_textures`). One with nothing to show is drawn as a plain marker.

In the editor:

- **The Object tool** (O) places the *prototype* the **Game objects** window (View > Game objects)
  describes, with its sprite under the cursor as it will land. Every placement gets a name of its own.
  "Place more like it" arms it with a copy of one. Escape, whichever window has the focus, or a right
  click on the map puts it down again (`stop_placing`), back to Select; an Escape that closes a menu or
  ends typing is only for that.
- **The window** lists what is in the open level, or in every level, as a tree: a section for each kind,
  the **folders** objects are filed in, the objects with their pictures, and under each what it carries.
  "New..." or a section's "+" makes one of a type in the middle of the view. Dragging a row onto another
  hands it over, onto the top edge of a carried one orders it, onto a folder files it there, and onto
  the empty part of the list puts it down. Selecting one on the map opens its folder and scrolls to it.
- **A right click opens one menu, on a row and on the map alike** (`object_menu`): its properties, its
  animations, **Clone** (with copies of what it carries), place more like it, scatter it, move it to a
  folder, delete it.
- **A folder is `GameObject::group`**, a `"group"` key the game ignores. It is not part of what an object is:
  nothing refers to one, and an object is found by its name whatever it is filed in.
- **On the map** the Select tool picks and drags them, and Delete removes one. They draw back to front as the game sorts them.
- **The Object properties window** shows the fields of the selected one: every block gft reads, with
  a checkbox for the ones that may be absent, and the **equipment tree**, which for a static is its items.

**A static's animations are edited where it is**: its properties list the five activity states with a
sequence each, since that is all a static's set says, and "All" plays one in every state, as scenery does. Each
season can have its own.
"New..." gives an object a set of its own, of the kind it plays, and a copy of the one it had shared.

**A character may go along a path** (`GameObject::path`, and `path_repeat`; `"path": {"name": ..., "repeat": ...}` in the
file): a path graph of the level it is in, by name, which gft has it walk from the nearest node on whenever it has
nothing else to do. Any kind of graph will do, any number of objects may share one, and the player can have one too
(`can_walk`). It stands at each node for as long as the node's `wait` says, which the map shows beside it. In the
properties it is "Path" and "Repeat": around a loop, back and forth along a line, or once.

- **It should be one line or one loop.** The game goes along each edge once, so where a graph forks or is in pieces there
  are nodes nobody comes to. `level::path_shape` tells, and the object is red and says so (`path_problem`), as it does
  where the graph is not there or has no nodes. Only the open level's graphs can be looked at.
- **Renaming a graph has the objects of its level follow** once it is typed (`project::rename_object_path`), and
  deleting one says how many go along it. They then name what is not there, as with anything else that is deleted.
- The map draws a line from the selected object to the node that it starts at.

**A static may have floating text** (`GameObject::description`, `"description"` in the file as gft has it): the box
that floats above it while the player is beside it and facing it, and that they scroll a line at a time. The text is all
there is to configure, and only statics have any. In the properties it is "Floating text".

- **The map shows the box over the selected static**, as it is typed (`floating_text_of`, `draw_floating_text`), with
  its lines broken where the game breaks them (`level::lay_out_floating_text`). The box's size and place and the letters'
  size are gft's own numbers (`kFloatingText...`), so a change to `HandleHoveringDescriptions` there is a change to them
  here. The letters are the size they are at the game's usual zoom, and lines past the bottom of the box are drawn, as
  the game draws them.
- **The game's font is printable ASCII**, and it looks a letter up without checking, so anything else (an accented letter,
  a curly quote, a tab) has it read what is not there. `check_game_object` says so, and the static is red.

**Thousands of them are the ordinary case**, and `kMaxGameObjects` is 16384. What that rests on:

- An object is a few hundred bytes, its strings `Text`s, and names are found through a hash index
  (`project::GameObjectIndex`) that also says who carries what. **Change `game_objects` only through
  `project/game_objects.hpp`**, or the index is wrong; `remove_game_objects` takes many at once.
- `objects.json` is read and written as a stream, one object at a time, never as one DOM. Statics and
  lights are a line each and everything is sorted by name, so adding a tree is one line of a diff.
- `look_of` works out how an object is drawn once a frame for all that look alike, and
  `game_object_draw_order` leaves out what is off the canvas before it sorts.
- The listing is laid out as a flat run of rows of one height, of which only those on screen are drawn. So
  **which rows are open is read from ImGui's storage**, by ids of the window's own, and not from the tree nodes.
- ImGui is built with 32-bit indices (`imgui.BUILD`): WebGL2 has no base vertex, and a map zoomed out over
  a forest is more than 65536 vertices.
- Text being typed for an object is held in `TextEdit` and stored when the typing ends (`commit_text_edit`,
  which anything about to save or copy objects calls), or every letter would be a string kept for good.

Drawing 10,000 trees all in view, with the window open beside them, adds about 4 ms to a frame of the editor's own work.

Renaming a level reassigns its objects (`rename_object_level`), and renaming an object follows
through whatever carries it. **Leaving through Save writes the project as well as the level** ("Save
and quit", "Save and switch"): an object is only in the project, and writing the level alone lost one
that had just been placed. If the project cannot be written the editor stays open.

**A light may flicker** (`LightData::flicker`, 0 for a steady one, the default): how much of its intensity
it loses at its dimmest. It is a `"flicker"` key beside `"intensity"`, on a light of its own and in an
object's `"light_emitter"` alike, left out at 0, so a file from before it reads and writes unchanged. A gft
that does not know the key ignores it and draws the light steady. `level::light_flicker` is the wave, a
function of the time and a seed (the light's name, so no two flicker as one), and a game has to work it
out the same way to look as the viewport does. The map shows it under View > Animate, and only there
(`editor::light_shown`).

An animation's `frame_tint` is eight hex digits, **0xRRGGBBAA**, as gft reads it.

### What a material sounds like

A material has a sound for each thing that gft has one for by material (`level::MaterialEvent`), and each is a
`MaterialSound`: a file, a volume from 0 to 100, a pitch, and whether it loops. Whose material it is differs:

- **contact**: something running into it hard or softly, stopping suddenly on it, or walking or running over it;
- **doors**: one opening or closing, which goes by what the *door* is made of (`GameObject::material`);
- **what whoever stands on it does**: a bow loaded or drawn, a sword made ready or swung, or running out of
  breath, which go by the ground. gft has a sound for an arrow hitting too, and does not play it yet.

What there is to know of them:

- **They are gft's names and gft's fields**, in an `"audio"` object on the material keyed by event, as gft's own
  `materials.json` has them. The two lists of names have to match, so an event added to gft's `EventAudioType` is
  appended to this one.
- **An event with no sound is left to the game**, which goes by the material it has under `Material::sound` ("known
  as" in the panel) or else by the material's name. No sounds is no key.
- `set_material_sound` is how a file is given to one, so that footsteps start out looping: the game starts them
  once, and stops them when the walking stops.
- They are written wherever the material is. In binary the first five are behind `binary::has_version(s, 2100)` and
  the rest behind 2300. A file that names a material the project has does not change its sounds, as with the rest
  of the entry.
- In the editor they are under each material in Catalogs & seasons (`material_sounds`). A file goes into
  `assets/audio` through the import prompt, as a region's track does, and one that is not there is red.

### Full-screen weather

Rain, snow, and the splashes they make where they land: **a sprite sequence tiled across the whole
view**, which is a different thing from every other sprite lvl authors — it is drawn in screen space
over the world rather than placed on it.

gft already *simulates* the weather, richly: a per-tile grid of humidity, moisture, pressure, wind
and storms, and a `rain_shed` that says how hard it is raining on a cell right now
(`Weather` in gft's `game/include/gft/game/data/world.hpp`). What it reads to **draw** that was a
table in `root.json` per world per season (`shed_effects_by_season`): a `rain_shed` threshold, the
sequence drawn over the world, the sequence drawn under it, and the statuses standing in it applies.
That table was hand-written, named its sequences as bare strings, and **all four of its `underlay`
names name nothing** — the sheets define `rain_impact` and `snow_impact`, the table asks for
`light_rain_impact` and friends — so the impact splashes have never once drawn, silently. A missing
sequence is not an error in gft; it is nothing at all. Ending that is what this is for.

**A `level::WeatherEffect` is one drawable sheet of weather** and is a property of the art: the
sequence it plays, how it repeats (`WeatherRepeat`: across and down for rain, one way only for a band
of fog), its frames a second, its drift in pixels a second, its opacity, its tint, and the gaps left
between repeats. The sequence says what one tile looks like and how big it is; everything about
covering a screen with it is here, because none of that is in the art.

The **drift is the whole trick**: eight frames of a rain sheet flicker, they do not fall. Sliding the
tiling downward by a few hundred pixels a second is what turns them into weather, and the across
component is wind. `WeatherLayer` says which of gft's two passes it is drawn in — over everything, or
on the ground under the objects, which is the difference between the rain and the splash it makes
around the feet of a character standing in it.

**A `level::WeatherPattern` is what the weather does**, as gft reads it: tiers of `rain_shed`, each
naming the effects at that threshold and the statuses it applies, and the heaviest tier the shed
reaches is the one that draws. **An empty `season` means every season**, the same rule a region's
ambient track keeps and for the same reason — a pattern that rains the same way all year says so in
one row rather than four kept identical. At one level a tier that *names* the season beats the
all-year one, so "rain all year, snow in winter" is two rows that do not fight rather than a table
that has to be split per season.

A tier names its effects **by name**, as a scatter object names its group and a portal its level: a
pattern outlives what it was written against, and an effect removed must not quietly start drawing
something else. Deleting an effect therefore leaves every tier naming it **dangling** rather than
cleared — one removed by mistake is put back, and a tier that emptied itself would not say what it
used to draw.

**A project holds the effects and the patterns; a region names the pattern it follows**
(`Region::weather`), exactly as a level names a `RuleSet`. That is the point of the scoping: gft binds
weather per *world* per season, which cannot say that the tundra box snows while the temple box
inside the same map is dry. A region already is the thing a place's identity hangs on — its biome,
its acoustics, its ambient tracks — so its weather belongs beside them. And a world of twenty regions
that all rain the same way says so once: they name one pattern.

**A region's weather changes with the season, and that is a row rather than a second pattern**
(`level::RegionWeather`). `Region::weather` is what it follows in **every** season, and a row
overrides it **for the season it names** -- so "rain all year, arctic in winter" is one field and
one row, two patterns the project already holds, rather than a third carrying both their tiers.
Without it a region could follow only one pattern, and making it follow two meant merging them,
which defeats patterns being shared between regions at all.

It is its own entity referencing its region, exactly as `RegionTrack` is and for the same reason: a
region has any number of them and they are added and deleted one at a time, so `destroy_region`
takes them with it as it takes the tracks. The pattern is **named**, as the region's own is, so one
removed does not quietly start raining something else.

A row's season beating the region's own field is the rule a pattern's **tiers** already keep, where
a tier naming the season beats the all-year one -- keeping the two the same means there is one thing
to know about seasons and weather rather than two. `level::region_pattern` is that lookup and
`project::weather_of(project, registry, region, season)` resolves it against the project's patterns,
so the panel, the viewport and a game reading the level cannot come apart. A row whose season is
**empty** is skipped rather than treated as another all-season answer: the region's own field is
already what every season means, and `create_region_weather` **replaces** the row a season already
has rather than adding a second, since two rows naming one season is a coin toss over which the
region follows.

In JSON the rows are nested under the region beside its tracks (`weather_by_season`), for the reason
the tracks are -- a flat list with indices into the regions would hand the wrong region's weather
over if a save renumbered them -- and the key is **omitted entirely** where no season differs, so a
region that follows one pattern all year reads and writes exactly as it did before. In binary they
are appended after the 0.5 object block, guarded by `binary::has_version(s, 1300)`, so a 0.12 file's
regions have none -- which is what they had.

In the editor the region's own field is the "Weather" combo and the rows are "Weather by season"
beneath it, each a season combo and a pattern combo with a delete button; "Add season" picks the
first season the region has no row for, so pressing it twice cannot make two rows naming one season.

There is deliberately **no fallback to the project's first pattern**, unlike the rule sets. A region
with no weather has none, which is the ordinary case — most of a map is indoors or simply not
raining — and defaulting it would make every region weather by accident. `project::weather_of`
answers `kNoWeatherPattern` for an unnamed one, and the Objects panel's field is a **combo over the
project's patterns**, not a text box, for the reason the portal destination fields are: a typed name
is indistinguishable from a working one, and a pattern naming nothing is not an error but weather
that never falls. A value naming no pattern is listed red and disabled, so it can be seen and
replaced.

The tiers of every pattern span the project's one flat `weather_tiers` table — the same shape a
tileset's groups and a scatter profile's objects use: always packed, in the order the patterns are
listed, with `level::validate_patterns` the backstop that drops all of them rather than let one
pattern read another's tiers. They are kept **sorted by level**, so "the heaviest tier the shed
reaches" is never a search, and `add_weather_tier` is what sorts them — a file's tiers come back in
through the same call the editor uses, so a file cannot hand a pattern a shape the editor could not
make.

**It is written inline in the manifest**, not in files of its own — unlike the tilesets, rule sets
and scatter profiles. The whole of it is a handful of names and numbers, and nothing outside this
project would want one pattern on its own. Every optional field is omitted at its default, so a
drizzle that only names an overlay is one short object, and a manifest whose world never rains gains
neither key — one written before 0.12 reads back unchanged.

A region's pattern name is the one thing a *level* carries, appended to the region's binary record,
which is positional — so it is guarded by `binary::has_version(s, 1200)` and a 0.11 file's regions
all read as having no weather, which is what they had.

**The Weather window** (View > Weather) is two tabs, because the two halves answer different
questions: **Effects** is the drawables with the chosen one's fields, **Patterns** is the tiers with
the chosen one's thresholds and statuses. Under the tiers the lookup is **shown answering** — "in
summer at 20: heavy_rain over, rain_impact under" — against a `rain_shed` the user drags, since
whether the thresholds are what the author meant is otherwise only visible by running the game.

**The repeat is previewed in the viewport**, not in the window ("Preview it over the map",
`editor::draw_weather`). A 32x128 sheet shown at its own size is nothing like the same sheet repeated
over a screen: the gaps, the drift and the opacity only mean anything at the scale they are seen at.
It is drawn in **screen space** — not scrolled with the map, not scaled by the zoom — because that is
how gft draws it, and it is what makes it read as weather in front of the world rather than texture
painted onto it. The frame comes from `level::sequence_frame`, the one function every consumer of a
sheet goes through, so what falls here cannot drift from what the game loads.

**The axis an effect does not repeat along is one band, and it is anchored inside the view**
(`editor::weather_span`). A tiled axis starts a whole tile before the canvas and is pulled back by
the drift's phase, so the sheet slides in from off the edge rather than appearing at it -- and
applying that same pull-back to an axis drawn *once* put the band a whole tile above (or left of)
the canvas, where `kHorizontal` and `kVertical` both drew nothing at all. A band off the canvas
looks exactly like an effect that is not drawing, so the span is a free function the scripted
session checks the numbers of (steps 80-82) rather than something left to the eye; it also draws
the one-band path for a frame, so the branch is exercised and not only measured. Every effect
authored so far repeats both ways, which is why it went unseen.

**An effect has a sound** (`WeatherEffect::sound`, a file in `assets/audio`, and `sound_level` from 0 to 1): what is
heard for as long as it falls. It is a `"sound_track"` of a `"track"` and a `"level"`, which is what gft gives the
overlay that an effect becomes. With none there is no key, and gft goes on playing what it has for an overlay of
that name. The effect is what has it, not the tier, so a light and a heavy rain that sound different are two effects,
as they are two sheets. It is chosen in the Weather window through the same field a material's sounds are
(`audio_file_field`).

**An effect says whether it is snow** (`WeatherEffect::snow`, "Snow" in the Weather window), and only snow ever lies on
the ground in gft: rain goes straight into it, however cold it is. It is an optional `"snow"` in JSON, left out where
it is none. What a tier has falling is what counts, or its underlay where it has nothing falling. A project from
before 0.25 could not say, so an effect in one is snow if it is called something with "snow" in it
(`level::is_named_for_snow`), and gft reads such a project the same way. A new effect starts as what its name says.

**How cold that takes is the season's**: `Season::snow_below`, under which snow that falls lies, and
`Season::thaw_above`, from which what lies melts as fast as it ever does; between the two it is the faster the warmer
it is. Both are degrees C, as `temperature` is, which is only the mean: gft's days go some 7 degrees above and below
it. The seasons panel keeps the one from going under the other. In binary `thaw_above` is behind
`binary::has_version(s, 2500)`. Neither changes anything in lvl.

### Songs and sounds

**View > Songs** is where the game's music and sounds are written. The engine is `@lvl_sound`
(<https://github.com/briancairl/lvl-sound>), pinned to a commit in `MODULE.bazel`; the game pins it too, so that what is
heard here is what it plays, and the format of a song is lvl-sound's to change. To work on both at once, build with
`--override_module=lvl_sound=$HOME/dev/lvl-sound`. Why it is as it is, and what is still to come, is in
`docs/sound-design.md`. **No songs, sounds, instruments or soundfonts are shipped**: the tests have plain tones.

**A song is elements wired together** (`sound::Song`): some give notes (a piano roll, a sequencer), some turn those into
sound (an oscillator, a soundfont instrument) or make it by themselves (drums), some change it (delay, reverb,
vibrato, pitch modulation), and a speaker is where it is heard. Its **scenes** are other notes and mutes for the same
elements. **A sound is a song that plays once** (`Song::one_shot`): it has a length and up to eight variants, and is
edited in the same window.

- **They are files, and not in the manifest**: `songs/*.song.json` and `sounds/*.sound.json`, always JSON. What plays
  one names its path, as it would a recording, and the game goes by the ending (`audio::sound_kind`), so
  `save_song_as` sees to it that it is the right one. Only the soundfont is the manifest's (`"soundfont"`, optional).
- **The open song is a document of its own** (`App::song`): it has a file, unsaved changes and undo steps, none of them
  the level's, and stays open when another level is. While the Songs window has the focus, its keys are the song's
  (`song_shortcuts`): Ctrl+Z, Ctrl+Y and Ctrl+S, Space to play, and the arrows, Delete and the clipboard for notes.
  Saving everything saves it as well, the title's star and the quit prompt count it, and opening another asks first
  (`request_song`, `song_prompt`). In a project it is saved without asking where, under its own name.
- **An undo step is a whole song** (`audio::History`), made once the mouse is let go of (`song_changed` marks it, and
  `songs_window` commits it), so that a drag is one. They are packed into what `songs` has left, and the oldest go.
- **A drag is done afresh to the notes as they were when it began** (`PianoRoll::before`), so snapping never adds up.
  Notes past the end of a clip are kept, and not played. "Fit to notes" has it end where the last of all its notes
  does, at the next line of the grid (`audio::length_of_notes`).

**Vibrato and pitch modulation change the sound and not the notes**, so they go after an instrument, drums or a whole
mix. Vibrato is quick and goes by the second. Pitch modulation shifts by up to two octaves, and goes up and down from
there by the beat, in one of six shapes; its shift can follow the game. A song with either is of version 3, which a game
with an older lvl-sound refuses to read, so the game's has to be as new as the editor's.

**Parameters can move by themselves as well**, which is the song's own ("In the song", behind the "~" before each):

- **What moves one adds up**: what it is set to, or what the game has it be, and then its wave and its curve, held within
  what the parameter may be. So none of the three gets in the way of another. Those that are `fixed` have none.
- **A wave** goes up and down by the beat, from where the song begins and in every scene. A parameter has one at most.
- **A curve** is a scene's: points with straight lines between them, over a length of its own, after which it starts
  over. Two points at one tick are a jump. In a sound, which ends, it stays where it got to. Those past its end are kept,
  as notes are.
- **It is kept as what it adds, and drawn as what the parameter comes to** (`song_curve.cpp`), so it moves along when the
  parameter is set to something else. The lane is under whatever plays notes, and shares the piano roll's scroll, zoom
  and grid. The shade around the line is how far the wave goes.
- A point is added, moved and taken out through `audio::add_curve_point` and the like, which keep them in order: one
  that is dragged stops at those beside it, so that its index stays its own while it is held.
- **A curve may have a second shape, which something in the game turns it into** ("Reshape by" over the lane;
  `audio::reshape_curve`): one for night and one for day, say, and in between it is as far from the one to the other as the
  day is. That changes the shape, where following the game from the "~" moves all of it up or down; both can be had at
  once. The second starts as a copy of the first, and one of the two is drawn in at a time (`CurveLane::second`, named by
  `signal_end`), over the other in blue and, in white, what they come to with the sliders of the Game tab. They are as long
  as each other. Taking the first away leaves the second as the only one (`audio::remove_curve`), and only
  `sound::remove_curve` takes both.
- A song with either is of version 4, and of version 5 with a second shape. One without is written as it was.

**A song can follow the game**, which tells it seven things in every frame, each from 0 to 1 (`sound::GameSignal`:
daylight, rain, wind, cold, season, speed and danger). They are lvl-sound's names, and what each is measured from is
gft's business (`system/signals.hpp` there), so a change to that is a change to `signal_help` here.

- **A parameter follows one** (`Modulation`) from the "~" before it, between two values, in place of the one it is set
  to. Those that are `fixed` cannot, as changing them would start a voice afresh.
- **Which scene plays** is said by the first of the song's rules that holds as a bar begins (`SceneRule`). With none
  that does it is the first scene in the game, and here the one that was chosen.
- **The Game tab** has both, and sliders that stand in for the game (`SongWindow::signals`). Those are the editor's: no
  part of the song, nor of its undo steps. `audio::set_game` hands them to the song that is edited, every frame, and
  what is played beside it (a note tried out, a file) hears nothing of them.
- **Some elements write notes of their own**: a random walk, a Euclidean rhythm, a drone, and an arpeggiator of what is
  wired to it. They go by a seed, so it is the same every time. Trying out a note leaves them out (`make_audition`),
  and waves and curves too.
- A sound follows nothing, since the game renders it as it loads. The tab says so.

**Playing** (`audio::Output`): the device is lvl-sound's (`//playback`, over miniaudio), opened when there is first something to hear and rested when
there has been nothing for a while. One song is played as it is edited, and one other thing beside it: a note tried out,
or a file. The audio callback allocates nothing. A changed song is copied and handed over whole
(`sync_song`, on every change), and goes on from where it was; the lock that takes is held only to exchange a pointer.
The scripted session has `OutputMode::kManual`: it plays when it is asked to, and looks at what came out.

**Every place for an audio file is `audio_file_field`**: a play button, the file's name (red if it is not there), a
list of the songs or sounds of the project, and "Edit" for one made here. `AudioUse` says which of the two is offered;
the other is amber, as the game cuts a song off where a sound should be. It is heard by itself, at neither the volume
nor the pitch that it is given there.

**A soundfont** (SF2 or SF3) is what soundfont elements and MIDI files are played with. It is read when it is first
needed (`soundfont`), into the arena of that name, and is played from there: an SF2 takes its own size and next to
nothing more, and an SF3, which is compressed, several times its size. The arena is 60% of `sound`, which is 245 MiB
unless `--memory` says otherwise, and one that is too big is an error that says what to start with. The game keeps all
of its own in memory too, so it is best given a small one (below). The
game plays with the soundfont the project names, unless its own config names another, such as the small one.

**View > Soundfonts makes small soundfonts of big ones** (`font_tool.cpp`, over `//audio:font_file`): the instruments of
one are listed, tried out on a keyboard, ticked, and exported as a font of their own. It is only read, can be any file,
and is not copied into the project.

- **Its size does not matter**: only its tables are read into memory, and samples go from file to file a piece at a time
  (`ExportFontJob`). So one that is too big to play the project with can still be cut down to one that is not. What is
  tried out is a font of the one instrument, with only the samples that the one note plays (`FontNote`).
- The size shown is what the file will be, to the byte (`plan_font`). Instruments share samples, so it is less than what
  the list has beside each comes to.
- **"What the project plays"** ticks what its songs, sounds and MIDI files need (`project_font_use`, `pick_used`), and "Make
  a smaller one..." in the Songs window's menu opens the font in use that way. A file of those that cannot be read stops
  it: what it plays would be missing. One that the font lacks is ticked as what would be played in its place.
- It is never written over the font that it comes from. "Have the project play with it" goes through the same import
  prompt as any other soundfont, once the job is done.

**The Project panel lists the soundfonts** in `assets/soundfonts/` (`soundfont_files`, looked at again once
`SoundfontFiles::stale`), and the one in use wherever it is. Each has a delete button, and "Remove it from the
project..." in the Songs window is the same for the one in use (`request_delete_soundfont`). **This deletes the file**,
unlike removing a level or an animation set: it was copied in, is often the biggest file there is, and nothing else of
the project names it. A file anywhere else is only no longer used (`find_own_soundfont`). "Stop using it" keeps the file.

**A MIDI file can be used as it is, or made into a song** (New > Song from a MIDI file), with a piano roll and a
soundfont instrument for each track and channel. What a song has no place for (tempo changes, pitch bends, controls) is
left out, and the window says how much of it there was.

### Dialogues

**View > Dialogues** is where what characters say to each other is written, as a graph of steps on a canvas. The game goes
through it, and keeps what has come of it for each two characters who have one: where they are in it, how often they have
been at each step, which answers were given, and its facts, which are whole numbers. Conditions are held against those,
which is how what is said depends on what was. gft's `CLAUDE.md` ("Dialogue") has how it plays one.

| step | what it does |
|---|---|
| Say | one of the two says something: whoever has the dialogue, or the one it is with |
| Choose | the player picks one of up to eight answers, each with a condition if it needs one, and given only once if it says so |
| Branch | goes on by the first of its cases that is so, or else by "otherwise" |
| Remember | adds to a fact, or sets it |
| Event | tells the game of something, by a name and an argument: a signal to every behavior that waits for one by that name |
| Give | one of the two gives the other something they carry: the item named, or what the player picks where it is theirs to give and none is. It goes on another way if nothing was given |
| End | it is over, and its wire goes to where the two begin the next time |

- **They are files, and not in the manifest**, as songs are: `dialogues/*.dialogue.json`, always JSON. In memory a step is
  known by its place and in the file by its name, which is also how a saved game knows it. Steps are in the order of their
  names in the file, so **a step's place is not the same after it is read back**: go by `find_node`.
- **A file with a key that lvl does not know is refused**, rather than have it be lost when it is saved.
- **The open dialogue is a document of its own** (`App::dialogue`), as the open song is: unsaved changes, undo steps that
  are each a whole dialogue (`dialogue::History`, made once the mouse is let go of), keys of its own while its window has
  the focus (`dialogue_shortcuts`), and a question before another takes its place (`request_dialogue`). Unlike a song it
  has a file from the start, in the project, so there is never any asking where to. `documents_modified` is for whatever
  has to know of either.
- **The canvas** is `dialogue_graph.cpp`. Dragging from a way out to a step wires it there, and letting go over nothing
  asks for the step to put there. Where a box and its ports are is `node_height` and `port_y` in `//dialogue`, which
  `arrange` lays them out by as well.
- **What is wrong with it is listed** (`check`): steps that are never come to, going around with nothing said, answers that
  may all be closed, and giving what is no item of the project, which the window adds as `check` has only the dialogue to
  go by (`look_for_problems`). None of it keeps it from being saved.

**A character is given them in their properties** (`GameObject::dialogues`, `object_dialogues`): one with whoever the
player plays, or one with each of several by name. In `objects.json` that is `"dialogue"`, a file or one by name, `""`
being whoever plays. It is kept as one interned text (`read_dialogues`, `pack_dialogues`), since a `GameObject` has to
stay within 512 bytes and nearly none has any. Renaming an object renames it there too. `check_game_object` reports one on
something that cannot talk, one with nobody, and two with the same one, which the game refuses.

**No dialogues are shipped**, and what is in the tests is a placeholder.

### Behaviors

**View > Behaviors** is where what an object does by itself is drawn, as a behavior tree. The game goes through it from the
top in every tick; gft's `CLAUDE.md` ("Behaviors") has how, and what each step comes to.

- **Three kinds of step** (`kind_of`): those with any number under them (amber: Sequence, First that works, All at once, Any
  one), those with one (If, When, and how often or for how long), and those that are something to do (green).
- **A step is under one other at most, and those under one are in the order of their `x`**, from left to right. Nothing
  else says which comes first, so dragging one past another is a change of what the game does, and what is under a step
  comes along with it (with Shift it does not). In the file it is the order of `"children"`, and where that and the places
  disagree, as in one that somebody wrote, the steps are laid out anew as it is read.
- **Everything is by name, and only held against the project here** (`look_for_unknown_names`): items, objects, statics,
  levels, seasons, markers and portals, and the facts, steps and events of the dialogues that whoever has the behavior has,
  which are read from their files for it (`look_for_hints`). Each field can be typed in as well as chosen from, as what it
  is about may be made later. Renaming an object does not rename it in a behavior; it is listed as unknown then.
- `fields_of` says which members a step has a use for, and the fields, the file and the tests all go by it: **a key that
  a step has no use for is refused**, as with dialogues. `set_defaults` has what the game takes where a file says nothing.
- **The enums are in the game's order with the game's names** (`data/behavior.hpp` there). A new kind of step goes in both.
- It is a document of its own (`App::behavior`), in all ways as a dialogue is, and `documents_modified` is for it too. The
  canvas is `behavior_graph.cpp`, the fields of a step `behavior_fields.cpp`, and the rest `behaviors.cpp`.

**Any object can be given one in its properties** (`GameObject::behavior`, `object_behavior`), or under "Who has it" in the
window, and any number the same. In `objects.json` that is `"behavior"`, its path from the project's root. Statics and lights
have none.

### How finely the game simulates its weather

gft works its weather out on a grid of its own, coarser than the map. **`Settings::weather_cell` is
the side of one of its cells, in map cells**, edited under Catalogs & seasons > Level as "Weather
cell" with the grid that makes (`level::weather_grid`, rounded up) shown beneath it. It is in
map cells rather than pixels so that a weather cell always lines up with whole cells of the map, and
0 -- the default -- leaves the size to the game. It is the level's because the right answer depends
on the place: a small cave can afford a cell per tile and a 1280x1280 island cannot.

It changes nothing in lvl, as `z_sorted` does not. In JSON it is an optional `"weather_cell"` in the
settings, omitted at 0; in binary it is appended to `Settings` behind `binary::has_version(s, 1600)`.
Both loaders refuse one outside 0..`kMaxWeatherCell`. The same goes for the heightmap: gft takes
its weather's elevation from the first `height` layer, fitted onto the terrace levels.

### What the game's weather starts with

gft starts a level with weeks of weather behind it, so what is falling where as a game begins is whatever
came of that. Three kinds of layer say otherwise, one for each place the game keeps water in, and each a
scalar plane like a heightmap (`is_starting_moisture`):

- **`kHumidity`**: the air. 1 is all it can hold there, and **what is over 1 is falling from the first frame**.
- **`kAccumulation`**: lying on the ground, which is snow where it is cold. 1 is a full cover.
- **`kMoisture`**: soaked into the ground. 1 is as wet as a body of water.

**0 says nothing**, and leaves the cell to the game; 0.001 is how a place is said to have none. So a layer
only speaks for where it is painted, and the previews show nothing where it is 0. The game reads the first
layer of each kind (the lowest) whether it is shown or not, as it does the heightmap, so there may be spare
ones to try things out on.

They are painted with what paints heights: the brush, Rect and Fill, and Generate's Fill and Scatter can
take a band of one. Under "Paint value" the Layers panel has amounts by name (`moisture_paint`: "Shower",
"Downpour", "Covered", ...), each of which sets the brush to write it. A brush never takes one below 0.
The previews are in the hues of the game's own debug views of the same three (Settings > Debug > Weather).

In JSON a layer's kind is its name, and in binary the next three numbers, so no older file changed. A
sectored export has them in whole thousandths (`moisture_steps`, at least one for anything over 0), after
the layers the game keeps in memory and before the heightmap, and leaves out one that is 0 all over.

### Layers that animate

A layer of waves, of flowers moving in wind, of a torch: **a tile layer whose tiles are drawn
through a cycle of frames, the whole layer in step**. Two pieces, and they are deliberately in
different places.

**The frames are the tileset's** (`level::TileAnimation`, beside the seasonal variants), because
they are a property of the art: a wave tile's three frames are the same three wherever it is
painted, they travel with the atlas in the standalone `lvl-tileset` file, and removing the tileset
takes them with it. `frames[0]` is the tile itself -- the tile as painted is frame 0, which is what
a level's cells hold and what a game with no animation draws -- so the cycle is found by it.
`animation_frame(tileset, tile, frame)` is the lookup, and a tile with no cycle is **itself at
every frame**, which is what makes it safe to call for every cell rather than asking first. The
counter is unbounded and wraps on each cycle's own length, so one counter drives cycles of
different lengths and they meet again at frame 0.

A cycle of fewer than two frames is a still, and a still is the **absence** of an entry rather than
an entry saying nothing: `set_animation` drops one, so no lookup pays for rows that do not move. A
re-slice drops a whole cycle whose frames the atlas no longer has rather than the one frame, since
a cycle that stutters on a tile which is not there is worse than the still it was before.

**The rate is the layer's** (`Layer::animation_fps`, 0 for a still layer), because a layer animates
as one thing: every wave of an ocean moves together, which is what makes it read as one body of
water rather than a field of independent twitches. Two rates means two layers, and that is the
honest way to say it.

**It is a field on the layer and not a `LayerKind`.** An animated layer holds the identical
`TileGrid`; a new kind would fork every tile-layer path -- painting, fills, derivation, the
overlays, export -- for no difference in data. `z_sorted` is the same shape and there for the same
reason: a tile-layer-only field on the common `Layer`.

The season picks the tile and the animation then runs **that** tile's cycle, so a tile with a
winter alternate animates through the winter frames rather than the summer ones.

**Alt+click a tile in the palette takes the whole cycle it belongs to** into the selection --
`find_animation_with_frame`, not `find_animation`. A cycle is **keyed by its first frame**,
because frame 0 is the tile a level's cells hold; that is the right key for drawing and the wrong
one for "what cycle is this tile part of?", which is what someone pointing at one of the later
frames is asking. Alt is latched at the mouse **press** rather than read at the release, since
letting go of the modifier first is natural and would otherwise do a plain click and say
nothing. A
cycle's frames need not sit together in the atlas, so selecting them by dragging is a matter of
remembering where they all were -- and the selection is what "Cycle from the palette selection"
re-cuts from, so this is how a cycle is *edited* rather than rebuilt from scratch. The anchor and
the chosen tile stay on frame 0, which is what the cells hold and what the cycle is found by, so
taking one and re-cutting it gives the same cycle back. A tile with no cycle says so in a tooltip
rather than falling through to a plain click, since Alt is a deliberate ask. Alt is claimed
(`SetKeyOwner`) while it is held over the palette, as the viewport's layer peek claims it.

In the editor the cycle is cut from the **palette selection** (Tilesets > Animation), like a tile
group and for the same reason: the palette is already how several tiles are picked, and the frames
of a cycle sit side by side in an atlas as often as not.

**The palette can only offer tile-index order, and that is rarely the order a cycle runs in**, so
a cut cycle is then put in order one frame at a time: clicking a frame picks it, and `<`/`>` move
it (`move_animation_frame`), **Duplicate** repeats it and **Remove** takes it out. Duplicating is
not a convenience -- a ping-pong (1 2 3 2) needs a frame twice, and no order of distinct frames
can say one.

**`TileAnimation::tile` is always `frames[0]`**, so moving a frame into first place **re-keys** the
cycle: the cells painted with the old first frame stop animating and the ones painted with the new
one start. That is a real change rather than a reordering, which is why the buttons say so in
their tooltips -- and why a move or insert that would key a cycle on a tile **another cycle already
claims is refused**: two cycles found by one tile is a coin toss over which a cell runs. Erasing
down to one frame removes the cycle, the same rule `set_animation` keeps, since a cycle of one is
a still. The rate is a drag on the layer
(Layers > Animate), which also says how many of the layer's cells carry frames, in amber when none
do, because a rate on a layer whose tiles are all stills is the quiet way this does nothing.

**View > Animate** plays the cycles in the viewport. Off is the default and off is the truth: a
level's cells hold frame 0, which is what every still of the map is. It exists because a rate and
a list of frames are otherwise visible only by running the game -- the same reason View > Ground
parts exists.

### Splitting the ground out of a tile

`beneath` covers a tile that is flat ground entire, and in a real tileset almost none are. Measured
over the tree groups of the project these sprites come from, the ground ink -- the pale skirt, the
shadow ellipse -- is 10-20% of each tree's **bottom row** and ~0% of every other row, and it is
mixed into the same tiles as the canopy and the trunk: not one tile of any of those groups is
purely ground. Marked `beneath` the leaves go under the character too; left alone the skirt is
painted over the feet of a character standing on it. One tile cannot say "these sixteen pixels at
two depths", and no flag can make it, because the division is in the art.

So the art is cut. **`TileInfo::beneath_tile`** names the tile holding the ground that was taken
out of this one, and a game draws that at the same cell in the pass beneath its objects while this
tile sorts among them.

**The ground tiles are appended to the same atlas, as whole rows below the last one.** A tile's
index is its place in the slicing grid, so appending moves no existing tile and **no level has to
be rewritten** -- the cells keep the indices they have and gain a second half. A second tileset
would have been the other option (lvl has always drawn from many atlases at once, one per tileset,
and gft gives each one its own texture), and it is the wrong one here: a tile's ground part has to
travel with the tile, and a tileset file is a thing you hand to another project.

**The editor's split tool** (`editor/src/split.cpp`, View > Split ground, or "Split tiles..." in the
Tilesets panel, which takes the palette selection as it opens) is where the cut is made, in sprites as
well (below), which the **Tiles / Sprites** choice at the top of the window is between. The user
takes tiles from the palette, paints over the ground in them, and `SplitTilesJob` writes a new
atlas with those pixels **moved** -- copied into fresh tiles and cleared where they were, so
nothing is drawn twice -- then `finish_job` re-slices the tileset for the taller atlas (first,
since re-slicing clears a `beneath_tile` past the end) and points each tile at its ground.

Painting a mask by hand over a hundred tiles would be its own kind of unbearable, so the tool leads
with **"pick similar colours"**: one click takes the pixels within a tolerance of the one clicked,
which is what the ground in these sheets answers to -- it is a palette of its own, pale and washed
out against the saturated greens above it. The brush is for the handful of pixels where leaf meets
grass, and right-dragging (or right-clicking a pick) takes mask away, since a cut is got to by
overshooting and coming back.

**A pick is "touching only" by default**, a flood from the pixel clicked rather than every pixel of
that colour: matching everywhere also takes the leaf highlights that happen to share a colour with
the grass (the top of a large tree's canopy is a third pale by the same measure that finds its
skirt). The flood runs in **atlas space, not within the one tile**, because a thing drawn across
several tiles is contiguous across them -- a tree's skirt runs through all three tiles of its
bottom row -- and stopping at a tile edge would be an accident of the slicing rather than anything
about the art; only pixels of the working set are eligible, so it cannot escape into tiles the user
did not pick. It is four-connected, since eight leaks through the single-pixel gaps this art is
full of.

**Taking the palette selection creates nothing**; only the split does. So the window says, before
the button is pressed, which indices the ground tiles will get and how much taller the atlas will
be -- "7 of 9 painted -> tiles 13206..13212, in 1 new row (1502x2272 -> 1502x2288)" -- because
where the new tiles go is the first thing anyone asks of it. "Erase the mask" and "Drop the tiles"
are separate buttons for the same reason: wanting the mask back is the common one and must not cost
the working set.

The original atlas is kept: the split writes `<stem>-split.png` beside it and repoints the tileset,
and a later split overwrites that rather than making `-split-split.png`. **Never one that another
tileset or sprite sheet of the project draws from** (`derived_atlas`, which the snow masks go by too):
those would lose what was cut out for them, so it is `<stem>-2-split.png` then. The mask lives in an arena
of its own (`Memory::split`), because it is the user's work and has to survive between frames, and
the working set is capped at `kMaxSplitTiles`.

**The editor draws the two halves together** -- the ground part first, under the tile, in the
viewport, in `render::compose` and in `render::colorize`'s mean colour -- so the map looks exactly
as it did before the cut. Only a game that sorts against objects has any reason to separate them.

Which leaves a correct split looking like nothing happened, and a tool you cannot tell has worked
is a bad tool. So **View > Ground parts** (`View::split_parts`, a `SplitParts`) is how one is
seen, in the map rather than in the atlas. **Drawn** is the default and the truth. **Coloured**
tints those halves where they lie, which says the cut took and where it landed. **Hidden** leaves
them out, which says whether it took the right pixels: what is left is the half that will sort
among the game's objects, so a skirt still clinging to the canopy shows up at once.

**The ground parts can be taken out as a layer of their own**: "New layer from ground parts" in the
Layers panel, while a tile layer is selected (`editor::add_ground_layer` over
`level::add_ground_layer`). Every cell whose tile has a `beneath_tile` puts that tile at the same cell
of a new tile layer, "<name> ground", directly below the source, where the ground was being drawn;
it takes the source's visibility and opacity and is never z-sorted. It reads **one** layer, since a
cell holds one tile and two split tiles stacked at a cell have a ground part each. The part is the
tile's as *placed*, not as drawn this season, because the cells outlive the season being looked at.
A layer with nothing split on it reports that and adds nothing.

The source is untouched and its tiles keep their `beneath_tile`, which is the tileset's to say and
may be wanted by every other level -- so its ground is drawn by both layers. For opaque pixels that
looks the same; a part-transparent shadow is drawn twice and comes out darker. Unlinking the ground
part in the Tile metadata panel is what stops the source drawing it, everywhere that tile is used.
Adding the layer clears the undo history, as any structural change does.

### Splitting the ground out of a sprite

A static has ground in its art just as a tile does, and the same window cuts it out (`editor/src/sprite_split.cpp`;
"Split ground..." in the Sprite sheets window). A sheet and one of its animations are chosen, the ground in its
frames is painted with the same brush and "Pick similar colours", and "Split" (`SplitSpritesJob`) moves it to new
rows at the bottom of the atlas, so no frame there is moves.

- **`FrameGroup::beneath_x`/`beneath_y` say where the ground of a group of frames is**: as big as the frames and laid
  out as they are, so one corner says it for all of them (`SpriteFrame::beneath` is one frame's). In the file it is
  an optional `"beneath": {"x", "y"}` on the group, left out where nothing was cut. **It is lvl's key**, and a gft that
  does not know it ignores it, which draws the sprite *without* its ground.
- **What is painted is the atlas, not the animation** (`SpritePaint::amounts`, a byte a pixel). Sequences share
  pixels -- a still is a frame of a walk, left is right flipped -- so every group with any painted pixel in it is
  split, whichever one it was painted in, and the window counts them before the button is pressed. Groups cut from the
  same place, or one from part of another's, share their ground.
- **Splitting again adds to the ground there is**, in place, and frames cut from the atlas afterwards get what was cut
  out of there (`adopt_ground`). Moving a group's rectangle by hand takes its ground along, and drops the link once
  it is cut from somewhere else altogether (`set_group_rect`). Editing boxes cuts and joins grids with theirs.
- **The sheet's snow mask has to stay as big as the atlas**, so it is written again with it, the ground's part moved
  along. Splitting is refused while that mask has unwritten paint on it.
- **On the map the ground of all the game objects is drawn first and then the objects**, as a game would, so one
  standing on another's ground is not under it. View > Ground parts goes for these too, and View > Full snow lies on
  both halves. Every picture of a sprite in a window has both, and the Sprite sheets window boxes the ground of the
  selected frame. The weather ignores it: what it draws does not stand anywhere.

### Where on a tile snow stays

gft lies snow over the ground as deep as its weather has made it, and at its deepest a cell is white all over.
**`TileInfo::accumulation_mask`** names a tile that takes some of that away: a pixel keeps as much of the snow
as the mask's is light and opaque (`accumulation_at`: red times alpha). White, or no mask, keeps all of it. It
scales how much snow there *is* before the game decides which pixels are white, so half a mask is patches that
come later and go sooner, not snow that shines through. This is `level/accumulation.hpp`.

- **A mask is a tile of the same tileset**, as a ground part is, and is hidden from the palette. Any number of
  tiles can name one, and a seasonal alternate has its own.
- **The topmost tile of a cell that says anything counts** (`accumulation_of`): one with a mask, or one with a
  semantic type and no mask, which is ground that covers what is under it. A tile with neither is looked
  through. The game goes by the same rule, so a change to it is a change to both. **A tile that stands among the
  objects has no say** (`stands`: its layer is z-sorted and it is not `beneath`): its mask is for the snow on
  itself, and the snow on the ground under it is as the tiles below have it.
- It is an optional `"accumulation_mask"` in JSON, and in binary is behind `binary::has_version(s, 2000)`.
- Squashing layers with their look preserved keeps what each cell's snow looked like, bringing a mask along
  from another tileset where it has to (`merge.hpp`).

**Masks are painted in the Split ground window** (`SplitMode::kAccumulation`; "Snow masks..." in the Tilesets
panel, "Paint snow masks..." in Tile metadata). What is painted is what keeps snow *off*, tinted over the tile
(`split_tint`): nothing painted is all of the snow, and full "Mask strength", which the brush has to begin with,
is none. Right takes the paint away, and "Pick similar colours" masks a rock face in one go. That is the other
way round from what is held and written, which is how much stays. Taking a tile that has a mask brings the mask,
to be gone on with. Changing the mode starts what is painted afresh.

"Write the masks" (`AccumulationMasksJob`, `draw_accumulation_masks`) appends them to the atlas as whole rows,
so no index moves. Masks that are alike share a tile, one that takes nothing away is none, and a tile's own old
mask is drawn over if nothing else uses it. It goes to a new file, `<stem>-masks.png`, unless the tileset
already draws from an atlas one of the editor's tools wrote, which is written over. The Tile metadata panel and
its batch edit have the index itself, to share one mask among many tiles by hand.

**View > Full snow** (`draw_full_snow`) lies all the snow there can be over the flat tiles, by the masks. It
reads them from a second texture of each atlas (`Assets::snow`), made when first wanted. What stands has its own
drawn over it as it is: a z-sorted tile (`standing_snow_texture`), and a static (`ObjectLook::snow`). It is the shape of the
snow and not a picture of the game: that has patches, leaves water bare, and holds back on the edges of
terraces where there is no mask.

### Where on a sprite snow stays

The game lies snow on what stands still too, where the sheet it is drawn from says that some stays.
**`SpriteSheet::accumulation_mask`** names an image as big as the atlas, read by the same rule as a tile's
(`accumulation_at`), and none lies on a pixel of the art that is less than half opaque (`accumulation_on`).

- **A sheet with no mask has no snow on it at all**, the other way round from a tile: with nothing to tell a roof
  from a wall there is no right way to lie snow on a house. Characters and items never have any.
- It is an optional `"accumulation_mask"` beside `"atlas"` in the sheet's file, which is gft's key, left out when
  there is none. It took no new version of the sheet: a gft from before it ignores the key.
- **It has to be the size of the atlas**, or the game refuses it. The Sprite sheets window says so in red
  (`SpriteAtlas::mask`), as it does of one that is not there.
- It is chosen, copied into the project and brought along by an imported sheet as the atlas is
  (`FileAction::kSpriteSnowMask`; the prompt asks one thing at a time, so `adopt_sprite_mask` waits for the
  atlas's to be answered).

**The Sprite snow masks window** (View > Sprite snow masks; "Paint..." in the Sprite sheets window) paints it, with
the same brush, strength, colour picking and tint as the Split ground window: what is painted is what keeps snow
*off*. It holds the mask of a whole sheet, a byte a pixel (`SpriteMask::amounts`), and shows the frames of one
animation at a time, each once however often it is played.

- **"Snow lies on it"** is where an animation starts, since a sheet with no mask is under none: ticking it gives all
  of its frames snow, to be painted off. What nobody ticked keeps none.
- "Touching only" stays within a frame, as its neighbours in the atlas are the same thing at another moment.
- "Write the mask" (`SpriteMaskJob`) writes `assets/atlases/<sheet>-snow.png`, over the one there is only if it was
  painted here and is no other sheet's (`sprite_snow_file`). A mask with no snow left in it is taken from the sheet. What
  is outside the frames that were painted is written back as it was.
- Another sheet cannot be taken while there is something not written. What is painted is not undoable; "Go back"
  returns to the mask as it was last written.

### Squashing tile layers

**Edit > Squash tile layers...** (also a button in the Layers panel, while a tile layer is selected)
makes one tile layer of several (`level::squash_layers`, `level/squash.hpp`). A cell holds one tile, so
where several are stacked one is kept and the rest are lost. `SquashPick` says which:

- **Top-most visible**, the default: the topmost tile that shows something, by the same rule as Alt
  over the map (`top_tile_layer`). Hidden layers and all but transparent tiles are looked through.
- **Top-most**: the topmost there is, hidden layers included and however little of it shows.
- **Most opaque**: the one covering the most of its cell, the topmost of equals.
- **Bottom-most visible**: the lowest that shows something.

How much of its cell a tile covers comes from the decoded atlases, which `//level` knows nothing of, so
the editor hands in a table of it (`TileCoverage`, from `editor::tile_coverage`: as drawn in the season
being viewed, the split-out ground part included). The cell keeps the tile as *placed*.

- **A layer the pick does not read is left alone, never removed** (`squash_reads`): only "Top-most" takes
  in hidden ones. A cell whose every tile is all but transparent keeps one of them, since such a tile may
  still be what blocks the cell.
- **Precedence is the level's order**, not the order the layers are listed in, as with `derive_semantics`.
- **The result takes the lowest layer's place**, opacity, z-sorting and animation rate. It is named after
  it with " squashed" added, and the new name matters: drawing height steps finds its layers by name, so
  a squash still called `step 0` would be redrawn as that level's cliffs.
- **It is not undoable**, as no change to the layers themselves is. So the dialog counts first
  (`plan_squash`, again whenever the choice or the cells change): the tiles that will not be kept, the
  cells that may look different, and any layer lying between those squashed. "Keep the originals, hidden"
  adds the result as a new layer directly above the lowest and hides what it was made from.
- A **locked** layer starts unticked. `editor::squash_tile_layers` is the command; it also moves the
  Generate panel's layer indices along.

**"Preserve the look"** draws new tiles where no one tile will do (`level/merge.hpp`), in place of a pick.
It is off to begin with, since it adds to the project's atlas.

- **A cell gets a merged tile when what is there is more than one tile's worth**: several show through one
  another, one is on a part-transparent layer (the result is drawn at full opacity), or one says something
  of the cell, such as that it is blocked, which the tile that is seen does not. Cells stacked alike share
  one. "Hides what is under it" is a test of every pixel in every season and frame, not of mean coverage.
- **The new tiles are whole rows appended to the atlas** (`grow_atlas`, which splitting tiles uses too), so no
  index moves and other levels are untouched. It goes to a new file, `<stem>-merged.png`; only a file of that
  kind that the tileset already draws from is written over.
- **Squashing again adds nothing**: a tile that looks the same and says the same is used instead of a new
  one. For that `draw_merged` always takes the lowest index of several alike.
- **`derive_collision`, `derive_semantics` and `derive_materials` come to the same afterwards**, as placed: a
  merged tile has every collision mask of its stack, the hidden tiles' included, and the semantic type and
  material of the topmost that has one. Its baseline, `beneath` and properties are the topmost visible tile's.
- **Animated stacks get a cycle and seasonal ones an alternate per season**, so one stack may be several
  tiles. The result has one rate, the lowest animated layer's, and a tile that stood still on its layer
  gets a still of its own rather than starting to move. Cycles that only meet after more than
  `kMaxAnimationFrames` run at the longest one's length (`MergeSummary::uneven`).
- **All of them go into one tileset**, the most used that can grow. A stack with a tile of another size keeps
  its topmost visible tile and is counted (`unmerged`).
- A merged tile is at one depth in the game, so the dialog warns when only some of the layers are z-sorted.
- `MergeTilesJob` plans, draws and writes the atlas, and only reads the document. `editor::apply_merge` changes
  the tileset and squashes the layers afterwards, so an atlas that cannot be written changes nothing.

### Deriving a layer from the tiles

Three passes recompute a per-cell layer from what the tile layers' metadata says, so the data the
game is given follows the art rather than being kept in step by hand:

- **`derive_collision`** unions the collision masks of the tiles on every visible tile layer.
- **`derive_materials`** takes the topmost non-empty tile that has a material.
- **`derive_semantics`** squashes **chosen** tile layers into a semantic layer: each cell takes the
  semantic type of the **topmost** tile that has one, which is what makes the result mean what the
  map looks like -- a path drawn over grass is a path, and the grass under it gets no say.

The third differs from the other two in two ways, both deliberate.

**The layers are chosen, not taken as read.** The layers that say what the ground *is* are rarely
all of them: the cliff faces of a height-stepped map are drawn over the ground they stand on without
replacing what it is, and a decoration layer of flowers is not a different kind of ground. So it
reads exactly the layers it is given, **visible or not** -- picking them is the point, and hiding a
layer to see under it must not change what a refresh writes.

**Precedence is the level's layer order, not the order the caller lists them in.** Layer order is
draw order, so "the one on top wins" is a property of the level and cannot be inverted by writing
the call the other way round. The implementation builds the chosen layers' planes top-first in
`scratch` and stops each cell at the first tile that has a semantic type, which is also why a tile
with no semantic type does not mask the one below it.

`keep_unmatched` says what happens to a cell no chosen layer accounts for: cleared to `kNoSemantic`
(the layer then says exactly what the tiles say), or left as it was -- which is how semantics painted
by hand or written by the water-shedding pass survive a refresh. With no layers named at all every
cell is unmatched, so the layer is cleared or left alone entire. A tile's semantic type is read from
the tile as **drawn** during the season, as `derive_collision` reads its collision mask.

In the editor it is **Edit > Refresh semantics from tiles...**, a dialog rather than a menu item
because the layers are chosen; which of them wins is not a choice, so the dialog states the rule
instead of offering one, and lists the tile layers top-first as the viewport stacks them.
`editor::refresh_semantics` is the command (`App::derive`, a `SemanticDerive`): it adds a semantic
layer if the level has none, takes the undo snapshot, and reports how many cells changed. It is one
undoable layer edit, not a job.

**The collision pass has two modes, and the choice is the user's** (`level::CollisionDerive`).
`kReplace` clears the layer first, so it ends up saying exactly what the tiles say -- which is what
makes the pass re-runnable, since a wall whose tile has gone goes with it. `kAdd` unions onto what is
there and clears nothing, which is how collision no tile accounts for survives: a wall painted by
hand, or the water the water-shedding pass blocked. They are not the same pass run twice -- the
additive one cannot take a wall away -- so neither is a safe default for the other's level, and
getting it wrong the quiet way means a wiped wall.

So it is **Edit > Refresh collision from tiles...**, a dialog like the semantic one, for the mode
rather than for the layers: which layers are read is not a choice, as a cell's collision is the union
of every visible one. `editor::refresh_collision` is the command (`App::collision`, a
`CollisionRefresh`): it adds a collision layer if the level has none, takes the undo snapshot, and
reports how many cells changed. Both modes count a cell as changed only if its mask really ends up
different, which is why the pass gathers the visible layers' planes in `scratch` and decides each
cell once rather than clearing the layer and ORing layer by layer.

### ImGui ids

Two visible items of one id in one window is an ImGui programmer error: it draws the "conflicting
ID" tooltip, and the two items share one activation state, so pressing one makes the other look
pressed. **`skip_while_busy` ends the window itself**, so a panel using it must *not* call `ImGui::End()` in
that branch -- unlike the `if (!ImGui::Begin(...))` branch right above it, which must. The two look
alike and the mistake is invisible until a job is in flight *and* the window is really on screen,
which is why it got as far as Ctrl+S with the Sprite sheets window open aborting on ImGui's
"Calling End() too many times". The scripted session covers it now (steps 78-79), and covering it
took two things worth knowing: a docked window whose **tab is not selected draws no body at all**,
so `ImGui::SetWindowFocus` has to run a frame earlier and `WasActive` is what says it worked; and a
save of the demo level finishes before the next frame draws, so the window is drawn **from the step
itself**, in the same frame the job was started in -- ImGui allows a second `Begin`/`End` on a
window within one frame, so that is the real call in the real state.

**The same trap has a second shape, and it bit the Object properties window.** That window's
`Begin` is conditional (its title names the selection, so the result is kept in a `drawn` flag) and
its single `ImGui::End()` therefore has to run whatever `Begin` returned -- which makes
`if (drawn and !skip_while_busy(app))` end the window **twice**, since `skip_while_busy` already
ended it. It is the inverse of the sprites case: there the `!Begin` branch ended one window too
many, here the busy branch does. A window whose `End` is unconditional must test `busy(app)` and
print "Working..." itself rather than call `skip_while_busy` at all. Ctrl+S while editing a region's
weather pattern is exactly that state, since the pattern combo is one of the fields that window
draws, and the scripted session covers both it and the Weather window (steps 84-86).

Covering those took one more thing worth knowing: **`WasActive` is the *previous* frame's state**
(ImGui copies `Active` into it and clears `Active` in `NewFrame`), and a smoke step runs *after* the
panels have drawn, so `Active` is what says a window is really on screen in the frame the step is
running in. `WasActive` works in steps 78-79 only because those windows had already been drawn for
several frames; a window opened by the step before would read as absent.

And **`SetWindowFocus` on a docked window closes any popup opened in the same frame**: the dock
applies the tab selection a frame later by focusing the window, and focusing a window closes every
popup above it. So a step that has to raise a window *and* open a popup in it (the sequence rename
prompt, steps 87-89) focuses the window one step ahead of opening the popup.

Two further habits keep id conflicts out, and both are load-bearing rather than cosmetic:

- **A helper that labels its own items takes an id from its caller**, since the same window may draw
  it twice: `collision_edit` (the Tile metadata panel draws one for the tile and one for the batch
  edit) and `deselect_all_button` (every batch context draws one, and the adjacency window's
  palette-layout and batch-constraints sections are up together) both push that id around
  themselves. A helper whose items are labelled by the caller -- `catalog_combo`, `layer_combo`,
  `input_text` -- needs nothing, and a `##suffix` is enough where one item of a pair shares a label
  with the other ("Ground type" and "Ground type##fill" in the Fill tab).
- **A list of rows pushes the list's name as well as the row's index.** `PushID(i)` alone makes row
  0 of one list and row 0 of the next the same item, which bites wherever a window holds several
  lists whose rows start with a `delete_button` (it is labelled "x##delete" for all of them): the
  Project panel's levels/tilesets/rule sets, the Objects panel's path graphs beside the portal and
  marker rows (which push an entity id, a small number too), and the catalogs panel's two catalogs,
  which is what its `PushID(title)` has always been for.

**The selected object's fields are a window of their own** (`object_properties_window`, View >
Object properties), not a block under the Objects panel's lists. A block beneath them moves down
the panel as they grow, so by the time a list is long the fields are off the bottom -- furthest
from the row just clicked. Double-click a row to open it, or take "Properties..." from a row's
context menu.

It **follows the selection** rather than holding an object of its own, which is what makes it one
window for a marker, a portal, a region and a path node: clicking down a list walks the
properties along with it, and a path node -- which has no row in the panel at all, only a
presence on the canvas -- is reachable the same way as everything else. The title names what is
shown and the `###` keeps it one window, so it stays where it was docked as the selection moves.

**Each of the Objects panel's four lists is a bordered area of its own that scrolls**
(`begin_object_list`). They grow independently -- a level may have two portals and two hundred
path nodes, or a region per biome and no markers at all -- and laid out one after another they
push each other off the bottom, so the one you are working in is the one you cannot see. A fixed
height each means a list is always where it was. They are resizable (`ImGuiChildFlags_ResizeY`),
because the right height is a fact about the level rather than about the editor, and ImGui keeps
what each is dragged to in the `.ini`, so it is set once rather than every session.

### Panels explain themselves behind an info button

**What a panel is for and how to use it is not text in the panel.** It is behind a small "?"
(`info_button`, or `info_header` for a `SeparatorText` with the "?" at the right end of its line),
and it shows in a pop-up **only when clicked** -- hovering does nothing, so the "?" never puts a
tooltip over the controls beside it. A panel shows its controls and its state and nothing else.

What stays visible is what describes *this* level rather than the panel: counts and the last run's
results ("Last fill: ..."), warnings and red "names nothing" entries, short empty states ("No
terrains yet."), and the text of a modal dialog, which is read before it is answered. Help for one
control stays its hover tooltip, since that takes no room. A description that used to be a line of
`TextDisabled` under a heading belongs in that heading's `info_header`; one for a whole window goes
in an `info_button` at the end of its first row.

`info_button` takes an id and `info_header` is scoped by its label, after `###` when the label
carries a count that changes -- the same id rule the rest of the editor follows, since a window
holds several. The text is drawn unformatted, so a `%` in it is just a `%`.

### Marker types, and what a game places at them

A **marker** is a named place with a `type`, and the type is the half of it a game reads: the name
says *which* place, the type says *what belongs there* ("player", "chest"). gft resolves an
object's `spawn` field against it, so an object says what it is and the level says where it goes,
and neither has to know the other's coordinates.

**The project keeps a list of the types it uses** (`Project::marker_types`,
`find_marker_type`/`add_marker_type`/`remove_marker_type`). Which types mean anything is the
*game's* business and not lvl's, so this is a record of what a project uses rather than a
vocabulary lvl knows -- but a free text box per marker makes a typo into a marker that silently
places nothing, so the Objects panel offers the list as a combo with a field beside it that adds
a new one.

**A type is never required to be in the list.** A marker may carry one the project has not listed
-- a file brought it in, or the game gained it since -- and the combo shows it with an "Add"
beside it rather than reading as "(none)". Refusing would stop you placing a marker for something
that exists in the game and not yet here, which is the wrong way round: lvl follows the game's
vocabulary, it does not define it.

**The list is filled in from the levels, not only from the combo.** `refresh_level_entry` harvests
every type the open level's markers carry on each save and load, so a project built by hand, by
another tool, or before the list existed shows its types the first time it is opened. Adding is
idempotent, so opening a project twice does not grow a second copy of each.

`remove_marker_type` leaves the markers carrying it alone: the list says which types the project
uses, and is not what gives a marker its meaning. The manifest writes `marker_types` only when
the list is non-empty, so a manifest from before this reads back unchanged.

This is the list that sprite-bearing entities authored here will be chosen from, which is why it
belongs to the project beside the seasons and the catalogs rather than to a level.

### Deleting

Rows of layers, semantic types, materials, seasons, path graphs, portals/markers, regions and their
ambient tracks, tile groups,
scatter profiles and their objects, soundfonts, and tile properties start with a delete button (`delete_button`). `request_delete` records a `PendingDelete`, and
`process_deletes` (once per frame, after every panel has drawn and never while a job runs) shows a
confirmation dialog listing what else changes, then applies it; Shift+click skips the dialog.
**Deleting a catalog entry retires it; it does not renumber.** Catalog ids are stored in millions of
cells across a project's levels, only one of which is resident, so erasing an entry and shifting the
ids after it would silently turn every sibling level's cells into something else.
`project::remove_semantic`/`remove_material` therefore set `retired` on the entry and leave its id
where it is. Everything the project itself holds is resident, so tile metadata, seasonal variants
and the rule sets' WFC tiles are cleared outright, as are the open level's cells; a sibling's cells
keep the id, and a retired entry reads as "none" everywhere (`render::colorize` draws it
transparent), which is what makes leaving them safe.

`project::intern_semantic`/`intern_material` give a retired entry's name its id back, so a file
naming it does not append a duplicate -- but they deliberately do **not** un-retire it. Interning is
what reading a file does, and a file must not quietly undo the project's decision to remove an
entry.

Retirement is the **manifest's** to carry, so it does not survive opening a *standalone* level:
such a file carries the catalogs itself and is the whole source of the project it is read into, so
the project that comes back has nothing retired. That is the right answer rather than a gap -- there
is no manifest in the picture to have recorded the decision -- but it is worth knowing, because it
means "I removed an entry" is a fact about a project on disk and not about a level file. The catalogs panel lists a retired entry greyed as "(removed)" with a **Restore** button
beside it, which is the one way back; hiding it would leave the user wondering why the ids below it
never close up. Every picker skips retired entries, since nothing new should be given one.

**Compaction is the only thing that renumbers**, and it is a deliberate act. It is planned once
(`project::plan_compaction` -> a `CatalogPlan`: the new id of every entry, or `kRetiredEntry`),
applied to every level of the project (`apply_compaction`), and only then are the entries dropped
and the project's own references rewritten (`finish_compaction`) -- in that order, because until
the last step the plan's old ids are what the project's vectors are indexed by. The catalogs panel
offers it when `needs_compaction` says there is something to do, and clears the undo history, since
every id below a dropped entry has moved out from under the snapshots in the ring. `editor::CompactCatalogsJob` is what drives it across a
project: it plans once, then loads, renumbers and saves every member but the open one, which the UI
thread does in `finish_job` since a job may not touch the document. A member is written back in
**project scope** whatever it was read in, because the plan is the project's: a file carrying its own
copy of the catalogs would be left naming the old ids beside the new cells. If a member cannot be
read or written the job stops, says which, and the entries are **not** dropped, so the ids on disk
and the ids in the project still agree.

`editor::RescanProjectJob` is the other half: it reads every member and rebuilds what the index says
about it, for files changed outside the editor. Both jobs stage through the **spare** document and
project -- the pair a load already uses -- rather than carving a document out of the job arena,
which is the right size by construction where a fraction of the job arena is not: exhausting an
arena is an assert, not a `Status`. Only one job runs at a time, so nothing else is staging into
them. Reading a whole level to learn its grid size and object names is wasteful, and both formats
could read "everything but the cells" cheaply, but that is new I/O surface and is left until a
rescan is slow enough to matter.

`project::remove_tileset` keeps erasing and renumbering -- it drops the tileset and calls all four
`clear_tileset_refs` overloads, for the open level and the three rule kinds -- but it returns a
`Status` and **refuses outright** once the project has more than one member level, since the others
are not resident to renumber. `project::semantic_uses`/`material_uses` only count the resident
level, so the confirmation says "in this level" rather than claiming to know the project.

### Reordering layers

The Layers panel's arrows move the selected layer one place; a row can also be **dragged**, but only
after a **long press** on its name (`kLayerLongPressSeconds`, held as `App::layer_drag`). The press
is the point rather than a delay: reordering clears the undo history, so a click must still only
select and a flick across the list must never reorder it. While a row is carried, a line shows
where it will land, the list scrolls at the panel's edges, and Escape puts it back. Both paths go
through `reorder_layer`; `layer_drop_target` maps the mouse to a layer index from the rows' edges,
top layer first as they are drawn. The ImGui drag-and-drop API is not used, since it starts on
movement, not on a held press.

### Putting a tool down

**A right click on the map goes back to the Select tool from any other** (`put_tool_down`, `viewport.cpp`), and
drops what was half done with it (a region waiting to be redrawn, an edge with one end). The exceptions: with Alt it
is the layer peek's (below), on a path node the Node tool deletes that, and while the left button is held it does
nothing. The click only changes the tool; a menu is for the next one.

**With the Select tool a right click offers the others**, in a menu at the cursor (`kToolMenu`, `tool_menu_items`).
Only those that can do something with the selected layer are in it (`tool_suits_layer`): what writes cells needs a
layer that is not locked, Auto one of tiles, and Pick any at all, while the tools for objects, paths and regions have
nothing to do with layers and always are. On a game object it is that object's menu that opens, with the tools under
"Tool". The toolbar still has them all, from the same table (`kTools`).

### Which layer is on top

Holding **Alt** over the map outlines the cell under the cursor and names, in a tooltip, the topmost
tile layer that shows something there (`top_tile_layer`); **Alt+right-click** selects it **and takes
its tile into the palette** (`pick_tile_into_palette`, which the eyedropper also calls, so the two
cannot drift). Those are the two halves of one question -- which layer draws this cell, and which
tile it draws it with -- and looking the layer up and then eyedropping the same cell was asking it
twice. "Shows
something" is the point: hidden layers, layers at zero opacity and tiles all but transparent at that
cell are looked through, judged by the tile's mean coverage (the alpha of its average colour, as
drawn in the season, its ground part included), so the answer is the layer whose tile is what the
cell looks like. It is the right button because Alt+left is already the Rect and Path tools'. Alt is
claimed (`SetKeyOwner`) while it is held over the map, because a lone Alt press and release is
otherwise ImGui's "move keyboard focus to the menu bar".

### Undo

`UndoStack` snapshots whole layer planes into the undo ring before an edit. Undo swaps the snapshot
with the layer, so the entry becomes its own redo. Object (entity) edits, layer add/remove/reorder and
resizes are not undoable; structural changes (including deleting a layer or a catalog entry) clear the
history.

## Build

Bazel 8 (`.bazelversion`; use bazelisk) with Bzlmod (`MODULE.bazel`). `.bazelrc` sets C++20 and the
`asan`, `ubsan`, `tsan`, `release` and `ci` configs; `user.bazelrc` is imported if present (ignored by
git). Third-party libraries:

- From BCR: `nlohmann_json` (patched via `single_version_override`), `googletest`, `emsdk`.
- Pinned `http_archive`s with BUILD files in `//third_party`: Dear ImGui (docking), ImGuiFileDialog,
  GLFW, EnTT, Bitsery, stb.
- Pinned to a commit with `git_override`: `lvl_sound`.

Third-party headers are system includes, so their warnings stay out of our builds.

- `bazel test //...` builds and runs everything except the wasm target.
- `bazel build //editor:web` builds the web version (tagged `manual`).

CI (`.github/workflows/ci.yml`, ubuntu-24.04) runs these jobs; `CI passed` aggregates them and is the
one check to mark required:

- **Native build & test** under `default`/`asan`/`ubsan`/`tsan`. Display tests run under the host's
  Xvfb.
- **clang-format** (version 18).
- **Web build & browser test**: builds `//editor:web` and runs `platform/web/smoke_test.mjs` in
  headless Chromium; the build and a screenshot are uploaded.

## Tests

- `//core`: logging (incl. no interleaving across threads, death tests on `cond:`), memory, JSON/binary
  serialization and file errors (including a file written before a field existed still reading, via
  the header version in the serializer's context), JSON zero-heap check, jobs/random, images.
- `//level`: floating text broken into lines where the game breaks them, and what its font has no letter for found; a rectangle dragged over an atlas either way round and partly off it, and the whole frames it is cut into,
  drawn a pixel off and against the atlas's edge; a light's flicker staying between the amount it is given and none, smooth from frame to frame
  even after a week, and two lights flickering apart; one box and baseline written over several sequences (from the centre whatever the
  frame's size, only the fields set, part of a grid cut out of it and joined again once it agrees,
  every way of picking frames out of an awkward grid leaving its frames and speeds as they were, and
  frames picked by number and stretched over other lengths); a repeated frame being a frame for each of its
  offsets and nothing else, a group given offsets or none moving the later ones' along, one cut by every
  pick of its frames and joined again with every offset kept, a motion coming back to where it started, and
  one round-tripping beside a grid and a single frame, with one that has no offsets refused; a sprite sheet round-tripping in gft's own shape, with a snow mask and without one (a grid group with per-frame speeds
  beside a single group, the grid's frames stepping right then down, `start`/`stop` picking part of
  a row), one of gft's own sheets reading unchanged, sequences spanning one packed frame table
  (removed with the table and the speeds compacted, and ones that do not pack it all dropped), an
  animation set round-tripping with a bare-string entry beside a full one and **keeping an action
  lvl does not know**, one round-tripping with what it plays in a season (the season's own beating what is for all
  year in that season alone, one that names nothing saying nothing, no key where no season differs, a set told to
  be a static's by its seasons where it has nothing for all year, and a season with no name or no animations
  refused), a static set told from an object's by its own keys and still written static,
  a file that is neither kind refused, a binding keyed on its action and direction by name, and the
  action vocabulary matching gft's; a sheet carrying the `version` key lvl adds (really present in
  the file it writes), one of gft's own sheets having none and being read as version 0 and stamped
  up, and one claiming a version later than this build being read anyway and keeping it;
  a tile's `y_sort_offset` and its `beneath` flag travelling through both formats, and
  `apply_group_baselines` giving each row of a group's footprint the baseline of its bottom row
  (holes skipped, another group's tiles untouched), and a batch edit marking a row of tiles
  `beneath` while leaving the tiles it does not name alone and an edit that does not carry the
  field leaving it as it was;
  a tile's animation cycle travelling through both formats beside a cycle of another length (one
  counter wrapping each on its own, a tile with no cycle being itself at every frame), the cycle
  found and replaced by its first frame, one of fewer than two frames being no entry at all, and a
  re-slice dropping a whole cycle whose frames the atlas no longer has while keeping one it does;
  a frame moved within its cycle changing the order it runs in, a later frame moved leaving the key
  alone while one moved into first place re-keying it, a frame repeated for a ping-pong, a move or
  insert refused where it would key the cycle on a tile another already claims, and erasing down to
  one frame removing the cycle;
  a layer's animation rate travelling through both formats;
  a tile naming the ground cut out of it travelling through both formats (and a tile with nothing
  split out of it coming back with none), a re-slice dropping a ground tile the atlas no longer
  has while keeping one it does, and a batch edit pointing a row of tiles at their ground;
  a layer made of the ground parts of one layer's split tiles (below its source and never z-sorted,
  the other layers' and the unsplit tiles left out, a long name cut to fit, and nothing added where
  nothing is split);
  tile layers squashed into one under each pick (precedence by the level's order, a cell of nothing but
  all but transparent tiles keeping one, a plan counting the same and changing nothing), hidden layers
  left alone but by the top-most pick, fewer than two to read changing nothing, the originals kept and
  hidden, and the result's name cut to fit and not piling up;
  layers squashed with their look preserved (`merge_test`, which draws the map itself before and after, in
  every season and frame): one tile for cells stacked alike, a single clear pixel enough for one, a layer's
  opacity and a split-out ground part drawn in, a second squash adding nothing, the derived layers the same
  with tiles hidden or invisible among them, a still not starting to move, stacks of another size and a
  tileset that cannot grow kept and counted, cycles too unlike counted, the snow on each cell the same with
  masks from two tilesets and in two seasons, and an atlas grown by whole rows;
  the ground cut out of sprites (`sprite_ground_test`): every frame whole when its two halves are drawn and no pixel
  in both, none moved, ground shared by what is cut from the same pixels and not by what only overlaps, a second
  split adding to the first, frames cut later finding it, paint over nothing coming to nothing, frames that reach
  off the atlas refused, and the snow mask moved along; it travelling through the sheet's file, with no key where
  there is none, and staying each frame's own through every way of cutting a grid;
  snow masks (`accumulation_test`): which counts at a cell, a tile standing among the objects having no say, none on what is mostly see-through, masks drawn into new rows with alike ones sharing a
  tile, one drawn over only where nothing else needs it, and an atlas that cannot grow refused; a mask
  travelling through both formats, dropped by a re-slice that loses it, and given to a row of tiles at once;
  a layer's `z_sorted` flag travelling through both formats (one layer authored
  z-sorted and the ground under it not, so both states round-trip); model operations (resize,
  derivation -- including collision replaced or only added to
  (a cell blocked by hand surviving the additive pass and its wall outliving the tile, both going
  when the pass replaces, a hidden layer counting for neither, and a re-run reporting no change) and
  semantics squashed from chosen tile
  layers: the topmost tile that has a semantic type winning, a tile with none not masking the one
  below it, precedence following the level's order and not the caller's list, a subset of the layers,
  the unmatched cells cleared or kept, no layers named at all, and the tile read as drawn in the
  season -- clearing a tileset's references, portals/paths/routes, WFC
  rule learning, rules from a palette layout, a step terrain read from either block shape and from every arrangement (alternating rows in either order, the nine-slices side by side or one over the other, step-ups first or second, and a block whose size is not the arrangement's refused), batch
  tile and constraint edits (scatter weight included), a tile group filed under a folder still found
  by name and keeping that folder when it is replaced, a typed folder made tidy, a group re-filed
  keeping its name and index, a folder moved into another or to the top level taking its subfolders
  and keeping its own name (a parent and a folder whose name merely starts the same left alone), and
  a folder moved into itself, the top level moved, or a move overflowing a name refused with nothing
  moved, tile groups spanning one packed cell table
  (replaced by name, removed with the table compacted, holes and cells outside the footprint, a
  group refused for having no name, no footprint or nothing but holes, a cell past the last tile
  taken as a hole, a re-slice keeping the shape, and groups that do not pack the table all dropped),
  a region covering the map never picked ahead of the objects standing in it while the smallest
  containing one is (`pick_region`), a region destroyed taking its ambient tracks and leaving
  another region's alone, terrains from a
  nine-slice or an inner-corner block, the whole thirteen-tile set plus spare middles in one
  selection, the inner corners read on any side of the nine-slice and lined up with either end of it
  from a fully selected rectangle (and taken wrongly from the left, or from the top when they line
  up with the bottom, without saying so), inner corners facing in drawing a hole and
  facing out a cross, the sides-first fallback, what each neighborhood distinguishes); full JSON and binary round trips with 4 workers and with 1 (tile groups, their holes and the folders they are filed under among what they carry, and a standalone tileset file taking its groups to another project), JSON→binary→JSON
  stability, a project-scope save leaving the shared sections out and round-tripping against a
  project that already holds them while leaving it untouched, the loader saying which scope the file
  it just read was written in, a project-scope level naming the rule
  set it uses and resolving to it in a project that holds the sets in another order, a standalone
  level carrying only the set it uses and taking its name from it, a portal target written as a path
  becoming the member whose file it names, one that names no member keeping a stem and warning
  rather than failing, the standalone scope being the
  default and still reading into an empty project, standalone files moving between levels, a
  standalone scatter profile moving into a project with no tilesets and different catalog ids (its
  ground type interned by name and its height level carried, re-reading it interning rather than
  duplicating, another profile beside it untouched, and one using no optional test carrying none),
  malformed/truncated files, a level whose layers
  and file are bigger than one worker's share, saves split across waves and saves streamed layer by
  layer (both byte-identical to an unsplit one), a load with worker arenas far too small to stage a
  layer, headers at their widest.
  a level's weather cell travelling through both formats, being left out of the file while it is the
  game's to choose, refused outside its range, and a binary level from before it still reading.
  a region's weather pattern name travelling through both formats, beside a region that names none,
  and a season following a pattern of its own beating that name for that season alone (nested under
  its region, no key at all where no season differs, and each region keeping exactly its own rows
  when one between them is deleted); a season's own pattern beating the region's and going with the
  region when it is destroyed, a season named twice replacing its row rather than adding a second,
  and a region with none of its own having none.
  A material's sounds travel through both formats, and a binary tileset from before it had any still reads, as
  does one from when it had only the first five.
  Regions round-trip in both formats with their biome, acoustics and ambient tracks (one naming a
  season, one naming none, and a region with no tracks at all), and a region deleted between two
  others still leaves each remaining region exactly its own tracks.
  What the weather starts with is counted in whole steps, travels through both formats, and is exported with
  the first layer of each kind that says anything, before the heightmap and whatever order they are in.
  A level exported in sectors reads back to exactly the cells it was cut from, its first heightmap last
  and in whole steps, with partial sectors
  at the far edges, blank layers left out and hidden ones handled as the game needs, a re-export with
  fewer sectors leaving no stale one behind, and sectors that cannot be made a `Status`. Linked sectors hold the cells inline ones do.
  A project's level has its cells in one file beside it, of the types that gft asks for, and goes from linked to inline
  and back byte for byte; one with some layers of each reads; saving again leaves no cells that nothing has, and a
  copy's alone; a save cut short at any point leaves a level that opens; and cells that are missing, cut off, changed or
  another level's are a `Status` naming the layer.
  Where a portal is come out of and its door travel through both formats, beside a portal with neither and no key for
  them, and a binary level from before them still reads.
- `//project:game_objects_test`: names unique among a kind, the equipment tree (no cycles, one carrier
  each, slots ordered and limited by type and bonus), renaming and removing followed through, what
  `check_game_object` reports (floating text the game has no letters for among it), the resting sprite (in a season with its own and in one without), gft's own config read and written back with
  nothing lost, a wrong file leaving the project alone, a project with none gaining no file, many removed
  at once with the index still right, statics holding things (four, never a character, copied and removed as
  equipment is, and read and written as `"items"`), a light's flicker written only where there is one, and a forest of
  thousands written, read back and looked up. And paths: read, written only where there is one, and followed when
  renamed in their own level alone.
- `//project`: a material's sounds surviving the manifest, one that says only its file getting the defaults for its
  event, and events, volumes and pitches the game could not play refused; the sector size and each level's index surviving the manifest, and neither key written
  for a project not using them; weather effects and patterns added and found by name (a second of one name refused),
  their tiers spanning one packed table across several patterns (adding to the first moving the
  second's span, removal compacting it, and spans that do not pack it all dropped), the heaviest tier
  the shed reaches being what draws (nothing below the lightest threshold, and a tier naming the
  season beating the all-year one at the level they share), a region resolving its pattern season by season (the season's own row, the region's own
  field everywhere else, and a row naming a pattern that has gone resolving to nothing rather than
  falling back), and the manifest carrying the effects
  with their drift, repeat, opacity and sound (one the game could not play refused) and the patterns with their tiers, seasons and statuses (a
  project whose world never rains writing neither key, so a manifest from before 0.12 reads back
  unchanged); sprite sheets and animation sets added, found and interned by name, a sequence
  renamed taking every binding, set preview and weather effect playing it along (a binding naming
  another sequence left alone, and a name any sheet already defines, an empty one and an index past
  the end all refused with nothing moved, and a rename to its own name rebinding nothing), a sequence found
  across every sheet with a duplicate reported (gft asserts on one), the manifest naming each
  sheet's and set's own file and round-tripping their frames and bindings, and two files holding a
  sheet of one name refusing the project;
  path composition (the folder names, joins that refuse to truncate, resolve/relativize
  round trips, a path outside the root staying absolute, and a part's file name made from any name
  the user might give it), `ensure_tree` being idempotent, copying
  an asset in (a plain copy, a rename around a name clash, identical bytes reused, a file already
  inside, and a file beside the project staying outside it when the root and the source are both
  relative), the level index (members added/found/renamed, each member's object names and their spans
  surviving a re-save, a portal link validated without loading its target, removal compacting the
  name table), seasons (added, found, removed, the cycle never empty), catalogs interned by name and
  removing an entry remapping the resident level's cells, tile metadata, seasonal variants and WFC
  rule tiles, tilesets (added, found, removed with the level's references following, and refused
  once the project holds several levels),
  marker types (added, found, duplicates and empty names ignored, removed down to an empty list,
  and an index past the end ignored),
  rule sets (found, added, interned by name, a level resolving to the set it names and falling back
  when it names none or one that has gone, removal keeping at least one),
  a tile group renamed taking every scatter object naming it along (one naming the same group name
  in another tileset left alone, and a name the tileset has, an empty one and no such group refused
  with nothing moved),
  scatter profiles (added, found, duplicates and unnamed ones refused, a binary profile from 0.13
  reading with no height-level test, their objects spanning one
  packed table through adds and removes, a profile removed taking its objects and leaving the rest,
  spans that do not pack the table all dropped, and a profile's ground type following a catalog
  compaction), catalog removal retiring
  an entry rather than moving the ids after it (what the project holds and the open level's cells
  cleared, a sibling's left, interning the name again giving its id back without bringing it back),
  compaction planned once and applied to every level together,
  and the manifest (round trip carrying the marker types, the tilesets', rule sets' and scatter profiles' own files and
  a tileset's tile groups with them, the scatter profiles with their objects and criteria (the ground
  type by name, an object naming a tileset that has gone kept as written, and a profile using no
  optional test writing none), several rule sets
  each getting their own file and coming back in the order the manifest lists them, a part keeping
  the file it was given across a rename and a new one getting its own, saving elsewhere moving the
  project there, a named tileset file that has gone refusing the project, stable when written twice,
  missing level files flagged, create/open, named after its folder, which entries are retired, and
  every malformed shape refused).
- `//procgen`: heightmap shaping (a pyramid square and flat along every ring, round and diamond shapes, the flat top, steps quantized to exact heights with every ring used, one terraced and tiled needing no repair, all five blends, a region leaving the rest of the map alone, an oblong base, a mound half off the map staying half a mound; smoothing a spike and leaving flat ground untouched, the map edge kept, each pass reading what the last left, a wider radius reaching further, and a region written but its surroundings only read); scattered objects (whole groups placed and repeated for a seed, placements that never
  overlap and keep their spacing, the band / ground type / collision mask obeyed, a placement
  straddling two kinds of ground refused, every object held to one height level with none across a
  cliff and a level no cell is at placing nothing, weighted shares and a weight of zero, what is drawn spared,
  a region honoured, objects it cannot place skipped, and footprints placed clear of what is occupied and mixed with groups); masked fills (a height band, a ground type, the two together, the scatter being even
  and staying put under a different mask, scatter weights deciding the shares (a weight of zero,
  negative weights, all-zero and equal weights coming to the same thing), regions and clipping,
  sparing what is drawn, no tiles); height steps (every case of gft's table and that anything else
  is flat, a plateau's rim, inward corners, the map edge, terrains picked by level, a layer per level holding only its own
  ground and being cleared where that ground has gone, one terrain covering every level and several
  changing the art with height, a level with no terrain left undrawn and counted, a null layer
  skipped, collision staying one flat mask (set and cleared on either side of a cliff, and filled
  even with no tile layers at all)); terracing (by count and by rate, a flat map,
  a given range, clamping and the ceiling, and the skew -- equal bands unchanged, each band a
  fixed fraction of the last in either direction, and converging bands held at the ceiling); tidying (spurs and notches, the map edge kept, a lone
  high corner squared off rather than shaved, every pattern drawable afterwards across several
  seeds and band counts (`pinched` 0 among them), the repair being a fixed point, the terrain
  surviving it -- nine cells in ten unmoved, none by more than one level -- and the band between
  two terraces held open by widening the lower one (no cell ever lowered, the top of the hill
  intact, a ledge all round rather than a bump at one corner, nothing left for `pinched` to count,
  settled on a re-run, and the band left pinched with `terrace_ledge` off), a terrace stacked on a
  straight *edge* pulled back just as one on a corner is, so a sheer two-level face becomes two
  steps);
  noise determinism, parallel == serial heightmaps, seed images, erosion,
  rivers/lakes, breach tunnels, a river bed widening with the flow it carries and tapering over its
  banks (one cell at the threshold as before, the water and the semantics covering the same bed the
  carve does, the ramp between bed and dry ground, and the width cap),
  WFC with adjacency, layer constraints, kept tiles/regions, impossible
  constraints; terrain painting (a nine-slice from one painted cell, the border re-tiling as the
  shape grows, inner corners, no border, the map edge, middles scattering over an area and staying
  put when it is repainted, a terrain with no tiles); the WFC-scored
  fallback (edges around painted centers, a path drawn one cell at a time, stability once the rules
  hold, corner fills with `diagonals`, tiles the rules do not know, rules that cannot express the
  shape).
- `//audio`: a song saved and read back, by its ending and with every kind of element; a file that is none, or bigger
  than there is room for, refused; a MIDI file made into a song; undo steps, the oldest dropped when there is no more
  room, and "saved" following along through undoing; notes moved, stretched, put on the grid and picked in a box, none
  leaving the keyboard or the clip; a clip as long as its notes; a curve's points added, moved no further than those
  beside them, taken out and brought back by undoing, and refused when there is no more room; a wave to begin with that
  any parameter may have; a second shape of a curve, like the first until it is changed, for another signal, and left as
  the only one once the first is gone; elements laid out, renamed and told to be heard or not; a note tried out with all that the
  song does by itself left out, waves and curves included; a soundfont of plain tones
  listed, and cut down to some of its instruments, which sound as they did, or to what one note plays, from a file in
  less memory than its samples take, with cancelling it leaving no file and damaged ones refused; and the output: a song heard,
  changed and moved about in while it plays, going by what it is told of a game (told before or
  while it plays, kept when the song is changed, and nothing of it heard beside it), recordings of each format, a MIDI file, variants, and the whole of it with
  a thread of its own that takes the sound.
- `//dialogue`: every kind of step saved and read back, what the game's own fixtures have among it, and a full one in the
  memory it is said to take; steps, answers and facts taken out with what refers to them following; layout; undo steps; each
  thing that `check` reports; and files that make no sense, or have a key that is not known, refused.
- `//behavior`: every kind of step, condition and event saved and read back with all there is to each; the game's own archer
  written byte for byte as it was; order by place and by file; what may be under what, and how much of it; taking out and
  copying with what is under it; facts followed by name; layout, undo steps, `check`, and files that make no sense refused.
- `//render`: tile colors, compose with seasons and overlays, size refusal, mini-preview, PNG export,
  one layer exported as a pixel per cell, a retired catalog entry drawing as nothing, and what the weather
  starts with showing only where there is some.
- `//core:grid_blob_test`: a file put together by hand read as it is meant, and written again byte for byte, links
  included; grids longer than what is read at a time; all that can be wrong with a link or a file said; and only files
  that nothing in the folder names being removed.
- `//core:process_test`: both streams and the exit code captured, arguments never parsed by a shell,
  extra environment replacing the inherited entry, stdin empty so nothing waits on it, output past
  the limit dropped and reported, a missing program and a too-small arena both a `Status`, and a
  cancel ending the program and the child it started.
- `//vcs:git_test`: porcelain-v2 status (branch, upstream, ahead/behind, modified, renamed with a
  space in the path, conflicted and untracked entries, paths taken relative to the project's place
  in the repository, a new repository, a detached head, the change cap), log records (a separator in
  the subject), remotes by their fetch URL, a full destination a `Status`, options refused from user
  text; and against the installed git (skipped without one): a folder in no repository, a commit
  from a project inside a larger repository leaving the code outside it uncommitted and still
  staged, `artifacts/` left out, a push setting an upstream and then following it to a bare remote,
  and a restore refused over uncommitted work, then putting the files back as a change to commit
  with the history untouched.
- `//editor:jobs_test` (atlas loading: a large atlas with small worker arenas; too little job or asset
  memory reported per atlas; a level saved and loaded through `JobMemory` whose layers exceed a
  worker's scratch; a rescan reading every member with only one resident and reporting one it cannot
  read; a compaction rewriting every member but the open one, in project scope, with the entries
  still in place), `//editor:undo_test`, `//editor:style_test` (style profile round trip, partial and bad files).
- `//editor:up_down_test` (tag `display`): `lvl --smoke` drives a scripted session through the UI code
  paths: the start-up prompt coming up with nothing named and going away once a level is made, demo
  level, generators (incl. water-shedding leaving river beds more than one cell across, WFC with
  corner rules, the adjacency rules window and the neighbor
  editor), undo/redo, save/load
  in both formats, all exports, a style profile save/load, deletes, a batch tile edit (which also marks the tiles drawn beneath the objects), adjacency rules and
  batch constraints from a palette selection, the file dialog, reopening the newest recent level, a
  multi-tile paint stamp, the palette overlays drawn over a tile that has a semantic type, a material
  and collision and over one that has none of them, a tile group made out of the palette selection, chosen, stamped holes and
  all, filed under a folder (still found by name, its segments split, and the list ordered for the
  tree), the Shift+G New group prompt drawn and cancelled without adding one, and the group deleted
  (which stops the stamping), a scatter profile naming that group placing it over
  the map (every placement whole, none written over another, the profile marking the project
  modified, the object's hover preview drawing at the group's shape, and the profile then held to
  one terrace of the levels cut earlier writing nothing off it), exported and read back into the project that already held it by name (replacing it
  rather than duplicating it, selecting it, and leaving a second profile alone) and then removed with
  its objects, the semantic layer refreshed from two tile layers (the
  topmost winning, dropping it re-reading the one below, and the unmatched cells kept and then
  cleared), collision refreshed from the tiles in both modes (the
  additive pass keeping a cell blocked by hand and the replacing one clearing it), a thirteen-tile
  terrain taken from one palette selection and painted (the
  auto-tiling tab), a whole rectangle with the inner corners left of the nine-slice, lined up with
  its bottom and facing in, read as the tab's toggles say, a masked fill (scattered over a height band, stable when re-run, weighted shares and a
  weight of zero, and with the scatter off), a step block read in each arrangement the Height steps toggles offer, through the lookup the tab uses, a heightmap terraced, tidied and its steps drawn onto a layer per level (the
  layers added by the cut itself, each holding its own ground and nothing below it, every cell's tile the one its level's shape calls for, nothing left that the tiles cannot express, no terrace left
  drawn hard against the one above it, the blocked cells the ones at the foot of
  a step, and redrawing changing nothing, then a square painted a level higher by hand through
  the Rect tool's own commit getting a layer and its steps once done, left stale with "Redraw
  the tiles too" off, and its cliffs cleared again once erased), saving making the open level a member of its project and
  a portal resolving against it (its own portals from the live registry, a level no member is named
  after and a portal a member does not have both reported), deleting a catalog entry retiring it and
  the project then saying it has something to compact, the panel's own compaction dropping exactly
  the entries retired for it,
  a project written to disk (its tree made and its manifest written, the open level saved into
  `levels/` becoming its first member and its file carrying none of the shared sections, a second
  member from a save under another name, a portal into that sibling resolving from the index alone,
  switching to it without replacing the project or decoding the atlases again but still throwing
  the overlay textures away, the compaction job
  rewriting the other member, a rescan leaving every member with a size, Ctrl+S writing the manifest
  and the level, the manifest recording a member as soon as the level is saved into the tree rather
  than only at a later Ctrl+S, "Save and switch" saving and then actually switching, and the whole
  project read back with both levels, its tilesets and itself in the recent list); "pick similar" over two tiles of a gradient atlas (a tight tolerance keeping the flood inside the
tile it was seeded in, a loose one carrying it across the tile edge, every pixel it marks really
being of the colour clicked -- which is what a mis-mapped mask byte would fail -- right-clicking
taking it all back, and matching everywhere taking at least as much as the flood);
the ground parts drawn coloured and then hidden for a frame each;
a layer made from the ground parts of a layer holding one split tile and one whole one (below its
source, selected, and holding exactly the split tile's ground), and none made where nothing is split;
the split tool run over two palette tiles with only one of them painted (the atlas and the
tileset both growing, the painted tile pointing at a newly appended ground tile and the unpainted
one at nothing, the atlas reloading without error, the tileset naming the split image beside the
original, and the opaque pixels of the two halves adding up to what the tile had -- so the split
moves pixels rather than copying or dropping them);
a layer written to the project's artifacts folder as a PNG; an atlas chosen from
  outside the project asking first, with the plan naming where it would land, and once copied in
  being stored relative to the root and asking nothing; saving a level and exporting a tileset each
  offering the project folder that kind of file belongs in; a member level opened by its own file
  keeping the project it belongs to open, with its tilesets, its catalogs, its level index and its
  decoded atlases; a tileset exported outside the tree and imported back, whose stored atlas path
  names nothing under this root, offering to copy the image it found beside the file and storing it
  relative to the root;
  the Layers panel's heightmap tools over the selected height layer (a stepped pyramid stamped over
  the whole map and undone, one confined to the select tool's region, a spike smoothed out, and a
  pass over flat ground reporting nothing moved);
  a cycle cut onto a tileset and a rate put on a tile layer (the cycle wrapping on its own
  length, a tile with no cycle unmoved, View > Animate drawing a frame with them running, and the
  cycle taken into the selection and re-cut from it giving the same cycle back, a later
  frame finding the cycle it belongs to where the key alone finds nothing, and a frame moved,
  repeated and removed within the cycle);
  a tile taken from the map into the palette (becoming the paint stamp and clearing the selection
  and the chosen group, which are the other answers to what a stamp writes);
  a marker's type recorded in the project's list when the level is saved (marking the project
  modified, not recorded twice on a re-save, and removing it from the list leaving the marker
  carrying it);
  a region made over the whole map with two ambient tracks, one of them for every season (checking
  that it is not what a click in the middle of the map selects while `pick_region` does find it),
  then deleted through the panel's own confirmed `PendingDelete`, which takes its tracks with it and
  drops the selection;
  a sprite sheet cut over the demo atlas (a grid of four frames plus a single one coming to
  five, the grid's frames stepping across the atlas, the sequence found across the project, and the
  atlas really decoding through the editor's own arena, `project::resolve` and texture upload), an
  object animation set whose Move row is filled from one naming stem (two of the eight directions
  bound and the six naming nothing left alone, a binding naming nothing kept, and an action lvl does
  not know bound and reported as unknown), the project written to disk with each in its own folder
  and the sheet read back over itself rather than beside it with its layout and collision box
  intact, and then a sequence deleted through the panel's own confirmed `PendingDelete`, leaving the
  binding naming it dangling rather than dropped;
  a weather effect over the sprite sheet's own sequence and a pattern of two tiers (added heaviest
  first and coming back sorted by level, packing the project's tier table, nothing falling below the
  lightest threshold and the heaviest reached being what draws) given to a region drawn for it (whose
  name resolves to that pattern, with one season following a second pattern of its own that beats it
  for that season alone and naming that season twice leaving one row), the effect tiled over the
  viewport for a frame as a field and then again as a single band (a tiled axis starting off the
  canvas and covering it, a band anchored inside it rather than one tile off it, where it drew
  nothing), and the manifest
  then written and read back carrying all of it;
  a sequence renamed through the prompt its row's Rename... opens (the prompt really on screen with
  the sequence's name to edit, then findable under the new name alone, every binding and weather
  effect playing it following, a binding naming the deleted sequence left alone, the project marked
  modified, a name another sequence has refused, and the prompt putting itself away) and the
  project then written, with the sheet's and the animation set's files both carrying the new name
  and the sheet's no longer the old;
  the unsaved-changes prompt (cancelled), a dragged layer row landing on the row under the mouse and
  the drop moving it there and keeping it selected, and a row picked up with no button held put
  back rather than dropped, and the topmost tile layer at a cell following a tile copied up onto
  the highest tile layer and looking through it once it is hidden, centering the view on a marker
  putting it in the middle of the canvas, the Region tool making a region covering a rectangle
  dragged either way round and then redrawing that region rather than making another, and the
  object properties window drawn and titled for the region it is showing, that window and the
  Weather window each drawn under a save job (the state in which a window that ends itself twice
  aborts); the Layers panel's info pop-up drawn by the panel itself once opened under the id
  its button opens it with, and nothing open before it; the UI layout (closing a window marking
  it changed, the file written to the user's config with ImGui's docking and windows and which of
  them are open, that section read back as loading reads it, and View > Reset layout re-docking
  the Log window and putting the default windows back);
  File > New with the project open (the
  suggested name no member's, unsaved changes raising the prompt before anything is replaced, and
  the new level then a member written into `levels/` in project scope, listed by the manifest on
  disk beside the tilesets, with the project's tilesets and decoded atlases kept); version control
  through the window's own commands (skipped, and saying so, without git or inside someone's
  checkout): the project folder made a repository with `artifacts/` left out, every file committed,
  a bare repository beside it added as the remote and pushed to with an upstream set, a level save
  showing that file and only it as changed and committed, the first version restored -- the project
  reopened on the level that was open, holding what that version held, the history untouched and
  the restore a change to commit -- then committed and pushed; tile groups filed in nested folders
  (every folder, the ones holding only folders included, offered by the Move to menu and the top
  level not), the Tile groups window drawing the tree, the rename prompt a row's Rename... opens
  really on screen with the group's name to edit, the rename finding the group under its new name
  alone, marking the project modified and taking the scatter object naming it along, a group moved
  to an untidily typed new folder landing in it tidied, a folder moved into another with its
  subfolder, a group brought back to the top level, and re-filing the chosen group keeping it chosen
  (steps 108-110; the drags themselves are not scripted, since the GLFW backend feeds the real
  cursor position every frame); the Object tool put down by Escape and by a right click on the map, each a
  real input event; game objects placed with the Object tool's own command, drawn from
  the first frame of their sprite, selected, dragged, handed to one another and put down, deleted
  leaving what they carried, their windows drawn under a job, a light that flickers steady until the view
  is animated, and all of it read back from the project's file (steps 114-119); a static made from the window, given an
  animation set and one sequence for every state, cloned and the clone given a set of its own, text left
  half typed kept, a folder of them renamed, the listing opening onto the selected one, the map's menu
  staying open, floating text given to one shown as it is typed, noticed where the game could not draw it and read
  back as written, the static scattered (every copy filed and in the open level, a second run putting the same
  copies in the place of the first, all of them read back from the file as written) and their folder
  deleted without touching the rest, and a static given something else to play in one season, seen on the map in that
  season alone and standing on the same ground, with both windows drawn for that season and it read back from the
  set's file (steps 120-125);
  three like animations of different lengths, cut differently and on two sheets,
  ticked by their name, given one box and one baseline by the window's own drags, the last frame of
  each edited alone, frames picked by number, all of it read back from the sheet's file, and the grid
  whole again once its frames agree, the window drawn throughout and under a job (steps 125-127);
  a grid made a repeat of its first frame by the window's own controls, its offsets edited one by one down
  to the last, a static playing it picked on the map where its frame is drawn and not where it stands, its ground
  unmoved, and the offsets read back from the sheet's file (steps 128-130);
  tile layers squashed through the dialog's own command (the dialog up with the visible, unlocked layers
  ticked and its count made, a blank tile of the atlas looked through, the result selected in the lowest
  one's place, the Generate panel's layers following, then the lowest tile taken with the originals kept
  and hidden; steps 131-134);
  the same with the look preserved, twice (off until asked for, the new tiles counted by the dialog, drawn
  into a new row of an atlas beside the old one that loads, pixel for pixel what the stacks were, the second
  time using those of the first, and the project written; steps 135-139);
  the three layers of what the weather starts with painted over a rectangle, erased and undone, and the
  Layers panel and the map drawn with each selected (steps 140-143);
  snow masks painted for two tiles in the Split ground window and written, only the one that had some taken away
  getting one, in a new row; painted on and written over it, the map drawn under full snow, the project written,
  the mask coming back when the tile is taken again, and gone once the paint is (steps 144-148), and nothing
  tinted in the window where all of the snow stays;
  a mask for the snow on a static's sprite painted in the Sprite snow masks window (a sheet with none taken as one
  that keeps it off, an animation given it on its frames alone, the brush and picking by colour keeping to them),
  written into the project, shown on the static under full snow, one of another size noticed, read back as painted,
  written over with the window drawn under the job, and gone from the sheet once there is no snow left in it (steps
  149-152);
  a sound for walking over a material chosen from outside the project, copied in, looping, drawn under the material
  in the catalogs panel and in the manifest, and one for a weather effect chosen the same way (steps 153-159);
  a material added by the catalogs panel's own button, and one deleted, each a change to the project and not only to
  the level, and to the level alone where there is no project folder (steps 160-163);
  a sequence cut by dragging over the atlas in the Sprite sheets window and typing its name, its frame group then
  drawn somewhere else, and a click taking a drawn rectangle away, all of it by real mouse and key events (steps
  164-178; `smoke_drag_on_atlas` has the whole drag in ImGui's queue at once, ahead of the real cursor);
  the point a portal is come out of at put in front of it and dragged on the map by real mouse events, let go of with
  the mouse outside the window, leaving the portal as it was, and its door told from one that is not there, renamed with the portal following, and deleted
  (steps 179-184);
  the atlas scrolled across to a selected frame that was out of view and left alone once scrolled away from, and the
  palette scrolled to a tile taken from the map (steps 185-202);
  a right click on the map going back to Select from Paint, deleting a path node and keeping the Node tool where it is
  on one, and changing nothing in the middle of a drag, all by real mouse events (steps 203-212);
  a song written by real mouse and key events (a note drawn, heard, moved, shortened and repeated, undone without the
  level's undo, played, changed while it plays, its clip fitted to its note, and saved into the project), an effect wired in on the canvas, the
  unsaved-song prompt answered with Enter and going on to the new sound, that sound given to a material and played from
  there, a song made of a MIDI file, a soundfont that is not there reported, the window drawn under a job, steps of the
  drums dragged over, and a soundfont copied into the project, played, and made smaller through the Soundfonts window's job with just what the project plays, which it then plays with (steps
  213-276; `up_down_test.sh` makes the soundfont with `//audio:make_font`, and without it that part is skipped);
  a scene added by its button, a rule by its own that has it play while there is danger, and a speaker that fades out
  with it, both heard as the danger is turned up and the scene going back once the rules are not gone by, the elements
  that write notes of their own drawn with their fields, all of it heard through a vibrato and a pitch modulation, and in the song's file (steps 277-296);
  the tools that suit each layer, locked or not, and none selected, and the menu a right click with Select opens at the
  cursor, from which Paint is chosen with the keyboard (steps 297-306);
  soundfonts removed with the Project panel's own buttons, each asked about first: one that is not in use without
  touching the one that is, then that one, while one linked from outside the project keeps its file (steps 307-317);
  the ground cut out of a sprite sheet whose atlas the tiles draw from too (painted in one animation, a still cut
  from the same pixels getting it as well, the window saying what it will come to and drawn under the job, the atlas
  written beside the one there was with a snow mask as big, a static drawn with its ground in its own flip, the links
  read back from the sheet's file, and more of it put in the same place without the atlas growing; steps 318-323);
  a wave and a curve for the speaker's level while that goes by the danger there is, both from the "~" before it, whose
  pop-up stays on the screen as it grows: the curve drawn in its lane by real mouse events (a point on the grid, in a
  curve made long enough for it, that takes all of the sound away; undone, which brings it back; one put there and
  dragged on; one taken out with the right button), under a piano roll and under drums, and both in the song's file
  (steps 324-356);
  a dialogue made for a character, drawn by real mouse and key events (a wire let go of over nothing and the step chosen
  from the menu that opens, a wire taken away with the right button, which Ctrl+Z brings back, a step dragged), and one
  with every kind of step saved and read back (steps 357-388);
  a behavior for that character, drawn in the same way (a wire, its step, Ctrl+Z, a step dragged to the left of another with
  what is under it, which has it come first), with what their dialogue knows offered, names of nothing told from others, and
  one with nearly every kind of step saved and read back (steps 389-422);
  a soundfont from outside the project picked from by the Soundfonts window's own controls (all ticked, one unticked, one
  heard when its name is clicked), and the file exported, with the window drawn under the job, being as big as was said and
  having just those, without becoming the project's (steps 423-432);
  a curve for the speaker's level that is reshaped by the daylight, its shape by day drawn by a real mouse drag without
  the one by night changing, heard by day and silent by night, and both in the song's file (steps 433-440);
  then "Save and quit"
  ends the session, writing an edit that only the project held, one that only the song did, one that only the dialogue
  did and one that only the behavior did. It requires no
  errors logged; the final frame and exports are kept as test outputs. The script gives the
  session a config folder of its own (`XDG_CONFIG_HOME`), checks the layout was written there and
  not as `./imgui.ini`, then **starts the editor a second time**, which has to read it back: the
  session leaves the mini-preview closed and the Weather window open, and the second launch must
  write them the same way on its way out, which defaults it built itself would not.
- `//tools:convert_test`: levels and a whole project, with its sectors, to binary and back, and to linked cells and
  back, each the same byte for byte with nothing left over.

## Style

`.clang-format` (2-space indent, 120 columns, braces on their own line for functions, classes and
namespaces) is enforced by pre-commit and CI. Types are `PascalCase`, constants and enum values
`kPascalCase`, fields `snake_case`, macros `LVL_SCREAMING_SNAKE_CASE`. Namespaces mirror directories
(`lvl::core`, `lvl::level`, `lvl::procgen`, `lvl::render`, `lvl::editor`). Every source file starts
with the `@copyright`/`@file` header, and includes are grouped as `// C++ Standard Library`, then
third-party, then `// LVL`. Enums that are (de)serialized specialize `lvl::EnumNames<E>`.

## Gotchas

- `memory::Arena` capacities multiply out of 32 bits on wasm32: divide before multiplying when
  splitting sizes (`total / 100 * 18`).
- Never keep a `lvl::Json` past its `json::Scope`; deallocation asserts that a scope is open.
- `binary::read_file`'s scratch arena is rewound on return, so values must not allocate from it.
- `image::load`/`decode`/`resize` need distinct destination and scratch arenas.
- Mutating the document from a job is not allowed: copy inputs into the job's arena, and apply
  results in `finish_job()`.
- `lvl::format` gives a `const char*` to a buffer that the next call of the same shape writes over. Keep it in a
  `FixedString`.
- `IsMouseDragging` is already false in the frame that the button is let go in, so a drag that goes by it misses where
  a quick one ended.
- ImGuiFileDialog uses `try`/`catch`. Natively, third-party code keeps the toolchain's exceptions. On
  Emscripten (whose toolchain disables exceptions), that library and `//editor:lvl` request the emsdk
  toolchain's `wasm_exceptions` feature; native toolchains ignore it.
- `docs/editor.png` (README) is `lvl --demo --frames=40 --screenshot=docs/editor.png` under
  `xvfb-run -s "-screen 0 1600x900x24"`, with `HOME` pointed at an empty directory (so no personal
  style profile or UI layout applies). Regenerate it when the UI
  changes noticeably.
- The icon is drawn in `editor/src/icon.hpp`, a character per pixel. `docs/icon.png` (README, 256x256) and the
  favicon inlined in `platform/web/shell.html` (32x32) are copies of `kLarge`, to be made again when it changes.
