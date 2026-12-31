/**
 * @copyright 2026-present Brian Cairl
 *
 * @file vorbis_heap.hpp
 *
 * Where stb_vorbis takes its memory from, which has no way of being told: miniaudio opens it without passing its own
 * allocator on.
 */
#pragma once

// LVL
#include "lvl/sound/memory.hpp"

namespace lvl::audio
{

/// Set around opening and closing a decoder, which is on one thread. Reading from one allocates nothing.
void set_vorbis_heap(sound::Heap* heap);

}  // namespace lvl::audio
