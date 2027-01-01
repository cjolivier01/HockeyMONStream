// Which CPUs a reader's threads are kept to, on made-up hosts: two cache domains with second threads, three
// without, one; a thread that may use a few CPUs only; a host that says little about itself. And that
// keeping a thread to CPUs touches that thread and the ones it starts, and no other.
#include "hstream/src/libs/shifts/ReaderCpus.h"

#include <sched.h>
#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {
namespace fs = std::filesystem;
using namespace hm::shifts;

int failures = 0;

void Check(bool condition, const std::string& what) {
  if (condition)
    return;
  ++failures;
  std::cerr << "FAIL: " << what << '\n';
}

std::vector<int> Range(int first, int last) {
  std::vector<int> cpus;
  for (int cpu = first; cpu <= last; ++cpu)
    cpus.push_back(cpu);
  return cpus;
}

std::vector<int> Join(std::vector<int> left, const std::vector<int>& right) {
  left.insert(left.end(), right.begin(), right.end());
  return left;
}

// A desktop: 16 cores in two cache domains of 8, CPU n and CPU n + 16 the two threads of core n.
CpuTopology TwoDomains(const std::vector<int>& allowed = Range(0, 31)) {
  CpuTopology topology;
  for (const int cpu : allowed)
    topology.places.push_back({cpu, cpu % 16, cpu % 16 < 8 ? 0 : 8});
  return topology;
}

// A board: 12 cores in three cache domains of 4, one thread a core.
CpuTopology ThreeDomains() {
  CpuTopology topology;
  for (int cpu = 0; cpu < 12; ++cpu)
    topology.places.push_back({cpu, cpu, cpu / 4 * 4});
  return topology;
}

// A laptop: 8 cores in one domain, CPU n and CPU n + 8 the two threads of core n.
CpuTopology OneDomain() {
  CpuTopology topology;
  for (int cpu = 0; cpu < 16; ++cpu)
    topology.places.push_back({cpu, cpu % 8, 0});
  return topology;
}

// 4 cores in one domain, CPU 2n and 2n + 1 the two threads of core n.
CpuTopology NeighbourThreads() {
  CpuTopology topology;
  for (int cpu = 0; cpu < 8; ++cpu)
    topology.places.push_back({cpu, cpu / 2 * 2, 0});
  return topology;
}

void CheckChoice(
    const CpuTopology& topology,
    int threads,
    const std::vector<int>& expected,
    const std::string& says,
    const std::string& what) {
  const ReaderCpus chosen = ChooseReaderCpus(topology, threads);
  Check(chosen.cpus == expected, what + ": chose \"" + chosen.description + "\"");
  Check(chosen.description == says, what + ": says \"" + says + "\", not \"" + chosen.description + "\"");
}

