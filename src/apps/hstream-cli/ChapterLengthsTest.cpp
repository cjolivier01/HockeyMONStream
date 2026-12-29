// hm::application::ChapterLengths asks its reader once for a file that stays the one it was, and again for a
// file that is another, for a read that gave no length and for a path that is no regular file. The reader is
// the test's own and counts. So is the look at a file, but for the last two cases, whose files are a few
// bytes the test writes: no recording is opened.
#include "ChapterLengths.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

using hm::application::ChapterLength;
using hm::application::ChapterLengths;

int failures = 0;

void Check(bool held, const std::string& what) {
  if (!held) {
    ++failures;
    std::cerr << "FAILED: " << what << "\n";
  }
}

bool Same(const ChapterLength& one, const ChapterLength& other) {
  return (one.fps == other.fps || (std::isnan(one.fps) && std::isnan(other.fps))) &&
      one.frame_count == other.frame_count;
}

// A reader that counts. Each of its answers is another: the first has 1000 frames and every later one a frame
// more, so a length it gave before is told from one it gives now.
struct Reader {
  std::atomic<int> asked{0};
  double fps = 25.0;
  std::string last;

  ChapterLengths::Reader Function() {
    return [this](const std::string& path) {
      last = path;
      return ChapterLength{fps, static_cast<size_t>(1000 + asked++)};
    };
  }
};

// What the test's look answers for a path: the states it is given, one an ask, and the last of them from
// then on. An answer of -1 fills the state all the same: what a look leaves there when it fails is not said.
struct Shown {
  struct stat state{};
  int answer = 0;
};
std::map<std::string, std::deque<Shown>> shown;
std::atomic<int> looked{0};

int ShowFile(const char* path, struct stat* file) {
  ++looked;
  const auto states = shown.find(path);
  if (states == shown.end() || states->second.empty())
    return -1;
  const Shown now = states->second.front();
  if (states->second.size() > 1)
    states->second.pop_front();
  *file = now.state;
  return now.answer;
}

// A regular file of 5,000 bytes on device 7 with inode 11, last written and changed at two different times.
struct stat Regular() {
  struct stat state{};
  state.st_mode = S_IFREG | 0644;
  state.st_dev = 7;
  state.st_ino = 11;
  state.st_size = 5000;
  state.st_mtim.tv_sec = 1700000000;
  state.st_mtim.tv_nsec = 123456789;
  state.st_ctim.tv_sec = 1700000100;
  state.st_ctim.tv_nsec = 987654321;
  return state;
}

void Show(const std::string& path, std::deque<Shown> states) {
  shown[path] = std::move(states);
}

void OneReadAFile() {
  shown.clear();
  Show("/game/chapter.mp4", {{Regular()}});
  Reader reader;
  ChapterLengths lengths(reader.Function(), ShowFile);
  const int before = looked;
  const ChapterLength first = lengths.Of("/game/chapter.mp4");
  Check(reader.asked == 1 && Same(first, {25.0, 1000}), "The first ask did not give what the reader read");
  Check(reader.last == "/game/chapter.mp4", "The reader was asked for another path: " + reader.last);
  Check(looked == before + 2, "A read is not between two looks at the file");
  const ChapterLength second = lengths.Of("/game/chapter.mp4"), third = lengths.Of("/game/chapter.mp4");
  Check(reader.asked == 1, "A file that stayed the same was read again");
  Check(Same(second, first) && Same(third, first), "A remembered length is not the one the reader gave");
  Check(looked == before + 4, "A remembered length cost more than one look at the file");
  Check(lengths.Reads() == 1, "The count of reads is not the reader's");
  // One frame at a rate is a length.
  int asked = 0;
  ChapterLengths shortest(
      [&](const std::string&) {
        ++asked;
        return ChapterLength{25.0, 1};
      },
      ShowFile);
  shortest.Of("/game/chapter.mp4");
  Check(Same(shortest.Of("/game/chapter.mp4"), {25.0, 1}) && asked == 1, "A length of one frame was not remembered");
}

