/**
 * @copyright 2026-present Brian Cairl
 *
 * @file git.cpp
 */

// C++ Standard Library
#include <cstdlib>
#include <initializer_list>
#include <string_view>

// LVL
#include "lvl/core/file.hpp"
#include "lvl/core/format.hpp"
#include "lvl/core/process.hpp"
#include "lvl/vcs/git.hpp"

namespace lvl::vcs
{
namespace
{

constexpr std::size_t kMaxArgs = 24;

/// Line endings and spaces off both ends
std::string_view trim(std::string_view s)
{
  while (!s.empty() and (s.front() == ' ' or s.front() == '\n' or s.front() == '\r' or s.front() == '\t'))
  {
    s.remove_prefix(1);
  }
  while (!s.empty() and (s.back() == ' ' or s.back() == '\n' or s.back() == '\r' or s.back() == '\t'))
  {
    s.remove_suffix(1);
  }
  return s;
}

/// The part of <code>s</code> before <code>sep</code>, which is removed from <code>s</code> with it
std::string_view take(std::string_view& s, char sep)
{
  const std::size_t at = s.find(sep);
  const std::string_view head = s.substr(0, at);
  s = (at == std::string_view::npos) ? std::string_view{} : s.substr(at + 1);
  return head;
}

/// What git said about a failure, compressed onto one line of a Status
Status failure(const char* what, const process::Output& out)
{
  std::string_view why = trim(out.err.empty() ? out.out : out.err);
  // git's own messages lead with "fatal: " or "error: ", which a dialog does not need
  for (const std::string_view lead : {std::string_view{"fatal: "}, std::string_view{"error: "}})
  {
    if (why.substr(0, lead.size()) == lead)
    {
      why.remove_prefix(lead.size());
    }
  }
  if (out.cancelled)
  {
    return Status::error("git %s was cancelled", what);
  }
  return Status::error(
    "git %s failed (exit %d): %.*s",
    what,
    out.exit_code,
    static_cast<int>(std::min<std::size_t>(why.size(), 400)),
    why.data());
}

/**
 * @brief Runs <code>git -C root ARGS...</code>
 *
 * Prompting is off (a missing credential fails instead of waiting for a password no one can type),
 * optional locks are off (a status read must not fight another git over the index), messages are in
 * the C locale (they are shown as they are, and parsed in one place), and an ssh transport is put in
 * batch mode unless the user has said how ssh is to be run.
 */
Status git(
  std::string_view root,
  std::initializer_list<const char*> args,
  memory::Arena& scratch,
  process::Output& out,
  const jobs::Progress* cancel = nullptr)
{
  const Path where{root};
  const char* argv[kMaxArgs + 1] = {};
  std::size_t n = 0;
  argv[n++] = "git";
  argv[n++] = "-C";
  argv[n++] = where.c_str();
  argv[n++] = "-c";
  argv[n++] = "core.quotepath=off";
  LVL_ASSERT_LE(n + args.size(), kMaxArgs);
  for (const char* a : args)
  {
    argv[n++] = a;
  }
  argv[n] = nullptr;
  const char* env[8] = {"GIT_TERMINAL_PROMPT=0", "GIT_OPTIONAL_LOCKS=0", "LC_ALL=C", nullptr};
  std::size_t e = 3;
  if (std::getenv("GIT_SSH_COMMAND") == nullptr and std::getenv("GIT_SSH") == nullptr)
  {
    env[e++] = "GIT_SSH_COMMAND=ssh -o BatchMode=yes";
  }
  env[e] = nullptr;
  return process::run(argv, env, scratch, out, cancel);
}

/// <code>git(...)</code> that must also exit 0
Status git_ok(
  const char* what,
  std::string_view root,
  std::initializer_list<const char*> args,
  memory::Arena& scratch,
  process::Output& out,
  const jobs::Progress* cancel = nullptr)
{
  LVL_RETURN_IF_ERROR(git(root, args, scratch, out, cancel));
  return (out.exit_code == 0 and !out.cancelled) ? Status::okay() : failure(what, out);
}

/// Room for <code>count</code> of <code>T</code> in <code>dest</code>, or a Status saying there is not
template <typename T> Status reserve(memory::Arena& dest, std::size_t count, T*& out)
{
  if (memory::available(dest) < count * sizeof(T) + alignof(T))
  {
    return Status::error("not enough memory to hold the project's history (%zu entries)", count);
  }
  out = memory::allocate<T>(dest, count, T{});
  return Status::okay();
}

/// <code>path</code> relative to the project folder, given the folder's place in the repository
std::string_view under(std::string_view path, std::string_view prefix)
{
  return (path.substr(0, prefix.size()) == prefix) ? path.substr(prefix.size()) : path;
}

/// Skips <code>count</code> space-separated fields of a status record, leaving the path
std::string_view after_fields(std::string_view record, int count)
{
  for (int i = 0; i < count and !record.empty(); ++i)
  {
    take(record, ' ');
  }
  return record;
}

int to_int(std::string_view s)
{
  int value = 0;
  for (const char c : s)
  {
    if (c < '0' or c > '9')
    {
      break;
    }
    value = value * 10 + (c - '0');
  }
  return value;
}

/// An argument git could take for an option rather than a value
bool looks_like_option(std::string_view s) { return s.empty() or s.front() == '-'; }

}  // namespace

bool available() { return process::kAvailable; }

Status parse_status(
  std::string_view text,
  std::string_view prefix,
  memory::Arena& dest,
  std::size_t max_changes,
  Snapshot& out)
{
  // Counted first, so only what is kept is allocated
  std::size_t entries = 0;
  for (std::string_view rest = text; !rest.empty();)
  {
    const std::string_view record = take(rest, '\0');
    if (record.size() > 2 and record[0] != '#' and record[1] == ' ')
    {
      ++entries;
      if (record[0] == '2')
      {
        take(rest, '\0');  // the rename's origin
      }
    }
  }
  Change* changes = nullptr;
  const std::size_t kept = std::min(entries, max_changes);
  LVL_RETURN_IF_ERROR(reserve(dest, kept, changes));
  out.changes = changes;
  out.change_count = 0;
  out.more_changes = entries > kept;

  for (std::string_view rest = text; !rest.empty();)
  {
    const std::string_view record = take(rest, '\0');
    if (record.substr(0, 2) == "# ")
    {
      std::string_view header = record.substr(2);
      const std::string_view key = take(header, ' ');
      if (key == "branch.oid")
      {
        out.initial = header == "(initial)";
      }
      else if (key == "branch.head")
      {
        out.detached = header == "(detached)";
        out.branch.assign(out.detached ? std::string_view{} : header);
      }
      else if (key == "branch.upstream")
      {
        out.upstream.assign(header);
      }
      else if (key == "branch.ab")
      {
        const std::string_view ahead = take(header, ' ');
        out.ahead = to_int(ahead.substr(1));
        out.behind = to_int(header.substr(1));
      }
      continue;
    }
    if (record.size() < 3 or record[1] != ' ')
    {
      continue;
    }
    Change change;
    std::string_view path;
    std::string_view from;
    switch (record[0])
    {
    case '1':
      change.staged = record[2];
      change.unstaged = record.size() > 3 ? record[3] : '.';
      path = after_fields(record, 8);
      break;
    case '2':
      change.staged = record[2];
      change.unstaged = record.size() > 3 ? record[3] : '.';
      path = after_fields(record, 9);
      from = take(rest, '\0');
      break;
    case 'u':
      change.staged = 'U';
      change.unstaged = 'U';
      path = after_fields(record, 10);
      break;
    case '?':
      change.staged = '?';
      change.unstaged = '?';
      path = record.substr(2);
      break;
    default:
      continue;
    }
    if (out.change_count < kept)
    {
      change.path.assign(under(path, prefix));
      change.from.assign(under(from, prefix));
      changes[out.change_count++] = change;
    }
  }
  return Status::okay();
}

Status parse_log(std::string_view text, memory::Arena& dest, std::size_t max_commits, Snapshot& out)
{
  std::size_t entries = 0;
  for (const char c : text)
  {
    entries += (c == '\x1e') ? 1 : 0;
  }
  Commit* commits = nullptr;
  const std::size_t kept = std::min(entries, max_commits);
  LVL_RETURN_IF_ERROR(reserve(dest, kept, commits));
  out.commits = commits;
  out.commit_count = 0;
  for (std::string_view rest = text; out.commit_count < kept and !rest.empty();)
  {
    std::string_view record = trim(take(rest, '\x1e'));
    if (record.empty())
    {
      continue;
    }
    Commit& c = commits[out.commit_count++];
    c.hash.assign(take(record, '\x1f'));
    c.short_hash.assign(take(record, '\x1f'));
    c.author.assign(take(record, '\x1f'));
    c.when.assign(take(record, '\x1f'));
    c.subject.assign(record);
  }
  return Status::okay();
}

Status parse_remotes(std::string_view text, memory::Arena& dest, std::size_t max_remotes, Snapshot& out)
{
  Remote* remotes = nullptr;
  LVL_RETURN_IF_ERROR(reserve(dest, max_remotes, remotes));
  out.remotes = remotes;
  out.remote_count = 0;
  for (std::string_view rest = text; out.remote_count < max_remotes and !rest.empty();)
  {
    std::string_view line = take(rest, '\n');
    const std::string_view name = take(line, '\t');
    const std::size_t space = line.rfind(' ');
    if (name.empty() or space == std::string_view::npos or line.substr(space) != " (fetch)")
    {
      continue;
    }
    remotes[out.remote_count].name.assign(name);
    remotes[out.remote_count].url.assign(line.substr(0, space));
    ++out.remote_count;
  }
  return Status::okay();
}

Status read_snapshot(
  std::string_view root,
  memory::Arena& scratch,
  memory::Arena& dest,
  Snapshot& out,
  const SnapshotLimits& limits)
{
  out = Snapshot{};
  const memory::Scope rewind{scratch};
  process::Output run;
  if (!git(root, {"rev-parse", "--show-toplevel", "--show-prefix"}, scratch, run).ok)
  {
    // git itself could not be started: not installed, or no processes here. Not an error -- the
    // window says so -- since a project works without history.
    return Status::okay();
  }
  out.git = true;
  if (run.exit_code != 0)
  {
    if (run.err.find("not a git repository") != std::string_view::npos)
    {
      return Status::okay();
    }
    return failure("rev-parse", run);
  }
  out.repository = true;
  std::string_view lines = run.out;
  out.top.assign(trim(take(lines, '\n')));
  out.prefix.assign(trim(take(lines, '\n')));

  LVL_RETURN_IF_ERROR(git_ok(
    "status", root, {"status", "--porcelain=v2", "--branch", "-z", "--untracked-files=all", "--", "."}, scratch, run));
  LVL_RETURN_IF_ERROR(parse_status(run.out, out.prefix.view(), dest, limits.changes, out));
  if (!out.initial)
  {
    const auto count = format<32>("-n%zu", limits.commits);
    const FixedString<32> n{count};
    LVL_RETURN_IF_ERROR(
      git_ok("log", root, {"log", n.c_str(), "--format=%H%x1f%h%x1f%an%x1f%ar%x1f%s%x1e", "--", "."}, scratch, run));
    LVL_RETURN_IF_ERROR(parse_log(run.out, dest, limits.commits, out));
  }
  LVL_RETURN_IF_ERROR(git_ok("remote", root, {"remote", "-v"}, scratch, run));
  return parse_remotes(run.out, dest, limits.remotes, out);
}

Status init(std::string_view root, bool ignore_artifacts, memory::Arena& scratch)
{
  const memory::Scope rewind{scratch};
  if (ignore_artifacts)
  {
    const auto ignore = format<sizeof(Path) + 16>("%.*s/.gitignore", static_cast<int>(root.size()), root.data());
    const Path path{ignore};
    if (!file::exists(path.c_str()))
    {
      constexpr std::string_view kIgnore =
        "# PNG exports, made from the levels: rebuilt rather than versioned\nartifacts/\n";
      LVL_RETURN_IF_ERROR(file::write(path.c_str(), kIgnore.data(), kIgnore.size()));
    }
  }
  process::Output run;
  return git_ok("init", root, {"init", "-q"}, scratch, run);
}

Status init_bare(std::string_view path, memory::Arena& scratch)
{
  const memory::Scope rewind{scratch};
  const Path where{path};
  const char* argv[] = {"git", "init", "-q", "--bare", where.c_str(), nullptr};
  process::Output run;
  LVL_RETURN_IF_ERROR(process::run(argv, nullptr, scratch, run));
  return (run.exit_code == 0) ? Status::okay() : failure("init --bare", run);
}

Status commit(std::string_view root, std::string_view message, memory::Arena& scratch, const jobs::Progress* cancel)
{
  if (trim(message).empty())
  {
    return Status::error("a version needs a message saying what changed");
  }
  const memory::Scope rewind{scratch};
  process::Output run;
  // Every change under the project folder, new files included -- and with the pathspec on the
  // commit as well, only those: anything the user had staged elsewhere in a larger repository stays
  // staged and uncommitted
  LVL_RETURN_IF_ERROR(git_ok("add", root, {"add", "-A", "--", "."}, scratch, run, cancel));
  const FixedString<2048> text{message};
  return git_ok("commit", root, {"commit", "-q", "-m", text.c_str(), "--", "."}, scratch, run, cancel);
}

Status push(
  std::string_view root,
  const Snapshot& state,
  std::string_view remote,
  memory::Arena& scratch,
  const jobs::Progress* cancel,
  FixedString<512>& summary)
{
  summary.clear();
  if (state.detached)
  {
    return Status::error("nothing to push: no branch is checked out");
  }
  if (state.initial)
  {
    return Status::error("nothing to push: make a version first");
  }
  const memory::Scope rewind{scratch};
  process::Output run;
  if (!state.upstream.empty())
  {
    LVL_RETURN_IF_ERROR(git_ok("push", root, {"push", "--porcelain"}, scratch, run, cancel));
  }
  else
  {
    if (looks_like_option(remote))
    {
      return Status::error("the branch has no upstream, and there is no remote to push it to");
    }
    const Name to{remote};
    // HEAD rather than the branch's name, so whatever is checked out is what goes, under its own name
    LVL_RETURN_IF_ERROR(git_ok("push", root, {"push", "--porcelain", "-u", to.c_str(), "HEAD"}, scratch, run, cancel));
  }
  // "--porcelain" puts one line per ref on stdout: "<flag>\t<from>:<to>\t<summary>"
  for (std::string_view rest = run.out; !rest.empty();)
  {
    std::string_view line = take(rest, '\n');
    if (line.size() > 2 and line[1] == '\t')
    {
      take(line, '\t');
      const std::string_view refs = take(line, '\t');
      summary.assign(format<512>(
        "%.*s (%.*s)", static_cast<int>(refs.size()), refs.data(), static_cast<int>(line.size()), line.data()));
    }
  }
  return Status::okay();
}

Status add_remote(std::string_view root, std::string_view name, std::string_view url, memory::Arena& scratch)
{
  if (looks_like_option(name) or name.find_first_of(" \t\n") != std::string_view::npos)
  {
    return Status::error("'%.*s' cannot name a remote", static_cast<int>(name.size()), name.data());
  }
  if (looks_like_option(trim(url)))
  {
    return Status::error("'%.*s' is not a remote URL", static_cast<int>(url.size()), url.data());
  }
  const memory::Scope rewind{scratch};
  const Name n{name};
  const Path u{trim(url)};
  process::Output run;
  return git_ok("remote add", root, {"remote", "add", n.c_str(), u.c_str()}, scratch, run);
}

Status restore(std::string_view root, std::string_view hash, memory::Arena& scratch, const jobs::Progress* cancel)
{
  if (hash.size() < 4 or hash.size() > 40 or hash.find_first_not_of("0123456789abcdef") != std::string_view::npos)
  {
    return Status::error("'%.*s' does not name a version", static_cast<int>(hash.size()), hash.data());
  }
  const memory::Scope rewind{scratch};
  process::Output run;
  LVL_RETURN_IF_ERROR(git_ok("status", root, {"status", "--porcelain", "--", "."}, scratch, run, cancel));
  if (!trim(run.out).empty())
  {
    return Status::error("the project has changes that are not in a version yet: commit them before restoring");
  }
  const FixedString<64> source{format<64>("--source=%.*s", static_cast<int>(hash.size()), hash.data())};
  return git_ok(
    "restore", root, {"restore", source.c_str(), "--staged", "--worktree", "--", "."}, scratch, run, cancel);
}

}  // namespace lvl::vcs
