/**
 * @copyright 2026-present Brian Cairl
 *
 * @file miniaudio.cpp
 *
 * The one translation unit that has miniaudio's implementation, and stb_vorbis's for it to read Ogg files with.
 */

// C++ Standard Library
#include <cstddef>
#include <cstdlib>

// LVL
#include "vorbis_heap.hpp"

namespace lvl::audio
{
namespace
{
sound::Heap* vorbis_heap = nullptr;
}  // namespace

void set_vorbis_heap(sound::Heap* heap) { vorbis_heap = heap; }

namespace
{
[[nodiscard]] void* vorbis_allocate(std::size_t size)
{
  return (vorbis_heap == nullptr) ? nullptr : sound::heap_allocate(*vorbis_heap, size);
}

void vorbis_free(void* p)
{
  if (vorbis_heap != nullptr and p != nullptr)
  {
    sound::heap_free(*vorbis_heap, p);
  }
}

[[maybe_unused]] void* vorbis_resize(void* p, std::size_t size)
{
  return (vorbis_heap == nullptr) ? nullptr : sound::heap_resize(*vorbis_heap, p, size);
}
}  // namespace
}  // namespace lvl::audio

#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-value"
#endif

// miniaudio reads Ogg files if it can see stb_vorbis when its implementation is compiled
#define STB_VORBIS_HEADER_ONLY
#include <stb_vorbis.c>  // NOLINT

#define MA_NO_ENCODING
#define MA_NO_ENGINE
#define MA_NO_GENERATION
#define MA_NO_NODE_GRAPH
#define MA_NO_RESOURCE_MANAGER
#define MINIAUDIO_IMPLEMENTATION
#include <miniaudio.h>

#undef STB_VORBIS_HEADER_ONLY
#include <alloca.h>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#define malloc(size) ::lvl::audio::vorbis_allocate(size)
#define realloc(p, size) ::lvl::audio::vorbis_resize(p, size)
#define free(p) ::lvl::audio::vorbis_free(p)
#include <stb_vorbis.c>  // NOLINT
#undef malloc
#undef realloc
#undef free

#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
