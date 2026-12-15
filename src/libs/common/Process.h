#pragma once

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

std::optional<std::string> findExecutable(const std::string& executable, const std::vector<std::string>& envVars);
std::vector<std::string> splitPaths(const std::string& paths);

} // namespace hm