void Choices() {
  const std::string free = " left where they may run: ";
  // Cores of one domain, the last one that holds enough, one logical CPU of each.
  CheckChoice(
      TwoDomains(),
      4,
      Range(8, 11),
      "4 reader threads on CPUs 8-11: 4 cores of one cache domain",
      "four of two domains");
  CheckChoice(
      TwoDomains(),
      8,
      Range(8, 15),
      "8 reader threads on CPUs 8-15: 8 cores of one cache domain",
      "eight of two domains");
  CheckChoice(TwoDomains(), 1, {8}, "1 reader thread on CPUs 8: 1 core of one cache domain", "one of two domains");
  CheckChoice(
      ThreeDomains(),
      4,
      Range(8, 11),
      "4 reader threads on CPUs 8-11: 4 cores of one cache domain",
      "four of three domains");
  CheckChoice(
      ThreeDomains(),
      3,
      Range(8, 10),
      "3 reader threads on CPUs 8-10: 3 cores of one cache domain",
      "three of three domains");
  CheckChoice(
      OneDomain(), 4, Range(0, 3), "4 reader threads on CPUs 0-3: 4 cores of one cache domain", "four of one domain");
  CheckChoice(
      OneDomain(), 8, Range(0, 7), "8 reader threads on CPUs 0-7: 8 cores of one cache domain", "eight of one domain");
  CheckChoice(
      NeighbourThreads(),
      2,
      {0, 2},
      "2 reader threads on CPUs 0,2: 2 cores of one cache domain",
      "two cores whose threads are neighbours");
  CheckChoice(
      NeighbourThreads(),
      4,
      {0, 2, 4, 6},
      "4 reader threads on CPUs 0,2,4,6: 4 cores of one cache domain",
      "four cores whose threads are neighbours");

  // More threads than a domain has cores: whole domains, the later first, then part of one.
  CheckChoice(
      TwoDomains(),
      9,
      Join({0}, Range(8, 15)),
      "9 reader threads on CPUs 0,8-15: no cache domain holds 9 cores, they span 2",
      "nine of two domains");
  CheckChoice(
      TwoDomains(),
      16,
      Range(0, 15),
      "16 reader threads on CPUs 0-15: no cache domain holds 16 cores, they span 2",
      "every core");
  CheckChoice(
      ThreeDomains(),
      6,
      Join({4, 5}, Range(8, 11)),
      "6 reader threads on CPUs 4-5,8-11: no cache domain holds 6 cores, they span 2",
      "six of three domains");
  CheckChoice(
      ThreeDomains(),
      9,
      Join({0}, Range(4, 11)),
      "9 reader threads on CPUs 0,4-11: no cache domain holds 9 cores, they span 3",
      "nine of three domains");

  // More threads than cores: every core, then second threads in the CPUs' order.
  CheckChoice(
      TwoDomains(),
      20,
      Range(0, 19),
      "20 reader threads on CPUs 0-19: all 16 cores and 4 second threads",
      "twenty on sixteen cores");
  CheckChoice(
      TwoDomains(),
      17,
      Range(0, 16),
      "17 reader threads on CPUs 0-16: all 16 cores and 1 second thread",
      "seventeen on sixteen cores");
  CheckChoice(
      OneDomain(),
      12,
      Range(0, 11),
      "12 reader threads on CPUs 0-11: all 8 cores and 4 second threads",
      "twelve on eight cores");
  CheckChoice(
      NeighbourThreads(),
      5,
      {0, 1, 2, 4, 6},
      "5 reader threads on CPUs 0-2,4,6: all 4 cores and 1 second thread",
      "five on four cores whose threads are neighbours");
  // Four cores in two domains whose second threads are numbered the other way round.
  CpuTopology crossed;
  crossed.places = {{0, 0, 0}, {7, 0, 0}, {1, 1, 0}, {6, 1, 0}, {2, 2, 2}, {5, 2, 2}, {3, 3, 2}, {4, 3, 2}};
  CheckChoice(
      crossed,
      5,
      Range(0, 4),
      "5 reader threads on CPUs 0-4: all 4 cores and 1 second thread",
      "the lowest second thread");
  CheckChoice(
      crossed,
      6,
      Range(0, 5),
      "6 reader threads on CPUs 0-5: all 4 cores and 2 second threads",
      "the two lowest second threads");

  // Nothing to choose: the threads take every CPU, or there is nothing to go by.
  CheckChoice(
      TwoDomains(), 32, {}, "32 reader threads" + free + "they take all 32 CPUs they may run on", "as many as CPUs");
  CheckChoice(
      TwoDomains(), 40, {}, "40 reader threads" + free + "they take all 32 CPUs they may run on", "more than CPUs");
  CheckChoice(
      TwoDomains(),
      31,
      Range(0, 30),
      "31 reader threads on CPUs 0-30: all 16 cores and 15 second threads",
      "one fewer than CPUs");
  CheckChoice(
      ThreeDomains(),
      12,
      {},
      "12 reader threads" + free + "they take all 12 CPUs they may run on",
      "as many as cores without second threads");
  CheckChoice(
      ThreeDomains(),
      11,
      Join(Range(0, 2), Range(4, 11)),
      "11 reader threads on CPUs 0-2,4-11: no cache domain holds 11 cores, they span 3",
      "one fewer than cores");
  CheckChoice(TwoDomains(), 0, {}, "0 reader threads" + free + "a reader has at least one thread", "none");
  CheckChoice(TwoDomains(), -3, {}, "-3 reader threads" + free + "a reader has at least one thread", "fewer than none");
  CheckChoice(
      CpuTopology{},
      4,
      {},
      "4 reader threads" + free + "the kernel does not describe the CPUs they may run on",
      "no places");
  CheckChoice(
      CpuTopology{},
      1,
      {},
      "1 reader thread" + free + "the kernel does not describe the CPUs they may run on",
      "no places for one");

  // A thread that may use a few CPUs only chooses among those.
  CheckChoice(
      TwoDomains({0, 1, 16, 17}),
      2,
      {0, 1},
      "2 reader threads on CPUs 0-1: 2 cores of one cache domain",
      "two cores of four CPUs");
  CheckChoice(
      TwoDomains({0, 1, 16, 17}),
      3,
      {0, 1, 16},
      "3 reader threads on CPUs 0-1,16: all 2 cores and 1 second thread",
      "three of four CPUs");
  CheckChoice(
      TwoDomains({0, 1, 16, 17}),
      4,
      {},
      "4 reader threads" + free + "they take all 4 CPUs they may run on",
      "all four CPUs");
  CheckChoice(
      TwoDomains({16, 17, 18, 24}),
      2,
      {16, 17},
      "2 reader threads on CPUs 16-17: 2 cores of one cache domain",
      "second threads alone");
  CheckChoice(
      TwoDomains({16, 17, 18, 24}),
      3,
      {16, 17, 18},
      "3 reader threads on CPUs 16-18: 3 cores of one cache domain",
      "the domain that holds enough, though it is the first");
  CheckChoice(
      TwoDomains({3, 4, 9, 10, 11, 12}),
      3,
      {9, 10, 11},
      "3 reader threads on CPUs 9-11: 3 cores of one cache domain",
      "the last domain");
  CheckChoice(
      TwoDomains({3, 4, 9, 10, 11, 12}),
      4,
      {9, 10, 11, 12},
      "4 reader threads on CPUs 9-12: 4 cores of one cache domain",
      "a domain with exactly as many cores");
  CheckChoice(
      TwoDomains({3, 4, 5, 9, 10}),
      3,
      {3, 4, 5},
      "3 reader threads on CPUs 3-5: 3 cores of one cache domain",
      "the only domain that holds three");
  CheckChoice(
      TwoDomains({3, 4, 5, 9, 10}),
      4,
      {3, 4, 5, 9},
      "4 reader threads on CPUs 3-5,9: no cache domain holds 4 cores, they span 2",
      "the larger domain first");
  // The CPUs of a core in any order: its lowest is the one taken.
  CheckChoice(
      TwoDomains({16, 0, 17, 1, 18}),
      2,
      {0, 1},
      "2 reader threads on CPUs 0-1: 2 cores of one cache domain",
      "places out of order");

  // Where no cache is listed the domains are packages, and the line says so.
  CpuTopology packages = TwoDomains();
  packages.caches = false;
  CheckChoice(
      packages, 4, Range(8, 11), "4 reader threads on CPUs 8-11: 4 cores of one package", "packages for domains");
  CheckChoice(packages, 1, {8}, "1 reader thread on CPUs 8: 1 core of one package", "one of a package");
  CheckChoice(
      packages,
      9,
      Join({0}, Range(8, 15)),
      "9 reader threads on CPUs 0,8-15: no package holds 9 cores, they span 2",
      "packages spanned");
}

