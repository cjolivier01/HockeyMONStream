#include "hstream/src/libs/common/Process.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <iostream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/select.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace hm {
namespace {
// Starts the command the way the child of a fork() used to set itself up, and
// in that order: a process group of its own if asked, the working directory,
// standard input, the two pipes, exec. posix_spawn() does it without copying
// the caller's page tables, which is what a fork() of a process holding
// gigabytes spends its time on. Returns 0 and the child, or the error number
// of the step that failed, with no child left behind.
int start_child(
    const char* executable,
    char* const* arguments,
    char* const* environment,
    const char* directory,
    bool own_group,
    int input_fd,
    int stdout_fd,
    int stderr_fd,
    pid_t* child) {
  posix_spawnattr_t attributes;
  int error = posix_spawnattr_init(&attributes);
  if (error != 0)
    return error;
  posix_spawn_file_actions_t actions;
  error = posix_spawn_file_actions_init(&actions);
  if (error != 0) {
    posix_spawnattr_destroy(&attributes);
    return error;
  }
  // Cancellable commands get their own process group so cancellation also
  // reaches helper processes spawned by tools such as Hugin and enblend.
  if (own_group)
    error = posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP);
  if (error == 0 && directory)
    error = posix_spawn_file_actions_addchdir_np(&actions, directory);
  // Onto its own number, this clears close-on-exec instead (glibc 2.29).
  if (error == 0 && input_fd >= 0)
    error = posix_spawn_file_actions_adddup2(&actions, input_fd, STDIN_FILENO);
  if (error == 0)
    error = posix_spawn_file_actions_adddup2(&actions, stdout_fd, STDOUT_FILENO);
  if (error == 0)
    error = posix_spawn_file_actions_adddup2(&actions, stderr_fd, STDERR_FILENO);
  if (error == 0)
    error = posix_spawn(child, executable, &actions, &attributes, arguments, environment);
  posix_spawn_file_actions_destroy(&actions);
  posix_spawnattr_destroy(&attributes);
  return error;
}

// The shell that starts a command with SIGINT ignored, and what it is told: to ignore the signal and
// become the command. The command is `$0` and its arguments are `"$@"`, so the shell reads none of them.
// There is no `--` before the name: dash, which is `/bin/sh` on Ubuntu, takes one for the command's
// name. The name it is given never begins with a dash instead (NameForShell).
constexpr char kInterruptShell[] = "/bin/sh";
constexpr char kIgnoreInterruptAndBecome[] = "trap '' INT; exec \"$0\" \"$@\"";
// How often a cancelled group is sent SIGINT again while it is asked to end by an interrupt.
constexpr auto kInterruptEvery = std::chrono::seconds(1);

// The name the shell is to become. A name without a slash the shell would look up in PATH, and one
// that begins with a dash bash's `exec` would read as an option: either is the same file of the working
// directory as `./NAME`. That is the file the start without the shell runs too: start_child() calls
// posix_spawn(), not posix_spawnp(), which searches no PATH and takes a name without a slash for a file
// of the child's working directory.
std::string NameForShell(const std::string& name) {
  return name.find('/') == std::string::npos || name.front() == '-' ? "./" + name : name;
}

