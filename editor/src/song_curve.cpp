/**
 * @copyright 2026-present Brian Cairl
 *
 * @file song_curve.cpp
 *
 * The lane under the notes, where the curve that a parameter has in a scene is drawn.
 *
 * It may have a second one, which something in the game turns it into. One of the two is drawn in at a time, over the
 * other and what the two come to as things are.
 *
 * A curve is kept as what it adds to the parameter, and is drawn as what the parameter comes to: it moves along when
 * the parameter is set to something else, or follows something in the game.
 */

// C++ Standard Library
#include <algorithm>
#include <cmath>
#include <optional>
#include <span>
#include <utility>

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

using sound::kNoElement;
using sound::kTicksPerBeat;

constexpr float kLaneHeight = 120.0F;
/// Above the most that the parameter can be, and below the least, for the points there to be seen whole
constexpr float kLanePadding = 7.0F;
/// How near a point is to be taken hold of
constexpr float kReach = 8.0F;
constexpr std::size_t kNoPoint = static_cast<std::size_t>(-1);

constexpr ImU32 kCurveLine = IM_COL32(240, 160, 110, 255);
constexpr ImU32 kCurveAgain = IM_COL32(240, 160, 110, 90);
/// The one of two that is not drawn in, and what the two come to
constexpr ImU32 kCurveOther = IM_COL32(120, 170, 235, 150);
constexpr ImU32 kCurveNow = IM_COL32(235, 238, 245, 190);
constexpr ImU32 kCurveWave = IM_COL32(240, 160, 110, 34);
constexpr ImU32 kCurveBase = IM_COL32(190, 195, 205, 90);
constexpr ImU32 kGrabbed = IM_COL32(255, 214, 102, 255);

/// Where the curve is drawn
struct Lane
{
  ImVec2 min;
  ImVec2 max;
  float left = 0.0F;
  float beat = 1.0F;
  sound::ElementType type = sound::ElementType::kSpeaker;
  std::size_t param = 0;
  /// What the parameter is without the curve, and the least and most it can be with it
  float base = 0.0F;
  float least = 0.0F;
  float most = 1.0F;

  [[nodiscard]] float x(double tick) const
  {
    return min.x + (static_cast<float>(tick) - left) * beat / static_cast<float>(kTicksPerBeat);
  }
  [[nodiscard]] float tick(float at) const { return left + (at - min.x) * static_cast<float>(kTicksPerBeat) / beat; }
  /// What the parameter comes to with so much added to it
  [[nodiscard]] float with(float added) const { return sound::clamp_param(type, param, base + added); }
  [[nodiscard]] float y(float value) const
  {
    const float high = max.y - min.y - 2.0F * kLanePadding;
    return max.y - kLanePadding - high * (std::clamp(value, least, most) - least) / (most - least);
  }
  [[nodiscard]] float value(float at) const
  {
    const float high = max.y - min.y - 2.0F * kLanePadding;
    return least + (most - least) * (max.y - kLanePadding - at) / high;
  }
};

[[nodiscard]] const sound::ParamCurve* find(const App& app, const audio::CurveRef& ref)
{
  return sound::find_curve(app.song.song, ref.scene, ref.element, ref.param, ref.second);
}

/// The one that is drawn in, or is to be made by that
[[nodiscard]] audio::CurveRef shown_curve(const App& app)
{
  const SongWindow& w = app.song;
  audio::CurveRef ref{.scene = w.scene, .element = w.curve.element, .param = w.curve.param, .second = true};
  ref.second = w.curve.second and find(app, ref) != nullptr;
  return ref;
}

/// The other one, if there are two
[[nodiscard]] const sound::ParamCurve* other_curve(const App& app)
{
  audio::CurveRef ref = shown_curve(app);
  ref.second = !ref.second;
  return find(app, ref);
}

[[nodiscard]] bool can_have_curve(const sound::Song& song, std::size_t element, std::size_t param)
{
  const auto elements = song.all_elements();
  return element < elements.size() and param < sound::describe(elements[element].type).params.size() and
    !sound::describe(elements[element].type).params[param].fixed;
}

