/**
 * @copyright 2026-present Brian Cairl
 *
 * @file grid_blob.hpp
 *
 * The cells of large grids, in a binary file beside the JSON that describes them.
 *
 * JSON links to a grid where it would otherwise have its cells as an array:
 *
 * @code
 * {"blob": "forest.9f3c21aa.grid", "offset": 16, "bytes": 3844, "type": "i32", "size": [31, 31],
 *  "encoding": "raw", "checksum": "0d4a1185"}
 * @endcode
 *
 * - "blob" names a file in the same folder. It is a name and not a path.
 * - "offset" and "bytes" say where in the file the grid is. One file holds any number of them.
 * - "type" is what a cell is: "u8", "u16", "i32" or "f32".
 * - "size" is [columns, rows]; cells go along the rows, from the first.
 * - "encoding" is "raw", which is the cells one after another, or "runs", which is a cell and then, as a
 *   u32, how many times over, and so on. There is nothing between them.
 * - "checksum" is the CRC-32 (zlib's) of the grid's bytes as they are in the file, in eight hex digits.
 *
 * The file starts with 16 bytes: "GRID", the version of this format as a u32, and the size of the whole
 * file as a u64, which is how one that was cut off is told. Everything in it is little-endian.
 *
 * The format is shared with briancairl/gft, which has a reader of its own (core/grid_blob there). Changing
 * it means changing both, and both test theirs against the same bytes, put together by hand.
 *
 * A grid is measured before it is written (see <code>measure</code>), so that everything about a file, its
 * name included, is known before any of it exists.
 */
#pragma once

// C++ Standard Library
#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string_view>
#include <type_traits>

// LVL
#include "lvl/core/file.hpp"
#include "lvl/core/fixed_string.hpp"
#include "lvl/core/json.hpp"
#include "lvl/core/status.hpp"