// Both run_command() calls; their contracts are in Process.h. `kill_after` is the time a
// cancelled group gets between SIGTERM and SIGKILL, and `interrupt_for` the time it is first
// asked by SIGINT, zero for none.
int run(
    const std::vector<std::string>& cmd,
    const std::string& working_dir,
    const std::map<std::string, std::string>& env,
    const std::function<void(const std::string&, const std::string&)>& callback,
    const std::function<bool()>& is_cancelled,
    int input_fd,
    std::chrono::milliseconds kill_after,
    std::chrono::milliseconds interrupt_for) {
  if (cmd.empty()) {
    std::cerr << "Error: command is empty." << std::endl;
    return -1;
  }

  // posix_spawn() takes the environment and the arguments as C string arrays.
  std::vector<std::string> env_strings;
  env_strings.reserve(env.size());
  for (const auto& [name, value] : env)
    env_strings.push_back(name + "=" + value);
  std::vector<char*> envp;
  envp.reserve(env_strings.size() + 1);
  for (auto& value : env_strings)
    envp.push_back(value.data());
  envp.push_back(nullptr);

  const bool cancellable = static_cast<bool>(is_cancelled);
  // A command that is first asked to end by an interrupt is started by the shell, which ignores the
  // signal and becomes it. Any other command is started as it is.
  const bool interruptible = cancellable && interrupt_for.count() > 0;
  const std::string own_name = interruptible ? NameForShell(cmd.front()) : cmd.front();
  std::vector<char*> argv;
  argv.reserve(cmd.size() + 4);
  if (interruptible) {
    argv.push_back(const_cast<char*>(kInterruptShell));
    argv.push_back(const_cast<char*>("-c"));
    argv.push_back(const_cast<char*>(kIgnoreInterruptAndBecome));
    argv.push_back(const_cast<char*>(own_name.c_str()));
    for (size_t index = 1; index < cmd.size(); ++index)
      argv.push_back(const_cast<char*>(cmd[index].c_str()));
  } else {
    for (const auto& argument : cmd)
      argv.push_back(const_cast<char*>(argument.c_str()));
  }
  argv.push_back(nullptr);

  const char* const executable = interruptible ? kInterruptShell : cmd.front().c_str();
  const char* const directory = working_dir.empty() ? nullptr : working_dir.c_str();
  char* const* const arguments = argv.data();
  char* const* const environment = envp.data();

  // Create two pipes: one for stdout and one for stderr.
  int pipe_stdout[2];
  int pipe_stderr[2];
  // O_CLOEXEC is atomic with descriptor creation. Plain pipe()+fcntl() leaves
  // a race where another concurrent child can inherit these write ends and
  // delay EOF until that unrelated command exits.
  if (pipe2(pipe_stdout, O_CLOEXEC) == -1) {
    perror("pipe2 (stdout)");
    return -1;
  }
  if (pipe2(pipe_stderr, O_CLOEXEC) == -1) {
    perror("pipe2 (stderr)");
    close(pipe_stdout[0]);
    close(pipe_stdout[1]);
    return -1;
  }

  pid_t pid = -1;
  const int start_error = start_child(
      executable, arguments, environment, directory, cancellable, input_fd, pipe_stdout[1], pipe_stderr[1], &pid);
  if (start_error != 0) {
    close(pipe_stdout[0]);
    close(pipe_stdout[1]);
    close(pipe_stderr[0]);
    close(pipe_stderr[1]);
    if (start_error == EAGAIN || start_error == ENOMEM) {
      // No process could be made, or a step of the child failed with one of
      // these two: posix_spawn() returns the same number for both.
      errno = start_error;
      perror("posix_spawn");
      return -1;
    }
    // The child could not set itself up or exec. posix_spawn() reports that as
    // an error of its own and has reaped the child. Callers and logs know
    // these failures as a child that wrote one line and exited 127, so say the
    // same where the child said it: its steps before the pipes wrote to this
    // process's standard error, a failed exec into the pipe. Which step it was
    // is worked out here, afterwards: one that is not tested for, such as the
    // process group or a pipe, reads as a failed exec.
    if (directory && access((working_dir + "/.").c_str(), F_OK) != 0)
      fputs("chdir failed\n", stderr);
    else if (input_fd >= 0 && fcntl(input_fd, F_GETFD) == -1)
      fputs("dup2 stdin failed\n", stderr);
    else
      // The shell that was to start the command, where the command is started by one: nothing was
      // started, and the command is not started without it.
      callback(interruptible ? std::string("execve failed: ") + kInterruptShell : std::string("execve failed"), "");
    return 127;
  }
  // A cancellable child leads its process group by now: it made the group
  // before its exec, and posix_spawn() returns after that.

  // Close write ends as we only need to read.
  close(pipe_stdout[1]);
  close(pipe_stderr[1]);

  // Set pipes to non-blocking mode.
  fcntl(pipe_stdout[0], F_SETFL, O_NONBLOCK);
  fcntl(pipe_stderr[0], F_SETFL, O_NONBLOCK);

  std::string buffer_stdout;
  std::string buffer_stderr;
  const int BUFSIZE = 1024;
  char temp_buffer[BUFSIZE];

  bool stdout_open = true;
  bool stderr_open = true;
  bool child_exited = false;
  bool cancellation_requested = false;
  bool cancellation_terminated = false;
  bool cancellation_killed = false;
  int status = 0;
  // When the group was first asked to end, when it was last sent SIGINT, and when it was sent SIGTERM.
  std::chrono::steady_clock::time_point cancellation_started, interrupted_at, terminated_at;
  const auto signal_group = [pid](int number, const char* what) {
    if (::kill(-pid, number) != 0 && errno != ESRCH)
      perror(what);
  };

  // A cancellable command is waited for in 100 ms ticks, so that the callback
  // is asked while the child is quiet. The child's exit as a descriptor
  // (pidfd, Linux 5.3) ends such a wait when the child goes. Without one, a
  // child that outlives its two streams is found at the next tick.
  int exit_fd = is_cancelled ? static_cast<int>(::syscall(SYS_pidfd_open, pid, 0)) : -1;
  if (exit_fd >= FD_SETSIZE) {
    // select() cannot watch a descriptor numbered that high.
    close(exit_fd);
    exit_fd = -1;
  }

  // Loop while either pipe is open. For cancellable commands, keep polling a
  // child that closed its output streams so cancellation remains observable.
  while (stdout_open || stderr_open || (is_cancelled && !child_exited)) {
    if (!child_exited) {
      const pid_t wait_result = ::waitpid(pid, &status, WNOHANG);
      if (wait_result == pid) {
        child_exited = true;
      } else if (wait_result < 0 && errno != EINTR) {
        perror("waitpid");
        child_exited = true;
        status = -1;
      }
    }
    // The child is reaped and both streams have ended: nothing is left, and
    // the select() below would sleep a whole tick over it.
    if (child_exited && !stdout_open && !stderr_open) {
      // This pass reaped a command that had been asked by interrupts alone. What it left in its
      // group gets the termination here, as it gets it below where a stream is still open.
      if (cancellation_requested && !cancellation_terminated)
        signal_group(SIGTERM, "kill(SIGTERM)");
      break;
    }
    if (!cancellation_requested && is_cancelled && is_cancelled()) {
      cancellation_requested = true;
      cancellation_started = std::chrono::steady_clock::now();
      if (interruptible) {
        interrupted_at = cancellation_started;
        signal_group(SIGINT, "kill(SIGINT)");
      } else {
        cancellation_terminated = true;
        terminated_at = cancellation_started;
        signal_group(SIGTERM, "kill(SIGTERM)");
      }
    }
    if (cancellation_requested && !cancellation_terminated) {
      // Asked by an interrupt: again every second, for a command that had no handler for the last
      // one yet, and by a termination once its time is over. The time is the command's: what it
      // left in its group when it has ended itself is terminated at once, as it always was.
      const auto now = std::chrono::steady_clock::now();
      if (child_exited || now - cancellation_started >= interrupt_for) {
        cancellation_terminated = true;
        terminated_at = now;
        signal_group(SIGTERM, "kill(SIGTERM)");
      } else if (now - interrupted_at >= kInterruptEvery) {
        interrupted_at = now;
        signal_group(SIGINT, "kill(SIGINT)");
      }
    }
    if (cancellation_terminated && !cancellation_killed &&
        std::chrono::steady_clock::now() - terminated_at >= kill_after) {
      cancellation_killed = true;
      signal_group(SIGKILL, "kill(SIGKILL)");
    }

    fd_set readfds;
    FD_ZERO(&readfds);
    int maxfd = -1;
    if (stdout_open) {
      FD_SET(pipe_stdout[0], &readfds);
      if (pipe_stdout[0] > maxfd)
        maxfd = pipe_stdout[0];
    }
    if (stderr_open) {
      FD_SET(pipe_stderr[0], &readfds);
      if (pipe_stderr[0] > maxfd)
        maxfd = pipe_stderr[0];
    }
    if (exit_fd >= 0 && !child_exited) {
      FD_SET(exit_fd, &readfds);
      if (exit_fd > maxfd)
        maxfd = exit_fd;
    }
    timeval timeout{0, 100000};
    timeval* timeout_ptr = is_cancelled ? &timeout : nullptr;
    int ret = select(maxfd + 1, &readfds, nullptr, nullptr, timeout_ptr);
    if (ret < 0) {
      if (errno == EINTR)
        continue;
      perror("select");
      break;
    }
    // One wake-up is all the descriptor is for: the next pass reaps the child,
    // and if it cannot yet, the tick asks again instead of this spinning.
    if (exit_fd >= 0 && FD_ISSET(exit_fd, &readfds)) {
      close(exit_fd);
      exit_fd = -1;
    }

    // Check for data from stdout.
    if (stdout_open && FD_ISSET(pipe_stdout[0], &readfds)) {
      ssize_t count = read(pipe_stdout[0], temp_buffer, BUFSIZE);
      if (count > 0) {
        buffer_stdout.append(temp_buffer, count);
        // Process complete lines.
        size_t pos;
        while ((pos = buffer_stdout.find('\n')) != std::string::npos) {
          std::string line = buffer_stdout.substr(0, pos);
          buffer_stdout.erase(0, pos + 1);
          // For a line from stdout, call callback with second parameter filled.
          callback("", line);
        }
      } else if (count == 0) {
        // EOF on stdout.
        stdout_open = false;
        close(pipe_stdout[0]);
        if (!buffer_stdout.empty()) {
          callback("", buffer_stdout);
          buffer_stdout.clear();
        }
      } else if (count < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
        perror("read stdout");
        stdout_open = false;
        close(pipe_stdout[0]);
      }
    }

    // Check for data from stderr.
    if (stderr_open && FD_ISSET(pipe_stderr[0], &readfds)) {
      ssize_t count = read(pipe_stderr[0], temp_buffer, BUFSIZE);
      if (count > 0) {
        buffer_stderr.append(temp_buffer, count);
        // Process complete lines.
        size_t pos;
        while ((pos = buffer_stderr.find('\n')) != std::string::npos) {
          std::string line = buffer_stderr.substr(0, pos);
          buffer_stderr.erase(0, pos + 1);
          // For a line from stderr, call callback with first parameter filled.
          callback(line, "");
        }
      } else if (count == 0) {
        // EOF on stderr.
        stderr_open = false;
        close(pipe_stderr[0]);
        if (!buffer_stderr.empty()) {
          callback(buffer_stderr, "");
          buffer_stderr.clear();
        }
      } else if (count < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
        perror("read stderr");
        stderr_open = false;
        close(pipe_stderr[0]);
      }
    }
  }

  if (exit_fd >= 0)
    close(exit_fd);

  // Wait for the child process to finish.
  if (!child_exited && waitpid(pid, &status, 0) == -1) {
    perror("waitpid");
    return -1;
  }
  if (WIFEXITED(status))
    return WEXITSTATUS(status);
  return -1;
}
} // namespace