/// Points the lane at something that is there: a curve of the scene, or else the selected element. False if the song
/// has no elements.
bool check_lane(App& app)
{
  SongWindow& w = app.song;
  if (can_have_curve(w.song, w.curve.element, w.curve.param))
  {
    return true;
  }
  w.curve.element = kNoElement;
  for (const sound::ParamCurve& c : w.song.all_curves())
  {
    if (c.scene == w.scene)
    {
      w.curve.element = c.element;
      w.curve.param = c.param;
      return true;
    }
  }
  const std::size_t element = (w.element < w.song.element_count) ? w.element : 0;
  for (std::size_t p = 0; p < sound::kMaxParams; ++p)
  {
    if (can_have_curve(w.song, element, p))
    {
      w.curve.element = element;
      w.curve.param = p;
      return true;
    }
  }
  return false;
}

/// How long what is played over the lane is before it starts over, or 0 if nothing is
[[nodiscard]] std::int32_t length_above(const App& app)
{
  const SongWindow& w = app.song;
  if (w.notes >= w.song.element_count)
  {
    return 0;
  }
  const sound::Element& e = w.song.elements[w.notes];
  if (e.type == sound::ElementType::kPianoRoll)
  {
    return w.song.parts[w.scene][w.notes].clip.length;
  }
  const int length = sound::find_param(e.type, "length");
  const int rate = sound::find_param(e.type, "rate");
  if (length < 0 or rate < 0)
  {
    return 0;
  }
  return static_cast<std::int32_t>(e.params[static_cast<std::size_t>(length)]) * kTicksPerBeat /
    std::max(1, static_cast<std::int32_t>(e.params[static_cast<std::size_t>(rate)]));
}

/// How long a curve is to begin with: as what is played above, but for what is over in no time
[[nodiscard]] std::int32_t usual_length(const App& app)
{
  const sound::Song& song = app.song.song;
  const std::int32_t above = length_above(app);
  const std::int32_t bar = kTicksPerBeat * std::max(1, song.beats_per_bar);
  return song.one_shot ? song.length : (above > 0) ? std::max(above, bar) : 4 * bar;
}

/// Chooses the parameter: those that have a curve in this scene are marked
void curve_combo(App& app)
{
  SongWindow& w = app.song;
  const sound::Song& song = w.song;
  const auto name = [&](std::size_t e, std::size_t p) {
    return format<96>("%s: %s", song.elements[e].name.c_str(), param_label(song.elements[e].type, p).c_str());
  };
  ImGui::SetNextItemWidth(190.0F);
  if (!ImGui::BeginCombo("##curve-of", name(w.curve.element, w.curve.param), ImGuiComboFlags_HeightLarge))
  {
    ImGui::SetItemTooltip("Which parameter the curve is for");
    return;
  }
  for (std::size_t e = 0; e < song.element_count; ++e)
  {
    ImGui::PushID(static_cast<int>(e));
    ImGui::SeparatorText(song.elements[e].name.c_str());
    for (std::size_t p = 0; p < sound::kMaxParams; ++p)
    {
      if (!can_have_curve(song, e, p))
      {
        continue;
      }
      const bool has = sound::find_curve(song, w.scene, e, p) != nullptr;
      const bool selected = e == w.curve.element and p == w.curve.param;
      ImGui::PushID(static_cast<int>(p));
      if (has)
      {
        ImGui::PushStyleColor(ImGuiCol_Text, kCurveLine);
      }
      if (ImGui::Selectable(
            format<64>("%s%s", param_label(song.elements[e].type, p).c_str(), has ? " (has one)" : ""), selected))
      {
        w.curve.element = e;
        w.curve.param = p;
      }
      if (has)
      {
        ImGui::PopStyleColor();
      }
      if (selected and ImGui::IsWindowAppearing())
      {
        ImGui::SetScrollHereY();
      }
      ImGui::PopID();
    }
    ImGui::PopID();
  }
  ImGui::EndCombo();
}

void set_length(App& app, std::int32_t length, const char* what)
{
  const Status set = audio::set_curve_length(app.song.song, shown_curve(app), length);
  report(app, set);
  if (set.ok)
  {
    song_changed(app, what);
  }
}

