/**
 * @copyright 2026-present Brian Cairl
 *
 * @file output_test.cpp
 */

// C++ Standard Library
#include <chrono>
#include <thread>

// LVL
#include "fixtures.hpp"
#include "lvl/audio/output.hpp"
#include "lvl/audio/song_edit.hpp"
#include "lvl/audio/song_io.hpp"

using namespace lvl;  // NOLINT
using namespace lvl::audio;  // NOLINT
using sound::ElementType;
using sound::Note;

namespace
{

struct OutputTest : ::testing::Test
{
  explicit OutputTest(OutputMode mode = OutputMode::kManual)
  {
    create_song(song, memory.arena);
    start_song(song, "test", false);
    memory::push(memory.arena, output_memory, std::size_t{40} << 20, "output");
    out = create_output(output_memory, mode);
    roll = sound::find_element(song, song.elements[0].name.view());
    // As plain a tone as there is, so that its pitch can be measured
    const Note note{0, 1920, 69, 127};
    EXPECT_TRUE(sound::set_notes(song, 0, roll, {&note, 1}, 1920).ok());
    song.elements[1].params[sound::oscillator::kShape] = 0.0F;
    song.elements[1].params[sound::oscillator::kDetune] = 0.0F;
    song.elements[1].params[sound::oscillator::kSustain] = 1.0F;
  }
  ~OutputTest() override
  {
    if (font.font != nullptr)
    {
      release_soundfont(*out);
      sound::unload(font);
    }
    destroy_output(*out);
  }

  [[nodiscard]] std::vector<float> hear(std::size_t frames) const
  {
    std::vector<float> sound(2 * frames);
    render(*out, sound);
    return sound;
  }

  void load_font()
  {
    font_memory.resize(std::size_t{8} << 20);
    heap = sound::make_heap(font_memory);
    ASSERT_TRUE(sound::load(font, font_file, heap).ok());
  }

