/**
 * @copyright 2026-present Brian Cairl
 *
 * @file songs.hpp
 *
 * What the parts of the Songs window share: the window itself is songs.cpp, the notes are piano_roll.cpp, the wires
 * song_graph.cpp, and everything about playing any of it sound.cpp. What the rest of the editor needs of them is in
 * internal.hpp.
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

/// The colour of a kind of element
[[nodiscard]] ImU32 element_color(sound::ElementType type);

}  // namespace lvl::editor
