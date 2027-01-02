#include "hstream/src/libs/shifts/NumberReader.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <utility>

#include "hstream/src/libs/assets/AssetManager.h"
#include "hstream/src/libs/onnx/OnnxSession.h"
#include "hstream/src/libs/shifts/ShiftRefusal.h"

// This file is compiled without fused multiply-add (-ffp-contract=off): the band's edges and the resize's
// coefficients are single IEEE operations, as the Python that made the reference results runs them.
namespace hm::shifts {
namespace {

constexpr double kFarthestPixel = 1000000.0;
// Pillow's fixed point for eight-bit pictures: a weight of 1 is 2^22.
constexpr int kPrecisionBits = 22;
constexpr int kEndToken = 0;
constexpr int kFirstDigitToken = 1;
constexpr int kLastDigitToken = 10;
constexpr size_t kInputValues = 3 * static_cast<size_t>(kReaderHeight) * kReaderWidth;
constexpr size_t kOutputValues = static_cast<size_t>(kReaderPositions) * kReaderTokens;
constexpr char kInputName[] = "image";
constexpr char kOutputName[] = "logits";

constexpr char kReleasedFile[] = "shift-number-reader-parseq-d7ecb708ab84f93b.onnx";
constexpr char kReleasedDigest[] = "d7ecb708ab84f93b7c1227517b1aa15c9b7cfd153b4f01b24a50ea5e1548c62c";
constexpr char kRelease[] = "https://github.com/cjolivier01/HockeyMONStream/releases/download/pretrained-assets-v1/";
constexpr char kOverrideVariable[] = "HSTREAM_SHIFT_READER_ONNX";

bool HasPixels(const RgbView& picture) {
  return picture.data != nullptr && picture.width > 0 && picture.height > 0;
}

ptrdiff_t RowBytes(const RgbView& picture) {
  return picture.stride != 0 ? picture.stride : static_cast<ptrdiff_t>(picture.width) * 3;
}

// Pillow's bicubic_filter with a = -0.5.
double Cubic(double x) {
  if (x < 0.0)
    x = -x;
  if (x < 1.0)
    return ((1.5 * x - 2.5) * x) * x + 1.0;
  if (x < 2.0)
    return (((x - 5.0) * x + 8.0) * x - 4.0) * -0.5;
  return 0.0;
}

// Pillow's clip8: the shift rounds down, also below zero.
uint8_t Clip8(int32_t sum) {
  return static_cast<uint8_t>(std::clamp(sum >> kPrecisionBits, 0, 255));
}

bool IsDigit(int token) {
  return token >= kFirstDigitToken && token <= kLastDigitToken;
}

char DigitOf(int token) {
  return static_cast<char>('0' + (token - kFirstDigitToken));
}

// A picture of 128 x 32 as three planes: red, green, blue, each row by row from the top.
void ScalePlanes(const uint8_t* rows, ptrdiff_t row_bytes, float* planes) {
  static const std::array<float, 256> scaled = [] {
    std::array<float, 256> table{};
    for (int byte = 0; byte < 256; ++byte)
      table[byte] = ReaderScale(static_cast<uint8_t>(byte));
    return table;
  }();
  const size_t plane = static_cast<size_t>(kReaderHeight) * kReaderWidth;
  for (int y = 0; y < kReaderHeight; ++y) {
    const uint8_t* row = rows + y * row_bytes;
    float* written = planes + static_cast<size_t>(y) * kReaderWidth;
    for (int x = 0; x < kReaderWidth; ++x) {
      written[x] = scaled[row[x * 3]];
      written[plane + x] = scaled[row[x * 3 + 1]];
      written[2 * plane + x] = scaled[row[x * 3 + 2]];
    }
  }
}

class SessionReader final : public NumberReader {
 public:
  SessionReader(std::unique_ptr<hm::onnx::Session> session, int batch)
      : session_(std::move(session)), batch_(static_cast<size_t>(batch)) {}

