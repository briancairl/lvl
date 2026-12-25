/**
 * @copyright 2026-present Brian Cairl
 *
 * @file process.cpp
 */

// C++ Standard Library
#include <cerrno>
#include <cstring>

#if !defined(__EMSCRIPTEN__)
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;  // NOLINT: POSIX
#endif

// LVL
#include "lvl/core/process.hpp"

namespace lvl::process
{

#if defined(__EMSCRIPTEN__)

Status run(const char* const*, const char* const*, memory::Arena&, Output& out, const jobs::Progress*, const Limits&)
{
  out = Output{};
  return Status::error("running other programs is not available in the browser");
}

#else

namespace
{

/// A capture buffer that keeps what fits and remembers that something did not
struct Sink
{
  char* data = nullptr;
  std::size_t capacity = 0;
  std::size_t size = 0;
  bool truncated = false;
};

/// Reads what is waiting on <code>fd</code> into <code>sink</code>; false once the stream has ended
bool drain(int fd, Sink& sink)
{
  char scratch[4096];
  for (;;)
  {
    const ssize_t n = ::read(fd, scratch, sizeof(scratch));
    if (n > 0)
    {
      const std::size_t room = sink.capacity - sink.size;
      const std::size_t keep = (static_cast<std::size_t>(n) < room) ? static_cast<std::size_t>(n) : room;
      std::memcpy(sink.data + sink.size, scratch, keep);
      sink.size += keep;
      sink.truncated = sink.truncated or keep < static_cast<std::size_t>(n);
      continue;
    }
    if (n == 0)
    {
      return false;
    }
    if (errno == EINTR)
    {
      continue;
    }
    // EAGAIN: nothing more for now. Anything else: treat the stream as over.
    return errno == EAGAIN or errno == EWOULDBLOCK;
  }
}

/// The key of a <code>KEY=VALUE</code> entry, '=' excluded
std::string_view key_of(const char* entry)
{
  const char* eq = std::strchr(entry, '=');
  return (eq == nullptr) ? std::string_view{entry} : std::string_view{entry, static_cast<std::size_t>(eq - entry)};
}

/// This process's environment with <code>extra</code> laid over it, in <code>arena</code>
char** merged_environment(const char* const* extra, memory::Arena& arena, Status& status)
{
  std::size_t base = 0;
  while (environ[base] != nullptr)
  {
    ++base;
  }
  std::size_t added = 0;
  while (extra != nullptr and extra[added] != nullptr)
  {
    ++added;
  }
  const std::size_t bytes = (base + added + 1) * sizeof(char*);
  if (memory::available(arena) < bytes + alignof(char*))
  {
    status = Status::error("not enough memory to start a program (%zu bytes for its environment)", bytes);
    return nullptr;
  }
  char** env = memory::allocate<char*>(arena, base + added + 1);
  std::size_t n = 0;
  for (std::size_t i = 0; i < base; ++i)
  {
    bool replaced = false;
    for (std::size_t j = 0; j < added and !replaced; ++j)
    {
      replaced = key_of(environ[i]) == key_of(extra[j]);
    }
    if (!replaced)
    {
      env[n++] = environ[i];
    }
  }
  for (std::size_t j = 0; j < added; ++j)
  {
    env[n++] = const_cast<char*>(extra[j]);  // NOLINT: posix_spawn's signature, it does not write
  }
  env[n] = nullptr;
  return env;
}

}  // namespace

Status run(
  const char* const* argv,
  const char* const* env,
  memory::Arena& arena,
  Output& out,
  const jobs::Progress* cancel,
  const Limits& limits)
{
  out = Output{};
  LVL_ASSERT(argv != nullptr and argv[0] != nullptr) << "a program to run has to be named";
  if (memory::available(arena) < limits.out_bytes + limits.err_bytes + 64)
  {
    return Status::error(
      "not enough memory to capture '%s' (%zu bytes wanted, %zu free)",
      argv[0],
      limits.out_bytes + limits.err_bytes,
      memory::available(arena));
  }
  Sink sinks[2];
  sinks[0].data = memory::allocate<char>(arena, limits.out_bytes);
  sinks[0].capacity = limits.out_bytes;
  sinks[1].data = memory::allocate<char>(arena, limits.err_bytes);
  sinks[1].capacity = limits.err_bytes;

  Status status;
  char** envp = merged_environment(env, arena, status);
  if (envp == nullptr)
  {
    return status;
  }

  int pipes[2][2] = {{-1, -1}, {-1, -1}};
  for (auto& p : pipes)
  {
    if (::pipe2(p, O_CLOEXEC) != 0)
    {
      for (auto& q : pipes)
      {
        for (int fd : q)
        {
          if (fd >= 0)
          {
            ::close(fd);
          }
        }
      }
      return Status::error("could not make a pipe for '%s': %s", argv[0], std::strerror(errno));
    }
  }

  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
  posix_spawn_file_actions_adddup2(&actions, pipes[0][1], 1);
  posix_spawn_file_actions_adddup2(&actions, pipes[1][1], 2);
  posix_spawnattr_t attributes;
  posix_spawnattr_init(&attributes);
  // Its own process group, so cancelling can end everything it started too
  posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP);
  posix_spawnattr_setpgroup(&attributes, 0);

