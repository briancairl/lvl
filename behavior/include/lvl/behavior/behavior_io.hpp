/**
 * @copyright 2027-present Brian Cairl
 *
 * @file behavior_io.hpp
 *
 * Behaviors as files, which are what the game reads. There is no binary counterpart.
 *
 * @code{.json}
 *  {"format": "lvl-behavior", "version": 1, "root": "start", "facts": {"anger": 0},
 *   "nodes": {
 *     "start": {"type": "first", "children": ["angry", "rest"], "at": [0, 0]},
 *     "angry": {"type": "on", "event": "hurt", "seconds": 1, "child": "fight"},
 *     "fight": {"type": "attack", "who": "attacker", "near": 64, "far": 72, "value": 1},
 *     "rest": {"type": "if", "check": "fact", "name": "anger", "op": "<", "value": 1, "not": false, "child": "walk"},
 *     "walk": {"type": "patrol"}}}
 * @endcode
 *
 * "at" is where a step is on the canvas, and means nothing to the game. What is under a step is in the order that the
 * file has it: where the places say another, or there are none, the steps are laid out anew.
 */
#pragma once

// C++ Standard Library
#include <string_view>

// LVL
#include "lvl/behavior/behavior.hpp"
#include "lvl/core/memory.hpp"
#include "lvl/core/status.hpp"

namespace lvl::behavior
{

inline constexpr std::string_view kSuffix = ".behavior.json";

/// Reads one. The file's text goes through <code>scratch</code>, which is rewound. What is in <code>behavior</code>
/// if this fails is not to be used.
///
/// Anything that lvl does not know is a failure, as saving would take it out of the file.
Status load_behavior(const char* path, Behavior& behavior, memory::Arena& scratch);

Status save_behavior(const char* path, const Behavior& behavior);

}  // namespace lvl::behavior