  absl::StatusOr<std::vector<NumberRead>> Read(
      const std::vector<RgbCrop>& crops,
      const std::function<bool()>& cancelled) override {
    for (size_t index = 0; index < crops.size(); ++index) {
      const RgbCrop& crop = crops[index];
      const bool sized = crop.width > 0 && crop.height > 0 && crop.width <= kMaximumReaderCropSide &&
          crop.height <= kMaximumReaderCropSide;
      if (!sized || crop.rgb.size() != static_cast<size_t>(crop.width) * crop.height * 3) {
        return absl::InvalidArgumentError(
            "Crop " + std::to_string(index) + " for the number reader is " + std::to_string(crop.width) + " x " +
            std::to_string(crop.height) + " with " + std::to_string(crop.rgb.size()) + " bytes");
      }
    }
    std::vector<NumberRead> reads;
    reads.reserve(crops.size());
    std::vector<float> input(std::min(batch_, crops.size()) * kInputValues);
    for (size_t first = 0; first < crops.size(); first += batch_) {
      if (cancelled && cancelled())
        return absl::CancelledError("The number reader was stopped");
      const size_t count = std::min(batch_, crops.size() - first);
      for (size_t index = 0; index < count; ++index) {
        // A crop that passed the look above resizes to 128 x 32.
        const RgbCrop resized = ResizeForReader(crops[first + index].view());
        ScalePlanes(resized.rgb.data(), static_cast<ptrdiff_t>(kReaderWidth) * 3, input.data() + index * kInputValues);
      }
      auto outputs = session_->RunFloat(
          kInputName,
          {static_cast<int64_t>(count), 3, kReaderHeight, kReaderWidth},
          input.data(),
          count * kInputValues,
          cancelled);
      if (!outputs.ok())
        return outputs.status();
      // The session has checked the answer against the model's contract but for how many crops it is for.
      const hm::onnx::Tensor& answer = outputs->front();
      const auto values = answer.float_data();
      if (!values.ok() || answer.shape().front() != static_cast<int64_t>(count)) {
        return absl::InternalError(
            "The number reader's model answered for another number of crops than the " + std::to_string(count) +
            " it was given");
      }
      for (size_t index = 0; index < count; ++index)
        reads.push_back(DecodeRead(*values + index * kOutputValues));
    }
    return reads;
  }

