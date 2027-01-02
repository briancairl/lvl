/**
 * @copyright 2026-present Brian Cairl
 *
 * @file grid_blob.cpp
 */

// C++ Standard Library
#include <array>
#include <cerrno>
#include <cstdio>
#include <filesystem>
#include <string>
#include <system_error>

// LVL
#include "lvl/core/format.hpp"
#include "lvl/core/grid_blob.hpp"

namespace lvl::grid_blob
{
namespace
{

constexpr char kMagic[4] = {'G', 'R', 'I', 'D'};
constexpr std::size_t kCountBytes = sizeof(std::uint32_t);

constexpr auto kChecksumTable = [] {
  std::array<std::uint32_t, 256> table{};
  for (std::uint32_t i = 0; i < 256; ++i)
  {
    std::uint32_t c = i;
    for (int bit = 0; bit < 8; ++bit)
    {
      c = (c & 1U) != 0 ? (c >> 1U) ^ 0xEDB88320U : c >> 1U;
    }
    table[i] = c;
  }
  return table;
}();

/// A name with no folder in it, which is all a link may give
bool is_name(std::string_view name)
{
  return !name.empty() and name.size() < BlobName::capacity() and name != "." and name != ".." and
    name.find_first_of(std::string_view{"/\\\0", 3}) == std::string_view::npos;
}

bool parse_checksum(std::string_view text, std::uint32_t& out)
{
  out = 0;
  for (const char c : text)
  {
    const int digit = (c >= '0' and c <= '9') ? c - '0' : ((c >= 'a' and c <= 'f') ? c - 'a' + 10 : -1);
    if (digit < 0)
    {
      return false;
    }
    out = (out << 4U) | static_cast<std::uint32_t>(digit);
  }
  return text.size() == 8;
}

/// What the names of all files of grids of a JSON file start with
Status prefix_for(std::string_view json_path, BlobName& out)
{
  const std::size_t slash = json_path.rfind('/');
  std::string_view stem = json_path.substr(slash == std::string_view::npos ? 0 : slash + 1);
  stem = stem.substr(0, stem.rfind('.'));
  // With room for what follows
  if (stem.empty() or !out.assign(stem) or out.size() + 1 + 8 + kExtension.size() > BlobName::kMaxLength)
  {
    return Status::error(
      "'%.*s' cannot have a file of grids named after it", static_cast<int>(stem.size()), stem.data());
  }
  for (std::size_t i = 0; out.data[i] != '\0'; ++i)
  {
    const auto c = static_cast<unsigned char>(out.data[i]);
    if (c < 0x20 or c >= 0x7F or c == '"' or c == '\\')
    {
      out.data[i] = '_';
    }
  }
  out.data[out.size()] = '.';
  return Status::okay();
}

/// An open file, closed when this goes
struct Input
{
  explicit Input(const char* path) : file{std::fopen(path, "rb")} {}
  ~Input()
  {
    if (file != nullptr)
    {
      std::fclose(file);
    }
  }
  Input(const Input&) = delete;
  Input& operator=(const Input&) = delete;

