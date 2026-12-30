#include "hstream/src/libs/shifts/ReaderCpus.h"

#include <sched.h>

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cstring>
#include <fstream>
#include <map>
#include <system_error>
#include <utility>

namespace hm::shifts {
namespace {

// A list that names a CPU from here on is not the kernel's.
constexpr unsigned kMostCpus = 65536;
// The caches of a CPU that are looked at: index0 to index31.
constexpr int kMostCacheIndexes = 32;
constexpr int kNothing = -1;

// The first line of a small file. Empty where there is none.
std::string ReadLine(const std::filesystem::path& path) {
  std::ifstream in(path);
  std::string line;
  std::getline(in, line);
  return line;
}

// One number as the kernel writes it, digits and no more, at `at`, which moves past it. Nothing for any other
// text and for a number from kMostCpus on.
int Number(const char*& at, const char* end) {
  unsigned value = 0;
  const auto [next, error] = std::from_chars(at, end, value);
  if (error != std::errc() || value >= kMostCpus)
    return kNothing;
  at = next;
  return static_cast<int>(value);
}

// The kernel's list of CPUs, "0-7,16-23": ascending, nothing twice. Empty for any other text.
std::vector<int> ParseCpuList(const std::string& text) {
  std::vector<int> cpus;
  // A string ends in a terminator, so `*at` can be read at its end too.
  const char* at = text.data();
  const char* const end = at + text.size();
  while (true) {
    const int first = Number(at, end);
    int last = first;
    if (*at == '-') {
      ++at;
      last = Number(at, end);
    }
    if (first == kNothing || last < first || (!cpus.empty() && first <= cpus.back()))
      return {};
    for (int cpu = first; cpu <= last; ++cpu)
      cpus.push_back(cpu);
    if (at == end)
      return cpus;
    if (*at++ != ',')
      return {};
  }
}

std::vector<int> ReadCpuList(const std::filesystem::path& path) {
  return ParseCpuList(ReadLine(path));
}

// The first of a list, which is its lowest. Nothing for an empty one.
int First(const std::vector<int>& cpus) {
  return cpus.empty() ? kNothing : cpus.front();
}

// A file that holds one number.
int ReadNumber(const std::filesystem::path& path) {
  const std::string line = ReadLine(path);
  const char* at = line.data();
  const int number = Number(at, line.data() + line.size());
  return at == line.data() + line.size() ? number : kNothing;
}

// "0-7,16-23" again, for a line a person reads.
std::string CpuListText(const std::vector<int>& cpus) {
  std::string text;
  for (size_t at = 0; at < cpus.size();) {
    size_t end = at;
    while (end + 1 < cpus.size() && cpus[end + 1] == cpus[end] + 1)
      ++end;
    if (!text.empty())
      text += ',';
    text += std::to_string(cpus[at]);
    if (end > at)
      text += '-' + std::to_string(cpus[end]);
    at = end + 1;
  }
  return text;
}

// The lowest CPU of the data cache with the highest level that a CPU lists. Nothing where it lists none.
int CacheDomain(const std::filesystem::path& cpu_directory) {
  int domain = kNothing;
  int highest = 0;
  for (int index = 0; index < kMostCacheIndexes; ++index) {
    const std::filesystem::path cache = cpu_directory / "cache" / ("index" + std::to_string(index));
    const int level = ReadNumber(cache / "level");
    const std::string type = ReadLine(cache / "type");
    const int lowest = First(ReadCpuList(cache / "shared_cpu_list"));
    // A cache of code holds no data to share, and one that does not say what it is says nothing.
    if (level <= highest || type.empty() || type == "Instruction" || lowest == kNothing)
      continue;
    highest = level;
    domain = lowest;
  }
  return domain;
}

std::string Threads(int threads) {
  return std::to_string(threads) + (threads == 1 ? " reader thread" : " reader threads");
}

ReaderCpus Unplaced(int threads, const std::string& reason) {
  return {{}, Threads(threads) + " left where they may run: " + reason};
}

} // namespace

std::vector<int> AllowedCpus() {
  // A call that fails leaves the set empty.
  cpu_set_t set{};
  sched_getaffinity(0, sizeof set, &set);
  std::vector<int> cpus;
  for (int cpu = 0; cpu < CPU_SETSIZE; ++cpu) {
    if (CPU_ISSET(cpu, &set))
      cpus.push_back(cpu);
  }
  return cpus;
}

CpuTopology ReadCpuTopology(const std::filesystem::path& directory, const std::vector<int>& cpus) {
  CpuTopology topology;
  std::vector<int> packages;
  bool every_package = true;
  for (const int cpu : cpus) {
    const std::filesystem::path base = directory / ("cpu" + std::to_string(cpu));
    // A kernel names each of the two lists twice; either name will do.
    std::vector<int> threads = ReadCpuList(base / "topology" / "thread_siblings_list");
    if (threads.empty())
      threads = ReadCpuList(base / "topology" / "core_cpus_list");
    if (!std::binary_search(threads.begin(), threads.end(), cpu))
      return {};
    std::vector<int> package = ReadCpuList(base / "topology" / "package_cpus_list");
    if (package.empty())
      package = ReadCpuList(base / "topology" / "core_siblings_list");
    const int cache = CacheDomain(base);
    topology.caches = topology.caches && cache != kNothing;
    every_package = every_package && !package.empty();
    topology.places.push_back({cpu, threads.front(), cache});
    packages.push_back(First(package));
  }
  if (!topology.caches) {
    for (size_t at = 0; at < topology.places.size(); ++at)
      topology.places[at].domain = every_package ? packages[at] : 0;
  }
  return topology;
}

ReaderCpus ChooseReaderCpus(const CpuTopology& topology, int threads) {
  if (threads < 1)
    return Unplaced(threads, "a reader has at least one thread");
  if (topology.places.empty())
    return Unplaced(threads, "the kernel does not describe the CPUs they may run on");
  const size_t wanted = static_cast<size_t>(threads);
  if (wanted >= topology.places.size())
    return Unplaced(threads, "they take all " + std::to_string(topology.places.size()) + " CPUs they may run on");

  // Domain by domain, core by core, the CPUs of each core ascending.
  using Cores = std::map<int, std::vector<int>>;
  std::map<int, Cores> domains;
  for (const CpuPlace& place : topology.places)
    domains[place.domain][place.core].push_back(place.cpu);
  size_t cores = 0;
  for (auto& [domain, its_cores] : domains) {
    cores += its_cores.size();
    for (auto& [core, its_cpus] : its_cores)
      std::sort(its_cpus.begin(), its_cpus.end());
  }
  const std::string a_domain = topology.caches ? "cache domain" : "package";
  ReaderCpus chosen;
  // One logical CPU of each core of a domain, until there are as many as threads.
  const auto take = [&](const Cores& its_cores) {
    for (auto core = its_cores.begin(); core != its_cores.end() && chosen.cpus.size() < wanted; ++core)
      chosen.cpus.push_back(core->second.front());
  };
  std::string reason;
  const auto fits = std::find_if(
      domains.rbegin(), domains.rend(), [&](const auto& domain) { return domain.second.size() >= wanted; });
  if (fits != domains.rend()) {
    take(fits->second);
    reason = std::to_string(threads) + (threads == 1 ? " core of one " : " cores of one ") + a_domain;
  } else if (cores >= wanted) {
    // The domains with the most cores first, and of equals the later one.
    std::vector<const Cores*> by_size;
    for (auto domain = domains.rbegin(); domain != domains.rend(); ++domain)
      by_size.push_back(&domain->second);
    std::stable_sort(by_size.begin(), by_size.end(), [](const Cores* left, const Cores* right) {
      return left->size() > right->size();
    });
    size_t spanned = 0;
    for (auto its_cores = by_size.begin(); chosen.cpus.size() < wanted; ++its_cores, ++spanned)
      take(**its_cores);
    reason = "no " + a_domain + " holds " + std::to_string(threads) + " cores, they span " + std::to_string(spanned);
  } else {
    // Fewer cores than threads: every core, then second threads in the CPUs' order.
    std::vector<int> second;
    for (const auto& [domain, its_cores] : domains) {
      for (const auto& [core, its_cpus] : its_cores) {
        chosen.cpus.push_back(its_cpus.front());
        second.insert(second.end(), its_cpus.begin() + 1, its_cpus.end());
      }
    }
    std::sort(second.begin(), second.end());
    const size_t more = wanted - chosen.cpus.size();
    chosen.cpus.insert(chosen.cpus.end(), second.begin(), second.begin() + more);
    reason = "all " + std::to_string(cores) + " cores and " + std::to_string(more) +
        (more == 1 ? " second thread" : " second threads");
  }
  std::sort(chosen.cpus.begin(), chosen.cpus.end());
  chosen.description = Threads(threads) + " on CPUs " + CpuListText(chosen.cpus) + ": " + reason;
  return chosen;
}

ReaderCpus ChooseReaderCpus(int threads) {
  return ChooseReaderCpus(ReadCpuTopology("/sys/devices/system/cpu", AllowedCpus()), threads);
}

absl::Status PinCallingThread(const std::vector<int>& cpus) {
  if (cpus.empty())
    return absl::InvalidArgumentError("No CPU was named to keep the thread to");
  cpu_set_t set{};
  for (const int cpu : cpus) {
    if (cpu < 0 || cpu >= CPU_SETSIZE)
      return absl::InvalidArgumentError("CPU " + std::to_string(cpu) + " cannot be named in an affinity");
    CPU_SET(cpu, &set);
  }
  if (sched_setaffinity(0, sizeof set, &set) != 0) {
    return absl::FailedPreconditionError(
        "Cannot keep the thread to CPUs " + CpuListText(cpus) + ": " + std::strerror(errno));
  }
  return absl::OkStatus();
}

} // namespace hm::shifts