 private:
  std::unique_ptr<hm::onnx::Session> session_;
  size_t batch_;
};

} // namespace

std::optional<PixelRect> BandRectangle(const PictureBox& box, const BandFractions& band) {
  const double left = std::floor(box.left + band.x0 * box.width);
  const double top = std::floor(box.top + band.y0 * box.height);
  const double right = std::ceil(box.left + band.x1 * box.width);
  const double bottom = std::ceil(box.top + band.y1 * box.height);
  for (const double edge : {left, top, right, bottom}) {
    // Written so that a number that is not one fails it too.
    if (!(std::abs(edge) <= kFarthestPixel))
      return std::nullopt;
  }
  if (right <= left || bottom <= top)
    return std::nullopt;
  return PixelRect{static_cast<int>(left), static_cast<int>(top), static_cast<int>(right), static_cast<int>(bottom)};
}

std::optional<RgbCrop> CutRectangle(const RgbView& picture, const PixelRect& rectangle) {
  if (!HasPixels(picture))
    return std::nullopt;
  const int64_t width = static_cast<int64_t>(rectangle.right) - rectangle.left;
  const int64_t height = static_cast<int64_t>(rectangle.bottom) - rectangle.top;
  if (width > kMaximumReaderCropSide || height > kMaximumReaderCropSide)
    return std::nullopt;
  // The part inside the picture. A rectangle without pixels has none either.
  const int left = std::max(rectangle.left, 0);
  const int top = std::max(rectangle.top, 0);
  const int right = std::min(rectangle.right, picture.width);
  const int bottom = std::min(rectangle.bottom, picture.height);
  if (right <= left || bottom <= top)
    return std::nullopt;
  RgbCrop crop;
  crop.width = static_cast<int>(width);
  crop.height = static_cast<int>(height);
  crop.rgb.assign(static_cast<size_t>(width) * height * 3, 0);
  const ptrdiff_t row_bytes = RowBytes(picture);
  for (int y = top; y < bottom; ++y) {
    std::memcpy(
        crop.rgb.data() + (static_cast<size_t>(y - rectangle.top) * width + (left - rectangle.left)) * 3,
        picture.data + y * row_bytes + static_cast<ptrdiff_t>(left) * 3,
        static_cast<size_t>(right - left) * 3);
  }
  return crop;
}

ResampleAxis ResampleCoefficients(int in_size, int out_size) {
  ResampleAxis axis;
  if (in_size < 1 || out_size < 1)
    return axis;
  // Pillow's precompute_coeffs and normalize_coeffs_8bpc for the whole axis.
  const double scale = static_cast<double>(in_size) / out_size;
  const double filter_scale = scale < 1.0 ? 1.0 : scale;
  const double support = 2.0 * filter_scale;
  const double inverse = 1.0 / filter_scale;
  axis.first.reserve(out_size);
  axis.count.reserve(out_size);
  std::vector<double> weights;
  for (int position = 0; position < out_size; ++position) {
    const double center = (position + 0.5) * scale;
    int begin = static_cast<int>(center - support + 0.5);
    if (begin < 0)
      begin = 0;
    int end = static_cast<int>(center + support + 0.5);
    if (end > in_size)
      end = in_size;
    const int count = end - begin;
    weights.assign(count, 0.0);
    double total = 0.0;
    for (int tap = 0; tap < count; ++tap) {
      weights[tap] = Cubic((tap + begin - center + 0.5) * inverse);
      total += weights[tap];
    }
    for (int tap = 0; tap < count; ++tap) {
      const double weight = total != 0.0 ? weights[tap] / total : weights[tap];
      axis.taps.push_back(
          weight < 0 ? static_cast<int32_t>(-0.5 + weight * (1 << kPrecisionBits))
                     : static_cast<int32_t>(0.5 + weight * (1 << kPrecisionBits)));
    }
    axis.first.push_back(begin);
    axis.count.push_back(count);
  }
  return axis;
}

RgbCrop ResampleHorizontal(const RgbView& picture, int out_width) {
  RgbCrop out;
  if (!HasPixels(picture) || out_width < 1)
    return out;
  const ResampleAxis axis = ResampleCoefficients(picture.width, out_width);
  out.width = out_width;
  out.height = picture.height;
  out.rgb.resize(static_cast<size_t>(out_width) * picture.height * 3);
  const ptrdiff_t row_bytes = RowBytes(picture);
  uint8_t* written = out.rgb.data();
  for (int y = 0; y < picture.height; ++y) {
    const uint8_t* row = picture.data + y * row_bytes;
    const int32_t* taps = axis.taps.data();
    for (int position = 0; position < out_width; ++position) {
      const uint8_t* read = row + static_cast<ptrdiff_t>(axis.first[position]) * 3;
      const int count = axis.count[position];
      for (int channel = 0; channel < 3; ++channel) {
        int32_t sum = 1 << (kPrecisionBits - 1);
        for (int tap = 0; tap < count; ++tap)
          sum += read[tap * 3 + channel] * taps[tap];
        *written++ = Clip8(sum);
      }
      taps += count;
    }
  }
  return out;
}

RgbCrop ResampleVertical(const RgbView& picture, int out_height) {
  RgbCrop out;
  if (!HasPixels(picture) || out_height < 1)
    return out;
  const ResampleAxis axis = ResampleCoefficients(picture.height, out_height);
  out.width = picture.width;
  out.height = out_height;
  const size_t row_values = static_cast<size_t>(picture.width) * 3;
  out.rgb.resize(row_values * out_height);
  const ptrdiff_t row_bytes = RowBytes(picture);
  std::vector<int32_t> sums(row_values);
  const int32_t* taps = axis.taps.data();
  for (int position = 0; position < out_height; ++position) {
    std::fill(sums.begin(), sums.end(), 1 << (kPrecisionBits - 1));
    const int count = axis.count[position];
    for (int tap = 0; tap < count; ++tap) {
      const uint8_t* row = picture.data + (axis.first[position] + tap) * row_bytes;
      const int32_t weight = taps[tap];
      for (size_t value = 0; value < row_values; ++value)
        sums[value] += row[value] * weight;
    }
    uint8_t* written = out.rgb.data() + row_values * position;
    for (size_t value = 0; value < row_values; ++value)
      written[value] = Clip8(sums[value]);
    taps += count;
  }
  return out;
}

bool VerticalPassFirst(int width, int height) {
  return height - kReaderHeight > 0 && height - kReaderHeight > (width - kReaderWidth) * 2;
}

RgbCrop ResizeForReader(const RgbView& picture) {
  if (picture.width > kMaximumReaderCropSide || picture.height > kMaximumReaderCropSide)
    return {};
  // A pass along an axis that already has its size gives back the bytes it was given, so both passes always
  // run and only their order is chosen.
  if (VerticalPassFirst(picture.width, picture.height))
    return ResampleHorizontal(ResampleVertical(picture, kReaderHeight).view(), kReaderWidth);
  return ResampleVertical(ResampleHorizontal(picture, kReaderWidth).view(), kReaderHeight);
}

float ReaderScale(uint8_t byte) {
  // The quotient is rounded before the subtraction: 127 and 128 are not mirror images.
  return static_cast<float>(byte) / 127.5F - 1.0F;
}

bool ScaleForReader(const RgbView& resized, float* planes) {
  if (resized.data == nullptr || resized.width != kReaderWidth || resized.height != kReaderHeight)
    return false;
  ScalePlanes(resized.data, RowBytes(resized), planes);
  return true;
}

NumberRead DecodeRead(const float* logits) {
  NumberRead read;
  for (size_t value = 0; value < kOutputValues; ++value) {
    if (!std::isfinite(logits[value])) {
      read.logits[0] = read.logits[1] = std::numeric_limits<float>::quiet_NaN();
      read.finite = false;
      return read;
    }
  }
  int token[kReaderPositions];
  double probability[kReaderPositions];
  for (int position = 0; position < kReaderPositions; ++position) {
    const float* row = logits + static_cast<size_t>(position) * kReaderTokens;
    // The largest value; the lowest token where several are equal.
    int best = 0;
    for (int candidate = 1; candidate < kReaderTokens; ++candidate) {
      if (row[candidate] > row[best])
        best = candidate;
    }
    // The largest is taken off first, so nothing overflows and the chosen token's own term is exactly 1.
    double total = 0.0;
    for (int candidate = 0; candidate < kReaderTokens; ++candidate)
      total += std::exp(static_cast<double>(row[candidate]) - static_cast<double>(row[best]));
    token[position] = best;
    probability[position] = 1.0 / total;
    if (position < 2)
      read.logits[position] = row[best];
  }
  if (IsDigit(token[0]) && token[1] == kEndToken) {
    read.text.assign(1, DigitOf(token[0]));
    read.confidence = static_cast<float>(probability[0] * probability[1]);
  } else if (IsDigit(token[0]) && IsDigit(token[1]) && token[2] == kEndToken) {
    read.text = {DigitOf(token[0]), DigitOf(token[1])};
    read.confidence = static_cast<float>(probability[0] * probability[1] * probability[2]);
  }
  return read;
}

const ReaderModelSource& ReleasedReaderModel() {
  static const ReaderModelSource source{
      kReleasedFile, std::string(kRelease) + kReleasedFile, kReleasedDigest, kOverrideVariable};
  return source;
}

absl::StatusOr<ReaderModel> LocateReaderModel(
    const ReaderModelSource& source,
    const std::function<bool()>& cancelled,
    const ReaderModelFetched& fetched) {
  ReaderModel model;
  const char* named = source.override_variable.empty() ? nullptr : std::getenv(source.override_variable.c_str());
  if (named != nullptr && *named != '\0') {
    model.path = named;
    model.overridden = true;
  } else {
    const char* home = std::getenv("HOME");
    if (home == nullptr || *home == '\0')
      return absl::NotFoundError("HOME is unavailable for the number reader's model cache");
    hm::assets::AssetSpec spec;
    spec.name = "Shift number reader";
    spec.url = source.url;
    spec.sha256 = source.sha256;
    spec.target = std::filesystem::path(home) / ".hstream/models" / source.file_name;
    spec.on_demand = true;
    hm::assets::FetchTold told;
    if (fetched)
      told = [&fetched](const hm::assets::FetchProgress& progress) {
        fetched({progress.received, progress.total, progress.complete});
      };
    const auto verified = hm::assets::AssetManager::EnsureCacheAsset(spec, {}, cancelled, told);
    if (!verified.ok())
      return verified.status();
    model.path = verified->target;
  }
  // Whichever file it is, its hash is of the bytes as they are just before they are loaded.
  const auto digest = hm::assets::AssetManager::Sha256(model.path, cancelled);
  if (!digest.ok()) {
    if (model.overridden && absl::IsNotFound(digest.status())) {
      return absl::NotFoundError(
          source.override_variable + " names a file that cannot be read: " + model.path.string());
    }
    return digest.status();
  }
  model.sha256 = *digest;
  if (!model.overridden && model.sha256 != source.sha256)
    return absl::DataLossError("The number reader's model changed while it was being opened: " + model.path.string());
  return model;
}

absl::StatusOr<OpenedNumberReader> OpenNumberReader(
    const NumberReaderOptions& options,
    const std::function<bool()>& cancelled,
    const ReaderModelSource& source,
    const ReaderModelFetched& fetched) {
  if (options.threads < 1)
    return absl::InvalidArgumentError(
        "The number reader needs at least one thread, not " + std::to_string(options.threads));
  if (options.batch < 1 || options.batch > kMaximumReaderBatch) {
    return absl::InvalidArgumentError(
        "The number reader's batch is 1 to " + std::to_string(kMaximumReaderBatch) + ", not " +
        std::to_string(options.batch));
  }
  // A model that cannot be had is something this computer lacks, whichever step says so: the fetch, the
  // file's hash, or the runtime that is handed a file it makes no reader of. A stop is none of that.
  const auto not_had = [](const absl::Status& status) {
    return absl::IsCancelled(status) ? status : Refused(Refusal::kNoModel, status);
  };
  auto model = LocateReaderModel(source, cancelled, fetched);
  if (!model.ok())
    return not_had(model.status());
  // The CPU on every build: one provider that every host has, so that a read means the same everywhere.
  auto session = hm::onnx::Session::Create(
      model->path.string(),
      {{kInputName, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, {-1, 3, kReaderHeight, kReaderWidth}}},
      {{kOutputName, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, {-1, kReaderPositions, kReaderTokens}}},
      true,
      hm::onnx::ExecutionProvider::kCpu,
      {},
      {},
      options.threads);
  if (!session.ok())
    return not_had(session.status());
  OpenedNumberReader opened;
  opened.reader = std::make_unique<SessionReader>(std::move(*session), options.batch);
  opened.model = std::move(*model);
  return opened;
}

} // namespace hm::shifts
