#include "hstream/src/libs/program/ProgramReferenceAudio.h"

#include <chrono>

namespace hm::program {
absl::Status CheckProgramReferenceAudio(
    const std::filesystem::path& archive,
    const media::Mp4AudioReaderConfig& bounds,
    int64_t video_duration_ns) {
  auto reader = media::Mp4AudioReader::Create(bounds);
  if (!reader.ok())
    return reader.status();
  if (auto status = (*reader)->Open(archive); !status.ok())
    return status;
  const auto format = (*reader)->format();
  if (format.rate != 48000 || format.channels != 2)
    return absl::DataLossError("Expected a 48 kHz stereo AAC-LC Program archive");
  if (auto status = (*reader)->Seek(0); !status.ok())
    return status;
  int64_t end_sample = 0;
  for (;;) {
    auto frame = (*reader)->Read();
    if (!frame.ok())
      return frame.status();
    if (!*frame)
      break;
    if ((*frame)->sample != end_sample)
      return absl::DataLossError("Program archive AAC sample timestamps are discontinuous");
    end_sample += (*frame)->samples();
  }
  // Split the duration before conversion to keep even long recordings inside int64.
  const auto duration = std::chrono::nanoseconds(video_duration_ns);
  const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(duration);
  const auto remainder = duration - seconds;
  const auto expected = seconds.count() * format.rate + (remainder.count() * format.rate + 500000000) / 1000000000;
  if (end_sample == 0 || std::abs(end_sample - expected) > 1024)
    return absl::DataLossError("Program archive AAC and video durations differ by more than one AAC frame");
  return absl::OkStatus();
}
} // namespace hm::program
