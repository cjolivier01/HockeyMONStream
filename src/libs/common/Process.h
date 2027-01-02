#pragma once

#include <chrono>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>
namespace hm {

/**
 * @brief Launches a command in a specified working directory with a custom environment.
 *
 * This function starts a child process with posix_spawn(), in the working directory (if provided)
 * and with exactly the provided environment variables. No PATH search is made for the executable.
 * The child's stdout and stderr are captured using pipes. As data is received from either
 * stream, it is buffered until a full line (terminated by a newline) is available.
 * Once a full line is captured, the callback is invoked with that line. For output from stdout,
 * the callback is called with the second parameter set, and for stderr, the first parameter is set.
 *
 * @param cmd A vector of strings representing the command line. The first element should be the executable.
 * @param working_dir The directory in which the command should be executed. If empty, no directory change is performed.
 * @param env The environment variables for the new process.
 * @param callback A function to be called when a full line is captured from stdout or stderr.
 *        For a stdout line, callback is called as callback("", line); for stderr, as callback(line, "").
 * @param is_cancelled If set, the command leads a process group of its own and this is asked at least
 *        every 100 ms until the command and its output have ended; once it returns true the group gets
 *        SIGTERM, and SIGKILL 500 ms later. It is first asked after the command has been exec'ed, so
 *        neither a cancellation nor a caller's time limit cuts short a start that blocks, such as one
 *        from storage that does not answer.
 *
 * Neither callback may throw. Nothing is undone when one does: the command is left running and
 * unreaped, and the descriptors of this call stay open in this process.
 *
 * @return int The exit code of the child process, or -1 on error. A command whose executable or working
 *         directory cannot be used reads as a child that exited 127: after the stderr line "execve failed"
 *         when the executable cannot be run, after "chdir failed" on this process's own stderr for the
 *         working directory.
 */

int run_command(
    const std::vector<std::string>& cmd,
    const std::string& working_dir,
    const std::map<std::string, std::string>& env,
    std::function<void(const std::string&, const std::string&)> callback,
    const std::function<bool()>& is_cancelled = {},
    // Optional borrowed descriptor; caller keeps it open for this call.
    // A regular input file avoids pipe backpressure for batch tools.
    int input_fd = -1);

/**
 * @brief The same, for a command that needs longer than 500 ms to end a cancellation by itself.
 *
 * A tool can be killed half a second after it was asked to stop. A command that holds something
 * only it can give back, such as a game it has claimed, cannot: killed, it leaves that behind.
 * The cancelled group gets SIGTERM and, if any of it is still there `kill_after` later, SIGKILL.
 * The call returns as soon as the command and its output have ended, so the whole of `kill_after`
 * is spent only on a command that does not end. The command's standard input is the caller's.
 *
 * `interrupt_for`, where it is more than zero and the command can be cancelled, is for a command
 * that ends an interrupt in order and does not end a termination so: one that gives back what it
 * holds at SIGINT and dies with it at SIGTERM. Its cancelled group first gets SIGINT, and SIGINT
 * again every second. SIGTERM follows when the command is still there `interrupt_for` after the
 * first SIGINT, or as soon as the command has ended and left some of its group behind, and
 * `kill_after` runs from that SIGTERM.
 *
 * Such a command is started with SIGINT ignored. A program installs its handler when it is ready
 * to end in order, and an interrupt that came before that would end it by the signal's default
 * action, with what it holds. Ignored, that interrupt is lost, and a later one of the repeats is
 * taken. posix_spawn() can give a child a signal's default or a blocked one, not an ignored one,
 * so the command is started by `/bin/sh -c 'trap "" INT; exec "$0" "$@"'` with the command as
 * `$0` and its arguments as `"$@"`: the shell becomes the command, in the same process and process
 * group, and no argument is quoted, split or read by the shell. What this form changes, and only
 * this form:
 *  - Whatever the command starts before it installs a handler of its own inherits the ignored
 *    interrupt; what it starts afterwards has the default again, as after any exec.
 *  - An executable named without a slash, or by a name that begins with a dash, is given to the
 *    shell as `./NAME`: still that file of the working directory and no PATH search, and the
 *    command sees that as its own name.
 *  - The command's environment is the shell's. A shell sets the variables that are its own: dash
 *    makes `PWD` the working directory and, where the environment names them, `IFS` its default,
 *    `OPTIND` 1 and `PPID` the number of the shell's parent, and it leaves out a variable whose
 *    name is not a shell's, such as an exported bash function. Every other variable arrives as it
 *    was given. bash as `/bin/sh` was seen to do more to its own: it adds `SHLVL`, sets `LINENO`
 *    as well, and drops `PPID`, `PS1`, `PS2`, `_` and an `OLDPWD` that is no directory.
 *  - A command that cannot be run is the shell's to report: its own line on standard error and
 *    status 126 or 127, with no "execve failed" line; and a text file that execve() refuses is
 *    run by the shell as a script.
 *  - Where `/bin/sh` itself cannot be started, nothing is started: the call reads as a child that
 *    wrote "execve failed: /bin/sh" and exited 127. The command is never started without the shell.
 *  - A command that is itself a script may not be able to take the interrupt: a shell cannot trap
 *    a signal that was ignored when it started, and Python, started so, raises no
 *    KeyboardInterrupt (a script can still install a handler of its own). A script that relies on
 *    either runs on to the SIGTERM. One that execs a program with a handler, or waits for one it
 *    started, is stopped in order through that program.
 *  - `is_cancelled` is first asked once the shell has been exec'ed, while the shell has still to
 *    become the command, and not after the command's own exec. A cancellation that comes before
 *    the shell has run its `trap` ends the shell by the interrupt, and no command is started. One
 *    that comes while the shell's exec of the command blocks, as from storage that does not
 *    answer, is answered by the SIGTERM, `interrupt_for` later: the interrupts before it are
 *    ignored.
 * With `interrupt_for` zero, or with no `is_cancelled`, the command is started and cancelled
 * exactly as without it: no shell, and SIGTERM first.
 */
int run_command(
    const std::vector<std::string>& cmd,
    const std::string& working_dir,
    const std::map<std::string, std::string>& env,
    std::function<void(const std::string&, const std::string&)> callback,
    const std::function<bool()>& is_cancelled,
    std::chrono::milliseconds kill_after,
    std::chrono::milliseconds interrupt_for = std::chrono::milliseconds(0));

std::optional<std::string> findExecutable(const std::string& executable, const std::vector<std::string>& envVars);
std::vector<std::string> splitPaths(const std::string& paths);

} // namespace hm
