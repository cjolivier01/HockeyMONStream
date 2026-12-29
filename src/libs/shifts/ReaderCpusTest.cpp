// Which CPUs a reader's threads are kept to, on made-up hosts: two cache domains with second threads, three
// without, one; a thread that may use a few CPUs only; a host that says little about itself. And that
// keeping a thread to CPUs touches that thread and the ones it starts, and no other.
#include "hstream/src/libs/shifts/ReaderCpus.h"

#include <unistd.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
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
  Check(
      chosen.description.find(says) != std::string::npos,
      what + ": says \"" + says + "\", not \"" + chosen.description + "\"");
  Check(chosen.description.find('\n') == std::string::npos && !chosen.description.empty(), what + ": in one line");
}

void Choices() {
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
  CheckChoice(ThreeDomains(), 4, Range(8, 11), "CPUs 8-11: 4 cores of one cache domain", "four of three domains");
  CheckChoice(ThreeDomains(), 3, Range(8, 10), "CPUs 8-10: 3 cores of one cache domain", "three of three domains");
  CheckChoice(OneDomain(), 4, Range(0, 3), "CPUs 0-3: 4 cores of one cache domain", "four of one domain");
  CheckChoice(OneDomain(), 8, Range(0, 7), "CPUs 0-7: 8 cores of one cache domain", "eight of one domain");
  CheckChoice(
      NeighbourThreads(), 2, {0, 2}, "CPUs 0,2: 2 cores of one cache domain", "two cores whose threads are neighbours");
  CheckChoice(NeighbourThreads(), 4, {0, 2, 4, 6}, "CPUs 0,2,4,6: 4 cores", "four cores whose threads are neighbours");

  // More threads than a domain has cores: whole domains, the later first, then part of one.
  CheckChoice(
      TwoDomains(),
      9,
      Join({0}, Range(8, 15)),
      "CPUs 0,8-15: no cache domain holds 9 cores, they span 2",
      "nine of two domains");
  CheckChoice(TwoDomains(), 16, Range(0, 15), "CPUs 0-15: no cache domain holds 16 cores, they span 2", "every core");
  CheckChoice(
      ThreeDomains(),
      6,
      Join({4, 5}, Range(8, 11)),
      "CPUs 4-5,8-11: no cache domain holds 6 cores, they span 2",
      "six of three domains");
  CheckChoice(
      ThreeDomains(),
      9,
      Join({0}, Range(4, 11)),
      "CPUs 0,4-11: no cache domain holds 9 cores, they span 3",
      "nine of three domains");

  // More threads than cores: every core, then second threads.
  CheckChoice(
      TwoDomains(), 20, Range(0, 19), "CPUs 0-19: all 16 cores and 4 second threads", "twenty on sixteen cores");
  CheckChoice(
      TwoDomains(), 17, Range(0, 16), "CPUs 0-16: all 16 cores and 1 second thread", "seventeen on sixteen cores");
  CheckChoice(OneDomain(), 12, Range(0, 11), "CPUs 0-11: all 8 cores and 4 second threads", "twelve on eight cores");
  CheckChoice(
      NeighbourThreads(),
      5,
      {0, 1, 2, 4, 6},
      "CPUs 0-2,4,6: all 4 cores and 1 second thread",
      "five on four cores whose threads are neighbours");

  // Nothing to choose: the threads take every CPU, or there is nothing to go by.
  CheckChoice(
      TwoDomains(), 32, {}, "32 reader threads left where they may run: they take all 32 CPUs", "as many as CPUs");
  CheckChoice(
      TwoDomains(), 40, {}, "40 reader threads left where they may run: they take all 32 CPUs", "more than CPUs");
  CheckChoice(ThreeDomains(), 12, {}, "they take all 12 CPUs", "as many as cores without second threads");
  CheckChoice(
      TwoDomains(), 0, {}, "0 reader threads left where they may run: a reader has at least one thread", "none");
  CheckChoice(TwoDomains(), -3, {}, "a reader has at least one thread", "fewer than none");
  CheckChoice(
      CpuTopology{}, 4, {}, "4 reader threads left where they may run: the kernel does not describe", "no places");

  // A thread that may use a few CPUs only chooses among those.
  CheckChoice(TwoDomains({0, 1, 16, 17}), 2, {0, 1}, "CPUs 0-1: 2 cores of one cache domain", "two cores of four CPUs");
  CheckChoice(
      TwoDomains({0, 1, 16, 17}), 3, {0, 1, 16}, "CPUs 0-1,16: all 2 cores and 1 second thread", "three of four CPUs");
  CheckChoice(TwoDomains({0, 1, 16, 17}), 4, {}, "they take all 4 CPUs", "all four CPUs");
  CheckChoice(
      TwoDomains({16, 17, 18, 24}), 2, {16, 17}, "CPUs 16-17: 2 cores of one cache domain", "second threads alone");
  CheckChoice(
      TwoDomains({16, 17, 18, 24}),
      3,
      {16, 17, 18},
      "CPUs 16-18: 3 cores of one cache domain",
      "the domain that holds enough, though it is the first");
  CheckChoice(
      TwoDomains({3, 4, 9, 10, 11, 12}), 3, {9, 10, 11}, "CPUs 9-11: 3 cores of one cache domain", "the last domain");
  CheckChoice(
      TwoDomains({3, 4, 5, 9, 10}),
      3,
      {3, 4, 5},
      "CPUs 3-5: 3 cores of one cache domain",
      "the only domain that holds three");
  CheckChoice(
      TwoDomains({3, 4, 5, 9, 10}),
      4,
      {3, 4, 5, 9},
      "CPUs 3-5,9: no cache domain holds 4 cores, they span 2",
      "the larger domain first");

  // Where no cache is listed the domains are packages, and the line says so.
  CpuTopology packages = TwoDomains();
  packages.caches = false;
  CheckChoice(packages, 4, Range(8, 11), "CPUs 8-11: 4 cores of one package", "packages for domains");
  CheckChoice(packages, 9, Join({0}, Range(8, 15)), "no package holds 9 cores, they span 2", "packages spanned");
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

  // The older name of a core's threads and of a package.
  const Host older{scratch / "older"};
  for (int cpu = 0; cpu < 4; ++cpu) {
    const fs::path base = older.directory / ("cpu" + std::to_string(cpu));
    Write(base / "topology" / "core_cpus_list", ListOf({cpu / 2 * 2, cpu / 2 * 2 + 1}));
    Write(base / "topology" / "core_siblings_list", "0-3\n");
  }
  CpuTopology expected;
  expected.caches = false;
  for (int cpu = 0; cpu < 4; ++cpu)
    expected.places.push_back({cpu, cpu / 2 * 2, 0});
  Check(
      SamePlaces(ReadCpuTopology(older.directory, Range(0, 3)), expected), "the older names, and packages for domains");

  // Two packages and no cache: a package is a domain.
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

  // One CPU lists no cache: none is gone by. Neither cache nor package: everything is one domain.
  const Host partly{scratch / "partly"};
  for (int cpu = 0; cpu < 4; ++cpu)
    partly.Cpu(cpu, std::to_string(cpu) + "\n", cpu == 2 ? "" : (cpu < 2 ? "0-1\n" : "2-3\n"), "0-3\n");
  expected = {};
  expected.caches = false;
  for (int cpu = 0; cpu < 4; ++cpu)
    expected.places.push_back({cpu, cpu, 0});
  Check(SamePlaces(ReadCpuTopology(partly.directory, Range(0, 3)), expected), "a CPU without a cache");
  const Host bare{scratch / "bare"};
  for (int cpu = 0; cpu < 4; ++cpu)
    bare.Cpu(cpu, std::to_string(cpu) + "\n", "", cpu == 1 ? "" : "0-3\n");
  Check(SamePlaces(ReadCpuTopology(bare.directory, Range(0, 3)), expected), "a CPU without a cache or a package");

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

  // A CPU whose core cannot be read: no places at all, and then no choice.
  const Host broken{scratch / "broken"};
  for (int cpu = 0; cpu < 4; ++cpu)
    broken.Cpu(cpu, cpu == 3 ? "" : std::to_string(cpu) + "\n", "0-3\n", "0-3\n");
  Check(ReadCpuTopology(broken.directory, Range(0, 3)).places.empty(), "a CPU without a core");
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
  Check(ReadCpuTopology(desktop.directory, {}).places.empty(), "no CPUs asked about");

  // Lists the kernel would not write are not read as lists.
  const std::vector<std::string> not_lists = {
      "",
      "\n",
      "a\n",
      "1,\n",
      ",1\n",
      "3-1\n",
      "1-\n",
      "-1\n",
      "1,1\n",
      "2,1\n",
      "0-2,2\n",
      "1 2\n",
      "0x1\n",
      "99999999999\n",
      "70000\n",
      "1-70000\n"};
  for (size_t index = 0; index < not_lists.size(); ++index) {
    const Host odd{scratch / ("odd" + std::to_string(index))};
    Write(odd.directory / "cpu0" / "topology" / "thread_siblings_list", not_lists[index]);
    Check(
        ReadCpuTopology(odd.directory, {0}).places.empty(),
        "the text " + std::to_string(index) + " is no list of CPUs");
  }
  // A list that does not hold the CPU it is read for is not that CPU's.
  const Host foreign{scratch / "foreign"};
  Write(foreign.directory / "cpu0" / "topology" / "thread_siblings_list", "1-2\n");
  Check(ReadCpuTopology(foreign.directory, {0}).places.empty(), "a core that does not hold its CPU");
  const Host spaced{scratch / "spaced"};
  Write(spaced.directory / "cpu5" / "topology" / "thread_siblings_list", "4-5 \n");
  Check(
      ReadCpuTopology(spaced.directory, {5}).places.size() == 1 &&
          ReadCpuTopology(spaced.directory, {5}).places.front().core == 4,
      "a list with a space before its newline");
}

