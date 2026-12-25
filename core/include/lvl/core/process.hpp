/**
 * @copyright 2026-present Brian Cairl
 *
 * @file process.hpp
 *
 * Running another program and capturing what it prints.
 *
 * The program is started directly from an argument vector -- never through a shell -- so nothing a
 * user typed (a commit message, a remote URL) is ever parsed as shell syntax. Its standard output
 * and standard error are read into buffers carved out of an arena up front, so a run makes no heap
 * allocation of its own; output past a buffer's end is dropped and reported as truncated rather than
 * grown into, since how much a program prints is not ours to bound.
 *
 * Standard input is /dev/null, so a program that would stop to ask a question gets end-of-file
 * instead of hanging the job that ran it. A run can be cancelled through a <code>Progress</code>: the
 * program's whole process group is sent SIGTERM, which takes anything it started (git's ssh) with it.
 *
 * Not available in the browser, where there are no processes: <code>kAvailable</code> is false and
 * <code>run</code> returns an error.
 */
#pragma once

// C++ Standard Library
#include <cstddef>
#include <string_view>

// LVL
#include "lvl/core/jobs.hpp"
#include "lvl/core/memory.hpp"
#include "lvl/core/status.hpp"

namespace lvl::process
{

#if defined(__EMSCRIPTEN__)
inline constexpr bool kAvailable = false;
#else
inline constexpr bool kAvailable = true;
#endif

/// How much of each stream is kept
struct Limits
{
  std::size_t out_bytes = 1UL << 20;
  std::size_t err_bytes = 16UL << 10;
};

/// What a finished program left behind; the text lives in the arena given to <code>run</code>
struct Output
{
  /// The program's exit code, or -1 when it was ended by a signal
  int exit_code = -1;
  std::string_view out;
  std::string_view err;
  /// Something was printed past the end of a buffer and dropped
  bool truncated = false;
  /// The run was cancelled and the program terminated
  bool cancelled = false;
};

/**
 * @brief Runs <code>argv</code> (null-terminated, <code>argv[0]</code> looked up on PATH) to completion
 *
 * <code>env</code> is a null-terminated list of <code>KEY=VALUE</code> entries set on top of this
 * process's environment, replacing any entry of the same key; it may be null.
 *
 * The Status says whether the program could be run at all -- a program that is not installed is an
 * error, one that ran and exited non-zero is not (that is <code>Output::exit_code</code>'s to say).
 * An arena with less than the two buffers' worth of room is an error too, not an assert, since the
 * limits are the caller's choice.
 */
Status run(
  const char* const* argv,
  const char* const* env,
  memory::Arena& arena,
  Output& out,
  const jobs::Progress* cancel = nullptr,
  const Limits& limits = {});

}  // namespace lvl::process
