/**
 * @copyright 2026-present Brian Cairl
 *
 * @file font_tool.cpp
 *
 * The Soundfonts window: what is in a soundfont, hearing it, and making a smaller one of the instruments that are
 * picked. The font may be any file, whether or not it is the project's, and bigger than lvl has memory for: only its
 * tables are kept (//audio's font_file.hpp).
 */

// C++ Standard Library
#include <algorithm>
#include <array>
#include <filesystem>
#include <numeric>
#include <tuple>
#include <utility>

// Dear ImGui
#include <imgui.h>

// LVL
#include "internal.hpp"
#include "lvl/audio/font_file.hpp"
#include "lvl/audio/song_edit.hpp"
#include "lvl/audio/song_io.hpp"
#include "lvl/core/file.hpp"
#include "lvl/core/logging.hpp"
#include "lvl/editor/web.hpp"
#include "lvl/project/paths.hpp"

namespace lvl::editor
{
namespace
{

constexpr ImVec4 kBad{0.95F, 0.45F, 0.40F, 1.0F};
constexpr ImU32 kPressed = IM_COL32(255, 210, 90, 255);

[[nodiscard]] double to_mib(std::size_t bytes) { return static_cast<double>(bytes) / (1 << 20); }

void unload_tried(App& app)
{
  FontTool& t = app.font_tool;
  if (std::exchange(t.sounds, false))
  {
    audio::release_beside(*app.sound.output);
    sound::unload(t.sound);
  }
}

/// Puts the font away, and what was picked from it
void close_font(App& app)
{
  FontTool& t = app.font_tool;
  unload_tried(app);
  t.tried = {};
  memory::clear(app.memory.font_tool);
  t.loaded = false;
  t.font = {};
  t.picked = {};
  t.order = {};
  t.selected = audio::kNoPreset;
  t.stale = true;
  t.problem.clear();
  t.message.clear();
}

Status read_font(App& app, const char* path)
{
  FontTool& t = app.font_tool;
  memory::Arena& arena = app.memory.font_tool;
  LVL_RETURN_IF_ERROR(audio::open_font(path, arena, t.font));
  const std::size_t n = t.font.presets.size();
  if (n * 3 + 1024 > memory::available(arena))
  {
    return Status::error("there is no memory to list %zu instruments; start lvl with more (--memory)", n);
  }
  t.picked = {memory::allocate<std::uint8_t>(arena, n, std::uint8_t{0}), n};
  t.order = {memory::allocate<std::uint16_t>(arena, n), n};
  std::iota(t.order.begin(), t.order.end(), std::uint16_t{0});
  std::ranges::sort(t.order, {}, [&t](std::uint16_t i) {
    const audio::FontPreset& p = t.font.presets[i];
    return std::tuple{p.bank, p.program, i};
  });
  memory::push(arena, t.tried, "font-tried");
  t.loaded = true;
  return Status::okay();
}

/// Reads only the note of the instrument, whatever the size of it all
Status load_note(App& app, std::size_t preset, const audio::FontNote& note, bool& any)
{
  FontTool& t = app.font_tool;
  memory::clear(t.tried);
  std::span<const std::byte> file;
  {
    memory::Scope scope{app.memory.frame};
    const std::size_t n = t.font.presets.size();
    const std::span only{memory::allocate<std::uint8_t>(app.memory.frame, n, std::uint8_t{0}), n};
    only[preset] = 1;
    audio::FontPlan plan;
    LVL_RETURN_IF_ERROR(audio::plan_font(t.font, only, app.memory.frame, plan, &note));
    any = plan.samples > 0;
    if (!any)
    {
      return Status::okay();
    }
    LVL_RETURN_IF_ERROR(audio::write_font(t.font, plan, t.tried, file));
  }
  t.heap = sound::make_heap(audio::rest_of(t.tried).block);
  LVL_RETURN_IF_ERROR(audio::to_status(sound::load(t.sound, file, t.heap)));
  t.sounds = true;
  return Status::okay();
}

/// Fits what is picked to what is shown of it
void work_out_size(App& app)
{
  FontTool& t = app.font_tool;
  if (!std::exchange(t.stale, false))
  {
    return;
  }
  t.count = static_cast<std::size_t>(std::ranges::count_if(t.picked, [](std::uint8_t p) { return p != 0; }));
  t.size = 0;
  t.problem.clear();
  if (t.count == 0)
  {
    return;
  }
  memory::Scope scope{app.memory.frame};
  audio::FontPlan plan;
  if (const Status s = audio::plan_font(t.font, t.picked, app.memory.frame, plan); s.ok)
  {
    t.size = plan.size;
  }
  else
  {
    t.problem.assign(s.message.view().substr(0, 255));
  }
}

[[nodiscard]] bool is_shown(const FontTool& t, std::size_t preset)
{
  return t.filter.empty() or contains_no_case(t.font.presets[preset].name.view(), t.filter.view());
}

/// Which font, and choosing another
void source_row(App& app)
{
  const FontTool& t = app.font_tool;
  const std::string_view name = project::file_name(t.font.path.view());
  if (ImGui::Button(
        t.loaded ? format<160>("%.*s", static_cast<int>(name.size()), name.data()) : "Choose a soundfont..."))
  {
    app.sound.fonts.stale = true;
    ImGui::OpenPopup("##font");
  }
  ImGui::SetItemTooltip("%s", t.loaded ? t.font.path.c_str() : "The one to pick instruments from");
  Path chosen;
  if (ImGui::BeginPopup("##font"))
  {
    for (const SoundfontFiles::Entry& entry : soundfont_files(app))
    {
      const std::string_view file = project::file_name(entry.path.view());
      if (ImGui::MenuItem(format<160>("%.*s", static_cast<int>(file.size()), file.data())))
      {
        static_cast<void>(project::resolve(app.project->root.view(), entry.path.view(), chosen));
      }
    }
    if (!soundfont_files(app).empty())
    {
      ImGui::Separator();
    }
    if (ImGui::MenuItem("Another file..."))
    {
      open_file_dialog(app, FileAction::kPickFromFont);
    }
    ImGui::SetItemTooltip("It is only read, and not copied into the project");
    ImGui::EndPopup();
  }
  if (t.loaded)
  {
    ImGui::SameLine();
    ImGui::TextDisabled("%zu instruments, %.1f MiB", t.font.presets.size(), to_mib(t.font.size));
  }
  ImGui::SameLine();
  info_button(
    "about",
    "Makes a small soundfont of a big one. The game keeps all of the soundfont it is given in memory, and a big one "
    "has "
    "hundreds of instruments that no song plays.\n\n"
    "Choose a soundfont, tick the instruments to keep, and export them as a file of their own. The one they come from "
    "can be anywhere and of any size, and is left as it is.\n\n"
    "Click an instrument's name to hear it, and the keys under the list for other notes of it.\n\n"
    "\"What the project plays\" ticks what its songs, sounds and MIDI files need, which is the least that a soundfont "
    "for the game can do with.");
  if (!chosen.empty())
  {
    open_font_tool(app, chosen.c_str(), false);
  }
}

/// What is ticked by more than one at a time
void picking_row(App& app)
{
  FontTool& t = app.font_tool;
  ImGui::SetNextItemWidth(180.0F);
  ImGui::InputTextWithHint("##filter", "Find by name", t.filter.data, Name::capacity());
  const auto all_shown = [&t](std::uint8_t to) {
    for (std::size_t i = 0; i < t.picked.size(); ++i)
    {
      t.picked[i] = is_shown(t, i) ? to : t.picked[i];
    }
    t.stale = true;
  };
  ImGui::SameLine();
  if (ImGui::Button("Tick all"))
  {
    all_shown(1);
  }
  ImGui::SetItemTooltip("Every instrument that the list shows");
  ImGui::SameLine();
  if (ImGui::Button("Untick all"))
  {
    all_shown(0);
  }
  ImGui::SetItemTooltip("Every instrument that the list shows");
  ImGui::SameLine();
  if (ImGui::Button("What the project plays"))
  {
    pick_what_is_played(app);
  }
  ImGui::SetItemTooltip("Tick only what the project's songs, sounds and MIDI files play");
}

void preset_table(App& app, float height)
{
  FontTool& t = app.font_tool;
  constexpr ImGuiTableFlags kFlags =
    ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersOuter | ImGuiTableFlags_SizingFixedFit;
  if (!ImGui::BeginTable("##presets", 5, kFlags, ImVec2{0.0F, height}))
  {
    return;
  }
  ImGui::TableSetupScrollFreeze(0, 1);
  ImGui::TableSetupColumn("##tick");
  ImGui::TableSetupColumn("Bank");
  ImGui::TableSetupColumn("Program");
  ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch);
  ImGui::TableSetupColumn("Samples");
  ImGui::TableHeadersRow();