int run_command(
    const std::vector<std::string>& cmd,
    const std::string& working_dir,
    const std::map<std::string, std::string>& env,
    std::function<void(const std::string&, const std::string&)> callback,
    const std::function<bool()>& is_cancelled,
    int input_fd) {
  return run(
      cmd,
      working_dir,
      env,
      callback,
      is_cancelled,
      input_fd,
      std::chrono::milliseconds(500),
      std::chrono::milliseconds(0));
}

int run_command(
    const std::vector<std::string>& cmd,
    const std::string& working_dir,
    const std::map<std::string, std::string>& env,
    std::function<void(const std::string&, const std::string&)> callback,
    const std::function<bool()>& is_cancelled,
    std::chrono::milliseconds kill_after,
    std::chrono::milliseconds interrupt_for) {
  return run(cmd, working_dir, env, callback, is_cancelled, -1, kill_after, interrupt_for);
}

// Splits a colon-separated string into a vector of strings.
std::vector<std::string> splitPaths(const std::string& paths) {
  std::vector<std::string> result;
  std::istringstream iss(paths);
  std::string token;
  while (std::getline(iss, token, ':')) {
    if (!token.empty())
      result.push_back(token);
  }
  return result;
}

// Finds the first occurrence of an executable in the paths defined by the given environment variables.
// The environment variables are colon-separated (like PATH).
// Returns the full path as a std::string if found, or std::nullopt otherwise.
std::optional<std::string> findExecutable(const std::string& executable, const std::vector<std::string>& envVars) {
  for (const auto& envVar : envVars) {
    const char* env_value = std::getenv(envVar.c_str());
    if (!env_value)
      continue; // Environment variable not set.

    std::vector<std::string> paths = splitPaths(env_value);
    for (const auto& pathStr : paths) {
      fs::path p = fs::path(pathStr) / executable;
      // You might want to check for executability (e.g. using access() on POSIX),
      // here we simply check if the file exists and is a regular file.
      if (fs::exists(p) && fs::is_regular_file(p)) {
        return p.string();
      }
    }
  }
  return std::nullopt;
}

} // namespace hm