namespace lvl::grid_blob
{

static_assert(std::endian::native == std::endian::little, "cells are copied as they are in the file");

inline constexpr std::uint32_t kVersion = 1;
inline constexpr std::size_t kHeaderBytes = 16;
inline constexpr std::string_view kExtension = ".grid";

/// Name of a file of grids, which has no folder in it
using BlobName = FixedString<256>;

enum class Type : std::uint8_t
{
  kU8,
  kU16,
  kI32,
  kF32,
};

enum class Encoding : std::uint8_t
{
  kRaw,
  kRuns,
};

[[nodiscard]] std::string_view to_string(Type type);
[[nodiscard]] std::string_view to_string(Encoding encoding);

/// Bytes of one cell
[[nodiscard]] constexpr std::size_t cell_bytes(Type type)
{
  return type == Type::kU8 ? 1 : (type == Type::kU16 ? 2 : 4);
}

/// What JSON says of a grid
struct Link
{
  BlobName blob = {};
  std::uint64_t offset = 0;
  std::uint64_t bytes = 0;
  int width = 0;
  int height = 0;
  std::uint32_t checksum = 0;
  Type type = Type::kU8;
  Encoding encoding = Encoding::kRaw;
};

/// Reads a link, and checks that it has everything it needs and agrees with itself
Status load(const Json& j, Link& link);
void save(Json& j, const Link& link);

/// The CRC-32 of what <code>checksum</code> is of with <code>size</code> bytes more; 0 is that of nothing
[[nodiscard]] std::uint32_t add_to_checksum(std::uint32_t checksum, const void* data, std::size_t size);

/// Path of <code>name</code> in the folder of the JSON file <code>json_path</code>
Status beside(std::string_view json_path, std::string_view name, Path& out);

/**
 * @brief Name for the file with the grids of the JSON file <code>json_path</code>:
 *        <code>&lt;stem&gt;.&lt;contents&gt;.grid</code>
 *
 * It goes by what is in it, so that saving never writes over the file that the JSON on disk links to: until the
 * new JSON is in its place, the old one and all it links to are as they were. It has nothing in it that JSON
 * would have to escape.
 */
Status name_for(std::string_view json_path, std::uint32_t contents, BlobName& out);

/**
 * @brief Removes the files of grids that <code>json_path</code> has had before and nothing links to any more
 *
 * Only those that <code>name_for</code> could have named for it, other than <code>keep</code>, and only if no
 * file in the folder has that name anywhere in it: a copy made of a level's JSON, under whatever name, links to
 * the same cells. Nothing is removed if that cannot be found out.
 */
void remove_unlinked(const char* json_path, std::string_view keep);

/**
 * @brief Reads the cells of a grid
 *
 * @param json_path  the file the link is from, whose folder the blob is in
 * @param cells  where they go: as many as the link's size says, of its type
 *
 * Needs no memory but that: nothing here is staged. On failure <code>cells</code> may be partly written.
 */
Status read(const char* json_path, const Link& link, void* cells);

/// Writes what every file of grids starts with; <code>size</code> is that of the whole file
void write_header(file::Writer& writer, std::uint64_t size);

namespace detail
{

/// Gathers encoded bytes and hands them on a block at a time
template <typename SinkT> class Blocks
{
public:
  explicit Blocks(SinkT& sink) : sink_{sink} {}

  void put(std::uint32_t bits, std::size_t size)
  {
    if (size_ + size > sizeof(buffer_))
    {
      flush();
    }
    std::memcpy(buffer_ + size_, &bits, size);
    size_ += size;
  }

  void flush()
  {
    sink_(static_cast<const char*>(buffer_), size_);
    size_ = 0;
  }

private:
  SinkT& sink_;
  std::size_t size_ = 0;
  char buffer_[4096];
};

/// Calls <code>fn(bits, count)</code> for each run of cells that are the same
template <typename BitsT, typename FnT> void for_each_run(const Link& link, const BitsT& bits_of, FnT&& fn)
{
  std::uint32_t bits = bits_of(0, 0);
  std::uint32_t count = 0;
  for (int y = 0; y < link.height; ++y)
  {
    for (int x = 0; x < link.width; ++x)
    {
      const std::uint32_t next = bits_of(x, y);
      if (next != bits or count == std::numeric_limits<std::uint32_t>::max())
      {
        fn(bits, count);
        bits = next;
        count = 0;
      }
      ++count;
    }
  }
  fn(bits, count);
}

/// Passes the encoded bytes of a grid to <code>sink(data, size)</code>, in order
template <typename BitsT, typename SinkT> void encode(const Link& link, const BitsT& bits_of, SinkT&& sink)
{
  Blocks<std::remove_reference_t<SinkT>> out{sink};
  const std::size_t cell = cell_bytes(link.type);
  if (link.encoding == Encoding::kRuns)
  {
    for_each_run(link, bits_of, [&](std::uint32_t bits, std::uint32_t count) {
      out.put(bits, cell);
      out.put(count, sizeof(count));
    });
  }
  else
  {
    for (int y = 0; y < link.height; ++y)
    {
      for (int x = 0; x < link.width; ++x)
      {
        out.put(bits_of(x, y), cell);
      }
    }
  }
  out.flush();
}

}  // namespace detail

/**
 * @brief Works out how a grid is best encoded, and with that the size and checksum of it
 *
 * @param bits_of  <code>bits_of(x, y)</code> is a cell, as the bits that it has in the file
 *
 * <code>link</code> gets everything but its <code>blob</code> and <code>offset</code>, which are about the
 * file it goes into.
 */
template <typename BitsT> void measure(Link& link, Type type, int width, int height, const BitsT& bits_of)
{
  link = Link{.width = width, .height = height, .type = type};
  const std::size_t cell = cell_bytes(type);
  std::uint64_t runs = 0;
  detail::for_each_run(link, bits_of, [&](std::uint32_t, std::uint32_t) { ++runs; });
  const std::uint64_t as_runs = runs * (cell + sizeof(std::uint32_t));
  const std::uint64_t raw = static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height) * cell;
  link.encoding = as_runs < raw ? Encoding::kRuns : Encoding::kRaw;
  link.bytes = std::min(as_runs, raw);
  detail::encode(link, bits_of, [&link](const char* data, std::size_t size) {
    link.checksum = add_to_checksum(link.checksum, data, size);
  });
}

/// Writes a grid that was measured, with the same <code>bits_of</code>
template <typename BitsT> void write(file::Writer& writer, const Link& link, const BitsT& bits_of)
{
  detail::encode(link, bits_of, [&writer](const char* data, std::size_t size) { writer.write(data, size); });
}

}  // namespace lvl::grid_blob