  // Only those that are on the screen are drawn
  memory::Scope scope{app.memory.frame};
  auto* const shown = memory::allocate<std::uint16_t>(app.memory.frame, t.order.size());
  const auto end =
    std::copy_if(t.order.begin(), t.order.end(), shown, [&t](std::uint16_t i) { return is_shown(t, i); });
  ImGuiListClipper clipper;
  clipper.Begin(static_cast<int>(end - shown));
  while (clipper.Step())
  {
    for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row)
    {
      const std::size_t i = shown[row];
      const audio::FontPreset& p = t.font.presets[i];
      ImGui::PushID(static_cast<int>(i));
      ImGui::TableNextRow();
      ImGui::TableNextColumn();
      bool picked = t.picked[i] != 0;
      if (ImGui::Checkbox("##picked", &picked))
      {
        t.picked[i] = picked ? 1 : 0;
        t.stale = true;
      }
      ImGui::TableNextColumn();
      ImGui::AlignTextToFramePadding();
      (p.bank == sound::kDrumBank) ? ImGui::TextUnformatted("Drums") : ImGui::Text("%d", p.bank);
      ImGui::TableNextColumn();
      ImGui::Text("%d", p.program);
      ImGui::TableNextColumn();
      if (ImGui::Selectable(
            format<40>("%s##name", p.name.empty() ? "(no name)" : p.name.c_str()),
            t.selected == i,
            ImGuiSelectableFlags_None,
            ImVec2{0.0F, ImGui::GetFrameHeight()}))
      {
        try_font_preset(app, i, t.key);
      }
      ImGui::TableNextColumn();
      ImGui::TextDisabled((p.bytes >= 1 << 20) ? "%.1f MiB" : "%.2f MiB", to_mib(p.bytes));
      ImGui::PopID();
    }
  }
  ImGui::EndTable();
}

