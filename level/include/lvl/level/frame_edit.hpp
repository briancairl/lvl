/**
 * @copyright 2026-present Brian Cairl
 *
 * @file frame_edit.hpp
 *
 * One collision box and one baseline, given to many frames of many sequences at once.
 *
 * gft reads a box and a sorting reach per frame, but almost nothing about them is per frame: a
 * character's box is the same on every frame of a walk, in all eight directions of it, and in the
 * run and the idle beside it. So an edit here is a set of <b>fields</b> written to a <b>pick</b> of
 * frames, and one call per sequence makes a batch of any size.
 *
 * Two things make that work over sheets that were cut differently:
 *
 * - <b>The layout of a sequence never gets in the way.</b> The frames of a grid, or of a repeated
 *   frame, share one set of fields, so editing some of them cuts it into smaller ones that say so,
 *   and pieces that come to agree again are joined back. A caller only ever counts frames.
 * - <b>Everything is measured from the frame's centre</b>, which is where gft puts the object. The
 *   files measure a box from the frame's top-left corner instead, so the same numbers mean a
 *   different place on a 16x26 frame than on a 64x64 one, and copying them across would not line up.
 */
#pragma once

// C++ Standard Library
#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

// LVL
#include "lvl/core/memory.hpp"
#include "lvl/core/status.hpp"
#include "lvl/level/sprite.hpp"

namespace lvl::level
{

/// A number of a frame that a batch may set, in pixels from the frame's centre
enum class FrameField : std::uint8_t
{
  /// Collision box: its left and top edges, then its size (whole pixels)
  kBoxX,
  kBoxY,
  kBoxWidth,
  kBoxHeight,
  /// Sorting: how far the drawn thing reaches left, right and up
  kReachLeft,
  kReachRight,
  kReachTop,
  /// Sorting: where it meets the ground, which is what gft sorts it by (<code>y_offset_max</code>)
  kBaseline,
};
inline constexpr std::size_t kFrameFieldCount = 8;

/// The value of <code>field</code> for every frame of <code>group</code>
[[nodiscard]] float frame_field(const FrameGroup& group, FrameField field);

/// Which fields to write, and what to; the rest of a frame is left alone
struct FrameEdit
{
  std::array<float, kFrameFieldCount> values = {};
  std::bitset<kFrameFieldCount> fields;
  /// Whether the frames say anything about sorting at all; setting a sorting field says true.
  /// False clears the four of them, which is how gft reads a frame with no "sorting"
  std::optional<bool> sorting;

  FrameEdit& set(FrameField field, float value)
  {
    values[static_cast<std::size_t>(field)] = value;
    fields.set(static_cast<std::size_t>(field));
    return *this;
  }
  [[nodiscard]] bool has(FrameField field) const { return fields.test(static_cast<std::size_t>(field)); }
};

/// The edit that gives other frames everything <code>group</code> says about its own
[[nodiscard]] FrameEdit frame_edit_of(const FrameGroup& group);

/// Writes <code>edit</code> to a group's shared fields; returns whether anything changed
bool apply_frame_edit(FrameGroup& group, const FrameEdit& edit);

/// Most frames of an animation that can be picked by number
inline constexpr std::size_t kMaxPickedFrames = 256;

/// How frames picked in one animation are found in another of a different length
enum class FrameAlign : std::uint8_t
{
  /// The frames of the same numbers; an animation too short to have one has nothing picked there
  kNumber,
  /// The frames the same part of the way through: the first is the first and the last is the last
  kStretch,
};

/**
 * @brief Which frames of an animation an edit is for, whatever its length
 *
 * <code>every</code> is every frame of however many there are. Otherwise the frames are picked out of
 * an animation <code>length</code> long and <code>align</code> says what that means for the others.
 */
struct FramePick
{
  bool every = true;
  FrameAlign align = FrameAlign::kNumber;
  std::size_t length = 0;
  std::bitset<kMaxPickedFrames> frames;

  /// Whether frame <code>index</code> of an animation <code>count</code> long is picked
  [[nodiscard]] bool has(std::size_t index, std::size_t count) const;
};

/// The same pick, said of an animation <code>count</code> long, for the picking to go on from there
[[nodiscard]] FramePick repick(const FramePick& pick, std::size_t count);

/// What the frames of a batch have in common
struct FrameSummary
{
  /// How many frames are picked, and how many of them carry a "sorting"
  std::size_t frames = 0;
  std::size_t sorted = 0;
  /// Each field's value in the first frame picked, and whether any other differs from it
  std::array<float, kFrameFieldCount> values = {};
  std::bitset<kFrameFieldCount> mixed;

  [[nodiscard]] float value(FrameField field) const { return values[static_cast<std::size_t>(field)]; }
  [[nodiscard]] bool is_mixed(FrameField field) const { return mixed.test(static_cast<std::size_t>(field)); }
};

/// Adds the picked frames of <code>sequence</code> to <code>summary</code>
void summarize_frames(
  const SpriteSheet& sheet,
  const SpriteSequence& sequence,
  const FramePick& pick,
  FrameSummary& summary);

/**
 * @brief Writes <code>edit</code> to the picked frames of sequence <code>index</code>
 *
 * A grid picked only in part is cut into smaller grids around the picked frames, each with its own
 * rectangle and speeds, and neighbouring grids that agree and carry one lattice on are joined. The
 * frames themselves -- how many, in what order, from where on the atlas, at what speed, drawn how far
 * off -- never change, and neither does a sequence whose picked frames already say what the edit does.
 *
 * @param scratch  working memory, rewound on return; not the arena the sheet lives in
 * @param changed  set to how many frames are now different
 *
 * @return an error, with the sheet untouched, if the pieces are more than a sheet may hold
 */
Status edit_frames(
  SpriteSheet& sheet,
  std::size_t index,
  const FramePick& pick,
  const FrameEdit& edit,
  memory::Arena& scratch,
  std::size_t* changed = nullptr);

/**
 * @brief A sequence's name without the direction it faces: "red_walk" of "red_walk_down_right"
 *
 * What says two sequences are the same animation (see <code>kDirectionSuffixes</code>). The whole name
 * where it ends in no direction.
 */
[[nodiscard]] std::string_view sequence_stem(std::string_view name);

}  // namespace lvl::level
