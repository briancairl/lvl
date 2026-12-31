/**
 * @copyright 2026-present Brian Cairl
 *
 * @file font_trim.cpp
 *
 * An SF2 file is a RIFF file of three lists: INFO, "sdta" with every sample back to back, and "pdta" with nine tables.
 * Presets have zones ("bags") of generators, one of which names an instrument, which has zones of its own whose
 * generators name samples. So what is wanted is followed through the tables, and what was reached is written out again
 * under its new indices.
 */

// C++ Standard Library
#include <algorithm>
#include <array>
#include <cstring>
#include <string_view>

// LVL
#include "lvl/audio/font_trim.hpp"
#include "lvl/core/logging.hpp"
#include "lvl/sound/soundfont.hpp"

namespace lvl::audio
{
namespace
{

constexpr std::size_t kHeaderBytes = 8;
/// Silence that has to follow a sample that is not compressed
constexpr std::size_t kGuardBytes = 2 * 46;
constexpr std::uint16_t kGenInstrument = 41;
constexpr std::uint16_t kGenSample = 53;
/// In a sample's type: it is an Ogg file, which an SF3 is of
constexpr std::uint16_t kCompressed = 0x10;
constexpr std::uint16_t kMono = 1;

/// The tables of "pdta", in the order they are in
enum Table : std::size_t
{
  kPhdr,
  kPbag,
  kPmod,
  kPgen,
  kInst,
  kIbag,
  kImod,
  kIgen,
  kShdr,
  kTableCount
};

struct TableDesc
{
  std::string_view id;
  std::size_t record;
};
constexpr std::array<TableDesc, kTableCount> kTables{{
  {"phdr", 38},
  {"pbag", 4},
  {"pmod", 10},
  {"pgen", 4},
  {"inst", 22},
  {"ibag", 4},
  {"imod", 10},
  {"igen", 4},
  {"shdr", 46},
}};

using Bytes = std::span<const std::byte>;

[[nodiscard]] std::uint32_t read_u32(const std::byte* p)
{
  return std::to_integer<std::uint32_t>(p[0]) | std::to_integer<std::uint32_t>(p[1]) << 8U |
    std::to_integer<std::uint32_t>(p[2]) << 16U | std::to_integer<std::uint32_t>(p[3]) << 24U;
}

[[nodiscard]] std::uint16_t read_u16(const std::byte* p)
{
  return static_cast<std::uint16_t>(std::to_integer<unsigned>(p[0]) | std::to_integer<unsigned>(p[1]) << 8U);
}

[[nodiscard]] std::string_view read_id(const std::byte* p) { return {reinterpret_cast<const char*>(p), 4}; }

/// Takes the next chunk off the front of <code>rest</code>. False at its end, or if it is cut short.
bool next_chunk(Bytes& rest, std::string_view& id, Bytes& contents)
{
  if (rest.size() < kHeaderBytes)
  {
    return false;
  }
  const std::size_t size = read_u32(rest.data() + 4);
  if (size > rest.size() - kHeaderBytes)
  {
    return false;
  }
  id = read_id(rest.data());
  contents = rest.subspan(kHeaderBytes, size);
  rest = rest.subspan(std::min(rest.size(), kHeaderBytes + size + (size % 2)));
  return true;
}

struct Font
{
  Bytes info;
  Bytes samples;
  std::array<Bytes, kTableCount> tables;

