/**
 * @copyright 2026-present Brian Cairl
 *
 * @file squash.cpp
 *
 * Edit > Squash tile layers: several tile layers made into one (see <code>level::squash_layers</code>).
 *
 * A dialog because there are two things to choose, the layers and which tile a cell keeps, and because
 * what it does is not undoable: so it counts what would be lost before the button is pressed.
 *
 * "Preserve the look" draws new tiles for the cells no one tile will do for (see <code>level/merge.hpp</code>).
 * That writes an atlas, so it is a job, and the layers are squashed once it is done.
 */

// C++ Standard Library
#include <algorithm>
#include <array>

// ImGui
#include <imgui.h>

// LVL
#include "internal.hpp"
#include "lvl/core/file.hpp"
#include "lvl/core/logging.hpp"
#include "lvl/project/paths.hpp"

namespace lvl::editor
{
namespace
{

using namespace level;

constexpr ImVec4 kAmber = {1.0F, 0.6F, 0.3F, 1.0F};

/// The ticked layers, in <code>arena</code>
memory::Vector<std::size_t> ticked_layers(const App& app, memory::Arena& arena)
{
  auto out = memory::make_vector<std::size_t>(arena);
  out.reserve(kMaxLayers);
  for (std::size_t i = 0; i < app.level->layers.size() and i < kMaxLayers; ++i)
  {
    if (app.squash.layers.test(i))
    {
      out.push_back(i);
    }
  }
  return out;
}

/// Every tile's coverage as it is drawn this season, split-out ground included, in <code>arena</code>
TileCoverage coverage_table(const App& app, memory::Arena& arena)
{
  const auto& tilesets = app.project->tilesets;
  auto out = memory::make_vector<memory::Vector<std::uint8_t>>(arena);
  out.reserve(tilesets.size());
  for (std::size_t s = 0; s < tilesets.size(); ++s)
  {
    out.push_back(memory::make_vector<std::uint8_t>(arena, tilesets[s].tiles.size()));
    for (std::size_t t = 0; t < tilesets[s].tiles.size(); ++t)
    {
      const TileRef ref{static_cast<TileSetId>(s), static_cast<TileIndex>(t)};
      out.back()[t] = static_cast<std::uint8_t>(tile_coverage(app, ref, true));
    }
  }
  return out;
}

const char* pick_help(SquashPick pick)
{
  switch (pick)
  {
  case SquashPick::kTopVisible:
    return "The tile on top of those that show something, looking through hidden layers and tiles that are all "
           "but transparent. The closest to what the map looks like.";
  case SquashPick::kTop:
    return "The tile on the highest layer that has one, on a hidden layer or not and however little of it shows.";
  case SquashPick::kMostOpaque:
    return "The tile that covers the most of its cell, and the topmost of equals: the ground rather than the "
           "flower on it. Hidden layers are left alone.";
  case SquashPick::kBottomVisible:
    return "The lowest tile that shows something: what everything else was drawn over. Hidden layers are left alone.";
  }
  return "";
}

/// What a merge does to the project, and where it falls short
void merge_warnings(const MergeSummary& m)
{
  if (m.unmerged > 0)
  {
    ImGui::TextColored(kAmber, "%zu cell(s) may not come out the same.", m.unmerged);
    ImGui::SetItemTooltip("No tile can be drawn for them: the tiles stacked there are not all\n"
                          "of one size, an atlas is not loaded, or the tileset's slicing fixes\n"
                          "its row count. They keep the topmost tile that shows.");
  }
  if (m.rates_differ)
  {
    ImGui::TextColored(kAmber, "Everything that animates will do so at %.2f frames a second.", m.animation_fps);
    ImGui::SetItemTooltip("The layers animate at different rates, and the result has one:\n"
                          "the lowest animated layer's.");
  }
  if (m.uneven > 0)
  {
    ImGui::TextColored(kAmber, "%zu cell(s) will animate unevenly.", m.uneven);
    ImGui::SetItemTooltip(
      "The cycles stacked there only meet again after more frames than\n"
      "a cycle can have (%zu).",
      kMaxAnimationFrames);
  }
}

/// What the choice would do to the map that is easy to miss, each only when it is so
void squash_warnings(const App& app)
{
  const Level& lv = *app.level;
  const LayerSquash& q = app.squash;
  std::size_t lowest = lv.layers.size();
  std::size_t highest = 0;
  bool differ = false;
  bool sorting_differs = false;
  for (std::size_t i = 0; i < lv.layers.size() and i < kMaxLayers; ++i)
  {
    if (!q.layers.test(i) or !squash_reads(lv.layers[i], q.reading()))
    {
      continue;
    }
    if (lowest == lv.layers.size())
    {
      lowest = i;
    }
    highest = i;
    const Layer& a = lv.layers[lowest];
    const Layer& b = lv.layers[i];
    sorting_differs = sorting_differs or a.z_sorted != b.z_sorted;
    differ = differ or a.z_sorted != b.z_sorted or a.animation_fps != b.animation_fps or a.opacity != b.opacity;
  }
  if (q.preserve)
  {
    merge_warnings(q.merge);
    if (sorting_differs)
    {
      ImGui::TextColored(kAmber, "Z-sorting will be that of '%s'.", lv.layers[lowest].name.c_str());
      ImGui::SetItemTooltip("Only some of the layers are z-sorted. A merged tile is at one depth in\n"
                            "the game, so a canopy squashed with the ground under it can no\n"
                            "longer be walked behind. Leave the z-sorted ones out to keep that.");
    }
  }
  else if (q.plan.see_through > 0)
  {
    ImGui::TextColored(kAmber, "%zu cell(s) may look different.", q.plan.see_through);
    ImGui::SetItemTooltip("The tile kept there is part-transparent, and the others that\n"
                          "were drawn with it are not kept.");
  }
  if (differ and !q.preserve)
  {
    ImGui::TextColored(
      kAmber, "Opacity, z-sorting and animation will be those of '%s'.", lv.layers[lowest].name.c_str());
    ImGui::SetItemTooltip("The layers differ in at least one of them, and the result\ntakes the lowest layer's.");
  }
  for (std::size_t i = lowest + 1; i < highest; ++i)
  {
    const Layer& layer = lv.layers[i];
    if (layer.visible and layer.kind == LayerKind::kTiles and !q.layers.test(i))
    {
      ImGui::TextColored(kAmber, "'%s' lies between them and will be drawn over the result.", layer.name.c_str());
    }
  }
}

/**
 * @brief Where a tileset's atlas goes once merged tiles are added to it
 *
 * Beside the one it has, which is kept: "forest.png" gives "forest-merged.png", or "forest-merged-2.png" if
 * something is there already, since that may be another tileset's. An atlas an earlier squash wrote is
 * written over, as every tile in it is in the new one too, at the same index.
 */
Path merged_atlas_path(std::string_view image)
{
  const std::size_t slash = image.find_last_of("/\\");
  const std::size_t dot = image.rfind('.');
  const bool has_extension = dot != std::string_view::npos and (slash == std::string_view::npos or dot > slash);
  const std::string_view stem = has_extension ? image.substr(0, dot) : image;
  constexpr std::string_view kSuffix = "-merged";
  std::string_view base = stem;
  if (const std::size_t end = stem.find_last_not_of("0123456789");
      end != std::string_view::npos and end + 1 < stem.size() and stem[end] == '-')
  {
    base = stem.substr(0, end);
  }
  Path out;
  if (image.ends_with(".png") and (stem.ends_with(kSuffix) or base.ends_with(kSuffix)))
  {
    out.assign(image);
    return out;
  }
  for (int n = 1; n < 1000; ++n)
  {
    out.assign(
      (n == 1) ? format<512>("%.*s-merged.png", static_cast<int>(stem.size()), stem.data())
               : format<512>("%.*s-merged-%d.png", static_cast<int>(stem.size()), stem.data(), n));
    if (!file::exists(out.c_str()))
    {
      break;
    }
  }
  return out;
}

/// Counts what the choice in the dialog would do
void count_squash(App& app)
{
  const Level& lv = *app.level;
  LayerSquash& q = app.squash;
  if (q.preserve)
  {
    // The job arena, which nothing uses while no job runs: the plan is as big as the level
    memory::Scope scope{app.memory.jobs};
    const auto layers = ticked_layers(app, app.memory.jobs);
    MergePlan plan{app.memory.jobs};
    q.merge_status = plan_merge(
      app.project->tilesets,
      app.assets.images.data(),
      std::min(app.project->tilesets.size(), app.assets.images.size()),
      lv,
      layers.data(),
      layers.size(),
      app.memory.jobs,
      plan);
    q.merge = plan.summary;
  }
  else
  {
    memory::Scope scope{app.memory.frame};
    const auto layers = ticked_layers(app, app.memory.frame);
    q.plan =
      plan_squash(lv, layers.data(), layers.size(), q.pick, coverage_table(app, app.memory.frame), app.memory.frame);
  }
  q.stale = false;
}

/// Starts drawing the merged tiles; <code>apply_merge</code> finishes the squash
void start_merge(App& app)
{
  const project::Project& pr = *app.project;
  auto* job = prepare_job<MergeTilesJob>(app);
  if (job == nullptr)
  {
    return;
  }
  memory::Arena& arena = job->memory->general;
  Path* paths = memory::allocate<Path>(arena, pr.tilesets.size(), Path{});
  for (std::size_t i = 0; i < pr.tilesets.size(); ++i)
  {
    Path image;
    if (const Status s = project::resolve(pr.root.view(), pr.tilesets[i].image.view(), image); !s.ok)
    {
      app.job.emplace<std::monostate>();
      report(app, s);
      return;
    }
    paths[i] = merged_atlas_path(image.view());
  }
  {
    // Gone before the job starts, since from then on the arena is the job's
    const auto layers = ticked_layers(app, arena);
    job->layers = memory::duplicate(arena, layers.data(), layers.size());
    job->layer_count = layers.size();
  }
  job->project = app.project;
  job->level = app.level;
  job->atlases = app.assets.images.data();
  job->atlas_count = std::min(pr.tilesets.size(), app.assets.images.size());
  job->keep = app.squash.keep;
  job->paths = paths;
  app.squash.open = false;
  start_job(app);
}

/// Which layers a squash will read, noted before it hides or removes them
std::array<bool, kMaxLayers>
note_read(const Level& level, const std::size_t* layers, std::size_t count, SquashPick pick)
{
  std::array<bool, kMaxLayers> read = {};
  for (std::size_t n = 0; n < count; ++n)
  {
    read[layers[n]] = squash_reads(level.layers[layers[n]], pick);
  }
  return read;
}

/// Brings the editor along after <code>result</code>'s layers were squashed: what is selected, and every layer index
void squashed(App& app, const std::array<bool, kMaxLayers>& read, const SquashResult& result, bool keep)
{
  // The Generate panel's layers are indices, which have moved; one squashed away is the result now
  const auto follow = [&](std::size_t& index) {
    if (index >= kMaxLayers)
    {
      return;
    }
    if (keep)
    {
      index += (index >= result.layer) ? 1 : 0;
      return;
    }
    index = read[index] ? result.layer
                        : index -
        static_cast<std::size_t>(std::count(
          read.begin() + static_cast<std::ptrdiff_t>(result.layer) + 1,
          read.begin() + static_cast<std::ptrdiff_t>(std::max(index, result.layer + 1)),
          true));
  };
  Generators& g = app.generators;
  for (std::size_t* index :
       {&g.height_layer,
        &g.fill_layer,
        &g.fill_band_layer,
        &g.fill_id_layer,
        &g.scatter_layer,
        &g.scatter_band_layer,
        &g.scatter_id_layer,
        &g.scatter_level_layer,
        &g.scatter_collision_layer,
        &g.step_height_layer,
        &g.step_level_layer,
        &g.step_tile_layer,
        &g.step_collision_layer})
  {
    follow(*index);
  }
  app.layer = result.layer;
  app.undo.clear();
  invalidate_view(app);
  app.modified = true;
  app.squash.open = false;
}

}  // namespace

void open_squash(App& app)
{
  const Level& lv = *app.level;
  LayerSquash& q = app.squash;
  q.layers.reset();
  for (std::size_t i = 0; i < lv.layers.size() and i < kMaxLayers; ++i)
  {
    // A locked layer is protected from editing, so taking it in has to be asked for
    q.layers.set(i, squash_reads(lv.layers[i], SquashPick::kTopVisible) and !lv.layers[i].locked);
  }
  q.pick = SquashPick::kTopVisible;
  q.preserve = false;
  q.keep = false;
  q.stale = true;
  q.open = true;
}

void squash_tile_layers(App& app)
{
  Level& lv = *app.level;
  LayerSquash& q = app.squash;
  if (q.keep and lv.layers.size() >= kMaxLayers)
  {
    report(app, Status::error(format<96>("a level holds at most %zu layers", kMaxLayers)));
    return;
  }
  if (q.preserve)
  {
    start_merge(app);
    return;
  }
  memory::Scope scope{app.memory.frame};
  const auto layers = ticked_layers(app, app.memory.frame);
  const auto read = note_read(lv, layers.data(), layers.size(), q.pick);
  const TileCoverage coverage = coverage_table(app, app.memory.frame);
  const SquashResult result =
    squash_layers(lv, layers.data(), layers.size(), q.pick, coverage, q.keep, app.memory.frame);
  if (result.layers < 2)
  {
    report(app, Status::error("squashing needs at least two tile layers to read"));
    return;
  }

  squashed(app, read, result, q.keep);
  LVL_LOG_INFO() << "Squashed " << result.layers << " tile layers into '" << lv.layers[result.layer].name << "' ("
                 << enum_name(q.pick) << "): " << result.cells << " cell(s), " << result.dropped << " tile(s) not kept";
}

void apply_merge(App& app, MergeTilesJob& job)
{
  if (!job.result.ok)
  {
    report(app, job.result);
    return;
  }
  Level& lv = *app.level;
  project::Project& pr = *app.project;
  const MergeSummary& sum = job.plan->summary;
  if (!job.tiles->added.empty())
  {
    add_merged(pr.tilesets, sum.target, *job.tiles);
    const Path& path = job.paths[sum.target];
    TileSet& ts = pr.tilesets[sum.target];
    if (!project::relativize(pr.root.view(), path.view(), ts.image).ok)
    {
      ts.image.assign(path.view());
    }
    app.project_modified = true;
    // Starting that job needs the slot this one still holds
    app.reload_atlases_after_job = true;
    LVL_LOG_INFO() << "Added " << job.tiles->added.size() << " merged tile(s) to '" << ts.name << "', in " << path;
  }
  const auto read = note_read(lv, job.layers, job.layer_count, SquashPick::kTopVisible);
  const SquashResult result =
    squash_merged(lv, job.layers, job.layer_count, *job.plan, job.tiles->created, job.keep, app.memory.frame);
  squashed(app, read, result, job.keep);
  LVL_LOG_INFO() << "Squashed " << result.layers << " tile layers into '" << lv.layers[result.layer].name
                 << "', keeping how they look: " << result.cells << " cell(s), " << sum.merged << " of them merged";
}

void squash_popup(App& app)
{
  Level& lv = *app.level;
  LayerSquash& q = app.squash;
  constexpr const char* kTitle = "Squash tile layers";
  if (q.open and !ImGui::IsPopupOpen(kTitle))
  {
    ImGui::OpenPopup(kTitle);
  }
  if (!ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize))
  {
    return;
  }

