/**
 * @copyright 2026-present Brian Cairl
 *
 * @file songs.cpp
 *
 * The Songs window, where the project's music and sounds are written: the open one as a document (its file, its undo
 * steps and what may replace it), and the window around the piano roll and the instrument graph.
 *
 * A song and a sound are the same thing, but that a sound plays once, so there is one window for both. Neither is in
 * the manifest: what plays one names its file, as it would a recording.
 */

// C++ Standard Library
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>

// Dear ImGui
#include <imgui.h>
#include <imgui_internal.h>

// LVL
#include "lvl/audio/song_edit.hpp"
#include "lvl/audio/song_io.hpp"
#include "lvl/core/file.hpp"
#include "lvl/core/logging.hpp"
#include "lvl/sound/player.hpp"
#include "songs.hpp"

namespace lvl::editor
{
namespace
{

using sound::ElementType;
using sound::kNoElement;
using sound::Song;

constexpr ImVec4 kWarning{0.95F, 0.75F, 0.35F, 1.0F};
constexpr ImVec4 kProblem{0.95F, 0.45F, 0.40F, 1.0F};
/// As many ways of hearing a sound as the game renders
constexpr int kMaxVariants = 8;

/// Points what is selected at something that is there
void check_selection(App& app)
{
  SongWindow& w = app.song;
  w.scene = std::min(w.scene, w.song.scene_count - 1);
  w.element = std::min(w.element, w.song.element_count);
  if (w.notes >= w.song.element_count or !plays_notes(w.song.elements[w.notes]))
  {
    w.notes = kNoElement;
    for (std::size_t e = 0; e < w.song.element_count and w.notes == kNoElement; ++e)
    {
      w.notes = plays_notes(w.song.elements[e]) ? e : kNoElement;
    }
  }
}

/// Makes whatever is in <code>app.song.song</code> the open song
void begin_song(App& app, std::string_view path, bool saved)
{
  SongWindow& w = app.song;
  audio::stop_song(*app.sound.output);
  w.loaded = true;
  w.path.assign(path);
  audio::reset(w.history, w.song, saved);
  w.changed = false;
  w.scene = 0;
  w.element = 0;
  w.notes = kNoElement;
  w.pick.reset();
  w.cursor = 0;
  w.variant = 0;
  w.roll.drag = RollDrag::kNone;
  w.graph.wiring = w.graph.moving = kNoElement;
  w.message.clear();
  check_selection(app);
  if (w.notes != kNoElement)
  {
    w.element = w.notes;
  }
  show_clip(app);
  w.show_notes = true;
}

/// Makes one undo step of what has been changed since the last
void commit_song(App& app)
{
  SongWindow& w = app.song;
  if (w.changed)
  {
    audio::commit(w.history, w.song, w.change.c_str());
    w.changed = false;
  }
}

/// After undoing or redoing
void song_restored(App& app)
{
  app.song.pick.reset();
  check_selection(app);
  sync_song(app);
}

void undo_song(App& app)
{
  commit_song(app);
  if (audio::undo(app.song.history, app.song.song))
  {
    song_restored(app);
  }
}

void redo_song(App& app)
{
  commit_song(app);
  if (audio::redo(app.song.history, app.song.song))
  {
    song_restored(app);
  }
}

/// The path with the ending that says which of the two it is, as the game goes by that
Status with_suffix(std::string_view path, bool one_shot, Path& out)
{
  for (const std::string_view suffix : {audio::kSongSuffix, audio::kSoundSuffix, std::string_view{".json"}})
  {
    if (path.size() > suffix.size() and path.ends_with(suffix))
    {
      path.remove_suffix(suffix.size());
      break;
    }
  }
  const std::string_view suffix = one_shot ? audio::kSoundSuffix : audio::kSongSuffix;
  if (path.size() + suffix.size() > Path::kMaxLength)
  {
    return Status::error("'%.*s' is too long a path", static_cast<int>(path.size()), path.data());
  }
  out = format<Path::capacity()>(
    "%.*s%.*s", static_cast<int>(path.size()), path.data(), static_cast<int>(suffix.size()), suffix.data());
  return Status::okay();
}

void import_midi_song(App& app, const char* path)
{
  SongWindow& w = app.song;
  // Into the other one first, so that a file that is none leaves the open song alone
  Song& into = app.sound.beside;
  audio::stop_beside(*app.sound.output);
  sound::MidiImport kept;
  if (busy(app))
  {
    report(app, Status::error("another operation is still running"));
    return;
  }
  if (const Status s = audio::import_midi(path, into, app.memory.jobs, kept); !s.ok)
  {
    report(app, s);
    return;
  }
  static_cast<void>(sound::copy(into, w.song));
  Name name;
  name.assign(project::stem(project::file_name(std::string_view{path})).substr(0, Name::kMaxLength));
  w.song.name = name.view().substr(0, sound::Name::kCapacity);
  audio::arrange(w.song);
  begin_song(app, {}, false);
  FixedString<160> left_out;
  const auto say = [&left_out](std::size_t n, const char* what) {
    if (n > 0)
    {
      left_out = format<160>("%s%s%zu %s", left_out.c_str(), left_out.empty() ? "" : ", ", n, what);
    }
  };
  say(kept.tempo_changes, "tempo changes");
  say(kept.pitch_bends, "pitch bends");
  say(kept.controls, "volume, pan, pedal or program changes");
  say(kept.lanes, "channels that were too many");
  w.message.assign(format<256>(
    "%zu notes%s%s. The MIDI file itself can be used where a song can.",
    kept.notes,
    left_out.empty() ? "" : ". A song has no place for its ",
    left_out.c_str()));
  LVL_LOG_INFO() << "Made a song of '" << path << "': " << w.message;
}

/// Does what was asked for, whatever that does to the open song
void perform_request(App& app)
{
  SongWindow& w = app.song;
  const SongRequest request = std::exchange(w.request, SongRequest::kNone);
  const Path path = std::exchange(w.requested, Path{});
  switch (request)
  {
  case SongRequest::kNone:
    break;
  case SongRequest::kNewSong:
  case SongRequest::kNewSound: {
    const bool one_shot = request == SongRequest::kNewSound;
    audio::start_song(w.song, one_shot ? "new sound" : "new song", one_shot);
    // Nothing would be lost with it yet
    begin_song(app, {}, true);
    break;
  }
  case SongRequest::kOpen: {
    Song& into = app.sound.beside;
    audio::stop_beside(*app.sound.output);
    if (const Status s = audio::load_song(path.c_str(), into, app.memory.frame); !s.ok)
    {
      report(app, s);
      return;
    }
    static_cast<void>(sound::copy(into, w.song));
    begin_song(app, path.view(), true);
    LVL_LOG_INFO() << "Opened '" << path << "'";
    break;
  }
  case SongRequest::kImportMidi:
    import_midi_song(app, path.c_str());
    break;
  case SongRequest::kClose:
    audio::stop_song(*app.sound.output);
    w.loaded = false;
    w.changed = false;
    w.path.clear();
    w.message.clear();
    break;
  }
}

// -------------------------------------------------------------------------------------------------
// The window's parts
// -------------------------------------------------------------------------------------------------

/// The row that says which song is open, and opens another
void song_row(App& app)
{
  SongWindow& w = app.song;
  if (ImGui::Button("New"))
  {
    ImGui::OpenPopup("##new");
  }
  if (ImGui::BeginPopup("##new"))
  {
    if (ImGui::MenuItem("Song"))
    {
      request_song(app, SongRequest::kNewSong);
    }
    ImGui::SetItemTooltip("Goes on for as long as it is wanted: for a region's tracks and for weather");
    if (ImGui::MenuItem("Sound"))
    {
      request_song(app, SongRequest::kNewSound);
    }
    ImGui::SetItemTooltip("Plays once: for what materials sound like");
    ImGui::Separator();
    if (ImGui::MenuItem("Song from a MIDI file..."))
    {
      open_file_dialog(app, FileAction::kImportMidi);
    }
    ImGui::EndPopup();
  }
  ImGui::SameLine();
  if (ImGui::Button("Open"))
  {
    app.sound.files.stale = true;
    ImGui::OpenPopup("##open");
  }
  if (ImGui::BeginPopup("##open"))
  {
    refresh_song_files(app);
    for (const Path& file : app.sound.files.paths.first(app.sound.files.count))
    {
      Path absolute;
      if (!project::resolve(app.project->root.view(), file.view(), absolute).ok)
      {
        continue;
      }
      if (ImGui::MenuItem(file.c_str(), nullptr, w.loaded and w.path == absolute))
      {
        request_song(app, SongRequest::kOpen, absolute.view());
      }
    }
    if (app.sound.files.count == 0)
    {
      ImGui::TextDisabled("The project has no songs or sounds yet.");
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Another file..."))
    {
      open_file_dialog(app, FileAction::kOpenSong);
    }
    ImGui::EndPopup();
  }
  ImGui::SameLine();
  ImGui::BeginDisabled(!w.loaded);
  if (ImGui::Button("Save"))
  {
    static_cast<void>(save_song(app));
  }
  ImGui::SetItemTooltip("Ctrl+S, while this window has the focus");
  ImGui::SameLine();
  if (ImGui::Button("Save as..."))
  {
    open_file_dialog(app, FileAction::kSaveSong);
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  soundfont_field(app);
  ImGui::SameLine();
  info_button(
    "about",
    "Music and sounds, made here and played by the game as they are heard here.\n\n"
    "A song goes on for as long as it is wanted, and goes where a background track does: a region's tracks, or what a "
    "weather effect sounds like. A sound plays once, and goes where a sample does: what a material sounds like. Both "
    "can be chosen there with the arrow beside the file's name, and heard with the triangle.\n\n"
    "Either is made of elements that are wired together. Some play notes (a piano roll, a sequencer, drums), some turn "
    "notes into sound (an oscillator, a soundfont instrument), some change it (delay, reverb), and a speaker is where "
    "it is heard. \"Notes\" is what they play, and \"Wiring\" is what goes to what.\n\n"
    "Scenes are other notes for the same elements, for the song to change between. While it plays, choosing a scene "
    "goes on to it at the next bar.\n\n"
    "Ctrl+Z and Ctrl+Y undo and redo in the song while this window has the focus.");
  if (!w.loaded)
  {
    return;
  }
  ImGui::SameLine();
  const std::string_view file = w.path.empty() ? std::string_view{"not saved yet"} : project::file_name(w.path.view());
  ImGui::TextDisabled("%.*s%s", static_cast<int>(file.size()), file.data(), song_modified(app) ? " *" : "");
  if (!w.path.empty())
  {
    ImGui::SetItemTooltip("%s", w.path.c_str());
  }
}

void key_fields(App& app)
{
  Song& song = app.song.song;
  ImGui::SetNextItemWidth(50.0F);
  if (ImGui::BeginCombo("##root", sound::kPitchNames[song.key.root % 12U]))
  {
    for (std::size_t i = 0; i < sound::kPitchNames.size(); ++i)
    {
      if (ImGui::Selectable(sound::kPitchNames[i], song.key.root == i))
      {
        song.key.root = static_cast<std::uint8_t>(i);
        song_changed(app, "Key");
      }
    }
    ImGui::EndCombo();
  }
  ImGui::SetItemTooltip("The key: what a sequencer's rows are, and which rows of a piano roll are lit");
  ImGui::SameLine(0.0F, 2.0F);
  ImGui::SetNextItemWidth(100.0F);
  if (ImGui::BeginCombo("##scale", sound::kScaleNames[static_cast<std::size_t>(song.key.scale)]))
  {
    for (std::size_t i = 0; i < sound::kScaleNames.size(); ++i)
    {
      if (ImGui::Selectable(sound::kScaleNames[i], static_cast<std::size_t>(song.key.scale) == i))
      {
        song.key.scale = static_cast<sound::Scale>(i);
        song_changed(app, "Scale");
      }
    }
    ImGui::EndCombo();
  }
}

/// What only a sound has: when it ends, and how it differs each time
void sound_fields(App& app)
{
  SongWindow& w = app.song;
  Song& song = w.song;
  float beats = static_cast<float>(song.length) / sound::kTicksPerBeat;
  ImGui::SetNextItemWidth(80.0F);
  if (ImGui::DragFloat("Beats", &beats, 0.05F, 0.05F, 64.0F, "%.2f", ImGuiSliderFlags_AlwaysClamp))
  {
    song.length = std::max(1, static_cast<std::int32_t>(std::lround(beats * sound::kTicksPerBeat)));
    song_changed(app, "Length");
  }
  ImGui::SetItemTooltip("It plays for this long, and ends when that has rung out");
  ImGui::SameLine();
  ImGui::SetNextItemWidth(70.0F);
  int variants = song.variants;
  if (ImGui::SliderInt("Variants", &variants, 1, kMaxVariants, "%d", ImGuiSliderFlags_AlwaysClamp))
  {
    song.variants = variants;
    song_changed(app, "Variants");
  }
  ImGui::SetItemTooltip("How many of it the game has, so that hearing it again is not hearing the same");
  ImGui::BeginDisabled(song.variants < 2);
  ImGui::SameLine();
  ImGui::SetNextItemWidth(70.0F);
  if (ImGui::SliderFloat("Pitch +-", &song.vary_pitch, 0.0F, 12.0F, "%.2f", ImGuiSliderFlags_AlwaysClamp))
  {
    song_changed(app, "Vary pitch");
  }
  ImGui::SetItemTooltip("How far the variants are from each other, in semitones");
  ImGui::SameLine();
  ImGui::SetNextItemWidth(70.0F);
  if (ImGui::SliderFloat("Level +-", &song.vary_level, 0.0F, 1.0F, "%.2f", ImGuiSliderFlags_AlwaysClamp))
  {
    song_changed(app, "Vary level");
  }
  ImGui::SameLine();
  ImGui::SetNextItemWidth(90.0F);
  const char* const heard = w.each_in_turn ? "in turn" : format<16>("only %d", w.variant + 1);
  if (ImGui::BeginCombo("Hear", heard))
  {
    if (ImGui::Selectable("in turn", w.each_in_turn))
    {
      w.each_in_turn = true;
    }
    for (int i = 0; i < song.variants; ++i)
    {
      if (ImGui::Selectable(format<16>("only %d", i + 1), !w.each_in_turn and w.variant == i))
      {
        w.each_in_turn = false;
        w.variant = i;
      }
    }
    ImGui::EndCombo();
  }
  ImGui::EndDisabled();
}

/// Playing it, and what is so of all of it
void transport_row(App& app)
{
  SongWindow& w = app.song;
  Song& song = w.song;
  if (transport_button(app))
  {
    toggle_song(app);
  }
  const audio::SongPosition at = audio::song_position(*app.sound.output);
  const double beat = (at.playing ? at.tick : static_cast<double>(w.cursor)) / sound::kTicksPerBeat;
  const int bars = std::max(1, song.beats_per_bar);
  ImGui::SameLine();
  ImGui::AlignTextToFramePadding();
  ImGui::Text("%3d.%d", static_cast<int>(beat) / bars + 1, static_cast<int>(beat) % bars + 1);
  ImGui::SetItemTooltip("Bar and beat. Click the ruler of a piano roll to play from there.");
  ImGui::SameLine();
  ImGui::SetNextItemWidth(130.0F);
  if (ImGui::InputText("##name", w.name.data, sound::Name::kCapacity + 1))
  {
    song.name = w.name.view();
    song_changed(app, "Name");
  }
  if (!ImGui::IsItemActive())
  {
    w.name.assign(song.name.view());
  }
  ImGui::SetItemTooltip("Its name. The first time it is saved, its file is named after it.");
  ImGui::SameLine();
  ImGui::SetNextItemWidth(70.0F);
  if (ImGui::DragFloat("BPM", &song.bpm, 0.5F, 20.0F, 300.0F, "%.1f", ImGuiSliderFlags_AlwaysClamp))
  {
    song_changed(app, "Tempo");
  }
  ImGui::SameLine();
  ImGui::SetNextItemWidth(40.0F);
  if (ImGui::DragInt("in a bar", &song.beats_per_bar, 0.05F, 1, 16, "%d", ImGuiSliderFlags_AlwaysClamp))
  {
    song_changed(app, "Beats in a bar");
  }
  ImGui::SameLine();
  key_fields(app);
  ImGui::SameLine();
  ImGui::SetNextItemWidth(80.0F);
  if (ImGui::SliderFloat("##volume", &app.sound.volume, 0.0F, 1.0F, "vol %.2f", ImGuiSliderFlags_AlwaysClamp))
  {
    audio::set_volume(*app.sound.output, app.sound.volume);
  }
  ImGui::SetItemTooltip("How loud the editor is. It is no part of the song.");
  ImGui::SameLine();
  // Past 1 it is cut off, which is heard as a crackle
  const bool clipped = app.sound.peak > app.sound.volume * 1.0F;
  ImGui::PushStyleColor(ImGuiCol_PlotHistogram, clipped ? kProblem : ImVec4{0.45F, 0.75F, 0.50F, 1.0F});
  ImGui::ProgressBar(std::min(1.0F, app.sound.peak), ImVec2{60.0F, ImGui::GetFrameHeight()}, "");
  ImGui::PopStyleColor();
  ImGui::SetItemTooltip("How loud it is. Red is too loud: the loudest of it is cut off.");
  if (song.one_shot)
  {
    sound_fields(app);
  }
  if (const char* const problem = audio::device_problem(*app.sound.output); problem[0] != '\0')
  {
    ImGui::TextColored(kProblem, "Nothing can be heard: %s", problem);
  }
}

void scene_row(App& app)
{
  SongWindow& w = app.song;
  Song& song = w.song;
  const audio::SongPosition at = audio::song_position(*app.sound.output);
  // Not the number of scenes, or one that is added below would be the one to go
  std::size_t gone = kNoElement;
  ImGui::PushID("scenes");
  ImGui::AlignTextToFramePadding();
  ImGui::TextDisabled("Scene");
  for (std::size_t s = 0; s < song.scene_count; ++s)
  {
    ImGui::PushID(static_cast<int>(s));
    ImGui::SameLine();
    const bool selected = s == w.scene;
    if (selected)
    {
      ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
    }
    const char* const mark = !at.playing ? ""
<<<<<<< HEAD
      : s == at.scene                    ? (at.ruled ? " (playing by a rule)" : " (playing)")
=======
      : s == at.scene                    ? " (playing)"
>>>>>>> origin/main
      : s == at.queued and s != at.scene ? " (next)"
                                         : "";
    if (ImGui::Button(format<96>("%s%s###scene", song.scenes[s].c_str(), mark)))
    {
      if (w.scene != s)
      {
        w.pick.reset();
      }
      w.scene = s;
      audio::queue_scene(*app.sound.output, s);
    }
    if (selected)
    {
      ImGui::PopStyleColor();
    }
<<<<<<< HEAD
    if (at.playing and at.ruled)
    {
      ImGui::SetItemTooltip("One of the song's rules says which scene plays, whichever is shown.\nSee the Game tab.");
    }
=======
>>>>>>> origin/main
    if (ImGui::BeginPopupContextItem())
    {
      static Name name;
      if (ImGui::IsWindowAppearing())
      {
        name.assign(song.scenes[s].view());
      }
      ImGui::SetNextItemWidth(140.0F);
      const bool entered =
        ImGui::InputText("##rename", name.data, sound::Name::kCapacity + 1, ImGuiInputTextFlags_EnterReturnsTrue);
      ImGui::SameLine();
      if (ImGui::Button("Rename") or entered)
      {
        const Status renamed = audio::rename_scene(song, s, name.view());
        report(app, renamed);
        if (renamed.ok)
        {
          song_changed(app, "Rename scene");
        }
        ImGui::CloseCurrentPopup();
      }
      if (ImGui::MenuItem("Delete", nullptr, false, song.scene_count > 1))
      {
        gone = s;
      }
      ImGui::EndPopup();
    }
    ImGui::PopID();
  }
  ImGui::SameLine();
  ImGui::BeginDisabled(song.scene_count >= sound::kMaxScenes);
  if (ImGui::Button("+"))
  {
    // After the letters, which is what scenes are usually called
    FixedString<16> name = "B";
    for (int i = 2; sound::find_scene(song, name.view()) < song.scene_count; ++i)
    {
      name = (i < 26) ? format<16>("%c", 'A' + i) : format<16>("S%d", i);
    }
    const std::size_t like = w.scene;
    const sound::Status added = sound::add_scene(song, name.view(), &like);
    report(app, audio::to_status(added));
    if (added.ok())
    {
      w.scene = song.scene_count - 1;
      song_changed(app, "Add scene");
      audio::queue_scene(*app.sound.output, w.scene);
    }
  }
  ImGui::SetItemTooltip("Another scene, which starts as a copy of this one");
  ImGui::EndDisabled();
  ImGui::PopID();
  if (gone != kNoElement)
  {
    sound::remove_scene(song, gone);
    w.pick.reset();
    check_selection(app);
    song_changed(app, "Delete scene");
  }
}

void add_menu(App& app)
{
  SongWindow& w = app.song;
  struct Lane
  {
    const char* label;
    ElementType source;
    ElementType instrument;
  };
  constexpr std::array kLanes{
    Lane{"Piano roll and oscillator", ElementType::kPianoRoll, ElementType::kOscillator},
    Lane{"Piano roll and soundfont", ElementType::kPianoRoll, ElementType::kSoundfont},
    Lane{"Sequencer and oscillator", ElementType::kSequencer, ElementType::kOscillator},
    Lane{"Sequencer and soundfont", ElementType::kSequencer, ElementType::kSoundfont},
<<<<<<< HEAD
    Lane{"Drums", ElementType::kDrums, ElementType::kOscillator},
    Lane{"Random walk and oscillator", ElementType::kRandomWalk, ElementType::kOscillator},
    Lane{"Random walk and soundfont", ElementType::kRandomWalk, ElementType::kSoundfont},
    Lane{"Euclidean rhythm and oscillator", ElementType::kEuclidean, ElementType::kOscillator},
    Lane{"Euclidean rhythm and soundfont", ElementType::kEuclidean, ElementType::kSoundfont},
    Lane{"Drone and oscillator", ElementType::kDrone, ElementType::kOscillator},
    Lane{"Drone and soundfont", ElementType::kDrone, ElementType::kSoundfont}};
  for (const Lane& lane : kLanes)
  {
    if (lane.source == ElementType::kRandomWalk and lane.instrument == ElementType::kOscillator)
    {
      ImGui::Separator();
      ImGui::TextDisabled("Writes its own notes, in the song's key");
    }
=======
    Lane{"Drums", ElementType::kDrums, ElementType::kOscillator}};
  for (const Lane& lane : kLanes)
  {
>>>>>>> origin/main
    if (ImGui::MenuItem(lane.label))
    {
      const std::size_t added = audio::add_lane(w.song, lane.source, lane.instrument);
      if (added == kNoElement)
      {
        report(app, Status::error("a song has room for %zu elements", sound::kMaxElements));
        return;
      }
      song_changed(app, "Add lane");
      select_element(app, added);
      show_clip(app);
    }
  }
  ImGui::Separator();
  ImGui::TextDisabled("By itself, not wired to anything");
  for (std::size_t t = 0; t < static_cast<std::size_t>(ElementType::_kN); ++t)
  {
    const auto type = static_cast<ElementType>(t);
    ImGui::PushID("one");
    if (ImGui::MenuItem(sound::describe(type).label))
    {
      const std::size_t added = sound::add_element(w.song, type);
      if (added == kNoElement)
      {
        report(app, Status::error("a song has room for %zu elements", sound::kMaxElements));
      }
      else
      {
        // In the middle of what is seen of the canvas, more or less
        w.song.elements[added].x = w.graph.x + 200.0F;
        w.song.elements[added].y = w.graph.y + 120.0F;
        song_changed(app, "Add element");
        select_element(app, added);
        w.show_wires = true;
      }
    }
    ImGui::PopID();
  }
}

void element_list(App& app)
{
  SongWindow& w = app.song;
  Song& song = w.song;
  if (ImGui::Button("Add..."))
  {
    ImGui::OpenPopup("##add");
  }
  if (ImGui::BeginPopup("##add"))
  {
    add_menu(app);
    ImGui::EndPopup();
  }
  ImGui::SameLine();
  ImGui::TextDisabled("%zu of %zu", song.element_count, sound::kMaxElements);
  std::size_t gone = kNoElement;
  ImGui::PushID("elements");
  for (std::size_t e = 0; e < song.element_count; ++e)
  {
    ImGui::PushID(static_cast<int>(e));
    const sound::Element& element = song.elements[e];
    if (ImGui::SmallButton("x##delete"))
    {
      gone = e;
    }
    ImGui::SetItemTooltip("Delete it. Ctrl+Z brings it back.");
    ImGui::SameLine();
    // Muting is the scene's, so that a scene can leave an instrument out
    bool on = !song.parts[w.scene][e].muted;
    if (ImGui::Checkbox("##on", &on))
    {
      song.parts[w.scene][e].muted = !on;
      song_changed(app, on ? "Unmute" : "Mute");
    }
    ImGui::SetItemTooltip("Whether it is heard in this scene");
    ImGui::SameLine();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float h = ImGui::GetFrameHeight();
    ImGui::GetWindowDrawList()->AddRectFilled(
      ImVec2{at.x, at.y + 3.0F}, ImVec2{at.x + 5.0F, at.y + h - 3.0F}, element_color(element.type));
    ImGui::Dummy(ImVec2{5.0F, h});
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    const bool heard = audio::is_heard(song, e);
    if (!heard)
    {
      ImGui::PushStyleColor(ImGuiCol_Text, kWarning);
    }
    if (ImGui::Selectable(element.name.c_str(), w.element == e))
    {
      select_element(app, e);
    }
    if (!heard)
    {
      ImGui::PopStyleColor();
      ImGui::SetItemTooltip("It is not heard, as nothing leads from it to a speaker (Wiring)");
    }
    ImGui::PopID();
  }
  ImGui::PopID();
  if (gone != kNoElement)
  {
    delete_element(app, gone);
  }
}

/// What a parameter is, for whoever has not met it under this name
[[nodiscard]] const char* param_help(ElementType type, std::size_t param)
{
  switch (type)
  {
  case ElementType::kSequencer: {
    constexpr std::array kHelp{
      "Steps in a beat",
      "The octave its lowest row is in",
      "How much of a step a note lasts for",
      "Steps before it starts over",
      "How hard its notes are struck"};
    return kHelp[param];
  }
  case ElementType::kPianoRoll: {
    constexpr std::array kHelp{"Semitones up or down", "How hard its notes are struck, against what each says"};
    return kHelp[param];
  }
<<<<<<< HEAD
  case ElementType::kRandomWalk: {
    constexpr std::array kHelp{
      "Beats from one note to the next",
      "The octave that the lowest of its notes are in",
      "How many notes of the key it wanders over",
      "How many of those it goes up or down at most from one note to the next",
      "How likely it is to play each time, rather than leave a gap",
      "How much of the time until the next a note lasts for",
      "How hard its notes are struck",
      "Notes after which it plays the same ones over again. 0 is never.",
      "Another number is another tune. The same is always the same one."};
    return kHelp[param];
  }
  case ElementType::kEuclidean: {
    constexpr std::array kHelp{
      "Steps in a beat",
      "Steps before it starts over",
      "How many of those play, as evenly apart as can be",
      "Steps later that the first of them is",
      "The octave of its note",
      "Which note of the key it is, from the root up",
      "How much of a step a note lasts for",
      "How hard its notes are struck"};
    return kHelp[param];
  }
  case ElementType::kDrone: {
    constexpr std::array kHelp{
      "Beats before it plays its notes again, or others",
      "The octave of the lowest of them",
      "How many it holds at once",
      "How many notes of the key they are apart",
      "How many notes of the key the lowest of them may be above the root, each time another. 0 is always the root.",
      "How hard its notes are struck",
      "Another number is another way for it to drift"};
    return kHelp[param];
  }
  case ElementType::kArpeggiator: {
    constexpr std::array kHelp{
      "Notes in a beat",
      "The order it goes through what it is given",
      "Over how many octaves it repeats that",
      "How much of the time until the next a note lasts for",
      "How hard its notes are struck, against those it is given",
      "Another number is another order, where it is random"};
    return kHelp[param];
  }
=======
>>>>>>> origin/main
  case ElementType::kDrums: {
    constexpr std::array kHelp{
      "Steps in a beat", "Higher or lower", "Longer or shorter", "How loud", "Steps before it starts over"};
    return kHelp[param];
  }
  case ElementType::kOscillator: {
    constexpr std::array kHelp{
      "The wave it makes, from soft to harsh",
      "Seconds until a note is at its loudest",
      "Seconds it takes to fall from there to where it is held",
      "How loud it is while a note is held",
      "Seconds it rings on for once let go",
      "How bright it is: the highs above this are taken away",
      "Two of it, this far apart, which sounds wider",
      "Semitones a note starts away from where it ends up",
      "Seconds it takes to get there",
      "Left or right",
      "How loud"};
    return kHelp[param];
  }
  case ElementType::kSoundfont: {
    constexpr std::array kHelp{"Which set of instruments", "Which of them", "Left or right", "How loud"};
    return kHelp[param];
  }
  case ElementType::kDelay: {
    constexpr std::array kHelp{
      "Beats until the echo", "How much of each echo is echoed again", "How much of it is echo"};
    return kHelp[param];
  }
  case ElementType::kReverb: {
    constexpr std::array kHelp{"How big the room is", "How much its walls soften", "How much of it is the room"};
    return kHelp[param];
  }
  case ElementType::kSpeaker: {
    constexpr std::array kHelp{"Left or right", "How loud"};
    return kHelp[param];
  }
  case ElementType::_kN:
    break;
  }
  return "";
}

/// Chooses an instrument by its name; true if another was
bool preset_combo(App& app, sound::Element& element)
{
  const sound::Soundfont* const font = soundfont(app);
  auto& bank = element.params[sound::soundfont::kBank];
  auto& program = element.params[sound::soundfont::kProgram];
  if (font == nullptr)
  {
    ImGui::TextColored(
      kWarning, "Silent: %s", app.project->soundfont.empty() ? "no soundfont yet" : "see the soundfont");
    return false;
  }
  const char* const name = sound::preset_name(*font, static_cast<int>(bank), static_cast<int>(program));
  const bool missing = name[0] == '\0';
  if (missing)
  {
    ImGui::PushStyleColor(ImGuiCol_Text, kWarning);
  }
  ImGui::SetNextItemWidth(-FLT_MIN);
  const bool open =
    ImGui::BeginCombo("##preset", missing ? "(not in the soundfont)" : name, ImGuiComboFlags_HeightLarge);
  if (missing)
  {
    ImGui::PopStyleColor();
  }
  if (!open)
  {
    return false;
  }
  bool changed = false;
  for (int b = 0; b <= sound::kDrumBank; ++b)
  {
    bool any = false;
    for (int p = 0; p < 128; ++p)
    {
      const char* const other = sound::preset_name(*font, b, p);
      if (other[0] == '\0')
      {
        continue;
      }
      if (!any)
      {
        ImGui::SeparatorText((b == sound::kDrumBank) ? "Drum kits" : format<32>("Bank %d", b));
        any = true;
      }
      ImGui::PushID(b * 128 + p);
      const bool selected = b == static_cast<int>(bank) and p == static_cast<int>(program);
      if (ImGui::Selectable(format<96>("%3d  %s", p, other), selected))
      {
        bank = static_cast<float>(b);
        program = static_cast<float>(p);
        changed = true;
      }
      if (selected and ImGui::IsWindowAppearing())
      {
        ImGui::SetScrollHereY();
      }
      ImGui::PopID();
    }
  }
  ImGui::EndCombo();
  return changed;
}

/// Everything there is to set of the selected element
void element_fields(App& app)
{
  SongWindow& w = app.song;
  Song& song = w.song;
  if (w.element >= song.element_count)
  {
    ImGui::TextDisabled("Select an element.");
    return;
  }
  sound::Element& element = song.elements[w.element];
  const sound::ElementDesc& desc = sound::describe(element.type);
  ImGui::PushID(static_cast<int>(w.element));
  static Name name;
  ImGui::SetNextItemWidth(-FLT_MIN);
  ImGui::InputText("##element-name", name.data, sound::Name::kCapacity + 1);
  if (ImGui::IsItemDeactivatedAfterEdit())
  {
    const Status renamed = audio::rename_element(song, w.element, name.view());
    report(app, renamed);
    if (renamed.ok)
    {
      song_changed(app, "Rename element");
    }
  }
  if (!ImGui::IsItemActive())
  {
    name.assign(element.name.view());
  }
  ImGui::TextDisabled("%s", desc.label);
  if (element.type == ElementType::kOscillator and !audio::has_input(song, w.element))
  {
    ImGui::TextColored(kWarning, "With nothing wired to it, it drones.");
  }
<<<<<<< HEAD
  if (element.type == ElementType::kArpeggiator and !audio::has_input(song, w.element))
  {
    ImGui::TextColored(kWarning, "Silent: it plays the notes that are wired to it.");
  }
  const float width = (ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight()) * 0.6F;
=======
  const float width = ImGui::GetContentRegionAvail().x * 0.6F;
>>>>>>> origin/main
  for (std::size_t i = 0; i < desc.params.size(); ++i)
  {
    const sound::ParamDesc& param = desc.params[i];
    float& value = element.params[i];
    if (element.type == ElementType::kSoundfont and i == sound::soundfont::kBank)
    {
      if (preset_combo(app, element))
      {
        song_changed(app, "Instrument");
        hear_note(app, w.element, 60, 100, sound::kTicksPerBeat);
      }
    }
<<<<<<< HEAD
    const FixedString<32> label = param_label(element.type, i);
    ImGui::PushID(static_cast<int>(i));
    const bool follows = follow_button(app, w.element, i);
    ImGui::SameLine(0.0F, 2.0F);
    ImGui::SetNextItemWidth(width);
    if (follows)
    {
      // What it comes to as things are, which is not for its slider to say
      const sound::Modulation& m = *sound::find_modulation(song, w.element, i);
      float now = std::lerp(m.from, m.to, w.signals[static_cast<std::size_t>(m.signal)]);
      ImGui::BeginDisabled();
      param_slider(label.c_str(), param, now);
      ImGui::EndDisabled();
      ImGui::SetItemTooltip("%s\nIt follows %s: press \"~\".", param_help(element.type, i), describe(m.signal).label);
      ImGui::PopID();
      continue;
    }
=======
    FixedString<32> label{std::string_view{param.name}};
    std::ranges::replace(label.data, '_', ' ');
    ImGui::PushID(static_cast<int>(i));
    ImGui::SetNextItemWidth(width);
>>>>>>> origin/main
    bool changed = false;
    if (element.type == ElementType::kOscillator and i == sound::oscillator::kShape)
    {
      int shape = static_cast<int>(value);
      changed = ImGui::Combo(label.c_str(), &shape, "Sine\0Triangle\0Saw\0Square\0Noise\0");
      value = static_cast<float>(shape);
    }
<<<<<<< HEAD
    else if (element.type == ElementType::kArpeggiator and i == sound::arpeggiator::kOrder)
    {
      int order = static_cast<int>(value);
      changed = ImGui::Combo(label.c_str(), &order, "Up\0Down\0Up and down\0Random\0");
      value = static_cast<float>(order);
    }
    else
    {
      changed = param_slider(label.c_str(), param, value);
=======
    else if (param.step == 1.0F)
    {
      int whole = static_cast<int>(value);
      changed = ImGui::SliderInt(
        label.c_str(),
        &whole,
        static_cast<int>(param.min),
        static_cast<int>(param.max),
        "%d",
        ImGuiSliderFlags_AlwaysClamp);
      value = static_cast<float>(whole);
    }
    else
    {
      // Times are worth more care near nothing
      const bool time = param.min > 0.0F and param.max / param.min > 100.0F;
      changed = ImGui::SliderFloat(
        label.c_str(),
        &value,
        param.min,
        param.max,
        time ? "%.3f" : "%.2f",
        ImGuiSliderFlags_AlwaysClamp | (time ? ImGuiSliderFlags_Logarithmic : ImGuiSliderFlags_None));
>>>>>>> origin/main
    }
    if (ImGui::IsItemClicked(ImGuiMouseButton_Right))
    {
      value = param.init;
      changed = true;
    }
    ImGui::SetItemTooltip("%s\nRight-click: back to %g", param_help(element.type, i), static_cast<double>(param.init));
    if (changed)
    {
      song_changed(app, format<48>("%s", label.c_str()));
    }
    ImGui::PopID();
  }
  ImGui::PopID();
}

}  // namespace

// -------------------------------------------------------------------------------------------------
// The document
// -------------------------------------------------------------------------------------------------

bool plays_notes(const sound::Element& element)
{
  return element.type == ElementType::kPianoRoll or sound::describe(element.type).rows > 0;
}

ImU32 element_color(ElementType type)
{
  switch (sound::describe(type).output)
  {
  case sound::SignalKind::kNotes:
    return IM_COL32(110, 170, 240, 255);
  case sound::SignalKind::kAudio:
    return (sound::describe(type).input == sound::SignalKind::kAudio) ? IM_COL32(190, 140, 230, 255)
                                                                      : IM_COL32(120, 200, 130, 255);
  case sound::SignalKind::kNone:
    break;
  }
  return IM_COL32(230, 180, 90, 255);
}

bool song_modified(const App& app)
{
  const SongWindow& w = app.song;
  return w.loaded and (w.changed or w.history.modified());
}

void song_changed(App& app, const char* what)
{
  app.song.changed = true;
  app.song.change.assign(what);
  sync_song(app);
}

void select_element(App& app, std::size_t element)
{
  SongWindow& w = app.song;
  w.element = element;
  if (element < w.song.element_count and plays_notes(w.song.elements[element]) and w.notes != element)
  {
    w.notes = element;
    w.pick.reset();
    show_clip(app);
  }
}

void delete_element(App& app, std::size_t element)
{
  SongWindow& w = app.song;
  sound::remove_element(w.song, element);
  const auto after = [element](std::size_t& e) { e -= (e != kNoElement and e > element) ? 1 : 0; };
  if (w.notes == element)
  {
    w.notes = kNoElement;
    w.pick.reset();
  }
  after(w.element);
  after(w.notes);
  w.graph.wiring = w.graph.moving = kNoElement;
  check_selection(app);
  song_changed(app, "Delete element");
}

Status song_file(const App& app, Path& out)
{
  const Song& song = app.song.song;
  const project::Folder folder = song.one_shot ? project::Folder::kSounds : project::Folder::kSongs;
  const std::string_view suffix = song.one_shot ? audio::kSoundSuffix : audio::kSongSuffix;
  // The first name that is free, as another of that name is not to be written over without being asked about
  for (int i = 1; i < 1000; ++i)
  {
    const FixedString<96> name =
      (i == 1) ? format<96>("%s", song.name.c_str()) : format<96>("%s-%d", song.name.c_str(), i);
    Path absolute;
    LVL_RETURN_IF_ERROR(project::project_file(folder, name.view(), suffix, out));
    LVL_RETURN_IF_ERROR(project::resolve(app.project->root.view(), out.view(), absolute));
    if (!file::exists(absolute.c_str()))
    {
      return Status::okay();
    }
  }
  return Status::error("the project has too many called '%s'", song.name.c_str());
}

bool song_has_place(const App& app)
{
  return !app.song.path.empty() or (!app.project_path.empty() and !app.project->root.empty());
}

bool save_song(App& app)
{
  SongWindow& w = app.song;
  if (!w.loaded)
  {
    return true;
  }
  if (!w.path.empty())
  {
    return save_song_as(app, w.path.view());
  }
  if (!song_has_place(app))
  {
    open_file_dialog(app, FileAction::kSaveSong);
    return false;
  }
  Path relative;
  Path absolute;
  Status s = song_file(app, relative);
  s = s.ok ? project::resolve(app.project->root.view(), relative.view(), absolute) : s;
  if (!s.ok)
  {
    report(app, s);
    return false;
  }
  return save_song_as(app, absolute.view());
}

bool save_song_as(App& app, std::string_view path)
{
  SongWindow& w = app.song;
  commit_song(app);
  Path file;
  Status s = with_suffix(path, w.song.one_shot, file);
  if (s.ok)
  {
    // A project from before there were songs has no folder for them
    std::error_code ec;
    if (const std::string_view folder = project::parent_path(file.view()); !folder.empty())
    {
      std::filesystem::create_directories(std::filesystem::path{folder}, ec);
    }
    s = audio::save_song(file.c_str(), w.song);
  }
  report(app, s);
  if (!s.ok)
  {
    return false;
  }
  w.path = file;
  audio::mark_saved(w.history);
  app.sound.files.stale = true;
  app.version.stale = true;
  LVL_LOG_INFO() << "Saved '" << file << "'";
  return true;
}

void request_song(App& app, SongRequest request, std::string_view path)
{
  SongWindow& w = app.song;
  w.open = w.open or request != SongRequest::kClose;
  if (request == SongRequest::kOpen and w.loaded and w.path == path)
  {
    // It is open, with whatever has been done to it since
    ImGui::SetWindowFocus("Songs");
    return;
  }
  w.request = request;
  w.requested.assign(path);
  if (!song_modified(app))
  {
    perform_request(app);
  }
}

void song_saved(App& app)
{
  if (app.song.request != SongRequest::kNone)
  {
    perform_request(app);
  }
}

void song_prompt(App& app)
{
  SongWindow& w = app.song;
  // While a file is being chosen for it, that is what is being asked
  if (w.request == SongRequest::kNone or file_dialog_open())
  {
    return;
  }
  if (!ImGui::IsPopupOpen("Unsaved song"))
  {
    ImGui::OpenPopup("Unsaved song");
  }
  if (!ImGui::BeginPopupModal("Unsaved song", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
  {
    return;
  }
  ImGui::Text("The %s '%s' has unsaved changes.", w.song.one_shot ? "sound" : "song", w.song.name.c_str());
  ImGui::TextUnformatted("Save them first?");
  ImGui::Spacing();
  if (ImGui::Button("Save") or ImGui::IsKeyPressed(ImGuiKey_Enter))
  {
    ImGui::CloseCurrentPopup();
    if (save_song(app))
    {
      perform_request(app);
    }
  }
  ImGui::SameLine();
  if (ImGui::Button("Discard"))
  {
    ImGui::CloseCurrentPopup();
    perform_request(app);
  }
  ImGui::SameLine();
  if (ImGui::Button("Cancel") or ImGui::IsKeyPressed(ImGuiKey_Escape))
  {
    ImGui::CloseCurrentPopup();
    w.request = SongRequest::kNone;
  }
  ImGui::EndPopup();
}

void reread_song(App& app)
{
  SongWindow& w = app.song;
  if (!w.loaded or w.path.empty())
  {
    return;
  }
  const Path path = w.path;
  w.request = SongRequest::kClose;
  perform_request(app);
  if (file::exists(path.c_str()))
  {
    w.request = SongRequest::kOpen;
    w.requested = path;
    perform_request(app);
  }
}

bool song_shortcuts(App& app)
{
  SongWindow& w = app.song;
  if (!w.focused or !w.loaded)
  {
    return false;
  }
  const ImGuiIO& io = ImGui::GetIO();
  if (io.KeyCtrl and ImGui::IsKeyPressed(ImGuiKey_Z))
  {
    io.KeyShift ? redo_song(app) : undo_song(app);
  }
  else if (io.KeyCtrl and ImGui::IsKeyPressed(ImGuiKey_Y))
  {
    redo_song(app);
  }
  else if (io.KeyCtrl and ImGui::IsKeyPressed(ImGuiKey_S))
  {
    io.KeyShift ? open_file_dialog(app, FileAction::kSaveSong) : static_cast<void>(save_song(app));
  }
  else if (ImGui::IsKeyPressed(ImGuiKey_Space, false))
  {
    toggle_song(app);
  }
  else
  {
    static_cast<void>(notes_shortcuts(app));
  }
  // The level's keys are for when it is the level that is looked at, but for opening and making another
  return !(io.KeyCtrl and (ImGui::IsKeyPressed(ImGuiKey_O) or ImGui::IsKeyPressed(ImGuiKey_N)));
}

void songs_window(App& app)
{
  SongWindow& w = app.song;
  // A step is all that is done before the mouse, or the keyboard, is let go
  if (w.changed and !ImGui::IsAnyItemActive() and w.roll.drag == RollDrag::kNone)
  {
    commit_song(app);
  }
  w.focused = false;
  w.notes_shown = false;
<<<<<<< HEAD
  w.game_shown = false;
=======
>>>>>>> origin/main
  if (!w.open)
  {
    return;
  }
  ImGui::SetNextWindowSize(ImVec2{1120.0F, 680.0F}, ImGuiCond_FirstUseEver);
  // Its keys are its own: Space plays, and the arrows move notes
  if (!ImGui::Begin("Songs", &w.open, ImGuiWindowFlags_NoNavInputs))
  {
    ImGui::End();
    return;
  }
  if (skip_while_busy(app))
  {
    return;
  }
  w.focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
  song_row(app);
  if (!w.message.empty())
  {
    ImGui::TextDisabled("%s", w.message.c_str());
    ImGui::SameLine();
    if (ImGui::SmallButton("x##message"))
    {
      w.message.clear();
    }
  }
  if (!w.loaded)
  {
    ImGui::Separator();
    ImGui::TextDisabled("Nothing is open. Make a song or a sound, or open one.");
    ImGui::End();
    return;
  }
  check_selection(app);
  transport_row(app);
  scene_row(app);
  ImGui::Separator();

  if (ImGui::BeginChild("##elements", ImVec2{240.0F, 0.0F}, ImGuiChildFlags_ResizeX, ImGuiWindowFlags_NoNavInputs))
  {
    if (ImGui::BeginChild(
          "##list",
          ImVec2{0.0F, ImGui::GetContentRegionAvail().y * 0.4F},
          ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeY,
          ImGuiWindowFlags_NoNavInputs))
    {
      element_list(app);
    }
    ImGui::EndChild();
    if (ImGui::BeginChild("##fields", ImVec2{0.0F, 0.0F}, ImGuiChildFlags_Borders, ImGuiWindowFlags_NoNavInputs))
    {
      element_fields(app);
    }
    ImGui::EndChild();
  }
  ImGui::EndChild();
  ImGui::SameLine();
  if (ImGui::BeginChild("##views", ImVec2{0.0F, 0.0F}, ImGuiChildFlags_None, ImGuiWindowFlags_NoNavInputs))
  {
    if (ImGui::BeginTabBar("##tabs"))
    {
      const auto flags = [](bool& front) {
        return std::exchange(front, false) ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
      };
      const bool wires = w.show_wires;
      if (ImGui::BeginTabItem("Notes", nullptr, wires ? ImGuiTabItemFlags_None : flags(w.show_notes)))
      {
        notes_view(app);
        ImGui::EndTabItem();
      }
      if (ImGui::BeginTabItem("Wiring", nullptr, flags(w.show_wires)))
      {
        song_graph(app);
        ImGui::EndTabItem();
      }
<<<<<<< HEAD
      if (ImGui::BeginTabItem("Game", nullptr, flags(w.show_game)))
      {
        song_game(app);
        ImGui::EndTabItem();
      }
=======
>>>>>>> origin/main
      ImGui::EndTabBar();
    }
  }
  ImGui::EndChild();
  ImGui::End();
}

}  // namespace lvl::editor
