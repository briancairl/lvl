/**
 * @copyright 2026-present Brian Cairl
 *
 * @file icon.hpp
 *
 * The editor's icon: a heightmap, a tile map and a collision map, stacked. It is drawn a character
 * per pixel, so that it can be changed here by hand. docs/icon.png and the favicon in
 * platform/web/shell.html are copies of it.
 */
#pragma once

// C++ Standard Library
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace lvl::editor::icon
{

using Rgba = std::array<std::uint8_t, 4>;

/// Color of one character of the drawings. Those of the sides are the darker ones under each layer's edge.
constexpr Rgba color_of(char pixel)
{
  switch (pixel)
  {
  case '0':
    return {112, 112, 116, 255};  // ground, height 0
  case '1':
    return {142, 142, 146, 255};  // ground, height 1
  case '2':
    return {174, 174, 178, 255};  // ground, height 2
  case '3':
    return {206, 206, 210, 255};  // ground, height 3
  case '4':
    return {236, 236, 240, 255};  // ground, height 4
  case '5':
    return {61, 61, 63, 255};  // ground, height 0, side
  case '6':
    return {78, 78, 80, 255};  // ground, height 1, side
  case '7':
    return {95, 95, 97, 255};  // ground, height 2, side
  case '8':
    return {113, 113, 115, 255};  // ground, height 3, side
  case 'D':
    return {36, 75, 33, 255};  // dark grass, side
  case 'G':
    return {53, 96, 39, 255};  // grass, side
  case 'O':
    return {61, 31, 41, 255};  // open, side
  case 'S':
    return {124, 107, 66, 255};  // sand, side
  case 'W':
    return {34, 72, 117, 255};  // water, side
  case 'X':
    return {124, 34, 34, 255};  // blocked, side
  case 'd':
    return {66, 138, 60, 255};  // dark grass
  case 'g':
    return {98, 176, 72, 255};  // grass
  case 'o':
    return {112, 58, 76, 255};  // open
  case 's':
    return {226, 196, 120, 255};  // sand
  case 'w':
    return {62, 132, 214, 255};  // water
  case 'x':
    return {226, 62, 62, 255};  // blocked
  default:
    return {0, 0, 0, 0};
  }
}

// clang-format off

/// For the smallest sizes, with two cells to a side of each layer
constexpr std::array<std::string_view, 16> kSmall{
  "......oooo......",
  "....oooooooo....",
  "..oooooooooooo..",
  "oooooooooooooooo",
  "oooooooxxooooooo",
  "..oooxxxxxxooo..",
  "..ggxxxxxxxxgg..",
  "ggggggxxxxgggggg",
  "gggggggwwggggggg",
  "..gggwwwwwwggg..",
  "..33wwwwwwww33..",
  "333333wwww333333",
  "3333333003333333",
  "..333000000333..",
  "....00000000....",
  "......0000......",
};

/// With four cells to a side
constexpr std::array<std::string_view, 32> kLarge{
  "..............xxxx..............",
  "............xxxxxxxx............",
  "..........xxxxxxxxxxxx..........",
  "........xxxxxxxxxxxxxxxx........",
  "......oooxxxxxxooxxxxxxooo......",
  "....oooooooxxooooooxxooooooo....",
  "..oooooooooooooooooooooooooooo..",
  "oooooooooooooooooooooooooooooooo",
  "oooooooooooooooooooooooooooooooo",
  "OOooooooooooooooooooooooooooooOO",
  "..OOoooooooxxooooooxxoooooooOO..",
  "....OOoooxxxxxxooxxxxxxoooOO....",
  "....ddOOxxxxxxxxxxxxxxxxOOgg....",
  "..gggdddXXxxxxxxxxxxxxXXgggddd..",
  "gggggggddgXXxxxxxxxxXXgggddddddd",
  "gggggggssgggXXxxxxXXgggssddddddd",
  "GGgggssssssggsXXXXsggssssssdddDD",
  "..GGssssssswwsssssswwsssssssDD..",
  "....SSssswwwwwwsswwwwwwsssSS....",
  "....44SSwwwwwwwwwwwwwwwwSS44....",
  "..333444WWwwwwwwwwwwwwWW444333..",
  "3333333443WWwwwwwwwwWW3443333333",
  "333333322333WWwwwwWW333223333333",
  "88333222222332WWWW23322222233388",
  "..8822222221122222211222222288..",
  "....772221111112211111122277....",
  "......77111111100111111177......",
  "........6611100000011166........",
  "..........660000000066..........",
  "............55000055............",
  "..............5555..............",
  "................................",
};

// clang-format on

/// RGBA pixels of a drawing, each of its characters <code>Scale</code> pixels wide and high
template <int Scale, std::size_t N> constexpr auto rasterize(const std::array<std::string_view, N>& drawing)
{
  constexpr std::size_t kSide = N * Scale;
  std::array<std::uint8_t, kSide * kSide * 4> pixels{};
  for (std::size_t i = 0; i < kSide * kSide; ++i)
  {
    const Rgba color = color_of(drawing[i / kSide / Scale][i % kSide / Scale]);
    for (std::size_t c = 0; c < color.size(); ++c)
    {
      pixels[i * 4 + c] = color[c];
    }
  }
  return pixels;
}

}  // namespace lvl::editor::icon
