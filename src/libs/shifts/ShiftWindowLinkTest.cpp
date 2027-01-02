// What a program loads that links the shift libraries a window links: the list as it is shown, the two steps,
// the progress lines, a run's evidence, a refusal's word, a roster suggestion and whether a list is old. The
// system's loader is asked what it mapped for this program. A
// decoder's library or ONNX Runtime among it fails the test: the Jetson's desktop has no software decoder, and a
// program that loads ONNX Runtime starts slower and not at all in a process that may start no thread. Built a
// second time with the number reader and the key-frame reader linked and named, the test fails where neither
// shows: the names it looks for are the ones this build's libraries have.
#include <link.h>

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

#include "hstream/src/libs/shifts/ShiftGameEvidence.h"
#include "hstream/src/libs/shifts/ShiftListAge.h"
#include "hstream/src/libs/shifts/ShiftProgress.h"
#include "hstream/src/libs/shifts/ShiftRefusal.h"
#include "hstream/src/libs/shifts/ShiftShown.h"
#include "hstream/src/libs/shifts/ShiftSteps.h"
#include "hstream/src/libs/shifts/ShiftSuggestion.h"

#ifdef HSTREAM_SHIFTS_LINKS_THE_SCAN
#include "hstream/src/libs/media/KeyframeReader.h"
#include "hstream/src/libs/shifts/NumberReader.h"
#endif

namespace {
// The file name of every object the loader mapped: what this program names as needed, and what those name.
int Note(struct dl_phdr_info* object, size_t, void* names) {
  const char* path = object->dlpi_name ? object->dlpi_name : "";
  const char* name = std::strrchr(path, '/');
  static_cast<std::vector<std::string>*>(names)->push_back(name ? name + 1 : path);
  return 0;
}

// What a scan loads and nothing a window links is to: the decoder's libraries and the number reader's runtime.
bool DecoderOrReader(const std::string& name) {
  for (const char* library :
       {"libavcodec",
        "libavformat",
        "libavutil",
        "libavfilter",
        "libavdevice",
        "libswscale",
        "libswresample",
        "libonnxruntime"})
    if (name.rfind(library, 0) == 0)
      return true;
  return false;
}
} // namespace

int main() {
  // Something of each of the seven targets, so that each is linked whatever the link keeps.
  auto* const volatile step = &hm::shifts::RunCorrectionStep;
  // A run's evidence by the run's number: the function has a second form, by the name of the run's list.
  absl::StatusOr<hm::shifts::GameEvidence> (*const volatile evidence)(
      const std::filesystem::path&, const std::optional<int64_t>&) = &hm::shifts::FindGameEvidence;
  auto* const volatile suggestion = &hm::shifts::RosterSuggestionOf;
  auto* const volatile evidence_of_a_list = &hm::shifts::CheckListEvidence;
  const bool linked = hm::shifts::IsProgressStage("cut") &&
      std::string(hm::shifts::VideoStateName(hm::shifts::VideoState::kNone)) == "none" && step != nullptr &&
      evidence != nullptr && suggestion != nullptr && evidence_of_a_list != nullptr &&
      std::string(hm::shifts::RefusalWord(hm::shifts::Refusal::kNoRoom)) == "no-room";
  std::vector<std::string> loaded;
  dl_iterate_phdr(Note, &loaded);
  std::vector<std::string> found;
  for (const std::string& name : loaded)
    if (DecoderOrReader(name))
      found.push_back(name);
  bool ok = linked && loaded.size() > 1;
  if (!ok)
    std::cerr << "FAIL: the loader lists " << loaded.size() << " objects for this program\n";
#ifdef HSTREAM_SHIFTS_LINKS_THE_SCAN
  // The two readers by a function of each, so that a link which keeps only the libraries a program uses keeps
  // theirs as well.
  auto* const volatile pictures = &hm::media::KeyframeReader::Open;
  auto* const volatile numbers = &hm::shifts::OpenNumberReader;
  ok = ok && pictures != nullptr && numbers != nullptr;
  bool decoder = false, reader = false;
  for (const std::string& name : found) {
    decoder = decoder || name.rfind("libavcodec", 0) == 0;
    reader = reader || name.rfind("libonnxruntime", 0) == 0;
  }
  if (!decoder || !reader) {
    std::cerr << "FAIL: a program that links the key-frame reader and the number reader loads "
              << (decoder ? "" : "no libavcodec") << (decoder || reader ? "" : " and ")
              << (reader ? "" : "no libonnxruntime")
              << " by that name: the other test looks for names this build has not\n";
    ok = false;
  }
#else
  for (const std::string& name : found) {
    std::cerr << "FAIL: a program that links what a window links loads " << name
              << ": one of //src/libs/shifts:shown, :steps, :progress, :game_evidence, :refusal, :suggestion and "
                 ":list_age has gained the decoder or the number reader's runtime among what it links\n";
    ok = false;
  }
#endif
  return ok ? 0 : 1;
}