// ---- Keeping a thread to CPUs.

void Pinning() {
  const std::vector<int> allowed = AllowedCpus();
  Check(!allowed.empty(), "the kernel says where this thread may run");
  Check(std::is_sorted(allowed.begin(), allowed.end()), "in ascending order");
  Check(absl::IsInvalidArgument(PinCallingThread({})), "no CPU is no place to keep a thread");
  Check(absl::IsInvalidArgument(PinCallingThread({-1})), "nor a CPU below zero");
  Check(absl::IsInvalidArgument(PinCallingThread({1 << 20})), "nor one past every set");
  Check(AllowedCpus() == allowed, "a refusal changes nothing");
  if (allowed.size() < 2) {
    std::cout << "SKIP: this test may run on one CPU, so it cannot narrow a thread\n";
    return;
  }
  // This host's choice is some of the CPUs this thread may use, or none.
  const ReaderCpus here = ChooseReaderCpus(1);
  Check(here.cpus.size() <= 1 && !here.description.empty(), "this host's choice for one thread: " + here.description);
  for (const int cpu : here.cpus)
    Check(std::binary_search(allowed.begin(), allowed.end(), cpu), "is a CPU this thread may use");
  std::cout << "this host: " << here.description << '\n';
  std::cout << "this host: " << ChooseReaderCpus(4).description << '\n';
  std::cout << "this host: " << ChooseReaderCpus(8).description << '\n';

  std::vector<int> in_thread;
  std::vector<int> in_its_thread;
  absl::Status kept;
  absl::Status elsewhere;
  std::thread narrowed([&] {
    kept = PinCallingThread({allowed[1]});
    in_thread = AllowedCpus();
    std::thread child([&] { in_its_thread = AllowedCpus(); });
    child.join();
    // A CPU the thread may not use any more can still be asked for: the kernel decides by the process.
    elsewhere = PinCallingThread({allowed[0], allowed[1]});
  });
  narrowed.join();
  Check(kept.ok(), "a thread is kept to one CPU: " + kept.ToString());
  Check(in_thread == std::vector<int>{allowed[1]}, "and may run there alone");
  Check(in_its_thread == std::vector<int>{allowed[1]}, "and so may a thread it starts");
  Check(elsewhere.ok(), "and it can be widened again");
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
