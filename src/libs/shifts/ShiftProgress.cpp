#include "hstream/src/libs/shifts/ShiftProgress.h"

#include <poll.h>
#include <unistd.h>

#include <limits>

namespace hm::shifts {
namespace {
constexpr std::string_view kRecord = "HSTREAM_SHIFTS stage=";
constexpr std::string_view kRefusalRecord = "HSTREAM_SHIFTS refused=";
constexpr size_t kMaximumStageCharacters = 32, kMaximumRefusalCharacters = 64;

// The text up to the next blank or the text's end, taken off the front.
std::string_view Word(std::string_view* text) {
  const std::string_view word = text->substr(0, text->find(' '));
  text->remove_prefix(word.size());
  return word;
}

// Takes ` NAME=` off the front. False, and nothing taken, where the text does not begin with it.
bool Field(std::string_view* text, std::string_view name) {
  const std::string field = " " + std::string(name) + "=";
  if (text->substr(0, field.size()) != field)
    return false;
  text->remove_prefix(field.size());
  return true;
}

// A number as the writer writes one: digits, with no zero before another digit, and no more than `most`.
std::optional<uint64_t> Number(std::string_view word, uint64_t most) {
  if (word.empty() || (word.size() > 1 && word[0] == '0'))
    return std::nullopt;
  uint64_t number = 0;
  for (const char digit : word) {
    if (digit < '0' || digit > '9')
      return std::nullopt;
    const uint64_t value = static_cast<uint64_t>(digit - '0');
    if (number > (most - value) / 10)
      return std::nullopt;
    number = number * 10 + value;
  }
  return number;
}
} // namespace

bool IsProgressStage(std::string_view word) {
  // The first is a small letter: of the characters below, the ones that are not below `a`.
  if (word.empty() || word.size() > kMaximumStageCharacters || word[0] < 'a')
    return false;
  for (const char character : word)
    if (!(character >= 'a' && character <= 'z') && !(character >= '0' && character <= '9') && character != '_' &&
        character != '-')
      return false;
  return true;
}

std::string FormatProgressLine(const ProgressLine& line) {
  std::string text = std::string(kRecord) + line.stage;
  if (line.player)
    text += " player=" + line.player->side + ":" + line.player->number;
  text += " done=" + std::to_string(line.done) + " total=" + std::to_string(line.total);
  if (line.seconds)
    text += " seconds=" + std::to_string(*line.seconds);
  return text;
}

std::optional<ProgressLine> ParseProgressLine(std::string_view text) {
  if (!text.empty() && text.back() == '\n')
    text.remove_suffix(1);
  if (text.substr(0, kRecord.size()) != kRecord)
    return std::nullopt;
  text.remove_prefix(kRecord.size());
  ProgressLine line;
  line.stage = std::string(Word(&text));
  if (!IsProgressStage(line.stage))
    return std::nullopt;
  if (Field(&text, "player")) {
    line.player = ParsePlayerKey(Word(&text));
    if (!line.player)
      return std::nullopt;
  }
  // A field that is not there leaves an empty word to read, which is no number.
  Field(&text, "done");
  const auto done = Number(Word(&text), std::numeric_limits<uint64_t>::max());
  Field(&text, "total");
  const auto total = Number(Word(&text), std::numeric_limits<uint64_t>::max());
  if (!done || !total)
    return std::nullopt;
  line.done = *done;
  line.total = *total;
  if (Field(&text, "seconds")) {
    const auto seconds = Number(Word(&text), static_cast<uint64_t>(std::numeric_limits<int64_t>::max()));
    if (!seconds)
      return std::nullopt;
    line.seconds = static_cast<int64_t>(*seconds);
  }
  if (!text.empty())
    return std::nullopt;
  return line;
}

namespace {
// Whether a text is a refusal's word as its line spells one.
bool IsRefusalWord(std::string_view word) {
  if (word.empty() || word.size() > kMaximumRefusalCharacters || word[0] < 'a' || word[0] > 'z')
    return false;
  for (const char character : word)
    if (!(character >= 'a' && character <= 'z') && !(character >= '0' && character <= '9') && character != '-')
      return false;
  return true;
}
} // namespace

std::string FormatRefusalLine(const RefusalLine& line) {
  std::string text = std::string(kRefusalRecord) + line.word;
  if (line.player)
    text += " player=" + line.player->side + ":" + line.player->number;
  return text;
}

std::optional<RefusalLine> ParseRefusalLine(std::string_view text) {
  if (!text.empty() && text.back() == '\n')
    text.remove_suffix(1);
  if (text.substr(0, kRefusalRecord.size()) != kRefusalRecord)
    return std::nullopt;
  text.remove_prefix(kRefusalRecord.size());
  RefusalLine line;
  line.word = std::string(Word(&text));
  if (!IsRefusalWord(line.word))
    return std::nullopt;
  if (Field(&text, "player")) {
    line.player = ParsePlayerKey(Word(&text));
    if (!line.player)
      return std::nullopt;
  }
  if (!text.empty())
    return std::nullopt;
  return line;
}

ToolLine ParseToolLine(std::string_view text) {
  ToolLine line;
  line.progress = ParseProgressLine(text);
  if (!line.progress)
    line.refusal = ParseRefusalLine(text);
  return line;
}

StageTeller::StageTeller(std::string stage, std::function<void(const std::string& line)> said, Clock now)
    : stage_(std::move(stage)),
      said_(std::move(said)),
      now_(now ? std::move(now) : Clock([] { return std::chrono::steady_clock::now(); })) {}

void StageTeller::Told(uint64_t done, uint64_t total, bool through) {
  if (through_)
    return;
  const auto now = now_();
  if (begun_ && !through && now - last_ < kProgressInterval)
    return;
  begun_ = true;
  through_ = through;
  last_ = now;
  ProgressLine line;
  line.stage = stage_;
  line.done = done;
  line.total = total;
  said_(FormatProgressLine(line));
}

ProgressOutput ProgressToStream(std::ostream& stream, int descriptor) {
  ProgressOutput output;
  output.tell = [&stream](const std::string& line) { stream << line << std::flush; };
  output.repeat = [descriptor](const std::string& line) {
    // The output answers when it has room for a line, and when it is gone: a write to an output
    // that is gone fails at once, and the cut goes on.
    struct pollfd out {};
    out.fd = descriptor;
    out.events = POLLOUT;
    if (::poll(&out, 1, 0) == 1 && ::write(descriptor, line.data(), line.size()) < 0) {
    }
  };
  return output;
}

ProgressOutput ProgressToCallback(std::function<void(const std::string& line)> said) {
  ProgressOutput output;
  output.tell = said;
  output.repeat = std::move(said);
  return output;
}

} // namespace hm::shifts