/// What of the game changes the shape of the curve, and which of its two shapes is drawn in
void shape_tools(App& app)
{
  SongWindow& w = app.song;
  audio::CurveRef ref = shown_curve(app);
  const bool second_shown = std::exchange(ref.second, true);
  const sound::ParamCurve* const second = find(app, ref);
  ImGui::BeginDisabled(find(app, {.scene = ref.scene, .element = ref.element, .param = ref.param}) == nullptr);
  ImGui::SetNextItemWidth(100.0F);
  constexpr const char* kNothing = "Nothing";
  if (ImGui::BeginCombo("Reshape by##curve", (second == nullptr) ? kNothing : sound::describe(second->signal).label))
  {
    if (ImGui::Selectable(kNothing, second == nullptr) and second != nullptr)
    {
      reshape_shown_curve(app, {});
    }
    ImGui::SetItemTooltip("It always has the first of its two shapes");
    for (std::size_t i = 0; i < sound::kGameSignalCount; ++i)
    {
      const auto signal = static_cast<sound::GameSignal>(i);
      const bool is = second != nullptr and second->signal == signal;
      if (ImGui::Selectable(sound::describe(signal).label, is) and !is)
      {
        reshape_shown_curve(app, signal);
      }
      ImGui::SetItemTooltip("%s", signal_help(signal));
    }
    ImGui::EndCombo();
  }
  ImGui::EndDisabled();
  ImGui::SetItemTooltip(
    "Give it a second shape, which something in the game turns it into%s",
    w.song.one_shot ? ".\nIt is for songs: the game renders a sound once, as it starts." : "");
  // Which it may be only since the line above
  const sound::ParamCurve* const now = find(app, ref);
  if (now == nullptr)
  {
    return;
  }
  for (const bool each : {false, true})
  {
    ImGui::SameLine();
    if (ImGui::RadioButton(format<48>("%s##shape", signal_end(now->signal, each)), second_shown == each))
    {
      w.curve.second = each;
    }
    ImGui::SetItemTooltip("Draw the shape that it has while '%s' is %d", sound::describe(now->signal).label, each);
  }
  ImGui::SameLine();
  // The same as the slider of the "Game" tab, here where it can be seen what it does
  ImGui::SetNextItemWidth(90.0F);
  ImGui::SliderFloat(
    "##now", &w.signals[static_cast<std::size_t>(now->signal)], 0.0F, 1.0F, "now %.2f", ImGuiSliderFlags_AlwaysClamp);
  ImGui::SetItemTooltip(
    "Stands in for the game, as it does in the \"Game\" tab.\nThe white line is what the curve comes to with it.");
}

