/**
 * @copyright 2026-present Brian Cairl
 *
 * @file make_font.cpp
 *
 * Writes a soundfont of plain tones to the path it is given, for //editor:up_down_test: three instruments and a drum
 * kit, so that there is something to choose and something to leave out.
 */

// C++ Standard Library
#include <cstdio>
#include <fstream>

// LVL
#include "fixtures.hpp"

int main(int argc, char** argv)
{
  if (argc != 2)
  {
    std::fprintf(stderr, "usage: make_font <path>\n");
    return 1;
  }
  const lvl::audio::test::Bytes font = lvl::audio::test::make_font({{0, 0}, {0, 5}, {0, 9}, {128, 0}});
  std::ofstream out{argv[1], std::ios::binary};
  out.write(reinterpret_cast<const char*>(font.data()), static_cast<std::streamsize>(font.size()));
  return out.good() ? 0 : 1;
}
