/**
 * @copyright 2026-present Brian Cairl
 *
 * @file mask_brush.hpp
 *
 * What painting a mask over art comes down to, whatever the art is cut into: shared by the Split tiles window
 * and the Sprite snow masks one.
 */
#pragma once

// C++ Standard Library
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

// LVL
#include "lvl/core/image.hpp"
#include "lvl/core/logging.hpp"
#include "lvl/core/memory.hpp"
#include "lvl/editor/app.hpp"

namespace lvl::editor
{

/// How far apart two colours are, in [0, 1]: the largest difference over the four channels
inline float color_distance(const image::Rgba& a, const image::Rgba& b)
{
  const int dr = std::abs(static_cast<int>(a.r) - static_cast<int>(b.r));
  const int dg = std::abs(static_cast<int>(a.g) - static_cast<int>(b.g));
  const int db = std::abs(static_cast<int>(a.b) - static_cast<int>(b.b));
  const int da = std::abs(static_cast<int>(a.a) - static_cast<int>(b.a));
  return static_cast<float>(std::max({dr, dg, db, da})) / 255.0F;
}

/**
 * @brief How much of the snow a brush leaves where it paints a mask for it, or 255 where it takes the paint away
 *
 * What is painted is what takes snow away, and what is held is how much of it is left.
 */
inline std::uint8_t snow_left(const MaskBrush& brush, bool add)
{
  const float left = 1.0F - std::clamp(brush.strength, 0.0F, 1.0F);
  return add ? static_cast<std::uint8_t>(left * 255.0F + 0.5F) : std::uint8_t{255};
}

/**
 * @brief Writes <code>value</code> to the mask over the splash of colour that the pixel (x, y) of the art is in
 *
 * It floods in <em>atlas</em> space, whatever the art is cut into, because a thing drawn across several
 * pieces is contiguous across them. <code>mask_at(x, y)</code> is the byte of the mask for a pixel of the
 * atlas, or null for one that is not being worked on, which the flood cannot get into. Those bytes are all in
 * the <code>size</code> at <code>mask</code>, and at most <code>most</code> of them are ever given out.
 */
template <typename MaskAt>
void flood_mask(
  memory::Arena& scratch,
  const image::Image& atlas,
  int x,
  int y,
  float tolerance,
  std::uint8_t value,
  const std::uint8_t* mask,
  std::size_t size,
  std::size_t most,
  const MaskAt& mask_at)
{
  if (memory::available(scratch) < size + most * 2 * sizeof(std::int32_t) + 64)
  {
    LVL_LOG_WARN() << "Not enough memory to pick the pixels that touch; pick with \"Touching only\" off";
    return;
  }
  const image::Rgba want = atlas.at(x, y);
  memory::Scope scope{scratch};
  // One byte a pixel says whether the flood has already been here. The mask itself cannot serve: erasing
  // floods through pixels whose mask is being cleared
  auto* seen = memory::allocate<std::uint8_t>(scratch, size);
  std::fill_n(seen, size, std::uint8_t{0});
  auto* stack_x = memory::allocate<std::int32_t>(scratch, most);
  auto* stack_y = memory::allocate<std::int32_t>(scratch, most);
  std::size_t top = 0;

  const auto push = [&](int ax, int ay) {
    if (ax < 0 or ay < 0 or ax >= atlas.width or ay >= atlas.height or top >= most)
    {
      return;
    }
    std::uint8_t* m = mask_at(ax, ay);
    if (m == nullptr)
    {
      return;
    }
    std::uint8_t& been = seen[static_cast<std::size_t>(m - mask)];
    if (been != 0 or color_distance(atlas.at(ax, ay), want) > tolerance)
    {
      return;
    }
    been = 1;
    *m = value;
    stack_x[top] = ax;
    stack_y[top] = ay;
    ++top;
  };

  push(x, y);
  while (top > 0)
  {
    --top;
    const int ax = stack_x[top];
    const int ay = stack_y[top];
    // Four-connected: a diagonal touch is a corner, not a continuation, and eight-connected leaks
    // through the single-pixel gaps this art is full of
    push(ax + 1, ay);
    push(ax - 1, ay);
    push(ax, ay + 1);
    push(ax, ay - 1);
  }
}

}  // namespace lvl::editor