/// The row over the lane
void curve_tools(App& app)
{
  SongWindow& w = app.song;
  curve_combo(app);
  const sound::ParamCurve* curve = find(app, shown_curve(app));
  ImGui::SameLine();
  ImGui::BeginDisabled(curve == nullptr);
  float beats =
    static_cast<float>(curve != nullptr ? curve->length : usual_length(app)) / static_cast<float>(kTicksPerBeat);
  ImGui::SetNextItemWidth(80.0F);
  if (ImGui::DragFloat("Length##curve", &beats, 0.25F, 0.25F, 4096.0F, "%.2f beats", ImGuiSliderFlags_AlwaysClamp))
  {
    set_length(
      app, std::max(1, static_cast<std::int32_t>(std::lround(beats * 4.0F)) * kTicksPerBeat / 4), "Curve length");
  }
  ImGui::EndDisabled();
  ImGui::SetItemTooltip("The curve starts over after this long. Points past it are kept, but do nothing.");
  ImGui::SameLine();
  const std::int32_t above = length_above(app);
  ImGui::BeginDisabled(curve == nullptr or above == 0 or curve->length == above);
  if (ImGui::Button("As the notes"))
  {
    set_length(app, above, "Curve length");
  }
  ImGui::EndDisabled();
  ImGui::SetItemTooltip("Make it as long as what is played above, so that they start over together");
  ImGui::SameLine();
  ImGui::BeginDisabled(curve == nullptr);
  if (ImGui::Button("Clear##curve"))
  {
    audio::remove_curve(w.song, shown_curve(app));
    song_changed(app, "Remove curve");
  }
  ImGui::EndDisabled();
  ImGui::SetItemTooltip("Take the curve away, or of two shapes the one drawn in. Ctrl+Z brings it back.");
  ImGui::SameLine();
  info_button(
    "curve",
    "A curve moves a parameter in the course of a scene. Each scene has curves of its own, and they loop as clips "
    "do.\n\n"
    "Click to put a point there, and drag one to move it. Right-click, or right-drag, takes them out, and the curve "
    "along with its last. Points go on the grid of the notes: hold Alt to put them anywhere. Two at one place are a "
    "jump.\n\n"
    "It shows what the parameter comes to. The faint line is what it is without the curve: what it is set to on the "
    "left, or what the game has it be. Changing that moves the curve along.\n\n"
    "A wave goes on top of it, as far as the shade around it shows. Waves are behind the \"~\" before the "
    "parameter.\n\n"
    "\"Reshape by\" gives it a second shape, like the first until you change it. Say, one for night and one for day: "
    "in "
    "between it is as far from the one to the other as the day is. The blue line is the shape that is not drawn in, "
    "and "
    "the white one what the two come to as things are.\n\n"
    "The wheel scrolls sideways here, and with Ctrl it zooms.");
  shape_tools(app);
}

/// The point there, the last of several as that is the one drawn on top, or <code>kNoPoint</code>
[[nodiscard]] std::size_t point_at(const Lane& v, std::span<const sound::CurvePoint> points, ImVec2 mouse)
{
  std::size_t nearest = kNoPoint;
  float least = kReach;
  for (std::size_t i = 0; i < points.size(); ++i)
  {
    const float away = std::hypot(v.x(points[i].tick) - mouse.x, v.y(v.base + points[i].value) - mouse.y);
    if (away <= least)
    {
      least = away;
      nearest = i;
    }
  }
  return nearest;
}

[[nodiscard]] std::span<const sound::CurvePoint> points_shown(const App& app)
{
  const sound::ParamCurve* const curve = find(app, shown_curve(app));
  return (curve == nullptr) ? std::span<const sound::CurvePoint>{} : sound::points_of(app.song.song, *curve);
}

/// What is to be added for the parameter to come to what the mouse is at
[[nodiscard]] float added_at(const Lane& v, float value) { return sound::clamp_param(v.type, v.param, value) - v.base; }

/// A button has gone down over the lane
void begin_curve_drag(App& app, const Lane& v, std::int32_t length)
{
  SongWindow& w = app.song;
  PianoRoll& r = w.roll;
  const ImVec2 mouse = ImGui::GetIO().MousePos;
  if (ImGui::IsMouseClicked(ImGuiMouseButton_Middle))
  {
    r.drag = RollDrag::kCurvePan;
    return;
  }
  if (ImGui::IsMouseClicked(ImGuiMouseButton_Right))
  {
    r.drag = RollDrag::kCurveErase;
    return;
  }
  r.dragged = false;
  const auto points = points_shown(app);
  if (const std::size_t hit = point_at(v, points, mouse); hit != kNoPoint)
  {
    // It is not taken by its middle, and is not to jump there
    w.curve.grabbed = hit;
    r.drag = RollDrag::kCurve;
    r.drag_tick = v.tick(mouse.x) - static_cast<float>(points[hit].tick);
    r.drag_pitch = v.value(mouse.y) - std::clamp(v.base + points[hit].value, v.least, v.most);
    return;
  }
  const std::int32_t tick = audio::snap(to_tick(v.tick(mouse.x)), grid_of(app));
  if (points.empty() and !w.song.one_shot and tick > length)
  {
    // It has no length of its own yet, so it gets as many bars as it takes
    const std::int32_t bar = kTicksPerBeat * std::max(1, w.song.beats_per_bar);
    length = (tick + bar - 1) / bar * bar;
  }
  if (v.tick(mouse.x) > static_cast<float>(length))
  {
    w.message.assign("That is past the end of the curve. Make it longer (Length) to go on.");
    return;
  }
  const sound::CurvePoint point{.tick = std::min(tick, length), .value = added_at(v, v.value(mouse.y))};
  const Status added = audio::add_curve_point(w.song, shown_curve(app), point, length, w.curve.grabbed);
  report(app, added);
  if (added.ok)
  {
    r.drag = RollDrag::kCurve;
    r.drag_tick = 0.0F;
    r.drag_pitch = 0.0F;
    song_changed(app, "Add curve point");
  }
}

