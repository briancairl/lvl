/**
 * @copyright 2026-present Brian Cairl
 *
 * @file sprite_paint.hpp
 *
 * Painting over the sprites of a sheet, an animation at a time: what the Sprite snow masks window and the sprite
 * half of the Split ground window have in common. What is painted is held for the whole atlas (SpritePaint).
 */
#pragma once

// C++ Standard Library
#include <cstddef>
#include <string_view>

// LVL
#include "internal.hpp"

namespace lvl::editor
{

/// What is being painted on, all of it in memory: found again each time, since a sheet may be edited
struct PaintedSheet
{
  level::SpriteSheet* sheet = nullptr;
  std::size_t index = 0;
  const SpriteAtlas* atlas = nullptr;
  /// The places in the atlas that the animation is drawn from, each once and none reaching out of it
  const level::PixelRect* frames = nullptr;
  std::size_t count = 0;
};

/// Lets go of the sheet and what was painted for it
void drop_sprite_paint(SpritePaint& w, memory::Arena& arena);

/**
 * @brief Takes the sheet and its first animation, or the one named, with <code>value</code> all over its atlas
 *
 * What was painted is let go of. False if the atlas cannot be had or there is no room for the paint, which leaves
 * the sheet named and nothing held, or in the last case none named, so as not to be tried again in every frame.
 */
bool take_sprite_paint(
  App& app,
  SpritePaint& w,
  memory::Arena& arena,
  std::string_view sheet,
  std::string_view sequence,
  std::uint8_t value);

/// The sheet held, with its atlas and the frames of the animation; false while there is none
bool find_painted(App& app, const SpritePaint& w, PaintedSheet& work);

/// Whether the sheet held is still the one it was: there, drawn from the same atlas, and of the same project
[[nodiscard]] bool is_same_sheet(const App& app, const SpritePaint& w);

/// What painting puts into a byte, and what taking the paint away again does
[[nodiscard]] std::uint8_t paint_value(const SpritePaint& w, bool add);

/// A combo of the sheets, calling <code>take(name)</code> with the one chosen, and one of the held one's animations
template <typename TakeT> void choose_painted(App& app, SpritePaint& w, const char* unwritten, const TakeT& take)
{
  const project::Project& pr = *app.project;
  ImGui::BeginDisabled(w.modified);
  ImGui::SetNextItemWidth(180.0F);
  if (ImGui::BeginCombo("Sheet", w.sheet.empty() ? "(none)" : w.sheet.c_str()))
  {
    for (std::size_t i = 0; i < pr.sprites.size(); ++i)
    {
      const level::SpriteSheet& sheet = pr.sprites[i];
      ImGui::PushID(static_cast<int>(i));
      if (ImGui::Selectable(sheet.name.c_str(), sheet.name == w.sheet))
      {
        take(sheet.name.view());
      }
      ImGui::PopID();
    }
    ImGui::EndCombo();
  }
  ImGui::EndDisabled();
  if (w.modified and ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
  {
    ImGui::SetTooltip("%s", unwritten);
  }

  const std::size_t index = project::find_sprite_sheet(pr, w.sheet.view());
  if (index == project::kNoSpriteSheet)
  {
    return;
  }
  ImGui::SameLine();
  ImGui::SetNextItemWidth(220.0F);
  if (ImGui::BeginCombo("Animation", w.sequence.empty() ? "(none)" : w.sequence.c_str()))
  {
    for (std::size_t i = 0; i < pr.sprites[index].sequences.size(); ++i)
    {
      const Name& name = pr.sprites[index].sequences[i].name;
      ImGui::PushID(static_cast<int>(i));
      if (ImGui::Selectable(name.c_str(), name == w.sequence))
      {
        w.sequence = name;
      }
      ImGui::PopID();
    }
    ImGui::EndCombo();
  }
}

/// The frames of the animation side by side with what is painted over them, to be painted on
void paint_frames(App& app, SpritePaint& w, const PaintedSheet& work);

/// Paints at a pixel of the atlas, which has to be in a frame of the animation: with the brush, or by colour
void paint_sprite(App& app, SpritePaint& w, int x, int y, bool add);

/// Whether the pixel of the atlas is one that what is painted there counts for
[[nodiscard]] bool counts_at(const SpritePaint& w, const PaintedSheet& work, int x, int y);

}  // namespace lvl::editor
