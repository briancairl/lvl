/**
 * @copyright 2026-present Brian Cairl
 *
 * @file songs.hpp
 *
 * What the parts of the Songs window share: the window itself is songs.cpp, the notes are piano_roll.cpp, the wires
 * song_graph.cpp, what it does about the game song_game.cpp, and everything about playing any of it sound.cpp. What the
 * rest of the editor needs of them is in internal.hpp.
 */
#pragma once

// C++ Standard Library
#include <optional>

// LVL
#include "internal.hpp"

namespace lvl::editor
{

/// What is left of the notes, and of a curve under them: the keyboard, or what the curve goes between
inline constexpr float kGutterWidth = 46.0F;
inline constexpr ImU32 kGridBack = IM_COL32(26, 28, 33, 255);
inline constexpr ImU32 kPlayhead = IM_COL32(255, 210, 90, 255);

/// The open song was changed: it is heard so at once, and can be undone
void song_changed(App& app, const char* what);

/// Selects an element, and shows its notes if it has any
void select_element(App& app, std::size_t element);

/// Whether an element plays notes of its own, from a piano roll or a pattern of steps
[[nodiscard]] bool plays_notes(const sound::Element& element);

/// Takes an element out of the open song
void delete_element(App& app, std::size_t element);

/// Plays the open song from its cursor, or stops it
void toggle_song(App& app);

/// Plays a note as the element of the open song would: a pitch, or the row of a pattern
void hear_note(App& app, std::size_t element, int note, int velocity, std::int32_t length);

/// The clip that the piano roll shows
[[nodiscard]] audio::ClipRef shown_clip(const App& app);

/// Where the playhead is within a clip of so many ticks, or less than 0 if the scene shown is not playing
[[nodiscard]] float playhead(const App& app, std::int32_t length);

/// Everything under the "Notes" tab: a piano roll or the steps of a pattern
void notes_view(App& app);

/// What a key does to the picked notes; true if it did something
bool notes_shortcuts(App& app);

/// What is drawn on the notes' grid snaps to: nothing while Alt is held
[[nodiscard]] std::int32_t grid_of(const App& app);

/// A tick that there can be
[[nodiscard]] std::int32_t to_tick(float tick);

/// A line for each bar and beat, and as many in between as can be told apart
void draw_beats(const App& app, ImDrawList& draw, ImVec2 min, ImVec2 max);

/// The number of each bar
void draw_bar_numbers(const App& app, ImDrawList& draw, ImVec2 min, ImVec2 max);

/// Has the wheel move through time, or with Ctrl zoom in on the mouse, which is so far from the left edge
void wheel_time(PianoRoll& roll, float mouse);

/// The lane with a curve, and the row over it. With nothing over it that has a ruler, it numbers the bars itself.
void curve_lane(App& app, bool ruled);

/// How much room that takes
[[nodiscard]] float curve_lane_height(const App& app);

/// How long the curve in it is, or 0 if none is shown
[[nodiscard]] std::int32_t curve_length(const App& app);

/// Has something in the game turn the curve in the lane into a second one, which is then the one drawn in. With no
/// signal it is always the same.
void reshape_shown_curve(App& app, std::optional<sound::GameSignal> signal);

/// Shows the lane, with the curve of this parameter
void show_curve(App& app, std::size_t element, std::size_t param);

/// Moves the piano roll to where the clip's notes are
void show_clip(App& app);

/// Everything under the "Wiring" tab
void song_graph(App& app);

/// Everything under the "Game" tab
void song_game(App& app);

/// A parameter's name, as it is shown
[[nodiscard]] FixedString<32> param_label(sound::ElementType type, std::size_t param);

/// A slider over all that a parameter may be; true if it was moved
bool param_slider(const char* label, const sound::ParamDesc& param, float& value);

/// What a parameter is before its wave and curve: what it is set to, or what the signal that it follows has it be
[[nodiscard]] float param_now(const App& app, std::size_t element, std::size_t param);

/// The button before a parameter that says what moves it, and its pop-up: something in the game, or a wave or a curve
/// of the song's own. True if it follows something in the game.
bool follow_button(App& app, std::size_t element, std::size_t param);

/// Has a parameter follow a signal, from the value that it has or as far as it followed another
void follow_signal(App& app, std::size_t element, std::size_t param, sound::GameSignal signal);

/// What a signal is, for a tooltip
[[nodiscard]] const char* signal_help(sound::GameSignal signal);

/// How things are in the game while a signal is 0, or while it is 1
[[nodiscard]] const char* signal_end(sound::GameSignal signal, bool most);

/// Adds a rule for the scene shown
void add_scene_rule(App& app);

/// The colour of a kind of element
[[nodiscard]] ImU32 element_color(sound::ElementType type);

}  // namespace lvl::editor
