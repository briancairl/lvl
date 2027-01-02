/**
 * @copyright 2026-present Brian Cairl
 *
 * @file font_file.hpp
 *
 * What is in a soundfont, and making a smaller one of some of its instruments. A General MIDI font has some hundreds of
 * them, and the game keeps all of the one that it is given in memory.
 *
 * Nearly all of a font is its samples, and those are never read but to be copied: only its tables are kept. So a font
 * may be far bigger than there is memory for.
 */
#pragma once

// C++ Standard Library
#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <span>

// LVL
#include "lvl/core/fixed_string.hpp"
#include "lvl/core/jobs.hpp"
#include "lvl/core/memory.hpp"
#include "lvl/core/status.hpp"
#include "lvl/sound/song.hpp"

namespace lvl::audio
{

inline constexpr std::size_t kFontBanks = 129;
inline constexpr std::size_t kFontPrograms = 128;

/// Instruments that are asked for, by bank and then program
struct FontUse
{
  std::bitset<kFontBanks * kFontPrograms> wanted;

  void add(int bank, int program)
  {
    if (
      bank >= 0 and bank < static_cast<int>(kFontBanks) and program >= 0 and program < static_cast<int>(kFontPrograms))
    {
      wanted.set(static_cast<std::size_t>(bank) * kFontPrograms + static_cast<std::size_t>(program));
    }
  }
  [[nodiscard]] bool has(int bank, int program) const
  {
    return bank >= 0 and bank < static_cast<int>(kFontBanks) and program >= 0 and
      program < static_cast<int>(kFontPrograms) and
      wanted.test(static_cast<std::size_t>(bank) * kFontPrograms + static_cast<std::size_t>(program));
  }
};

/// Adds what the soundfont elements of a song play
void add_use(FontUse& use, const sound::Song& song);

/// One instrument of a font, or one drum kit
struct FontPreset
{
  FixedString<21> name;
  int bank = 0;
  int program = 0;
  /// What its samples take in the file, whether or not others play them too
  std::size_t bytes = 0;
};

inline constexpr std::size_t kFontTables = 9;

/// A font without its samples, which are read from where it is when they are wanted
struct FontFile
{
  /// Where it is: a file, or in memory if this is empty
  Path path;
  std::span<const std::byte> memory;
  std::size_t size = 0;
  /// In the order that the file has them in
  std::span<const FontPreset> presets;

  /// Who made it and what may be done with it, as the file has it
  std::span<const std::byte> info;
  std::array<std::span<const std::byte>, kFontTables> tables = {};
  /// Where in the file the samples are, and how much of it they are
  std::size_t samples_at = 0;
  std::size_t samples_size = 0;
};

/// Reads what is in an SF2 or SF3 file, keeping it in <code>arena</code>
Status open_font(const char* path, memory::Arena& arena, FontFile& out);
/// The same for one that is in memory, and has to stay there
Status open_font(std::span<const std::byte> file, memory::Arena& arena, FontFile& out);

inline constexpr std::size_t kNoPreset = static_cast<std::size_t>(-1);

/// The preset that is played for a bank and program: if that is not there, the same program of bank 0, or for drums the
/// first kit. <code>kNoPreset</code> if that is not there either.
[[nodiscard]] std::size_t find_preset(const FontFile& font, int bank, int program);

/// Picks what is played for everything in <code>use</code>, and gives how many of those the font has nothing for.
/// <code>picked</code> has one for each preset, and is not 0 for those that are picked.
std::size_t pick_used(const FontFile& font, const FontUse& use, std::span<std::uint8_t> picked);

/// A single note, for when that is all that will be played
struct FontNote
{
  int key = 60;
  int velocity = 100;
};

/// What goes into a smaller font
struct FontPlan
{
  /// Exactly as many bytes as its file will have
  std::size_t size = 0;
  std::size_t presets = 0;
  /// But for those that are left empty
  std::size_t samples = 0;

  /// What each record of the font's becomes, or 0xFFFF for none: presets, instruments and samples
  std::array<std::span<const std::uint16_t>, 3> kept;
  /// Where each sample begins, in the units that its header has it in
  std::span<const std::uint32_t> starts;
  /// Not 0 for a sample that is kept without what it sounds like
  std::span<const std::uint8_t> silent;
  /// The size of each chunk, in the order that they begin in
  std::array<std::uint32_t, kFontTables + 5> chunks = {};
};

/**
 * @brief Works out the font that has only what is picked, in <code>arena</code>
 *
 * With a <code>note</code>, samples that it does not play are left empty, which makes it small enough to try out.
 */
Status plan_font(
  const FontFile& font,
  std::span<const std::uint8_t> picked,
  memory::Arena& arena,
  FontPlan& out,
  const FontNote* note = nullptr);

/// Writes it to <code>path</code>. The samples are left as they are, compressed or not. What is there stays as it was
/// if this fails or <code>progress</code> is cancelled.
Status write_font(
  const FontFile& font,
  const FontPlan& plan,
  const char* path,
  memory::Arena& scratch,
  jobs::Progress* progress = nullptr);

/// Writes it to memory, in <code>arena</code>
Status write_font(const FontFile& font, const FontPlan& plan, memory::Arena& arena, std::span<const std::byte>& out);

}  // namespace lvl::audio
