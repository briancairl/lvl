/**
 * @copyright 2026-present Brian Cairl
 *
 * @file web.hpp
 *
 * Browser integration for the WebAssembly build: files live in Emscripten's in-memory file system,
 * so users upload files into it (a file picker) and download what they save or export. All of this
 * is a no-op natively.
 */
#pragma once

// C++ Standard Library
#include <cstddef>

namespace lvl::editor
{

struct App;

namespace web
{

#if defined(__EMSCRIPTEN__)
inline constexpr bool kAvailable = true;
#else
inline constexpr bool kAvailable = false;
#endif  // defined(__EMSCRIPTEN__)

/// Working directory in the browser's in-memory file system
inline constexpr const char* kWorkDirectory = "/work";

/// Opens the browser's file picker; chosen files are written into <code>directory</code>
void request_upload(const char* directory);

/// Hands the file at <code>path</code> to the browser as a download
void offer_download(const char* path);

/// Arms (or disarms) the browser's "leave site?" prompt for when the tab is closed or reloaded
void set_unsaved_changes(bool unsaved);

/**
 * @brief Copies the UI layout kept in the page's localStorage into <code>out</code>
 *
 * The browser's file system is in memory and gone with the tab, so the layout is kept where the
 * page keeps things between visits.
 *
 * @param out       receives the text, zero-terminated; may be null to ask only for the size
 * @param capacity  bytes <code>out</code> holds, terminator included
 * @return the text's length in bytes (terminator excluded), 0 if none is kept
 */
std::size_t stored_layout(char* out, std::size_t capacity);

/// Keeps the UI layout's text in the page's localStorage
void store_layout(const char* text);

/// Per-frame housekeeping (logs finished uploads)
void poll(App& app);

}  // namespace web
}  // namespace lvl::editor