  pid_t pid = -1;
  const int spawned = ::posix_spawnp(
    &pid,
    argv[0],
    &actions,
    &attributes,
    const_cast<char* const*>(argv),  // NOLINT: posix_spawn's signature, it does not write
    envp);
  posix_spawn_file_actions_destroy(&actions);
  posix_spawnattr_destroy(&attributes);
  ::close(pipes[0][1]);
  ::close(pipes[1][1]);
  if (spawned != 0)
  {
    ::close(pipes[0][0]);
    ::close(pipes[1][0]);
    if (spawned == ENOENT)
    {
      return Status::error("'%s' was not found: is it installed and on the PATH?", argv[0]);
    }
    return Status::error("could not start '%s': %s", argv[0], std::strerror(spawned));
  }

  ::fcntl(pipes[0][0], F_SETFL, ::fcntl(pipes[0][0], F_GETFL) | O_NONBLOCK);
  ::fcntl(pipes[1][0], F_SETFL, ::fcntl(pipes[1][0], F_GETFL) | O_NONBLOCK);
  bool open[2] = {true, true};
  while (open[0] or open[1])
  {
    if (cancel != nullptr and cancel->cancelled() and !out.cancelled)
    {
      out.cancelled = true;
      ::kill(-pid, SIGTERM);
    }
    pollfd fds[2];
    nfds_t count = 0;
    int which[2] = {0, 0};
    for (int i = 0; i < 2; ++i)
    {
      if (open[i])
      {
        fds[count] = pollfd{.fd = pipes[i][0], .events = POLLIN, .revents = 0};
        which[count++] = i;
      }
    }
    // A short timeout, so a cancel is noticed while the program is quiet (a push waiting on the
    // network prints nothing for a long time)
    const int ready = ::poll(fds, count, 100);
    if (ready < 0 and errno != EINTR)
    {
      break;
    }
    for (nfds_t k = 0; ready > 0 and k < count; ++k)
    {
      if ((fds[k].revents & (POLLIN | POLLHUP | POLLERR)) != 0)
      {
        open[which[k]] = drain(fds[k].fd, sinks[which[k]]);
      }
    }
  }
  ::close(pipes[0][0]);
  ::close(pipes[1][0]);

  int wstatus = 0;
  while (::waitpid(pid, &wstatus, 0) < 0 and errno == EINTR)
  {
  }
  out.exit_code = WIFEXITED(wstatus) ? WEXITSTATUS(wstatus) : -1;
  out.out = std::string_view{sinks[0].data, sinks[0].size};
  out.err = std::string_view{sinks[1].data, sinks[1].size};
  out.truncated = sinks[0].truncated or sinks[1].truncated;
  return Status::okay();
}

#endif

}  // namespace lvl::process
