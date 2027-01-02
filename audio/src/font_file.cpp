/**
 * @copyright 2026-present Brian Cairl
 *
 * @file font_file.cpp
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
#include <utility>

// LVL
#include "lvl/audio/font_file.hpp"
#include "lvl/core/file.hpp"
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
constexpr std::uint16_t kGenKeys = 43;
constexpr std::uint16_t kGenVelocities = 44;
constexpr std::uint16_t kGenSample = 53;
/// In a sample's type: it is an Ogg file, which an SF3 is of
constexpr std::uint16_t kCompressed = 0x30;
constexpr std::uint16_t kMono = 1;
/// A record that is not kept
constexpr std::uint16_t kNo = 0xFFFF;
/// Samples are copied this much at a time
constexpr std::size_t kCopyBytes = std::size_t{1} << 20;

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
};

struct TableDesc
{
  std::string_view id;
  std::size_t record;
};
constexpr std::array<TableDesc, kFontTables> kTables{{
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

/// What a font is read from
struct Source
{
  Bytes memory;
  file::Reader file;

  Status open(const FontFile& font)
  {
    memory = font.memory;
    return font.path.empty() ? Status::okay() : file.open(font.path.c_str());
  }
  [[nodiscard]] bool read(std::size_t at, std::byte* out, std::size_t size)
  {
    if (memory.empty())
    {
      return file.read(at, out, size);
    }
    if (at > memory.size() or size > memory.size() - at)
    {
      return false;
    }
    std::memcpy(out, memory.data() + at, size);
    return true;
  }
};

struct Chunk
{
  std::array<char, 4> id = {};
  /// Of its contents, in the file
  std::size_t at = 0;
  std::size_t size = 0;

  [[nodiscard]] std::string_view name() const { return {id.data(), id.size()}; }
  [[nodiscard]] std::size_t end() const { return at + size; }
};

/// Takes the next chunk from <code>at</code> on. False at <code>end</code>, or if it is cut short.
bool next_chunk(Source& source, std::size_t& at, std::size_t end, Chunk& out)
{
  std::array<std::byte, kHeaderBytes> header;
  if (at > end or end - at < kHeaderBytes or !source.read(at, header.data(), header.size()))
  {
    return false;
  }
  std::memcpy(out.id.data(), header.data(), out.id.size());
  out.at = at + kHeaderBytes;
  out.size = read_u32(header.data() + 4);
  if (out.size > end - out.at)
  {
    return false;
  }
  at = out.end();
  // An odd one should be padded, but not all are. No chunk's name begins with a zero.
  std::byte pad{};
  if (out.size % 2 != 0 and at < end and source.read(at, &pad, 1) and pad == std::byte{0})
  {
    ++at;
  }
  return true;
}

[[nodiscard]] std::size_t count(const FontFile& font, Table t) { return font.tables[t].size() / kTables[t].record; }

[[nodiscard]] const std::byte* record(const FontFile& font, Table t, std::size_t i)
{
  return font.tables[t].data() + i * kTables[t].record;
}

/// One of the 16-bit fields of a record
[[nodiscard]] std::uint16_t field(const FontFile& font, Table t, std::size_t i, std::size_t offset)
{
  return read_u16(record(font, t, i) + offset);
}

Status load_chunk(Source& source, const Chunk& chunk, memory::Arena& arena, Bytes& out)
{
  if (chunk.size + 64 > memory::available(arena))
  {
    return Status::error(
      "there is no memory for what the soundfont says of its instruments (%zu KiB); start lvl with more (--memory)",
      chunk.size >> 10);
  }
  auto* const data = static_cast<std::byte*>(memory::allocate_bytes(arena, std::max<std::size_t>(chunk.size, 1), 8));
  if (!source.read(chunk.at, data, chunk.size))
  {
    return Status::error("the soundfont could not be read");
  }
  out = {data, chunk.size};
  return Status::okay();
}

Status bad_font(const char* why) { return Status::error("not a soundfont that can be read: %s", why); }

/// Finds the samples and loads the rest
Status parse(Source& source, memory::Arena& arena, FontFile& font)
{
  std::size_t at = 0;
  Chunk riff;
  std::array<std::byte, 4> kind;
  const auto is_kind = [&kind](std::string_view id) { return std::memcmp(kind.data(), id.data(), id.size()) == 0; };
  if (
    !next_chunk(source, at, font.size, riff) or riff.name() != "RIFF" or riff.size < kind.size() or
    !source.read(riff.at, kind.data(), kind.size()) or !is_kind("sfbk"))
  {
    return bad_font("it has no RIFF header, or is cut short");
  }
  at = riff.at + kind.size();
  Chunk list;
  while (next_chunk(source, at, riff.end(), list))
  {
    if (list.name() != "LIST" or list.size < kind.size() or !source.read(list.at, kind.data(), kind.size()))
    {
      continue;
    }
    if (is_kind("INFO"))
    {
      LVL_RETURN_IF_ERROR(load_chunk(source, list, arena, font.info));
      continue;
    }
    std::size_t in_list = list.at + kind.size();
    Chunk part;
    while (next_chunk(source, in_list, list.end(), part))
    {
      if (is_kind("sdta") and part.name() == "smpl")
      {
        font.samples_at = part.at;
        font.samples_size = part.size;
      }
      for (std::size_t t = 0; is_kind("pdta") and t < kFontTables; ++t)
      {
        if (part.name() == kTables[t].id)
        {
          LVL_RETURN_IF_ERROR(load_chunk(source, part, arena, font.tables[t]));
        }
      }
    }
  }
  for (std::size_t t = 0; t < kFontTables; ++t)
  {
    // Each ends with a record that only says where the one before it ends. Without modulators there may be none.
    if (count(font, static_cast<Table>(t)) == 0 and t != kPmod and t != kImod)
    {
      return bad_font("one of its tables is missing");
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

bool range_of(const FontFile& font, Table t, std::size_t i, std::size_t offset, Table in, Range& out)
{
  if (i + 1 >= count(font, t))
  {
    return false;
  }
  out = {field(font, t, i, offset), field(font, t, i + 1, offset)};
  return out.from <= out.to and out.to <= count(font, in);
}

/// Where a sample is among the others, in bytes
struct SampleSpan
{
  bool compressed = false;
  std::uint64_t from = 0;
  std::uint64_t to = 0;
};

[[nodiscard]] SampleSpan sample_span(const FontFile& font, std::size_t i)
{
  const std::byte* const header = record(font, kShdr, i);
  const bool compressed = (read_u16(header + 44) & kCompressed) != 0;
  const std::uint64_t unit = compressed ? 1 : 2;
  return {compressed, unit * read_u32(header + 20), unit * read_u32(header + 24)};
}

/// Writes a font, or only counts how big it will be: what is inside a chunk is not known when it begins, so a font is
/// gone over once to count, and again to write
struct Writer
{
  enum class To : std::uint8_t
  {
    kNowhere,
    kMemory,
    kFile,
  };
  To to = To::kNowhere;
  std::span<std::byte> block;
  file::Writer* file = nullptr;
  std::array<std::uint32_t, kFontTables + 5> chunks = {};
  std::size_t at = 0;
  std::size_t begun = 0;

  void bytes(Bytes from)
  {
    switch (to)
    {
    case To::kNowhere:
      break;
    case To::kMemory:
      LVL_ASSERT_LE(at + from.size(), block.size());
      std::ranges::copy(from, block.begin() + static_cast<std::ptrdiff_t>(at));
      break;
    case To::kFile:
      file->write(from.data(), from.size());
      break;
    }
    at += from.size();
  }
  void zeros(std::size_t n)
  {
    static constexpr std::array<std::byte, kGuardBytes> kZeros = {};
    bytes(Bytes{kZeros}.first(n));
  }
  void text(std::string_view s) { bytes(std::as_bytes(std::span{s})); }
  void u16(std::uint16_t v)
  {
    const std::array out{static_cast<std::byte>(v & 0xFFU), static_cast<std::byte>(v >> 8U)};
    bytes(out);
  }
  void u32(std::uint32_t v)
  {
    u16(static_cast<std::uint16_t>(v & 0xFFFFU));
    u16(static_cast<std::uint16_t>(v >> 16U));
  }

  struct Open
  {
    std::size_t index;
    std::size_t at;
  };
  [[nodiscard]] Open open(std::string_view id)
  {
    text(id);
    u32(chunks[begun]);
    return {begun++, at};
  }
  void close(Open opened)
  {
    const auto size = static_cast<std::uint32_t>(at - opened.at);
    LVL_ASSERT(to == To::kNowhere or chunks[opened.index] == size) << "it was counted otherwise";
    chunks[opened.index] = size;
    zeros(size % 2);
  }
};

/// A record that is changed before it is written
struct Record
{
  std::array<std::byte, 46> data = {};
  std::size_t size = 0;

  Record(const FontFile& font, Table t, std::size_t i) : size{kTables[t].record}
  {
    std::memcpy(data.data(), record(font, t, i), size);
  }
  void put(std::size_t where, std::uint32_t v, std::size_t n)
  {
    for (std::size_t i = 0; i < n; ++i)
    {
      data[where + i] = static_cast<std::byte>(v >> (8 * i) & 0xFFU);
    }
  }
  operator Bytes() const { return Bytes{data}.first(size); }  // NOLINT: implicit by design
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

/// The notes that a zone is for
struct Zone
{
  std::uint16_t keys = 127U << 8U;
  std::uint16_t velocities = 127U << 8U;

  [[nodiscard]] static bool within(std::uint16_t range, int v) { return v >= (range & 0xFF) and v <= range >> 8U; }
  [[nodiscard]] bool plays(const FontNote* note) const
  {
    return note == nullptr or (within(keys, note->key) and within(velocities, note->velocity));
  }
};

/// Calls <code>fn(zone, index)</code> for everything that a preset or instrument names in the next chain. False if the
/// tables do not fit each other.
template <typename Fn> bool each_link(const FontFile& font, const Chain& c, std::size_t i, std::size_t linked, Fn fn)
{
  Range bags;
  if (!range_of(font, c.head, i, c.bag_offset, c.bag, bags))
  {
    return false;
  }
  // The first, if it names nothing, is what the others begin with
  Zone all;
  for (std::size_t b = bags.from; b < bags.to; ++b)
  {
    Range gens;
    if (!range_of(font, c.bag, b, 0, c.gen, gens))
    {
      return false;
    }
    Zone zone = all;
    bool names = false;
    for (std::size_t g = gens.from; g < gens.to; ++g)
    {
      const std::uint16_t id = field(font, c.gen, g, 0);
      const std::uint16_t value = field(font, c.gen, g, 2);
      if (id == kGenKeys)
      {
        zone.keys = value;
      }
      else if (id == kGenVelocities)
      {
        zone.velocities = value;
      }
      else if (id == c.link)
      {
        if (value >= linked)
        {
          return false;
        }
        names = true;
        fn(zone, value);
      }
    }
    if (b == bags.from and !names)
    {
      all = zone;
    }
  }
  return true;
}

using Kept = std::span<const std::uint16_t>;

/// Writes the four tables of a chain, with only what is kept in them
void write_chain(Writer& w, const FontFile& font, const Chain& c, Kept kept, Kept linked)
{
  const std::size_t records = count(font, c.head) - 1;
  // Each table in turn, from the same walk over what is kept
  const auto each_kept = [&](auto fn) {
    for (std::size_t i = 0; i < records; ++i)
    {
      Range bags;
      if (kept[i] != kNo and range_of(font, c.head, i, c.bag_offset, c.bag, bags))
      {
        fn(i, bags);
      }
    }
  };
  Writer::Open chunk = w.open(kTables[c.head].id);
  std::size_t bags_before = 0;
  const auto write_head = [&](std::size_t i) {
    Record r{font, c.head, i};
    r.put(c.bag_offset, static_cast<std::uint32_t>(bags_before), 2);
    w.bytes(r);
  };
  each_kept([&](std::size_t i, Range bags) {
    write_head(i);
    bags_before += bags.to - bags.from;
  });
  write_head(records);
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
        w.bytes({record(font, c.mod, r.from), (r.to - r.from) * kTables[c.mod].record});
      }
    }
  });
  w.zeros(kTables[c.mod].record);
  w.close(chunk);

  chunk = w.open(kTables[c.gen].id);
  each_kept([&](std::size_t, Range bags) {
    for (std::size_t b = bags.from; b < bags.to; ++b)
    {
      Range r;
      if (!range_of(font, c.bag, b, 0, c.gen, r))
      {
        continue;
      }
      for (std::size_t g = r.from; g < r.to; ++g)
      {
        const std::uint16_t id = field(font, c.gen, g, 0);
        const std::uint16_t value = field(font, c.gen, g, 2);
        w.u16(id);
        w.u16((id == c.link) ? linked[value] : value);
      }
    }
  });
  w.zeros(kTables[c.gen].record);
  w.close(chunk);
}

/// Everything but the samples themselves, which <code>write_samples</code> is called for
template <typename Fn> void write_all(Writer& w, const FontFile& font, const FontPlan& plan, Fn write_samples)
{
  const auto& [presets, instruments, samples] = plan.kept;
  const Writer::Open riff = w.open("RIFF");
  w.text("sfbk");
  if (!font.info.empty())
  {
    // Whole, as it is where a font says whose it is
    const Writer::Open info = w.open("LIST");
    w.bytes(font.info);
    w.close(info);
  }
  const Writer::Open sdta = w.open("LIST");
  w.text("sdta");
  const Writer::Open smpl = w.open("smpl");
  write_samples(smpl.at);
  w.close(smpl);
  w.close(sdta);

  const Writer::Open pdta = w.open("LIST");
  w.text("pdta");
  write_chain(w, font, kPresets, presets, instruments);
  write_chain(w, font, kInstruments, instruments, samples);
  const Writer::Open shdr = w.open("shdr");
  for (std::size_t i = 0; i < samples.size(); ++i)
  {
    if (samples[i] == kNo)
    {
      continue;
    }
    Record r{font, kShdr, i};
    const std::uint16_t type = read_u16(r.data.data() + 44);
    const std::uint32_t start = read_u32(r.data.data() + 20);
    if (plan.silent[i] != 0)
    {
      // From nowhere to nowhere, and the same for its loop
      r.put(20, 0, 4), r.put(24, 0, 4), r.put(28, 0, 4), r.put(32, 0, 4);
    }
    else
    {
      // Where the loop of a compressed one is, is counted from its own start
      for (const std::size_t at : {std::size_t{24}, std::size_t{28}, std::size_t{32}})
      {
        if (at == 24 or (type & kCompressed) == 0)
        {
          r.put(at, plan.starts[i] + read_u32(r.data.data() + at) - start, 4);
        }
      }
      r.put(20, plan.starts[i], 4);
    }
    // The other side of a stereo sample, if that is still there
    const std::size_t other = read_u16(r.data.data() + 42);
    const bool paired = (type & kMono) == 0 and other < samples.size() and samples[other] != kNo;
    r.put(42, paired ? samples[other] : 0U, 2);
    r.put(44, paired ? type : ((type & kCompressed) | kMono), 2);
    w.bytes(r);
  }
  w.bytes(Record{font, kShdr, samples.size()});
  w.close(shdr);
  w.close(pdta);
  w.close(riff);
}

Status write_to(Writer& w, const FontFile& font, const FontPlan& plan, memory::Arena& scratch, jobs::Progress* progress)
{
  w.chunks = plan.chunks;
  Source source;
  LVL_RETURN_IF_ERROR(source.open(font));
  if (kCopyBytes + 64 > memory::available(scratch))
  {
    return Status::error("there is no memory to copy samples with");
  }
  memory::Scope scope{scratch};
  auto* const buffer = static_cast<std::byte*>(memory::allocate_bytes(scratch, kCopyBytes, 16));
  const Kept samples = plan.kept[2];
  Status status = Status::okay();
  write_all(w, font, plan, [&](std::size_t begin) {
    for (std::size_t i = 0; i < samples.size() and status.ok; ++i)
    {
      if (samples[i] == kNo or plan.silent[i] != 0)
      {
        continue;
      }
      const SampleSpan s = sample_span(font, i);
      w.zeros((w.at - begin) % 2);
      for (std::uint64_t at = s.from; at < s.to and status.ok;)
      {
        const auto n = static_cast<std::size_t>(std::min<std::uint64_t>(s.to - at, kCopyBytes));
        if (progress != nullptr and progress->cancelled())
        {
          status = Status::error("cancelled");
        }
        else if (!source.read(font.samples_at + static_cast<std::size_t>(at), buffer, n))
        {
          status = Status::error("the soundfont could not be read: was it changed or taken away?");
        }
        w.bytes({buffer, n});
        at += n;
        if (progress != nullptr)
        {
          progress->advance(n);
        }
      }
      w.zeros(s.compressed ? 0 : kGuardBytes);
    }
    if (!status.ok)
    {
      // It is not going to be kept, but everything after it goes by what was counted
      w.to = Writer::To::kNowhere;
    }
  });
  LVL_ASSERT(!status.ok or w.at == plan.size) << "it was counted otherwise";
  return status;
}

[[nodiscard]] std::size_t find_exactly(const FontFile& font, int bank, int program)
{
  const auto at =
    std::ranges::find_if(font.presets, [=](const FontPreset& p) { return p.bank == bank and p.program == program; });
  return (at == font.presets.end()) ? kNoPreset : static_cast<std::size_t>(at - font.presets.begin());
}

/// Lists the presets, and works out how much there is of each
Status list_presets(FontFile& font, memory::Arena& arena)
{
  const std::size_t presets = count(font, kPhdr) - 1;
  const std::size_t instruments = count(font, kInst) - 1;
  const std::size_t samples = count(font, kShdr) - 1;
  if (presets * sizeof(FontPreset) + (instruments + samples) * 4 + 256 > memory::available(arena))
  {
    return Status::error("there is no memory to list %zu instruments; start lvl with more (--memory)", presets);
  }
  const std::span list{memory::allocate<FontPreset>(arena, presets, FontPreset{}), presets};
  font.presets = list;
  memory::Scope scope{arena};
  // The last preset that each was found in
  auto* const instrument_of = memory::allocate<std::uint32_t>(arena, instruments, 0U);
  auto* const sample_of = memory::allocate<std::uint32_t>(arena, samples, 0U);
  for (std::size_t i = 0; i < presets; ++i)
  {
    FontPreset& p = list[i];
    const auto* const name = reinterpret_cast<const char*>(record(font, kPhdr, i));
    p.name.assign({name, static_cast<std::size_t>(std::find(name, name + 20, '\0') - name)});
    p.program = field(font, kPhdr, i, 20);
    p.bank = field(font, kPhdr, i, 22);
    const auto mark = static_cast<std::uint32_t>(i + 1);
    bool whole = true;
    whole = each_link(
              font,
              kPresets,
              i,
              instruments,
              [&](const Zone&, std::uint16_t instrument) {
                if (std::exchange(instrument_of[instrument], mark) == mark)
                {
                  return;
                }
                const bool fits =
                  each_link(font, kInstruments, instrument, samples, [&](const Zone&, std::uint16_t sample) {
                    const SampleSpan s = sample_span(font, sample);
                    if (std::exchange(sample_of[sample], mark) != mark and s.to > s.from)
                    {
                      p.bytes += static_cast<std::size_t>(s.to - s.from);
                    }
                  });
                whole = whole and fits;
              }) and
      whole;
    if (!whole)
    {
      return bad_font("its tables name what is not in them");
    }
  }
  return Status::okay();
}

Status open_source(memory::Arena& arena, FontFile& out)
{
  Source source;
  LVL_RETURN_IF_ERROR(source.open(out));
  LVL_RETURN_IF_ERROR(parse(source, arena, out));
  return list_presets(out, arena);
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

Status open_font(const char* path, memory::Arena& arena, FontFile& out)
{
  out = {};
  LVL_RETURN_IF_ERROR(file::size(path, out.size));
  if (!out.path.assign(path))
  {
    return Status::error("path too long: '%s'", path);
  }
  return open_source(arena, out);
}

Status open_font(std::span<const std::byte> file, memory::Arena& arena, FontFile& out)
{
  out = {};
  out.memory = file;
  out.size = file.size();
  return file.empty() ? bad_font("it is empty") : open_source(arena, out);
}

std::size_t find_preset(const FontFile& font, int bank, int program)
{
  // As sound::set_program does it
  const std::size_t i = find_exactly(font, bank, program);
  return (i != kNoPreset)        ? i
    : (bank == sound::kDrumBank) ? find_exactly(font, bank, 0)
                                 : find_exactly(font, 0, program);
}

std::size_t pick_used(const FontFile& font, const FontUse& use, std::span<std::uint8_t> picked)
{
  LVL_ASSERT_EQ(picked.size(), font.presets.size());
  std::size_t missing = 0;
  for (std::size_t at = 0; at < use.wanted.size(); ++at)
  {
    if (!use.wanted.test(at))
    {
      continue;
    }
    const std::size_t i = find_preset(font, static_cast<int>(at / kFontPrograms), static_cast<int>(at % kFontPrograms));
    if (i == kNoPreset)
    {
      ++missing;
    }
    else
    {
      picked[i] = 1;
    }
  }
  return missing;
}

Status plan_font(
  const FontFile& font,
  std::span<const std::uint8_t> picked,
  memory::Arena& arena,
  FontPlan& out,
  const FontNote* note)
{
  out = {};
  const std::size_t presets = font.presets.size();
  LVL_ASSERT_EQ(picked.size(), presets);
  const std::size_t instruments = count(font, kInst) - 1;
  const std::size_t samples = count(font, kShdr) - 1;
  if (2 * (presets + instruments) + instruments + (2 + 4 + 1) * samples + 512 > memory::available(arena))
  {
    return Status::error("there is no memory to pick from %zu instruments; start lvl with more (--memory)", presets);
  }
  const auto make = [&arena](std::size_t n) { return std::span{memory::allocate<std::uint16_t>(arena, n, kNo), n}; };
  const std::span kept_presets = make(presets);
  const std::span kept_instruments = make(instruments);
  const std::span kept_samples = make(samples);
  const std::span starts{memory::allocate<std::uint32_t>(arena, samples, 0U), samples};
  const std::span silent{memory::allocate<std::uint8_t>(arena, samples, std::uint8_t{1}), samples};
  auto* const played = memory::allocate<std::uint8_t>(arena, instruments, std::uint8_t{0});

  // What the presets play, and what that is made of
  for (std::size_t i = 0; i < presets; ++i)
  {
    if (picked[i] == 0)
    {
      continue;
    }
    kept_presets[i] = 0;
    each_link(font, kPresets, i, instruments, [&](const Zone& zone, std::uint16_t instrument) {
      kept_instruments[instrument] = 0;
      played[instrument] |= zone.plays(note) ? 1 : 0;
    });
  }
  for (std::size_t i = 0; i < instruments; ++i)
  {
    if (kept_instruments[i] == kNo)
    {
      continue;
    }
    each_link(font, kInstruments, i, samples, [&](const Zone& zone, std::uint16_t sample) {
      kept_samples[sample] = 0;
      if (played[i] != 0 and zone.plays(note))
      {
        silent[sample] = 0;
      }
    });
  }
  for (const std::span kept : {kept_presets, kept_instruments, kept_samples})
  {
    std::uint16_t next = 0;
    for (std::uint16_t& i : kept)
    {
      i = (i == kNo) ? kNo : next++;
    }
  }
  out.kept = {kept_presets, kept_instruments, kept_samples};
  out.starts = starts;
  out.silent = silent;
  out.presets = static_cast<std::size_t>(std::ranges::count_if(kept_presets, [](std::uint16_t i) { return i != kNo; }));
  if (out.presets == 0)
  {
    return Status::error("no instruments are picked");
  }

  // Where each sample comes to be
  std::uint64_t end = 0;
  for (std::size_t i = 0; i < samples; ++i)
  {
    if (kept_samples[i] == kNo or silent[i] != 0)
    {
      continue;
    }
    const SampleSpan s = sample_span(font, i);
    if (s.from > s.to or s.to > font.samples_size)
    {
      return bad_font("a sample is not in it");
    }
    end += end % 2;
    starts[i] = static_cast<std::uint32_t>(end / (s.compressed ? 1 : 2));
    end += s.to - s.from + (s.compressed ? 0 : kGuardBytes);
    ++out.samples;
  }
  // The sizes in it are of 32 bits. Only samples that are in more than one of a font's instruments could make it that
  // big, and then only with what goes between them.
  if (end > 0xF0000000U)
  {
    return Status::error("a soundfont cannot be over 4 GiB");
  }
  Writer w;
  write_all(w, font, out, [&w, end](std::size_t) { w.at += static_cast<std::size_t>(end); });
  out.chunks = w.chunks;
  out.size = w.at;
  return Status::okay();
}

Status write_font(
  const FontFile& font,
  const FontPlan& plan,
  const char* path,
  memory::Arena& scratch,
  jobs::Progress* progress)
{
  file::Writer file;
  LVL_RETURN_IF_ERROR(file.open(path));
  Writer w{.to = Writer::To::kFile, .file = &file};
  LVL_RETURN_IF_ERROR(write_to(w, font, plan, scratch, progress));
  return file.commit();
}

Status write_font(const FontFile& font, const FontPlan& plan, memory::Arena& arena, std::span<const std::byte>& out)
{
  if (plan.size + kCopyBytes + 256 > memory::available(arena))
  {
    return Status::error("there is no memory for %zu MiB of a soundfont", plan.size >> 20);
  }
  const std::span block{static_cast<std::byte*>(memory::allocate_bytes(arena, plan.size, 16)), plan.size};
  Writer w{.to = Writer::To::kMemory, .block = block};
  LVL_RETURN_IF_ERROR(write_to(w, font, plan, arena, nullptr));
  out = block;
  return Status::okay();
}

}  // namespace lvl::audio
