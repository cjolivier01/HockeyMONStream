#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "absl/status/status.h"

// Which CPUs a number reader's threads should run on. The reader has the threads it is told whatever CPUs they
// run on; this only places them. Where that pays is a host's own. With two last-level caches of eight cores,
// eight threads kept on one's cores read 137 to 142 pictures a second and free ones 88 to 131; on a board
// with three caches of four cores, kept threads read a few in a hundred fewer (docs/shift-detection.md).
//
// Nothing here is called by the reader. A caller that wants the placement asks ChooseReaderCpus and gives the
// answer to PinCallingThread before it opens the reader and before it starts threads of its own: a thread
// runs where the thread that started it may, and the thread that calls NumberReader::Read computes a share
// of every read itself.
namespace hm::shifts {

// One logical CPU as the kernel describes it.
struct CpuPlace {
  int cpu = 0;
  // CPUs with the same number here are the threads of one core.
  int core = 0;
  // CPUs with the same number here share a domain: their last-level cache, or their package.
  int domain = 0;
};

struct CpuTopology {
  std::vector<CpuPlace> places;
  // False where a CPU lists no cache: a domain is a package then, or everything where none is listed either.
  bool caches = true;
};

// The CPUs the calling thread may run on, ascending. Empty where the kernel does not say.
std::vector<int> AllowedCpus();

// Those of `cpus` as `directory` describes them, which is /sys/devices/system/cpu on a host. A core is what
// topology/thread_siblings_list says, never topology/core_id: boards exist where several cores of one package
// share a core id. A cache domain is the shared_cpu_list of the data cache with the highest level, among
// cache/index0 to index31. No places where the core of one of the CPUs cannot be read.
CpuTopology ReadCpuTopology(const std::filesystem::path& directory, const std::vector<int>& cpus);

struct ReaderCpus {
  // Ascending. Empty: leave the threads where they may run now.
  std::vector<int> cpus;
  // One line that says what was chosen and why, for a log.
  std::string description;
};

// As many cores as threads out of one domain, one logical CPU of each: the last domain that holds that many,
// since a kernel puts its own work on the first CPUs first. Where no domain holds that many cores, whole
// domains and then part of one; where the cores run out, second threads of the same cores. No CPUs where the
// threads would take every CPU there is, or where the topology has no places.
ReaderCpus ChooseReaderCpus(const CpuTopology& topology, int threads);

// The same for this host and the CPUs the calling thread may run on.
ReaderCpus ChooseReaderCpus(int threads);

// Keeps the calling thread, and the threads it starts from now on, to `cpus`. No other thread is touched.
absl::Status PinCallingThread(const std::vector<int>& cpus);

} // namespace hm::shifts
