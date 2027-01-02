/**
 * @copyright 2027-present Brian Cairl
 *
 * @file behaviors.hpp
 *
 * What the parts of the Behaviors window share: the window and the open behavior's file are behaviors.cpp, the fields
 * of its steps behavior_fields.cpp, and the canvas with the tree behavior_graph.cpp. What the rest of the editor needs
 * of them is in internal.hpp.
 */
#pragma once

// LVL
#include "internal.hpp"

namespace lvl::editor
{

/// The open behavior was changed, which can be undone
void behavior_changed(App& app, const char* what);

/// Adds a step there, and selects it; <code>behavior::kNone</code>, saying so, if there is no room
std::size_t add_behavior_node(App& app, behavior::NodeType type, float x, float y);

/// Takes a step out, and all that is under it as well if so asked
void delete_behavior_node(App& app, std::size_t node, bool with_all_under_it);

/// Puts a step under another, or under none, and says why if it cannot be
void put_behavior_node(App& app, std::size_t node, std::size_t above);

/// Has the canvas show a step in its middle
void show_behavior_node(App& app, std::size_t node);

/// Has it show all of them, or as many as can still be read
void show_whole_behavior(App& app);

[[nodiscard]] ImU32 behavior_node_color(behavior::NodeType type);

/// What can be added, by what it is for; true if one was chosen
bool behavior_type_menu(behavior::NodeType& chosen, bool with_actions);

/// The canvas
void behavior_graph(App& app);

/// Where wires leave a step, in the middle of its bottom, and where they come to it, at its top, on the screen
[[nodiscard]] ImVec2 behavior_port(const App& app, std::size_t node);
[[nodiscard]] ImVec2 behavior_entry(const App& app, std::size_t node);

/// The fields of the step that is selected
void behavior_node_fields(App& app);

/// Whether an object has the open behavior
[[nodiscard]] bool has_open_behavior(const App& app, const level::GameObject& object);

/// Looks through the dialogues of whoever has the open behavior for what its steps may be about
void look_for_hints(App& app);

/// Adds what only the project can tell of the steps to the problems of the open behavior
void look_for_unknown_names(App& app);

}  // namespace lvl::editor