  // Listed top first, as the viewport stacks them
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted("Layers to squash");
  ImGui::SameLine();
  info_button(
    "squash",
    "Makes one layer of the ticked ones. A cell holds one tile, so where several are stacked one is kept and the "
    "others are lost, unless \"Preserve the look\" is on.\n\nThe result goes where the lowest of them is and takes its "
    "opacity, z-sorting and "
    "animation rate. It is named after it, with \"squashed\" added.\n\nThis cannot be undone. \"Keep the originals, "
    "hidden\" leaves a way back.");
  if (ImGui::BeginChild(
        "##layers",
        ImVec2{460.0F, ImGui::GetFrameHeightWithSpacing() * 8.0F},
        ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeY))
  {
    bool any = false;
    for (std::size_t i = std::min(lv.layers.size(), kMaxLayers); i-- > 0;)
    {
      const Layer& layer = lv.layers[i];
      if (layer.kind != LayerKind::kTiles)
      {
        continue;
      }
      any = true;
      ImGui::PushID(static_cast<int>(i));
      const bool reads = squash_reads(layer, q.reading());
      bool on = reads and q.layers.test(i);
      ImGui::BeginDisabled(!reads);
      if (ImGui::Checkbox(layer.name.empty() ? "(unnamed)" : layer.name.c_str(), &on))
      {
        q.layers.set(i, on);
        q.stale = true;
      }
      ImGui::EndDisabled();
      if (!reads or !layer.visible or layer.locked)
      {
        ImGui::SameLine();
        ImGui::TextDisabled("(%s)", !reads ? "not shown; left alone" : layer.locked ? "locked" : "hidden");
      }
      ImGui::PopID();
    }
    if (!any)
    {
      ImGui::TextDisabled("The level has no tile layers.");
    }
  }
  ImGui::EndChild();

