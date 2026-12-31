/**
 * @copyright 2026-present Brian Cairl
 *
 * @file fixtures.hpp
 *
 * Files to read, made here: a plain tone is all that any of them has.
 */
#pragma once

// C++ Standard Library
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <numbers>
#include <string>
#include <string_view>
#include <vector>

// GTest
#include <gtest/gtest.h>

// LVL
#include "lvl/core/file.hpp"
#include "lvl/core/memory.hpp"
#include "lvl/core/status.hpp"
#include "lvl/sound/song.hpp"

namespace lvl::audio::test
{

using Bytes = std::vector<std::byte>;

struct ArenaFixture
{
  explicit ArenaFixture(std::size_t size) { memory::create(arena, size, "test"); }
  ~ArenaFixture() { memory::destroy(arena); }
  ArenaFixture(const ArenaFixture&) = delete;
  ArenaFixture& operator=(const ArenaFixture&) = delete;

  memory::Arena arena;
};

inline void put(Bytes& out, std::uint32_t value, int size, bool big_endian = false)
{
  for (int i = 0; i < size; ++i)
  {
    out.push_back(static_cast<std::byte>(value >> (8 * (big_endian ? size - 1 - i : i)) & 0xFFU));
  }
}

inline void put(Bytes& out, std::string_view text, std::size_t size)
{
  for (std::size_t i = 0; i < size; ++i)
  {
    out.push_back(static_cast<std::byte>(i < text.size() ? text[i] : '\0'));
  }
}

inline void put(Bytes& out, const Bytes& more) { out.insert(out.end(), more.begin(), more.end()); }

inline Bytes chunk(std::string_view id, const Bytes& contents)
{
  Bytes out;
  put(out, id, 4);
  put(out, static_cast<std::uint32_t>(contents.size()), 4);
  put(out, contents);
  if (contents.size() % 2 != 0)
  {
    out.push_back(std::byte{0});
  }
  return out;
}

/// Mono, 16 bits
inline Bytes make_wav(double hz, int rate, int frames)
{
  Bytes data;
  for (int i = 0; i < frames; ++i)
  {
    const double s = std::sin(2.0 * std::numbers::pi * hz * i / rate);
    put(data, static_cast<std::uint16_t>(static_cast<std::int16_t>(std::lround(16000.0 * s))), 2);
  }
  Bytes format;
  put(format, 1, 2);
  put(format, 1, 2);
  put(format, static_cast<std::uint32_t>(rate), 4);
  put(format, static_cast<std::uint32_t>(rate) * 2, 4);
  put(format, 2, 2);
  put(format, 16, 2);
  Bytes wave;
  put(wave, "WAVE", 4);
  put(wave, chunk("fmt ", format));
  put(wave, chunk("data", data));
  return chunk("RIFF", wave);
}

/// The bank and program of the presets that <code>make_font</code> gives a font, in order
struct Preset
{
  std::uint32_t bank;
  std::uint32_t program;
};

/// A font whose preset <code>i</code> plays only instrument <code>i</code>, which plays only sample <code>i</code>: a
/// sine of <code>i + 1</code> times 441 Hz, looped, as A4
inline Bytes make_font(std::initializer_list<Preset> presets)
{
  constexpr int kFrames = 4000;
  Bytes smpl;
  Bytes phdr;
  Bytes pbag;
  Bytes pgen;
  Bytes inst;
  Bytes ibag;
  Bytes igen;
  Bytes shdr;
  std::uint32_t i = 0;
  for (const Preset& p : presets)
  {
    const std::uint32_t start = static_cast<std::uint32_t>(smpl.size()) / 2;
    for (int f = 0; f < kFrames; ++f)
    {
      const double s = std::sin(2.0 * std::numbers::pi * f * (i + 1) / 100.0);
      put(smpl, static_cast<std::uint16_t>(static_cast<std::int16_t>(std::lround(16000.0 * s))), 2);
    }
    put(smpl, Bytes(92));
    const std::string name = "P" + std::to_string(p.bank) + ":" + std::to_string(p.program);
    put(phdr, name, 20);
    put(phdr, p.program, 2);
    put(phdr, p.bank, 2);
    put(phdr, i, 2);
    put(phdr, Bytes(12));
    put(pbag, i, 2);
    put(pbag, 0, 2);
    put(pgen, 41, 2);
    put(pgen, i, 2);
    put(inst, name, 20);
    put(inst, i, 2);
    put(ibag, 2 * i, 2);
    put(ibag, 0, 2);
    // Loops for as long as it is held, then the sample
    put(igen, 54, 2);
    put(igen, 1, 2);
    put(igen, 53, 2);
    put(igen, i, 2);
    put(shdr, name, 20);
    put(shdr, start, 4);
    put(shdr, start + kFrames, 4);
    put(shdr, start + 1000, 4);
    put(shdr, start + 3000, 4);
    put(shdr, 44100, 4);
    put(shdr, 69, 1);
    put(shdr, 0, 1);
    put(shdr, 0, 2);
    put(shdr, 1, 2);
    ++i;
  }
  put(phdr, "EOP", 24);
  put(phdr, i, 2);
  put(phdr, Bytes(12));
  put(pbag, i, 2);
  put(pbag, 0, 2);
  put(pgen, 0, 4);
  put(inst, "EOI", 20);
  put(inst, i, 2);
  put(ibag, 2 * i, 2);
  put(ibag, 0, 2);
  put(igen, 0, 4);
  put(shdr, "EOS", 46);

  Bytes info;
  put(info, "INFO", 4);
  Bytes copyright;
  put(copyright, "a test", 8);
  put(info, chunk("ICOP", copyright));
  Bytes sdta;
  put(sdta, "sdta", 4);
  put(sdta, chunk("smpl", smpl));
  const Bytes mod(10);
  Bytes pdta;
  put(pdta, "pdta", 4);
  put(pdta, chunk("phdr", phdr));
  put(pdta, chunk("pbag", pbag));
  put(pdta, chunk("pmod", mod));
  put(pdta, chunk("pgen", pgen));
  put(pdta, chunk("inst", inst));
  put(pdta, chunk("ibag", ibag));
  put(pdta, chunk("imod", mod));
  put(pdta, chunk("igen", igen));
  put(pdta, chunk("shdr", shdr));
  Bytes riff;
  put(riff, "sfbk", 4);
  put(riff, chunk("LIST", info));
  put(riff, chunk("LIST", sdta));
  put(riff, chunk("LIST", pdta));
  return chunk("RIFF", riff);
}

/// One track of 96 ticks to a beat: an A4 for a beat on program 0
inline Bytes make_midi()
{
  Bytes track;
  for (const int b : {0x00, 0xC0, 0x00, 0x00, 0x90, 69, 100, 96, 0x80, 69, 0, 0x00, 0xFF, 0x2F, 0x00})
  {
    track.push_back(static_cast<std::byte>(b));
  }
  Bytes out;
  put(out, "MThd", 4);
  put(out, 6, 4, true);
  put(out, 0, 2, true);
  put(out, 1, 2, true);
  put(out, 96, 2, true);
  put(out, "MTrk", 4);
  put(out, static_cast<std::uint32_t>(track.size()), 4, true);
  put(out, track);
  return out;
}

/// Writes it where a test may, and gives the path
inline std::string write_file(const char* name, const Bytes& bytes)
{
  const std::string path = ::testing::TempDir() + name;
  const Status s = file::write(path.c_str(), bytes.data(), bytes.size());
  EXPECT_TRUE(s.ok) << s.message;
  return path;
}

[[nodiscard]] inline float peak(const std::vector<float>& sound)
{
  float out = 0.0F;
  for (const float s : sound)
  {
    out = std::max(out, std::abs(s));
  }
  return out;
}

/// Of the left channel, by how often it rises through zero
[[nodiscard]] inline double frequency(const std::vector<float>& sound)
{
  int crossings = 0;
  std::size_t first = 0;
  std::size_t last = 0;
  for (std::size_t i = 1; i < sound.size() / 2; ++i)
  {
    if (sound[2 * i - 2] < 0.0F and sound[2 * i] >= 0.0F)
    {
      first = (crossings == 0) ? i : first;
      last = i;
      ++crossings;
    }
  }
  return (crossings < 2) ? 0.0 : 44100.0 * (crossings - 1) / static_cast<double>(last - first);
}

}  // namespace lvl::audio::test
