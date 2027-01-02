/**
 * @copyright 2026-present Brian Cairl
 *
 * @file font_file_test.cpp
 */

// C++ Standard Library
#include <cstdio>
#include <cstring>

// LVL
#include "fixtures.hpp"
#include "lvl/audio/font_file.hpp"
#include "lvl/sound/soundfont.hpp"

using namespace lvl;  // NOLINT
using namespace lvl::audio;  // NOLINT

namespace
{

/// What the preset sounds like on an A4
double pitch_of(std::span<const std::byte> file, int bank, int program)
{
  std::vector<std::byte> memory(std::size_t{16} << 20);
  sound::Heap heap = sound::make_heap(memory);
  sound::Soundfont font;
  const sound::Status s = sound::load(font, file, heap);
  EXPECT_TRUE(s.ok()) << s.message();
  if (!s.ok())
  {
    return 0.0;
  }
  sound::Sampler sampler;
  EXPECT_TRUE(sound::open(sampler, font, 1, 8).ok());
  std::vector<float> out(2 * 22050);
  if (sound::set_program(sampler, 0, bank, program))
  {
    sound::note_on(sampler, 0, 69, 100);
    sound::render(sampler, out.data(), 22050);
  }
  sound::close(sampler);
  sound::unload(font);
  return test::frequency(out);
}

struct FontFileTest : ::testing::Test
{
  test::ArenaFixture memory{std::size_t{8} << 20};
  test::Bytes bytes = test::make_font({{0, 0}, {0, 5}, {0, 9}, {8, 5}, {128, 0}, {128, 16}});
  FontFile font;
  std::vector<std::uint8_t> picked;

  void SetUp() override
  {
    const Status s = open_font(bytes, memory.arena, font);
    ASSERT_TRUE(s.ok) << s.message;
    picked.assign(font.presets.size(), 0);
  }

  void pick(int bank, int program)
  {
    const std::size_t i = find_preset(font, bank, program);
    ASSERT_NE(i, kNoPreset);
    picked[i] = 1;
  }