// Each part of what tells a file, changed alone: the file is read again, once.
void EachPartOfTheIdentity() {
  struct Part {
    const char* name;
    void (*change)(struct stat&);
  };
  const Part parts[] = {
      {"the device", [](struct stat& state) { state.st_dev += 1; }},
      {"the inode", [](struct stat& state) { state.st_ino += 1; }},
      {"the size", [](struct stat& state) { state.st_size += 1; }},
      {"the second of the last write", [](struct stat& state) { state.st_mtim.tv_sec += 1; }},
      {"the nanosecond of the last write", [](struct stat& state) { state.st_mtim.tv_nsec += 1; }},
      {"the second of the last change", [](struct stat& state) { state.st_ctim.tv_sec += 1; }},
      {"the nanosecond of the last change", [](struct stat& state) { state.st_ctim.tv_nsec += 1; }},
  };
  for (const Part& part : parts) {
    shown.clear();
    Show("/game/chapter.mp4", {{Regular()}});
    Reader reader;
    ChapterLengths lengths(reader.Function(), ShowFile);
    lengths.Of("/game/chapter.mp4");
    struct stat other = Regular();
    part.change(other);
    Show("/game/chapter.mp4", {{other}});
    const ChapterLength changed = lengths.Of("/game/chapter.mp4");
    Check(
        reader.asked == 2 && Same(changed, {25.0, 1001}),
        std::string("A file that differs in ") + part.name + " was not read again");
    const ChapterLength again = lengths.Of("/game/chapter.mp4");
    Check(
        reader.asked == 2 && Same(again, changed),
        std::string("A file that differs in ") + part.name + " was not remembered as it is now");
  }
}

// A read that gave no length is asked for again, and what it gave is handed on as it is.
void NoLengthIsNotRemembered() {
  const double infinite = std::numeric_limits<double>::infinity();
  const double not_a_number = std::numeric_limits<double>::quiet_NaN();
  struct Row {
    const char* name;
    ChapterLength length;
  };
  const Row rows[] = {
      {"neither a rate nor frames", {0.0, 0}},
      {"frames and no rate", {0.0, 1000}},
      {"a rate and no frames", {25.0, 0}},
      {"a rate below zero", {-25.0, 1000}},
      {"an infinite rate", {infinite, 1000}},
      {"a rate that is no number", {not_a_number, 1000}},
  };
  for (const Row& row : rows) {
    shown.clear();
    Show("/game/chapter.mp4", {{Regular()}});
    int asked = 0;
    ChapterLength gives = row.length;
    ChapterLengths lengths(
        [&](const std::string&) {
          ++asked;
          return gives;
        },
        ShowFile);
    const ChapterLength first = lengths.Of("/game/chapter.mp4"), second = lengths.Of("/game/chapter.mp4");
    Check(asked == 2, std::string("A read that gave ") + row.name + " was remembered");
    Check(
        Same(first, row.length) && Same(second, row.length),
        std::string("A read that gave ") + row.name + " was not handed on as it was");
    // The file has not changed, and the reader now gives a length: that one is remembered.
    gives = {50.0, 7};
    const ChapterLength third = lengths.Of("/game/chapter.mp4"), fourth = lengths.Of("/game/chapter.mp4");
    Check(
        asked == 3 && Same(third, {50.0, 7}) && Same(fourth, {50.0, 7}),
        std::string("A length read after ") + row.name + " was not remembered");
  }
}