void drag_curve(App& app, const Lane& v)
{
  SongWindow& w = app.song;
  PianoRoll& r = w.roll;
  const ImGuiIO& io = ImGui::GetIO();
  ImGuiMouseButton button = ImGuiMouseButton_Left;
  if (r.drag == RollDrag::kCurve)
  {
    // As with notes, a click is not to move anything
    const ImVec2 clicked = io.MouseClickedPos[button];
    r.dragged = r.dragged or std::max(std::abs(io.MousePos.x - clicked.x), std::abs(io.MousePos.y - clicked.y)) >= 3.0F;
    if (const auto points = points_shown(app); r.dragged and w.curve.grabbed < points.size())
    {
      const sound::CurvePoint was = points[w.curve.grabbed];
      // Nor is one to be put on the grid when it is only moved up or down
      const float tick = v.tick(io.MousePos.x) - r.drag_tick;
      const bool sideways = std::abs(io.MousePos.x - clicked.x) >= 3.0F or was.tick % grid_of(app) == 0;
      audio::move_curve_point(
        w.song,
        shown_curve(app),
        w.curve.grabbed,
        {.tick = sideways ? audio::snap(to_tick(tick), grid_of(app)) : was.tick,
         .value = added_at(v, v.value(io.MousePos.y) - r.drag_pitch)});
      if (points[w.curve.grabbed] != was)
      {
        song_changed(app, "Move curve point");
      }
    }
  }
  else if (r.drag == RollDrag::kCurveErase)
  {
    button = ImGuiMouseButton_Right;
    if (const std::size_t hit = point_at(v, points_shown(app), io.MousePos); hit != kNoPoint)
    {
      const std::size_t curves = w.song.curve_count;
      audio::remove_curve_point(w.song, shown_curve(app), hit);
      song_changed(app, "Remove curve point");
      // Once it is gone the other of two is there, which is not to be taken apart as well
      r.drag = (w.song.curve_count < curves) ? RollDrag::kNone : r.drag;
    }
  }
  else
  {
    button = ImGuiMouseButton_Middle;
    r.left -= io.MouseDelta.x * static_cast<float>(kTicksPerBeat) / r.beat_width;
    r.follow = r.follow and io.MouseDelta.x == 0.0F;
  }
  if (!ImGui::IsMouseDown(button))
  {
    r.drag = RollDrag::kNone;
  }
}

