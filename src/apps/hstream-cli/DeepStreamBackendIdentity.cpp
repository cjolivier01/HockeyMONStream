/*
 * SPDX-FileCopyrightText: Copyright (c) 2018-2026 NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 * http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

/*
 * Changed by HockeyMONStream from the file NVIDIA published as
 * src/apps/sample_apps/deepstream-app/deepstream_app_main.c
 * at the commit third_party/deepstream/MANIFEST names; the manifest has that file's hash.
 * The changes are under HockeyMONStream's own licence, which LICENSING.md states.
 */

// NVIDIA's side of the backend's identity, which BackendIdentity.h declares: what the application
// answers about its version, the inference runtime it loads and the device it runs on, for
// DeepStream on CUDA.
//
// PrintVersion and DeviceIsIntegrated hold statements of the sample application's main, and
// OptionsSummary the words it introduces its options with, which came here from PipelineApp.cpp;
// the two comments above are that file's and stand for them. The rest of this file is
// HockeyMONStream's own.

#include "BackendIdentity.h"

#include "hstream/src/apps/apps-common/deepstream_app_version.h"
#include "hstream/src/libs/common/TensorRtGpuIdentity.h"

#include <cuda_runtime_api.h>
#include <dlfcn.h>
#include <glib.h>

#include <iostream>
#include <string>
#include <utility>

#include "nvds_version.h"

// PrintVersion, PrintInferenceRuntime, DeviceName and EnginePath each answer a launch that asks one question
// and ends: once in a process. The compiler is told so. It knew that of main, where the runtime's statements
// stood, and the application's code stays as small as it was.
[[gnu::cold]] void hm::application::PrintVersion(bool with_dependencies) {
  g_print("deepstream-app version %d.%d.%d\n", NVDS_APP_VERSION_MAJOR, NVDS_APP_VERSION_MINOR, NVDS_APP_VERSION_MICRO);
  nvds_version_print();
  if (with_dependencies)
    nvds_dependencies_version_print();
}

const char* hm::application::OptionsSummary() {
  return "Nvidia DeepStream Demo";
}

[[gnu::cold]] int hm::application::PrintInferenceRuntime() {
  // Resolve through DeepStream's dependency handle, not the system's
  // unversioned libnvinfer.so (which may select a different installed major).
  void* library = dlopen("libnvds_infer.so", RTLD_NOW | RTLD_LOCAL);
  auto version = library ? reinterpret_cast<int (*)()>(dlsym(library, "getInferLibVersion")) : nullptr;
  cudaDeviceProp device{};
  if (!version || cudaGetDeviceProperties(&device, 0) != cudaSuccess) {
    std::cerr << "Cannot inspect DeepStream TensorRT runtime and GPU 0\n";
    if (library)
      dlclose(library);
    return 1;
  }
  Dl_info location{};
  if (dladdr(reinterpret_cast<void*>(version), &location) && location.dli_fname)
    std::cerr << "DeepStream TensorRT library: " << location.dli_fname << '\n';
  std::cout << "HSTREAM_TENSORRT_RUNTIME version=" << version() << " gpu_uuid=";
  const char* hex = "0123456789abcdef";
  for (unsigned char byte : device.uuid.bytes)
    std::cout << hex[byte >> 4] << hex[byte & 15];
  std::cout << " gpu_name=" << hm::inference::SanitizeGpuName(device.name) << '\n';
  dlclose(library);
  return 0;
}

[[gnu::cold]] absl::StatusOr<std::string> hm::application::DeviceName(unsigned device) {
  return hm::inference::TensorRtGpuName(device);
}

[[gnu::cold]] std::string hm::application::EnginePath(std::string path, const std::string& device_name) {
  return hm::inference::ResolveGpuEnginePath(std::move(path), device_name);
}

bool hm::application::DeviceIsIntegrated() {
  int current_device = -1;
  cudaGetDevice(&current_device);
  // The one statement here that is not as it stood in PipelineApp.cpp: the properties start as zeros. Where
  // CUDA has no device the query below writes nothing, and the answer read what the stack held. It is false now.
  struct cudaDeviceProp prop{};
  cudaGetDeviceProperties(&prop, current_device);
  return prop.integrated;
}