// ---- The kernel's files.

void Write(const fs::path& path, const std::string& text) {
  fs::create_directories(path.parent_path());
  std::ofstream(path) << text;
}

std::string ListOf(const std::vector<int>& cpus) {
  std::string text;
  for (const int cpu : cpus)
    text += (text.empty() ? "" : ",") + std::to_string(cpu);
  return text + "\n";
}

struct Host {
  fs::path directory;
  // Per CPU: the threads of its core, the CPUs of its last-level cache (empty: no cache listed), the CPUs of
  // its package (empty: no package listed).
  void Cpu(int cpu, const std::string& threads, const std::string& cache, const std::string& package) const {
    const fs::path base = directory / ("cpu" + std::to_string(cpu));
    if (!threads.empty())
      Write(base / "topology" / "thread_siblings_list", threads);
    if (!package.empty())
      Write(base / "topology" / "package_cpus_list", package);
    // A core id that says nothing, as on the board where three cores share each.
    Write(base / "topology" / "core_id", "0\n");
    if (cache.empty())
      return;
    Write(base / "cache" / "index0" / "level", "1\n");
    Write(base / "cache" / "index0" / "type", "Data\n");
    Write(base / "cache" / "index0" / "shared_cpu_list", threads);
    Write(base / "cache" / "index1" / "level", "1\n");
    Write(base / "cache" / "index1" / "type", "Instruction\n");
    Write(base / "cache" / "index1" / "shared_cpu_list", threads);
    Write(base / "cache" / "index2" / "level", "2\n");
    Write(base / "cache" / "index2" / "type", "Unified\n");
    Write(base / "cache" / "index2" / "shared_cpu_list", threads);
    Write(base / "cache" / "index3" / "level", "3\n");
    Write(base / "cache" / "index3" / "type", "Unified\n");
    Write(base / "cache" / "index3" / "shared_cpu_list", cache);
  }
};