  std::FILE* file;
};

/// Files of grids that may have to go, and whether something was found to link to them
struct Candidates
{
  static constexpr std::size_t kMost = 16;
  BlobName names[kMost] = {};
  bool linked[kMost] = {};
  std::size_t count = 0;
};

/// Marks those that are named anywhere in a file; false if it cannot be read
bool find_links(const char* path, Candidates& candidates)
{
  const Input input{path};
  if (input.file == nullptr)
  {
    return false;
  }
  char buffer[4096];
  std::size_t kept = 0;
  while (true)
  {
    const std::size_t got = std::fread(buffer + kept, 1, sizeof(buffer) - kept, input.file);
    if (got == 0)
    {
      return std::ferror(input.file) == 0;
    }
    const std::string_view text{buffer, kept + got};
    for (std::size_t i = 0; i < candidates.count; ++i)
    {
      candidates.linked[i] = candidates.linked[i] or text.find(candidates.names[i].view()) != std::string_view::npos;
    }
    // A name may go across the end of this block
    kept = std::min(text.size(), BlobName::kMaxLength);
    std::memmove(buffer, buffer + text.size() - kept, kept);
  }
}

}  // namespace

std::string_view to_string(Type type)
{
  switch (type)
  {
  case Type::kU8:
    return "u8";
  case Type::kU16:
    return "u16";
  case Type::kI32:
    return "i32";
  case Type::kF32:
    return "f32";
  }
  return "?";
}

std::string_view to_string(Encoding encoding) { return encoding == Encoding::kRaw ? "raw" : "runs"; }

Status load(const Json& j, Link& link)
{
  link = Link{};
  json::Reader r;
  FixedString<8> type;
  FixedString<8> encoding;
  FixedString<16> checksum;
  std::array<int, 2> size = {};
  r.object(j, "grid");
  r.get(j, "blob", link.blob);
  r.get(j, "offset", link.offset);
  r.get(j, "bytes", link.bytes);
  r.get(j, "type", type);
  r.get(j, "size", size);
  r.get(j, "encoding", encoding);
  r.get(j, "checksum", checksum);
  LVL_RETURN_IF_ERROR(r.status);
  if (!is_name(link.blob.view()))
  {
    return Status::error("'%s' is not the name of a file in the same folder", link.blob.c_str());
  }
  bool known = false;
  for (const Type t : {Type::kU8, Type::kU16, Type::kI32, Type::kF32})
  {
    if (type == to_string(t))
    {
      link.type = t;
      known = true;
    }
  }
  if (!known)
  {
    return Status::error("a grid in '%s' has cells of an unknown type, '%s'", link.blob.c_str(), type.c_str());
  }
  if (encoding != to_string(Encoding::kRaw) and encoding != to_string(Encoding::kRuns))
  {
    return Status::error("a grid in '%s' has an unknown encoding, '%s'", link.blob.c_str(), encoding.c_str());
  }
  link.encoding = encoding == to_string(Encoding::kRuns) ? Encoding::kRuns : Encoding::kRaw;
  if (!parse_checksum(checksum.view(), link.checksum))
  {
    return Status::error("a grid in '%s' has '%s' for a checksum", link.blob.c_str(), checksum.c_str());
  }
  link.width = size[0];
  link.height = size[1];
  if (link.width < 1 or link.height < 1)
  {
    return Status::error("a grid in '%s' has no cells", link.blob.c_str());
  }
  const std::uint64_t count = static_cast<std::uint64_t>(link.width) * static_cast<std::uint64_t>(link.height);
  const std::uint64_t cell = cell_bytes(link.type);
  const bool possible = link.encoding == Encoding::kRaw ? link.bytes % cell == 0 and link.bytes / cell == count
                                                        : link.bytes > 0 and link.bytes % (cell + kCountBytes) == 0;
  if (!possible)
  {
    return Status::error(
      "a grid in '%s' has a number of bytes that one of %dx%d cells cannot have",
      link.blob.c_str(),
      link.width,
      link.height);
  }
  return Status::okay();
}

void save(Json& j, const Link& link)
{
  j = Json::object();
  json::write(j, "blob", link.blob);
  json::write(j, "offset", link.offset);
  json::write(j, "bytes", link.bytes);
  json::write(j, "type", FixedString<8>{to_string(link.type)});
  json::write(j, "size", std::array<int, 2>{link.width, link.height});
  json::write(j, "encoding", FixedString<8>{to_string(link.encoding)});
  json::write(j, "checksum", FixedString<16>{format<16>("%08x", static_cast<unsigned>(link.checksum))});
}

std::uint32_t add_to_checksum(std::uint32_t checksum, const void* data, std::size_t size)
{
  const auto* const bytes = static_cast<const unsigned char*>(data);
  checksum = ~checksum;
  for (std::size_t i = 0; i < size; ++i)
  {
    checksum = kChecksumTable[(checksum ^ bytes[i]) & 0xFFU] ^ (checksum >> 8U);
  }
  return ~checksum;
}

Status beside(std::string_view json_path, std::string_view name, Path& out)
{
  const std::size_t slash = json_path.rfind('/');
  const std::size_t folder = slash == std::string_view::npos ? 0 : slash + 1;
  if (folder + name.size() > Path::kMaxLength)
  {
    return Status::error(
      "path too long: '%.*s' in the folder of '%.*s'",
      static_cast<int>(name.size()),
      name.data(),
      static_cast<int>(json_path.size()),
      json_path.data());
  }
  out.assign(json_path.substr(0, folder));
  std::memcpy(out.data + folder, name.data(), name.size());
  return Status::okay();
}

Status name_for(std::string_view json_path, std::uint32_t contents, BlobName& out)
{
  LVL_RETURN_IF_ERROR(prefix_for(json_path, out));
  const BlobName prefix = out;
  out.assign(
    format<BlobName::capacity()>("%s%08x%s", prefix.c_str(), static_cast<unsigned>(contents), kExtension.data()));
  return Status::okay();
}

void remove_unlinked(const char* json_path, std::string_view keep)
{
  BlobName prefix;
  Path folder;
  if (!prefix_for(json_path, prefix).ok or !beside(json_path, ".", folder).ok)
  {
    return;
  }
  std::error_code ec;
  Candidates old;
  for (std::filesystem::directory_iterator it{folder.c_str(), ec}, end; !ec and it != end; it.increment(ec))
  {
    const std::string name = it->path().filename().string();
    std::uint32_t contents = 0;
    BlobName exact;
    if (
      old.count < Candidates::kMost and name != keep and name.size() == prefix.size() + 8 + kExtension.size() and
      parse_checksum(std::string_view{name}.substr(prefix.size(), 8), contents) and
      name_for(json_path, contents, exact).ok and name == exact.view())
    {
      old.names[old.count++] = exact;
    }
  }
  if (ec or old.count == 0)
  {
    return;
  }
  for (std::filesystem::directory_iterator it{folder.c_str(), ec}, end; !ec and it != end; it.increment(ec))
  {
    std::error_code unknown;
    if (it->path().extension() != kExtension and it->is_regular_file(unknown) and !find_links(it->path().c_str(), old))
    {
      return;
    }
  }
  if (ec)
  {
    return;
  }
  for (std::size_t i = 0; i < old.count; ++i)
  {
    Path path;
    if (!old.linked[i] and beside(json_path, old.names[i].view(), path).ok)
    {
      std::remove(path.c_str());
    }
  }
}

Status read(const char* json_path, const Link& link, void* cells)
{
  Path path;
  LVL_RETURN_IF_ERROR(beside(json_path, link.blob.view(), path));
  const char* const name = link.blob.c_str();

  const Input input{path.c_str()};
  if (input.file == nullptr)
  {
    return Status::error("cannot open '%s', which holds its cells: %s", name, std::strerror(errno));
  }
  char header[kHeaderBytes];
  std::uint32_t version = 0;
  std::uint64_t size = 0;
  if (
    std::fread(header, 1, kHeaderBytes, input.file) != kHeaderBytes or std::memcmp(header, kMagic, sizeof(kMagic)) != 0)
  {
    return Status::error("'%s' is not a file of grids", name);
  }
  std::memcpy(&version, header + 4, sizeof(version));
  std::memcpy(&size, header + 8, sizeof(size));
  if (version > kVersion)
  {
    return Status::error("'%s' was written by a newer editor (grids of version %u)", name, version);
  }
  std::size_t actual = 0;
  LVL_RETURN_IF_ERROR(file::size(path.c_str(), actual));
  if (actual != size)
  {
    return Status::error("'%s' is not as long as it says: it was cut off", name);
  }
  if (link.offset < kHeaderBytes or link.offset > size or link.bytes > size - link.offset)
  {
    return Status::error("'%s' ends before the grid that is looked for in it", name);
  }
  if (std::fseek(input.file, static_cast<long>(link.offset), SEEK_SET) != 0)
  {
    return Status::error("failed to read '%s'", name);
  }

  auto* const out = static_cast<char*>(cells);
  const std::size_t cell = cell_bytes(link.type);
  std::uint32_t checksum = 0;
  if (link.encoding == Encoding::kRaw)
  {
    const auto bytes = static_cast<std::size_t>(link.bytes);
    if (std::fread(out, 1, bytes, input.file) != bytes)
    {
      return Status::error("failed to read '%s'", name);
    }
    checksum = add_to_checksum(0, out, bytes);
  }
  else
  {
    const std::uint64_t count = static_cast<std::uint64_t>(link.width) * static_cast<std::uint64_t>(link.height);
    const std::size_t unit = cell + kCountBytes;
    char buffer[4096];
    const std::size_t block = sizeof(buffer) / unit * unit;
    std::uint64_t at = 0;
    for (std::uint64_t left = link.bytes; left > 0;)
    {
      const auto wanted = static_cast<std::size_t>(std::min<std::uint64_t>(left, block));
      if (std::fread(buffer, 1, wanted, input.file) != wanted)
      {
        return Status::error("failed to read '%s'", name);
      }
      checksum = add_to_checksum(checksum, buffer, wanted);
      left -= wanted;
      for (std::size_t i = 0; i < wanted; i += unit)
      {
        std::uint32_t run = 0;
        std::memcpy(&run, buffer + i + cell, kCountBytes);
        if (run > count - at)
        {
          return Status::error("'%s' has more cells than a grid of %dx%d", name, link.width, link.height);
        }
        for (const std::uint64_t end = at + run; at < end; ++at)
        {
          std::memcpy(out + at * cell, buffer + i, cell);
        }
      }
    }
    if (at != count)
    {
      return Status::error("'%s' has fewer cells than a grid of %dx%d", name, link.width, link.height);
    }
  }
  if (checksum != link.checksum)
  {
    return Status::error("'%s' has other cells in it than the ones that were saved", name);
  }
  return Status::okay();
}

void write_header(file::Writer& writer, std::uint64_t size)
{
  char header[kHeaderBytes];
  std::memcpy(header, kMagic, sizeof(kMagic));
  std::memcpy(header + 4, &kVersion, sizeof(kVersion));
  std::memcpy(header + 8, &size, sizeof(size));
  writer.write(header, kHeaderBytes);
}

}  // namespace lvl::grid_blob
