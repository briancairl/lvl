/**
 * @copyright 2026-present Brian Cairl
 *
 * @file piano_roll.cpp
 *
 * The notes of the open song: a piano roll for the elements that have clips, and a grid of steps for those that have
 * patterns. What editing does to the notes is //audio:song's; this is where the mouse and the keyboard ask for it.
 *
 * A drag is always done afresh to the notes as they were when it began (PianoRoll::before). That way it does not matter
 * how it got to where it is, and snapping never adds up.
 */

// C++ Standard Library
#include <algorithm>
#include <array>
#include <cmath>

// Dear ImGui
#include <imgui.h>
#include <imgui_internal.h>

// LVL
#include "lvl/audio/song_edit.hpp"
#include "songs.hpp"

namespace lvl::editor
{
namespace
{

using audio::PickedNote;
using sound::kTicksPerBeat;

constexpr float kRulerHeight = 20.0F;
constexpr float kVelocityHeight = 64.0F;
/// How near the end of a note is to be taken hold of there
constexpr float kEdge = 7.0F;
constexpr float kMinBeatWidth = 6.0F;
constexpr float kMaxBeatWidth = 400.0F;
constexpr float kMinRowHeight = 5.0F;
constexpr float kMaxRowHeight = 32.0F;
constexpr int kPitches = 128;

constexpr ImU32 kGridKey = IM_COL32(45, 50, 62, 255);
constexpr ImU32 kGridRoot = IM_COL32(56, 68, 96, 255);
constexpr ImU32 kLineBar = IM_COL32(120, 125, 140, 150);
constexpr ImU32 kLineBeat = IM_COL32(110, 115, 130, 75);
constexpr ImU32 kLineStep = IM_COL32(110, 115, 130, 32);
constexpr ImU32 kCursor = IM_COL32(255, 255, 255, 110);
constexpr ImU32 kPicked = IM_COL32(255, 214, 102, 255);
constexpr ImU32 kText = IM_COL32(190, 195, 205, 255);

struct GridSize
{
  const char* label;
  std::int32_t ticks;
};
constexpr std::array kGrids{
  GridSize{"1 beat", kTicksPerBeat},
  GridSize{"1/2 beat", kTicksPerBeat / 2},
  GridSize{"1/3 beat", kTicksPerBeat / 3},
  GridSize{"1/4 beat", kTicksPerBeat / 4},
  GridSize{"1/6 beat", kTicksPerBeat / 6},
  GridSize{"1/8 beat", kTicksPerBeat / 8},
  GridSize{"1/16 beat", kTicksPerBeat / 16}};

/// Where the notes are drawn
struct Roll
{
  ImVec2 min;
  ImVec2 max;
  float left = 0.0F;
  float top = 0.0F;
  float beat = 1.0F;
  float row = 1.0F;