void draw_curve(const App& app, const Lane& v, ImDrawList& draw, std::int32_t length, std::size_t hovered)
{
  const SongWindow& w = app.song;
  const sound::ParamCurve* const curve = find(app, shown_curve(app));
  const sound::ParamWave* const wave = sound::find_wave(w.song, w.curve.element, w.curve.param);
  const float swing = (wave == nullptr) ? 0.0F : std::abs(wave->amount);
  draw.AddLine(ImVec2{v.min.x, v.y(v.base)}, ImVec2{v.max.x, v.y(v.base)}, kCurveBase);
  const sound::ParamCurve* const other = other_curve(app);
  const sound::ParamCurve* const first = (curve != nullptr and curve->second) ? other : curve;
  // By what the player itself goes by, so that it is drawn as it is heard
  constexpr float kStep = 2.0F;
  float last = 0.0F;
  float last_other = 0.0F;
  float last_now = 0.0F;
  for (float x = v.min.x; x <= v.max.x; x += kStep)
  {
    const float tick = std::max(0.0F, v.tick(x));
    const float added = (curve == nullptr) ? 0.0F : sound::curve_at(w.song, *curve, static_cast<double>(tick));
    const float now = (first == nullptr) ? 0.0F : sound::curve_at(w.song, *first, static_cast<double>(tick), w.signals);
    if (swing > 0.0F)
    {
      draw.AddRectFilled(ImVec2{x, v.y(v.with(now + swing))}, ImVec2{x + kStep, v.y(v.with(now - swing))}, kCurveWave);
    }
    if (other != nullptr)
    {
      const float y_other = v.y(v.with(sound::curve_at(w.song, *other, static_cast<double>(tick))));
      const float y_now = v.y(v.with(now));
      if (x > v.min.x)
      {
        draw.AddLine(ImVec2{x - kStep, last_other}, ImVec2{x, y_other}, kCurveOther, 1.5F);
        draw.AddLine(ImVec2{x - kStep, last_now}, ImVec2{x, y_now}, kCurveNow, 1.5F);
      }
      last_other = y_other;
      last_now = y_now;
    }
    const float y = v.y(v.with(added));
    if (curve != nullptr and x > v.min.x)
    {
      draw.AddLine(
        ImVec2{x - kStep, last}, ImVec2{x, y}, (tick <= static_cast<float>(length)) ? kCurveLine : kCurveAgain, 2.0F);
    }
    last = y;
  }
  if (const float end = v.x(length); end < v.max.x)
  {
    draw.AddRectFilled(ImVec2{std::max(v.min.x, end), v.min.y}, v.max, IM_COL32(0, 0, 0, 90));
    draw.AddLine(ImVec2{end, v.min.y}, ImVec2{end, v.max.y}, IM_COL32(230, 120, 110, 200), 2.0F);
  }
  const auto points = points_shown(app);
  for (std::size_t i = 0; i < points.size(); ++i)
  {
    const ImVec2 at{v.x(points[i].tick), v.y(v.base + points[i].value)};
    const bool played = points[i].tick <= length;
    draw.AddCircleFilled(
      at,
      (i == hovered) ? 5.5F : 4.0F,
      (i == hovered) ? kGrabbed
        : played     ? kCurveLine
                     : kCurveAgain);
    draw.AddCircle(at, (i == hovered) ? 5.5F : 4.0F, IM_COL32(0, 0, 0, 200));
  }
}