// A path that is no regular file, and one that cannot be looked at, is read at every ask.
void NoRegularFile() {
  struct Row {
    const char* name;
    mode_t mode;
  };
  const Row rows[] = {
      {"a directory", S_IFDIR | 0755},
      {"a pipe", S_IFIFO | 0644},
      {"a device", S_IFCHR | 0644},
      {"a socket", S_IFSOCK | 0644},
  };
  for (const Row& row : rows) {
    shown.clear();
    struct stat state = Regular();
    state.st_mode = row.mode;
    Show("/game/chapter.mp4", {{state}});
    Reader reader;
    ChapterLengths lengths(reader.Function(), ShowFile);
    const ChapterLength first = lengths.Of("/game/chapter.mp4"), second = lengths.Of("/game/chapter.mp4");
    Check(
        reader.asked == 2 && Same(first, {25.0, 1000}) && Same(second, {25.0, 1001}),
        std::string(row.name) + " was not read at every ask");
  }
  {
    // A file that cannot be opened, and then can: what was read while it could not be is not remembered.
    shown.clear();
    Show("/game/chapter.mp4", {{Regular(), -1}, {Regular()}});
    Reader reader;
    ChapterLengths lengths(reader.Function(), ShowFile);
    const int before = looked;
    const ChapterLength first = lengths.Of("/game/chapter.mp4");
    Check(looked == before + 1, "A file that cannot be opened was looked at again");
    const ChapterLength second = lengths.Of("/game/chapter.mp4"), third = lengths.Of("/game/chapter.mp4");
    Check(
        reader.asked == 2 && Same(first, {25.0, 1000}) && Same(second, {25.0, 1001}) && Same(third, second),
        "A file that could not be opened was not read again once it could be");
  }
  // A path that was never there.
  shown.clear();
  Reader reader;
  ChapterLengths lengths(reader.Function(), ShowFile);
  lengths.Of("/game/missing.mp4");
  lengths.Of("/game/missing.mp4");
  Check(reader.asked == 2 && lengths.Reads() == 2, "A path that is not there was not read at every ask");
}

// What was read from a file that changed meanwhile is not remembered: not for the file as it was before the
// read, and not where the look after the read fails.
void ChangedWhileRead() {
  struct stat other = Regular();
  other.st_size += 4096;
  struct Row {
    const char* name;
    Shown after;
  };
  const Row rows[] = {
      {"that grew while it was read", {other, 0}},
      {"that could not be opened after the read", {Regular(), -1}},
  };
  for (const Row& row : rows) {
    shown.clear();
    // As it was; as it is right after the first read; and then as it was again, for good.
    Show("/game/chapter.mp4", {{Regular()}, row.after, {Regular()}});
    Reader reader;
    ChapterLengths lengths(reader.Function(), ShowFile);
    const ChapterLength first = lengths.Of("/game/chapter.mp4");
    const ChapterLength second = lengths.Of("/game/chapter.mp4");
    Check(
        reader.asked == 2 && Same(first, {25.0, 1000}) && Same(second, {25.0, 1001}),
        std::string("What was read of a file ") + row.name + " was remembered");
    const ChapterLength third = lengths.Of("/game/chapter.mp4");
    Check(
        reader.asked == 2 && Same(third, second),
        std::string("A file ") + row.name + " was not remembered once it stayed the same");
  }
  {
    // The second look comes after the read. Here the reader's first read is what makes the file grow, and
    // the file is as it was again before the next ask: a look made before the read would have seen no change.
    shown.clear();
    Show("/game/chapter.mp4", {{Regular()}});
    int asked = 0;
    ChapterLengths lengths(
        [&](const std::string& path) {
          if (++asked == 1)
            Show(path, {{other}});
          return ChapterLength{25.0, static_cast<size_t>(999 + asked)};
        },
        ShowFile);
    const ChapterLength first = lengths.Of("/game/chapter.mp4");
    Show("/game/chapter.mp4", {{Regular()}});
    const ChapterLength second = lengths.Of("/game/chapter.mp4"), third = lengths.Of("/game/chapter.mp4");
    Check(
        asked == 2 && Same(first, {25.0, 1000}) && Same(second, {25.0, 1001}) && Same(third, second),
        "What was read of a file that grew during the read itself was remembered");
  }
}

// A length is remembered for the path it was asked under: the reader is asked with a path, and two paths to
// one file are two asks of it. Two files are remembered apart.
void ByThePathAsked() {
  shown.clear();
  Show("/game/chapter.mp4", {{Regular()}});
  Show("/link/chapter.mp4", {{Regular()}});
  struct stat other = Regular();
  other.st_ino += 1;
  Show("/game/next.mp4", {{other}});
  Reader reader;
  ChapterLengths lengths(reader.Function(), ShowFile);
  const ChapterLength first = lengths.Of("/game/chapter.mp4");
  const ChapterLength linked = lengths.Of("/link/chapter.mp4");
  const ChapterLength next = lengths.Of("/game/next.mp4");
  Check(reader.asked == 3, "Two paths to one file, or two files, were taken for one");
  Check(
      Same(lengths.Of("/game/chapter.mp4"), first) && Same(lengths.Of("/link/chapter.mp4"), linked) &&
          Same(lengths.Of("/game/next.mp4"), next) && reader.asked == 3,
      "A length was not remembered under the path it was asked for");
}

