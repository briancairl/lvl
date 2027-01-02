/**
 * @copyright 2026-present Brian Cairl
 *
 * @file file.hpp
 */
#pragma once

// C++ Standard Library
#include <cstddef>
#include <cstdio>
#include <string_view>

// LVL
#include "lvl/core/fixed_string.hpp"
#include "lvl/core/memory.hpp"
#include "lvl/core/status.hpp"

namespace lvl::file
{

/// True if <code>path</code> names an existing regular file
[[nodiscard]] bool exists(const char* path);

/// Size of the file at <code>path</code>, in bytes (fails if it cannot be opened)
Status size(const char* path, std::size_t& size);

/**
 * @brief Reads a whole file into <code>arena</code>
 *
 * The data is null-terminated (one byte beyond <code>size</code>) for convenience with text.
 */
Status read(const char* path, memory::Arena& arena, char*& data, std::size_t& size);

/// Reads at most <code>max_bytes</code> from the start of a file into <code>arena</code>; <code>total</code> is the
/// file's full size
Status read_prefix(
  const char* path,
  memory::Arena& arena,
  std::size_t max_bytes,
  char*& data,
  std::size_t& size,
  std::size_t& total);

/// Writes <code>size</code> bytes to <code>path</code>, via a temporary file renamed into place
Status write(const char* path, const void* data, std::size_t size);

/**
 * @brief Writes a file in pieces, atomically: data goes to "<path>.tmp", renamed over
 *        <code>path</code> by <code>commit()</code>. Destroying an uncommitted Writer removes the
 *        temporary file.
 */
class Writer
{
public:
  Writer() = default;
  ~Writer();

  Writer(const Writer&) = delete;
  Writer& operator=(const Writer&) = delete;

  /// Opens the temporary file for <code>path</code>
  Status open(const char* path);

  /// Appends bytes (errors are reported by commit)
  void write(const void* data, std::size_t size);

  /// Appends text
  void write(std::string_view text) { write(text.data(), text.size()); }

  /// Closes the temporary file and renames it into place
  Status commit();

private:
  std::FILE* file_ = nullptr;
  bool failed_ = false;
  Path path_;
  Path tmp_;
};

/**
 * @brief Reads pieces of a file from wherever they are in it, for one that is too big to have in memory
 */
class Reader
{
public:
  Reader() = default;
  ~Reader();

  Reader(const Reader&) = delete;
  Reader& operator=(const Reader&) = delete;

  Status open(const char* path);

  /// Size of the whole file, as it was when it was opened
  [[nodiscard]] std::size_t size() const { return size_; }

  /// Reads <code>size</code> bytes from <code>offset</code> on; false if not all of them are there
  [[nodiscard]] bool read(std::size_t offset, void* data, std::size_t size);

private:
  std::FILE* file_ = nullptr;
  std::size_t size_ = 0;
};

/// Extension of <code>path</code> including the dot (e.g. ".json"), or "" if none
[[nodiscard]] const char* extension(const char* path);

}  // namespace lvl::file
