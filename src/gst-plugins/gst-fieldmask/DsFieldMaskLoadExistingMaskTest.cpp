#include "hstream/src/gst-plugins/gst-fieldmask/PlayedMaskReader.h"
#include "hstream/src/gst-plugins/gst-fieldmask/dsfieldmask_ctx.h"
#include "hstream/src/gst-plugins/gst-fieldmask/dsfieldmask_lib.h"
#include "hstream/src/gst-plugins/gst-fieldmask/fieldmask_payload.h"
#include "hstream/src/libs/common/GameOperationOwner.h"
#include "hstream/src/libs/stitching/ConfigureStitching.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/HuginProject.h"
#include "hstream/src/libs/stitching/RinkSegmentation.h"
#include "hstream/src/libs/stitching/StitchedOutputGenerationPayload.h"

#include "absl/status/status.h"

#include <opencv2/imgcodecs.hpp>

#include <unistd.h>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <iterator>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <tiffio.h>

namespace fs = std::filesystem;

namespace {

bool write_mapping_tiff(const fs::path& path, uint32_t width, uint32_t height, float x_position) {
  TIFF* tiff = TIFFOpen(path.c_str(), "w");
  if (!tiff)
    return false;
  TIFFSetField(tiff, TIFFTAG_IMAGEWIDTH, width);
  TIFFSetField(tiff, TIFFTAG_IMAGELENGTH, height);
  TIFFSetField(tiff, TIFFTAG_SAMPLESPERPIXEL, 1);
  TIFFSetField(tiff, TIFFTAG_BITSPERSAMPLE, 32);
  TIFFSetField(tiff, TIFFTAG_SAMPLEFORMAT, SAMPLEFORMAT_IEEEFP);
  TIFFSetField(tiff, TIFFTAG_COMPRESSION, COMPRESSION_NONE);
  TIFFSetField(tiff, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_MINISBLACK);
  TIFFSetField(tiff, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
  TIFFSetField(tiff, TIFFTAG_XRESOLUTION, 1.0f);
  TIFFSetField(tiff, TIFFTAG_YRESOLUTION, 1.0f);
  TIFFSetField(tiff, TIFFTAG_XPOSITION, x_position);
  TIFFSetField(tiff, TIFFTAG_YPOSITION, 0.0f);
  std::vector<float> row(width, 0.0f);
  bool ok = true;
  for (uint32_t y = 0; y < height; ++y)
    ok = ok && TIFFWriteScanline(tiff, row.data(), y, 0) >= 0;
  TIFFClose(tiff);
  return ok;
}

} // namespace

int main() {
  // If DsFieldMaskProcessFrame ever regresses and unnecessarily calls `create_field_mask`, we want the test to fail
  // quickly instead of invoking a Python toolchain.
  unsetenv("CONDA_PREFIX");
  unsetenv("HSTREAM_CALIBRATION_INVALIDATION_ID");
  setenv("PATH", "/does/not/exist", /*overwrite=*/1);

  const fs::path tmpdir =
      fs::temp_directory_path() / ("dsfieldmask_load_existing_mask_test_" + std::to_string(::getpid()));
  fs::create_directories(tmpdir);
  fs::create_directories(tmpdir / "_hockeymon");

  for (const char* name : {"hm_project.pto", "autooptimiser_out.pto"}) {
    std::ofstream(tmpdir / "_hockeymon" / name) << "generation-test-artifact\n";
  }
  if (!write_mapping_tiff(tmpdir / "_hockeymon/mapping_0000.tif", 32, 64, 0.0f) ||
      !write_mapping_tiff(tmpdir / "_hockeymon/mapping_0001.tif", 32, 64, 32.0f)) {
    std::cerr << "Failed to write mapping placement TIFF fixtures" << std::endl;
    return 15;
  }
  for (const char* name : {
           "mapping_0000_x.tif",
           "mapping_0000_y.tif",
           "mapping_0001_x.tif",
           "mapping_0001_y.tif",
       }) {
    cv::imwrite((tmpdir / "_hockeymon" / name).string(), cv::Mat(64, 32, CV_32FC1, cv::Scalar(0.0f)));
  }

  cv::Mat seam(64, 64, CV_8UC1, cv::Scalar(0));
  seam.colRange(32, seam.cols).setTo(255);
  cv::imwrite((tmpdir / "_hockeymon/seam_file.png").string(), seam);
  // This fixture publishes a mask with no sampled-frame provenance, which is
  // the automatic selection rather than the configured ice-mask frame.
  std::ofstream(tmpdir / "_hockeymon/config.yaml") << "stitching:\n  rink_mask_frame_time: auto\n";
  cv::Mat mask(64, 64, CV_8UC1, cv::Scalar(0));
  mask(cv::Rect(8, 16, 48, 33)).setTo(255);
  hm::stitching::RinkProfile profile;
  profile.masks = {mask};
  profile.centroid = {32.0, 32.0};
  profile.combined_bbox = {0.0, 0.0, 64.0, 64.0};
  const absl::Status saved = hm::stitching::save_rink_profile(tmpdir.string(), profile);
  if (!saved.ok()) {
    std::cerr << "Failed to publish test mask: " << saved << std::endl;
    return 2;
  }
  const fs::path mask_path = tmpdir / "_hockeymon/rink_mask_0.png";

  std::string initial_output_generation;
  std::string rotated_output_generation;
  auto hugin_lock = hm::stitching::HuginProject::RecoverAndLock(tmpdir);
  if (!hugin_lock.ok()) {
    std::cerr << "Failed to lock Hugin generation: " << hugin_lock.status() << std::endl;
    return 4;
  }
  auto hugin_generation = hm::stitching::HuginProject::GenerationId(tmpdir, **hugin_lock);
  if (!hugin_generation.ok()) {
    std::cerr << "Failed to identify Hugin generation: " << hugin_generation.status() << std::endl;
    return 5;
  }
  auto initial_generation = hm::stitching::stitched_output_generation_id(*hugin_generation, 0.0);
  auto rotated_generation = hm::stitching::stitched_output_generation_id(*hugin_generation, 5.0);
  if (!initial_generation.ok() || !rotated_generation.ok()) {
    std::cerr << "Failed to identify stitched-output generations" << std::endl;
    return 6;
  }
  initial_output_generation = *initial_generation;
  rotated_output_generation = *rotated_generation;
  hugin_lock->reset();
  auto initial_mask = hm::stitching::load_field_mask(tmpdir.string(), initial_output_generation);
  if (!initial_mask.ok()) {
    std::cerr << "Failed to load the initial generation fixture directly: " << initial_mask.status() << std::endl;
    return 14;
  }

  DsFieldMaskInitParams params;
  params.detection_mask_file = mask_path.string();

  DsFieldMaskCtx* ctx = DsFieldMaskCtxInit(&params);
  if (!ctx) {
    std::cerr << "DsFieldMaskCtxInit returned nullptr" << std::endl;
    return 3;
  }

#ifdef __aarch64__
  // The supersession case below reaches Jetson's EGL mapper before checking
  // publication authority, so it needs a real surface even without inference.
  NvBufSurfaceCreateParams surface_create{};
  surface_create.width = 64;
  surface_create.height = 64;
  surface_create.colorFormat = NVBUF_COLOR_FORMAT_RGBA;
  surface_create.layout = NVBUF_LAYOUT_PITCH;
  surface_create.memType = NVBUF_MEM_SURFACE_ARRAY;
  NvBufSurface* allocated_surface = nullptr;
  if (NvBufSurfaceCreate(&allocated_surface, 1, &surface_create) != 0) {
    std::cerr << "Could not allocate Jetson test surface" << std::endl;
    DsFieldMaskCtxDeinit(ctx);
    return 16;
  }
  std::unique_ptr<NvBufSurface, decltype(&NvBufSurfaceDestroy)> surface_owner(allocated_surface, NvBufSurfaceDestroy);
  NvBufSurface& surface = *allocated_surface;
#else
  NvBufSurface surface{};
  NvBufSurfaceParams surface_params{};
  surface.surfaceList = &surface_params;
#endif
  surface.numFilled = 1;

  NvDsBatchMeta* batch_meta = nvds_create_batch_meta(2);
  if (!batch_meta) {
    std::cerr << "Failed to allocate batch metadata" << std::endl;
    DsFieldMaskCtxDeinit(ctx);
    return 7;
  }
  NvDsFrameMeta* frame_meta = nvds_acquire_frame_meta_from_pool(batch_meta);
  if (!frame_meta) {
    std::cerr << "Failed to allocate initial frame metadata" << std::endl;
    DsFieldMaskCtxDeinit(ctx);
    nvds_destroy_batch_meta(batch_meta);
    return 13;
  }
  frame_meta->base_meta.batch_meta = batch_meta;
  nvds_add_frame_meta_to_batch(batch_meta, frame_meta);
  if (!hm::stitching::add_stitched_output_generation_meta(
          frame_meta, initial_output_generation, {}, {}, *hugin_generation)) {
    std::cerr << "Failed to attach initial stitched-output generation metadata" << std::endl;
    DsFieldMaskCtxDeinit(ctx);
    nvds_destroy_batch_meta(batch_meta);
    return 11;
  }
  frame_meta->source_frame_width = 64;
  frame_meta->source_frame_height = 64;
  frame_meta->pipeline_width = 64;
  frame_meta->pipeline_height = 64;
  frame_meta->bInferDone = 0;
  frame_meta->obj_meta_list = nullptr;

  const absl::Status status = DsFieldMaskProcessFrame(&surface, /*frame_index=*/0, frame_meta, ctx, /*draw=*/false);
  if (!status.ok()) {
    std::cerr << "Expected OK status when loading existing mask, got: " << status << std::endl;
    DsFieldMaskCtxDeinit(ctx);
    nvds_destroy_batch_meta(batch_meta);
    return 1;
  }

#ifdef HAS_NVDS_CUSTOMUSERMETA
  const auto* mask_payload = hm::fieldmask::FieldMaskPayload::get_payload<hm::fieldmask::FieldMaskPayload>(frame_meta);
  if (!mask_payload || cv::norm(mask_payload->mask(), *initial_mask, cv::NORM_INF) != 0) {
    std::cerr << "Telemetry metadata must retain the exact loaded calibration mask" << std::endl;
    DsFieldMaskCtxDeinit(ctx);
    nvds_destroy_batch_meta(batch_meta);
    return 1;
  }
#endif

  // Exercise the actual Program pruning function. An upper player whose center
  // is outside ice survives by their feet; a lower player whose feet are outside
  // survives by their center. Spectators outside both regions are removed.
  DsFieldMaskInitParams required_params = params;
  required_params.require_existing_mask = true;
  auto required_ctx = std::unique_ptr<DsFieldMaskCtx, decltype(&DsFieldMaskCtxDeinit)>(
      DsFieldMaskCtxInit(&required_params), DsFieldMaskCtxDeinit);
  frame_meta->bInferDone = TRUE;
  for (const auto& box : std::vector<NvBbox_Coords>{{28, 0, 8, 20}, {28, 0, 8, 10}, {28, 36, 8, 20}, {28, 50, 8, 10}}) {
    NvDsObjectMeta* object = nvds_acquire_obj_meta_from_pool(batch_meta);
    object->class_id = 0;
    object->detector_bbox_info.org_bbox_coords = box;
    nvds_add_obj_meta_to_frame(frame_meta, object, nullptr);
  }
  const auto pruned = DsFieldMaskProcessFrame(nullptr, 0, frame_meta, required_ctx.get(), false);
  if (!pruned.ok() || frame_meta->num_obj_meta != 2) {
    std::cerr << "Required mask must retain the exact Program upper/lower-ice pruning rules: " << pruned << '\n';
    return 17;
  }
  for (auto* item = frame_meta->obj_meta_list; item; item = item->next) {
    const auto* object = static_cast<const NvDsObjectMeta*>(item->data);
    if (object->detector_bbox_info.org_bbox_coords.height != 20) {
      std::cerr << "Spectator survived real rink pruning\n";
      return 18;
    }
  }
  auto saved_ctx = std::unique_ptr<DsFieldMaskCtx, decltype(&DsFieldMaskCtxDeinit)>(
      DsFieldMaskCtxInit(&required_params), DsFieldMaskCtxDeinit);
  const auto first_playback = hm::fieldmask::ProcessPlayedFrame(frame_meta, saved_ctx.get());
  if (!first_playback.ok()) {
    std::cerr << "Playback could not bind its saved mask: " << first_playback << '\n';
    return 27;
  }
  {
    auto held = hm::stitching::GameConfigLock::Acquire(tmpdir);
    if (!held.ok())
      return 28;
    auto processing = std::async(std::launch::async, [&] {
      return hm::fieldmask::ProcessPlayedFrame(frame_meta, saved_ctx.get());
    });
    const bool independent = processing.wait_for(std::chrono::seconds(2)) == std::future_status::ready;
    held->reset();
    if (!processing.get().ok() || !independent) {
      std::cerr << "A cached playback frame must use the bound calibration without waiting on config I/O\n";
      return 29;
    }
  }
  // Hold the Hugin artifact lock across a reauthorization of the exact same
  // output geometry. The first mask read must observe the new owner under
  // the transaction that reads its pixels, even if the old token was valid
  // when the worker entered the library.
  {
    const fs::path config_path = tmpdir / "_hockeymon/config.yaml";
    const auto config = YAML::LoadFile(config_path.string());
    auto artifacts = hm::stitching::HuginProject::RecoverAndLock(tmpdir);
    const auto owner = hm::stitching::current_live_stitched_output_owner_process();
    if (!artifacts.ok() || !owner.ok())
      return 30;
    auto fresh_ctx = std::unique_ptr<DsFieldMaskCtx, decltype(&DsFieldMaskCtxDeinit)>(
        DsFieldMaskCtxInit(&required_params), DsFieldMaskCtxDeinit);
    std::promise<void> started;
    auto read = std::async(std::launch::async, [&] {
      started.set_value();
      return hm::fieldmask::ProcessPlayedFrame(frame_meta, fresh_ctx.get());
    });
    started.get_future().wait();
    const bool blocked = read.wait_for(std::chrono::milliseconds(100)) == std::future_status::timeout;
    {
      auto locked = hm::stitching::GameConfigTransactionLock::Acquire(tmpdir);
      if (!locked.ok())
        std::abort();
      auto next = YAML::Clone(config);
      next["rink"]["stitched_output_pending_generation"] = initial_output_generation;
      next["rink"]["stitched_output_pending_authorization_id"] = "replacement-authorization";
      next["rink"]["stitched_output_pending_owner_process"] = *owner;
      std::ofstream(config_path) << next << '\n';
    }
    artifacts->reset();
    const auto superseded = read.get();
    std::ofstream(config_path) << config << '\n';
    if (!blocked || !absl::IsAborted(superseded)) {
      std::cerr << "Playback accepted a mask read under a superseding authorization: " << superseded << '\n';
      return 31;
    }
    setenv("HSTREAM_CALIBRATION_INVALIDATION_ID", "superseded-calibration", 1);
    auto stale = std::unique_ptr<DsFieldMaskCtx, decltype(&DsFieldMaskCtxDeinit)>(
        DsFieldMaskCtxInit(&required_params), DsFieldMaskCtxDeinit);
    unsetenv("HSTREAM_CALIBRATION_INVALIDATION_ID");
    if (!absl::IsAborted(hm::fieldmask::ProcessPlayedFrame(frame_meta, stale.get()))) {
      std::cerr << "Playback accepted a mask from a superseded calibration\n";
      return 32;
    }
  }
  // The runner's cancellation poll and UI ownership reads take this same lock.
  // Contention must retain the sampled frame until authority can be checked,
  // both before the first mask load and after its pixels have been cached.
  for (bool cached : {false, true}) {
    auto fresh_ctx = std::unique_ptr<DsFieldMaskCtx, decltype(&DsFieldMaskCtxDeinit)>(
        DsFieldMaskCtxInit(&required_params), DsFieldMaskCtxDeinit);
    auto held = hm::stitching::GameConfigLock::Acquire(tmpdir);
    if (!held.ok()) {
      std::cerr << "Cannot hold scan metadata lock: " << held.status() << '\n';
      return 23;
    }
    std::promise<void> started;
    auto processing = std::async(std::launch::async, [&] {
      started.set_value();
      return DsFieldMaskProcessFrame(nullptr, 0, frame_meta, cached ? required_ctx.get() : fresh_ctx.get(), false);
    });
    started.get_future().wait();
    const bool waiting = processing.wait_for(std::chrono::milliseconds(50)) == std::future_status::timeout;
    held->reset();
    const auto resumed = processing.get();
    if (!waiting || !resumed.ok() || frame_meta->num_obj_meta != 2) {
      std::cerr << "Scan must wait for metadata contention and preserve pruning (cached=" << cached
                << "): " << resumed << '\n';
      return 24;
    }
  }

  // Waiting is not permission to use stale authority. A new owner installed
  // while the sampled frame waits must still fence the frame after unlock.
  auto held_owner = hm::game_operation::Lock::Acquire(tmpdir);
  if (!held_owner.ok()) {
    std::cerr << "Cannot hold scan admission: " << held_owner.status() << '\n';
    return 25;
  }
  std::promise<void> started;
  auto fenced_frame = std::async(std::launch::async, [&] {
    started.set_value();
    return DsFieldMaskProcessFrame(nullptr, 0, frame_meta, required_ctx.get(), false);
  });
  started.get_future().wait();
  const bool waiting = fenced_frame.wait_for(std::chrono::milliseconds(50)) == std::future_status::timeout;
  auto newer_owner = hm::game_operation::LocalOwner("experiment", "newer-scan", "newer-scan-token");
  const auto claimed = (*held_owner)->Claim(newer_owner);
  held_owner->reset();
  const auto fenced = fenced_frame.get();
  auto cleanup_owner = hm::game_operation::Lock::Acquire(tmpdir);
  const auto released = cleanup_owner.ok()
      ? (*cleanup_owner)->Release(newer_owner.token, newer_owner.revision, true)
      : cleanup_owner.status();
  if (cleanup_owner.ok())
    cleanup_owner->reset();
  if (!waiting || !claimed.ok() || !absl::IsFailedPrecondition(fenced) || !released.ok()) {
    std::cerr << "Scan must revalidate ownership after waiting: " << fenced << '\n';
    return 26;
  }
  frame_meta->source_frame_width = 32;
  const auto wrong_size = DsFieldMaskProcessFrame(nullptr, 0, frame_meta, required_ctx.get(), false);
  const auto saved_wrong_size = hm::fieldmask::ProcessPlayedFrame(frame_meta, saved_ctx.get());
  frame_meta->source_frame_width = 64;
  if (!absl::IsFailedPrecondition(wrong_size) || !absl::IsFailedPrecondition(saved_wrong_size)) {
    std::cerr << "Required cached mask must reject a frame-size change\n";
    return 19;
  }

  // Preserve native adjustment properties in the scan. These boundary boxes
  // all survive with zero adjustment; Program's configured center/bottom
  // adjustments must reject exactly two, with identical results in strict mode.
  for (bool strict : {false, true}) {
    NvDsBatchMeta* adjusted_batch = nvds_create_batch_meta(1);
    NvDsFrameMeta* adjusted_frame = nvds_acquire_frame_meta_from_pool(adjusted_batch);
    nvds_add_frame_meta_to_batch(adjusted_batch, adjusted_frame);
    adjusted_frame->source_frame_width = adjusted_frame->pipeline_width = 64;
    adjusted_frame->source_frame_height = adjusted_frame->pipeline_height = 64;
    adjusted_frame->bInferDone = TRUE;
    hm::stitching::add_stitched_output_generation_meta(
        adjusted_frame, initial_output_generation, {}, {}, *hugin_generation);
    DsFieldMaskInitParams adjusted_params = params;
    adjusted_params.require_existing_mask = strict;
    adjusted_params.raise_bbox_center_by_height_ratio = -0.25F;
    adjusted_params.lower_bbox_bottom_by_height_ratio = 0.2F;
    auto adjusted_ctx = std::unique_ptr<DsFieldMaskCtx, decltype(&DsFieldMaskCtxDeinit)>(
        DsFieldMaskCtxInit(&adjusted_params), DsFieldMaskCtxDeinit);
    for (const auto& box :
         std::vector<NvBbox_Coords>{{28, 0, 8, 18}, {28, 4, 8, 20}, {28, 32, 8, 24}, {28, 28, 8, 24}}) {
      auto* object = nvds_acquire_obj_meta_from_pool(adjusted_batch);
      object->class_id = 0; // Players and referees share the primary detector's person class.
      object->detector_bbox_info.org_bbox_coords = box;
      nvds_add_obj_meta_to_frame(adjusted_frame, object, nullptr);
    }
    const auto adjusted = DsFieldMaskProcessFrame(nullptr, 0, adjusted_frame, adjusted_ctx.get(), false);
    bool expected = adjusted.ok() && adjusted_frame->num_obj_meta == 2;
    for (auto* item = adjusted_frame->obj_meta_list; item; item = item->next) {
      const auto* object = static_cast<const NvDsObjectMeta*>(item->data);
      const auto& box = object->detector_bbox_info.org_bbox_coords;
      expected = expected && (box.top == 4 || box.top == 28);
    }
    nvds_destroy_batch_meta(adjusted_batch);
    if (!expected) {
      std::cerr << "Analysis and Program must preserve native rink-mask adjustments: " << adjusted << '\n';
      return 22;
    }
  }

  NvDsFrameMeta* rotated_frame_meta = nvds_acquire_frame_meta_from_pool(batch_meta);
  rotated_frame_meta->base_meta.batch_meta = batch_meta;
  rotated_frame_meta->source_frame_width = 64;
  rotated_frame_meta->source_frame_height = 64;
  nvds_add_frame_meta_to_batch(batch_meta, rotated_frame_meta);
  if (!hm::stitching::add_stitched_output_generation_meta(
          rotated_frame_meta, rotated_output_generation, {}, {}, *hugin_generation)) {
    std::cerr << "Failed to attach rotated stitched-output generation metadata" << std::endl;
    DsFieldMaskCtxDeinit(ctx);
    nvds_destroy_batch_meta(batch_meta);
    return 12;
  }
  const absl::Status rotated_status =
      DsFieldMaskProcessFrame(nullptr, /*frame_index=*/0, rotated_frame_meta, ctx, /*draw=*/false);
  if (rotated_status.code() != absl::StatusCode::kFailedPrecondition) {
    std::cerr << "Generation change after the first frame must revalidate the mask, got: " << rotated_status
              << std::endl;
    DsFieldMaskCtxDeinit(ctx);
    nvds_destroy_batch_meta(batch_meta);
    return 8;
  }
  const auto required_rotated = DsFieldMaskProcessFrame(nullptr, 0, rotated_frame_meta, required_ctx.get(), false);
  rotated_frame_meta->pipeline_width = rotated_frame_meta->source_frame_width;
  rotated_frame_meta->pipeline_height = rotated_frame_meta->source_frame_height;
  const auto saved_rotated = hm::fieldmask::ProcessPlayedFrame(rotated_frame_meta, saved_ctx.get());
  if (!absl::IsFailedPrecondition(required_rotated) || saved_rotated.ok()) {
    std::cerr << "Required mask must reject stale output generations\n";
    return 20;
  }

  // A strict context must reject a missing mask even when its old pixels are
  // still cached, and must never enter the mask-creation surface path.
  fs::rename(mask_path, tmpdir / "saved-mask.png");
  const auto required_missing = DsFieldMaskProcessFrame(nullptr, 0, frame_meta, required_ctx.get(), false);
  auto missing_ctx = std::unique_ptr<DsFieldMaskCtx, decltype(&DsFieldMaskCtxDeinit)>(
      DsFieldMaskCtxInit(&required_params), DsFieldMaskCtxDeinit);
  const auto saved_missing = hm::fieldmask::ProcessPlayedFrame(frame_meta, missing_ctx.get());
  fs::rename(tmpdir / "saved-mask.png", mask_path);
  if (!absl::IsFailedPrecondition(required_missing) || !absl::IsNotFound(saved_missing)) {
    std::cerr << "Required mask must reject removal after loading\n";
    return 21;
  }

  // A live rotation, as playback's saved-mask reader sees it. The stitcher
  // publishes the changed output's mask under the authorization it was given,
  // which retires that authorization, and only then puts out a frame of that
  // output: the frame carries an authorization the game no longer names.
  {
    const fs::path config_path = tmpdir / "_hockeymon/config.yaml";
    const auto owner = hm::stitching::current_live_stitched_output_owner_process();
    const auto turned = hm::stitching::stitched_output_generation_id(*hugin_generation, 5.0, 64, 64);
    const auto back = hm::stitching::stitched_output_generation_id(*hugin_generation, 0.0, 64, 64);
    hm::stitching::FieldMaskSelection launch_mask{"auto", {}};
    if (!owner.ok() || !turned.ok() || !back.ok() ||
        !hm::stitching::is_field_mask_configured_for_validated_generation(
            tmpdir.string(), initial_output_generation, *hugin_generation, {}, &launch_mask) ||
        launch_mask.fingerprint.empty()) {
      std::cerr << "Cannot prepare the live rotation fixture\n";
      return 33;
    }
    const auto authorize = [&](const std::string& generation, const std::string& authorization) {
      auto locked = hm::stitching::GameConfigTransactionLock::Acquire(tmpdir);
      if (!locked.ok())
        std::abort();
      auto config = YAML::LoadFile(config_path.string());
      config["rink"]["stitched_output_pending_generation"] = generation;
      config["rink"]["stitched_output_pending_authorization_id"] = authorization;
      config["rink"]["stitched_output_pending_owner_process"] = *owner;
      std::ofstream(config_path) << config << '\n';
    };
    NvDsBatchMeta* live_batch = nvds_create_batch_meta(26);
    const auto frame_of = [&](const std::string& generation, const std::string& authorization) {
      NvDsFrameMeta* frame = nvds_acquire_frame_meta_from_pool(live_batch);
      frame->base_meta.batch_meta = live_batch;
      nvds_add_frame_meta_to_batch(live_batch, frame);
      frame->source_frame_width = frame->pipeline_width = 64;
      frame->source_frame_height = frame->pipeline_height = 64;
      if (!hm::stitching::add_stitched_output_generation_meta(frame, generation, authorization, {}, *hugin_generation))
        std::abort();
      return frame;
    };
    const auto context = [&](const std::string& fingerprint) {
      DsFieldMaskInitParams selected = required_params;
      selected.expected_mask_fingerprint = fingerprint;
      return std::unique_ptr<DsFieldMaskCtx, decltype(&DsFieldMaskCtxDeinit)>(
          DsFieldMaskCtxInit(&selected), DsFieldMaskCtxDeinit);
    };

    // The run starts on the mask its launch selected, and on no other.
    const auto playing = context(launch_mask.fingerprint);
    const auto launch_frame = hm::fieldmask::ProcessPlayedFrame(frame_of(initial_output_generation, {}), playing.get());
    const auto another_mask =
        hm::fieldmask::ProcessPlayedFrame(frame_of(initial_output_generation, {}), context("another-mask").get());
    if (!launch_frame.ok() || !absl::IsAborted(another_mask)) {
      std::cerr << "Playback must start on the mask its launch selected: " << launch_frame << ", " << another_mask
                << '\n';
      return 34;
    }

    cv::Mat turned_mask(64, 64, CV_8UC1, cv::Scalar(0));
    turned_mask(cv::Rect(4, 8, 40, 30)).setTo(255);
    hm::stitching::RinkProfile turned_profile = profile;
    turned_profile.masks = {turned_mask};
    authorize(*turned, "turn");
    const auto published = hm::stitching::save_rink_profile_with_stitched_image(
        tmpdir.string(), turned_profile, cv::Mat(64, 64, CV_8UC3, cv::Scalar(0, 0, 0)), {}, *turned, "turn");
    const auto retired = YAML::LoadFile(config_path.string());
    if (!published.ok() || retired["rink"]["stitched_output_pending_authorization_id"].IsDefined()) {
      std::cerr << "Cannot publish the changed output's mask under its authorization: " << published << '\n';
      return 35;
    }

    // The running context takes the changed output's mask, which is not the
    // file its launch selected, and names the frame's epoch on what it attaches.
    NvDsFrameMeta* turned_frame = frame_of(*turned, "turn");
    const auto changed = hm::fieldmask::ProcessPlayedFrame(turned_frame, playing.get());
    bool attached = changed.ok();
#ifdef HAS_NVDS_CUSTOMUSERMETA
    const auto* turned_payload =
        hm::fieldmask::FieldMaskPayload::get_payload<hm::fieldmask::FieldMaskPayload>(turned_frame);
    attached = attached && turned_payload && turned_payload->revision() == *turned + ":turn" &&
        cv::norm(turned_payload->mask(), turned_mask, cv::NORM_INF) == 0;
#endif
    if (!attached) {
      std::cerr << "A frame of a published live rotation must get that output's mask: " << changed << '\n';
      return 36;
    }
    // A context's first load is still held to the mask its launch selected
    // where the frame is ordinary playback's. A frame that carries an
    // authorization is of a run that was turned, which can be before its first
    // pair: that context's first mask is the one the epoch published, or the
    // launch's own where the run was turned away and back with nothing
    // published, and the launch's fingerprint is not asked of it.
    const auto restarted =
        hm::fieldmask::ProcessPlayedFrame(frame_of(*turned, {}), context(launch_mask.fingerprint).get());
    NvDsFrameMeta* turned_at_start_frame = frame_of(*turned, "turn");
    const auto turned_at_start =
        hm::fieldmask::ProcessPlayedFrame(turned_at_start_frame, context(launch_mask.fingerprint).get());
    bool started_turned = turned_at_start.ok();
#ifdef HAS_NVDS_CUSTOMUSERMETA
    const auto* turned_at_start_payload =
        hm::fieldmask::FieldMaskPayload::get_payload<hm::fieldmask::FieldMaskPayload>(turned_at_start_frame);
    started_turned = started_turned && turned_at_start_payload &&
        turned_at_start_payload->revision() == *turned + ":turn" &&
        cv::norm(turned_at_start_payload->mask(), turned_mask, cv::NORM_INF) == 0;
#endif
    if (!absl::IsAborted(restarted) || !started_turned) {
      std::cerr << "A first load compares the selected mask's fingerprint for ordinary playback: " << restarted
                << ", and not for the frame of the epoch that published the mask: " << turned_at_start << '\n';
      return 37;
    }
    // The old output's frames precede the new one's. One that came after has no mask.
    const auto late = hm::fieldmask::ProcessPlayedFrame(frame_of(initial_output_generation, {}), playing.get());
    if (!absl::IsFailedPrecondition(late)) {
      std::cerr << "A frame of the output the run left was given the changed output's mask: " << late << '\n';
      return 38;
    }

    // The next change is authorized while the frames of this one are on their
    // way. Their mask is the saved one still, for a frame that carries the
    // published epoch and for one that carries none: the desktop writes an
    // authorization as soon as its control is turned, which can be before a
    // run's first frame has reached this reader. The pending output has no
    // mask before its publication.
    authorize(*back, "turn-back");
    const auto in_flight = hm::fieldmask::ProcessPlayedFrame(frame_of(*turned, "turn"), context({}).get());
    NvDsFrameMeta* ordinary_frame = frame_of(*turned, {});
    const auto ordinary = hm::fieldmask::ProcessPlayedFrame(ordinary_frame, context({}).get());
    const auto unpublished = hm::fieldmask::ProcessPlayedFrame(frame_of(*back, "turn-back"), context({}).get());
    bool beside = ordinary.ok();
#ifdef HAS_NVDS_CUSTOMUSERMETA
    const auto* ordinary_payload =
        hm::fieldmask::FieldMaskPayload::get_payload<hm::fieldmask::FieldMaskPayload>(ordinary_frame);
    beside = beside && ordinary_payload && ordinary_payload->revision() == *turned + ":" &&
        cv::norm(ordinary_payload->mask(), turned_mask, cv::NORM_INF) == 0;
#endif
    if (!in_flight.ok() || !beside || !absl::IsFailedPrecondition(unpublished)) {
      std::cerr << "While another output's rotation is pending: a published epoch's frame " << in_flight
                << ", ordinary playback " << ordinary << ", the pending output " << unpublished << '\n';
      return 39;
    }
    // An authorization for the frame's own output is another matter: that
    // output's mask has another owner, and ordinary playback does not read it.
    // The frame of the epoch that published the mask still does.
    // An authorization whose owner has gone owns nothing.
    authorize(*turned, "owned");
    const auto owned = hm::fieldmask::ProcessPlayedFrame(frame_of(*turned, {}), context({}).get());
    const auto published_before = hm::fieldmask::ProcessPlayedFrame(frame_of(*turned, "turn"), context({}).get());
    {
      auto locked = hm::stitching::GameConfigTransactionLock::Acquire(tmpdir);
      if (!locked.ok())
        std::abort();
      auto config = YAML::LoadFile(config_path.string());
      config["rink"]["stitched_output_pending_owner_process"] = "999999999:1";
      std::ofstream(config_path) << config << '\n';
    }
    const auto abandoned = hm::fieldmask::ProcessPlayedFrame(frame_of(*turned, {}), context({}).get());
    authorize(*back, "turn-back");
    if (!absl::IsAborted(owned) || !published_before.ok() || !abandoned.ok()) {
      std::cerr << "While an authorization for the frame's own output is pending: ordinary playback " << owned
                << ", the frame of the epoch that published the mask " << published_before
                << ", ordinary playback once the authorization's owner has gone " << abandoned << '\n';
      return 43;
    }
    // What is pending is read before the mask and after it. The library holds
    // its locks for as long as this delay while it reads the mask, and the
    // game's settings are rewritten meanwhile, past the lock, as an
    // authorization that arrives between the two reads would leave them. One
    // for the frame's own output is seen and the mask is not taken. One for a
    // third output does not hold the frame up: the mask is read again.
    const auto third = hm::stitching::stitched_output_generation_id(*hugin_generation, 7.0, 64, 64);
    if (!third.ok())
      return 44;
    const auto written_meanwhile = [&](const std::string& generation, NvDsFrameMeta* frame) {
      const auto fresh = context({});
      setenv("HM_TEST_FIELD_MASK_PRE_DECODE_DELAY_MS", "600", 1);
      std::promise<void> started;
      auto read = std::async(std::launch::async, [&] {
        started.set_value();
        return hm::fieldmask::ProcessPlayedFrame(frame, fresh.get());
      });
      started.get_future().wait();
      std::this_thread::sleep_for(std::chrono::milliseconds(200));
      auto config = YAML::LoadFile(config_path.string());
      config["rink"]["stitched_output_pending_generation"] = generation;
      config["rink"]["stitched_output_pending_authorization_id"] = "meanwhile";
      std::ofstream(config_path) << config << '\n';
      const auto status = read.get();
      unsetenv("HM_TEST_FIELD_MASK_PRE_DECODE_DELAY_MS");
      authorize(*back, "turn-back");
      return status;
    };
    const auto reowned = written_meanwhile(*turned, frame_of(*turned, {}));
    NvDsFrameMeta* reread_frame = frame_of(*turned, {});
    const auto reread = written_meanwhile(*third, reread_frame);
    bool again = reread.ok();
#ifdef HAS_NVDS_CUSTOMUSERMETA
    const auto* reread_payload =
        hm::fieldmask::FieldMaskPayload::get_payload<hm::fieldmask::FieldMaskPayload>(reread_frame);
    again = again && reread_payload && cv::norm(reread_payload->mask(), turned_mask, cv::NORM_INF) == 0;
#endif
    if (!absl::IsAborted(reowned) || !again) {
      std::cerr << "An authorization written while the mask was read: for the frame's own output " << reowned
                << ", for a third output " << reread << '\n';
      return 45;
    }
    // The mask is read again each time what is pending changed during a read, and taken as soon as
    // the reads before and after one agree. Three authorizations for another output are written, each
    // while the reader holds the mask's locks: the fourth read finds nothing changed and its mask is
    // taken. Each is put in place whole, so that a read meets one file or the next. However the writes
    // fall among the reads there are three changes at most, and this row cannot fail for its timing.
    {
      const auto fresh = context({});
      NvDsFrameMeta* thrice_frame = frame_of(*turned, {});
      setenv("HM_TEST_FIELD_MASK_PRE_DECODE_DELAY_MS", "600", 1);
      std::promise<void> started;
      auto read = std::async(std::launch::async, [&] {
        started.set_value();
        return hm::fieldmask::ProcessPlayedFrame(thrice_frame, fresh.get());
      });
      started.get_future().wait();
      for (int change = 1; change <= 3; ++change) {
        std::this_thread::sleep_for(std::chrono::milliseconds(change == 1 ? 300 : 600));
        auto config = YAML::LoadFile(config_path.string());
        config["rink"]["stitched_output_pending_generation"] = *third;
        config["rink"]["stitched_output_pending_authorization_id"] = "meanwhile-" + std::to_string(change);
        const fs::path next = config_path.string() + ".next";
        std::ofstream(next) << config << '\n';
        fs::rename(next, config_path);
      }
      const auto thrice = read.get();
      unsetenv("HM_TEST_FIELD_MASK_PRE_DECODE_DELAY_MS");
      authorize(*back, "turn-back");
      bool taken = thrice.ok();
#ifdef HAS_NVDS_CUSTOMUSERMETA
      const auto* thrice_payload =
          hm::fieldmask::FieldMaskPayload::get_payload<hm::fieldmask::FieldMaskPayload>(thrice_frame);
      taken = taken && thrice_payload && cv::norm(thrice_payload->mask(), turned_mask, cv::NORM_INF) == 0;
#endif
      if (!taken) {
        std::cerr << "Three authorizations for another output written while the mask was read: " << thrice << '\n';
        return 46;
      }
    }
    // A frame that carries an authorization is held to the calibration's owner like any other.
    setenv("HSTREAM_CALIBRATION_INVALIDATION_ID", "superseded-calibration", 1);
    const auto disowned_context = context({});
    unsetenv("HSTREAM_CALIBRATION_INVALIDATION_ID");
    const auto disowned = hm::fieldmask::ProcessPlayedFrame(frame_of(*turned, "turn"), disowned_context.get());
    if (!absl::IsAborted(disowned)) {
      std::cerr << "A published epoch's frame was given the mask of a calibration it is not of: " << disowned << '\n';
      return 40;
    }

    // The running context holds the turned output's mask, and a frame of that
    // output takes it whatever the frame carries. The desktop set the control
    // to the angle the output has, which needs no authorization, and has
    // authorized the next change since; the stitcher's worker can hold the
    // artifacts for the next mask. The game is not read: the frames are
    // answered while this holds that lock.
    NvDsFrameMeta* unnamed_frame = frame_of(*turned, {});
    NvDsFrameMeta* renamed_frame = frame_of(*turned, "again");
    absl::Status unnamed, renamed;
    bool unread = false;
    {
      auto artifacts = hm::stitching::HuginProject::RecoverAndLock(tmpdir);
      if (!artifacts.ok())
        return 41;
      auto answered = std::async(std::launch::async, [&] {
        unnamed = hm::fieldmask::ProcessPlayedFrame(unnamed_frame, playing.get());
        renamed = hm::fieldmask::ProcessPlayedFrame(renamed_frame, playing.get());
      });
      unread = answered.wait_for(std::chrono::seconds(2)) == std::future_status::ready;
      artifacts->reset();
      answered.get();
    }
    bool held = unread && unnamed.ok() && renamed.ok();
#ifdef HAS_NVDS_CUSTOMUSERMETA
    // What is attached names each frame's own epoch.
    using Payload = hm::fieldmask::FieldMaskPayload;
    const auto* unnamed_payload = Payload::get_payload<Payload>(unnamed_frame);
    const auto* renamed_payload = Payload::get_payload<Payload>(renamed_frame);
    held = held && unnamed_payload && unnamed_payload->revision() == *turned + ":" && renamed_payload &&
        renamed_payload->revision() == *turned + ":again" &&
        cv::norm(unnamed_payload->mask(), turned_mask, cv::NORM_INF) == 0 &&
        cv::norm(renamed_payload->mask(), turned_mask, cv::NORM_INF) == 0;
#endif
    // The shared reader loads nothing. Playback's reader fills a context under the frame's own names and
    // then calls it. Called by itself it refuses a context that holds no mask, and one that holds a mask
    // under another output, another calibration or another authorization than the frame's, each with one
    // status and message, and leaves the context as it was: the frame whose names the context holds is
    // pruned after them. The game has the turned output's mask saved throughout, and the frame of the
    // first refusal is one playback's reader takes. None of this reads the game: every call is answered
    // while this holds the artifacts' lock, behind which a load waits.
    const std::string unfilled = "Saved rink pruning requires a context that holds the frame's saved mask";
    const auto empty_context = context({});
    const auto dropped_context = context({});
    NvDsFrameMeta* other_calibration_frame = nvds_acquire_frame_meta_from_pool(live_batch);
    other_calibration_frame->base_meta.batch_meta = live_batch;
    nvds_add_frame_meta_to_batch(live_batch, other_calibration_frame);
    other_calibration_frame->source_frame_width = other_calibration_frame->pipeline_width = 64;
    other_calibration_frame->source_frame_height = other_calibration_frame->pipeline_height = 64;
    // A context that holds the frame's names and no mask: playback's reader filled it, and the mask went.
    NvDsFrameMeta* dropped_frame = frame_of(*turned, "dropped");
    const auto filled_then_dropped = hm::fieldmask::ProcessPlayedFrame(dropped_frame, dropped_context.get());
    dropped_context->detection_u8_mask.release();
    struct Unfilled {
      const char* what;
      NvDsFrameMeta* frame;
      DsFieldMaskCtx* context;
      absl::Status status;
    };
    std::vector<Unfilled> unfilled_calls{
        {"a context that holds no mask", frame_of(*turned, {}), empty_context.get(), {}},
        {"a context whose mask is gone", dropped_frame, dropped_context.get(), {}},
        {"a mask held for another output", frame_of(*back, "again"), playing.get(), {}},
        {"a mask held for another calibration", other_calibration_frame, playing.get(), {}},
        {"a mask held under another authorization", frame_of(*turned, {}), playing.get(), {}}};
    NvDsFrameMeta* held_frame = frame_of(*turned, "again");
    absl::Status held_names;
    bool refused_unread = false;
    if (!hm::stitching::add_stitched_output_generation_meta(
            other_calibration_frame, *turned, "again", {}, "another-calibration"))
      std::abort();
    {
      auto artifacts = hm::stitching::HuginProject::RecoverAndLock(tmpdir);
      if (!artifacts.ok())
        return 47;
      auto answered = std::async(std::launch::async, [&] {
        for (Unfilled& call : unfilled_calls)
          call.status = DsFieldMaskProcessSavedFrame(call.frame, call.context);
        held_names = DsFieldMaskProcessSavedFrame(held_frame, playing.get());
      });
      refused_unread = answered.wait_for(std::chrono::seconds(2)) == std::future_status::ready;
      artifacts->reset();
      answered.get();
    }
    bool refused = filled_then_dropped.ok() && refused_unread && held_names.ok();
    for (const Unfilled& call : unfilled_calls)
      refused = refused && absl::IsFailedPrecondition(call.status) && call.status.message() == unfilled;
    nvds_destroy_batch_meta(live_batch);
    if (!held) {
      std::cerr << "A frame of the output whose mask the context holds must take it without reading the game: "
                << "answered under the artifacts' lock " << unread << ", without an authorization " << unnamed
                << ", under another " << renamed << '\n';
      return 42;
    }
    if (!refused) {
      std::cerr << "The shared reader must refuse a context that is not filled for the frame, and load nothing: "
                << "answered under the artifacts' lock " << refused_unread << ", the fill that was dropped "
                << filled_then_dropped << ", the frame whose names the context holds " << held_names;
      for (const Unfilled& call : unfilled_calls)
        std::cerr << ", " << call.what << " " << call.status;
      std::cerr << '\n';
      return 48;
    }
  }

  {
    std::ofstream config(tmpdir / "_hockeymon/config.yaml");
    config << "stitching:\n"
              "  rink_mask_frame_time: auto\n"
              "hstream_ui:\n"
              "  stitching_calibration:\n"
              "    status: pending\n"
              "    artifacts_invalidated: false\n"
              "    invalidation_id: newer-fieldmask-run\n";
  }
  fs::remove(mask_path);
  setenv("HSTREAM_CALIBRATION_INVALIDATION_ID", "stale-fieldmask-run", /*overwrite=*/1);
  DsFieldMaskCtx* stale_ctx = DsFieldMaskCtxInit(&params);
  unsetenv("HSTREAM_CALIBRATION_INVALIDATION_ID");
  if (!stale_ctx) {
    std::cerr << "DsFieldMaskCtxInit returned nullptr for supersession test" << std::endl;
    DsFieldMaskCtxDeinit(ctx);
    nvds_destroy_batch_meta(batch_meta);
    return 9;
  }
  const absl::Status superseded_status =
      DsFieldMaskProcessFrame(&surface, /*frame_index=*/0, frame_meta, stale_ctx, /*draw=*/false);
  const absl::Status repeated_superseded_status =
      DsFieldMaskProcessFrame(nullptr, /*frame_index=*/0, frame_meta, stale_ctx, /*draw=*/false);
  DsFieldMaskCtxDeinit(stale_ctx);
  const auto superseded_config = [&]() {
    std::ifstream input(tmpdir / "_hockeymon/config.yaml");
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
  }();
  if (!superseded_status.ok() || !repeated_superseded_status.ok() || fs::exists(mask_path) ||
      superseded_config.find("invalidation_id: newer-fieldmask-run") == std::string::npos) {
    std::cerr << "Superseded field-mask fallback must wait for a newer frame generation without publishing rink "
                 "artifacts: "
              << superseded_status << ", repeated: " << repeated_superseded_status << std::endl;
    DsFieldMaskCtxDeinit(ctx);
    nvds_destroy_batch_meta(batch_meta);
    return 10;
  }

  DsFieldMaskCtxDeinit(ctx);
  nvds_destroy_batch_meta(batch_meta);
  return 0;
}
