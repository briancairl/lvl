/**
 * @copyright 2026-present Brian Cairl
 *
 * @file songs.hpp
 *
 * What the parts of the Songs window share: the window itself is songs.cpp, the notes are piano_roll.cpp, the wires
<<<<<<< HEAD
 * song_graph.cpp, what it does about the game song_game.cpp, and everything about playing any of it sound.cpp. What the
 * rest of the editor needs of them is in internal.hpp.
=======
 * song_graph.cpp, and everything about playing any of it sound.cpp. What the rest of the editor needs of them is in
 * internal.hpp.
>>>>>>> origin/main
 */
#pragma once

// LVL
#include "internal.hpp"

namespace lvl::editor
{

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

/// Moves the piano roll to where the clip's notes are
void show_clip(App& app);

/// Everything under the "Wiring" tab
void song_graph(App& app);

<<<<<<< HEAD
/// Everything under the "Game" tab
void song_game(App& app);

/// A parameter's name, as it is shown
[[nodiscard]] FixedString<32> param_label(sound::ElementType type, std::size_t param);

/// A slider over all that a parameter may be; true if it was moved
bool param_slider(const char* label, const sound::ParamDesc& param, float& value);

/// The button before a parameter that says what it follows, and its pop-up. True if it follows anything.
bool follow_button(App& app, std::size_t element, std::size_t param);

/// Has a parameter follow a signal, from the value that it has or as far as it followed another
void follow_signal(App& app, std::size_t element, std::size_t param, sound::GameSignal signal);

/// Adds a rule for the scene shown
void add_scene_rule(App& app);

=======
>>>>>>> origin/main
/// The colour of a kind of element
[[nodiscard]] ImU32 element_color(sound::ElementType type);

}  // namespace lvl::editor
