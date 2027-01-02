/**
 * @copyright 2026-present Brian Cairl
 *
 * @file layout.cpp
 *
 * The UI layout kept between sessions: where the windows are docked, and which of them are open.
 *
 * The first half is ImGui's own .ini (window positions, sizes and the dock tree). The second is the
 * editor's, because whether a panel is open is an App flag that ImGui never sees, so without it a
 * window closed in one session comes back in the next. It rides in the same file as one more
 * section, "[lvl][Windows]", through ImGui's settings-handler hooks -- so the two are written
 * together, and can never describe two different sessions.
 *
 * ImGui is told not to write the file itself (io.IniFilename is null): it would write
 * "imgui.ini" into whatever folder the editor was started from, which is a different file for
 * every way of starting it. The layout goes to the user's config instead (config_path), through the
 * same atomic write as every other settings file, and in the browser to the page's localStorage.
 */

// C++ Standard Library
#include <algorithm>
#include <array>
#include <string_view>

// Dear ImGui
#include <imgui.h>
#include <imgui_internal.h>

// LVL
#include "internal.hpp"
#include "lvl/core/file.hpp"
#include "lvl/core/logging.hpp"
#include "lvl/editor/config.hpp"
#include "lvl/editor/web.hpp"

namespace lvl::editor
{
namespace
{

/// The settings section's type, as it appears in "[lvl][Windows]"
constexpr const char* kSettingsType = "lvl";
constexpr std::string_view kWindowsEntry = "Windows";
constexpr std::string_view kWindowsHeader = "[lvl][Windows]";

/// Where ImGui wrote the layout before it was kept in the user's config: the working directory
constexpr const char* kLegacyLayoutFile = "imgui.ini";

/// One window whose being open is part of the layout
struct WindowFlag
{
  /// Its key in the file; never renamed, since a renamed key reads as a window nobody mentioned
  const char* key;
  bool* open;
};

constexpr std::size_t kWindowCount = 27;

/// Every window whose being open is part of the layout, in the order the file lists them
std::array<WindowFlag, kWindowCount> window_flags(App& app)
{
  return {{
    {"layers", &app.panels.layers},
    {"tilesets", &app.panels.tilesets},
    {"tile_metadata", &app.panels.tile_meta},
    {"catalogs", &app.panels.catalogs},
    {"generate", &app.panels.generate},
    {"objects", &app.panels.objects},
    {"minimap", &app.panels.minimap},
    {"log", &app.panels.log},
    {"style", &app.panels.style},
    {"imgui_demo", &app.panels.demo},
    {"adjacency", &app.panels.adjacency},
    {"neighbors", &app.panels.neighbors},
    {"tile_groups", &app.panels.tile_groups},
    {"project", &app.panels.project},
    {"split_tiles", &app.split.open},
    {"sprite_masks", &app.sprite_mask.open},
    {"sprite_sheets", &app.sprite.open},
    {"object_animations", &app.animation.open},
    {"boxes_and_baselines", &app.box.open},
    {"weather", &app.weather.open},
    {"object_properties", &app.properties_window},
    {"version_control", &app.version.open},
    {"game_objects", &app.game_object.open},
    {"songs", &app.song.open},
    {"dialogues", &app.dialogue.open},
    {"behaviors", &app.behavior.open},
    {"soundfonts", &app.font_tool.open},
  }};
}

static_assert(kWindowCount <= 32, "one bit per window in Layout::saved_windows");

/// Reads one "key=0|1" line of the section; unknown keys and malformed lines are skipped, so a
/// file from a build with more (or fewer) windows still reads
void read_window_line(App& app, std::string_view line)
{
  const std::size_t eq = line.find('=');
  if (eq == std::string_view::npos or eq + 1 >= line.size())
  {
    return;
  }
  const std::string_view key = line.substr(0, eq);
  const char value = line[eq + 1];
  if (value != '0' and value != '1')
  {
    return;
  }
  for (const WindowFlag& w : window_flags(app))
  {
    if (key == w.key)
    {
      *w.open = (value == '1');
      return;
    }
  }
}

void* windows_open([[maybe_unused]] ImGuiContext* ctx, ImGuiSettingsHandler* handler, const char* name)
{
  // Any non-null pointer has ImGui hand over the section's lines; the App is the useful one
  return std::string_view{name} == kWindowsEntry ? handler->UserData : nullptr;
}

void windows_read_line(
  [[maybe_unused]] ImGuiContext* ctx,
  [[maybe_unused]] ImGuiSettingsHandler* handler,
  void* entry,
  const char* line)
{
  read_window_line(*static_cast<App*>(entry), std::string_view{line});
}

void windows_apply_all([[maybe_unused]] ImGuiContext* ctx, ImGuiSettingsHandler* handler)
{
  // What was just read is what is on disk, so it is not a change to write back
  App& app = *static_cast<App*>(handler->UserData);
  app.layout.saved_windows = layout_windows(app);
}

void windows_write_all([[maybe_unused]] ImGuiContext* ctx, ImGuiSettingsHandler* handler, ImGuiTextBuffer* out)
{
  App& app = *static_cast<App*>(handler->UserData);
  out->append(kWindowsHeader.data(), kWindowsHeader.data() + kWindowsHeader.size());
  out->append("\n");
  for (const WindowFlag& w : window_flags(app))
  {
    out->appendf("%s=%d\n", w.key, *w.open ? 1 : 0);
  }
  out->append("\n");
}

/// Reads the layout file at <code>path</code> into ImGui (and so, through the handler, the App)
bool load_layout_file(App& app, const char* path)
{
  memory::Scope scope{app.memory.frame};
  char* data = nullptr;
  std::size_t size = 0;
  if (const Status s = file::read(path, app.memory.frame, data, size); !s.ok)
  {
    LVL_LOG_WARN() << "Ignoring the UI layout: " << s.message;
    return false;
  }
  if (size > 0)
  {
    ImGui::LoadIniSettingsFromMemory(data, size);
  }
  return true;
}

}  // namespace

std::uint32_t layout_windows(App& app)
{
  std::uint32_t bits = 0;
  const auto flags = window_flags(app);
  for (std::size_t i = 0; i < flags.size(); ++i)
  {
    bits |= (*flags[i].open ? 1U : 0U) << i;
  }
  return bits;
}

bool read_layout_windows(App& app, std::string_view ini)
{
  bool found = false;
  bool inside = false;
  std::size_t at = 0;
  while (at < ini.size())
  {
    const std::size_t end = std::min(ini.find('\n', at), ini.size());
    std::string_view line = ini.substr(at, end - at);
    at = end + 1;
    if (!line.empty() and line.back() == '\r')
    {
      line.remove_suffix(1);
    }
    if (!line.empty() and line.front() == '[')
    {
      inside = line == kWindowsHeader;
      found = found or inside;
      continue;
    }
    if (inside)
    {
      read_window_line(app, line);
    }
  }
  return found;
}

void reset_layout_windows(App& app)
{
  app.panels = Panels{};
  app.split.open = false;
  app.sprite_mask.open = false;
  app.sprite.open = false;
  app.animation.open = false;
  app.box.open = false;
  app.weather.open = false;
  app.properties_window = false;
  app.version.open = false;
  app.game_object.open = false;
  app.dialogue.open = false;
  app.behavior.open = false;
  app.font_tool.open = false;
}

void load_layout(App& app)
{
  ImGuiIO& io = ImGui::GetIO();
  io.IniFilename = nullptr;

  ImGuiSettingsHandler handler;
  handler.TypeName = kSettingsType;
  handler.TypeHash = ImHashStr(kSettingsType);
  handler.ReadOpenFn = windows_open;
  handler.ReadLineFn = windows_read_line;
  handler.ApplyAllFn = windows_apply_all;
  handler.WriteAllFn = windows_write_all;
  handler.UserData = &app;
  ImGui::AddSettingsHandler(&handler);
  // The defaults are a layout too: nothing read means nothing has changed since
  app.layout.saved_windows = layout_windows(app);

  if constexpr (web::kAvailable)
  {
    memory::Scope scope{app.memory.frame};
    const std::size_t size = web::stored_layout(nullptr, 0);
    if (size == 0)
    {
      return;
    }
    if (size + 1 > memory::available(app.memory.frame))
    {
      LVL_LOG_WARN() << "Ignoring the UI layout: " << size << " bytes is more than the frame arena holds";
      return;
    }
    char* text = static_cast<char*>(memory::allocate_bytes(app.memory.frame, size + 1, 1));
    web::stored_layout(text, size + 1);
    ImGui::LoadIniSettingsFromMemory(text, size);
    LVL_LOG_INFO() << "Restored the UI layout from the browser's storage";
    return;
  }

  const Path path = config_path(kLayoutFile);
  if (file::exists(path.c_str()))
  {
    if (load_layout_file(app, path.c_str()))
    {
      LVL_LOG_INFO() << "Restored the UI layout from '" << path << "'";
    }
    return;
  }
  // A layout from before it was kept in the user's config: taken over once, and written to the
  // config from then on. Which windows were open was never in it, so they keep their defaults.
  if (file::exists(kLegacyLayoutFile) and load_layout_file(app, kLegacyLayoutFile))
  {
    LVL_LOG_INFO() << "Took the UI layout over from '" << kLegacyLayoutFile << "'";
    ImGui::MarkIniSettingsDirty();
  }
}

void save_layout(App& app, bool force)
{
  ImGuiIO& io = ImGui::GetIO();
  // ImGui knows when a window has moved, but not when one has been opened or closed
  if (const std::uint32_t windows = layout_windows(app); windows != app.layout.saved_windows)
  {
    app.layout.saved_windows = windows;
    ImGui::MarkIniSettingsDirty();
  }
  if (!force and !io.WantSaveIniSettings)
  {
    return;
  }
  io.WantSaveIniSettings = false;
  std::size_t size = 0;
  const char* text = ImGui::SaveIniSettingsToMemory(&size);
  if constexpr (web::kAvailable)
  {
    web::store_layout(text);
    return;
  }
  if (const Status s = write_config(kLayoutFile, text, size); !s.ok)
  {
    LVL_LOG_WARN() << "Could not save the UI layout: " << s.message;
  }
}

}  // namespace lvl::editor