/// A piano's keys, which play the selected instrument
void keyboard(App& app, float height)
{
  FontTool& t = app.font_tool;
  constexpr int kLowest = 21;
  constexpr int kHighest = 108;
  constexpr int kWhites = 52;
  constexpr std::array<bool, 12> kBlack{false, true, false, true, false, false, true, false, true, false, true, false};
  const auto is_black = [&kBlack](int key) { return kBlack[static_cast<std::size_t>(key % 12)]; };

  const ImVec2 at = ImGui::GetCursorScreenPos();
  const ImVec2 size{std::max(ImGui::GetContentRegionAvail().x, 200.0F), height};
  const bool none = t.selected == audio::kNoPreset;
  ImGui::BeginDisabled(none);
  ImGui::InvisibleButton("##keys", size);
  ImGui::EndDisabled();
  const float white = size.x / static_cast<float>(kWhites);
  const ImVec2 mouse = ImGui::GetIO().MousePos;
  const bool hovered = ImGui::IsItemHovered();
  ImDrawList& draw = *ImGui::GetWindowDrawList();
  int under = -1;
  // The black ones are on top of the white ones, and so are both drawn and found last
  for (const bool black : {false, true})
  {
    int whites = 0;
    for (int key = kLowest; key <= kHighest; ++key)
    {
      const float x = at.x + white * static_cast<float>(whites);
      const ImVec2 min{black ? x - white * 0.3F : x, at.y};
      const ImVec2 max{black ? x + white * 0.3F : x + white, at.y + (black ? height * 0.6F : height)};
      whites += is_black(key) ? 0 : 1;
      if (is_black(key) != black)
      {
        continue;
      }
      const ImU32 color = (key == t.key and !none) ? kPressed
        : black                                    ? IM_COL32(25, 25, 28, 255)
                                                   : IM_COL32(225, 225, 228, none ? 90 : 255);
      draw.AddRectFilled(min, max, color);
      draw.AddRect(min, max, IM_COL32(60, 60, 66, 255));
      if (hovered and mouse.x >= min.x and mouse.x < max.x and mouse.y >= min.y and mouse.y < max.y)
      {
        under = key;
      }
    }
  }
  if (under < 0)
  {
    return;
  }
  const std::size_t pitch = static_cast<std::size_t>(under) % 12U;
  ImGui::SetTooltip("%s%d", sound::kPitchNames[pitch], under / 12 - 1);
  if (ImGui::IsItemClicked())
  {
    try_font_preset(app, t.selected, under);
  }
}

