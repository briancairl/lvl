/**
 * @copyright 2027-present Brian Cairl
 *
 * @file dialogues.hpp
 *
 * What the parts of the Dialogues window share: the window and the open dialogue's file are dialogues.cpp, and the
 * canvas with its steps dialogue_graph.cpp. What the rest of the editor needs of them is in internal.hpp.
 */
#pragma once

// LVL
#include "internal.hpp"

namespace lvl::editor
{

/// The open dialogue was changed, which can be undone
void dialogue_changed(App& app, const char* what);

/// Adds a step there, and selects it; <code>dialogue::kNone</code>, saying so, if there is no room
std::size_t add_dialogue_node(App& app, dialogue::NodeType type, float x, float y);

void delete_dialogue_node(App& app, std::size_t node);

/// Has the canvas show a step in its middle
void show_dialogue_node(App& app, std::size_t node);

/// What a condition asks, in so many words; nothing where it is always so
[[nodiscard]] FixedString<160> condition_text(const dialogue::Dialogue& dialogue, const dialogue::Condition& condition);

[[nodiscard]] ImU32 dialogue_node_color(dialogue::NodeType type);

/// What a kind of step is for
[[nodiscard]] const char* dialogue_node_help(dialogue::NodeType type);

/// The canvas
void dialogue_graph(App& app);

/// Where a way out of a step is on the screen, and the left end of its title, which is where wires go to
[[nodiscard]] ImVec2 dialogue_port(const App& app, std::size_t node, std::size_t port);
[[nodiscard]] ImVec2 dialogue_entry(const App& app, std::size_t node);

}  // namespace lvl::editor