bool SamePlaces(const CpuTopology& got, const CpuTopology& expected) {
  if (got.caches != expected.caches || got.places.size() != expected.places.size())
    return false;
  for (size_t at = 0; at < got.places.size(); ++at) {
    if (got.places[at].cpu != expected.places[at].cpu || got.places[at].core != expected.places[at].core ||
        got.places[at].domain != expected.places[at].domain)
      return false;
  }
  return true;
}

void Files(const fs::path& scratch) {
  // The desktop, as its kernel writes it: ranges, and a newline at the end.
  const Host desktop{scratch / "desktop"};
  for (int cpu = 0; cpu < 32; ++cpu) {
    const int core = cpu % 16;
    desktop.Cpu(
        cpu,
        std::to_string(core) + "," + std::to_string(core + 16) + "\n",
        core < 8 ? "0-7,16-23\n" : "8-15,24-31\n",
        "0-31\n");
  }
  Check(SamePlaces(ReadCpuTopology(desktop.directory, Range(0, 31)), TwoDomains()), "the desktop's files");
  Check(SamePlaces(ReadCpuTopology(desktop.directory, {3, 20, 9}), TwoDomains({3, 20, 9})), "three of its CPUs");
  Check(
      SamePlaces(ReadCpuTopology(desktop.directory, {9, 3}), TwoDomains({9, 3})),
      "two of them, the later domain first");
  Check(
      ChooseReaderCpus(ReadCpuTopology(desktop.directory, Range(0, 31)), 8).cpus == Range(8, 15),
      "and the choice on them");

  // The board: no second threads, three caches, and one core id for three cores.
  const Host board{scratch / "board"};
  for (int cpu = 0; cpu < 12; ++cpu) {
    const int first = cpu / 4 * 4;
    board.Cpu(
        cpu, std::to_string(cpu) + "\n", std::to_string(first) + "-" + std::to_string(first + 3) + "\n", "0-11\n");
  }
  Check(SamePlaces(ReadCpuTopology(board.directory, Range(0, 11)), ThreeDomains()), "the board's files");
  Check(
      ChooseReaderCpus(ReadCpuTopology(board.directory, Range(0, 11)), 4).cpus == Range(8, 11),
      "and the choice on them");

  // The other name of a core's threads and of a package, and two packages without a cache.
  const Host other{scratch / "other"};
  for (int cpu = 0; cpu < 4; ++cpu) {
    const fs::path base = other.directory / ("cpu" + std::to_string(cpu));
    Write(base / "topology" / "core_cpus_list", ListOf({cpu / 2 * 2, cpu / 2 * 2 + 1}));
    Write(base / "topology" / "core_siblings_list", cpu < 2 ? "0-1\n" : "2-3\n");
  }
  CpuTopology expected;
  expected.caches = false;
  for (int cpu = 0; cpu < 4; ++cpu)
    expected.places.push_back({cpu, cpu / 2 * 2, cpu < 2 ? 0 : 2});
  Check(
      SamePlaces(ReadCpuTopology(other.directory, Range(0, 3)), expected), "the other names, and packages for domains");

  const Host sockets{scratch / "sockets"};
  for (int cpu = 0; cpu < 8; ++cpu)
    sockets.Cpu(cpu, std::to_string(cpu) + "\n", "", cpu < 4 ? "0-3\n" : "4-7\n");
  expected = {};
  expected.caches = false;
  for (int cpu = 0; cpu < 8; ++cpu)
    expected.places.push_back({cpu, cpu, cpu < 4 ? 0 : 4});
  Check(SamePlaces(ReadCpuTopology(sockets.directory, Range(0, 7)), expected), "two packages without caches");
  Check(
      ChooseReaderCpus(ReadCpuTopology(sockets.directory, Range(0, 7)), 3).cpus == Range(4, 6),
      "and the choice on them");

  // One CPU lists no cache: none is gone by, and the packages are. Neither cache nor package: one domain.
  const Host partly{scratch / "partly"};
  for (int cpu = 0; cpu < 4; ++cpu)
    partly.Cpu(
        cpu, std::to_string(cpu) + "\n", cpu == 2 ? "" : (cpu < 2 ? "0-1\n" : "2-3\n"), cpu < 1 ? "0\n" : "1-3\n");
  expected = {};
  expected.caches = false;
  for (int cpu = 0; cpu < 4; ++cpu)
    expected.places.push_back({cpu, cpu, cpu < 1 ? 0 : 1});
  Check(SamePlaces(ReadCpuTopology(partly.directory, Range(0, 3)), expected), "a CPU without a cache");
  Check(
      SamePlaces(
          ReadCpuTopology(partly.directory, {3, 2}),
          [] {
            CpuTopology two;
            two.caches = false;
            two.places = {{3, 3, 1}, {2, 2, 1}};
            return two;
          }()),
      "the same when it is the last one asked about");
  const Host bare{scratch / "bare"};
  for (int cpu = 0; cpu < 4; ++cpu)
    bare.Cpu(cpu, std::to_string(cpu) + "\n", cpu == 3 ? "" : "0-3\n", cpu == 1 ? "" : (cpu < 2 ? "0-1\n" : "2-3\n"));
  expected = {};
  expected.caches = false;
  for (int cpu = 0; cpu < 4; ++cpu)
    expected.places.push_back({cpu, cpu, 0});
  Check(
      SamePlaces(ReadCpuTopology(bare.directory, Range(0, 3)), expected),
      "a CPU without a cache and one without a package");

  // The cache with the highest level counts, wherever it stands among the indexes, and never one of code.
  const Host shuffled{scratch / "shuffled"};
  for (int cpu = 0; cpu < 4; ++cpu) {
    const fs::path base = shuffled.directory / ("cpu" + std::to_string(cpu));
    Write(base / "topology" / "thread_siblings_list", std::to_string(cpu) + "\n");
    Write(base / "cache" / "index0" / "level", "2\n");
    Write(base / "cache" / "index0" / "type", "Unified\n");
    Write(base / "cache" / "index0" / "shared_cpu_list", cpu < 2 ? "0-1\n" : "2-3\n");
    Write(base / "cache" / "index1" / "level", "1\n");
    Write(base / "cache" / "index1" / "type", "Data\n");
    Write(base / "cache" / "index1" / "shared_cpu_list", std::to_string(cpu) + "\n");
    Write(base / "cache" / "index5" / "level", "3\n");
    Write(base / "cache" / "index5" / "type", "Instruction\n");
    Write(base / "cache" / "index5" / "shared_cpu_list", "0-3\n");
  }
  expected = {};
  for (int cpu = 0; cpu < 4; ++cpu)
    expected.places.push_back({cpu, cpu, cpu < 2 ? 0 : 2});
  Check(
      SamePlaces(ReadCpuTopology(shuffled.directory, Range(0, 3)), expected),
      "the highest level, and no cache of code");

  // What a cache has to say to count: its level as one number, what it holds, and who shares it. Each of
  // the caches above the first here lacks one of the three.
  const Host mute{scratch / "mute"};
  for (int cpu = 0; cpu < 4; ++cpu) {
    const fs::path cache = mute.directory / ("cpu" + std::to_string(cpu)) / "cache";
    Write(
        mute.directory / ("cpu" + std::to_string(cpu)) / "topology" / "thread_siblings_list",
        std::to_string(cpu) + "\n");
    Write(cache / "index0" / "level", "1\n");
    Write(cache / "index0" / "type", "Data\n");
    Write(cache / "index0" / "shared_cpu_list", cpu < 2 ? "0-1\n" : "2-3\n");
    Write(cache / "index1" / "level", "2\n");
    Write(cache / "index1" / "shared_cpu_list", "0-3\n");
    Write(cache / "index2" / "level", "3\n");
    Write(cache / "index2" / "type", "Unified\n");
    Write(cache / "index2" / "shared_cpu_list", "\n");
    Write(cache / "index3" / "level", "x\n");
    Write(cache / "index3" / "type", "Unified\n");
    Write(cache / "index3" / "shared_cpu_list", "0-3\n");
    Write(cache / "index4" / "level", "2-3\n");
    Write(cache / "index4" / "type", "Unified\n");
    Write(cache / "index4" / "shared_cpu_list", "0-3\n");
    Write(cache / "index5" / "type", "Unified\n");
    Write(cache / "index5" / "shared_cpu_list", "0-3\n");
    Write(cache / "index6" / "level", "4\n");
    Write(cache / "index6" / "type", "Unified\n");
    Write(cache / "index6" / "shared_cpu_list", "3-0\n");
    Write(cache / "index7" / "level", "5x\n");
    Write(cache / "index7" / "type", "Unified\n");
    Write(cache / "index7" / "shared_cpu_list", "0-3\n");
  }
  Check(SamePlaces(ReadCpuTopology(mute.directory, Range(0, 3)), expected), "caches that say too little do not count");

  // Two caches of one level: the first one read stays.
  const Host level{scratch / "level"};
  for (int cpu = 0; cpu < 4; ++cpu) {
    const fs::path cache = level.directory / ("cpu" + std::to_string(cpu)) / "cache";
    Write(
        level.directory / ("cpu" + std::to_string(cpu)) / "topology" / "thread_siblings_list",
        std::to_string(cpu) + "\n");
    Write(cache / "index0" / "level", "2\n");
    Write(cache / "index0" / "type", "Data\n");
    Write(cache / "index0" / "shared_cpu_list", cpu < 2 ? "0-1\n" : "2-3\n");
    Write(cache / "index1" / "level", "2\n");
    Write(cache / "index1" / "type", "Unified\n");
    Write(cache / "index1" / "shared_cpu_list", "0-3\n");
  }
  Check(SamePlaces(ReadCpuTopology(level.directory, Range(0, 3)), expected), "of two caches of one level the first");

  // index31 is the last cache that is looked at.
  const Host many{scratch / "many"};
  for (int cpu = 0; cpu < 4; ++cpu) {
    const fs::path cache = many.directory / ("cpu" + std::to_string(cpu)) / "cache";
    Write(
        many.directory / ("cpu" + std::to_string(cpu)) / "topology" / "thread_siblings_list",
        std::to_string(cpu) + "\n");
    Write(cache / "index31" / "level", "2\n");
    Write(cache / "index31" / "type", "Unified\n");
    Write(cache / "index31" / "shared_cpu_list", cpu < 2 ? "0-1\n" : "2-3\n");
    Write(cache / "index32" / "level", "3\n");
    Write(cache / "index32" / "type", "Unified\n");
    Write(cache / "index32" / "shared_cpu_list", "0-3\n");
  }
  Check(
      SamePlaces(ReadCpuTopology(many.directory, Range(0, 3)), expected),
      "the thirty-second cache is read and the next is not");

  // A CPU whose core cannot be read: no places at all, and then no choice.
  const Host broken{scratch / "broken"};
  for (int cpu = 0; cpu < 4; ++cpu)
    broken.Cpu(cpu, cpu == 3 ? "" : std::to_string(cpu) + "\n", "0-3\n", "0-3\n");
  Check(ReadCpuTopology(broken.directory, Range(0, 3)).places.empty(), "a CPU without a core");
  Check(ReadCpuTopology(broken.directory, {3, 0}).places.empty(), "also when it is asked about first");
  Check(
      SamePlaces(
          ReadCpuTopology(broken.directory, Range(0, 2)),
          [] {
            CpuTopology three;
            for (int cpu = 0; cpu < 3; ++cpu)
              three.places.push_back({cpu, cpu, 0});
            return three;
          }()),
      "the CPUs beside it");
  Check(ReadCpuTopology(scratch / "nowhere", Range(0, 3)).places.empty(), "a directory that is not there");
  Check(
      ChooseReaderCpus(ReadCpuTopology(scratch / "nowhere", Range(0, 3)), 2).cpus.empty(),
      "and no choice without places");
  const CpuTopology none = ReadCpuTopology(desktop.directory, {});
  Check(none.places.empty() && none.caches, "no CPUs asked about");

  // Texts the kernel would not write are not lists: each is tried as the core of a CPU that it names, where
  // it names one.
  const std::vector<std::pair<std::string, int>> not_lists = {
      {"", 0},        {"\n", 0},      {"a\n", 0},    {"1,\n", 1},      {",1\n", 1},          {"3-1\n", 3},
      {"5-3,0\n", 0}, {"1-\n", 1},    {"-1\n", 1},   {"1,1\n", 1},     {"2,1\n", 1},         {"2,1\n", 2},
      {"0-2,2\n", 0}, {"0-2,1\n", 0}, {"1 2\n", 1},  {"0x1\n", 0},     {"1:\n", 1},          {"1;2\n", 1},
      {"4-5 \n", 4},  {" 4\n", 4},    {"+4\n", 4},   {"4\t\n", 4},     {"99999999999\n", 0}, {"65536\n", 65536},
      {"0-\n", 0},    {"0--1\n", 0},  {"0,,1\n", 0}, {"1-65536\n", 1}, {"0-1-2\n", 0},       {"0.5\n", 0}};
  for (size_t index = 0; index < not_lists.size(); ++index) {
    const Host odd{scratch / ("odd" + std::to_string(index))};
    const int cpu = not_lists[index].second;
    Write(odd.directory / ("cpu" + std::to_string(cpu)) / "topology" / "thread_siblings_list", not_lists[index].first);
    Check(
        ReadCpuTopology(odd.directory, {cpu}).places.empty(),
        "the text " + std::to_string(index) + " is no list of CPUs");
  }
  // And the lists it does write, the largest CPU a list may name among them.
  const std::vector<std::pair<std::string, int>> lists = {
      {"0\n", 0}, {"0", 0}, {"0-3\n", 2}, {"0,2\n", 2}, {"1-2,5,7-9\n", 8}, {"65535\n", 65535}, {"3,65535\n", 65535}};
  for (size_t index = 0; index < lists.size(); ++index) {
    const Host even{scratch / ("even" + std::to_string(index))};
    const int cpu = lists[index].second;
    Write(even.directory / ("cpu" + std::to_string(cpu)) / "topology" / "thread_siblings_list", lists[index].first);
    const CpuTopology read = ReadCpuTopology(even.directory, {cpu});
    Check(read.places.size() == 1, "the text " + std::to_string(index) + " is a list of CPUs");
  }
  const Host ranged{scratch / "ranged"};
  Write(ranged.directory / "cpu8" / "topology" / "thread_siblings_list", "1-2,5,7-9\n");
  const CpuTopology in_range = ReadCpuTopology(ranged.directory, {8});
  Check(in_range.places.size() == 1 && in_range.places.front().core == 1, "a core is named by its lowest CPU");
  // A list that does not hold the CPU it is read for is not that CPU's.
  const Host foreign{scratch / "foreign"};
  Write(foreign.directory / "cpu0" / "topology" / "thread_siblings_list", "1-2\n");
  Write(foreign.directory / "cpu6" / "topology" / "thread_siblings_list", "1-2,5,7-9\n");
  Check(ReadCpuTopology(foreign.directory, {0}).places.empty(), "a core that does not hold its CPU");
  Check(ReadCpuTopology(foreign.directory, {6}).places.empty(), "nor one with the CPU in a gap");
}

