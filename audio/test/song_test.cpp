/**
 * @copyright 2026-present Brian Cairl
 *
 * @file song_test.cpp
 */

// C++ Standard Library
#include <algorithm>
#include <memory>

// LVL
#include "fixtures.hpp"
#include "lvl/audio/history.hpp"
#include "lvl/audio/notes.hpp"
#include "lvl/audio/song_edit.hpp"
#include "lvl/audio/song_io.hpp"
#include "lvl/core/json.hpp"

using namespace lvl;  // NOLINT
using namespace lvl::audio;  // NOLINT
using sound::ElementType;
using sound::Note;

namespace
{

struct SongTest : ::testing::Test
{
  SongTest()
  {
    create_song(song, memory.arena);
    create_song(other, memory.arena);
    start_song(song, "test", false);
    roll = element();
  }

  /// A clip with these, the first <code>picked</code> of them picked
  void set(std::vector<Note> notes, std::size_t picked)
  {
    ASSERT_TRUE(sound::set_notes(song, 0, clip().element, notes, 4 * 1920).ok());
    pick.reset();
    for (std::size_t i = 0; i < picked; ++i)
    {
      pick.set(i);
    }
  }
  [[nodiscard]] ClipRef clip() const { return {0, element()}; }
  [[nodiscard]] std::size_t element() const
  {
    for (std::size_t e = 0; e < song.element_count; ++e)
    {
      if (song.elements[e].type == ElementType::kPianoRoll)
      {
        return e;
      }
    }
    return sound::kNoElement;
  }
  template <typename Fn> void edit(Fn fn)
  {
    lvl::memory::Scope scope{scratch.arena};
    const auto notes = read_notes(song, clip(), pick, scratch.arena);
    const Status s = write_notes(song, clip(), fn(notes), pick, scratch.arena);
    ASSERT_TRUE(s.ok) << s.message;
  }
  [[nodiscard]] std::vector<Note> notes() const
  {
    const auto n = sound::notes_of(song, 0, element());
    return {n.begin(), n.end()};
  }

