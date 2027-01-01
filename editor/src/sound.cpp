/**
 * @copyright 2026-present Brian Cairl
 *
 * @file sound.cpp
 *
 * What the editor sounds like: the soundfont, the play buttons beside what the levels name, and the controls those
 * share. The device and the mixing of it all are //audio's.
 */

// C++ Standard Library
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <new>

// Dear ImGui
#include <imgui.h>

// LVL
#include "lvl/audio/font_trim.hpp"
#include "lvl/audio/song_edit.hpp"
#include "lvl/audio/song_io.hpp"
#include "lvl/core/file.hpp"
#include "lvl/core/logging.hpp"
#include "songs.hpp"

namespace lvl::editor
{
namespace
{

/// Calls <code>fn</code> with the path, relative to the project, of each file in one of its folders
template <typename Fn> void each_file(const App& app, project::Folder folder, Fn fn)
{
  Path directory;
  if (app.project->root.empty() or !project::subfolder(app.project->root.view(), folder, directory).ok)
  {
    return;
  }
  std::error_code ec;
  for (std::filesystem::directory_iterator it{directory.c_str(), ec}, end; !ec and it != end; it.increment(ec))
  {
    std::error_code not_a_file;
    Path path;
    if (
      it->is_regular_file(not_a_file) and
      project::join(project::folder_path(folder), it->path().filename().string(), path).ok)
    {
      fn(path);
    }
  }
}

[[nodiscard]] bool needs_soundfont(const sound::Song& song)
{
  return std::ranges::any_of(
    song.all_elements(), [](const sound::Element& e) { return e.type == sound::ElementType::kSoundfont; });
}

void unload_soundfont(App& app)
{
  SoundPlayer& s = app.sound;
  if (s.font_loaded)
  {
    audio::release_soundfont(*s.output);
    sound::unload(s.font);
    s.font_loaded = false;
  }
}

[[nodiscard]] bool is_soundfont_file(std::string_view path)
{
  const auto ends_with = [path](std::string_view ending) {
    return path.size() > ending.size() and
      std::ranges::equal(path.substr(path.size() - ending.size()), ending, [](char a, char b) {
             return std::tolower(static_cast<unsigned char>(a)) == b;
           });
  };
  return ends_with(".sf2") or ends_with(".sf3");
}

/**
 * @brief Where the file of a soundfont is, if it is there and in the project's folder for them
 *
 * Anything else is not the project's to delete: one linked in place, or one named by way of "..".
 */
[[nodiscard]] bool find_own_soundfont(const App& app, std::string_view stored, Path& absolute)
{
  const std::string_view root = app.project->root.view();
  Path own;
  return !root.empty() and !stored.empty() and
    project::join(project::folder_path(project::Folder::kSoundfonts), project::file_name(stored), own).ok and
    own == stored and project::resolve(root, stored, absolute).ok and file::exists(absolute.c_str());
}

/// What --memory would have to be for one of <code>size</code> bytes, with something to spare for its tables
[[nodiscard]] std::size_t memory_for_soundfont(const App& app, std::size_t size)
{
  const double share = static_cast<double>(app.memory.soundfont.capacity) / static_cast<double>(app.config.total);
  const double mib = static_cast<double>(size) * 1.1 / share / (1 << 20);
  return (static_cast<std::size_t>(mib) / 256 + 1) * 256;
}

Status load_soundfont(App& app, const char* path)
{
  SoundPlayer& s = app.sound;
  memory::Arena& arena = app.memory.soundfont;
  memory::clear(arena);
  std::size_t size = 0;
  LVL_RETURN_IF_ERROR(file::size(path, size));
  if (size + 64 > memory::available(arena))
  {
    return Status::error(
      "'%s' is %zu MiB, and lvl has %zu MiB for a soundfont; start it with more (--memory=%zu)",
      path,
      size >> 20,
      arena.capacity >> 20,
      memory_for_soundfont(app, size));
  }
  // It stays, as its samples are played from there
  char* data = nullptr;
  LVL_RETURN_IF_ERROR(file::read(path, arena, data, size));
  s.heap = sound::make_heap(audio::rest_of(arena).block);
  const sound::Status loaded = sound::load(s.font, std::as_bytes(std::span{data, size}), s.heap);
  if (!loaded.ok())
  {
    return Status::error(
      "'%s' would not load: %s. It is %zu MiB, and lvl has %zu MiB for a soundfont (see --memory). A compressed one "
      "(SF3) takes some ten times its size",
      path,
      loaded.message(),
      size >> 20,
      arena.capacity >> 20);
  }
  s.font_loaded = true;
  LVL_LOG_INFO_FMT("Loaded soundfont '%s': %d instruments", path, sound::preset_count(s.font));
  return Status::okay();
}

/// Adds the instruments that a MIDI file plays
Status add_midi_use(audio::FontUse& use, const char* path, memory::Arena& arena)
{
  std::size_t size = 0;
  char* data = nullptr;
  LVL_RETURN_IF_ERROR(file::size(path, size));
  if (size * 2 + 4096 > memory::available(arena))
  {
    return Status::error("'%s' is too big", path);
  }
  LVL_RETURN_IF_ERROR(file::read(path, arena, data, size));
  sound::Arena room = audio::rest_of(arena);
  sound::MidiFile midi;
  LVL_RETURN_IF_ERROR(audio::to_status(sound::read_midi(midi, std::as_bytes(std::span{data, size}), room)));
  constexpr std::uint8_t kDrumChannel = 9;
  constexpr std::uint8_t kBankControl = 0;
  std::array<int, 16> bank = {};
  std::array<int, 16> program = {};
  for (const sound::MidiEvent& e : midi.events)
  {
    if (e.type == sound::MidiEventType::kControl and e.a == kBankControl)
    {
      bank[e.channel] = e.b;
    }
    else if (e.type == sound::MidiEventType::kProgram)
    {
      program[e.channel] = e.a;
    }
    else if (e.type == sound::MidiEventType::kNoteOn)
    {
      use.add((e.channel == kDrumChannel) ? sound::kDrumBank : bank[e.channel], program[e.channel]);
    }
  }
  return Status::okay();
}

/// A button with a triangle on it, or a square while it is playing
bool play_button(const char* id, bool playing)
{
  const float size = ImGui::GetFrameHeight();
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const bool clicked = ImGui::Button(id, ImVec2{size, size});
  const ImU32 color = ImGui::GetColorU32(ImGuiCol_Text);
  const float in = std::floor(size * 0.3F);
  ImDrawList* const draw = ImGui::GetWindowDrawList();
  if (playing)
  {
    draw->AddRectFilled(ImVec2{at.x + in, at.y + in}, ImVec2{at.x + size - in, at.y + size - in}, color);
  }
  else
  {
    draw->AddTriangleFilled(
      ImVec2{at.x + in, at.y + in},
      ImVec2{at.x + in, at.y + size - in},
      ImVec2{at.x + size - in, at.y + size * 0.5F},
      color);
  }
  return clicked;
}

}  // namespace

void create_sound(App& app)
{
  Memory& m = app.memory;
  const std::size_t total = m.sound.capacity;
  memory::push(m.sound, m.songs, total / 100 * 15, "songs");
  memory::push(m.sound, m.soundfont, total / 100 * 60, "soundfont");
  memory::push(m.sound, m.output, "sound-output");
  app.sound.output =
    audio::create_output(m.output, app.smoke ? audio::OutputMode::kManual : audio::OutputMode::kDevice);
  audio::set_volume(*app.sound.output, app.sound.volume);

  audio::create_song(app.song.song, m.songs);
  audio::create_song(app.sound.beside, m.songs);
  const auto notes = [&m] {
    return std::span{
      memory::allocate<audio::PickedNote>(m.songs, audio::kMaxSongNotes, audio::PickedNote{}), audio::kMaxSongNotes};
  };
  app.song.roll.before = notes();
  app.song.roll.copied = notes();
  app.sound.files.paths = {memory::allocate<Path>(m.songs, SongFiles::kCapacity, Path{}), SongFiles::kCapacity};
  // Whatever is left is how far back undoing goes
  audio::create(app.song.history, m.songs, memory::available(m.songs) - 64);
}

void destroy_sound(App& app)
{
  unload_soundfont(app);
  audio::destroy_output(*app.sound.output);
  app.sound.output = nullptr;
}

void update_sound(App& app)
{
  SoundPlayer& s = app.sound;
  audio::update_output(*s.output);
  audio::set_game(*s.output, app.song.signals, app.song.follow_rules);
  s.peak = std::max(audio::take_peak(*s.output), s.peak * 0.9F);
  if (!audio::is_playing_beside(*s.output))
  {
    s.playing.clear();
  }
  if (s.files.root != app.project->root)
  {
    s.files.stale = true;
  }
}

const sound::Soundfont* soundfont(App& app)
{
  SoundPlayer& s = app.sound;
  Path path;
  if (
    !app.project->soundfont.empty() and
    !project::resolve(app.project->root.view(), app.project->soundfont.view(), path).ok)
  {
    path.clear();
  }
  if (path == s.font_path)
  {
    return s.font_loaded ? &s.font : nullptr;
  }
  unload_soundfont(app);
  s.font_path = path;
  s.font_problem.clear();
  if (path.empty())
  {
    return nullptr;
  }
  if (const Status loaded = load_soundfont(app, path.c_str()); !loaded.ok)
  {
    s.font_problem.assign(loaded.message.view().substr(0, 255));
    LVL_LOG_WARN() << loaded.message;
    return nullptr;
  }
  return &s.font;
}

void reload_soundfont(App& app)
{
  unload_soundfont(app);
  app.sound.font_path.clear();
  app.sound.font_problem.clear();
  app.sound.fonts.stale = true;
}

std::span<const SoundfontFiles::Entry> soundfont_files(App& app)
{
  SoundfontFiles& fonts = app.sound.fonts;
  if (fonts.stale or fonts.root != app.project->root)
  {
    fonts.stale = false;
    fonts.root = app.project->root;
    fonts.count = 0;
    each_file(app, project::Folder::kSoundfonts, [&app, &fonts](const Path& path) {
      if (!is_soundfont_file(path.view()) or fonts.count == fonts.entries.size())
      {
        return;
      }
      SoundfontFiles::Entry& entry = fonts.entries[fonts.count++];
      entry = SoundfontFiles::Entry{.path = path};
      Path absolute;
      if (
        !project::resolve(app.project->root.view(), path.view(), absolute).ok or
        !file::size(absolute.c_str(), entry.bytes).ok)
      {
        entry.bytes = 0;
      }
    });
    std::ranges::sort(
      std::span{fonts.entries}.first(fonts.count), {}, [](const SoundfontFiles::Entry& e) { return e.path.view(); });
  }
  return std::span{fonts.entries}.first(fonts.count);
}

void request_delete_soundfont(App& app, std::string_view stored)
{
  Path absolute;
  const bool own = find_own_soundfont(app, stored, absolute);
  const bool used = app.project->soundfont == stored;
  const std::string_view name = project::file_name(stored);
  PendingDelete d{.kind = DeleteKind::kSoundfont};
  d.what.assign(format<128>(
    "soundfont '%.*s' from the project", static_cast<int>(std::min<std::size_t>(name.size(), 90)), name.data()));
  d.detail.assign(format<256>(
    "%s %s",
    own ? "Its file is deleted from assets/soundfonts." : "Its file, if there is one, is left where it is.",
    used ? "Soundfont instruments and MIDI files are silent until another is chosen."
         : "The project does not play with it, but the game may if its own config names it."));
  d.file.assign(stored);
  request_delete(app, d);
}

void remove_soundfont(App& app, std::string_view stored)
{
  // A copy, as it may be the project's own that was given
  const Path removed{stored};
  const bool used = app.project->soundfont == removed;
  if (Path absolute; find_own_soundfont(app, removed.view(), absolute))
  {
    std::error_code ec;
    std::filesystem::remove(absolute.c_str(), ec);
    if (ec)
    {
      report(app, Status::error("'%s' could not be deleted: %s", absolute.c_str(), ec.message().c_str()));
      return;
    }
    app.version.stale = true;
  }
  app.sound.fonts.stale = true;
  if (used)
  {
    set_soundfont(app, {});
  }
  LVL_LOG_INFO() << "Removed soundfont '" << removed << "'";
}

bool play_file(App& app, std::string_view stored)
{
  SoundPlayer& s = app.sound;
  Path path;
  Status status = project::resolve(app.project->root.view(), stored, path);
  if (!status.ok)
  {
    report(app, status);
    return false;
  }
  // One thing at a time, but for the notes that are tried out over a song
  audio::stop_song(*s.output);
  const audio::SoundKind kind = audio::sound_kind(path.view());
  switch (kind)
  {
  case audio::SoundKind::kRecording:
    status = audio::play_recording(*s.output, path.c_str());
    break;
  case audio::SoundKind::kMidi:
    if (const sound::Soundfont* const font = soundfont(app); font != nullptr)
    {
      status = audio::play_midi(*s.output, path.c_str(), *font);
    }
    else
    {
      status = Status::error("a MIDI file needs the project to have a soundfont (Songs > Soundfont)");
    }
    break;
  case audio::SoundKind::kSong:
  case audio::SoundKind::kSound:
    status = audio::load_song(path.c_str(), s.beside, app.memory.frame);
    if (status.ok)
    {
      const sound::Soundfont* const font = needs_soundfont(s.beside) ? soundfont(app) : nullptr;
      status = audio::play_beside(*s.output, s.beside, font, s.variant++ % std::max(1, s.beside.variants));
    }
    break;
  case audio::SoundKind::kNone:
    status = Status::error("'%s' is not a sound that can be played", path.c_str());
    break;
  }
  report(app, status);
  s.playing.assign(status.ok ? path.view() : std::string_view{});
  return status.ok;
}

void stop_file(App& app)
{
  audio::stop_beside(*app.sound.output);
  app.sound.playing.clear();
}

void refresh_song_files(App& app)
{
  SongFiles& files = app.sound.files;
  if (!files.stale)
  {
    return;
  }
  files.stale = false;
  files.root = app.project->root;
  files.count = 0;
  for (const project::Folder folder : {project::Folder::kSongs, project::Folder::kSounds})
  {
    const std::size_t first = files.count;
    each_file(app, folder, [&files](const Path& path) {
      const audio::SoundKind kind = audio::sound_kind(path.view());
      if ((kind == audio::SoundKind::kSong or kind == audio::SoundKind::kSound) and files.count < files.paths.size())
      {
        files.paths[files.count++] = path;
      }
    });
    std::ranges::sort(files.paths.subspan(first, files.count - first), {}, &Path::view);
  }
}

AudioRequest audio_file_field(App& app, const Path& path, const char* none, AudioUse use)
{
  const project::Project& pr = *app.project;
  AudioRequest request = AudioRequest::kNone;
  const audio::SoundKind kind = audio::sound_kind(path.view());
  Path absolute;
  const bool missing =
    !path.empty() and (!project::resolve(pr.root.view(), path.view(), absolute).ok or !file::exists(absolute.c_str()));
  if (!path.empty() and !missing)
  {
    const bool playing = app.sound.playing == absolute;
    if (play_button("##play", playing))
    {
      playing ? stop_file(app) : static_cast<void>(play_file(app, path.view()));
    }
    ImGui::SetItemTooltip(playing ? "Stop" : "Hear it, by itself: not at the volume or pitch it is given here");
    ImGui::SameLine();
  }
  // The game plays either in both, but a song goes on for good and a sound does not
  const bool odd = kind == ((use == AudioUse::kTrack) ? audio::SoundKind::kSound : audio::SoundKind::kSong);
  if (missing or odd)
  {
    ImGui::PushStyleColor(
      ImGuiCol_Text, missing ? ImVec4{0.95F, 0.45F, 0.40F, 1.0F} : ImVec4{0.95F, 0.75F, 0.35F, 1.0F});
  }
  const std::string_view name = path.empty() ? std::string_view{none} : project::file_name(path.view());
  if (ImGui::Button(format<160>("%.*s##pick", static_cast<int>(name.size()), name.data())))
  {
    request = AudioRequest::kChoose;
  }
  if (missing or odd)
  {
    ImGui::PopStyleColor();
  }
  if (!path.empty())
  {
    ImGui::SetItemTooltip(
      "%s%s",
      path.c_str(),
      missing                       ? "\nThere is no such file."
        : !odd                      ? ""
        : (use == AudioUse::kTrack) ? "\nIt is a sound, which ends. What plays here goes on, as a song does."
                                    : "\nIt is a song, which has no end: the game cuts it off after half a minute.");
  }
  // One that was made here, without going by way of the file dialog
  ImGui::SameLine(0.0F, 2.0F);
  if (ImGui::ArrowButton("##made", ImGuiDir_Down))
  {
    app.sound.files.stale = true;
    ImGui::OpenPopup("##made");
  }
  ImGui::SetItemTooltip(
    (use == AudioUse::kTrack) ? "The project's songs (View > Songs)" : "The project's sounds (View > Songs)");
  if (ImGui::BeginPopup("##made"))
  {
    refresh_song_files(app);
    const auto wanted = (use == AudioUse::kTrack) ? audio::SoundKind::kSong : audio::SoundKind::kSound;
    bool any = false;
    for (const Path& file : app.sound.files.paths.first(app.sound.files.count))
    {
      if (audio::sound_kind(file.view()) != wanted)
      {
        continue;
      }
      any = true;
      if (ImGui::Selectable(file.c_str(), file == path))
      {
        if (project::resolve(pr.root.view(), file.view(), app.sound.chosen).ok)
        {
          request = AudioRequest::kMade;
        }
      }
    }
    if (!any)
    {
      ImGui::TextDisabled(
        (use == AudioUse::kTrack) ? "The project has no songs yet." : "The project has no sounds yet.");
    }
    ImGui::Separator();
    if (ImGui::Selectable((use == AudioUse::kTrack) ? "New song..." : "New sound..."))
    {
      request_song(app, (use == AudioUse::kTrack) ? SongRequest::kNewSong : SongRequest::kNewSound);
    }
    ImGui::EndPopup();
  }
  if (path.empty())
  {
    return request;
  }
  if (!missing and (kind == audio::SoundKind::kSong or kind == audio::SoundKind::kSound))
  {
    ImGui::SameLine();
    if (ImGui::SmallButton("Edit"))
    {
      request_song(app, SongRequest::kOpen, absolute.view());
    }
    ImGui::SetItemTooltip("Open it in the Songs window");
  }
  ImGui::SameLine();
  if (ImGui::SmallButton("x##clear"))
  {
    request = AudioRequest::kClear;
  }
  ImGui::SetItemTooltip("Take the sound away");
  if (!missing and !app.project_path.empty() and project::points_outside(pr.root.view(), path.view()))
  {
    ImGui::SameLine();
    if (ImGui::SmallButton("Copy in"))
    {
      request = AudioRequest::kCopyIn;
    }
    ImGui::SetItemTooltip("It is outside the project, which will not have it if its folder is moved");
  }
  return request;
}

void soundfont_field(App& app)
{
  SoundPlayer& s = app.sound;
  const Path& path = app.project->soundfont;
  const std::string_view name = project::file_name(path.view());
  if (ImGui::Button(path.empty() ? "Soundfont..." : format<160>("%.*s", static_cast<int>(name.size()), name.data())))
  {
    ImGui::OpenPopup("##soundfont");
  }
  ImGui::SetItemTooltip(
    "%s",
    path.empty() ? "None yet: soundfont instruments and MIDI files are silent without one"
                 : "The instruments that the project's songs and MIDI files are played with");
  if (!s.font_problem.empty())
  {
    ImGui::SameLine();
    ImGui::TextColored(ImVec4{0.95F, 0.45F, 0.40F, 1.0F}, "will not load");
    ImGui::SetItemTooltip("%s", s.font_problem.c_str());
  }
  if (!ImGui::BeginPopup("##soundfont"))
  {
    return;
  }
  if (ImGui::MenuItem("Choose..."))
  {
    open_file_dialog(app, FileAction::kSoundfont);
  }
  if (ImGui::MenuItem("Load it again", nullptr, false, !path.empty()))
  {
    reload_soundfont(app);
    static_cast<void>(soundfont(app));
  }
  if (ImGui::MenuItem("Stop using it", nullptr, false, !path.empty()))
  {
    set_soundfont(app, {});
  }
  ImGui::SetItemTooltip("Its file stays in the project, and is listed in the Project panel");
  if (ImGui::MenuItem("Remove it from the project...", nullptr, false, !path.empty()))
  {
    request_delete_soundfont(app, path.view());
  }
  ImGui::Separator();
  if (ImGui::MenuItem("Export a small one for the game...", nullptr, false, !path.empty()))
  {
    open_file_dialog(app, FileAction::kExportSoundfont);
  }
  ImGui::SetItemTooltip("Only the instruments that the project's songs, sounds and MIDI files play.\n"
                        "The game keeps all of the soundfont it is given in memory.");
  ImGui::EndPopup();
}

void set_soundfont(App& app, std::string_view stored)
{
  app.project->soundfont.assign(stored);
  app.project_modified = app.project_modified or !app.project_path.empty();
  // Even if it is the one there was, as another file of that name may have been put there
  reload_soundfont(app);
}

void export_soundfont(App& app, const char* path)
{
  if (busy(app))
  {
    report(app, Status::error("another operation is still running"));
    return;
  }
  Path from;
  Path to{path};
  if (
    !project::resolve(app.project->root.view(), app.project->soundfont.view(), from).ok or
    app.project->soundfont.empty())
  {
    report(app, Status::error("the project has no soundfont to take instruments from"));
    return;
  }
  std::error_code ec;
  if (std::filesystem::equivalent(from.c_str(), to.c_str(), ec))
  {
    // Or the rest of it would be gone
    report(app, Status::error("'%s' is the soundfont the project uses: give the small one another name", path));
    return;
  }
  memory::Arena& arena = app.memory.jobs;
  memory::Scope scope{arena};
  audio::FontUse use;
  std::size_t files = 0;
  // One that cannot be read would leave out what it plays, which would only be noticed in the game
  Status status = Status::okay();
  app.sound.files.stale = true;
  refresh_song_files(app);
  for (const Path& file : app.sound.files.paths.first(app.sound.files.count))
  {
    Path absolute;
    status = status.ok ? project::resolve(app.project->root.view(), file.view(), absolute) : status;
    status = status.ok ? audio::load_song(absolute.c_str(), app.sound.beside, app.memory.frame) : status;
    if (status.ok)
    {
      audio::add_use(use, app.sound.beside);
      ++files;
    }
  }
  if (app.song.loaded)
  {
    // As it is now, whether or not that has been saved
    audio::add_use(use, app.song.song);
  }
  each_file(app, project::Folder::kAudio, [&](const Path& file) {
    if (audio::sound_kind(file.view()) != audio::SoundKind::kMidi or !status.ok)
    {
      return;
    }
    memory::Scope midi_scope{arena};
    Path absolute;
    status = project::resolve(app.project->root.view(), file.view(), absolute);
    status = status.ok ? add_midi_use(use, absolute.c_str(), arena) : status;
    files += status.ok ? 1 : 0;
  });
  std::size_t size = 0;
  char* data = nullptr;
  status = status.ok ? file::size(from.c_str(), size) : status;
  if (status.ok and size + 64 > memory::available(arena))
  {
    status =
      Status::error("'%s' is too big to read (%zu MiB); start lvl with more (--memory)", from.c_str(), size >> 20);
  }
  status = status.ok ? file::read(from.c_str(), arena, data, size) : status;
  audio::FontTrim trim;
  status = status.ok ? audio::trim_font(std::as_bytes(std::span{data, size}), use, arena, trim) : status;
  status = status.ok ? file::write(path, trim.file.data(), trim.file.size()) : status;
  report(app, status);
  if (status.ok)
  {
    app.song.message.assign(format<256>(
      "Exported %zu instruments that %zu files play: %.2f MiB, from %.2f%s",
      trim.presets,
      files,
      static_cast<double>(trim.file.size()) / (1 << 20),
      static_cast<double>(size) / (1 << 20),
      trim.missing > 0 ? format<64>(". %zu are not in the soundfont", trim.missing) : ""));
    LVL_LOG_INFO() << app.song.message << " ('" << path << "')";
    app.version.stale = true;
    app.sound.fonts.stale = true;
  }
}

void toggle_song(App& app)
{
  SongWindow& w = app.song;
  audio::Output& out = *app.sound.output;
  if (audio::song_position(out).playing)
  {
    audio::stop_song(out);
    return;
  }
  stop_file(app);
  const sound::Song& song = w.song;
  if (song.one_shot and w.each_in_turn)
  {
    w.variant = (w.variant + 1) % std::max(1, song.variants);
  }
  report(
    app,
    audio::play_song(
      out,
      song,
      needs_soundfont(song) ? soundfont(app) : nullptr,
      w.scene,
      static_cast<double>(w.cursor),
      song.one_shot ? std::clamp(w.variant, 0, std::max(0, song.variants - 1)) : 0));
}

void sync_song(App& app)
{
  const sound::Song& song = app.song.song;
  if (audio::song_position(*app.sound.output).playing)
  {
    report(app, audio::change_song(*app.sound.output, song, needs_soundfont(song) ? soundfont(app) : nullptr));
  }
}

void hear_note(App& app, std::size_t element, int note, int velocity, std::int32_t length)
{
  SoundPlayer& s = app.sound;
  const Status made = audio::make_audition(app.song.song, app.song.scene, element, note, velocity, length, s.beside);
  if (made.ok)
  {
    s.playing.clear();
    report(app, audio::play_beside(*s.output, s.beside, needs_soundfont(s.beside) ? soundfont(app) : nullptr));
  }
}

bool transport_button(App& app)
{
  const bool playing = audio::song_position(*app.sound.output).playing;
  const bool clicked = play_button("##transport", playing);
  ImGui::SetItemTooltip(playing ? "Stop (Space)" : "Play (Space)");
  return clicked;
}

}  // namespace lvl::editor