  [[nodiscard]] std::size_t count(Table t) const { return tables[t].size() / kTables[t].record; }
  [[nodiscard]] const std::byte* record(Table t, std::size_t i) const
  {
    return tables[t].data() + i * kTables[t].record;
  }
  /// One of the 16-bit fields of a record
  [[nodiscard]] std::uint16_t field(Table t, std::size_t i, std::size_t offset) const
  {
    return read_u16(record(t, i) + offset);
  }
};

Status parse(Bytes file, Font& font)
{
  const auto bad = [](const char* why) { return Status::error("not a soundfont that can be read: %s", why); };
  std::string_view id;
  Bytes riff;
  if (!next_chunk(file, id, riff) or id != "RIFF" or riff.size() < 4 or read_id(riff.data()) != "sfbk")
  {
    return bad("it has no RIFF header, or is cut short");
  }
  riff = riff.subspan(4);
  Bytes list;
  while (next_chunk(riff, id, list))
  {
    if (id != "LIST" or list.size() < 4)
    {
      continue;
    }
    const std::string_view kind = read_id(list.data());
    if (kind == "INFO")
    {
      font.info = list;
    }
    Bytes rest = list.subspan(4);
    Bytes contents;
    while (kind != "INFO" and next_chunk(rest, id, contents))
    {
      if (kind == "sdta" and id == "smpl")
      {
        font.samples = contents;
      }
      for (std::size_t t = 0; kind == "pdta" and t < kTableCount; ++t)
      {
        if (id == kTables[t].id)
        {
          font.tables[t] = contents;
        }
      }
    }
  }
  for (std::size_t t = 0; t < kTableCount; ++t)
  {
    // Each ends with a record that only says where the one before it ends. Without modulators there may be none.
    if (font.count(static_cast<Table>(t)) == 0 and t != kPmod and t != kImod)
    {
      return bad("one of its tables is missing");
    }
  }
  return Status::okay();
}

/// The end of what record <code>i</code> of a table has in the next: where that of the one after it begins
struct Range
{
  std::size_t from = 0;
  std::size_t to = 0;
};

bool range_of(const Font& font, Table t, std::size_t i, std::size_t offset, Table in, Range& out)
{
  if (i + 1 >= font.count(t))
  {
    return false;
  }
  out = {font.field(t, i, offset), font.field(t, i + 1, offset)};
  return out.from <= out.to and out.to <= font.count(in);
}

/// Goes through the generators of every zone of a preset or instrument
template <typename Fn> bool each_generator(const Font& font, Range bags, Table bag_table, Table gen_table, Fn fn)
{
  for (std::size_t b = bags.from; b < bags.to; ++b)
  {
    Range gens;
    if (!range_of(font, bag_table, b, 0, gen_table, gens))
    {
      return false;
    }
    for (std::size_t g = gens.from; g < gens.to; ++g)
    {
      fn(font.field(gen_table, g, 0), font.field(gen_table, g, 2));
    }
  }
  return true;
}

/// Which of a table is kept, and as what
struct Kept
{
  static constexpr std::uint16_t kNo = 0xFFFF;
  std::span<std::uint16_t> index;
  std::size_t count = 0;

  [[nodiscard]] bool want(std::size_t i)
  {
    if (i >= index.size())
    {
      return false;
    }
    index[i] = 0;
    return true;
  }
  /// Numbers what is wanted, in the order it was in
  void number()
  {
    for (std::uint16_t& i : index)
    {
      if (i != kNo)
      {
        i = static_cast<std::uint16_t>(count++);
      }
    }
  }
};

Kept make_kept(memory::Arena& arena, std::size_t n)
{
  return {.index = {memory::allocate<std::uint16_t>(arena, n, Kept::kNo), n}};
}

/// Writes into a block that is big enough
struct Writer
{
  std::span<std::byte> block;
  std::size_t at = 0;