void export_row(App& app)
{
  FontTool& t = app.font_tool;
  work_out_size(app);
  ImGui::AlignTextToFramePadding();
  if (!t.problem.empty())
  {
    ImGui::TextColored(kBad, "%s", t.problem.c_str());
  }
  else if (t.count == 0)
  {
    ImGui::TextDisabled("Nothing is ticked");
  }
  else
  {
    ImGui::Text("%zu of %zu ticked: %.2f MiB", t.count, t.picked.size(), to_mib(t.size));
  }
  ImGui::SameLine(0.0F, 16.0F);
  ImGui::BeginDisabled(t.size == 0);
  if (ImGui::Button("Export..."))
  {
    open_file_dialog(app, FileAction::kExportSoundfont);
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  ImGui::Checkbox("Have the project play with it", &t.use);
  ImGui::SetItemTooltip("Once it is exported, it is the soundfont of the project's songs and MIDI files");
  if (!t.message.empty())
  {
    ImGui::TextDisabled("%s", t.message.c_str());
  }
}

}  // namespace

void destroy_font_tool(App& app) { unload_tried(app); }

void open_font_tool(App& app, const char* path, bool pick_what_is_played)
{
  FontTool& t = app.font_tool;
  t.open = true;
  ImGui::SetWindowFocus("Soundfonts");
  // A copy, as it may be that of the font that is put away
  const Path file{path};
  close_font(app);
  if (const Status s = read_font(app, file.c_str()); !s.ok)
  {
    close_font(app);
    report(app, Status::error("'%s': %s", file.c_str(), s.message.c_str()));
    return;
  }
  LVL_LOG_INFO_FMT("Picking from soundfont '%s': %zu instruments", file.c_str(), t.font.presets.size());
  if (pick_what_is_played)
  {
    editor::pick_what_is_played(app);
  }
}

void pick_what_is_played(App& app)
{
  FontTool& t = app.font_tool;
  if (!t.loaded or busy(app))
  {
    return;
  }
  audio::FontUse use;
  if (const Status s = project_font_use(app, use); !s.ok)
  {
    report(app, s);
    return;
  }
  std::ranges::fill(t.picked, std::uint8_t{0});
  const std::size_t missing = audio::pick_used(t.font, use, t.picked);
  t.stale = true;
  if (use.wanted.none())
  {
    t.message.assign("The project has nothing yet that plays a soundfont.");
  }
  else if (missing > 0)
  {
    t.message.assign(format<256>("The project plays %zu instrument(s) that are not in this soundfont.", missing));
  }
  else
  {
    t.message.clear();
  }
}

void try_font_preset(App& app, std::size_t preset, int key)
{
  FontTool& t = app.font_tool;
  if (!t.loaded or preset >= t.font.presets.size())
  {
    return;
  }
  t.selected = preset;
  t.key = key;
  const audio::FontPreset& p = t.font.presets[preset];
  if (p.bank > sound::kDrumBank or p.program >= static_cast<int>(audio::kFontPrograms))
  {
    t.message.assign(format<256>("'%s' is in a bank that songs cannot play.", p.name.c_str()));
    return;
  }
  unload_tried(app);
  bool any = false;
  const Status loaded = load_note(app, preset, {.key = key}, any);
  if (!loaded.ok or !any)
  {
    t.message.assign(
      loaded.ok ? format<256>("'%s' has nothing at that key.", p.name.c_str()) : loaded.message.view().substr(0, 255));
    return;
  }
  sound::Song& song = app.sound.beside;
  sound::clear(song);
  song.one_shot = true;
  song.length = 3 * sound::kTicksPerBeat;
  const std::size_t roll = audio::add_lane(song, sound::ElementType::kPianoRoll, sound::ElementType::kSoundfont);
  LVL_ASSERT_NE(roll, sound::kNoElement) << "an empty song has room for it";
  song.elements[roll + 1].params[sound::soundfont::kBank] = static_cast<float>(p.bank);
  song.elements[roll + 1].params[sound::soundfont::kProgram] = static_cast<float>(p.program);
  const sound::Note note{
    .start = 0, .length = 2 * sound::kTicksPerBeat, .pitch = static_cast<std::uint8_t>(key), .velocity = 100};
  Status s = audio::to_status(sound::set_notes(song, 0, roll, std::span{&note, 1}, song.length));
  s = s.ok ? audio::play_beside(*app.sound.output, song, &t.sound) : s;
  app.sound.playing.clear();
  t.message.assign(s.ok ? std::string_view{} : s.message.view().substr(0, 255));
}

