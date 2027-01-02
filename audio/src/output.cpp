/**
 * @copyright 2026-present Brian Cairl
 *
 * @file output.cpp
 */

// C++ Standard Library
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <mutex>
#include <new>
#include <utility>

// LVL
#include "lvl/audio/output.hpp"
#include "lvl/audio/song_edit.hpp"
#include "lvl/audio/song_io.hpp"
#include "lvl/core/file.hpp"
#include "lvl/core/logging.hpp"
#include "lvl/sound/device.hpp"
#include "lvl/sound/midi_player.hpp"
#include "lvl/sound/player.hpp"
#include "lvl/sound/recording.hpp"

namespace lvl::audio
{
namespace
{

/// Frames mixed at a time
constexpr std::size_t kChunk = 256;
/// How much of the way from full to silent something goes in one frame: 4 ms, so that stopping it is not a click
constexpr float kFadeStep = 1.0F / (0.004F * static_cast<float>(sound::kSampleRate));
/// Frames of UI with nothing to hear, after which the device is stopped: some 10 s
constexpr std::size_t kRestAfter = 600;

/// Fades something out once it is no longer wanted. It starts at full, as whatever starts does so from silence itself.
struct Fade
{
  bool wanted = false;
  float level = 0.0F;

  [[nodiscard]] bool audible() const { return wanted or level > 0.0F; }
};

/**
 * @brief Plays a song, which can be changed while it does
 *
 * There are two of each part. The device's thread uses <code>songs[song]</code> and <code>players[player]</code>, and
 * only under the lock; the others are the editor's thread's to fill in.
 */
struct SongPlayer
{
  std::array<sound::Song, 2> songs;
  std::array<sound::Player, 2> players;
  std::array<sound::Arena, 2> arenas;
  std::array<bool, 2> open = {};
  std::size_t song = 0;
  std::size_t player = 0;
  Fade fade;
  int variant = 0;
};

/// A recorded file, decoded as it is played out of memory that holds it as it is on disk
struct RecordingPlayer
{
  sound::Recording* recording = nullptr;
  Fade fade;
};

struct MidiFilePlayer
{
  sound::MidiFile midi;
  sound::MidiPlayer player;
  bool open = false;
  Fade fade;
};

}  // namespace

struct Output
{
  OutputMode mode = OutputMode::kManual;
  /// Of everything the device's thread uses
  mutable std::mutex mutex;
  SongPlayer song;
  SongPlayer beside;
  RecordingPlayer recording;
  MidiFilePlayer midi;
  sound::GameSignals signals = sound::default_game_signals();
  bool follow_rules = true;
  float volume = 1.0F;
  std::atomic<float> peak = 0.0F;
  std::array<float, 2 * kChunk> chunk = {};

  /// The bytes of the recording or MIDI file, and what it takes to play it
  memory::Arena file;
  sound::Heap file_heap;