  void bytes(Bytes from)
  {
    LVL_ASSERT_LE(at + from.size(), block.size());
    std::ranges::copy(from, block.begin() + static_cast<std::ptrdiff_t>(at));
    at += from.size();
  }
  void zeros(std::size_t n)
  {
    LVL_ASSERT_LE(at + n, block.size());
    std::memset(block.data() + at, 0, n);
    at += n;
  }
  void text(std::string_view s) { bytes(std::as_bytes(std::span{s})); }
  void u16(std::uint16_t v) { put(at, v, 2), at += 2; }
  void u32(std::uint32_t v) { put(at, v, 4), at += 4; }
  void put(std::size_t where, std::uint32_t v, std::size_t size)
  {
    LVL_ASSERT_LE(where + size, block.size());
    for (std::size_t i = 0; i < size; ++i)
    {
      block[where + i] = static_cast<std::byte>(v >> (8 * i) & 0xFFU);
    }
  }
  /// Begins a chunk, whose size <code>close</code> fills in
  [[nodiscard]] std::size_t open(std::string_view id)
  {
    text(id);
    u32(0);
    return at;
  }
  void close(std::size_t opened)
  {
    put(opened - 4, static_cast<std::uint32_t>(at - opened), 4);
    zeros((at - opened) % 2);
  }
};

/// What a chain of tables is made of: presets or instruments
struct Chain
{
  Table head;
  /// Of the first zone, in a record of <code>head</code>
  std::size_t bag_offset;
  Table bag;
  Table mod;
  Table gen;
  /// The generator that names what is in the next chain
  std::uint16_t link;
};
constexpr Chain kPresets{kPhdr, 24, kPbag, kPmod, kPgen, kGenInstrument};
constexpr Chain kInstruments{kInst, 20, kIbag, kImod, kIgen, kGenSample};

/// Writes the four tables of a chain, with only what is kept in them
void write_chain(Writer& w, const Font& font, const Chain& c, const Kept& kept, const Kept& linked)
{
  const std::size_t records = font.count(c.head) - 1;
  // Each table in turn, from the same walk over what is kept
  const auto each_kept = [&](auto fn) {
    for (std::size_t i = 0; i < records; ++i)
    {
      Range bags;
      if (kept.index[i] != Kept::kNo and range_of(font, c.head, i, c.bag_offset, c.bag, bags))
      {
        fn(i, bags);
      }
    }
  };
  std::size_t chunk = w.open(kTables[c.head].id);
  std::size_t bags_before = 0;
  each_kept([&](std::size_t i, Range bags) {
    const std::size_t start = w.at;
    w.bytes({font.record(c.head, i), kTables[c.head].record});
    w.put(start + c.bag_offset, static_cast<std::uint32_t>(bags_before), 2);
    bags_before += bags.to - bags.from;
  });
  const std::size_t last = w.at;
  w.bytes({font.record(c.head, records), kTables[c.head].record});
  w.put(last + c.bag_offset, static_cast<std::uint32_t>(bags_before), 2);
  w.close(chunk);

  chunk = w.open(kTables[c.bag].id);
  std::size_t gens_before = 0;
  std::size_t mods_before = 0;
  each_kept([&](std::size_t, Range bags) {
    for (std::size_t b = bags.from; b < bags.to; ++b)
    {
      w.u16(static_cast<std::uint16_t>(gens_before));
      w.u16(static_cast<std::uint16_t>(mods_before));
      Range r;
      gens_before += range_of(font, c.bag, b, 0, c.gen, r) ? r.to - r.from : 0;
      mods_before += range_of(font, c.bag, b, 2, c.mod, r) ? r.to - r.from : 0;
    }
  });
  w.u16(static_cast<std::uint16_t>(gens_before));
  w.u16(static_cast<std::uint16_t>(mods_before));
  w.close(chunk);

  chunk = w.open(kTables[c.mod].id);
  each_kept([&](std::size_t, Range bags) {
    for (std::size_t b = bags.from; b < bags.to; ++b)
    {
      Range r;
      if (range_of(font, c.bag, b, 2, c.mod, r) and r.from < r.to)
      {
        w.bytes({font.record(c.mod, r.from), (r.to - r.from) * kTables[c.mod].record});
      }
    }
  });
  w.zeros(kTables[c.mod].record);
  w.close(chunk);

  chunk = w.open(kTables[c.gen].id);
  each_kept([&](std::size_t, Range bags) {
    each_generator(font, bags, c.bag, c.gen, [&](std::uint16_t id, std::uint16_t value) {
      w.u16(id);
      w.u16((id == c.link) ? linked.index[value] : value);
    });
  });
  w.zeros(kTables[c.gen].record);
  w.close(chunk);
}

}  // namespace

void add_use(FontUse& use, const sound::Song& song)
{
  for (const sound::Element& e : song.all_elements())
  {
    if (e.type == sound::ElementType::kSoundfont)
    {
      use.add(
        static_cast<int>(e.params[sound::soundfont::kBank]), static_cast<int>(e.params[sound::soundfont::kProgram]));
    }
  }
}

Status trim_font(std::span<const std::byte> file, const FontUse& use, memory::Arena& arena, FontTrim& out)
{
  Font font;
  LVL_RETURN_IF_ERROR(parse(file, font));
  const std::size_t presets = font.count(kPhdr) - 1;
  const std::size_t instruments = font.count(kInst) - 1;
  const std::size_t samples = font.count(kShdr) - 1;
  // No more than it was, but for the silence after each sample and what the tables end with
  const std::size_t bound = file.size() + samples * (kGuardBytes + 2) + 4096;
  if (bound + 2 * (presets + instruments + samples) + 1024 > memory::available(arena))
  {
    return Status::error(
      "there is no memory for a soundfont of %zu MiB; start lvl with more (--memory)", file.size() >> 20);
  }
  Kept kept_presets = make_kept(arena, presets);
  Kept kept_instruments = make_kept(arena, instruments);
  Kept kept_samples = make_kept(arena, samples);

  const auto find = [&](int bank, int program) {
    std::size_t i = 0;
    while (i < presets and (font.field(kPhdr, i, 20) != program or font.field(kPhdr, i, 22) != bank))
    {
      ++i;
    }
    return i;
  };
  out = {};
  for (std::size_t at = 0; at < use.wanted.size(); ++at)
  {
    if (!use.wanted.test(at))
    {
      continue;
    }
    const auto bank = static_cast<int>(at / kFontPrograms);
    const auto program = static_cast<int>(at % kFontPrograms);
    // As sound::set_program does it
    std::size_t i = find(bank, program);
    if (i == presets)
    {
      i = (bank == sound::kDrumBank) ? find(bank, 0) : find(0, program);
    }
    out.missing += kept_presets.want(i) ? 0 : 1;
  }

  // What the presets play, and what that is made of
  bool whole = true;
  const auto follow = [&](const Chain& c, const Kept& from, Kept& to) {
    for (std::size_t i = 0; i < from.index.size(); ++i)
    {
      if (from.index[i] == Kept::kNo)
      {
        continue;
      }
      Range bags;
      whole = whole and range_of(font, c.head, i, c.bag_offset, c.bag, bags) and
        each_generator(font, bags, c.bag, c.gen, [&](std::uint16_t id, std::uint16_t value) {
                if (id == c.link)
                {
                  whole = to.want(value) and whole;
                }
              });
    }
  };
  follow(kPresets, kept_presets, kept_instruments);
  follow(kInstruments, kept_instruments, kept_samples);
  if (!whole)
  {
    return Status::error("not a soundfont that can be read: its tables name what is not in them");
  }
  kept_presets.number();
  kept_instruments.number();
  kept_samples.number();
  if (kept_presets.count == 0)
  {
    return Status::error("the soundfont has none of the instruments that are used");
  }

  Writer w{.block = {static_cast<std::byte*>(memory::allocate_bytes(arena, bound, 16)), bound}};
  const std::size_t riff = w.open("RIFF");
  w.text("sfbk");
  if (!font.info.empty())
  {
    // Whole, as it is where a font says whose it is
    const std::size_t info = w.open("LIST");
    w.bytes(font.info);
    w.close(info);
  }

  const std::size_t sdta = w.open("LIST");
  w.text("sdta");
  const std::size_t smpl = w.open("smpl");
  // Where each sample came to be, in the units its header has it in
  auto* const starts = memory::allocate<std::uint32_t>(arena, samples, 0U);
  for (std::size_t i = 0; i < samples; ++i)
  {
    if (kept_samples.index[i] == Kept::kNo)
    {
      continue;
    }
    const std::byte* const header = font.record(kShdr, i);
    const bool compressed = (read_u16(header + 44) & kCompressed) != 0;
    const std::size_t unit = compressed ? 1 : 2;
    const std::size_t from = unit * read_u32(header + 20);
    const std::size_t to = unit * read_u32(header + 24);
    if (from > to or to > font.samples.size())
    {
      return Status::error("not a soundfont that can be read: a sample is not in it");
    }
    w.zeros((w.at - smpl) % 2);
    starts[i] = static_cast<std::uint32_t>((w.at - smpl) / unit);
    w.bytes(font.samples.subspan(from, to - from));
    w.zeros(compressed ? 0 : kGuardBytes);
  }
  w.close(smpl);
  w.close(sdta);

  const std::size_t pdta = w.open("LIST");
  w.text("pdta");
  write_chain(w, font, kPresets, kept_presets, kept_instruments);
  write_chain(w, font, kInstruments, kept_instruments, kept_samples);
  const std::size_t shdr = w.open("shdr");
  for (std::size_t i = 0; i < samples; ++i)
  {
    if (kept_samples.index[i] == Kept::kNo)
    {
      continue;
    }
    const std::byte* const header = font.record(kShdr, i);
    const std::uint16_t type = read_u16(header + 44);
    const std::uint32_t start = read_u32(header + 20);
    const std::size_t at = w.at;
    w.bytes({header, kTables[kShdr].record});
    w.put(at + 20, starts[i], 4);
    w.put(at + 24, starts[i] + read_u32(header + 24) - start, 4);
    if ((type & kCompressed) == 0)
    {
      // Those of a compressed one are counted from its own start
      w.put(at + 28, starts[i] + read_u32(header + 28) - start, 4);
      w.put(at + 32, starts[i] + read_u32(header + 32) - start, 4);
    }
    // The other side of a stereo sample, if that is still there
    const std::size_t other = read_u16(header + 42);
    const bool paired = (type & kMono) == 0 and other < samples and kept_samples.index[other] != Kept::kNo;
    w.put(at + 42, paired ? kept_samples.index[other] : 0U, 2);
    w.put(at + 44, paired ? type : ((type & kCompressed) | kMono), 2);
  }
  w.bytes({font.record(kShdr, samples), kTables[kShdr].record});
  w.close(shdr);
  w.close(pdta);
  w.close(riff);

  out.file = w.block.first(w.at);
  out.presets = kept_presets.count;
  out.samples = kept_samples.count;
  return Status::okay();
}

}  // namespace lvl::audio
