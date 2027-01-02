#pragma once

#include <unistd.h>

#include <cstdint>
#include <iostream>
#include <optional>
#include <string>
#include <utility>

#include "hstream/src/libs/shifts/ShiftList.h"
#include "hstream/src/libs/shifts/ShiftProgress.h"

// What a command that copies for a long time says while it does: `cut`, and `video` for each player. The
// lines, their grammar and the second thread that repeats them are the library's (ShiftProgress.h); the tool's
// go to its standard output.
namespace hm::shifts_tool {

// `copy` is what the copy's stage is called in its lines, and `player` whom every line names after its
// stage: nobody for a cut, the player for a player's video.
class Progress : public shifts::ProgressWriter {
 public:
  explicit Progress(uint64_t total, std::string copy = "cut", std::optional<shifts::PlayerKey> player = {})
      : shifts::ProgressWriter(
            total,
            shifts::ProgressToStream(std::cout, STDOUT_FILENO),
            std::move(copy),
            std::move(player)) {}
};

} // namespace hm::shifts_tool