// One entry a path: what is remembered under a path is the file it last led to, and nothing of the files
// before it. A file that is again what it was before the last one is read again.
void OneEntryAPath() {
  shown.clear();
  const struct stat first = Regular();
  struct stat second = Regular();
  second.st_ino += 1;
  Reader reader;
  ChapterLengths lengths(reader.Function(), ShowFile);
  Show("/game/chapter.mp4", {{first}});
  lengths.Of("/game/chapter.mp4");
  Show("/game/chapter.mp4", {{second}});
  lengths.Of("/game/chapter.mp4");
  Show("/game/chapter.mp4", {{first}});
  const ChapterLength back = lengths.Of("/game/chapter.mp4");
  Check(
      reader.asked == 3 && Same(back, {25.0, 1002}),
      "A path that leads again to the file before the last was not read again: more than one entry a path");
  Check(
      Same(lengths.Of("/game/chapter.mp4"), back) && reader.asked == 3,
      "A path that leads again to the file before the last was not remembered as it is now");
}

// Threads that ask at once: each gets a length the reader gave, and a file is read no more than once a thread.
void FromSeveralThreads() {
  shown.clear();
  const int threads = 8, files = 50, asks = 20;
  Show("/game/shared.mp4", {{Regular()}});
  for (int thread = 0; thread < threads; ++thread) {
    for (int file = 0; file < files; ++file) {
      struct stat state = Regular();
      state.st_ino = static_cast<ino_t>(1000 + thread * files + file);
      Show("/game/" + std::to_string(thread) + "/" + std::to_string(file) + ".mp4", {{state}});
    }
  }
  std::atomic<int> asked{0};
  ChapterLengths lengths(
      [&](const std::string&) {
        ++asked;
        std::this_thread::yield();
        return ChapterLength{25.0, 1000};
      },
      ShowFile);
  std::atomic<int> wrong{0};
  std::vector<std::thread> running;
  for (int thread = 0; thread < threads; ++thread) {
    running.emplace_back([&, thread] {
      for (int ask = 0; ask < asks; ++ask) {
        if (!Same(lengths.Of("/game/shared.mp4"), {25.0, 1000}))
          ++wrong;
        for (int file = 0; file < files; ++file) {
          if (!Same(lengths.Of("/game/" + std::to_string(thread) + "/" + std::to_string(file) + ".mp4"), {25.0, 1000}))
            ++wrong;
        }
      }
    });
  }
  for (std::thread& thread : running)
    thread.join();
  Check(wrong == 0, "A thread was given a length the reader did not give");
  const int own = threads * files;
  Check(
      asked >= own + 1 && asked <= own + threads,
      "Threads read " + std::to_string(asked.load()) + " times: each of the " + std::to_string(own) +
          " files a thread asks alone once, and the file they share once to once a thread");
  const int settled = asked;
  lengths.Of("/game/shared.mp4");
  lengths.Of("/game/0/0.mp4");
  Check(asked == settled && lengths.Reads() == static_cast<size_t>(settled), "A file was read again after the threads");
}