  /// What is picked, as a file in memory
  std::span<const std::byte> cut(FontPlan& plan, const FontNote* note = nullptr)
  {
    std::span<const std::byte> out;
    Status s = plan_font(font, picked, memory.arena, plan, note);
    s = s.ok ? write_font(font, plan, memory.arena, out) : s;
    EXPECT_TRUE(s.ok) << s.message;
    EXPECT_EQ(out.size(), plan.size);
    return out;
  }
};

TEST_F(FontFileTest, ListsWhatThereIs)
{
  ASSERT_EQ(font.presets.size(), 6U);
  EXPECT_EQ(font.presets[3].name, std::string_view{"P8:5"});
  EXPECT_EQ(font.presets[3].bank, 8);
  EXPECT_EQ(font.presets[3].program, 5);
  EXPECT_EQ(font.presets[3].bytes, 8000U);
}

TEST_F(FontFileTest, KeepsWhatIsPickedAsItWas)
{
  pick(0, 9);
  pick(8, 5);
  FontPlan plan;
  const auto out = cut(plan);
  EXPECT_EQ(plan.presets, 2U);
  EXPECT_EQ(plan.samples, 2U);
  EXPECT_LT(out.size(), bytes.size() / 2);
  EXPECT_NEAR(pitch_of(bytes, 0, 9), 3 * 441.0, 5.0);
  EXPECT_NEAR(pitch_of(out, 0, 9), 3 * 441.0, 5.0);
  EXPECT_NEAR(pitch_of(out, 8, 5), 4 * 441.0, 5.0);
  // And whose it is
  const std::string_view text{reinterpret_cast<const char*>(out.data()), out.size()};
  EXPECT_NE(text.find("a test"), std::string_view::npos);
  // Another can be cut from that
  FontFile again;
  ASSERT_TRUE(open_font(out, memory.arena, again).ok);
  ASSERT_EQ(again.presets.size(), 2U);
  EXPECT_EQ(again.presets[1].name, std::string_view{"P8:5"});
}

TEST_F(FontFileTest, PicksWhatWouldBePlayedForWhatIsNotThere)
{
  FontUse use;
  // Bank 0 has it, so has the first kit, and nothing has the last
  use.add(3, 5);
  use.add(128, 40);
  use.add(0, 100);
  EXPECT_EQ(pick_used(font, use, picked), 1U);
  FontPlan plan;
  const auto out = cut(plan);
  EXPECT_EQ(plan.presets, 2U);
  EXPECT_NEAR(pitch_of(out, 3, 5), pitch_of(bytes, 3, 5), 1.0);
  EXPECT_NEAR(pitch_of(out, 128, 40), pitch_of(bytes, 128, 40), 1.0);
}

TEST_F(FontFileTest, KeepingEverythingKeepsHowItSounds)
{
  picked.assign(picked.size(), 1);
  FontPlan plan;
  const auto out = cut(plan);
  EXPECT_EQ(plan.presets, 6U);
  EXPECT_NEAR(pitch_of(out, 128, 16), 6 * 441.0, 8.0);
}

TEST_F(FontFileTest, GoesFromFileToFile)
{
  const std::string from = test::write_file("from.sf2", bytes);
  const std::string to = ::testing::TempDir() + "to.sf2";
  FontFile file;
  ASSERT_TRUE(open_font(from.c_str(), memory.arena, file).ok);
  pick(8, 5);
  FontPlan plan;
  const auto wanted = cut(plan);
  ASSERT_TRUE(plan_font(file, picked, memory.arena, plan).ok);
  jobs::Progress progress;
  const Status s = write_font(file, plan, to.c_str(), memory.arena, &progress);
  ASSERT_TRUE(s.ok) << s.message;
  EXPECT_EQ(progress.completed(), 8000U);
  char* data = nullptr;
  std::size_t size = 0;
  ASSERT_TRUE(file::read(to.c_str(), memory.arena, data, size).ok);
  ASSERT_EQ(size, wanted.size());
  EXPECT_EQ(std::memcmp(data, wanted.data(), size), 0);

  // One that is given up on, or whose font has gone, leaves what is there as it is
  picked.assign(picked.size(), 1);
  ASSERT_TRUE(plan_font(file, picked, memory.arena, plan).ok);
  progress.cancel();
  EXPECT_FALSE(write_font(file, plan, to.c_str(), memory.arena, &progress).ok);
  std::remove(from.c_str());
  EXPECT_FALSE(write_font(file, plan, to.c_str(), memory.arena).ok);
  std::size_t after = 0;
  ASSERT_TRUE(file::size(to.c_str(), after).ok);
  EXPECT_EQ(after, size);
}

// A font has to be read to be picked from, however big it is: only its samples would not fit here
TEST_F(FontFileTest, NeedsNoRoomForTheSamples)
{
  const std::string from = test::write_file("big.sf2", bytes);
  test::ArenaFixture little{std::size_t{12} << 10};
  ASSERT_LT(little.arena.capacity, bytes.size() / 2);
  FontFile file;
  const Status s = open_font(from.c_str(), little.arena, file);
  ASSERT_TRUE(s.ok) << s.message;
  EXPECT_EQ(file.presets.size(), 6U);
}

TEST_F(FontFileTest, HasOnlyWhatANotePlays)
{
  // Two instruments in one preset would need another font, so the one there is is told to play only up to C4: its
  // first generator says that it loops, which a tone this short does not need
  const std::string_view text{reinterpret_cast<const char*>(bytes.data()), bytes.size()};
  const std::size_t igen = text.find("igen") + 8;
  bytes[igen] = std::byte{43};
  bytes[igen + 2] = std::byte{0};
  bytes[igen + 3] = std::byte{60};
  ASSERT_TRUE(open_font(bytes, memory.arena, font).ok);
  pick(0, 0);
  pick(0, 5);
  FontPlan all;
  cut(all);
  EXPECT_EQ(all.samples, 2U);
  const FontNote high{.key = 69};
  FontPlan plan;
  const auto out = cut(plan, &high);
  EXPECT_EQ(plan.presets, 2U);
  EXPECT_EQ(plan.samples, 1U);
  EXPECT_LT(out.size(), all.size - 7000);
  EXPECT_NEAR(pitch_of(out, 0, 5), 2 * 441.0, 5.0);
  const FontNote low{.key = 60};
  cut(plan, &low);
  EXPECT_EQ(plan.samples, 2U);
}

TEST_F(FontFileTest, SaysWhyItCannot)
{
  FontPlan plan;
  EXPECT_FALSE(plan_font(font, picked, memory.arena, plan).ok);
  pick(0, 0);
  FontFile other;
  EXPECT_FALSE(open_font(std::span<const std::byte>{}, memory.arena, other).ok);
  EXPECT_FALSE(open_font("there/is/none.sf2", memory.arena, other).ok);
  test::ArenaFixture little{512};
  EXPECT_FALSE(open_font(bytes, little.arena, other).ok);
  EXPECT_FALSE(plan_font(font, picked, little.arena, plan).ok);
  ASSERT_TRUE(plan_font(font, picked, memory.arena, plan).ok);
  std::span<const std::byte> out;
  EXPECT_FALSE(write_font(font, plan, little.arena, out).ok);
}

// Whatever is cut off or changed, it says so or makes a font: it never reads what is not there (which asan would find)
TEST_F(FontFileTest, OutlastsFilesThatAreNotWhole)
{
  FontFile other;
  for (std::size_t size = 0; size < bytes.size(); size += 401)
  {
    memory::Scope scope{memory.arena};
    const test::Bytes cut_short(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(size));
    EXPECT_FALSE(open_font(cut_short, memory.arena, other).ok);
  }
  // The tables are at the end
  const FontNote note;
  for (std::size_t at = bytes.size() - 1000; at < bytes.size(); ++at)
  {
    test::Bytes changed = bytes;
    changed[at] ^= std::byte{0xFF};
    for (const FontNote* const only : {static_cast<const FontNote*>(nullptr), &note})
    {
      memory::Scope scope{memory.arena};
      if (!open_font(changed, memory.arena, other).ok)
      {
        continue;
      }
      const std::vector<std::uint8_t> all(other.presets.size(), 1);
      FontPlan plan;
      std::span<const std::byte> out;
      if (plan_font(other, all, memory.arena, plan, only).ok)
      {
        EXPECT_TRUE(write_font(other, plan, memory.arena, out).ok);
      }
    }
  }
}

TEST(FontUseTest, IsWhatASongsInstrumentsPlay)
{
  test::ArenaFixture memory{std::size_t{1} << 20};
  std::vector<std::byte> bytes(std::size_t{1} << 20);
  sound::Arena arena{bytes};
  sound::Song song;
  ASSERT_TRUE(sound::create(song, arena, 16).ok());
  const std::size_t e = sound::add_element(song, sound::ElementType::kSoundfont);
  song.elements[e].params[sound::soundfont::kBank] = 128.0F;
  song.elements[e].params[sound::soundfont::kProgram] = 16.0F;
  sound::add_element(song, sound::ElementType::kOscillator);
  FontUse use;
  add_use(use, song);
  EXPECT_EQ(use.wanted.count(), 1U);
  EXPECT_TRUE(use.has(128, 16));
}

}  // namespace