  /// None for kManual
  sound::Device* device = nullptr;
  std::size_t idle_frames = 0;
};

namespace
{

/// Ramps what <code>chunk</code> has by the fade, and adds it to <code>out</code>
void mix(Fade& fade, std::span<const float> chunk, std::span<float> out)
{
  const float target = fade.wanted ? 1.0F : 0.0F;
  for (std::size_t i = 0; i + 1 < out.size(); i += 2)
  {
    if (fade.level != target)
    {
      fade.level =
        (fade.level < target) ? std::min(target, fade.level + kFadeStep) : std::max(target, fade.level - kFadeStep);
    }
    out[i] += fade.level * chunk[i];
    out[i + 1] += fade.level * chunk[i + 1];
  }
}

void render_song(SongPlayer& p, std::span<float> chunk, std::span<float> out)
{
  // The fade first: without one the editor's thread may be opening and closing players
  if (!p.fade.audible() or !p.open[p.player])
  {
    return;
  }
  std::ranges::fill(chunk, 0.0F);
  sound::Player& player = p.players[p.player];
  sound::render(player, chunk);
  mix(p.fade, chunk, out);
  if (sound::finished(player))
  {
    p.fade = {};
  }
}

/// What the device's thread does, holding the lock
void render_locked(Output& o, std::span<float> frames)
{
  std::ranges::fill(frames, 0.0F);
  float peak = o.peak.load(std::memory_order_relaxed);
  while (!frames.empty())
  {
    const auto out = frames.first(std::min(frames.size(), o.chunk.size()));
    const auto chunk = std::span{o.chunk}.first(out.size());
    render_song(o.song, chunk, out);
    render_song(o.beside, chunk, out);
    if (o.midi.fade.audible())
    {
      std::ranges::fill(chunk, 0.0F);
      sound::render(o.midi.player, chunk);
      mix(o.midi.fade, chunk, out);
      if (sound::finished(o.midi.player))
      {
        o.midi.fade = {};
      }
    }
    if (o.recording.fade.audible())
    {
      const std::size_t read = sound::read(*o.recording.recording, chunk, false);
      std::ranges::fill(chunk.subspan(read), 0.0F);
      mix(o.recording.fade, chunk, out);
      if (read < chunk.size())
      {
        o.recording.fade = {};
      }
    }
    for (float& s : out)
    {
      s *= o.volume;
      peak = std::max(peak, std::abs(s));
    }
    frames = frames.subspan(out.size());
  }
  o.peak.store(peak, std::memory_order_relaxed);
}

/// For the device, on its thread
void render_for_device(void* user, std::span<float> frames)
{
  auto& o = *static_cast<Output*>(user);
  const std::lock_guard lock{o.mutex};
  render_locked(o, frames);
}

/// Opens the device if it has not been, and has it run. Without one everything still plays, to nobody.
void wake(Output& o)
{
  o.idle_frames = 0;
  if (o.device == nullptr or sound::is_running(*o.device) or sound::problem(*o.device)[0] != '\0')
  {
    return;
  }
  const bool opening = sound::name(*o.device)[0] == '\0';
  if (!sound::start(*o.device))
  {
    LVL_LOG_WARN() << "No sound: " << sound::problem(*o.device);
  }
  else if (opening)
  {
    LVL_LOG_INFO_FMT("Playing sound on '%s'", sound::name(*o.device));
  }
}

/// Plays <code>song</code> from its start, in place of what <code>p</code> played
Status start(
  Output& o,
  SongPlayer& p,
  const sound::Song& song,
  const sound::Soundfont* font,
  std::size_t scene,
  double tick,
  int variant)
{
  const std::size_t s = 1 - p.song;
  const std::size_t n = 1 - p.player;
  LVL_RETURN_IF_ERROR(to_status(sound::copy(song, p.songs[s])));
  p.arenas[n].used = 0;
  LVL_RETURN_IF_ERROR(to_status(sound::open(p.players[n], p.songs[s], font, p.arenas[n])));
  p.open[n] = true;
  sound::Player& player = p.players[n];
  sound::set_variant(player, variant);
  player.scene = player.queued = scene;
  player.tick = tick;
  // What is tried out beside the song is heard as it is without a game
  if (&p == &o.song)
  {
    player.follow_rules = o.follow_rules;
    sound::set_signals(player, o.signals);
  }
  {
    const std::lock_guard lock{o.mutex};
    p.song = s;
    p.player = n;
    p.variant = variant;
    p.fade = {.wanted = true, .level = 1.0F};
  }
  if (std::exchange(p.open[1 - n], false))
  {
    sound::close(p.players[1 - n]);
  }
  wake(o);
  return Status::okay();
}

/// Lets both of its players go
void close(Output& o, SongPlayer& p)
{
  {
    const std::lock_guard lock{o.mutex};
    p.fade = {};
  }
  for (std::size_t n = 0; n < 2; ++n)
  {
    if (std::exchange(p.open[n], false))
    {
      sound::close(p.players[n]);
    }
  }
}

/// Lets go of the recording or the MIDI file, and of the memory it is in
void close_file(Output& o)
{
  {
    const std::lock_guard lock{o.mutex};
    o.recording.fade = {};
    o.midi.fade = {};
  }
  // Not audible, so the device's thread does not look at either again
  sound::close(o.recording.recording);
  if (std::exchange(o.midi.open, false))
  {
    sound::close(o.midi.player);
  }
  memory::clear(o.file);
}

Status read_file(Output& o, const char* path, std::span<const std::byte>& bytes)
{
  close_file(o);
  std::size_t size = 0;
  LVL_RETURN_IF_ERROR(file::size(path, size));
  // Decoding takes some of it too
  constexpr std::size_t kToPlayIt = std::size_t{2} << 20;
  if (size + kToPlayIt > memory::available(o.file))
  {
    return Status::error(
      "'%s' is %zu MiB, and lvl has %zu MiB to play files in; start it with more (--memory)",
      path,
      size >> 20,
      memory::available(o.file) >> 20);
  }
  char* data = nullptr;
  LVL_RETURN_IF_ERROR(file::read(path, o.file, data, size));
  bytes = std::as_bytes(std::span{data, size});
  return Status::okay();
}

/// Stops what plays beside the song before something else does
void hush(Output& o)
{
  const std::lock_guard lock{o.mutex};
  o.beside.fade.wanted = false;
  o.recording.fade.wanted = false;
  o.midi.fade.wanted = false;
}

}  // namespace

Output* create_output(memory::Arena& arena, OutputMode mode)
{
  LVL_ASSERT_GE(memory::available(arena), kOutputBytes) << "not enough memory to play anything";
  auto* const o = new (memory::allocate<Output>(arena, 1)) Output{};
  o->mode = mode;
  for (SongPlayer* const p : {&o->song, &o->beside})
  {
    for (sound::Song& song : p->songs)
    {
      create_song(song, arena);
    }
  }
  if (mode != OutputMode::kManual)
  {
    sound::Arena block{
      {static_cast<std::byte*>(memory::allocate_bytes(arena, sound::device_bytes(), 64)), sound::device_bytes()}};
    o->device = sound::make_device(
      block,
      mode == OutputMode::kSilent ? sound::DeviceMode::kSilent : sound::DeviceMode::kSystem,
      render_for_device,
      o);
    LVL_ASSERT_NE(o->device, nullptr) << "its size is what device_bytes says";
  }
  // A player is mostly the length of its echoes. The rest is for files, which are as long as they are.
  const std::size_t room = memory::available(arena) - 512;
  const std::size_t each = room / 10;
  for (SongPlayer* const p : {&o->song, &o->beside})
  {
    for (sound::Arena& a : p->arenas)
    {
      a.block = {static_cast<std::byte*>(memory::allocate_bytes(arena, each, 64)), each};
    }
  }
  memory::push(arena, o->file, "sound-files");
  return o;
}

void destroy_output(Output& o)
{
  // Whichever thread it has is gone after this
  if (o.device != nullptr)
  {
    sound::close(*o.device);
  }
  close(o, o.song);
  close(o, o.beside);
  close_file(o);
  o.~Output();
}

const char* device_problem(const Output& o) { return o.device == nullptr ? "" : sound::problem(*o.device); }

void update_output(Output& o)
{
  bool audible = false;
  {
    const std::lock_guard lock{o.mutex};
    audible = o.song.fade.audible() or o.beside.fade.audible() or o.recording.fade.audible() or o.midi.fade.audible();
  }
  o.idle_frames = audible ? 0 : o.idle_frames + 1;
  if (o.device != nullptr and o.idle_frames > kRestAfter)
  {
    // Not under the lock, as this waits for the thread that takes it
    sound::stop(*o.device);
  }
}

void set_volume(Output& o, float volume)
{
  const std::lock_guard lock{o.mutex};
  o.volume = std::clamp(volume, 0.0F, 1.0F);
}

float take_peak(Output& o) { return o.peak.exchange(0.0F, std::memory_order_relaxed); }

void render(Output& o, std::span<float> frames)
{
  const std::lock_guard lock{o.mutex};
  render_locked(o, frames);
}

Status
play_song(Output& o, const sound::Song& song, const sound::Soundfont* font, std::size_t scene, double tick, int variant)
{
  return start(o, o.song, song, font, scene, tick, variant);
}

Status change_song(Output& o, const sound::Song& song, const sound::Soundfont* font)
{
  SongPlayer& p = o.song;
  {
    const std::lock_guard lock{o.mutex};
    if (!p.fade.wanted)
    {
      return Status::okay();
    }
  }
  const std::size_t s = 1 - p.song;
  LVL_RETURN_IF_ERROR(to_status(sound::copy(song, p.songs[s])));
  // Only this thread changes which song is played, so it may be read without the lock
  if (same_shape(p.songs[p.song], song))
  {
    const std::lock_guard lock{o.mutex};
    sound::Player& player = p.players[p.player];
    player.song = &p.songs[s];
    player.bpm = song.bpm;
    player.scene = std::min(player.scene, song.scene_count - 1);
    player.queued = std::min(player.queued, song.scene_count - 1);
    p.song = s;
    return Status::okay();
  }
  const std::size_t n = 1 - p.player;
  p.arenas[n].used = 0;
  if (const sound::Status opened = sound::open(p.players[n], p.songs[s], font, p.arenas[n]); !opened.ok())
  {
    stop_song(o);
    return to_status(opened);
  }
  p.open[n] = true;
  sound::set_variant(p.players[n], p.variant);
  {
    const std::lock_guard lock{o.mutex};
    const sound::Player& from = p.players[p.player];
    sound::Player& to = p.players[n];
    to.tick = from.tick;
    to.scene = std::min(from.scene, song.scene_count - 1);
    to.queued = std::min(from.queued, song.scene_count - 1);
    to.follow_rules = from.follow_rules;
    to.rule = from.rule;
    to.said = from.said;
    to.now = from.now;
    to.may_jump = from.may_jump;
    p.song = s;
    p.player = n;
  }
  if (std::exchange(p.open[1 - n], false))
  {
    sound::close(p.players[1 - n]);
  }
  return Status::okay();
}

void stop_song(Output& o)
{
  const std::lock_guard lock{o.mutex};
  o.song.fade.wanted = false;
}

void seek_song(Output& o, double tick)
{
  const std::lock_guard lock{o.mutex};
  if (o.song.fade.wanted)
  {
    sound::Player& player = o.song.players[o.song.player];
    sound::rewind(player);
    player.tick = std::max(0.0, tick);
  }
}

void queue_scene(Output& o, std::size_t scene)
{
  const std::lock_guard lock{o.mutex};
  if (o.song.fade.wanted and scene < o.song.songs[o.song.song].scene_count)
  {
    sound::queue_scene(o.song.players[o.song.player], scene);
  }
}

void set_game(Output& o, const sound::GameSignals& signals, bool follow_rules)
{
  const std::lock_guard lock{o.mutex};
  o.signals = signals;
  o.follow_rules = follow_rules;
  if (o.song.fade.audible())
  {
    sound::Player& player = o.song.players[o.song.player];
    player.follow_rules = follow_rules;
    sound::set_signals(player, signals);
  }
}

SongPosition song_position(const Output& o)
{
  const std::lock_guard lock{o.mutex};
  if (!o.song.fade.wanted)
  {
    return {};
  }
  const sound::Player& player = o.song.players[o.song.player];
  return {
    .playing = true,
    .tick = player.tick,
    .scene = player.scene,
    .queued = sound::next_scene(player),
    .ruled = player.rule != sound::Player::kNoRule};
}

Status play_beside(Output& o, const sound::Song& song, const sound::Soundfont* font, int variant)
{
  hush(o);
  return start(o, o.beside, song, font, 0, 0.0, variant);
}

Status play_recording(Output& o, const char* path)
{
  hush(o);
  std::span<const std::byte> bytes;
  LVL_RETURN_IF_ERROR(read_file(o, path, bytes));
  o.file_heap = sound::make_heap(rest_of(o.file).block);
  if (const sound::Status opened = sound::open(o.recording.recording, bytes, o.file_heap); !opened.ok())
  {
    memory::clear(o.file);
    return Status::error("'%s' cannot be played: %s", path, opened.message());
  }
  {
    const std::lock_guard lock{o.mutex};
    o.recording.fade = {.wanted = true, .level = 1.0F};
  }
  wake(o);
  return Status::okay();
}

Status play_midi(Output& o, const char* path, const sound::Soundfont& font)
{
  hush(o);
  std::span<const std::byte> bytes;
  LVL_RETURN_IF_ERROR(read_file(o, path, bytes));
  sound::Arena arena = rest_of(o.file);
  sound::Status s = sound::read_midi(o.midi.midi, bytes, arena);
  if (s.ok())
  {
    s = sound::open(o.midi.player, o.midi.midi, font);
  }
  if (!s.ok())
  {
    memory::clear(o.file);
    return Status::error("'%s' cannot be played: %s", path, s.message());
  }
  o.midi.player.loop = false;
  {
    const std::lock_guard lock{o.mutex};
    o.midi.open = true;
    o.midi.fade = {.wanted = true, .level = 1.0F};
  }
  wake(o);
  return Status::okay();
}

void stop_beside(Output& o) { hush(o); }

bool is_playing_beside(const Output& o)
{
  const std::lock_guard lock{o.mutex};
  return o.beside.fade.wanted or o.recording.fade.wanted or o.midi.fade.wanted;
}

void release_beside(Output& o) { close(o, o.beside); }

void release_soundfont(Output& o)
{
  close(o, o.song);
  close(o, o.beside);
  if (o.midi.open)
  {
    close_file(o);
  }
}

}  // namespace lvl::audio