// The lock is not held while the reader reads. Two threads that ask for one chapter at once are both in the
// reader at once: the first read waits for the second to begin, ten seconds at most, so a lock held across
// a read fails the row and does not hold the test. And a reader that asks the same lengths for another
// chapter from inside its read is answered, where a lock held across the read would stand still.
void NotLockedWhileItReads() {
  shown.clear();
  Show("/game/chapter.mp4", {{Regular()}});
  struct stat other = Regular();
  other.st_ino += 1;
  Show("/game/next.mp4", {{other}});
  {
    std::mutex gate;
    std::condition_variable begun;
    int reading = 0, most = 0;
    std::atomic<int> asked{0};
    ChapterLengths lengths(
        [&](const std::string&) {
          ++asked;
          std::unique_lock<std::mutex> held(gate);
          most = std::max(most, ++reading);
          begun.notify_all();
          begun.wait_for(held, std::chrono::seconds(10), [&] { return most >= 2; });
          --reading;
          return ChapterLength{25.0, 1000};
        },
        ShowFile);
    std::thread second([&] { lengths.Of("/game/chapter.mp4"); });
    lengths.Of("/game/chapter.mp4");
    second.join();
    Check(
        most == 2 && asked == 2,
        "Two threads that asked for one chapter at once were not both reading it: " + std::to_string(most) +
            " at once in " + std::to_string(asked.load()) + " reads");
    Check(
        Same(lengths.Of("/game/chapter.mp4"), {25.0, 1000}) && asked == 2,
        "What two threads read at once was not remembered");
  }
  {
    int asked = 0;
    ChapterLengths* same = nullptr;
    ChapterLength inner{};
    ChapterLengths lengths(
        [&](const std::string& path) {
          ++asked;
          if (path == "/game/chapter.mp4")
            inner = same->Of("/game/next.mp4");
          return ChapterLength{25.0, path == "/game/chapter.mp4" ? size_t{1000} : size_t{2000}};
        },
        ShowFile);
    same = &lengths;
    const ChapterLength outer = lengths.Of("/game/chapter.mp4");
    Check(
        asked == 2 && Same(outer, {25.0, 1000}) && Same(inner, {25.0, 2000}),
        "A read that asked the same lengths for another chapter was not answered");
    Check(
        Same(lengths.Of("/game/next.mp4"), {25.0, 2000}) && Same(lengths.Of("/game/chapter.mp4"), {25.0, 1000}) &&
            asked == 2,
        "A read, or what it asked for from inside, was not remembered");
  }
}

// The look a ChapterLengths asks for unless it is given another: an open of the file, and the state of what
// was opened. It waits for nothing and leaves nothing open.
void TheLookItself(const std::string& made) {
  using hm::application::LookAtOpenedFile;
  const std::string file = made + "/five.bytes", pipe = made + "/pipe", closed = made + "/closed";
  {
    std::ofstream out(file, std::ios::binary);
    out << "12345";
  }
  // The lowest descriptor that is free, before and after: a look that kept its file open would take it.
  const auto lowest = [] {
    const int descriptor = dup(0);
    close(descriptor);
    return descriptor;
  };
  const int free_before = lowest();
  struct stat state{};
  Check(
      LookAtOpenedFile(file.c_str(), &state) == 0 && S_ISREG(state.st_mode) && state.st_size == 5,
      "A look at a file of five bytes did not show one");
  struct stat by_path{};
  Check(
      stat(file.c_str(), &by_path) == 0 && state.st_dev == by_path.st_dev && state.st_ino == by_path.st_ino &&
          state.st_mtim.tv_nsec == by_path.st_mtim.tv_nsec && state.st_ctim.tv_sec == by_path.st_ctim.tv_sec,
      "A look at a file did not show the file its path names");
  Check(LookAtOpenedFile((made + "/missing").c_str(), &state) != 0, "A look at a path that is not there succeeded");
  Check(
      LookAtOpenedFile(made.c_str(), &state) == 0 && S_ISDIR(state.st_mode), "A look at a directory did not show one");
  // A pipe that nobody writes to: an open that waited for a writer would not return.
  if (mkfifo(pipe.c_str(), 0600) == 0) {
    Check(LookAtOpenedFile(pipe.c_str(), &state) == 0 && S_ISFIFO(state.st_mode), "A look at a pipe did not show one");
    unlink(pipe.c_str());
  } else {
    std::cout << "(no pipe can be made under " << made << ": the look at a pipe was not asked)\n";
  }
  // A file this account may not open. An account that opens it all the same is not asked.
  {
    std::ofstream out(closed, std::ios::binary);
    out << "12345";
  }
  Check(chmod(closed.c_str(), 0) == 0, "Cannot close a file to its owner");
  const int opened = open(closed.c_str(), O_RDONLY | O_CLOEXEC);
  if (opened < 0) {
    Check(LookAtOpenedFile(closed.c_str(), &state) != 0, "A look at a file that cannot be opened succeeded");
  } else {
    close(opened);
    std::cout << "(this account opens a file that is closed to its owner: that look was not asked)\n";
  }
  for (int look = 0; look < 64; ++look)
    LookAtOpenedFile(file.c_str(), &state);
  Check(lowest() == free_before, "A look left its file open");
  // In a process without a standard input the look's descriptor is 0, which is a file's like any other.
  const int input = dup(0);
  if (input >= 0)
    close(0);
  Check(
      LookAtOpenedFile(file.c_str(), &state) == 0 && S_ISREG(state.st_mode) && state.st_size == 5,
      "A look whose descriptor is 0 did not show the file");
  const int free_again = open(file.c_str(), O_RDONLY | O_CLOEXEC);
  Check(free_again == 0, "A look whose descriptor is 0 left its file open");
  if (free_again >= 0)
    close(free_again);
  if (input >= 0) {
    dup2(input, 0);
    close(input);
  }
  unlink(closed.c_str());
  unlink(file.c_str());
}