// ---- Keeping a thread to CPUs.

void Pinning() {
  const std::vector<int> allowed = AllowedCpus();
  Check(!allowed.empty(), "the kernel says where this thread may run");
  Check(std::is_sorted(allowed.begin(), allowed.end()), "in ascending order");
  cpu_set_t set;
  CPU_ZERO(&set);
  Check(sched_getaffinity(0, sizeof set, &set) == 0, "the kernel answers the test too");
  std::vector<int> expected;
  for (int cpu = 0; cpu < CPU_SETSIZE; ++cpu) {
    if (CPU_ISSET(cpu, &set))
      expected.push_back(cpu);
  }
  Check(allowed == expected, "and the two answers are the same CPUs");

  const absl::Status no_cpu = PinCallingThread({});
  Check(
      absl::IsInvalidArgument(no_cpu) && no_cpu.message() == "No CPU was named to keep the thread to",
      "no CPU is no place");
  const absl::Status below = PinCallingThread({allowed.front(), -1});
  Check(
      absl::IsInvalidArgument(below) && below.message() == "CPU -1 cannot be named in an affinity",
      "nor a CPU below zero");
  const absl::Status beyond = PinCallingThread({CPU_SETSIZE});
  Check(
      absl::IsInvalidArgument(beyond) &&
          beyond.message() == "CPU " + std::to_string(CPU_SETSIZE) + " cannot be named in an affinity",
      "nor one past every set");
  Check(AllowedCpus() == allowed, "a refusal changes nothing");

  // This host's choice is the choice on what this host's kernel says of the CPUs this thread may use.
  const CpuTopology here = ReadCpuTopology("/sys/devices/system/cpu", allowed);
  if (here.places.empty()) {
    std::cout << "SKIP: this host's kernel does not describe its CPUs under /sys/devices/system/cpu\n";
  } else {
    Check(here.places.size() == allowed.size(), "this host describes every CPU this thread may use");
    for (const int threads : {1, 2, 4, 8}) {
      const ReaderCpus chosen = ChooseReaderCpus(threads);
      const ReaderCpus by_hand = ChooseReaderCpus(here, threads);
      Check(
          chosen.cpus == by_hand.cpus && chosen.description == by_hand.description,
          "this host's choice for " + std::to_string(threads) + " threads: " + chosen.description);
      Check(
          std::includes(allowed.begin(), allowed.end(), chosen.cpus.begin(), chosen.cpus.end()),
          "is of CPUs this thread may use");
      Check(chosen.cpus.empty() || chosen.cpus.size() == static_cast<size_t>(threads), "as many as threads, or none");
      std::cout << "this host: " << chosen.description << '\n';
    }
  }
  if (allowed.size() < 2) {
    std::cout << "SKIP: this test may run on one CPU, so it cannot narrow a thread\n";
    return;
  }

  std::vector<int> in_thread;
  std::vector<int> in_its_thread;
  absl::Status kept;
  absl::Status elsewhere;
  absl::Status nowhere;
  // A CPU that this host does not have.
  int absent = -1;
  for (int cpu = 0; cpu < CPU_SETSIZE && absent < 0; ++cpu) {
    if (!fs::exists("/sys/devices/system/cpu/cpu" + std::to_string(cpu)) && !CPU_ISSET(cpu, &set))
      absent = cpu;
  }
  std::thread narrowed([&] {
    kept = PinCallingThread({allowed[1]});
    in_thread = AllowedCpus();
    std::thread child([&] { in_its_thread = AllowedCpus(); });
    child.join();
    if (absent >= 0)
      nowhere = PinCallingThread({absent});
    // The CPUs it had before can be asked for again: the kernel decides by the process.
    elsewhere = PinCallingThread({allowed[0], allowed[1]});
  });
  narrowed.join();
  Check(kept.ok(), "a thread is kept to one CPU: " + kept.ToString());
  Check(in_thread == std::vector<int>{allowed[1]}, "and may run there alone");
  Check(in_its_thread == std::vector<int>{allowed[1]}, "and so may a thread it starts");
  Check(elsewhere.ok(), "and it can be widened again");
  if (absent >= 0) {
    Check(absl::IsFailedPrecondition(nowhere), "a CPU the host does not have is refused");
    Check(
        nowhere.message() == "Cannot keep the thread to CPUs " + std::to_string(absent) + ": Invalid argument",
        "with the kernel's word: " + std::string(nowhere.message()));
  }
  Check(AllowedCpus() == allowed, "the thread that started it is where it was");
}

} // namespace

int main() {
  const char* temporary = std::getenv("TEST_TMPDIR");
  std::string made =
      (fs::path(temporary != nullptr && *temporary != '\0' ? temporary : "/tmp") / "reader-cpus-XXXXXX").string();
  if (::mkdtemp(made.data()) == nullptr) {
    std::cerr << "FAIL: no directory for the test's files\n";
    return 1;
  }
  Choices();
  Files(made);
  Pinning();
  std::error_code ignored;
  fs::remove_all(made, ignored);
  if (failures != 0) {
    std::cerr << failures << " checks failed\n";
    return 1;
  }
  std::cout << "reader_cpus_test: every check passed\n";
  return 0;
}