  [[nodiscard]] float x(double tick) const
  {
    return min.x + (static_cast<float>(tick) - left) * beat / static_cast<float>(kTicksPerBeat);
  }
  /// The top of a pitch's row
  [[nodiscard]] float y(int pitch) const { return min.y + (top - static_cast<float>(pitch + 1)) * row; }
  [[nodiscard]] float tick(float at) const { return left + (at - min.x) * static_cast<float>(kTicksPerBeat) / beat; }
  [[nodiscard]] float pitch(float at) const { return top - (at - min.y) / row; }
};

[[nodiscard]] int to_pitch(float pitch) { return std::clamp(static_cast<int>(std::floor(pitch)), 0, kPitches - 1); }

/// Keeps the notes as they are, for a drag to be done to
void remember_notes(App& app)
{
  PianoRoll& r = app.song.roll;
  const auto notes = audio::read_notes(app.song.song, shown_clip(app), app.song.pick, app.memory.frame);
  std::ranges::copy(notes, r.before.begin());
  r.before_count = notes.size();
}

/// A copy of what was kept, with room for more
[[nodiscard]] std::span<PickedNote> before(App& app, std::size_t room = 0)
{
  const PianoRoll& r = app.song.roll;
  auto* const out = memory::allocate<PickedNote>(app.memory.frame, r.before_count + room, PickedNote{});
  std::ranges::copy(r.before.first(r.before_count), out);
  return {out, r.before_count + room};
}

void put_notes(App& app, std::span<PickedNote> notes, const char* what)
{
  SongWindow& w = app.song;
  const Status s = audio::write_notes(w.song, shown_clip(app), notes, w.pick, app.memory.frame);
  if (!s.ok)
  {
    w.message.assign(s.message.view().substr(0, 255));
    return;
  }
  song_changed(app, what);
}

/// Does something to the picked notes; false if there are none
template <typename Fn> bool edit_picked(App& app, const char* what, Fn fn)
{
  if (app.song.pick.none())
  {
    return false;
  }
  memory::Scope scope{app.memory.frame};
  const auto notes = audio::read_notes(app.song.song, shown_clip(app), app.song.pick, app.memory.frame);
  put_notes(app, fn(notes), what);
  return true;
}

void hear(App& app, const sound::Note& note)
{
  // Not for as long as a pad would go on, when it is only being put somewhere
  hear_note(app, app.song.notes, note.pitch, note.velocity, std::min(note.length, kTicksPerBeat));
}

void copy_picked(App& app)
{
  PianoRoll& r = app.song.roll;
  memory::Scope scope{app.memory.frame};
  const auto notes = audio::read_notes(app.song.song, shown_clip(app), app.song.pick, app.memory.frame);
  const audio::TickRange range = audio::range_of_picked(notes, r.grid);
  r.copied_count = 0;
  r.copied_length = range.to - range.from;
  for (PickedNote n : notes)
  {
    if (n.picked)
    {
      n.note.start -= range.from;
      r.copied[r.copied_count++] = n;
    }
  }
}

/// Adds the copied notes from <code>at</code> on, and picks them. Those past the end of the clip are left out.
void paste(App& app, std::int32_t at, const char* what)
{
  SongWindow& w = app.song;
  const PianoRoll& r = w.roll;
  memory::Scope scope{app.memory.frame};
  w.pick.reset();
  auto notes = audio::read_notes(w.song, shown_clip(app), w.pick, app.memory.frame, r.copied_count);
  const std::int32_t length = w.song.parts[w.scene][w.notes].clip.length;
  std::size_t n = notes.size() - r.copied_count;
  for (PickedNote note : r.copied.first(r.copied_count))
  {
    note.note.start += at;
    if (note.note.start < length)
    {
      notes[n++] = note;
    }
  }
  if (n == notes.size() - r.copied_count)
  {
    w.message.assign("There is no room for it before the end of the clip (Length)");
    return;
  }
  put_notes(app, notes.first(n), what);
}

// -------------------------------------------------------------------------------------------------
// Drawing
// -------------------------------------------------------------------------------------------------

void draw_grid(const App& app, const Roll& v, ImDrawList& draw, std::int32_t length)
{
  const sound::Song& song = app.song.song;
  draw.AddRectFilled(v.min, v.max, kGridBack);
  for (int p = to_pitch(v.pitch(v.max.y)); p <= to_pitch(v.pitch(v.min.y)); ++p)
  {
    const float y = v.y(p);
    if (sound::in_key(p, song.key))
    {
      const bool root = p % 12 == song.key.root % 12;
      draw.AddRectFilled(ImVec2{v.min.x, y}, ImVec2{v.max.x, y + v.row - 1.0F}, root ? kGridRoot : kGridKey);
    }
  }
  draw_beats(app, draw, v.min, v.max);
  // Nothing after the end of the clip is played
  const auto dim = [&](std::int32_t from) {
    const float x = std::max(v.min.x, v.x(from));
    if (x < v.max.x)
    {
      draw.AddRectFilled(ImVec2{x, v.min.y}, v.max, IM_COL32(0, 0, 0, 120));
      draw.AddLine(ImVec2{x, v.min.y}, ImVec2{x, v.max.y}, IM_COL32(230, 120, 110, 200), 2.0F);
    }
  };
  dim(song.one_shot ? std::min(length, song.length) : length);
}

[[nodiscard]] ImU32 note_color(const sound::Note& note, bool picked, bool played)
{
  const float loud = 0.45F + 0.55F * static_cast<float>(note.velocity) / 127.0F;
  const ImVec4 base = ImGui::ColorConvertU32ToFloat4(picked ? kPicked : IM_COL32(110, 180, 245, 255));
  return ImGui::ColorConvertFloat4ToU32(ImVec4{base.x * loud, base.y * loud, base.z * loud, played ? 1.0F : 0.35F});
}

void draw_notes(const App& app, const Roll& v, ImDrawList& draw, std::int32_t length)
{
  const SongWindow& w = app.song;
  const auto notes = sound::notes_of(w.song, w.scene, w.notes);
  for (std::size_t i = 0; i < notes.size(); ++i)
  {
    const sound::Note& n = notes[i];
    const float x0 = v.x(n.start);
    const float x1 = std::max(x0 + 3.0F, v.x(n.start + n.length));
    const float y = v.y(n.pitch);
    if (x1 < v.min.x or x0 > v.max.x or y + v.row < v.min.y or y > v.max.y)
    {
      continue;
    }
    const ImVec2 a{x0, y};
    const ImVec2 b{x1 - 1.0F, y + v.row - 1.0F};
    draw.AddRectFilled(a, b, note_color(n, w.pick.test(i), n.start < length), 2.0F);
    draw.AddRect(a, b, IM_COL32(0, 0, 0, 160), 2.0F);
    if (v.row >= 13.0F and x1 - x0 > 26.0F)
    {
      const char* const label = format<8>("%s%d", sound::kPitchNames[n.pitch % 12U], n.pitch / 12 - 1);
      draw.AddText(
        ImGui::GetFont(), std::min(13.0F, v.row - 1.0F), ImVec2{x0 + 3.0F, y}, IM_COL32(10, 12, 16, 230), label);
    }
  }
}

void draw_keys(const App& app, const Roll& v, ImDrawList& draw, float left, int hovered)
{
  for (int p = to_pitch(v.pitch(v.max.y)); p <= to_pitch(v.pitch(v.min.y)); ++p)
  {
    constexpr std::array kBlack{false, true, false, true, false, false, true, false, true, false, true, false};
    const float y = v.y(p);
    const bool black = kBlack[static_cast<std::size_t>(p % 12)];
    const ImU32 color = (p == hovered) ? kPicked : black ? IM_COL32(45, 46, 52, 255) : IM_COL32(215, 216, 220, 255);
    draw.AddRectFilled(ImVec2{left, y}, ImVec2{v.min.x - 1.0F, y + v.row - 1.0F}, color);
    if (p % 12 == 0 and v.row >= 8.0F)
    {
      draw.AddText(
        ImGui::GetFont(),
        std::min(13.0F, v.row),
        ImVec2{left + 4.0F, y},
        IM_COL32(30, 30, 36, 255),
        format<8>("C%d", p / 12 - 1));
    }
  }
  static_cast<void>(app);
}

void draw_ruler(const App& app, const Roll& v, ImDrawList& draw, float top)
{
  draw.AddRectFilled(ImVec2{v.min.x, top}, ImVec2{v.max.x, v.min.y - 1.0F}, IM_COL32(44, 46, 54, 255));
  draw_bar_numbers(app, draw, ImVec2{v.min.x, top}, ImVec2{v.max.x, v.min.y});
}

/// How hard each note is struck, as a stem in the strip under it
void draw_velocities(const App& app, const Roll& v, ImDrawList& draw, ImVec2 min, ImVec2 max, std::int32_t length)
{
  const SongWindow& w = app.song;
  draw.AddRectFilled(min, max, kGridBack);
  draw.AddLine(min, ImVec2{max.x, min.y}, kLineBar);
  const auto notes = sound::notes_of(w.song, w.scene, w.notes);
  const auto stem = [&](std::size_t i) {
    const float x = v.x(notes[i].start);
    if (x < min.x - 2.0F or x > max.x)
    {
      return;
    }
    const float y = max.y - (max.y - min.y - 4.0F) * static_cast<float>(notes[i].velocity) / 127.0F;
    const ImU32 color = note_color(notes[i], w.pick.test(i), notes[i].start < length);
    draw.AddLine(ImVec2{x + 1.0F, max.y}, ImVec2{x + 1.0F, y}, color, 2.0F);
    draw.AddCircleFilled(ImVec2{x + 1.0F, y}, 3.0F, color);
  };
  // What is picked goes on top, being what a drag here changes
  for (const bool picked : {false, true})
  {
    for (std::size_t i = 0; i < notes.size(); ++i)
    {
      if (w.pick.test(i) == picked)
      {
        stem(i);
      }
    }
  }
}

// -------------------------------------------------------------------------------------------------
// The mouse
// -------------------------------------------------------------------------------------------------

/// A button has gone down over the notes: says what dragging it will do
void begin_drag(App& app, const Roll& v, ImGuiMouseButton button)
{
  SongWindow& w = app.song;
  PianoRoll& r = w.roll;
  const ImGuiIO& io = ImGui::GetIO();
  r.drag_tick = v.tick(io.MousePos.x);
  r.drag_pitch = v.pitch(io.MousePos.y);
  r.dragged = false;
  r.heard = -1;
  if (button == ImGuiMouseButton_Middle)
  {
    r.drag = RollDrag::kPan;
    return;
  }
  if (button == ImGuiMouseButton_Right)
  {
    r.drag = RollDrag::kErase;
    return;
  }
  const auto notes = sound::notes_of(w.song, w.scene, w.notes);
  const std::size_t hit = audio::note_at(notes, to_tick(r.drag_tick), to_pitch(r.drag_pitch));
  if (io.KeyCtrl)
  {
    if (!io.KeyShift)
    {
      w.pick.reset();
    }
    r.drag = RollDrag::kBox;
    remember_notes(app);
    return;
  }
  if (hit != audio::kNoNote and io.KeyShift)
  {
    w.pick.flip(hit);
    return;
  }
  if (hit != audio::kNoNote)
  {
    if (!w.pick.test(hit))
    {
      w.pick.reset();
      w.pick.set(hit);
    }
    const sound::Note& n = notes[hit];
    const float end = v.x(n.start + n.length);
    // A short note is mostly for moving by
    const float edge = std::min(kEdge, (end - v.x(n.start)) * 0.35F);
    r.drag = (io.MousePos.x > end - edge) ? RollDrag::kResize : RollDrag::kMove;
    r.grabbed = (r.drag == RollDrag::kResize) ? n.start + n.length : n.start;
    r.length = n.length;
    r.velocity = n.velocity;
    r.heard = n.pitch;
    hear(app, n);
    remember_notes(app);
    return;
  }
  // Nothing there: a new one, which is all that is picked
  const std::int32_t start = audio::snap_down(to_tick(r.drag_tick), grid_of(app));
  if (start >= w.song.parts[w.scene][w.notes].clip.length)
  {
    w.message.assign("That is past the end of the clip. Make it longer (Length) to go on.");
    return;
  }
  w.pick.reset();
  r.grabbed = start;
  r.drag = RollDrag::kDraw;
  remember_notes(app);
}

void drag_notes(App& app, const Roll& v)
{
  SongWindow& w = app.song;
  PianoRoll& r = w.roll;
  const ImGuiIO& io = ImGui::GetIO();
  const float tick = v.tick(io.MousePos.x);
  const float pitch = v.pitch(io.MousePos.y);
  const std::int32_t length = w.song.parts[w.scene][w.notes].clip.length;
  const std::int32_t grid = grid_of(app);
  const ImGuiMouseButton button = (r.drag == RollDrag::kPan) ? ImGuiMouseButton_Middle
    : (r.drag == RollDrag::kErase)                           ? ImGuiMouseButton_Right
                                                             : ImGuiMouseButton_Left;
  const bool began = r.heard == -1 and r.drag == RollDrag::kDraw;
  // Not IsMouseDragging, which no longer says so in the frame that the button is let go in
  const ImVec2 clicked = io.MouseClickedPos[button];
  r.dragged = r.dragged or std::max(std::abs(io.MousePos.x - clicked.x), std::abs(io.MousePos.y - clicked.y)) >= 3.0F;
  memory::Scope scope{app.memory.frame};
  switch (r.drag)
  {
  case RollDrag::kDraw: {
    if (!began and !r.dragged)
    {
      break;
    }
    // As long as the last, unless it is dragged to another length
    std::int32_t long_for = r.length;
    if (r.dragged)
    {
      long_for = std::max(grid, audio::snap(to_tick(tick), grid) - r.grabbed);
    }
    const auto notes = before(app, 1);
    const sound::Note note{
      .start = r.grabbed,
      .length = std::max(1, long_for),
      .pitch = static_cast<std::uint8_t>(to_pitch(r.drag_pitch)),
      .velocity = static_cast<std::uint8_t>(r.velocity)};
    notes.back() = {note, true};
    put_notes(app, notes, "Draw note");
    if (began)
    {
      r.heard = note.pitch;
      hear(app, note);
    }
    break;
  }
  case RollDrag::kMove: {
    if (!r.dragged)
    {
      break;
    }
    const auto notes = before(app);
    // The note that is held goes to the grid, and the others keep their distance from it
    const auto by = static_cast<std::int32_t>(tick - r.drag_tick);
    const std::int32_t ticks = audio::snap(r.grabbed + by, grid) - r.grabbed;
    // Not until the mouse has gone somewhere to the side, or changing a note's pitch would put it on the grid
    const bool sideways = std::abs(by) * v.beat / static_cast<float>(kTicksPerBeat) > 3.0F;
    const int semitones = to_pitch(pitch) - to_pitch(r.drag_pitch);
    audio::move_picked(notes, sideways ? ticks : 0, semitones, length);
    put_notes(app, notes, "Move notes");
    if (const int heard = to_pitch(r.drag_pitch) + semitones; heard != r.heard)
    {
      r.heard = heard;
      hear(
        app,
        {.start = 0,
         .length = r.length,
         .pitch = static_cast<std::uint8_t>(heard),
         .velocity = static_cast<std::uint8_t>(r.velocity)});
    }
    break;
  }
  case RollDrag::kResize: {
    if (!r.dragged)
    {
      break;
    }
    const auto notes = before(app);
    const auto end = r.grabbed + static_cast<std::int32_t>(tick - r.drag_tick);
    audio::stretch_picked(notes, audio::snap(end, grid) - r.grabbed, std::min(grid, r.length));
    put_notes(app, notes, "Note length");
    break;
  }
  case RollDrag::kBox: {
    const auto was = before(app);
    w.pick.reset();
    for (std::size_t i = 0; i < was.size(); ++i)
    {
      w.pick.set(i, was[i].picked);
    }
    audio::pick_box(
      sound::notes_of(w.song, w.scene, w.notes),
      to_tick(r.drag_tick),
      to_tick(tick),
      to_pitch(r.drag_pitch),
      to_pitch(pitch),
      w.pick);
    break;
  }
  case RollDrag::kErase: {
    const std::size_t hit = audio::note_at(sound::notes_of(w.song, w.scene, w.notes), to_tick(tick), to_pitch(pitch));
    if (hit != audio::kNoNote)
    {
      w.pick.reset();
      w.pick.set(hit);
      static_cast<void>(edit_picked(app, "Erase notes", [](auto notes) { return audio::without_picked(notes); }));
    }
    break;
  }
  case RollDrag::kPan:
    r.left -= io.MouseDelta.x * static_cast<float>(kTicksPerBeat) / r.beat_width;
    r.top += io.MouseDelta.y / r.row_height;
    r.follow = r.follow and io.MouseDelta.x == 0.0F;
    break;
  case RollDrag::kNone:
  case RollDrag::kVelocity:
  case RollDrag::kSeek:
  case RollDrag::kSteps:
  case RollDrag::kCurve:
  case RollDrag::kCurveErase:
  case RollDrag::kCurvePan:
    break;
  }
  if (!ImGui::IsMouseDown(button))
  {
    // The next one drawn is as long as this one was made
    if ((r.drag == RollDrag::kDraw or r.drag == RollDrag::kResize) and r.dragged)
    {
      const auto notes = sound::notes_of(w.song, w.scene, w.notes);
      for (std::size_t i = 0; i < notes.size(); ++i)
      {
        if (w.pick.test(i))
        {
          r.length = notes[i].length;
          break;
        }
      }
    }
    r.drag = RollDrag::kNone;
  }
}

/// Sets how hard notes are struck by dragging over their stems: only the picked ones', if any are
void drag_velocity(App& app, const Roll& v, float top, float bottom)
{
  SongWindow& w = app.song;
  PianoRoll& r = w.roll;
  const ImVec2 mouse = ImGui::GetIO().MousePos;
  // All that was passed since the last frame, as the mouse can be faster than that
  const float from = std::min(mouse.x, mouse.x - ImGui::GetIO().MouseDelta.x) - 4.0F;
  const float to = std::max(mouse.x, mouse.x - ImGui::GetIO().MouseDelta.x) + 4.0F;
  const float loud = std::clamp((bottom - mouse.y) / (bottom - top - 4.0F), 0.0F, 1.0F);
  const auto velocity = static_cast<std::uint8_t>(std::clamp(std::lround(loud * 127.0F), 1L, 127L));
  memory::Scope scope{app.memory.frame};
  const auto notes = audio::read_notes(w.song, shown_clip(app), w.pick, app.memory.frame);
  bool changed = false;
  for (PickedNote& n : notes)
  {
    const float x = v.x(n.note.start);
    if (x >= from and x <= to and (n.picked or w.pick.none()) and n.note.velocity != velocity)
    {
      n.note.velocity = velocity;
      changed = true;
    }
  }
  if (changed)
  {
    r.velocity = velocity;
    put_notes(app, notes, "Velocity");
  }
  ImGui::SetTooltip("%d", velocity);
}

void wheel(App& app, const Roll& v)
{
  PianoRoll& r = app.song.roll;
  const ImGuiIO& io = ImGui::GetIO();
  if (io.MouseWheel == 0.0F and io.MouseWheelH == 0.0F)
  {
    return;
  }
  if (io.KeyCtrl and io.KeyShift)
  {
    const float at = v.pitch(io.MousePos.y);
    r.row_height = std::clamp(r.row_height * std::pow(1.15F, io.MouseWheel), kMinRowHeight, kMaxRowHeight);
    r.top = at + (io.MousePos.y - v.min.y) / r.row_height;
  }
  else if (io.KeyCtrl or io.KeyShift or io.MouseWheel == 0.0F)
  {
    wheel_time(r, io.MousePos.x - v.min.x);
  }
  else
  {
    r.top += io.MouseWheel * 3.0F;
  }
}

/// Keeps what is seen to where there is something to see
void clamp_view(PianoRoll& r, float height, std::int32_t length)
{
  const float rows = height / r.row_height;
  r.top = std::clamp(r.top, std::min(rows, static_cast<float>(kPitches)), static_cast<float>(kPitches));
  r.left = std::clamp(r.left, 0.0F, static_cast<float>(length));
}

/// Whether it is the notes that are being dragged over
[[nodiscard]] bool over_notes(RollDrag drag)
{
  switch (drag)
  {
  case RollDrag::kDraw:
  case RollDrag::kMove:
  case RollDrag::kResize:
  case RollDrag::kBox:
  case RollDrag::kErase:
  case RollDrag::kPan:
    return true;
  case RollDrag::kNone:
  case RollDrag::kVelocity:
  case RollDrag::kSeek:
  case RollDrag::kSteps:
  case RollDrag::kCurve:
  case RollDrag::kCurveErase:
  case RollDrag::kCurvePan:
    break;
  }
  return false;
}

/// Draws it over what room there is, but for so much at the bottom
void piano_roll(App& app, float below)
{
  SongWindow& w = app.song;
  PianoRoll& r = w.roll;
  const std::int32_t length = w.song.parts[w.scene][w.notes].clip.length;
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const ImVec2 room = ImGui::GetContentRegionAvail();
  const ImVec2 size{std::max(120.0F, room.x), std::max(kRulerHeight + kVelocityHeight + 60.0F, room.y - below)};
  const float height = size.y - kRulerHeight - kVelocityHeight;
  const float width = size.x - kGutterWidth;

  const float playing = playhead(app, length);
  if (r.follow and playing >= 0.0F and r.drag == RollDrag::kNone)
  {
    // A page at a time, as notes sliding by are hard to read
    const float seen = width * static_cast<float>(kTicksPerBeat) / r.beat_width;
    if (playing < r.left or playing > r.left + seen)
    {
      r.left = playing - seen * 0.05F;
    }
  }
  clamp_view(r, height, std::max(length, curve_length(app)));
  Roll v{
    .min = ImVec2{at.x + kGutterWidth, at.y + kRulerHeight},
    .max = ImVec2{at.x + size.x, at.y + kRulerHeight + height},
    .left = r.left,
    .top = r.top,
    .beat = r.beat_width,
    .row = r.row_height};
  r.origin_x = v.min.x;
  r.origin_y = v.min.y;
  ImDrawList& draw = *ImGui::GetWindowDrawList();
  draw.PushClipRect(at, ImVec2{at.x + size.x, at.y + size.y}, true);

  // The ruler, where playing starts from
  ImGui::SetCursorScreenPos(ImVec2{v.min.x, at.y});
  ImGui::InvisibleButton("##ruler", ImVec2{width, kRulerHeight});
  if (ImGui::IsItemActivated())
  {
    r.drag = RollDrag::kSeek;
  }
  if (r.drag == RollDrag::kSeek)
  {
    w.cursor = std::min(audio::snap(to_tick(v.tick(ImGui::GetIO().MousePos.x)), grid_of(app)), length - 1);
    if (!ImGui::IsItemActive())
    {
      r.drag = RollDrag::kNone;
      audio::seek_song(*app.sound.output, static_cast<double>(w.cursor));
    }
  }
  ImGui::SetItemTooltip("Click to play from there");

  // The keyboard, to try a note out
  int hovered = -1;
  ImGui::SetCursorScreenPos(ImVec2{at.x, v.min.y});
  ImGui::InvisibleButton("##keys", ImVec2{kGutterWidth, height});
  if (ImGui::IsItemHovered())
  {
    ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
    hovered = to_pitch(v.pitch(ImGui::GetIO().MousePos.y));
    wheel(app, v);
  }
  if (ImGui::IsItemActivated())
  {
    r.heard = -1;
  }
  if (ImGui::IsItemActive())
  {
    if (const int pitch = to_pitch(v.pitch(ImGui::GetIO().MousePos.y)); pitch != r.heard)
    {
      r.heard = pitch;
      hear_note(app, w.notes, pitch, r.velocity, kTicksPerBeat);
    }
  }

  // The notes
  ImGui::SetCursorScreenPos(v.min);
  ImGui::InvisibleButton(
    "##notes",
    ImVec2{width, height},
    ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
  const bool over = ImGui::IsItemHovered();
  if (over)
  {
    ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
    // Or holding it to leave the grid would end up in the menu bar
    ImGui::SetItemKeyOwner(ImGuiMod_Alt);
    hovered = to_pitch(v.pitch(ImGui::GetIO().MousePos.y));
    wheel(app, v);
  }
  if (r.drag == RollDrag::kNone and ImGui::IsItemActivated())
  {
    for (const ImGuiMouseButton button : {ImGuiMouseButton_Left, ImGuiMouseButton_Right, ImGuiMouseButton_Middle})
    {
      if (ImGui::IsMouseClicked(button))
      {
        begin_drag(app, v, button);
        break;
      }
    }
  }
  if (over_notes(r.drag))
  {
    drag_notes(app, v);
  }
  else if (over)
  {
    const sound::Song& song = w.song;
    const auto notes = sound::notes_of(song, w.scene, w.notes);
    const std::size_t hit = audio::note_at(notes, to_tick(v.tick(ImGui::GetIO().MousePos.x)), hovered);
    if (hit != audio::kNoNote)
    {
      const float end = v.x(notes[hit].start + notes[hit].length);
      const float edge = std::min(kEdge, (end - v.x(notes[hit].start)) * 0.35F);
      ImGui::SetMouseCursor(
        (ImGui::GetIO().MousePos.x > end - edge) ? ImGuiMouseCursor_ResizeEW : ImGuiMouseCursor_Hand);
    }
  }

  // How hard they are struck
  const ImVec2 low{v.min.x, v.max.y};
  const ImVec2 high{v.max.x, at.y + size.y};
  ImGui::SetCursorScreenPos(low);
  ImGui::InvisibleButton("##velocity", ImVec2{width, kVelocityHeight});
  if (ImGui::IsItemActivated())
  {
    r.drag = RollDrag::kVelocity;
  }
  if (r.drag == RollDrag::kVelocity)
  {
    drag_velocity(app, v, low.y, high.y);
    if (!ImGui::IsItemActive())
    {
      r.drag = RollDrag::kNone;
    }
  }

  draw.PushClipRect(v.min, v.max, true);
  draw_grid(app, v, draw, length);
  draw_notes(app, v, draw, length);
  if (r.drag == RollDrag::kBox)
  {
    const ImVec2 a{v.x(r.drag_tick), v.min.y + (v.top - r.drag_pitch) * v.row};
    const ImVec2 b = ImGui::GetIO().MousePos;
    const ImVec2 p0{std::min(a.x, b.x), std::min(a.y, b.y)};
    const ImVec2 p1{std::max(a.x, b.x), std::max(a.y, b.y)};
    draw.AddRectFilled(p0, p1, IM_COL32(255, 214, 102, 40));
    draw.AddRect(p0, p1, kPicked);
  }
  draw.PopClipRect();
  draw.PushClipRect(ImVec2{at.x, v.min.y}, ImVec2{v.min.x, v.max.y}, true);
  draw_keys(app, v, draw, at.x, hovered);
  draw.PopClipRect();
  draw.PushClipRect(ImVec2{v.min.x, at.y}, high, true);
  draw_ruler(app, v, draw, at.y);
  draw_velocities(app, v, draw, low, high, length);
  const float cursor = v.x(w.cursor);
  draw.AddTriangleFilled(
    ImVec2{cursor - 5.0F, at.y}, ImVec2{cursor + 5.0F, at.y}, ImVec2{cursor, at.y + 8.0F}, kCursor);
  draw.AddLine(ImVec2{cursor, at.y}, ImVec2{cursor, high.y}, kCursor);
  if (playing >= 0.0F)
  {
    draw.AddLine(ImVec2{v.x(playing), at.y}, ImVec2{v.x(playing), high.y}, kPlayhead, 2.0F);
  }
  draw.PopClipRect();
  draw.PopClipRect();
}

/// The controls over a piano roll
void roll_tools(App& app)
{
  SongWindow& w = app.song;
  PianoRoll& r = w.roll;
  sound::Clip& clip = w.song.parts[w.scene][w.notes].clip;
  const auto grid = std::ranges::find(kGrids, r.grid, &GridSize::ticks);
  ImGui::SetNextItemWidth(90.0F);
  if (ImGui::BeginCombo("Grid", (grid != kGrids.end()) ? grid->label : "?"))
  {
    for (const GridSize& g : kGrids)
    {
      if (ImGui::Selectable(g.label, g.ticks == r.grid))
      {
        r.grid = g.ticks;
      }
    }
    ImGui::EndCombo();
  }
  ImGui::SetItemTooltip("What notes are put on. Hold Alt to put them anywhere.");
  ImGui::SameLine();
  float beats = static_cast<float>(clip.length) / static_cast<float>(kTicksPerBeat);
  ImGui::SetNextItemWidth(80.0F);
  if (ImGui::DragFloat("Length", &beats, 0.25F, 0.25F, 4096.0F, "%.2f beats", ImGuiSliderFlags_AlwaysClamp))
  {
    // To a quarter of a beat, so that it still fits the others when it starts over
    clip.length = std::max(1, static_cast<std::int32_t>(std::lround(beats * 4.0F)) * kTicksPerBeat / 4);
    w.cursor = std::min(w.cursor, clip.length - 1);
    song_changed(app, "Clip length");
  }
  ImGui::SetItemTooltip("The clip starts over after this long. Notes past it are kept, but not played.");
  ImGui::SameLine();
  ImGui::BeginDisabled(clip.count == 0);
  if (ImGui::Button("Fit to notes"))
  {
    const std::int32_t length = audio::length_of_notes(sound::notes_of(w.song, w.scene, w.notes), r.grid);
    if (length != clip.length)
    {
      clip.length = length;
      w.cursor = std::min(w.cursor, clip.length - 1);
      song_changed(app, "Fit length to notes");
    }
  }
  ImGui::EndDisabled();
  ImGui::SetItemTooltip(
    "Make the clip as long as its notes: to the end of the last one, or the next line of the grid after it. Notes "
    "that were past the end are played again.");
  ImGui::SameLine();
  ImGui::BeginDisabled(w.pick.none());
  if (ImGui::Button("Quantize"))
  {
    const std::int32_t length = clip.length;
    static_cast<void>(edit_picked(app, "Quantize", [&r, length](auto notes) {
      audio::quantize_picked(notes, r.grid, length);
      return notes;
    }));
  }
  ImGui::EndDisabled();
  ImGui::SetItemTooltip("Put the start of the picked notes on the grid");
  ImGui::SameLine();
  if (ImGui::Button("Show all"))
  {
    show_clip(app);
  }
  ImGui::SameLine();
  ImGui::Checkbox("Follow", &r.follow);
  ImGui::SetItemTooltip("Keep what is playing in view");
  ImGui::SameLine();
  info_button(
    "roll",
    "Click where there is nothing to put a note there, and drag to make it longer. The next one is as long and as "
    "loud as the last one that was touched.\n\n"
    "Drag a note to move it, or its right end to change its length. With several picked, all of them follow.\n\n"
    "Ctrl+drag picks what is in a box (with Shift, as well as what was picked), Shift+click picks one more, and "
    "Escape none. Right-click, or right-drag, erases.\n\n"
    "Drag in the strip at the bottom for how hard notes are struck: only the picked ones, if any are.\n\n"
    "Arrow keys move what is picked, with Shift by an octave or a bar. Delete, Ctrl+A, Ctrl+C, Ctrl+X, Ctrl+V and "
    "Ctrl+D (again, after itself) do what they usually do. Pasting is from the cursor on the ruler.\n\n"
    "The wheel scrolls, with Shift sideways, with Ctrl it zooms, and with both it makes the rows taller. Drag with "
    "the middle button to move about.\n\n"
    "The lit rows are the ones in the song's key, the brighter ones its root.");
  ImGui::SameLine();
  ImGui::TextDisabled("%zu notes, %zu picked", static_cast<std::size_t>(clip.count), w.pick.count());
}

// -------------------------------------------------------------------------------------------------
// Steps
// -------------------------------------------------------------------------------------------------

constexpr std::array<const char*, 4> kDrumNames{"Kick", "Snare", "Hat", "Zap"};

[[nodiscard]] float param_of(const sound::Element& e, const char* name)
{
  const int i = sound::find_param(e.type, name);
  return (i >= 0) ? e.params[static_cast<std::size_t>(i)] : 1.0F;
}

/// What a sequencer or the drums play: a square for each step and row, the first row at the bottom
void step_grid(App& app, float below)
{
  SongWindow& w = app.song;
  PianoRoll& r = w.roll;
  const sound::Element& element = w.song.elements[w.notes];
  const sound::ElementDesc& desc = sound::describe(element.type);
  sound::Pattern& pattern = w.song.parts[w.scene][w.notes].pattern;
  const int length = std::clamp(static_cast<int>(param_of(element, "length")), 1, desc.steps);
  const int rate = std::max(1, static_cast<int>(param_of(element, "rate")));
  const float label = 60.0F;
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const ImVec2 room = ImGui::GetContentRegionAvail();
  const float cell = std::clamp((room.x - label) / static_cast<float>(desc.steps), 12.0F, 34.0F);
  const float row = std::clamp((room.y - below) / static_cast<float>(desc.rows), 14.0F, 34.0F);
  ImDrawList& draw = *ImGui::GetWindowDrawList();

  const auto row_y = [&](int k) { return at.y + static_cast<float>(desc.rows - 1 - k) * row; };
  ImGui::InvisibleButton(
    "##steps",
    ImVec2{label + cell * static_cast<float>(desc.steps), row * static_cast<float>(desc.rows)},
    ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
  r.step_width = cell;
  r.step_height = row;
  r.origin_x = at.x + label;
  r.origin_y = at.y;
  const ImVec2 mouse = ImGui::GetIO().MousePos;
  const int step = static_cast<int>(std::floor((mouse.x - at.x - label) / cell));
  const int k = desc.rows - 1 - static_cast<int>(std::floor((mouse.y - at.y) / row));
  const bool inside = step >= 0 and step < desc.steps and k >= 0 and k < desc.rows;
  const auto hear_row = [&](int which) {
    // The drums have no velocity to go by, only a gain
    const bool drums = element.type == sound::ElementType::kDrums;
    hear_note(app, w.notes, which, drums ? 100 : static_cast<int>(param_of(element, "velocity")), kTicksPerBeat / rate);
  };
  if (ImGui::IsItemActivated())
  {
    if (inside)
    {
      r.drag = RollDrag::kSteps;
      r.step_on = !ImGui::IsMouseClicked(ImGuiMouseButton_Right) and !pattern.test(step, k);
      r.heard = -1;
    }
    else if (mouse.x < at.x + label and k >= 0 and k < desc.rows)
    {
      hear_row(k);
    }
  }
  if (r.drag == RollDrag::kSteps)
  {
    // The steps between this frame's and the last's too, or a quick drag would leave holes
    const int from = std::clamp(
      static_cast<int>(std::floor((mouse.x - ImGui::GetIO().MouseDelta.x - at.x - label) / cell)), 0, desc.steps - 1);
    const int to = std::clamp(step, 0, desc.steps - 1);
    const int which = std::clamp(k, 0, desc.rows - 1);
    for (int s = std::min(from, to); s <= std::max(from, to); ++s)
    {
      if ((s == to or !ImGui::IsItemActivated()) and pattern.test(s, which) != r.step_on)
      {
        sound::set_step(pattern, element.type, s, which, r.step_on);
        song_changed(app, r.step_on ? "Add steps" : "Remove steps");
        if (r.step_on and r.heard != which)
        {
          r.heard = which;
          hear_row(which);
        }
      }
    }
    if (!ImGui::IsItemActive())
    {
      r.drag = RollDrag::kNone;
    }
  }

  const audio::SongPosition now = audio::song_position(*app.sound.output);
  const int playing = (now.playing and now.scene == w.scene)
    ? static_cast<int>(static_cast<std::int64_t>(now.tick * rate / kTicksPerBeat) % length)
    : -1;
  for (int i = 0; i < desc.rows; ++i)
  {
    const float y = row_y(i);
    FixedString<16> name;
    if (element.type == sound::ElementType::kDrums)
    {
      name = kDrumNames[static_cast<std::size_t>(i) % kDrumNames.size()];
    }
    else
    {
      const int pitch = sound::degree_to_pitch(i, static_cast<int>(param_of(element, "octave")), w.song.key);
      name = format<16>("%s%d", sound::kPitchNames[static_cast<std::size_t>(pitch % 12)], pitch / 12 - 1);
    }
    draw.AddText(
      ImVec2{at.x + 2.0F, y + (row - ImGui::GetFontSize()) * 0.5F}, ImGui::GetColorU32(ImGuiCol_Text), name.c_str());
    for (int s = 0; s < desc.steps; ++s)
    {
      const float x = at.x + label + static_cast<float>(s) * cell;
      const bool on = pattern.test(s, i);
      const bool played = s < length;
      const bool beat = (s / rate) % 2 == 0;
      ImU32 color = on ? IM_COL32(110, 180, 245, 255) : beat ? IM_COL32(58, 62, 74, 255) : IM_COL32(44, 47, 56, 255);
      if (s == playing)
      {
        color = on ? kPlayhead : IM_COL32(90, 84, 62, 255);
      }
      if (!played)
      {
        color = (color & ~IM_COL32_A_MASK) | (static_cast<ImU32>(on ? 90 : 60) << IM_COL32_A_SHIFT);
      }
      draw.AddRectFilled(ImVec2{x + 1.0F, y + 1.0F}, ImVec2{x + cell - 1.0F, y + row - 1.0F}, color, 2.0F);
    }
  }
}

}  // namespace

audio::ClipRef shown_clip(const App& app) { return {.scene = app.song.scene, .element = app.song.notes}; }

std::int32_t to_tick(float tick)
{
  return static_cast<std::int32_t>(std::clamp(tick, 0.0F, static_cast<float>(sound::kMaxTicks / 2)));
}

std::int32_t grid_of(const App& app) { return ImGui::GetIO().KeyAlt ? 1 : app.song.roll.grid; }

void draw_beats(const App& app, ImDrawList& draw, ImVec2 min, ImVec2 max)
{
  const PianoRoll& r = app.song.roll;
  const float scale = r.beat_width / static_cast<float>(kTicksPerBeat);
  const std::int32_t bar = kTicksPerBeat * std::max(1, app.song.song.beats_per_bar);
  // As fine as can be told apart
  std::int32_t step = r.grid;
  while (static_cast<float>(step) * scale < 6.0F and step < bar)
  {
    step = (step < kTicksPerBeat) ? kTicksPerBeat : bar;
  }
  for (std::int32_t t = audio::snap_down(to_tick(r.left), step);; t += step)
  {
    const float x = min.x + (static_cast<float>(t) - r.left) * scale;
    if (x >= max.x)
    {
      break;
    }
    if (x >= min.x)
    {
      draw.AddLine(
        ImVec2{x, min.y},
        ImVec2{x, max.y},
        (t % bar == 0)               ? kLineBar
          : (t % kTicksPerBeat == 0) ? kLineBeat
                                     : kLineStep);
    }
  }
}

void draw_bar_numbers(const App& app, ImDrawList& draw, ImVec2 min, ImVec2 max)
{
  const PianoRoll& r = app.song.roll;
  const float scale = r.beat_width / static_cast<float>(kTicksPerBeat);
  const std::int32_t bar = kTicksPerBeat * std::max(1, app.song.song.beats_per_bar);
  // Every so many bars, so that the numbers do not run into each other
  std::int32_t step = bar;
  while (static_cast<float>(step) * scale < 34.0F)
  {
    step *= 2;
  }
  for (std::int32_t t = audio::snap_down(to_tick(r.left), step);; t += step)
  {
    const float x = min.x + (static_cast<float>(t) - r.left) * scale;
    if (x >= max.x)
    {
      break;
    }
    draw.AddLine(ImVec2{x, min.y}, ImVec2{x, max.y}, kLineBar);
    draw.AddText(ImVec2{x + 3.0F, min.y + 2.0F}, kText, format<16>("%d", t / bar + 1));
  }
}

void wheel_time(PianoRoll& r, float mouse)
{
  const ImGuiIO& io = ImGui::GetIO();
  const float ticks = static_cast<float>(kTicksPerBeat) * 60.0F / r.beat_width;
  if (io.KeyCtrl)
  {
    const float at = r.left + mouse * static_cast<float>(kTicksPerBeat) / r.beat_width;
    r.beat_width = std::clamp(r.beat_width * std::pow(1.2F, io.MouseWheel), kMinBeatWidth, kMaxBeatWidth);
    r.left = at - mouse * static_cast<float>(kTicksPerBeat) / r.beat_width;
  }
  else
  {
    r.left -= io.MouseWheel * ticks;
  }
  r.left -= io.MouseWheelH * ticks;
}

float playhead(const App& app, std::int32_t length)
{
  const audio::SongPosition at = audio::song_position(*app.sound.output);
  if (!at.playing or at.scene != app.song.scene)
  {
    return -1.0F;
  }
  return static_cast<float>(std::fmod(at.tick, static_cast<double>(std::max(1, length))));
}

void show_clip(App& app)
{
  SongWindow& w = app.song;
  PianoRoll& r = w.roll;
  r.left = 0.0F;
  if (w.notes >= w.song.element_count)
  {
    return;
  }
  const auto notes = sound::notes_of(w.song, w.scene, w.notes);
  if (notes.empty())
  {
    // Around the middle C, more or less
    r.top = 80.0F;
    return;
  }
  const auto [low, high] = std::ranges::minmax(notes, {}, &sound::Note::pitch);
  const float middle = static_cast<float>(low.pitch + high.pitch) * 0.5F;
  // Some two octaves are seen in a window of the usual size, or as many as the notes take up
  r.top = std::max(static_cast<float>(high.pitch) + 3.0F, middle + 13.0F);
}

void notes_view(App& app)
{
  SongWindow& w = app.song;
  if (w.notes >= w.song.element_count)
  {
    ImGui::TextDisabled("Nothing here plays notes. Add a lane, or a piano roll, a sequencer or drums.");
    curve_lane(app, false);
    return;
  }
  const sound::Element& element = w.song.elements[w.notes];
  ImGui::AlignTextToFramePadding();
  ImGui::Text("%s", element.name.c_str());
  ImGui::SameLine();
  if (element.type == sound::ElementType::kPianoRoll)
  {
    w.notes_shown = true;
    roll_tools(app);
    piano_roll(app, curve_lane_height(app));
    curve_lane(app, true);
    return;
  }
  sound::Pattern& pattern = w.song.parts[w.scene][w.notes].pattern;
  ImGui::BeginDisabled(pattern.empty());
  if (ImGui::Button("Clear"))
  {
    pattern = {};
    song_changed(app, "Clear steps");
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  info_button(
    "steps",
    "Click a square to turn a step on or off, or drag over several. Right-dragging turns them off. Clicking the name "
    "of a row plays it.\n\n"
    "How many steps there are before it starts over, and how many go into a beat, are \"length\" and \"rate\" on the "
    "left. The rows of a sequencer are steps of the song's key, and it plays one of them at a time.");
  step_grid(app, curve_lane_height(app));
  curve_lane(app, false);
}

bool notes_shortcuts(App& app)
{
  SongWindow& w = app.song;
  PianoRoll& r = w.roll;
  if (
    !w.notes_shown or r.drag != RollDrag::kNone or w.notes >= w.song.element_count or
    w.song.elements[w.notes].type != sound::ElementType::kPianoRoll)
  {
    return false;
  }
  const ImGuiIO& io = ImGui::GetIO();
  const auto pressed = [](ImGuiKey key, bool repeat = false) { return ImGui::IsKeyPressed(key, repeat); };
  const auto erase = [&app](const char* what) {
    return edit_picked(app, what, [](auto notes) { return audio::without_picked(notes); });
  };
  const sound::Clip& clip = w.song.parts[w.scene][w.notes].clip;
  if (io.KeyCtrl)
  {
    if (pressed(ImGuiKey_A))
    {
      for (std::size_t i = 0; i < clip.count; ++i)
      {
        w.pick.set(i);
      }
    }
    else if (pressed(ImGuiKey_C) and w.pick.any())
    {
      copy_picked(app);
    }
    else if (pressed(ImGuiKey_X) and w.pick.any())
    {
      copy_picked(app);
      static_cast<void>(erase("Cut notes"));
    }
    else if (pressed(ImGuiKey_V, true) and r.copied_count > 0)
    {
      const std::int32_t at = w.cursor;
      paste(app, at, "Paste notes");
      // So that pasting again goes on from there
      w.cursor = std::min(at + r.copied_length, clip.length - 1);
    }
    else if (pressed(ImGuiKey_D, true) and w.pick.any())
    {
      memory::Scope scope{app.memory.frame};
      const auto notes = audio::read_notes(w.song, shown_clip(app), w.pick, app.memory.frame);
      const audio::TickRange range = audio::range_of_picked(notes, r.grid);
      copy_picked(app);
      paste(app, range.to, "Repeat notes");
    }
    else
    {
      return false;
    }
    return true;
  }
  if (pressed(ImGuiKey_Delete) or pressed(ImGuiKey_Backspace))
  {
    return erase("Delete notes");
  }
  if (pressed(ImGuiKey_Escape))
  {
    w.pick.reset();
    return true;
  }
  const int bar = kTicksPerBeat * std::max(1, w.song.beats_per_bar);
  const int across = (pressed(ImGuiKey_RightArrow, true) ? 1 : 0) - (pressed(ImGuiKey_LeftArrow, true) ? 1 : 0);
  const int up = (pressed(ImGuiKey_UpArrow, true) ? 1 : 0) - (pressed(ImGuiKey_DownArrow, true) ? 1 : 0);
  if (across == 0 and up == 0)
  {
    return false;
  }
  const std::int32_t length = clip.length;
  return edit_picked(app, "Move notes", [&](auto notes) {
    audio::move_picked(notes, across * (io.KeyShift ? bar : r.grid), up * (io.KeyShift ? 12 : 1), length);
    return notes;
  });
}

}  // namespace lvl::editor