void lane(App& app, bool ruled)
{
  SongWindow& w = app.song;
  PianoRoll& r = w.roll;
  const sound::ParamDesc& desc = sound::describe(w.song.elements[w.curve.element].type).params[w.curve.param];
  const sound::ParamCurve* const curve = find(app, shown_curve(app));
  const std::int32_t length = (curve == nullptr) ? usual_length(app) : curve->length;
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const float width = std::max(120.0F, ImGui::GetContentRegionAvail().x);
  if (!ruled)
  {
    r.left = std::clamp(r.left, 0.0F, static_cast<float>(length));
  }
  const Lane v{
    .min = ImVec2{at.x + kGutterWidth, at.y},
    .max = ImVec2{at.x + width, at.y + kLaneHeight},
    .left = r.left,
    .beat = r.beat_width,
    .type = w.song.elements[w.curve.element].type,
    .param = w.curve.param,
    .base = param_now(app, w.curve.element, w.curve.param),
    .least = desc.min,
    .most = desc.max};
  w.curve.origin_x = v.min.x;
  w.curve.top = v.y(desc.max);
  w.curve.bottom = v.y(desc.min);

  ImGui::SetCursorScreenPos(v.min);
  ImGui::InvisibleButton(
    "##curve",
    ImVec2{width - kGutterWidth, kLaneHeight},
    ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
  const bool over = ImGui::IsItemHovered();
  if (over)
  {
    ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
    ImGui::SetItemKeyOwner(ImGuiMod_Alt);
    if (ImGui::GetIO().MouseWheel != 0.0F or ImGui::GetIO().MouseWheelH != 0.0F)
    {
      wheel_time(r, ImGui::GetIO().MousePos.x - v.min.x);
    }
  }
  if (r.drag == RollDrag::kNone and ImGui::IsItemActivated())
  {
    begin_curve_drag(app, v, length);
  }
  if (r.drag == RollDrag::kCurve or r.drag == RollDrag::kCurveErase or r.drag == RollDrag::kCurvePan)
  {
    drag_curve(app, v);
  }
  const auto points = points_shown(app);
  const std::size_t hovered = (r.drag == RollDrag::kCurve) ? w.curve.grabbed
    : over                                                 ? point_at(v, points, ImGui::GetIO().MousePos)
                                                           : kNoPoint;
  if (hovered < points.size())
  {
    const sound::CurvePoint& p = points[hovered];
    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    ImGui::SetTooltip(
      "%.3g at beat %.3g",
      static_cast<double>(v.with(p.value)),
      1.0 + static_cast<double>(p.tick) / static_cast<double>(kTicksPerBeat));
  }

  ImDrawList& draw = *ImGui::GetWindowDrawList();
  const ImU32 text = ImGui::GetColorU32(ImGuiCol_TextDisabled);
  draw.AddText(ImVec2{at.x, at.y}, text, format<16>("%g", static_cast<double>(desc.max)));
  draw.AddText(ImVec2{at.x, v.max.y - ImGui::GetFontSize()}, text, format<16>("%g", static_cast<double>(desc.min)));
  draw.PushClipRect(v.min, v.max, true);
  draw.AddRectFilled(v.min, v.max, kGridBack);
  draw_beats(app, draw, v.min, v.max);
  if (!ruled)
  {
    draw_bar_numbers(app, draw, v.min, v.max);
  }
  draw.AddLine(v.min, ImVec2{v.max.x, v.min.y}, IM_COL32(120, 125, 140, 150));
  draw_curve(app, v, draw, length, hovered);
  if (const float playing = playhead(app, length); playing >= 0.0F)
  {
    draw.AddLine(ImVec2{v.x(playing), v.min.y}, ImVec2{v.x(playing), v.max.y}, kPlayhead, 2.0F);
  }
  draw.PopClipRect();
}

}  // namespace

void show_curve(App& app, std::size_t element, std::size_t param)
{
  SongWindow& w = app.song;
  w.curve.shown = true;
  w.curve.element = element;
  w.curve.param = param;
  w.show_notes = true;
}

void reshape_shown_curve(App& app, std::optional<sound::GameSignal> signal)
{
  SongWindow& w = app.song;
  const bool had = other_curve(app) != nullptr;
  const Status reshaped = audio::reshape_curve(w.song, shown_curve(app), signal);
  report(app, reshaped);
  if (reshaped.ok)
  {
    // The new one is there to be changed
    w.curve.second = signal.has_value() and (!had or w.curve.second);
    song_changed(app, signal ? "Reshape curve" : "Stop reshaping curve");
  }
}

float curve_lane_height(const App& app)
{
  return ImGui::GetFrameHeightWithSpacing() * (app.song.curve.shown ? 2.0F : 1.0F) + ImGui::GetStyle().ItemSpacing.y +
    (app.song.curve.shown ? kLaneHeight : 0.0F);
}

std::int32_t curve_length(const App& app)
{
  const sound::ParamCurve* const curve = app.song.curve.shown ? find(app, shown_curve(app)) : nullptr;
  return (curve == nullptr) ? 0 : curve->length;
}

void curve_lane(App& app, bool ruled)
{
  SongWindow& w = app.song;
  ImGui::Checkbox("Curve", &w.curve.shown);
  ImGui::SetItemTooltip("Show how a parameter moves in the course of this scene, and draw it");
  ImGui::SameLine();
  if (!w.curve.shown)
  {
    const auto curves = w.song.all_curves();
    ImGui::TextDisabled(
      "%d in this scene", static_cast<int>(std::ranges::count(curves, w.scene, [](const sound::ParamCurve& c) {
        return c.second ? sound::kMaxScenes : c.scene;
      })));
    return;
  }
  if (!check_lane(app))
  {
    ImGui::TextDisabled("There is nothing in the song to have one.");
    return;
  }
  ImGui::PushID("curve-lane");
  curve_tools(app);
  lane(app, ruled);
  ImGui::PopID();
}

}  // namespace lvl::editor
