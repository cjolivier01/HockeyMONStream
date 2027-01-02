#include "hstream/src/libs/shifts/ShiftRefusal.h"

#include <string>

#include "absl/strings/cord.h"

namespace hm::shifts {
namespace {
// What marks an answer with the word of why it refuses, and what marks a fault of the configuration.
constexpr char kRefusal[] = "hstream-shifts/refusal";
constexpr char kConfigurationFault[] = "hstream-shifts/configuration-fault";
} // namespace

const char* AnswerClassWord(AnswerClass answer) {
  switch (answer) {
    case AnswerClass::kDone:
      return "done";
    case AnswerClass::kUsage:
      return "usage";
    case AnswerClass::kRefused:
      return "refused";
    case AnswerClass::kMissing:
      return "missing";
    case AnswerClass::kTryLater:
      return "try-later";
    case AnswerClass::kConfiguration:
      return "configuration";
    case AnswerClass::kStopped:
      return "stopped";
    case AnswerClass::kFailed:
      break;
  }
  return "failed";
}

AnswerClass AnswerClassOf(const absl::Status& status) {
  if (status.ok())
    return AnswerClass::kDone;
  if (IsConfigurationFault(status))
    return AnswerClass::kConfiguration;
  const std::optional<Refusal> word = RefusalOf(status);
  if (word == Refusal::kNoDecoder || word == Refusal::kNoModel)
    return AnswerClass::kMissing;
  switch (status.code()) {
    case absl::StatusCode::kCancelled:
      return AnswerClass::kStopped;
    case absl::StatusCode::kNotFound:
      return AnswerClass::kMissing;
    case absl::StatusCode::kInvalidArgument:
    case absl::StatusCode::kFailedPrecondition:
    case absl::StatusCode::kAlreadyExists:
      return AnswerClass::kRefused;
    case absl::StatusCode::kAborted:
      return AnswerClass::kTryLater;
    default:
      return AnswerClass::kFailed;
  }
}

std::optional<AnswerClass> AnswerClassOfExitStatus(int exit_status) {
  for (const AnswerClass answer :
       {AnswerClass::kDone,
        AnswerClass::kFailed,
        AnswerClass::kUsage,
        AnswerClass::kRefused,
        AnswerClass::kMissing,
        AnswerClass::kTryLater,
        AnswerClass::kConfiguration,
        AnswerClass::kStopped})
    if (ExitStatusOfClass(answer) == exit_status)
      return answer;
  return std::nullopt;
}

absl::Status ConfigurationFault(const absl::Status& status) {
  absl::Status marked = status;
  marked.SetPayload(kConfigurationFault, absl::Cord("1"));
  return marked;
}

bool IsConfigurationFault(const absl::Status& status) {
  return status.GetPayload(kConfigurationFault).has_value();
}

const char* RefusalWord(Refusal word) {
  switch (word) {
    case Refusal::kGameStartWanted:
      return "game-start-wanted";
    case Refusal::kScanWorkDiffers:
      return "scan-work-differs";
    case Refusal::kNoWorkDirectory:
      return "no-work-directory";
    case Refusal::kNoDecoder:
      return "no-decoder";
    case Refusal::kNoModel:
      return "no-model";
    case Refusal::kNoHelper:
      return "no-helper";
    case Refusal::kScanAtWork:
      return "scan-at-work";
    case Refusal::kGameOwned:
      return "game-owned";
    case Refusal::kLockHeld:
      return "lock-held";
    case Refusal::kNoEvidence:
      return "no-evidence";
    case Refusal::kNoRoster:
      return "no-roster";
    case Refusal::kRosterNumbersClash:
      return "roster-numbers-clash";
    case Refusal::kNothingToCut:
      return "nothing-to-cut";
    case Refusal::kPlayerNotListed:
      return "player-not-listed";
    case Refusal::kNoRoom:
      return "no-room";
    case Refusal::kChangedSinceRead:
      return "changed-since-read";
    case Refusal::kTooFewLooks:
      return "too-few-looks";
    case Refusal::kCorrectionsOtherClock:
      return "corrections-other-clock";
    case Refusal::kListChangedSinceVideo:
      return "list-changed-since-video";
  }
  return "";
}

std::optional<Refusal> RefusalFromWord(std::string_view text) {
  for (const Refusal word : kRefusals)
    if (text == RefusalWord(word))
      return word;
  return std::nullopt;
}

absl::Status Refused(Refusal word, const absl::Status& status) {
  absl::Status marked = status;
  // An answer that is OK takes no mark.
  marked.SetPayload(kRefusal, absl::Cord(RefusalWord(word)));
  return marked;
}

std::optional<Refusal> RefusalOf(const absl::Status& status) {
  const std::optional<absl::Cord> word = status.GetPayload(kRefusal);
  if (!word)
    return std::nullopt;
  return RefusalFromWord(std::string(*word));
}

absl::Status Reworded(const absl::Status& status, std::string_view said) {
  absl::Status reworded(status.code(), said);
  status.ForEachPayload([&](absl::string_view name, const absl::Cord& payload) { reworded.SetPayload(name, payload); });
  return reworded;
}

} // namespace hm::shifts
