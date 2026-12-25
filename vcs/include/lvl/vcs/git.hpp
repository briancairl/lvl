/**
 * @copyright 2026-present Brian Cairl
 *
 * @file git.hpp
 *
 * A project's version history, kept in git.
 *
 * A project is a folder of human-readable files -- that is what its layout was designed around -- so
 * git already is the right tool for its history, and these functions are a thin, typed layer over the
 * git the user has installed rather than a version store of lvl's own. Every one of them runs
 * <code>git -C &lt;root&gt;</code> and **limits itself to the project folder** (the pathspec
 * <code>.</code>): a project may live inside a larger repository -- a game's, beside its code -- and
 * a commit made from the editor must never sweep up anything outside the project, nor a restore
 * touch it.
 *
 * Credentials are not lvl's business. A push uses whatever the environment already has (an ssh
 * agent, a credential helper, <code>gh auth</code>), with prompting turned off so a missing
 * credential is an error message rather than a job that waits forever for a password nobody can
 * type.
 *
 * Everything git prints is captured into a scratch arena and parsed into plain data in a destination
 * arena (<code>Snapshot</code>), so the editor can keep the last snapshot between frames and the
 * scratch can be rewound at once.
 */
#pragma once

// C++ Standard Library
#include <cstddef>
#include <string_view>

// LVL
#include "lvl/core/fixed_string.hpp"
#include "lvl/core/jobs.hpp"
#include "lvl/core/memory.hpp"
#include "lvl/core/status.hpp"

namespace lvl::vcs
{

/// Whether this build can run git at all (not in the browser)
[[nodiscard]] bool available();

/// One changed path of the project folder
struct Change
{
  /// The index and work-tree columns of <code>git status</code>: 'M', 'A', 'D', 'R', 'U', '?' or '.'
  char staged = '.';
  char unstaged = '.';
  /// Relative to the project root, '/'-separated
  Path path;
  /// For a rename, where it came from (relative to the project root)
  Path from;
};

/// One commit touching the project folder
struct Commit
{
  FixedString<41> hash;
  FixedString<16> short_hash;
  Name author;
  /// "3 hours ago"
  FixedString<32> when;
  FixedString<160> subject;
};

struct Remote
{
  Name name;
  Path url;
};

/**
 * @brief What the history of a project folder looks like right now
 *
 * The arrays live in the arena <code>read_snapshot</code> was given.
 */
struct Snapshot
{
  /// git could be run
  bool git = false;
  /// The project folder is inside a repository
  bool repository = false;
  /// The repository's top folder, and the project folder relative to it ("" at the top, else "a/b/")
  Path top;
  Path prefix;
  /// The branch checked out, or "" when detached
  Name branch;
  bool detached = false;
  /// No commit yet
  bool initial = false;
  /// The branch's upstream ("origin/main"), or "" when it has none
  Name upstream;
  int ahead = 0;
  int behind = 0;
  const Change* changes = nullptr;
  std::size_t change_count = 0;
  /// More paths changed than were kept
  bool more_changes = false;
  const Commit* commits = nullptr;
  std::size_t commit_count = 0;
  const Remote* remotes = nullptr;
  std::size_t remote_count = 0;
};

/// How much of a snapshot is kept
struct SnapshotLimits
{
  std::size_t changes = 512;
  std::size_t commits = 100;
  std::size_t remotes = 8;
};

/**
 * @brief Reads the state of the repository holding <code>root</code>, if any
 *
 * A folder that is not in a repository is not an error: <code>repository</code> is false. Neither is
 * a machine without git, which leaves <code>git</code> false. What is an error is git failing in a way
 * that says something is wrong with the repository itself, or <code>dest</code> running out.
 */
Status read_snapshot(
  std::string_view root,
  memory::Arena& scratch,
  memory::Arena& dest,
  Snapshot& out,
  const SnapshotLimits& limits = {});

/**
 * @name Parsers
 *
 * What <code>read_snapshot</code> does with git's output, exposed so the formats are tested against
 * fixed text rather than only against whatever git is installed.
 * @{
 */

/// <code>git status --porcelain=v2 --branch -z</code>; paths are taken relative to <code>prefix</code>
Status parse_status(
  std::string_view text,
  std::string_view prefix,
  memory::Arena& dest,
  std::size_t max_changes,
  Snapshot& out);

/// <code>git log --format=%H%x1f%h%x1f%an%x1f%ar%x1f%s%x1e</code>
Status parse_log(std::string_view text, memory::Arena& dest, std::size_t max_commits, Snapshot& out);

/// <code>git remote -v</code>; each remote once, by its fetch URL
Status parse_remotes(std::string_view text, memory::Arena& dest, std::size_t max_remotes, Snapshot& out);

/** @} */

/**
 * @brief Makes <code>root</code> a repository of its own
 *
 * With <code>ignore_artifacts</code> a <code>.gitignore</code> leaving out <code>artifacts/</code> is
 * written first, unless there is one already: the PNG exports there are made from the levels, so
 * committing them only makes every diff larger.
 */
Status init(std::string_view root, bool ignore_artifacts, memory::Arena& scratch);

/// Makes a bare repository at <code>path</code> (a remote on the local disk, as the tests use)
Status init_bare(std::string_view path, memory::Arena& scratch);

/// Commits every change in the project folder -- and nothing outside it -- with <code>message</code>
Status commit(std::string_view root, std::string_view message, memory::Arena& scratch, const jobs::Progress* cancel);

/**
 * @brief Pushes the branch to its upstream, or to <code>remote</code> as a new upstream if it has none
 *
 * <code>summary</code> gets git's own account of what was pushed.
 */
Status push(
  std::string_view root,
  const Snapshot& state,
  std::string_view remote,
  memory::Arena& scratch,
  const jobs::Progress* cancel,
  FixedString<512>& summary);

/// Adds a remote; refused for a name or a URL that git would read as an option
Status add_remote(std::string_view root, std::string_view name, std::string_view url, memory::Arena& scratch);

/**
 * @brief Puts the project folder's files back to what they were at <code>hash</code>
 *
 * The history is not rewritten and nothing is checked out: the files become what they were, as
 * uncommitted changes, so the restore is itself a version to commit -- and undoing it is restoring
 * the commit before it. Files the project gained since are removed; files git does not track are
 * left alone. Refused while the project folder has uncommitted changes, since those would be lost.
 */
Status restore(std::string_view root, std::string_view hash, memory::Arena& scratch, const jobs::Progress* cancel);

}  // namespace lvl::vcs
