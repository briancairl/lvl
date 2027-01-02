/**
 * @copyright 2027-present Brian Cairl
 *
 * @file dialogue_io.hpp
 *
 * Dialogues as files, which are what the game reads. There is no binary counterpart.
 *
 * @code{.json}
 *  {"format": "lvl-dialogue", "version": 1, "start": "greeting", "facts": {"trust": 0},
 *   "nodes": {
 *     "greeting": {"type": "say", "who": "npc", "text": "...", "next": "ask", "at": [0, 0]},
 *     "ask": {"type": "choose", "options": [{"text": "...", "next": "note", "once": true,
 *                                            "if": {"fact": "trust", "op": ">=", "value": 2}}]},
 *     "know": {"type": "branch", "cases": [{"if": {"visits": "greeting"}, "next": "ask"}], "else": "bye"},
 *     "note": {"type": "remember", "fact": "trust", "add": 1, "next": "give"},
 *     "give": {"type": "event", "event": "...", "argument": "...", "next": "bye"},
 *     "bye": {"type": "end", "next_time": "know"}}}
 * @endcode
 *
 * "at" is where a step is on the canvas, and means nothing to the game. A step that says nothing of where it leads to
 * leads nowhere, which ends it.
 */
#pragma once

// C++ Standard Library
#include <string_view>

// LVL
#include "lvl/core/memory.hpp"
#include "lvl/core/status.hpp"
#include "lvl/dialogue/dialogue.hpp"

namespace lvl::dialogue
{

inline constexpr std::string_view kSuffix = ".dialogue.json";

/// Reads one. The file's text goes through <code>scratch</code>, which is rewound. What is in <code>dialogue</code>
/// if this fails is not to be used.
///
/// Anything that lvl does not know is a failure, as saving would take it out of the file.
Status load_dialogue(const char* path, Dialogue& dialogue, memory::Arena& scratch);

Status save_dialogue(const char* path, const Dialogue& dialogue);

}  // namespace lvl::dialogue
