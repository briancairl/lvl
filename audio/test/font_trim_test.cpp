/**
 * @copyright 2026-present Brian Cairl
 *
 * @file font_trim_test.cpp
 */

// LVL
#include "fixtures.hpp"
#include "lvl/audio/font_trim.hpp"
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

struct FontTrimTest : ::testing::Test
{
  test::ArenaFixture memory{std::size_t{8} << 20};
  test::Bytes font = test::make_font({{0, 0}, {0, 5}, {0, 9}, {8, 5}, {128, 0}, {128, 16}});
};

TEST_F(FontTrimTest, KeepsWhatIsWantedAsItWas)
{
  FontUse use;
  use.add(0, 9);
  use.add(8, 5);
  FontTrim out;
  const Status s = trim_font(font, use, memory.arena, out);
  ASSERT_TRUE(s.ok) << s.message;
  EXPECT_EQ(out.presets, 2U);
  EXPECT_EQ(out.samples, 2U);
  EXPECT_EQ(out.missing, 0U);
  EXPECT_LT(out.file.size(), font.size() / 2);
  EXPECT_NEAR(pitch_of(font, 0, 9), 3 * 441.0, 5.0);
  EXPECT_NEAR(pitch_of(out.file, 0, 9), 3 * 441.0, 5.0);
  EXPECT_NEAR(pitch_of(out.file, 8, 5), 4 * 441.0, 5.0);
  // And whose it is
  const std::string_view text{reinterpret_cast<const char*>(out.file.data()), out.file.size()};
  EXPECT_NE(text.find("a test"), std::string_view::npos);
}

TEST_F(FontTrimTest, HasWhatWouldBePlayedForWhatIsNotThere)
{
  FontUse use;
  // Bank 0 has it, so has the first kit, and nothing has the last
  use.add(3, 5);
  use.add(128, 40);
  use.add(0, 100);
  FontTrim out;
  ASSERT_TRUE(trim_font(font, use, memory.arena, out).ok);
  EXPECT_EQ(out.presets, 2U);
  EXPECT_EQ(out.missing, 1U);
  EXPECT_NEAR(pitch_of(out.file, 3, 5), pitch_of(font, 3, 5), 1.0);
  EXPECT_NEAR(pitch_of(out.file, 128, 40), pitch_of(font, 128, 40), 1.0);
}

TEST_F(FontTrimTest, KeepingEverythingKeepsHowItSounds)
{
  FontUse use;
  for (const auto& [bank, program] : {std::pair{0, 0}, {0, 5}, {0, 9}, {8, 5}, {128, 0}, {128, 16}})
  {
    use.add(bank, program);
  }
  FontTrim out;
  ASSERT_TRUE(trim_font(font, use, memory.arena, out).ok);
  EXPECT_EQ(out.presets, 6U);
  EXPECT_NEAR(pitch_of(out.file, 128, 16), 6 * 441.0, 8.0);
}

TEST_F(FontTrimTest, SaysWhyItCannot)
{
  FontTrim out;
  FontUse use;
  EXPECT_FALSE(trim_font(font, use, memory.arena, out).ok);
  use.add(0, 0);
  EXPECT_FALSE(trim_font({}, use, memory.arena, out).ok);
  test::ArenaFixture little{4096};
  EXPECT_FALSE(trim_font(font, use, little.arena, out).ok);
}

// Whatever is cut off or changed, it says so or makes a font: it never reads what is not there (which asan would find)
TEST_F(FontTrimTest, OutlastsFilesThatAreNotWhole)
{
  FontUse use;
  use.add(0, 5);
  use.add(128, 16);
  FontTrim out;
  for (std::size_t size = 0; size < font.size(); size += 401)
  {
    memory::Scope scope{memory.arena};
    const std::vector<std::byte> cut(font.begin(), font.begin() + static_cast<std::ptrdiff_t>(size));
    EXPECT_FALSE(trim_font(cut, use, memory.arena, out).ok);
  }
  // The tables are at the end
  for (std::size_t at = font.size() - 1000; at < font.size(); ++at)
  {
    memory::Scope scope{memory.arena};
    std::vector<std::byte> changed = font;
    changed[at] ^= std::byte{0xFF};
    static_cast<void>(trim_font(changed, use, memory.arena, out));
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