// A terminal that is looked at does not become the process's own: a process that leads a session without a
// terminal looks at one, and still has none.
void NoTerminalIsTaken() {
  const int master = posix_openpt(O_RDWR | O_NOCTTY);
  const char* terminal = master >= 0 && grantpt(master) == 0 && unlockpt(master) == 0 ? ptsname(master) : nullptr;
  if (!terminal) {
    std::cout << "(no terminal can be made here: the look at a terminal was not asked)\n";
    if (master >= 0)
      close(master);
    return;
  }
  const pid_t child = fork();
  if (child == 0) {
    struct stat state{};
    if (setsid() < 0)
      _exit(3);
    if (hm::application::LookAtOpenedFile(terminal, &state) != 0 || !S_ISCHR(state.st_mode))
      _exit(4);
    // The session's own terminal, if it has one now.
    _exit(open("/dev/tty", O_RDWR | O_NOCTTY | O_CLOEXEC) >= 0 ? 5 : 0);
  }
  int status = 0;
  const bool waited = child > 0 && waitpid(child, &status, 0) == child;
  close(master);
  Check(
      waited && WIFEXITED(status) && WEXITSTATUS(status) == 0,
      "A look at a terminal took it, or did not show one: the looking process ended with " +
          std::to_string(waited && WIFEXITED(status) ? WEXITSTATUS(status) : -1));
}

