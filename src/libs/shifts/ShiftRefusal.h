#pragma once

#include <optional>
#include <string_view>

#include "absl/status/status.h"

// What a program needs of a shift command's answer and a person at a terminal does not: what kind of answer
// it is, as a word, and, for the refusals a caller does something about, why, as a word. A person reads the
// sentence; a window or a web job acts on the word and shows the sentence in its log.
//
// A refusal's word travels with the status that refuses, as a mark on it: the function that refuses sets it
// (`Refused`), and whoever ends with that status reads it (`RefusalOf`). It changes neither the status's code
// nor its sentence. The command-line tool says it in one line after its sentence, on the standard error:
// `HSTREAM_SHIFTS refused=WORD` (ShiftProgress.h has the line). docs/shift-programs.md has the table of the
// words with what a caller does for each, and `shift_refusal_test` holds this list to that table.
namespace hm::shifts {

// ---- What kind of answer a status is.

enum class AnswerClass {
  kDone,
  kFailed, // an I/O error, a damaged file, an internal error
  kUsage, // a command line the tool does not take; no status of the library is of this class
  kRefused, // an input refused by name
  kMissing, // something the command needs is not there
  kTryLater, // an operation owns the game, a lock is held, a document changed under the command
  kConfiguration, // a baseline key is missing or malformed
  kStopped, // the command was asked to stop
};
// done | failed | usage | refused | missing | try-later | configuration | stopped
const char* AnswerClassWord(AnswerClass answer);

// The class of a library's answer, which is what the tool's exit status says of it. By the status's code: OK is
// done, Cancelled stopped, NotFound missing, InvalidArgument, FailedPrecondition and AlreadyExists refused,
// Aborted try-later, and every other code failed. Two marks go before the code. A baseline's fault
// (`ConfigurationFault`) is of the configuration's class, whatever code its resolver gave it. And what this
// computer lacks for a scan, a decoder (`Refusal::kNoDecoder`) or the reader's model (`Refusal::kNoModel`), is
// missing, whatever code the library that found it out answered with.
AnswerClass AnswerClassOf(const absl::Status& status);

// The exit status a shift command ends with for an answer of a class: the tool's one table.
constexpr int ExitStatusOfClass(AnswerClass answer) {
  switch (answer) {
    case AnswerClass::kDone:
      return 0;
    case AnswerClass::kUsage:
      return 64;
    case AnswerClass::kRefused:
      return 65;
    case AnswerClass::kMissing:
      return 69;
    case AnswerClass::kTryLater:
      return 75;
    case AnswerClass::kConfiguration:
      return 78;
    case AnswerClass::kStopped:
      return 130;
    case AnswerClass::kFailed:
      break;
  }
  return 1;
}
// The class a command's exit status states, for a program that started the command: nullopt for a status
// that is none of the table's, as the status of a command a signal ended is.
std::optional<AnswerClass> AnswerClassOfExitStatus(int exit_status);

// Marks an answer as a fault of the configuration: a baseline that cannot be loaded, a key that is missing or
// is not what it has to be. The resolvers answer those with the codes of a refused input; what reads the
// baseline for a program marks them (`ReadShiftSettings` does), so that a caller tells a configuration that
// cannot be used from an input a person can change. An answer that is OK stays as it is.
absl::Status ConfigurationFault(const absl::Status& status);
bool IsConfigurationFault(const absl::Status& status);

// ---- Why a command refused.

// The refusals a caller does something about, each one word. Which refusal has a word is decided by what a
// caller does differently for it, not by how many sentences there are: a refusal a caller can only show has
// none.
enum class Refusal {
  kGameStartWanted, // nothing recorded says at which game time the run begins: the caller asks for it
  kScanWorkDiffers, // a scan's kept work is of another scan than this one, or is damaged: the caller offers a scan anew
  kNoWorkDirectory, // no place qualifies for a scan's work: the caller asks for a directory
  kNoDecoder, // this build decodes no archive: the caller offers no scan
  kNoModel, // the number reader's model is not there and could not be fetched
  kNoHelper, // the scan's program is not beside the tool
  kScanAtWork, // another scan of the run is at work
  kGameOwned, // an operation owns the game: the caller shows its owner
  kLockHeld, // another shift command holds the game's shift lock, and the command was told not to wait
  kNoEvidence, // the game holds no evidence of the run: the caller offers a scan
  kNoRoster, // the game has no roster, or none that names whom the command needs: the caller asks for one
  kRosterNumbersClash, // a side lists two dressed numbers of one value: the caller has one taken out
  kNothingToCut, // a named player has no shift a video would hold
  kPlayerNotListed, // the list holds no such player: the caller's table is of another list
  kNoRoom, // a video is larger than the free space
  kChangedSinceRead, // the list, the corrections or the roster changed since the caller read them
  kTooFewLooks, // an archive gives a scan too few looks: the caller hands the scan another archive
  kCorrectionsOtherClock, // the corrections were made on another clock than the list's
  kListChangedSinceVideo, // the list changed since that video was cut: the caller cuts it again
};
// Every word, in the order of the document's table.
inline constexpr Refusal kRefusals[] = {
    Refusal::kGameStartWanted,
    Refusal::kScanWorkDiffers,
    Refusal::kNoWorkDirectory,
    Refusal::kNoDecoder,
    Refusal::kNoModel,
    Refusal::kNoHelper,
    Refusal::kScanAtWork,
    Refusal::kGameOwned,
    Refusal::kLockHeld,
    Refusal::kNoEvidence,
    Refusal::kNoRoster,
    Refusal::kRosterNumbersClash,
    Refusal::kNothingToCut,
    Refusal::kPlayerNotListed,
    Refusal::kNoRoom,
    Refusal::kChangedSinceRead,
    Refusal::kTooFewLooks,
    Refusal::kCorrectionsOtherClock,
    Refusal::kListChangedSinceVideo,
};
// A word as it is spelled: small letters with hyphens between them, such as `game-start-wanted`.
const char* RefusalWord(Refusal word);
// The word of a spelling; nullopt for a text that is none of them.
std::optional<Refusal> RefusalFromWord(std::string_view text);

// The same answer with the word of why it refuses: its code and its sentence are as they were. An answer that
// is OK refuses nothing and stays as it is. An answer has one word: a second replaces the first.
absl::Status Refused(Refusal word, const absl::Status& status);
// The word an answer carries; nullopt for an answer without one.
std::optional<Refusal> RefusalOf(const absl::Status& status);

// The same answer in another sentence: its code and every mark on it are kept, its word among them. For a
// function that hands an answer on with a file's name before it or with what to do about it after it.
absl::Status Reworded(const absl::Status& status, std::string_view said);

} // namespace hm::shifts
