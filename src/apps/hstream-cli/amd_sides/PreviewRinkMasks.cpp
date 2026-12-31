// The Rink layer's masks by the stitched output a run is on (PreviewRinkMasks.h).
// docs/gpu-backend-one-application-plan.md, unit 30c.
#include "src/apps/hstream-cli/amd_sides/PreviewRinkMasks.h"

#include <memory>
#include <mutex>
#include <utility>

namespace hm::application::amd {
namespace {

// What a run's Rink layer keeps: the reader of the output its mask was read for.
struct Followed {
  PreviewRinkMasksSource source;
  std::mutex mutex;
  // The output the reader below is of; nothing was read while `reader` is empty.
  std::string generation, authorization;
  std::function<PreviewRinkMask()> reader;
};

} // namespace

std::function<PreviewRinkMask()> ReadsPreviewRinkMasks(PreviewRinkMasksSource source) {
  auto followed = std::make_shared<Followed>();
  followed->source = std::move(source);
  return [followed] {
    // The run's output, asked before this reader's lock is taken: whoever answers has a lock of its own.
    PlayedOutput now;
    if (followed->source.played)
      now = followed->source.played();
    if (now.generation.empty()) {
      now.generation = followed->source.launch.generation;
      now.authorization = followed->source.launch.authorization;
    }
    std::function<PreviewRinkMask()> reader;
    {
      std::lock_guard<std::mutex> lock(followed->mutex);
      const bool another =
          !followed->reader || now.generation != followed->generation || now.authorization != followed->authorization;
      // A pending turn reads nothing: the mask the layer has stays, or none.
      if (another && !now.pending) {
        PreviewRinkMaskSource of = followed->source.launch;
        of.generation = now.generation;
        of.authorization = now.authorization;
        of.visit = nullptr;
        if (followed->source.visit)
          of.visit = [visit = followed->source.visit,
                      generation = now.generation](const std::function<absl::Status(const std::string&)>& mask) {
            return visit(generation, mask);
          };
        followed->reader = ReadsPreviewRinkMask(std::move(of));
        followed->generation = now.generation;
        followed->authorization = now.authorization;
      }
      reader = followed->reader;
    }
    // The launch's reader reads once, under its own lock, on this thread.
    return reader ? reader() : PreviewRinkMask{};
  };
}

} // namespace hm::application::amd
