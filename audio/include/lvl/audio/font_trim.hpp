/**
 * @copyright 2026-present Brian Cairl
 *
 * @file font_trim.hpp
 *
 * A soundfont with only the instruments that are used. A General MIDI font has some hundreds of them, and the game
 * keeps all of the one it is given in memory, as floats.
 */
#pragma once

// C++ Standard Library
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <span>

// LVL
#include "lvl/core/memory.hpp"
#include "lvl/core/status.hpp"
#include "lvl/sound/song.hpp"

namespace lvl::audio
{

inline constexpr std::size_t kFontBanks = 129;
inline constexpr std::size_t kFontPrograms = 128;

/// Which of a font's presets are wanted, by bank and then program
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

struct FontTrim
{
  /// The new file
  std::span<const std::byte> file;
  std::size_t presets = 0;
  std::size_t samples = 0;
  /// Asked for, and not in the font under that bank nor under bank 0 (for drums, no kit at all)
  std::size_t missing = 0;
};

/**
 * @brief Makes a font of the wanted presets of <code>font</code>, an SF2 or SF3 file
 *
 * One that the font does not have is replaced by the one that would be played for it: the same program of bank 0, or
 * the first drum kit. The samples are left as they are, compressed or not. The new file is in <code>arena</code>.
 */
Status trim_font(std::span<const std::byte> font, const FontUse& use, memory::Arena& arena, FontTrim& out);

}  // namespace lvl::audio