  test::ArenaFixture memory{std::size_t{48} << 20};
  memory::Arena output_memory;
  Output* out = nullptr;
  sound::Song song;
  std::size_t roll = 0;
  const std::vector<std::byte> font_file = test::make_font({{0, 0}});
  std::vector<std::byte> font_memory;
  sound::Heap heap;
  sound::Soundfont font;
};

TEST_F(OutputTest, IsSilentUntilSomethingPlays)
{
  EXPECT_EQ(test::peak(hear(1000)), 0.0F);
  EXPECT_FALSE(song_position(*out).playing);
  EXPECT_FALSE(is_playing_beside(*out));
}

TEST_F(OutputTest, PlaysASongFromWhereItIsTold)
{
  ASSERT_TRUE(play_song(*out, song, nullptr, 0, 0.0).ok);
  const auto sound = hear(22050);
  EXPECT_GT(test::peak(sound), 0.05F);
  EXPECT_NEAR(test::frequency(sound), 440.0, 2.0);
  // Half a second at two beats a second
  EXPECT_TRUE(song_position(*out).playing);
  EXPECT_NEAR(song_position(*out).tick, 480.0, 2.0);
  EXPECT_GT(take_peak(*out), 0.05F);
  EXPECT_EQ(take_peak(*out), 0.0F);

  seek_song(*out, 960.0);
  EXPECT_NEAR(song_position(*out).tick, 960.0, 0.1);
  set_volume(*out, 0.0F);
  EXPECT_EQ(test::peak(hear(4410)), 0.0F);
}

TEST_F(OutputTest, StopsWithoutAClick)
{
  ASSERT_TRUE(play_song(*out, song, nullptr, 0, 0.0).ok);
  static_cast<void>(hear(10000));
  stop_song(*out);
  EXPECT_FALSE(song_position(*out).playing);
  const auto after = hear(2000);
  float step = 0.0F;
  for (std::size_t i = 2; i < after.size(); i += 2)
  {
    step = std::max(step, std::abs(after[i] - after[i - 2]));
  }
  EXPECT_LT(step, 0.1F);
  EXPECT_GT(test::peak(after), 0.0F);
  EXPECT_EQ(test::peak(hear(1000)), 0.0F);
}

TEST_F(OutputTest, GoesOnWithASongThatIsChanged)
{
  ASSERT_TRUE(play_song(*out, song, nullptr, 0, 0.0).ok);
  static_cast<void>(hear(11025));
  const double before = song_position(*out).tick;

  // Its notes: the same player goes on
  const Note higher[] = {{0, 240, 69, 127}, {240, 1680, 81, 127}};
  ASSERT_TRUE(sound::set_notes(song, 0, roll, higher, 1920).ok());
  ASSERT_TRUE(change_song(*out, song, nullptr).ok);
  EXPECT_EQ(song_position(*out).tick, before);
  static_cast<void>(hear(11025));
  EXPECT_NEAR(song_position(*out).tick, 480.0, 2.0);

  // An element more: another player, in the same place
  sound::add_element(song, ElementType::kReverb);
  ASSERT_TRUE(change_song(*out, song, nullptr).ok);
  EXPECT_NEAR(song_position(*out).tick, 480.0, 2.0);
  static_cast<void>(hear(2 * 44100 - 22050));
  // Round again to the second of them
  static_cast<void>(hear(16000));
  EXPECT_NEAR(test::frequency(hear(11025)), 880.0, 4.0);
}

TEST_F(OutputTest, ChangingASongThatIsNotPlayedPlaysNothing)
{
  ASSERT_TRUE(change_song(*out, song, nullptr).ok);
  EXPECT_FALSE(song_position(*out).playing);
  EXPECT_EQ(test::peak(hear(4410)), 0.0F);
}

TEST_F(OutputTest, TakesScenesAwayFromUnderItself)
{
  const std::size_t like = 0;
  ASSERT_TRUE(sound::add_scene(song, "B", &like).ok());
  ASSERT_TRUE(play_song(*out, song, nullptr, 1, 0.0).ok);
  static_cast<void>(hear(4410));
  queue_scene(*out, 0);
  EXPECT_EQ(song_position(*out).scene, 1U);
  EXPECT_EQ(song_position(*out).queued, 0U);
  queue_scene(*out, 1);
  sound::remove_scene(song, 1);
  ASSERT_TRUE(change_song(*out, song, nullptr).ok);
  EXPECT_EQ(song_position(*out).scene, 0U);
  static_cast<void>(hear(100000));
}

TEST_F(OutputTest, HasTheSongGoByWhatItIsToldOfAGame)
{
  // Another scene an octave up while there is danger, and nothing at all while it rains
  const std::size_t like = 0;
  ASSERT_TRUE(sound::add_scene(song, "B", &like).ok());
  const Note higher{0, 1920, 81, 127};
  ASSERT_TRUE(sound::set_notes(song, 1, roll, {&higher, 1}, 1920).ok());
  ASSERT_TRUE(sound::add_scene_rule(song, {.signal = sound::GameSignal::kDanger, .scene = 1}).ok());
  ASSERT_TRUE(sound::set_modulation(
                song,
                {.signal = sound::GameSignal::kRain,
                 .element = 1,
                 .param = static_cast<std::uint8_t>(sound::oscillator::kGain),
                 .from = 0.6F,
                 .to = 0.0F})
                .ok());
  auto signals = sound::default_game_signals();
  const auto set = [&](sound::GameSignal signal, float value, bool follow_rules = true) {
    signals[static_cast<std::size_t>(signal)] = value;
    set_game(*out, signals, follow_rules);
  };
  constexpr std::size_t kBar = 2 * 44100;

  // Told before it is played, it begins that way
  set(sound::GameSignal::kDanger, 1.0F);
  ASSERT_TRUE(play_song(*out, song, nullptr, 0, 0.0).ok);
  EXPECT_NEAR(test::frequency(hear(kBar / 4)), 880.0, 4.0);
  EXPECT_TRUE(song_position(*out).ruled);
  EXPECT_EQ(song_position(*out).scene, 1U);

  // Or while it plays, and it goes on from there with another player
  set(sound::GameSignal::kDanger, 0.0F);
  EXPECT_EQ(song_position(*out).queued, 0U);
  EXPECT_EQ(song_position(*out).scene, 1U);
  sound::add_element(song, ElementType::kReverb);
  ASSERT_TRUE(change_song(*out, song, nullptr).ok);
  static_cast<void>(hear(kBar));
  EXPECT_FALSE(song_position(*out).ruled);
  EXPECT_EQ(song_position(*out).scene, 0U);
  EXPECT_NEAR(test::frequency(hear(kBar / 4)), 440.0, 2.0);

  set(sound::GameSignal::kRain, 1.0F);
  static_cast<void>(hear(kBar));
  EXPECT_LT(test::peak(hear(kBar)), 0.001F);
  // What is tried out beside it is not in the game
  sound::Song beside;
  create_song(beside, memory.arena);
  ASSERT_TRUE(sound::copy(song, beside).ok());
  stop_song(*out);
  ASSERT_TRUE(play_beside(*out, beside, nullptr).ok);
  EXPECT_GT(test::peak(hear(kBar / 4)), 0.05F);
  stop_beside(*out);

  // The rules can be left out of it
  set(sound::GameSignal::kDanger, 1.0F, false);
  ASSERT_TRUE(play_song(*out, song, nullptr, 0, 0.0).ok);
  static_cast<void>(hear(2 * kBar));
  EXPECT_EQ(song_position(*out).scene, 0U);
  EXPECT_FALSE(song_position(*out).ruled);
}

TEST_F(OutputTest, GoesOnWritingNotesInASceneThatARuleChose)
{
  // As when it is built in the window: a lane that writes its notes, and a copy of the scene
  const std::size_t walk = add_lane(song, ElementType::kRandomWalk, ElementType::kOscillator);
  ASSERT_NE(walk, sound::kNoElement);
  song.parts[0][roll].muted = true;
  const std::size_t like = 0;
  ASSERT_TRUE(sound::add_scene(song, "B", &like).ok());
  ASSERT_TRUE(sound::add_scene_rule(song, {.signal = sound::GameSignal::kDanger, .scene = 1}).ok());
  constexpr std::size_t kBar = 2 * 44100;
  auto signals = sound::default_game_signals();
  ASSERT_TRUE(play_song(*out, song, nullptr, 0, 0.0).ok);
  EXPECT_GT(test::peak(hear(kBar)), 0.02F);
  signals[static_cast<std::size_t>(sound::GameSignal::kDanger)] = 1.0F;
  set_game(*out, signals, true);
  static_cast<void>(hear(kBar));
  for (int bar = 0; bar < 6; ++bar)
  {
    EXPECT_GT(test::peak(hear(kBar)), 0.02F) << "in bar " << bar << " of the scene";
  }
  EXPECT_EQ(song_position(*out).scene, 1U);
}

TEST_F(OutputTest, PlaysASoundBesideTheSongUntilItHasRungOut)
{
  sound::Song sound;
  create_song(sound, memory.arena);
  ASSERT_TRUE(make_audition(song, 0, roll, 81, 100, 240, sound).ok);
  ASSERT_TRUE(play_beside(*out, sound, nullptr).ok);
  EXPECT_TRUE(is_playing_beside(*out));
  EXPECT_NEAR(test::frequency(hear(8000)), 880.0, 8.0);
  static_cast<void>(hear(88200));
  EXPECT_FALSE(is_playing_beside(*out));

  // Both at once
  ASSERT_TRUE(play_song(*out, song, nullptr, 0, 0.0).ok);
  ASSERT_TRUE(play_beside(*out, sound, nullptr).ok);
  static_cast<void>(hear(1000));
  stop_beside(*out);
  EXPECT_TRUE(song_position(*out).playing);
  EXPECT_FALSE(is_playing_beside(*out));
}

TEST_F(OutputTest, PlaysRecordings)
{
  // At another rate than the output's
  const std::string wav = test::write_file("tone.wav", test::make_wav(500.0, 22050, 22050));
  Status s = play_recording(*out, wav.c_str());
  ASSERT_TRUE(s.ok) << s.message;
  const auto sound = hear(22050);
  EXPECT_NEAR(test::frequency(sound), 500.0, 2.0);
  EXPECT_NEAR(test::peak(sound), 16000.0 / 32768.0, 0.02);
  static_cast<void>(hear(30000));
  EXPECT_FALSE(is_playing_beside(*out));

  // An Ogg file, and again: the memory that one takes is the next one's
  for (int i = 0; i < 20; ++i)
  {
    s = play_recording(*out, "audio/test/data/sine.ogg");
    ASSERT_TRUE(s.ok) << s.message;
    EXPECT_GT(test::peak(hear(2000)), 0.1F);
  }
}

TEST_F(OutputTest, SaysWhatItCannotPlay)
{
  EXPECT_FALSE(play_recording(*out, "nowhere.ogg").ok);
  const std::string junk = test::write_file("junk.ogg", test::Bytes(5000, std::byte{7}));
  EXPECT_FALSE(play_recording(*out, junk.c_str()).ok);
  const std::string big = test::write_file("big.wav", test::Bytes(std::size_t{50} << 20));
  const Status s = play_recording(*out, big.c_str());
  EXPECT_FALSE(s.ok);
  EXPECT_NE(s.message.view().find("--memory"), std::string_view::npos) << s.message;
  EXPECT_FALSE(is_playing_beside(*out));
  EXPECT_EQ(test::peak(hear(1000)), 0.0F);
}

TEST_F(OutputTest, PlaysMidiFilesWithTheSoundfont)
{
  load_font();
  const std::string path = test::write_file("tone.mid", test::make_midi());
  const Status s = play_midi(*out, path.c_str(), font);
  ASSERT_TRUE(s.ok) << s.message;
  EXPECT_NEAR(test::frequency(hear(11025)), 441.0, 3.0);
  EXPECT_FALSE(play_midi(*out, "audio/test/data/sine.ogg", font).ok);
}

TEST_F(OutputTest, LetsGoOfASoundfontThatIsBeingPlayed)
{
  load_font();
  add_lane(song, ElementType::kPianoRoll, ElementType::kSoundfont);
  ASSERT_TRUE(play_song(*out, song, &font, 0, 0.0).ok);
  static_cast<void>(hear(1000));
  song.elements[1].params[sound::oscillator::kGain] = 0.1F;
  sound::add_element(song, ElementType::kDelay);
  ASSERT_TRUE(change_song(*out, song, &font).ok);
  release_soundfont(*out);
  sound::unload(font);
  // All that was taken of its memory is given back
  EXPECT_EQ(heap.used, 0U);
  EXPECT_EQ(test::peak(hear(1000)), 0.0F);
  ASSERT_TRUE(play_song(*out, song, nullptr, 0, 0.0).ok);
  EXPECT_GT(test::peak(hear(10000)), 0.0F);
}

/// With a thread that takes sound as a device does, for the thread sanitizer to look at
struct ThreadedOutputTest : OutputTest
{
  ThreadedOutputTest() : OutputTest{OutputMode::kSilent} {}
};

TEST_F(ThreadedOutputTest, IsChangedWhileItPlays)
{
  load_font();
  const std::string wav = test::write_file("tone.wav", test::make_wav(500.0, 22050, 2205));
  add_lane(song, ElementType::kPianoRoll, ElementType::kSoundfont);
  sound::Song note;
  create_song(note, memory.arena);
  ASSERT_TRUE(play_song(*out, song, &font, 0, 0.0).ok);
  ASSERT_STREQ(device_problem(*out), "");
  const auto wait = [] { std::this_thread::sleep_for(std::chrono::milliseconds{2}); };
  for (int i = 0; i < 200; ++i)
  {
    song.elements[1].params[sound::oscillator::kGain] = static_cast<float>(i % 10) / 10.0F;
    const Note n{0, 1920, static_cast<std::uint8_t>(40 + i % 40), 100};
    ASSERT_TRUE(sound::set_notes(song, 0, roll, {&n, 1}, 1920).ok());
    if (i % 10 == 0)
    {
      const std::size_t e = sound::find_element(song, "delay");
      e == sound::kNoElement ? static_cast<void>(sound::add_element(song, ElementType::kDelay))
                             : sound::remove_element(song, e);
    }
    ASSERT_TRUE(change_song(*out, song, &font).ok);
    if (i % 7 == 0)
    {
      ASSERT_TRUE(make_audition(song, 0, roll, 60, 100, 100, note).ok);
      ASSERT_TRUE(play_beside(*out, note, &font).ok);
    }
    if (i % 23 == 0)
    {
      ASSERT_TRUE(play_recording(*out, wav.c_str()).ok);
    }
    if (i % 50 == 0)
    {
      seek_song(*out, 480.0);
    }
    update_output(*out);
    wait();
  }
  EXPECT_GT(song_position(*out).tick, 480.0);
  EXPECT_GT(take_peak(*out), 0.0F);
  stop_song(*out);
  // Nothing for long enough that the device rests, and then something again
  stop_beside(*out);
  std::this_thread::sleep_for(std::chrono::milliseconds{100});
  for (int i = 0; i < 700; ++i)
  {
    update_output(*out);
  }
  ASSERT_TRUE(play_song(*out, song, &font, 0, 0.0).ok);
  std::this_thread::sleep_for(std::chrono::milliseconds{200});
  EXPECT_GT(song_position(*out).tick, 0.0);
}

}  // namespace