  test::ArenaFixture memory{std::size_t{16} << 20};
  test::ArenaFixture scratch{std::size_t{16} << 20};
  test::ArenaFixture json_memory{std::size_t{24} << 20};
  json::Installation json{json_memory.arena};
  sound::Song song;
  sound::Song other;
  std::size_t roll = 0;
  NotePick pick;
};

TEST(SoundKind, IsWhatTheFileIsCalled)
{
  EXPECT_EQ(sound_kind("assets/audio/a.ogg"), SoundKind::kRecording);
  EXPECT_EQ(sound_kind("a.WAV"), SoundKind::kRecording);
  EXPECT_EQ(sound_kind("a.mid"), SoundKind::kMidi);
  EXPECT_EQ(sound_kind("songs/a.song.json"), SoundKind::kSong);
  EXPECT_EQ(sound_kind("sounds/a.sound.json"), SoundKind::kSound);
  EXPECT_EQ(sound_kind("a.json"), SoundKind::kSong);
  EXPECT_EQ(sound_kind("a.png"), SoundKind::kNone);
  EXPECT_EQ(sound_kind(""), SoundKind::kNone);
}

TEST_F(SongTest, StartsWithSomethingToWriteNotesFor)
{
  ASSERT_EQ(song.element_count, 3U);
  EXPECT_EQ(song.wire_count, 2U);
  EXPECT_TRUE(is_heard(song, element()));
  EXPECT_EQ(song.note_count, 0U);
}

TEST_F(SongTest, KeepsEverythingInItsFile)
{
  set({{0, 480, 60, 100}, {480, 240, 64, 90}}, 0);
  song.one_shot = true;
  song.variants = 3;
  ASSERT_TRUE(sound::add_scene(song, "B").ok());
  const std::string path = ::testing::TempDir() + "kept.sound.json";
  Status s = save_song(path.c_str(), song);
  ASSERT_TRUE(s.ok) << s.message;
  s = load_song(path.c_str(), other, scratch.arena);
  ASSERT_TRUE(s.ok) << s.message;
  EXPECT_EQ(other.name, song.name);
  EXPECT_EQ(other.variants, 3);
  EXPECT_EQ(other.scene_count, 2U);
  EXPECT_TRUE(std::ranges::equal(other.all_wires(), song.all_wires()));
  const auto a = sound::notes_of(song, 0, element());
  const auto b = sound::notes_of(other, 0, element());
  EXPECT_TRUE(std::ranges::equal(a, b));
  EXPECT_EQ(scratch.arena.utilized, 0U);
}

TEST_F(SongTest, SaysWhatIsWrongWithAFile)
{
  const std::string path = test::write_file("bad.song.json", test::Bytes(10, std::byte{'x'}));
  Status s = load_song(path.c_str(), other, scratch.arena);
  EXPECT_FALSE(s.ok);
  EXPECT_NE(s.message.view().find("bad.song.json"), std::string_view::npos) << s.message;
  s = load_song("nowhere.song.json", other, scratch.arena);
  EXPECT_FALSE(s.ok);
  EXPECT_EQ(other.element_count, 0U);
}

// What check_json_room goes by: running out of it aborts, so what is asked for has to be more than is used
TEST_F(SongTest, AsksForEnoughMemoryForAsManyNotesAsThereCanBe)
{
  std::vector<Note> many;
  for (std::size_t i = 0; i < kMaxSongNotes; ++i)
  {
    many.push_back({static_cast<std::int32_t>(1000000 + 480 * i), 240, static_cast<std::uint8_t>(i % 128), 100});
  }
  ASSERT_TRUE(sound::set_notes(song, 0, element(), many, sound::kMaxTicks).ok());
  const std::string path = ::testing::TempDir() + "long.song.json";
  json_memory.arena.peak = 0;
  Status s = save_song(path.c_str(), song);
  ASSERT_TRUE(s.ok) << s.message;
  EXPECT_LT(json_memory.arena.peak, kMaxSongNotes * 1024 + (1U << 20));
  std::size_t size = 0;
  ASSERT_TRUE(file::size(path.c_str(), size).ok);
  json_memory.arena.peak = 0;
  s = load_song(path.c_str(), other, scratch.arena);
  ASSERT_TRUE(s.ok) << s.message;
  EXPECT_LT(json_memory.arena.peak, size * 16 + (1U << 20));
  EXPECT_EQ(other.note_count, kMaxSongNotes);
}

TEST_F(SongTest, ReportsTooLittleMemoryInsteadOfRunningOut)
{
  set(std::vector<Note>(2000), 0);
  const std::string path = ::testing::TempDir() + "small.song.json";
  ASSERT_TRUE(save_song(path.c_str(), song).ok);
  test::ArenaFixture little{std::size_t{256} << 10};
  json::uninstall();
  {
    const json::Installation small{little.arena};
    EXPECT_FALSE(load_song(path.c_str(), other, scratch.arena).ok);
    EXPECT_FALSE(save_song(path.c_str(), song).ok);
  }
  json::install(json_memory.arena);
}

TEST_F(SongTest, MakesASongOfAMidiFile)
{
  const std::string path = test::write_file("a.mid", test::make_midi());
  sound::MidiImport report;
  const Status s = import_midi(path.c_str(), song, scratch.arena, report);
  ASSERT_TRUE(s.ok) << s.message;
  EXPECT_EQ(report.notes, 1U);
  ASSERT_EQ(notes().size(), 1U);
  EXPECT_EQ(notes()[0].pitch, 69);
  EXPECT_EQ(notes()[0].length, 480);
}

TEST_F(SongTest, UndoesAndRedoes)
{
  History h;
  create(h, memory.arena, std::size_t{1} << 20);
  reset(h, song, true);
  EXPECT_FALSE(h.can_undo());
  EXPECT_FALSE(h.modified());

  set({{0, 480, 60, 100}}, 0);
  commit(h, song, "Draw note");
  song.bpm = 90.0F;
  commit(h, song, "Tempo");
  EXPECT_TRUE(h.modified());
  EXPECT_STREQ(h.undo_label(), "Tempo");

  ASSERT_TRUE(undo(h, song));
  EXPECT_EQ(song.bpm, 120.0F);
  EXPECT_EQ(notes().size(), 1U);
  ASSERT_TRUE(undo(h, song));
  EXPECT_TRUE(notes().empty());
  // Back to what its file has
  EXPECT_FALSE(h.modified());
  EXPECT_FALSE(undo(h, song));

  EXPECT_STREQ(h.redo_label(), "Draw note");
  ASSERT_TRUE(redo(h, song));
  EXPECT_EQ(notes().size(), 1U);
  mark_saved(h);
  EXPECT_FALSE(h.modified());

  // Something else is done, so what was undone is gone
  song.seed = 7;
  commit(h, song, "Seed");
  EXPECT_FALSE(h.can_redo());
  ASSERT_TRUE(undo(h, song));
  EXPECT_FALSE(h.modified());
}

TEST_F(SongTest, ForgetsTheOldestStepsWhenThereIsNoMoreRoom)
{
  History h;
  // Three of them, and a bit
  create(h, memory.arena, 3 * sizeof(sound::Song) + 1000);
  reset(h, song, true);
  for (int i = 1; i <= 10; ++i)
  {
    song.bpm = 100.0F + static_cast<float>(i);
    commit(h, song, "Tempo");
  }
  EXPECT_EQ(h.count, 3U);
  // What the file has was forgotten, so nothing is that any more
  EXPECT_EQ(h.saved, History::kNone);
  ASSERT_TRUE(undo(h, song));
  ASSERT_TRUE(undo(h, song));
  EXPECT_EQ(song.bpm, 108.0F);
  EXPECT_FALSE(undo(h, song));
  EXPECT_TRUE(h.modified());

  History many;
  create(many, memory.arena, 300 * sizeof(sound::Song));
  reset(many, song, true);
  for (int i = 0; i < 400; ++i)
  {
    commit(many, song, "Again");
  }
  EXPECT_EQ(many.count, History::kCapacity);
}

TEST_F(SongTest, UndoingAfterTheSavedStepIsGoneStaysModified)
{
  History h;
  create(h, memory.arena, std::size_t{1} << 20);
  reset(h, song, false);
  EXPECT_TRUE(h.modified());
  song.bpm = 90.0F;
  commit(h, song, "Tempo");
  mark_saved(h);
  ASSERT_TRUE(undo(h, song));
  song.bpm = 80.0F;
  commit(h, song, "Tempo");
  EXPECT_TRUE(h.modified());
}

TEST(Snap, GoesByTheGrid)
{
  EXPECT_EQ(snap(119, 240), 0);
  EXPECT_EQ(snap(120, 240), 240);
  EXPECT_EQ(snap(-121, 240), -240);
  EXPECT_EQ(snap_down(479, 240), 240);
  EXPECT_EQ(snap_down(-1, 240), -240);
  EXPECT_EQ(snap(17, 0), 17);
}

TEST_F(SongTest, MovesWhatIsPickedAndKeepsItPicked)
{
  set({{0, 240, 60, 100}, {480, 240, 64, 100}, {960, 240, 67, 100}}, 1);
  // Past both of the others
  edit([&](auto n) { return move_picked(n, 1440, 12, 7680), n; });
  ASSERT_EQ(notes().size(), 3U);
  EXPECT_EQ(notes()[2], (Note{1440, 240, 72, 100}));
  EXPECT_TRUE(pick.test(2));
  EXPECT_EQ(pick.count(), 1U);
}

TEST_F(SongTest, MovesTogetherAsFarAsAllOfThemCan)
{
  set({{240, 240, 1, 100}, {480, 240, 120, 100}}, 2);
  edit([&](auto n) { return move_picked(n, -10000, -10, 7680), n; });
  EXPECT_EQ(notes()[0], (Note{0, 240, 0, 100}));
  EXPECT_EQ(notes()[1], (Note{240, 240, 119, 100}));
  edit([&](auto n) { return move_picked(n, 100000, 100, 7680), n; });
  EXPECT_EQ(notes()[1].start, 7679);
  EXPECT_EQ(notes()[1].pitch, 127);
  EXPECT_EQ(notes()[0].start, 7439);
  // Nothing picked, nothing moved
  pick.reset();
  const auto before = notes();
  edit([&](auto n) { return move_picked(n, 10, 10, 7680), n; });
  EXPECT_EQ(notes(), before);
}

TEST_F(SongTest, StretchesAndChangesVelocityWithinWhatANoteMayBe)
{
  set({{0, 480, 60, 100}, {0, 100, 62, 5}}, 2);
  edit([&](auto n) { return stretch_picked(n, -10000, 120), add_velocity(n, -50), n; });
  EXPECT_EQ(notes()[0], (Note{0, 120, 60, 50}));
  // Shorter than that already
  EXPECT_EQ(notes()[1], (Note{0, 100, 62, 1}));
  edit([&](auto n) { return stretch_picked(n, 240, 120), add_velocity(n, 500), n; });
  EXPECT_EQ(notes()[0], (Note{0, 360, 60, 127}));
}

TEST_F(SongTest, QuantizesWithinTheClip)
{
  set({{130, 100, 60, 100}, {7650, 100, 62, 100}, {100, 100, 64, 100}}, 3);
  pick.reset(0);
  edit([&](auto n) { return quantize_picked(n, 240, 7680), n; });
  EXPECT_EQ(notes()[0], (Note{100, 100, 64, 100}));
  EXPECT_EQ(notes()[1], (Note{240, 100, 60, 100}));
  EXPECT_EQ(notes()[2], (Note{7440, 100, 62, 100}));
}

TEST_F(SongTest, FindsAndPicksAndTakesOutNotes)
{
  set({{0, 480, 60, 100}, {0, 480, 64, 100}, {240, 480, 60, 100}}, 0);
  const auto n = sound::notes_of(song, 0, element());
  EXPECT_EQ(note_at(n, 100, 60), 0U);
  EXPECT_EQ(note_at(n, 300, 60), 2U);
  EXPECT_EQ(note_at(n, 480, 64), kNoNote);
  EXPECT_EQ(note_at(n, 100, 61), kNoNote);
  // From its right end to its left, and only what is in it
  pick_box(n, 200, 0, 70, 61, pick);
  EXPECT_EQ(pick.count(), 1U);
  EXPECT_TRUE(pick.test(1));
  edit([](auto notes) { return without_picked(notes); });
  EXPECT_EQ(notes().size(), 2U);
  EXPECT_TRUE(pick.none());
  pick.set(1);
  const auto all = read_notes(song, clip(), pick, scratch.arena);
  EXPECT_EQ(range_of_picked(all, 480).from, 0);
  EXPECT_EQ(range_of_picked(all, 480).to, 960);
}

TEST_F(SongTest, AClipIsAsLongAsItsNotesInWholeSteps)
{
  EXPECT_EQ(length_of_notes({}, 480), 0);
  // The one that starts last is not the one that ends last
  const std::array<sound::Note, 3> notes{Note{0, 1000, 60, 100}, Note{240, 480, 64, 100}, Note{960, 10, 62, 100}};
  EXPECT_EQ(length_of_notes(notes, 480), 1440);
  EXPECT_EQ(length_of_notes(notes, 120), 1080);
  EXPECT_EQ(length_of_notes(notes, 1), 1000);
  // One that ends on the grid gets nothing after it
  EXPECT_EQ(length_of_notes(std::span{notes}.subspan(1, 1), 240), 720);
}

TEST_F(SongTest, ChangesNothingWhenThereIsNoRoomForTheNotes)
{
  set({{0, 480, 60, 100}}, 1);
  const auto notes_before = notes();
  std::vector<PickedNote> many(kMaxSongNotes + 1);
  EXPECT_FALSE(write_notes(song, clip(), many, pick, scratch.arena).ok);
  EXPECT_EQ(notes(), notes_before);
  EXPECT_EQ(pick.count(), 1U);
}

TEST_F(SongTest, AddsLanesWiredThroughToTheOneSpeaker)
{
  const std::size_t drums = add_lane(song, ElementType::kDrums, ElementType::kOscillator);
  ASSERT_NE(drums, sound::kNoElement);
  EXPECT_EQ(song.element_count, 4U);
  EXPECT_TRUE(is_heard(song, drums));
  const std::size_t sequencer = add_lane(song, ElementType::kSequencer, ElementType::kSoundfont);
  EXPECT_EQ(song.element_count, 6U);
  EXPECT_TRUE(is_heard(song, sequencer));
  EXPECT_EQ(add_lane(song, ElementType::kSpeaker, ElementType::kOscillator), sound::kNoElement);
  while (add_lane(song, ElementType::kPianoRoll, ElementType::kOscillator) != sound::kNoElement)
  {
  }
  EXPECT_EQ(song.element_count, sound::kMaxElements);
}

TEST_F(SongTest, KeepsNamesApart)
{
  const std::size_t e = element();
  EXPECT_FALSE(rename_element(song, e, "").ok);
  EXPECT_FALSE(rename_element(song, e, song.elements[(e + 1) % 3].name.view()).ok);
  EXPECT_TRUE(rename_element(song, e, song.elements[e].name.view()).ok);
  EXPECT_TRUE(rename_element(song, e, "Lead").ok);
  EXPECT_EQ(sound::find_element(song, "Lead"), e);
  ASSERT_TRUE(sound::add_scene(song, "B").ok());
  EXPECT_FALSE(rename_scene(song, 1, song.scenes[0].view()).ok);
  EXPECT_TRUE(rename_scene(song, 1, "C").ok);
}

TEST_F(SongTest, ArrangesFromLeftToRight)
{
  add_lane(song, ElementType::kSequencer, ElementType::kOscillator);
  arrange(song);
  for (const sound::Wire& w : song.all_wires())
  {
    EXPECT_LT(song.elements[w.from].x, song.elements[w.to].x);
  }
  for (std::size_t a = 0; a < song.element_count; ++a)
  {
    for (std::size_t b = 0; b < a; ++b)
    {
      EXPECT_TRUE(song.elements[a].x != song.elements[b].x or song.elements[a].y != song.elements[b].y);
    }
  }
}

TEST_F(SongTest, TriesOutOneNoteWithEverythingElseStill)
{
  set({{0, 480, 60, 100}}, 0);
  const std::size_t drums = add_lane(song, ElementType::kDrums, ElementType::kOscillator);
  sound::set_step(song.parts[0][drums].pattern, ElementType::kDrums, 0, 0, true);
  const std::size_t drone = add_lane(song, ElementType::kOscillator, ElementType::kOscillator);
  ASSERT_TRUE(make_audition(song, 0, element(), 72, 100, 240, other).ok);
  EXPECT_TRUE(other.one_shot);
  ASSERT_EQ(sound::notes_of(other, 0, element()).size(), 1U);
  EXPECT_EQ(sound::notes_of(other, 0, element())[0].pitch, 72);
  EXPECT_TRUE(other.parts[0][drums].pattern.empty());
  EXPECT_TRUE(other.parts[0][drone].muted);

  ASSERT_TRUE(make_audition(song, 0, drums, 2, 100, 240, other).ok);
  EXPECT_TRUE(other.parts[0][drums].pattern.test(0, 2));
  EXPECT_FALSE(other.parts[0][drums].pattern.test(0, 0));
  EXPECT_EQ(other.note_count, 0U);
  EXPECT_FALSE(make_audition(song, 0, drone, 60, 100, 240, other).ok);
}

TEST_F(SongTest, TriesOutANoteWhateverTheSongDoesByItself)
{
  // Things that write their own notes, one by way of an arpeggiator, and an instrument that only danger brings in
  for (const auto type : {ElementType::kRandomWalk, ElementType::kEuclidean, ElementType::kDrone})
  {
    const std::size_t lane = add_lane(song, type, ElementType::kOscillator);
    ASSERT_NE(lane, sound::kNoElement);
    EXPECT_EQ(song.elements[lane].type, type);
    EXPECT_TRUE(is_heard(song, lane));
  }
  ASSERT_TRUE(sound::set_modulation(
                song,
                {.signal = sound::GameSignal::kDanger,
                 .element = 1,
                 .param = static_cast<std::uint8_t>(sound::oscillator::kGain),
                 .from = 0.0F,
                 .to = 1.0F})
                .ok());
  ASSERT_TRUE(sound::add_scene(song, "B").ok());
  ASSERT_TRUE(sound::add_scene_rule(song, {.signal = sound::GameSignal::kDaylight, .scene = 1}).ok());

  const CurveRef gain{.scene = 0, .element = 1, .param = sound::oscillator::kGain};
  std::size_t index = 0;
  ASSERT_TRUE(sound::set_wave(song, usual_wave(song, gain.element, gain.param)).ok());
  ASSERT_TRUE(add_curve_point(song, gain, {.tick = 0, .value = -1.0F}, 1920, index).ok);

  ASSERT_TRUE(make_audition(song, 0, element(), 72, 100, 240, other).ok);
  EXPECT_EQ(other.modulation_count, 0U);
  EXPECT_EQ(other.wave_count, 0U);
  EXPECT_EQ(other.curve_count, 0U);
  EXPECT_EQ(other.curve_point_count, 0U);
  EXPECT_EQ(other.scene_rule_count, 0U);
  for (std::size_t e = 0; e < other.element_count; ++e)
  {
    const ElementType type = other.elements[e].type;
    const bool writes =
      type == ElementType::kRandomWalk or type == ElementType::kEuclidean or type == ElementType::kDrone;
    EXPECT_EQ(other.parts[0][e].muted, writes) << other.elements[e].name.c_str();
  }
}

TEST_F(SongTest, HasTheGameTurnACurveIntoASecond)
{
  ASSERT_NE(add_lane(song, ElementType::kPianoRoll, ElementType::kOscillator), sound::kNoElement);
  const CurveRef first{.scene = 0, .element = 1, .param = sound::oscillator::kGain};
  CurveRef second = first;
  second.second = true;
  const auto points = [this](const CurveRef& ref) {
    const auto* const c = sound::find_curve(song, ref.scene, ref.element, ref.param, ref.second);
    return (c == nullptr) ? std::vector<sound::CurvePoint>{}
                          : std::vector(sound::points_of(song, *c).begin(), sound::points_of(song, *c).end());
  };
  using Points = std::vector<sound::CurvePoint>;
  std::size_t at = 0;
  EXPECT_FALSE(reshape_curve(song, first, sound::GameSignal::kDaylight).ok) << "there is none yet";
  ASSERT_TRUE(add_curve_point(song, first, {.tick = 0, .value = -0.5F}, 1920, at).ok);
  ASSERT_TRUE(add_curve_point(song, first, {.tick = 960, .value = 0.0F}, 1920, at).ok);
  ASSERT_TRUE(reshape_curve(song, first, sound::GameSignal::kDaylight).ok);
  EXPECT_EQ(points(second), points(first)) << "like the first until it is changed";

  // Each is changed by itself, but for how long they are
  move_curve_point(song, second, 1, {.tick = 480, .value = 0.25F});
  ASSERT_TRUE(add_curve_point(song, second, {.tick = 1000, .value = 0.1F}, 1920, at).ok);
  EXPECT_EQ(at, 2U);
  EXPECT_EQ(points(first), (Points{{0, -0.5F}, {960, 0.0F}}));
  EXPECT_EQ(points(second), (Points{{0, -0.5F}, {480, 0.25F}, {1000, 0.1F}}));
  ASSERT_TRUE(set_curve_length(song, second, 960).ok);
  EXPECT_EQ(sound::find_curve(song, 0, first.element, first.param)->length, 960);
  EXPECT_EQ(sound::find_curve(song, 0, first.element, first.param, true)->length, 960);
  EXPECT_FALSE(set_curve_length(song, first, 0).ok);

  // Another signal, which keeps the shape
  const Points shape = points(second);
  ASSERT_TRUE(reshape_curve(song, first, sound::GameSignal::kRain).ok);
  EXPECT_EQ(points(second), shape);
  EXPECT_EQ(sound::find_curve(song, 0, first.element, first.param, true)->signal, sound::GameSignal::kRain);

  // Once the first has no points left, the second is the only one
  remove_curve_point(song, first, 0);
  remove_curve_point(song, first, 0);
  EXPECT_EQ(points(first), shape);
  EXPECT_TRUE(points(second).empty());
  ASSERT_TRUE(reshape_curve(song, first, sound::GameSignal::kRain).ok);
  remove_curve(song, second);
  EXPECT_EQ(points(first), shape);
  EXPECT_TRUE(points(second).empty());
  ASSERT_TRUE(reshape_curve(song, first, sound::GameSignal::kRain).ok);
  ASSERT_TRUE(reshape_curve(song, first, {}).ok);
  EXPECT_TRUE(points(second).empty());
  remove_curve(song, first);
  EXPECT_EQ(song.curve_count, 0U);
}

TEST_F(SongTest, EditsACurveAPointAtATime)
{
  const CurveRef gain{.scene = 0, .element = 1, .param = sound::oscillator::kGain};
  const auto points = [&] {
    std::vector<std::pair<std::int32_t, float>> out;
    if (const auto* const c = sound::find_curve(song, 0, gain.element, gain.param); c != nullptr)
    {
      for (const sound::CurvePoint& p : sound::points_of(song, *c))
      {
        out.emplace_back(p.tick, p.value);
      }
    }
    return out;
  };
  using Points = std::vector<std::pair<std::int32_t, float>>;
  std::size_t at = 99;
  ASSERT_TRUE(add_curve_point(song, gain, {.tick = 960, .value = 0.25F}, 1920, at).ok);
  EXPECT_EQ(at, 0U);
  ASSERT_TRUE(add_curve_point(song, gain, {.tick = 0, .value = 0.0F}, 7, at).ok);
  EXPECT_EQ(at, 0U);
  // At a tick where there is one, it comes after: a jump
  ASSERT_TRUE(add_curve_point(song, gain, {.tick = 960, .value = -0.25F}, 7, at).ok);
  EXPECT_EQ(at, 2U);
  EXPECT_EQ(points(), (Points{{0, 0.0F}, {960, 0.25F}, {960, -0.25F}}));
  // It keeps the length that it began with
  EXPECT_EQ(sound::find_curve(song, 0, gain.element, gain.param)->length, 1920);

  // Not past those beside it, nor the end, nor further than the parameter goes
  move_curve_point(song, gain, 1, {.tick = 4000, .value = 0.5F});
  EXPECT_EQ(points()[1], (std::pair{960, 0.5F}));
  move_curve_point(song, gain, 1, {.tick = -5, .value = 0.5F});
  EXPECT_EQ(points()[1].first, 0);
  const sound::ParamDesc& desc = sound::describe(ElementType::kOscillator).params[gain.param];
  move_curve_point(song, gain, 2, {.tick = 4000, .value = -100.0F});
  EXPECT_EQ(points()[2], (std::pair{1920, desc.min - desc.max}));
  move_curve_point(song, gain, 3, {.tick = 0, .value = 0.0F});
  EXPECT_EQ(points().size(), 3U);

  // One that a shorter length left behind stays where it is, until it is moved back
  ASSERT_TRUE(set_curve_length(song, gain, 480).ok);
  EXPECT_EQ(points().back().first, 1920);
  move_curve_point(song, gain, 2, {.tick = 1920, .value = 0.0F});
  EXPECT_EQ(points().back(), (std::pair{1920, 0.0F}));
  move_curve_point(song, gain, 2, {.tick = 300, .value = 0.0F});
  EXPECT_EQ(points().back().first, 300);

  // Undoing goes for curves as for anything else
  History h;
  create(h, memory.arena, std::size_t{1} << 20);
  const Points before = points();
  reset(h, song, true);
  remove_curve_point(song, gain, 1);
  EXPECT_EQ(points(), (Points{{0, 0.0F}, {300, 0.0F}}));
  commit(h, song, "Remove curve point");
  ASSERT_TRUE(undo(h, song));
  EXPECT_EQ(points(), before);
  ASSERT_TRUE(redo(h, song));
  remove_curve_point(song, gain, 7);
  remove_curve_point(song, gain, 1);
  remove_curve_point(song, gain, 0);
  EXPECT_TRUE(points().empty());
  EXPECT_EQ(song.curve_count, 0U);
  EXPECT_EQ(song.curve_point_count, 0U);
  EXPECT_TRUE(set_curve_length(song, gain, 480).ok);
}

TEST_F(SongTest, HasNoMorePointsThanThereIsRoomFor)
{
  const CurveRef gain{.scene = 0, .element = 1, .param = sound::oscillator::kGain};
  std::size_t at = 0;
  for (std::size_t i = 0; i < sound::kMaxCurvePoints; ++i)
  {
    ASSERT_TRUE(add_curve_point(song, gain, {.tick = static_cast<std::int32_t>(i), .value = 0.0F}, 1920, at).ok) << i;
    ASSERT_EQ(at, i);
  }
  EXPECT_FALSE(add_curve_point(song, gain, {.tick = 5, .value = 0.0F}, 1920, at).ok);
  EXPECT_EQ(song.curve_point_count, sound::kMaxCurvePoints);
  EXPECT_EQ(at, sound::kMaxCurvePoints - 1);
}

TEST_F(SongTest, StartsAWaveThatIsHeardAndAllowed)
{
  for (std::size_t t = 0; t < static_cast<std::size_t>(ElementType::_kN); ++t)
  {
    const auto type = static_cast<ElementType>(t);
    create_song(other, memory.arena);
    const std::size_t e = sound::add_element(other, type);
    ASSERT_NE(e, sound::kNoElement);
    for (std::size_t p = 0; p < sound::describe(type).params.size(); ++p)
    {
      if (sound::describe(type).params[p].fixed)
      {
        continue;
      }
      const sound::ParamWave wave = usual_wave(other, e, p);
      EXPECT_GT(wave.amount, 0.0F) << sound::describe(type).label << " " << p;
      EXPECT_TRUE(sound::set_wave(other, wave).ok()) << sound::describe(type).label << " " << p;
    }
  }
}

TEST_F(SongTest, KnowsWhatAPlayerCanGoOnWith)
{
  ASSERT_TRUE(sound::copy(song, other).ok());
  other.bpm = 90.0F;
  other.elements[0].params[0] = 1.0F;
  EXPECT_TRUE(same_shape(song, other));
  const std::size_t delay = sound::add_element(other, ElementType::kDelay);
  EXPECT_FALSE(same_shape(song, other));
  ASSERT_TRUE(sound::copy(other, song).ok());
  EXPECT_TRUE(same_shape(song, other));
  other.bpm = 91.0F;
  EXPECT_FALSE(same_shape(song, other));
  other.bpm = song.bpm;
  other.elements[delay].params[sound::delay::kBeats] = 2.0F;
  EXPECT_FALSE(same_shape(song, other));
}

}  // namespace
