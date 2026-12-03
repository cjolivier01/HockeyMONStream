#pragma once

#include "hstream/src/libs/media/Mp4AudioReader.h"

namespace hm::program {
// Read the reference archive after muxer finalization. The decoded AAC-LC
// timeline must cover the video, allowing one padded AAC access unit at EOS.
absl::Status CheckProgramReferenceAudio(
    const std::filesystem::path& archive,
    const media::Mp4AudioReaderConfig& bounds,
    int64_t video_duration_ns);
} // namespace hm::program
