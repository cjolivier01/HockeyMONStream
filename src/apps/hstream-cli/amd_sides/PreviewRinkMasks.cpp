// The Rink layer's masks by the stitched output a run is on (PreviewRinkMasks.h).
// docs/gpu-backend-one-application-plan.md, unit 30c.
#include "src/apps/hstream-cli/amd_sides/PreviewRinkMasks.h"

#include <memory>
#include <mutex>
#include <utility>

#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "src/apps/hstream-cli/amd_sides/TurnedOutput.h"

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
    // Whether a frame has named the output the run is on. Before one has, the output is the launch's, as the
    // launch's own source names it: where the build could not know it, by the game's saved settings
    // (unit 30b, PreviewRinkMaskSource::generation_as_saved).
    const bool named = !now.generation.empty();
    if (!named) {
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
        // An output that is not the launch's has its own panorama: the size its name holds, where it reads.
        if (now.generation != followed->source.launch.generation) {
          if (const auto size = hm::stitching::stitched_output_generation_dimensions(now.generation); size.ok()) {
            of.canvas_width = static_cast<int>(size->first);
            of.canvas_height = static_cast<int>(size->second);
          }
        }
        of.generation = now.generation;
        of.authorization = now.authorization;
        // An output a frame names is that frame's own: the game's saved settings are not asked which output
        // the launch plays, as they are where the build could not know it.
        if (named)
          of.generation_as_saved = nullptr;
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

PlayedOutput PlayedOutputOfTheRun() {
  PlayedOutput now;
  if (const auto watch = turned::OfTheRun()) {
    const turned::Output output = watch->Played();
    now.generation = output.generation;
    now.authorization = output.authorization;
    now.pending = watch->Pending();
  }
  return now;
}

} // namespace hm::application::amd
