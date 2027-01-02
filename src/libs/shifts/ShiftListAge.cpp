#include "hstream/src/libs/shifts/ShiftListAge.h"

#include <optional>
#include <string>
#include <string_view>

#include "hstream/src/libs/shifts/ShiftEvidence.h"
#include "hstream/src/libs/shifts/ShiftJson.h"
#include "hstream/src/libs/shifts/ShiftRefusal.h"
#include "hstream/src/libs/shifts/ShiftSolver.h"
#include "hstream/src/libs/shifts/ShiftStorage.h"
#include "hstream/src/libs/shifts/SolverVote.h"

namespace hm::shifts {
namespace {
// The number a scanner's version ends in, as a list records it of the evidence it was solved from: 1 for
// `scan-1`. Nothing for a version of another form. It is asked of this build's own version alone, so it is
// worked out when the library is compiled, and what it refuses is held there too.
constexpr std::optional<int64_t> ScannerNumber(std::string_view version) {
  constexpr std::string_view kStart = "scan-";
  if (version.substr(0, kStart.size()) != kStart || version.size() == kStart.size() ||
      version.size() > kStart.size() + 9)
    return std::nullopt;
  int64_t number = 0;
  for (const char digit : version.substr(kStart.size())) {
    if (digit < '0' || digit > '9')
      return std::nullopt;
    number = number * 10 + (digit - '0');
  }
  return number;
}
static_assert(
    ScannerNumber("scan-1") == 1 && ScannerNumber("scan-27") == 27 && ScannerNumber("scan-123456789") == 123456789);
static_assert(!ScannerNumber("scan-") && !ScannerNumber("scan") && !ScannerNumber("") && !ScannerNumber("scam-1"));
static_assert(!ScannerNumber("scan-1234567890") && !ScannerNumber("scan-1a") && !ScannerNumber("scan-/1"));
static_assert(!ScannerNumber("scan-:") && !ScannerNumber("scan--1") && !ScannerNumber("1"));
// This build's scanner has a number: a list solved from its evidence can be held to it.
static_assert(ScannerNumber(kScannerVersion).has_value());
} // namespace

ListMadeNow MadeNowOfBuild() {
  ListMadeNow now;
  now.solver = kSolverVersion;
  now.scanner = ScannerNumber(kScannerVersion);
  return now;
}

ListMadeNow MadeNow(const SolverSettings& solver) {
  ListMadeNow now = MadeNowOfBuild();
  now.parameters_sha256 = json::Sha256Hex(solver.text);
  return now;
}

absl::StatusOr<ListMadeNow> ReadMadeNow(const baseline_config::BaselineConfig& baseline) {
  const auto solver = ResolveSolverSettings(baseline.values);
  if (!solver.ok())
    return ConfigurationFault(Reworded(
        solver.status(), std::string(solver.status().message()) + " (the baseline is " + baseline.path.string() + ")"));
  return MadeNow(*solver);
}

absl::StatusOr<ListMadeNow> ReadMadeNow() {
  const auto baseline = baseline_config::load();
  if (!baseline.ok())
    return ConfigurationFault(baseline.status());
  return ReadMadeNow(*baseline);
}

absl::StatusOr<MadeWith> CheckListEvidence(const std::filesystem::path& game, const ShiftList& list) {
  if (!list.source.evidence || list.source.evidence->name.empty() || list.source.evidence->sha256.empty())
    return MadeWith::kUnknown;
  const auto now = FileSha256(ShiftDirectory(game) / list.source.evidence->name);
  if (absl::IsNotFound(now.status()))
    return MadeWith::kUnknown;
  if (!now.ok())
    return now.status();
  return *now == list.source.evidence->sha256 ? MadeWith::kSame : MadeWith::kOther;
}

} // namespace hm::shifts
