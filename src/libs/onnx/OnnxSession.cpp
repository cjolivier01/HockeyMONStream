#include "hstream/src/libs/onnx/OnnxSession.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <sstream>
#include <thread>
#include <utility>

#include <sched.h>

namespace hm::onnx {
namespace {

int cpu_inference_thread_count() {
  cpu_set_t available_cpus;
  CPU_ZERO(&available_cpus);
  // Respect taskset/container affinity, as nproc does, and reserve one logical
  // CPU for the UI and pipeline. A single-CPU process still needs one worker.
  const unsigned int available = sched_getaffinity(0, sizeof(available_cpus), &available_cpus) == 0
      ? CPU_COUNT(&available_cpus)
      : std::thread::hardware_concurrency();
  return available > 1 ? static_cast<int>(available - 1) : 1;
}

// ONNX Runtime 1.30 and later hold an event client that sends what a process loads and runs, and on what, to
// Microsoft's collector, and keeps a store in the home for it (docs/user-storage.md). With this variable at 1
// the runtime never makes the client. It reads the variable once, when the process makes its first
// environment. Its own DisableTelemetryEvents() is too late and too little: the client is made with the
// environment, and a probe that made the call right after still asked for the collector.
constexpr char kRuntimeTelemetrySwitch[] = "ORT_DISABLE_TELEMETRY";

// True when the variable reads 1 on return. It is written only where it does not already: the C library does
// not promise that a setenv() is safe against a getenv() on another thread.
bool switch_runtime_telemetry_off() {
  const char* const value = std::getenv(kRuntimeTelemetrySwitch);
  return (value != nullptr && std::strcmp(value, "1") == 0) || ::setenv(kRuntimeTelemetrySwitch, "1", 1) == 0;
}

// Written when this library is loaded: for a program that links it that is before main(), where a process
// normally has one thread, and the children the program starts from then on inherit the switch, whichever
// copy of the runtime a child loads. A value in the environment that would keep the client on is replaced.
[[maybe_unused]] const bool runtime_telemetry_off_at_load = switch_runtime_telemetry_off();

Ort::Env& environment() {
  // Keep this one environment for the process lifetime. CUDA is loaded lazily
  // after Env construction, so its static destructors can run before Env's.
  // Releasing Env at exit then calls provider Shutdown on already-freed state
  // (observed with ORT 1.30). Sessions and tensors still release normally.
  static Ort::Env* const env = [] {
    // Looked at again here, where the runtime reads it: a caller can have changed the variable since this
    // library was loaded. No environment is made without the switch.
    if (!switch_runtime_telemetry_off())
      throw Ort::Exception(std::string("ONNX Runtime's telemetry could not be switched off"), ORT_FAIL);
    return new Ort::Env(ORT_LOGGING_LEVEL_WARNING, "hstream");
  }();
  return *env;
}

Ort::SessionOptions session_options(
    bool use_cpu_memory_arena = true,
    ExecutionProvider provider = ExecutionProvider::kCpu,
    const std::string& profile_prefix = {},
    int cpu_threads = 0) {
  Ort::SessionOptions options;
  // Request deterministic GPU kernels where supported; this does not guarantee
  // bitwise parity across providers, precision modes, or hardware.
  options.SetDeterministicCompute(true);
  options.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
  if (!use_cpu_memory_arena)
    options.DisableCpuMemArena();
  // CUDA only needs bounded CPU support work. CPU inference, including an OOM
  // fallback, parallelizes kernels with the threads its caller named, or with
  // nproc - 1 threads (at least one) where the caller named none.
  int threads = 1;
  if (provider == ExecutionProvider::kCpu)
    threads = cpu_threads > 0 ? cpu_threads : cpu_inference_thread_count();
  options.SetIntraOpNumThreads(threads);
  if (provider == ExecutionProvider::kCpu)
    std::clog << "ONNX CPU inference threads=" << threads << '\n';
  // Keep graph nodes sequential to avoid overlapping large activation buffers.
  options.SetInterOpNumThreads(1);
  if (provider == ExecutionProvider::kCuda) {
    OrtCUDAProviderOptionsV2* raw_cuda = nullptr;
    Ort::ThrowOnError(Ort::GetApi().CreateCUDAProviderOptions(&raw_cuda));
    const auto release = [](OrtCUDAProviderOptionsV2* value) { Ort::GetApi().ReleaseCUDAProviderOptions(value); };
    std::unique_ptr<OrtCUDAProviderOptionsV2, decltype(release)> cuda(raw_cuda, release);
    // Device zero respects CUDA_VISIBLE_DEVICES. Avoid exhaustive cuDNN search
    // and power-of-two arena growth for full-resolution calibration images.
    const char* keys[] = {
        "device_id", "cudnn_conv_algo_search", "arena_extend_strategy", "cudnn_conv_use_max_workspace"};
    const char* values[] = {"0", "HEURISTIC", "kSameAsRequested", "0"};
    Ort::ThrowOnError(Ort::GetApi().UpdateCUDAProviderOptions(cuda.get(), keys, values, 4));
    options.AppendExecutionProvider_CUDA_V2(*cuda);
  }
  if (!profile_prefix.empty())
    options.EnableProfiling(profile_prefix.c_str());
  return options;
}

std::string shape_string(const std::vector<int64_t>& shape) {
  std::ostringstream out;
  out << '[';
  for (size_t i = 0; i < shape.size(); ++i) {
    if (i != 0)
      out << ',';
    out << shape[i];
  }
  return out.str() + ']';
}

absl::Status ort_error(const std::string& operation, const Ort::Exception& error) {
  return absl::InternalError(operation + ": " + error.what());
}

class RunCancellationMonitor {
 public:
  RunCancellationMonitor(Ort::RunOptions* options, std::function<bool()> is_cancelled)
      : options_(options), is_cancelled_(std::move(is_cancelled)) {
    if (!options_ || !is_cancelled_) {
      return;
    }
    thread_ = std::thread([this] {
      while (!finished_.load(std::memory_order_acquire)) {
        if (is_cancelled_()) {
          try {
            options_->SetTerminate();
          } catch (const Ort::Exception&) {
          }
          return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
    });
  }

  ~RunCancellationMonitor() {
    finished_.store(true, std::memory_order_release);
    if (thread_.joinable()) {
      thread_.join();
    }
  }

  RunCancellationMonitor(const RunCancellationMonitor&) = delete;
  RunCancellationMonitor& operator=(const RunCancellationMonitor&) = delete;

 private:
  Ort::RunOptions* options_{nullptr};
  std::function<bool()> is_cancelled_;
  std::atomic<bool> finished_{false};
  std::thread thread_;
};

} // namespace

absl::StatusOr<size_t> checked_element_count(const std::vector<int64_t>& dimensions) {
  size_t count = 1;
  for (int64_t dimension : dimensions) {
    if (dimension < 0) {
      return absl::InvalidArgumentError("Concrete tensor dimensions must not be negative: " + shape_string(dimensions));
    }
    if (dimension == 0)
      return 0;
    const auto value = static_cast<size_t>(dimension);
    if (value > std::numeric_limits<size_t>::max() / count) {
      return absl::OutOfRangeError("Tensor element count overflows size_t: " + shape_string(dimensions));
    }
    count *= value;
  }
  return count;
}

absl::Status validate_shape(const std::vector<int64_t>& actual, const std::vector<int64_t>& expected) {
  if (actual.size() != expected.size()) {
    return absl::InvalidArgumentError(
        "Tensor rank mismatch: got " + shape_string(actual) + ", expected " + shape_string(expected));
  }
  for (size_t i = 0; i < actual.size(); ++i) {
    if (actual[i] < 0 || (expected[i] >= 0 && actual[i] != expected[i])) {
      return absl::InvalidArgumentError(
          "Tensor shape mismatch: got " + shape_string(actual) + ", expected " + shape_string(expected));
    }
  }
  return absl::OkStatus();
}

Tensor::Tensor(Ort::Value value) : value_(std::move(value)) {}

ONNXTensorElementDataType Tensor::type() const {
  return value_.GetTensorTypeAndShapeInfo().GetElementType();
}

std::vector<int64_t> Tensor::shape() const {
  return value_.GetTensorTypeAndShapeInfo().GetShape();
}

absl::StatusOr<const float*> Tensor::float_data() const {
  if (type() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT) {
    return absl::FailedPreconditionError("Tensor does not contain float32 data");
  }
  return value_.GetTensorData<float>();
}

absl::StatusOr<const int64_t*> Tensor::int64_data() const {
  if (type() != ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64) {
    return absl::FailedPreconditionError("Tensor does not contain int64 data");
  }
  return value_.GetTensorData<int64_t>();
}

absl::StatusOr<size_t> Tensor::element_count() const {
  return checked_element_count(shape());
}

Session::Session(
    std::unique_ptr<Ort::Session> session,
    std::vector<TensorContract> inputs,
    std::vector<TensorContract> outputs)
    : session_(std::move(session)), inputs_(std::move(inputs)), outputs_(std::move(outputs)) {}

absl::StatusOr<std::unique_ptr<Session>> Session::Create(
    const std::string& model_path,
    std::vector<TensorContract> inputs,
    std::vector<TensorContract> outputs,
    bool use_cpu_memory_arena,
    ExecutionProvider provider,
    const std::string& profile_prefix,
    const CpuFallbackOptions& cpu_fallback,
    int cpu_threads) {
  if (cpu_threads < 0)
    return absl::InvalidArgumentError("ONNX CPU thread count must not be negative: " + std::to_string(cpu_threads));
  // Use the CPU graph when the build has no provider for the requested GPU.
  // This happens before any session allocation or memory fallback callback.
  if (InitialExecutionProvider(provider) != provider) {
    const std::string& model = cpu_fallback.model_path.empty() ? model_path : cpu_fallback.model_path;
    std::clog << "HSTREAM_ONNX_FALLBACK provider=cpu reason=no-amd-provider model=" << model << '\n';
    return Create(
        model, std::move(inputs), std::move(outputs), false, ExecutionProvider::kCpu, profile_prefix, {}, cpu_threads);
  }
  try {
    // CUDA provider registration uses ORT's default logger. Construct the
    // process environment before configuring providers, including the first
    // session in calibration (which need not have loaded a CPU model first).
    auto& env = environment();
    auto options = session_options(use_cpu_memory_arena, provider, profile_prefix, cpu_threads);
    auto session = std::make_unique<Ort::Session>(env, model_path.c_str(), options);
    auto result = std::unique_ptr<Session>(new Session(std::move(session), std::move(inputs), std::move(outputs)));
    auto status = result->ValidateModelContract();
    if (!status.ok())
      return status;
    result->provider_ = provider;
    result->use_cpu_memory_arena_ = use_cpu_memory_arena;
    result->cpu_threads_ = cpu_threads;
    if (provider == ExecutionProvider::kCuda)
      result->cpu_fallback_ = cpu_fallback;
    return result;
  } catch (const Ort::Exception& error) {
    if (!cpu_fallback.model_path.empty() && IsCudaOutOfMemory(error.what(), provider, use_cpu_memory_arena)) {
      // The failed CUDA constructor has unwound before allocating the CPU session.
      std::clog << "HSTREAM_ONNX_FALLBACK provider=cpu reason=cuda-out-of-memory model=" << cpu_fallback.model_path
                << '\n';
      if (cpu_fallback.on_fallback)
        cpu_fallback.on_fallback();
      return Create(cpu_fallback.model_path, inputs, outputs, false, ExecutionProvider::kCpu, {}, {}, cpu_threads);
    }
    return ort_error(
        "Failed to load ONNX model " + model_path + " with " + ExecutionProviderName(provider) +
            (provider == ExecutionProvider::kCuda
                 ? ". Check CUDA/cuDNN availability or explicitly set stitching.control_point_execution_provider=cpu"
                 : ""),
        error);
  }
}

absl::Status Session::FallBackToCpu() {
  const CpuFallbackOptions fallback = std::move(cpu_fallback_);
  cpu_fallback_ = {};
  // Destroy the CUDA arena before CPU model loading or retrying the input.
  session_.reset();
  std::clog << "HSTREAM_ONNX_FALLBACK provider=cpu reason=cuda-out-of-memory model=" << fallback.model_path << '\n';
  if (fallback.on_fallback)
    fallback.on_fallback();
  auto cpu = Create(fallback.model_path, inputs_, outputs_, false, ExecutionProvider::kCpu, {}, {}, cpu_threads_);
  if (!cpu.ok()) {
    fallback_failure_ = cpu.status();
    return fallback_failure_;
  }
  session_ = std::move((*cpu)->session_);
  provider_ = ExecutionProvider::kCpu;
  use_cpu_memory_arena_ = false;
  return absl::OkStatus();
}

absl::StatusOr<std::unique_ptr<Session>> Session::CreateFromBytes(
    const void* bytes,
    size_t byte_count,
    std::vector<TensorContract> inputs,
    std::vector<TensorContract> outputs) {
  if (bytes == nullptr || byte_count == 0) {
    return absl::InvalidArgumentError("ONNX model bytes must not be empty");
  }
  try {
    auto& env = environment();
    auto options = session_options();
    auto session = std::make_unique<Ort::Session>(env, bytes, byte_count, options);
    auto result = std::unique_ptr<Session>(new Session(std::move(session), std::move(inputs), std::move(outputs)));
    auto status = result->ValidateModelContract();
    if (!status.ok())
      return status;
    return result;
  } catch (const Ort::Exception& error) {
    return ort_error("Failed to load in-memory ONNX model", error);
  }
}

absl::Status Session::ValidateModelContract() const {
  try {
    if (session_->GetInputCount() != inputs_.size() || session_->GetOutputCount() != outputs_.size()) {
      return absl::FailedPreconditionError("ONNX model input/output count does not match the frozen contract");
    }
    Ort::AllocatorWithDefaultOptions allocator;
    for (size_t i = 0; i < inputs_.size(); ++i) {
      auto name = session_->GetInputNameAllocated(i, allocator);
      auto type_info = session_->GetInputTypeInfo(i);
      auto info = type_info.GetTensorTypeAndShapeInfo();
      if (inputs_[i].name != name.get() || inputs_[i].type != info.GetElementType()) {
        return absl::FailedPreconditionError(
            "ONNX input " + std::to_string(i) + " violates its frozen contract: got name=" + name.get() +
            " type=" + std::to_string(info.GetElementType()) + ", expected name=" + inputs_[i].name +
            " type=" + std::to_string(inputs_[i].type));
      }
      auto status = validate_shape(info.GetShape(), inputs_[i].dimensions);
      // Symbolic model dimensions are reported as -1. Validate the fixed axes
      // here and defer dynamic positive sizes to RunFloat.
      if (!status.ok()) {
        const auto shape = info.GetShape();
        if (shape.size() != inputs_[i].dimensions.size())
          return status;
        for (size_t d = 0; d < shape.size(); ++d) {
          if (inputs_[i].dimensions[d] >= 0 && shape[d] >= 0 && shape[d] != inputs_[i].dimensions[d])
            return status;
        }
      }
    }
    for (size_t i = 0; i < outputs_.size(); ++i) {
      auto name = session_->GetOutputNameAllocated(i, allocator);
      auto type_info = session_->GetOutputTypeInfo(i);
      auto info = type_info.GetTensorTypeAndShapeInfo();
      if (outputs_[i].name != name.get() || outputs_[i].type != info.GetElementType()) {
        return absl::FailedPreconditionError(
            "ONNX output " + std::to_string(i) + " violates its frozen contract: got name=" + name.get() +
            " type=" + std::to_string(info.GetElementType()) + ", expected name=" + outputs_[i].name +
            " type=" + std::to_string(outputs_[i].type));
      }
      const auto actual = info.GetShape();
      if (actual.size() != outputs_[i].dimensions.size()) {
        return absl::FailedPreconditionError(
            "ONNX output " + std::to_string(i) + " rank violates its frozen contract: got " + shape_string(actual) +
            ", expected " + shape_string(outputs_[i].dimensions));
      }
      for (size_t d = 0; d < actual.size(); ++d) {
        if (outputs_[i].dimensions[d] >= 0 && actual[d] >= 0 && actual[d] != outputs_[i].dimensions[d]) {
          return absl::FailedPreconditionError(
              "ONNX output " + std::to_string(i) + " shape violates its frozen contract: got " + shape_string(actual) +
              ", expected " + shape_string(outputs_[i].dimensions));
        }
      }
    }
    return absl::OkStatus();
  } catch (const Ort::Exception& error) {
    return ort_error("Failed to inspect ONNX model", error);
  }
}

absl::StatusOr<std::vector<Tensor>> Session::RunFloat(
    const std::string& input_name,
    const std::vector<int64_t>& input_shape,
    const float* input_data,
    size_t input_count,
    const std::function<bool()>& is_cancelled) {
  return RunFloatInputs({{input_name, input_shape, input_data, input_count}}, is_cancelled);
}

absl::StatusOr<std::vector<Tensor>> Session::RunFloatInputs(
    const std::vector<FloatInput>& inputs,
    const std::function<bool()>& is_cancelled) {
  if (is_cancelled && is_cancelled()) {
    return absl::CancelledError("ONNX inference cancelled before execution");
  }
  if (!fallback_failure_.ok())
    return fallback_failure_;
  if (inputs.size() != inputs_.size()) {
    return absl::InvalidArgumentError("Float input count does not match the model contract");
  }
  for (size_t i = 0; i < inputs.size(); ++i) {
    if (inputs_[i].name != inputs[i].name || inputs_[i].type != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT) {
      return absl::InvalidArgumentError("Float input does not match the model contract");
    }
    auto status = validate_shape(inputs[i].shape, inputs_[i].dimensions);
    if (!status.ok())
      return status;
    if (std::any_of(inputs[i].shape.begin(), inputs[i].shape.end(), [](int64_t dimension) { return dimension <= 0; })) {
      return absl::InvalidArgumentError("Float input dimensions must be positive");
    }
    auto expected_count = checked_element_count(inputs[i].shape);
    if (!expected_count.ok())
      return expected_count.status();
    if (inputs[i].data == nullptr || inputs[i].element_count != *expected_count) {
      return absl::InvalidArgumentError("Float input data length does not match its tensor shape");
    }
  }

  try {
    auto memory = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    std::vector<Ort::Value> input_values;
    std::vector<const char*> input_names;
    input_values.reserve(inputs.size());
    input_names.reserve(inputs.size());
    for (const auto& input : inputs) {
      input_values.push_back(Ort::Value::CreateTensor<float>(
          memory, const_cast<float*>(input.data), input.element_count, input.shape.data(), input.shape.size()));
      input_names.push_back(input.name.c_str());
    }
    std::vector<const char*> output_names;
    output_names.reserve(outputs_.size());
    for (const auto& output : outputs_)
      output_names.push_back(output.name.c_str());
    Ort::RunOptions run_options;
    RunCancellationMonitor cancellation_monitor(&run_options, is_cancelled);
    auto values = session_->Run(
        run_options,
        input_names.data(),
        input_values.data(),
        input_values.size(),
        output_names.data(),
        output_names.size());
    if (values.size() != outputs_.size()) {
      return absl::InternalError("ONNX Runtime returned an unexpected output count");
    }
    std::vector<Tensor> tensors;
    tensors.reserve(values.size());
    for (size_t i = 0; i < values.size(); ++i) {
      auto info = values[i].GetTensorTypeAndShapeInfo();
      if (info.GetElementType() != outputs_[i].type) {
        return absl::InternalError("ONNX Runtime returned an unexpected output type");
      }
      auto output_status = validate_shape(info.GetShape(), outputs_[i].dimensions);
      if (!output_status.ok())
        return output_status;
      tensors.emplace_back(std::move(values[i]));
    }
    return tensors;
  } catch (const Ort::Exception& error) {
    if (is_cancelled && is_cancelled()) {
      return absl::CancelledError("ONNX inference cancelled");
    }
    if (!cpu_fallback_.model_path.empty() && IsCudaOutOfMemory(error.what(), provider_, use_cpu_memory_arena_)) {
      const auto status = FallBackToCpu();
      if (!status.ok())
        return status;
      // CPU sessions have no fallback: at most one retry, preserving the exact
      // inputs and cancellation monitor. Later inputs continue on CPU.
      return RunFloatInputs(inputs, is_cancelled);
    }
    return ort_error("ONNX inference failed", error);
  }
}

} // namespace hm::onnx
