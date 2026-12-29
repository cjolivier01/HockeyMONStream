#include "hstream/src/libs/shifts/ReaderCpus.h"

#include <sched.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fstream>
#include <map>
#include <optional>
#include <sstream>
#include <utility>

namespace hm::shifts {
namespace {

// A host has fewer; a list that names more is not a CPU list.
constexpr int kMostCpus = 65536;
constexpr int kMostCacheIndexes = 32;

std::optional<std::string> ReadText(const std::filesystem::path& path) {
  std::ifstream in(path);
  if (!in)
    return std::nullopt;
  std::ostringstream text;
  text << in.rdbuf();
  if (in.bad())
    return std::nullopt;
  return text.str();
}

// The kernel's list of CPUs, "0-7,16-23": ascending, nothing twice. Nothing for any other text.
std::optional<std::vector<int>> ParseCpuList(std::string text) {
  while (!text.empty() && (text.back() == '\n' || text.back() == ' '))
    text.pop_back();
  if (text.empty())
    return std::nullopt;
  std::vector<int> cpus;
  size_t at = 0;
  const auto number = [&]() -> std::optional<int> {
    if (at >= text.size() || text[at] < '0' || text[at] > '9')
      return std::nullopt;
    int value = 0;
    while (at < text.size() && text[at] >= '0' && text[at] <= '9') {
      value = value * 10 + (text[at++] - '0');
      if (value >= kMostCpus)
        return std::nullopt;
    }
    return value;
  };
  while (true) {
    const auto first = number();
    if (!first)
      return std::nullopt;
    auto last = first;
    if (at < text.size() && text[at] == '-') {
      ++at;
      last = number();
      if (!last || *last < *first)
        return std::nullopt;
    }
    if (!cpus.empty() && *first <= cpus.back())
      return std::nullopt;
    for (int cpu = *first; cpu <= *last; ++cpu)
      cpus.push_back(cpu);
    if (at == text.size())
      return cpus;
    if (text[at++] != ',')
      return std::nullopt;
  }
}

std::optional<std::vector<int>> ReadCpuList(const std::filesystem::path& path) {
  const auto text = ReadText(path);
  if (!text)
    return std::nullopt;
  auto cpus = ParseCpuList(*text);
  if (!cpus)
    return std::nullopt;
  return cpus;
}

std::optional<int> ReadNumber(const std::filesystem::path& path) {
  const auto list = ReadCpuList(path);
  if (!list || list->size() != 1)
    return std::nullopt;
  return list->front();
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

// The lowest CPU of the last-level data cache a CPU lists.
std::optional<int> CacheDomain(const std::filesystem::path& cpu_directory) {
  std::optional<int> domain;
  int highest = -1;
  for (int index = 0; index < kMostCacheIndexes; ++index) {
    const std::filesystem::path cache = cpu_directory / "cache" / ("index" + std::to_string(index));
    const auto level = ReadNumber(cache / "level");
    const auto type = ReadText(cache / "type");
    const auto shared = ReadCpuList(cache / "shared_cpu_list");
    if (!level || !type || !shared || type->rfind("Instruction", 0) == 0 || *level <= highest)
      continue;
    highest = *level;
    domain = shared->front();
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
  cpu_set_t set;
  CPU_ZERO(&set);
  std::vector<int> cpus;
  if (sched_getaffinity(0, sizeof set, &set) != 0)
    return cpus;
  for (int cpu = 0; cpu < CPU_SETSIZE; ++cpu) {
    if (CPU_ISSET(cpu, &set))
      cpus.push_back(cpu);
  }
  return cpus;
}

CpuTopology ReadCpuTopology(const std::filesystem::path& directory, const std::vector<int>& cpus) {
  CpuTopology topology;
  std::vector<std::optional<int>> caches;
  std::vector<std::optional<int>> packages;
  for (const int cpu : cpus) {
    const std::filesystem::path base = directory / ("cpu" + std::to_string(cpu));
    auto threads = ReadCpuList(base / "topology" / "thread_siblings_list");
    if (!threads)
      threads = ReadCpuList(base / "topology" / "core_cpus_list");
    if (!threads || !std::binary_search(threads->begin(), threads->end(), cpu))
      return {};
    topology.places.push_back({cpu, threads->front(), 0});
    caches.push_back(CacheDomain(base));
    auto package = ReadCpuList(base / "topology" / "package_cpus_list");
    if (!package)
      package = ReadCpuList(base / "topology" / "core_siblings_list");
    packages.push_back(package ? std::optional<int>(package->front()) : std::nullopt);
  }
  const auto every = [](const std::vector<std::optional<int>>& values) {
    return std::all_of(values.begin(), values.end(), [](const std::optional<int>& value) { return value.has_value(); });
  };
  topology.caches = every(caches);
  if (topology.caches || every(packages)) {
    const auto& domains = topology.caches ? caches : packages;
    for (size_t at = 0; at < topology.places.size(); ++at)
      topology.places[at].domain = *domains[at];
  }
  return topology;
}

ReaderCpus ChooseReaderCpus(const CpuTopology& topology, int threads) {
  if (threads < 1)
    return Unplaced(threads, "a reader has at least one thread");
  if (topology.places.empty())
    return Unplaced(threads, "the kernel does not describe the CPUs they may run on");
  if (static_cast<size_t>(threads) >= topology.places.size())
    return Unplaced(threads, "they take all " + std::to_string(topology.places.size()) + " CPUs they may run on");

  // Domain by domain, core by core, the CPUs of each core ascending.
  std::map<int, std::map<int, std::vector<int>>> domains;
  for (const CpuPlace& place : topology.places)
    domains[place.domain][place.core].push_back(place.cpu);
  size_t cores = 0;
  for (auto& [domain, its_cores] : domains) {
    cores += its_cores.size();
    for (auto& [core, its_cpus] : its_cores)
      std::sort(its_cpus.begin(), its_cpus.end());
  }
  const std::string a_domain = topology.caches ? "cache domain" : "package";
  const size_t wanted = static_cast<size_t>(threads);
  ReaderCpus chosen;
  const auto take_cores = [&](const std::map<int, std::vector<int>>& its_cores) {
    for (const auto& [core, its_cpus] : its_cores) {
      if (chosen.cpus.size() == wanted)
        return;
      chosen.cpus.push_back(its_cpus.front());
    }
  };
  std::string reason;
  for (auto domain = domains.rbegin(); domain != domains.rend() && chosen.cpus.empty(); ++domain) {
    if (domain->second.size() >= wanted) {
      take_cores(domain->second);
      reason = std::to_string(threads) + (threads == 1 ? " core of one " : " cores of one ") + a_domain;
    }
  }
  if (chosen.cpus.empty() && cores >= wanted) {
    // The domains with the most cores first, and of equals the later one.
    std::vector<const std::map<int, std::vector<int>>*> by_size;
    for (auto domain = domains.rbegin(); domain != domains.rend(); ++domain)
      by_size.push_back(&domain->second);
    std::stable_sort(by_size.begin(), by_size.end(), [](const auto* left, const auto* right) {
      return left->size() > right->size();
    });
    size_t spanned = 0;
    for (const auto* its_cores : by_size) {
      if (chosen.cpus.size() == wanted)
        break;
      take_cores(*its_cores);
      ++spanned;
    }
    reason = "no " + a_domain + " holds " + std::to_string(threads) + " cores, they span " + std::to_string(spanned);
  }
  if (chosen.cpus.empty()) {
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
  const std::vector<int> allowed = AllowedCpus();
  if (allowed.empty())
    return Unplaced(threads, "the kernel does not say where this thread may run");
  return ChooseReaderCpus(ReadCpuTopology("/sys/devices/system/cpu", allowed), threads);
}

absl::Status PinCallingThread(const std::vector<int>& cpus) {
  if (cpus.empty())
    return absl::InvalidArgumentError("No CPU was named to keep the thread to");
  cpu_set_t set;
  CPU_ZERO(&set);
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