// Files on disk, through the look itself: a few bytes each.
void FilesOnDisk(const std::string& made) {
  const std::string chapter = made + "/chapter.mp4", next = made + "/next.mp4", link = made + "/link.mp4";
  const auto write = [](const std::string& path, const char* bytes, std::ios::openmode mode) {
    std::ofstream file(path, std::ios::binary | mode);
    file << bytes;
  };
  Reader reader;
  ChapterLengths lengths(reader.Function());
  write(chapter, "abc", std::ios::trunc);
  lengths.Of(chapter);
  lengths.Of(chapter);
  Check(reader.asked == 1, "A file on disk that stayed the same was not read once");
  // It grows.
  write(chapter, "de", std::ios::app);
  const ChapterLength grown = lengths.Of(chapter);
  Check(reader.asked == 2 && Same(grown, {25.0, 1001}), "A file that grew was not read again");
  Check(Same(lengths.Of(chapter), grown) && reader.asked == 2, "A file that grew was not remembered as it is now");
  // Another file of the same size takes its name.
  write(next, "vwxyz", std::ios::trunc);
  Check(rename(next.c_str(), chapter.c_str()) == 0, "Cannot rename a file");
  const ChapterLength replaced = lengths.Of(chapter);
  Check(reader.asked == 3 && Same(replaced, {25.0, 1002}), "A file that was replaced was not read again");
  Check(lengths.Of(chapter).frame_count == 1002 && reader.asked == 3, "A replaced file was not remembered");
  // It is written in place, at the same size, and its time of modification is another.
  struct stat state{};
  Check(stat(chapter.c_str(), &state) == 0, "Cannot look at a file");
  write(chapter, "VWXYZ", std::ios::in);
  const struct timespec times[2] = {{0, UTIME_OMIT}, {state.st_mtim.tv_sec + 1, state.st_mtim.tv_nsec}};
  Check(utimensat(AT_FDCWD, chapter.c_str(), times, 0) == 0, "Cannot set a file's time");
  Check(lengths.Of(chapter).frame_count == 1003 && reader.asked == 4, "A file written in place was not read again");
  Check(lengths.Of(chapter).frame_count == 1003 && reader.asked == 4, "A file written in place was not remembered");
  // A link is followed: the file it leads to is what is told, under the link's own path.
  Check(symlink(chapter.c_str(), link.c_str()) == 0, "Cannot make a link");
  lengths.Of(link);
  lengths.Of(link);
  Check(reader.asked == 5 && reader.last == link, "A link to a file was not read once, under its own path");
  write(next, "another file", std::ios::trunc);
  Check(unlink(link.c_str()) == 0 && symlink(next.c_str(), link.c_str()) == 0, "Cannot point a link elsewhere");
  lengths.Of(link);
  lengths.Of(link);
  Check(reader.asked == 6, "A link that leads to another file was not read again, once");
  // A directory, a name that is not there and a pipe: no regular file, and read at every ask.
  lengths.Of(made);
  lengths.Of(made);
  lengths.Of(made + "/missing.mp4");
  lengths.Of(made + "/missing.mp4");
  Check(reader.asked == 10, "A directory and a missing file were not read at every ask");
  const std::string pipe = made + "/pipe.mp4";
  if (mkfifo(pipe.c_str(), 0600) == 0) {
    lengths.Of(pipe);
    lengths.Of(pipe);
    Check(reader.asked == 12, "A pipe was not read at every ask");
    unlink(pipe.c_str());
  }
  // A file this account may not open is read at every ask, and remembered once it can be opened. The file
  // is one that was never asked for: a file that was remembered, closed and opened again keeps every part
  // of its identity where the two changes of its mode fall into one tick of the file system's clock, and
  // is then the file that was remembered.
  const std::string closed = made + "/closed.mp4";
  write(closed, "closed", std::ios::trunc);
  Check(chmod(closed.c_str(), 0) == 0, "Cannot close a file to its owner");
  const int opened = open(closed.c_str(), O_RDONLY | O_CLOEXEC);
  if (opened < 0) {
    const int before = reader.asked;
    lengths.Of(closed);
    lengths.Of(closed);
    Check(reader.asked == before + 2, "A file that cannot be opened was not read at every ask");
    Check(chmod(closed.c_str(), 0600) == 0, "Cannot open a file to its owner again");
    lengths.Of(closed);
    lengths.Of(closed);
    Check(reader.asked == before + 3, "A file that can be opened again was not read once");
  } else {
    close(opened);
  }
  unlink(closed.c_str());
  unlink(link.c_str());
  unlink(next.c_str());
  unlink(chapter.c_str());
}

} // namespace

int main() {
  // A look that waits, as an open of a pipe can, ends the test and does not hold it.
  alarm(120);
  OneReadAFile();
  EachPartOfTheIdentity();
  NoLengthIsNotRemembered();
  NoRegularFile();
  ChangedWhileRead();
  ByThePathAsked();
  OneEntryAPath();
  FromSeveralThreads();
  NotLockedWhileItReads();
  const char* given = std::getenv("TEST_TMPDIR");
  if (!given)
    given = std::getenv("TMPDIR");
  std::string made = std::string(given ? given : "/tmp") + "/chapter-lengths-XXXXXX";
  if (mkdtemp(made.data())) {
    TheLookItself(made);
    FilesOnDisk(made);
    rmdir(made.c_str());
  } else {
    Check(false, "Cannot make a directory under " + made);
  }
  NoTerminalIsTaken();
  if (failures != 0) {
    std::cerr << failures << " checks failed\n";
    return 1;
  }
  std::cout << "chapter lengths: 12 cases passed\n";
  return 0;
}