  if (ImGui::Checkbox("Preserve the look", &q.preserve))
  {
    q.stale = true;
  }
  if (ImGui::BeginItemTooltip())
  {
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0F);
    ImGui::TextUnformatted(
      "Where tiles show through one another, draws a new tile of them together and adds it to the tileset, so the "
      "map looks as it did. Cells stacked alike share one, and squashing again uses those already there.\n\n"
      "A merged tile blocks what any of them blocked, and has the semantic type and material of the topmost that "
      "has one.\n\n"
      "The atlas is written to a new file beside the one the tileset has. No tile moves in it, so other levels are "
      "not affected. The game needs the new atlas and tileset as well as the level.");
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
  }

  ImGui::SeparatorText("Tile each cell keeps");
  ImGui::BeginDisabled(q.preserve);
  for (std::size_t p = 0; p < kSquashPickCount; ++p)
  {
    const auto pick = static_cast<SquashPick>(p);
    FixedString<32> label{enum_name(pick)};
    label.data[0] = static_cast<char>(label.data[0] - 'a' + 'A');
    if (ImGui::RadioButton(label.c_str(), q.pick == pick))
    {
      q.pick = pick;
      q.stale = true;
    }
    if (ImGui::BeginItemTooltip())
    {
      ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0F);
      ImGui::TextUnformatted(pick_help(pick));
      ImGui::PopTextWrapPos();
      ImGui::EndTooltip();
    }
  }

  ImGui::EndDisabled();

  ImGui::Separator();
  ImGui::Checkbox("Keep the originals, hidden", &q.keep);
  ImGui::SetItemTooltip("Adds the result as a new layer and hides the ones it was made from,\n"
                        "rather than removing them.");

  if (q.stale and !busy(app))
  {
    count_squash(app);
  }
  const std::size_t reading = q.preserve ? q.merge.layers : q.plan.layers;
  const bool ready = reading >= 2 and (!q.preserve or q.merge_status.ok);
  if (q.preserve and !q.merge_status.ok)
  {
    ImGui::TextColored(kAmber, "%s", q.merge_status.message.c_str());
  }
  else if (!ready)
  {
    ImGui::TextDisabled("Choose at least two layers.");
  }
  else if (q.preserve)
  {
    ImGui::TextDisabled(
      "%zu layers into one: %zu cell(s) with a tile, %zu merged.", reading, q.merge.cells, q.merge.merged);
    if (q.merge.tiles > 0)
    {
      ImGui::TextDisabled(
        "Up to %zu tile(s) added to '%s'.", q.merge.tiles, app.project->tilesets[q.merge.target].name.c_str());
      ImGui::SetItemTooltip("Fewer if it has some of them already.");
    }
    squash_warnings(app);
  }
  else
  {
    ImGui::TextDisabled(
      "%zu layers into one: %zu cell(s) with a tile, %zu tile(s) not kept.", reading, q.plan.cells, q.plan.dropped);
    squash_warnings(app);
  }

  ImGui::BeginDisabled(!ready);
  if (ImGui::Button("Squash"))
  {
    squash_tile_layers(app);
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  if (ImGui::Button("Cancel") or ImGui::IsKeyPressed(ImGuiKey_Escape))
  {
    q.open = false;
  }
  if (!q.open)
  {
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
}

}  // namespace lvl::editor