FixedString<160> font_tool_name(const App& app)
{
  const std::string_view file = project::file_name(app.font_tool.font.path.view());
  const std::size_t dot = std::min(file.rfind('.'), file.size());
  const std::string_view stem = file.substr(0, std::min<std::size_t>(dot, 120));
  const std::string_view ending = (file.size() - dot <= 8 and dot < file.size()) ? file.substr(dot) : ".sf2";
  return format<160>(
    "%.*s-small%.*s", static_cast<int>(stem.size()), stem.data(), static_cast<int>(ending.size()), ending.data());
}

void export_soundfont(App& app, const char* path)
{
  FontTool& t = app.font_tool;
  if (!t.loaded)
  {
    report(app, Status::error("there is no soundfont to take instruments from"));
    return;
  }
  std::error_code ec;
  if (std::filesystem::equivalent(t.font.path.c_str(), path, ec))
  {
    // Or the rest of it would be gone
    report(app, Status::error("'%s' is the soundfont they are picked from: give the small one another name", path));
    return;
  }
  if (auto* const job = prepare_job<ExportFontJob>(app); job != nullptr)
  {
    job->font = &t.font;
    job->picked = t.picked;
    job->path.assign(path);
    start_job(app);
  }
}

void finish_font_export(App& app, const ExportFontJob& job, bool cancelled)
{
  FontTool& t = app.font_tool;
  if (!job.result.ok)
  {
    cancelled ? static_cast<void>(t.message.assign("Cancelled; nothing was written.")) : report(app, job.result);
    return;
  }
  t.message.assign(
    format<256>("Exported %zu instruments: %.2f MiB, from %.2f", job.presets, to_mib(job.size), to_mib(t.font.size)));
  LVL_LOG_INFO() << t.message << " ('" << job.path << "')";
  web::offer_download(job.path.c_str());
  app.sound.fonts.stale = true;
  if (Path used; !app.project->soundfont.empty() and
      project::resolve(app.project->root.view(), app.project->soundfont.view(), used).ok and used == job.path)
  {
    // It was written over
    reload_soundfont(app);
  }
  // What asks whether to copy it in needs the jobs' memory
  t.to_use = t.use ? job.path : Path{};
}

void font_tool_window(App& app)
{
  FontTool& t = app.font_tool;
  if (!t.to_use.empty() and !busy(app))
  {
    const Path path = std::exchange(t.to_use, Path{});
    file_action(app, FileAction::kSoundfont, path.c_str());
  }
  if (!t.open)
  {
    return;
  }
  ImGui::SetNextWindowSize(ImVec2{620.0F, 640.0F}, ImGuiCond_FirstUseEver);
  if (!ImGui::Begin("Soundfonts", &t.open))
  {
    ImGui::End();
    return;
  }
  if (skip_while_busy(app))
  {
    return;
  }
  source_row(app);
  if (!t.loaded)
  {
    ImGui::TextDisabled("Choose the soundfont to pick instruments from.");
    ImGui::End();
    return;
  }
  picking_row(app);
  const float keys = ImGui::GetFrameHeight() * 2.5F;
  const float below =
    keys + ImGui::GetFrameHeightWithSpacing() + ImGui::GetTextLineHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y;
  preset_table(app, std::max(ImGui::GetContentRegionAvail().y - below, 120.0F));
  keyboard(app, keys);
  export_row(app);
  ImGui::End();
}

}  // namespace lvl::editor
