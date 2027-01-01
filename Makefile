TOPDIR := $(shell pwd)
# Bazelisk starts Bazel through tools/bazel, which gives it one PATH whatever
# this shell's is. A Bazel binary named here directly keeps this shell's.
BAZEL ?= bazelisk
BUILD_CONFIG ?= opt
HOST_OS_VERSION := $(shell . /etc/os-release 2>/dev/null && printf '%s' "$$VERSION_ID")
AMD_GSTREAMER_CACHE_ROOT ?= $(HOME)/.hstream
AMD_GSTREAMER_RECIPE_REVISION ?= $(if $(filter 26.04,$(HOST_OS_VERSION)),3,2)
AMD_GSTREAMER_PREFIX ?= $(AMD_GSTREAMER_CACHE_ROOT)/gstva-$(HOST_OS_VERSION)-r$(AMD_GSTREAMER_RECIPE_REVISION)
AMD_MIGRAPHX_RECIPE_REVISION ?= 1
AMD_MIGRAPHX_PREFIX ?= $(AMD_GSTREAMER_CACHE_ROOT)/migraphx-core-r$(AMD_MIGRAPHX_RECIPE_REVISION)
ROCM_PATH ?= $(shell if [ -x /opt/rocm/bin/hipcc ]; then printf '%s' /opt/rocm; else for rocm_root in /opt/rocm-*; do if [ -x "$$rocm_root/bin/hipcc" ]; then printf '%s' "$$rocm_root"; break; fi; done; fi)
ROCM_REPO_ENV := $(if $(strip $(ROCM_PATH)),--repo_env=ROCM_PATH="$(ROCM_PATH)",) \
	$(if $(strip $(MIGRAPHX_PATH)),--repo_env=MIGRAPHX_PATH="$(MIGRAPHX_PATH)",)

# Forward `make -j N` to Bazel as --jobs=N. GNU make normalizes -jN/-j N/--jobs=N
# into a single "-jN" word in MAKEFLAGS; a bare "-j" (unlimited) maps to Bazel's
# "auto". Override directly with `make BAZEL_JOBS=16 ...`; with neither, Bazel
# keeps its own default.
MAKE_JOBS_FLAG := $(firstword $(filter -j%,$(MAKEFLAGS)))
BAZEL_JOBS ?= $(if $(MAKE_JOBS_FLAG),$(or $(patsubst -j%,%,$(MAKE_JOBS_FLAG)),auto),)
BAZEL_JOBS_FLAG := $(if $(strip $(BAZEL_JOBS)),--jobs=$(strip $(BAZEL_JOBS)),)
AMD_GSTREAMER_BUILD_JOBS ?= $(if $(filter auto,$(BAZEL_JOBS)),8,$(or $(BAZEL_JOBS),8))
JETSON_SYSROOT ?= /opt/jetson-sysroot
HOST_ARCH := $(shell uname -m)
IS_JETSON_HOST := $(shell \
	if [ -f /etc/nv_tegra_release ]; then \
		echo 1; \
	elif [ -r /proc/device-tree/compatible ] && tr '\0' '\n' < /proc/device-tree/compatible | grep -qi tegra; then \
		echo 1; \
	else \
		echo 0; \
	fi)

HOST_PLATFORM_FLAGS :=
ifeq ($(HOST_ARCH),aarch64)
ifeq ($(IS_JETSON_HOST),0)
HOST_PLATFORM_FLAGS := --config=arm64
endif
endif
HOST_CUDA_FLAGS := $(shell scripts/bazel_cuda_host_config.sh 2>/dev/null)
TARGET_UBUNTU ?= $(shell . /etc/os-release 2>/dev/null && printf '%s' "$$VERSION_ID")
DEB_OUTPUT_DIR ?= $(TOPDIR)/dist/ubuntu$(TARGET_UBUNTU)
PACKAGE_VERSION ?=
JETSON_DEB_HOST ?= stubby
export JETSON_QT ?= 0
JETSON_DEB_OUTPUT_DIR ?= $(TOPDIR)/dist/jetson
WINDOWS_INSTALLER_OUTPUT_DIR ?= $(TOPDIR)/dist/windows
WINDOWS_INSTALLER_VERSION ?=
WINDOWS_INSTALLER_REPOSITORY ?= cjolivier01/HockeyMONStream
WINDOWS_SIGNING_PKCS12 ?=
WINDOWS_SIGNING_PASSWORD_FILE ?=
WINDOWS_SIGNING_CA_FILE ?=
WINDOWS_SIGNING_TIMESTAMP_URL ?= http://timestamp.digicert.com

all: print_targets

.PHONY: amd-kernels test-amd-kernels test-amd-video test-amd-import test-amd-inference test-amd-tracking test-amd-driver-interop

amd-kernels:
	$(BAZEL) build --config=$(BUILD_CONFIG) --config=rocm $(ROCM_REPO_ENV) $(BAZEL_JOBS_FLAG) //src/libs/gpu:portable_gpu_tests //src/libs/player_analytics/runtime:semantic_gpu_test

test-amd-kernels:
	$(BAZEL) test --config=$(BUILD_CONFIG) --config=rocm $(ROCM_REPO_ENV) $(BAZEL_JOBS_FLAG) --local_test_jobs=1 --test_output=errors //src/libs/gpu:portable_gpu_tests

# bazel/backend.bzl: a target only one backend has says so, and a build leaves it
# out of the other. Everything a ROCm build has needs no NVIDIA SDK.
.PHONY: build-rocm test-rocm check-target-kinds-rocm check-target-kinds-cuda

build-rocm:
	$(BAZEL) build --config=$(BUILD_CONFIG) --config=rocm $(ROCM_REPO_ENV) $(HOST_PLATFORM_FLAGS) $(BAZEL_JOBS_FLAG) //...

test-rocm:
	$(BAZEL) test --config=$(BUILD_CONFIG) --config=rocm $(ROCM_REPO_ENV) $(HOST_PLATFORM_FLAGS) $(BAZEL_JOBS_FLAG) --test_env=HOME --test_output=errors //...

# What each configuration leaves out is exactly what is tagged for the other backend.
check-target-kinds-rocm:
	scripts/check_target_kinds.py rocm --bazel "$(BAZEL)" --config=$(BUILD_CONFIG) --config=rocm $(ROCM_REPO_ENV) $(HOST_PLATFORM_FLAGS)

check-target-kinds-cuda:
	scripts/check_target_kinds.py cuda --bazel "$(BAZEL)" --config=$(BUILD_CONFIG) $(HOST_PLATFORM_FLAGS) $(HOST_CUDA_FLAGS)

.PHONY: private-amd-gstreamer print-amd-gstreamer-prefix

print-amd-gstreamer-prefix:
	@realpath -m -- "$(AMD_GSTREAMER_PREFIX)"

private-amd-gstreamer:
	scripts/build_amd_gstreamer.sh --ensure "$(AMD_GSTREAMER_PREFIX)" "$(AMD_GSTREAMER_BUILD_JOBS)"

# The MIGraphX core that loads its GPU module privately. Built only for the SDK
# release the recipe covers; elsewhere this reports that and succeeds.
.PHONY: private-amd-migraphx

private-amd-migraphx:
	@if [ -z "$(strip $(or $(MIGRAPHX_PATH),$(ROCM_PATH)))" ]; then \
		echo "No ROCm SDK found; set ROCM_PATH=/path/to/rocm." >&2; \
		exit 2; \
	fi
	scripts/build_amd_migraphx.sh --ensure "$(or $(MIGRAPHX_PATH),$(ROCM_PATH))" "$(AMD_MIGRAPHX_PREFIX)" "$(AMD_GSTREAMER_BUILD_JOBS)"

test-amd-video: private-amd-gstreamer
	"$(AMD_GSTREAMER_PREFIX)/run" $(BAZEL) test --config=$(BUILD_CONFIG) --config=rocm $(ROCM_REPO_ENV) $(BAZEL_JOBS_FLAG) --local_test_jobs=1 --test_env=LD_LIBRARY_PATH --test_env=GST_PLUGIN_PATH_1_0 --test_output=errors //src/libs/gpu/vaapi:va_hip_frame_test //src/libs/gpu/vaapi:va_import_test //src/libs/gpu/vaapi:va_decode_conversion_test //src/libs/program:va_sink_conversion_test //src/libs/program:va_program_bridge_test //src/libs/program:va_camera_encode_graph_test //src/libs/program:saved_stitcher_graph_test //src/libs/program:amd_stitched_playback_test //src/libs/program:preview_capture_graph_test //src/gst-plugins/gst-videoprep/playcropper:scoreboard_camera_test //src/gst-plugins/gst-videoprep/playcropper:playcropper_player_overlay_test //src/libs/scoreboard:scoreboard_warp_cuda_test //src/libs/gpu/vaapi:va_video_reader_test //src/libs/gpu/vaapi:va_video_playlist_test //src/libs/gpu/vaapi:va_stereo_video_test //src/libs/media:stereo_frame_plan_test //src/libs/media:mp4_video_track_test //src/libs/gpu/vaapi:va_probe_descriptors_test //src/libs/detection:va_detector_image_test //src/libs/program:va_program_sink_test //src/libs/program:va_program_paced_preview_test //src/libs/program:va_program_output_test //src/libs/program:va_program_p010_output_test //src/libs/program:va_program_preview_test //src/libs/program:va_program_p010_preview_test //src/libs/program:encoded_colorimetry_test //src/gst-plugins/gst-dsxvideoconvert/hip:packed_resample_test //src/gst-plugins/gst-dsxvideoconvert/hip:decode_element_test //src/gst-plugins/gst-dsxvideoconvert/hip:va_stereo_mux_graph_test //src/libs/program:va_stereo_source_element_graph_test //src/apps/hstream-cli:amd_stitched_source_graph_test //src/apps/hstream-cli:amd_seek_steps_graph_test //src/apps/hstream-cli:amd_reader_ahead_graph_test //src/gst-plugins/gst-dsxvideoconvert/hip:pass_through_test //src/apps/hstream-cli:amd_cropper_bin_graph_test //src/apps/hstream-cli:amd_archive_sinks_graph_test //src/apps/hstream-cli:amd_preview_outputs_graph_test

# The manual AMD hardware tests that import VA surfaces and are in no other
# target: the rink map, which draws on its output frame, and the scoreboard
# camera, which takes the VA device of the HIP GPU as an argument.
AMD_RENDER_NODE ?= $(shell for node in /sys/class/drm/renderD*; do if [ "$$(basename "$$(readlink "$$node/device/driver")")" = amdgpu ]; then printf '/dev/dri/%s' "$$(basename "$$node")"; break; fi; done)

test-amd-import: private-amd-gstreamer
	@if [ -z "$(strip $(AMD_RENDER_NODE))" ]; then echo "No AMD render node found; set AMD_RENDER_NODE=/dev/dri/renderDN." >&2; exit 2; fi
	"$(AMD_GSTREAMER_PREFIX)/run" $(BAZEL) test --config=$(BUILD_CONFIG) --config=rocm $(ROCM_REPO_ENV) $(BAZEL_JOBS_FLAG) --local_test_jobs=1 --test_env=LD_LIBRARY_PATH --test_env=GST_PLUGIN_PATH_1_0 --test_output=errors //src/libs/gpu/vaapi:va_import_test //src/gst-plugins/gst-rink-map:rink_map_gpu_test
	"$(AMD_GSTREAMER_PREFIX)/run" $(BAZEL) test --config=$(BUILD_CONFIG) --config=rocm $(ROCM_REPO_ENV) $(BAZEL_JOBS_FLAG) --local_test_jobs=1 --test_env=LD_LIBRARY_PATH --test_env=GST_PLUGIN_PATH_1_0 --test_output=errors --test_arg=--va --test_arg=$(AMD_RENDER_NODE) //src/libs/scoreboard:camera_decoder_test //src/libs/scoreboard:camera_seek_test

test-amd-inference:
	$(BAZEL) test --config=$(BUILD_CONFIG) --config=rocm $(ROCM_REPO_ENV) $(BAZEL_JOBS_FLAG) --local_test_jobs=1 --test_env=LD_LIBRARY_PATH --test_output=errors //src/libs/gpu/migraphx:session_test //src/libs/detection:gpu_test //src/libs/detection:postprocess_test //src/libs/detection:hip_detector_failure_test //src/apps/hstream-cli:amd_program_bins_graph_test //src/apps/hstream-cli:amd_model_preparation_graph_test

test-amd-tracking:
	$(BAZEL) test --config=$(BUILD_CONFIG) --config=rocm $(ROCM_REPO_ENV) $(BAZEL_JOBS_FLAG) --test_output=errors //src/libs/tracking:native_tracker_test //src/libs/tracking:program_tracking_test //src/libs/detection:rink_detection_mask_test //src/gst-plugins/gst-hmtracker:panorama_tracker_test

test-amd-driver-interop:
	$(BAZEL) test --config=$(BUILD_CONFIG) --config=rocm $(ROCM_REPO_ENV) $(BAZEL_JOBS_FLAG) --local_test_jobs=1 --test_env=LD_LIBRARY_PATH --test_env=GST_PLUGIN_PATH_1_0 --test_output=errors //src/libs/gpu/migraphx:mesa_inference_first_test //src/libs/gpu/migraphx:mesa_graphics_first_test

.PHONY: all print_targets perf perf-rocm debug test clean distclean expunge x86_64 arm64 jetson jetson-qt gstdebug private-amd-gstreamer private-amd-migraphx \
	hstream-job hstream-process-guard hstream-runtime-worker hstream-finalize hstream-calibration-export hstream-model-prepare hstream-prepared-model-validate hstream-model-infer hstream-cli run-hstream-cli hstream-ui hstream-web-job hstream-experiment-task hstream-workflow run-hstream-ui \
	hstream-shifts \
	hstream-assets video-player run-video-player yolo-custom-lib hstream-gst-plugins qualify-native-onnx \
	deb deb-ubuntu24 deb-ubuntu26 deb-jetson deploy deploy-light undeploy wsl-deb windows-installer publish publish-dry-run delete-release \
	deepstream-deb deepstream-deb-ubuntu24 deepstream-deb-ubuntu26

perf:
	$(BAZEL) build --config=opt $(HOST_PLATFORM_FLAGS) $(HOST_CUDA_FLAGS) $(BAZEL_JOBS_FLAG) //...

perf-rocm: private-amd-gstreamer private-amd-migraphx
	$(BAZEL) build --config=opt --config=rocm $(ROCM_REPO_ENV) $(HOST_PLATFORM_FLAGS) $(BAZEL_JOBS_FLAG) \
		//src/apps/hstream-cli:hstream-cli \
		//src/apps/hstream-ui:hstream-ui \
		//src/apps/hstream-ui:hstream-experiment-task \
		//src/apps/hstream-shifts:hstream-shifts \
		//src/apps/hstream-shifts:hstream-shifts-scan

debug:
	$(BAZEL) build --config=debug $(HOST_PLATFORM_FLAGS) $(HOST_CUDA_FLAGS) $(BAZEL_JOBS_FLAG) //...

gstdebug:
	$(BAZEL) build --config=gstdebug $(HOST_PLATFORM_FLAGS) $(HOST_CUDA_FLAGS) $(BAZEL_JOBS_FLAG) //...

x86_64:
	$(BAZEL) build --config=opt --cpu=k8 $(HOST_CUDA_FLAGS) $(BAZEL_JOBS_FLAG) //...

arm64:
	@if [ "$(HOST_ARCH)" != "aarch64" ]; then \
		echo "arm64 target is for native non-Jetson arm64/SBSA hosts (for example GB300)." >&2; \
		exit 1; \
	fi
	$(BAZEL) build --config=opt --config=arm64 $(BAZEL_JOBS_FLAG) //...

jetson jetson-qt:
	@if [ "$(HOST_ARCH)" = "aarch64" ] && [ ! -e "$(JETSON_SYSROOT)" ]; then \
		echo "Creating symlink $(JETSON_SYSROOT) -> / for native Jetson build"; \
		sudo ln -sfn / "$(JETSON_SYSROOT)"; \
	fi
	@if [ "$(HOST_ARCH)" != "aarch64" ] && [ ! -d "$(JETSON_SYSROOT)/usr/include" ]; then \
		echo "Jetson sysroot not found at $(JETSON_SYSROOT). Run JETSON_HOST=<user@jetson> scripts/sync_jetson_sysroot.sh [DEST]." >&2; \
		exit 1; \
	fi
	$(BAZEL) build --config=$@ --action_env=JETSON_SYSROOT=$(JETSON_SYSROOT) --define=JETSON_SYSROOT=$(JETSON_SYSROOT) $(BAZEL_JOBS_FLAG) //...

test:
	$(BAZEL) test --config=opt $(HOST_PLATFORM_FLAGS) $(HOST_CUDA_FLAGS) $(BAZEL_JOBS_FLAG) //...

qualify-native-onnx:
	scripts/qualify_native_onnx.sh

hstream-cli:
	$(BAZEL) build --config=$(BUILD_CONFIG) $(HOST_PLATFORM_FLAGS) $(HOST_CUDA_FLAGS) $(BAZEL_JOBS_FLAG) //src/apps/hstream-cli:hstream-cli

# Build the native CLI, then benchmark its three seam modes, or
# its detector models and precisions, on a private copy of a calibrated game.
# Export the game ID instead of embedding it in shell syntax. BENCHMARK_ARGS
# carries additional explicitly supplied flags.
export GAME_ID GPU_TYPE BAZEL BAZEL_JOBS
BENCHMARK_ARGS ?=
.PHONY: benchmark-stitching benchmark-decode benchmark-detection benchmark-stitching-only
benchmark-stitching benchmark-decode benchmark-detection benchmark-stitching-only: export ROCM_PATH := $(ROCM_PATH)
benchmark-stitching benchmark-decode benchmark-detection benchmark-stitching-only: export MIGRAPHX_PATH := $(MIGRAPHX_PATH)
benchmark-decode:
	@test -n "$$GAME_ID" || { echo 'Usage: make benchmark-decode GAME_ID=<game> [GPU_TYPE=amd|nvidia]' >&2; exit 2; }
	@python3 scripts/benchmark_decode.py --build --game-id "$$GAME_ID" $(BENCHMARK_ARGS)

benchmark-stitching:
	@test -n "$$GAME_ID" || { echo 'Usage: make benchmark-stitching GAME_ID=<game>' >&2; exit 2; }
	@python3 scripts/benchmark_stitching.py --build --game-id "$$GAME_ID" $(BENCHMARK_ARGS)

benchmark-stitching-only:
	@test -n "$$GAME_ID" || { echo 'Usage: make benchmark-stitching-only GAME_ID=<game> [GPU_TYPE=amd|nvidia]' >&2; exit 2; }
	@python3 scripts/benchmark_stitching.py --build --stitching-only --game-id "$$GAME_ID" $(BENCHMARK_ARGS)

benchmark-detection:
	@test -n "$$GAME_ID" || { echo 'Usage: make benchmark-detection GAME_ID=<game> [GPU_TYPE=amd|nvidia]' >&2; exit 2; }
	@python3 scripts/benchmark_detection.py --build --game-id "$$GAME_ID" $(BENCHMARK_ARGS)

hstream-finalize:
	$(BAZEL) build --config=$(BUILD_CONFIG) $(HOST_PLATFORM_FLAGS) $(HOST_CUDA_FLAGS) $(BAZEL_JOBS_FLAG) //src/apps/hstream-finalize:hstream-finalize

hstream-job:
	$(BAZEL) build --config=$(BUILD_CONFIG) $(HOST_PLATFORM_FLAGS) $(HOST_CUDA_FLAGS) $(BAZEL_JOBS_FLAG) //src/apps/hstream-job:hstream-job

hstream-process-guard:
	$(BAZEL) build --config=$(BUILD_CONFIG) $(HOST_PLATFORM_FLAGS) $(HOST_CUDA_FLAGS) $(BAZEL_JOBS_FLAG) //src/apps/hstream-process-guard:hstream-process-guard

hstream-runtime-worker:
	$(BAZEL) build --config=$(BUILD_CONFIG) $(HOST_PLATFORM_FLAGS) $(HOST_CUDA_FLAGS) $(BAZEL_JOBS_FLAG) //src/apps/hstream-runtime-worker:hstream-runtime-worker

hstream-calibration-export:
	$(BAZEL) build --config=$(BUILD_CONFIG) $(HOST_PLATFORM_FLAGS) $(HOST_CUDA_FLAGS) $(BAZEL_JOBS_FLAG) //src/apps/hstream-calibration-export:hstream-calibration-export

hstream-prepared-model-validate:
	$(BAZEL) build --config=$(BUILD_CONFIG) $(HOST_PLATFORM_FLAGS) $(HOST_CUDA_FLAGS) $(BAZEL_JOBS_FLAG) //src/apps/hstream-prepared-model-validate:hstream-prepared-model-validate

hstream-model-prepare:
	$(BAZEL) build --config=$(BUILD_CONFIG) $(HOST_PLATFORM_FLAGS) $(HOST_CUDA_FLAGS) $(BAZEL_JOBS_FLAG) //src/apps/hstream-model-prepare:hstream-model-prepare

hstream-model-infer:
	$(BAZEL) build --config=$(BUILD_CONFIG) $(HOST_PLATFORM_FLAGS) $(HOST_CUDA_FLAGS) $(BAZEL_JOBS_FLAG) //src/apps/hstream-model-infer:hstream-model-infer

hstream-assets:
	$(BAZEL) build --config=opt $(HOST_PLATFORM_FLAGS) $(HOST_CUDA_FLAGS) $(BAZEL_JOBS_FLAG) //src/apps/hstream-assets:hstream-assets

hstream-ui:
	$(BAZEL) build --config=$(BUILD_CONFIG) $(HOST_PLATFORM_FLAGS) $(HOST_CUDA_FLAGS) $(BAZEL_JOBS_FLAG) //src/apps/hstream-ui:hstream-ui

hstream-experiment-task:
	$(BAZEL) build --config=$(BUILD_CONFIG) $(HOST_PLATFORM_FLAGS) $(HOST_CUDA_FLAGS) $(BAZEL_JOBS_FLAG) //src/apps/hstream-ui:hstream-experiment-task

hstream-workflow: hstream-experiment-task
	$(BAZEL) test --config=$(BUILD_CONFIG) $(HOST_PLATFORM_FLAGS) $(HOST_CUDA_FLAGS) $(BAZEL_JOBS_FLAG) //scripts:workflow_graph_test //scripts:workflow_controller_test //scripts:workflow_slurm_test //scripts:workflow_files_test //src/libs/runtime_worker:runtime_worker_test //src/libs/common:process_guard_deadline_test //scripts:workflow_local_test

hstream-web-job:
	$(BAZEL) build --config=$(BUILD_CONFIG) $(HOST_PLATFORM_FLAGS) $(HOST_CUDA_FLAGS) $(BAZEL_JOBS_FLAG) //src/apps/hstream-ui:hstream-web-job

# The shift-video tool needs no GPU. An AMD host, which has no package, gets it from perf-rocm.
# It is two programs in one directory: the tool, and hstream-shifts-scan, which the tool starts for `scan` and
# for the scan of `detect`.
hstream-shifts:
	$(BAZEL) build --config=$(BUILD_CONFIG) $(HOST_PLATFORM_FLAGS) $(HOST_CUDA_FLAGS) $(BAZEL_JOBS_FLAG) //src/apps/hstream-shifts:hstream-shifts //src/apps/hstream-shifts:hstream-shifts-scan

yolo-custom-lib:
	$(BAZEL) build --config=opt $(HOST_PLATFORM_FLAGS) $(HOST_CUDA_FLAGS) $(BAZEL_JOBS_FLAG) //src/libs/nvdsinfer_custom_impl_Yolo:nvdsinfer_custom_impl_Yolo

hstream-gst-plugins:
	$(BAZEL) build --config=opt $(HOST_PLATFORM_FLAGS) $(HOST_CUDA_FLAGS) $(BAZEL_JOBS_FLAG) \
		//src/gst-plugins/gst-dsxvideoconvert:libgstdsxvideoconvert.so \
		//src/gst-plugins/gst-videoprep:libnvdsgst_videoprep.so \
		//src/gst-plugins/gst-playtracker:libgstplaytracker.so \
		//src/gst-plugins/gst-fieldmask:libnvdsgst_dsfieldmask.so

run-hstream-cli: hstream-cli
	bazel-bin/src/apps/hstream-cli/hstream-cli \
		-c configs/ds_hockey_configure_stitching.yaml \
		-c configs/ds_hockey_app_config.yaml \
		--enable-sources=URI-MULTIPLE \
		--enable-sinks=RENDER \
		--options=pipeline.hmaudio.enable=1

run-hstream-ui: hstream-ui
	bazel-bin/src/apps/hstream-ui/hstream-ui

video-player:
	$(BAZEL) build --config=opt $(HOST_PLATFORM_FLAGS) $(HOST_CUDA_FLAGS) $(BAZEL_JOBS_FLAG) //src/apps/video-player:video-player

run-video-player: video-player
	bazel-bin/src/apps/video-player/video-player --help

deb:
	@echo "Debian package output directory: $(DEB_OUTPUT_DIR)"
	scripts/make_deb_docker.sh --target-ubuntu=$(TARGET_UBUNTU) --output-dir="$(DEB_OUTPUT_DIR)" $(if $(PACKAGE_VERSION),--version="$(PACKAGE_VERSION)",) $(if $(DEEPSTREAM_DEB),--deepstream-deb="$(DEEPSTREAM_DEB)",)

deb-ubuntu24:
	$(MAKE) deb TARGET_UBUNTU=24.04

deb-ubuntu26:
	$(MAKE) deb TARGET_UBUNTU=26.04

deepstream-deb:
	scripts/make_deepstream_deb.sh --target-ubuntu=$(TARGET_UBUNTU) --output-dir="$(DEB_OUTPUT_DIR)" $(if $(DEEPSTREAM_DEB),--deepstream-deb="$(DEEPSTREAM_DEB)",)

deepstream-deb-ubuntu24:
	$(MAKE) deepstream-deb TARGET_UBUNTU=24.04

deepstream-deb-ubuntu26:
	$(MAKE) deepstream-deb TARGET_UBUNTU=26.04

deb-jetson:
	@echo "Jetson Debian package output directory: $(JETSON_DEB_OUTPUT_DIR)"
	scripts/make_deb_jetson.sh --host="$(JETSON_DEB_HOST)" --output-dir="$(JETSON_DEB_OUTPUT_DIR)" $(if $(PACKAGE_VERSION),--version="$(PACKAGE_VERSION)",)

deploy: NODES ?= $(shell hostname)
deploy:
	@if [ -z "$(strip $(NODES))" ]; then \
		echo 'ERROR: NODES is required. Usage: make deploy NODES=monster,stubby,mini' >&2; \
		exit 2; \
	fi
	NODES="$(NODES)" \
	PACKAGE_VERSION="$(PACKAGE_VERSION)" \
	DEEPSTREAM_DEB="$(DEEPSTREAM_DEB)" \
	DEPLOY_DEEPSTREAM="$(if $(DEPLOY_DEEPSTREAM),$(DEPLOY_DEEPSTREAM),1)" \
	DEPLOY_OUTPUT_DIR="$(if $(DEPLOY_OUTPUT_DIR),$(DEPLOY_OUTPUT_DIR),$(TOPDIR)/dist)" \
	scripts/deploy.sh

# Same deployment without touching any node's DeepStream.  Equivalent to
# make deploy DEPLOY_DEEPSTREAM=0, which an operator can also pass directly.
deploy-light: NODES ?= $(shell hostname)
deploy-light:
	$(MAKE) deploy NODES="$(NODES)" DEPLOY_DEEPSTREAM=0

undeploy:
	@if [ -z "$(strip $(NODES))" ]; then \
		echo 'ERROR: NODES is required. Usage: make undeploy NODES=monster,stubby,mini' >&2; \
		exit 2; \
	fi
	NODES="$(NODES)" scripts/deploy.sh --undeploy

# EXCLUDE reaches the script through the environment, not the recipe text, so
# the shell never evaluates an operator's value: as a command-line argument,
# EXCLUDE='x`cmd`' would run cmd and EXCLUDE='jetson" --help "' would inject a
# second option.
publish: export HSTREAM_RELEASE_EXCLUDE = $(EXCLUDE)
publish:
	scripts/publish_release.sh

publish-dry-run: export HSTREAM_RELEASE_EXCLUDE = $(EXCLUDE)
publish-dry-run:
	scripts/publish_release.sh --dry-run

delete-release:
	@if [ -z "$(or $(RELEASE_TAG),$(VERSION))" ]; then \
		echo 'Usage: make delete-release RELEASE_TAG=v0.1.0' >&2; \
		exit 2; \
	fi
	scripts/delete_release.sh "$(or $(RELEASE_TAG),$(VERSION))"

wsl-deb: deb

windows-installer:
	WINDOWS_SIGNING_PKCS12="$(WINDOWS_SIGNING_PKCS12)" \
	WINDOWS_SIGNING_PASSWORD_FILE="$(WINDOWS_SIGNING_PASSWORD_FILE)" \
	WINDOWS_SIGNING_CA_FILE="$(WINDOWS_SIGNING_CA_FILE)" \
	WINDOWS_SIGNING_TIMESTAMP_URL="$(WINDOWS_SIGNING_TIMESTAMP_URL)" \
	scripts/make_windows_installer.sh \
		--output-dir="$(WINDOWS_INSTALLER_OUTPUT_DIR)" \
		--repository="$(WINDOWS_INSTALLER_REPOSITORY)" \
		$(if $(WINDOWS_INSTALLER_VERSION),--version="$(WINDOWS_INSTALLER_VERSION)",)

clean:
	$(BAZEL) clean

distclean expunge:
	$(BAZEL) clean --expunge

print_targets:
	@printf '%s\n' \
		"Available make targets (run 'make <target>'):" \
		'' \
		"'make -j N <target>' forwards N to Bazel as --jobs=N (bare -j means --jobs=auto);" \
		'override directly with BAZEL_JOBS=N.' \
		'' \
		'Build Outputs' \
		'-------------' \
		'perf           Build everything with --config=opt (auto-adds arm64/Blackwell host flags when needed).' \
		'perf-rocm      Build the optimized AMD CLI, desktop UI, experiment task, and shift-video tool.' \
		'private-amd-gstreamer Build or reuse the private patched AMD VA runtime.' \
		'private-amd-migraphx Build or reuse the private MIGraphX core where the SDK needs one.' \
		'debug          Build everything with --config=debug (auto-adds Blackwell host flags when needed).' \
		'gstdebug       Build debug with extra GStreamer debug defines (--config=gstdebug).' \
		'x86_64         Build optimized for x86_64 (--cpu=k8, auto-adds Blackwell host flags when needed).' \
		'arm64          Build optimized for native non-Jetson arm64/SBSA hosts (--config=arm64).' \
		'jetson         Build optimized for Jetson (--config=jetson, needs $(JETSON_SYSROOT)).' \
		'jetson-qt      Build for Jetson with Qt applications (--config=jetson-qt, needs Qt 6 development packages).' \
		'amd-kernels    Build the portable GPU kernels and tests with native HIP/ROCm (see docs/amd-gpu.md).' \
		'yolo-custom-lib Build //src/libs/nvdsinfer_custom_impl_Yolo:nvdsinfer_custom_impl_Yolo.' \
		'hstream-gst-plugins Build the four HStream-owned GStreamer plugins.' \
		'' \
		'Apps' \
		'----' \
		'hstream-job   Build the standalone job script exporter.' \
		'hstream-runtime-worker Build the generic Slurm runtime worker.' \
		'hstream-process-guard Build the local process-tree supervisor.' \
		'hstream-finalize Build the headless publisher and cleanup supervisor.' \
		'hstream-calibration-export Build the validated calibration snapshot helper.' \
		'hstream-prepared-model-validate Build the private prepared-model validator.' \
		'hstream-model-prepare Build the native analytics/ReID model preparation helper.' \
		'hstream-model-infer Build the prepared appearance model inference helper.' \
		'hstream-cli   Build //src/apps/hstream-cli:hstream-cli.' \
		'hstream-ui    Build //src/apps/hstream-ui:hstream-ui.' \
		'hstream-web-job Build the headless native web workflow adapter.' \
		'hstream-shifts Build the shift-video tool (finds the shifts of each player in a finished run; keeps rosters, shift lists and corrections; cuts a video for each player, and ranges out of an MP4 without decoding), with hstream-shifts-scan, the program it starts for a scan.' \
		'hstream-experiment-task Build the standalone native workflow task adapter.' \
		'video-player   Build //src/apps/video-player:video-player.' \
		'' \
		'Actions' \
		'-------' \
		'benchmark-decode     Benchmark hardware decode for every selected camera: GAME_ID=<game>.' \
		'benchmark-detection  Benchmark the hockey detectors at FP32, FP16, BF16 and INT8: GAME_ID=<game>.' \
		'benchmark-stitching  Benchmark three seam modes on both stitchers plus decode: GAME_ID=<game>.' \
		'benchmark-stitching-only  Benchmark both stitchers on one repeated GPU pair: GAME_ID=<game>.' \
		'run-hstream-cli  Run hstream-cli with the canonical hockey config (RENDER sink).' \
		'run-hstream-ui   Run the hstream-ui desktop control surface.' \
		'run-video-player  Run video-player --help (smoke check).' \
		'' \
		'Packaging & Deployment' \
		'----------------------' \
		'deb            Build in Docker; write the package under dist/ubuntu<version> (override DEB_OUTPUT_DIR).' \
		'deb-ubuntu24   Build the Ubuntu 24.04 package in Docker (pass DEEPSTREAM_DEB=/path/to/deb if needed).' \
		'deb-ubuntu26   Build the Ubuntu 26.04 package in Docker (output under dist/ubuntu26.04).' \
		'deepstream-deb Prepare the downloaded DeepStream amd64 package for TARGET_UBUNTU (override DEB_OUTPUT_DIR).' \
		'deepstream-deb-ubuntu24 Copy the original DeepStream package to dist/ubuntu24.04.' \
		'deepstream-deb-ubuntu26 Write the dependency-relaxed DeepStream package to dist/ubuntu26.04.' \
		'deb-jetson     Build the Ubuntu 24.04 arm64 package on $(JETSON_DEB_HOST) (output under dist/jetson).' \
		'               Add JETSON_QT=1 to deb-jetson or deploy to include the Qt UI on Jetson.' \
		'deploy         Detect, build, and force-install on comma-separated NODES (default: current hostname).' \
		'deploy-light   Same, but install HStream only and leave each node DeepStream untouched' \
		'               (= make deploy DEPLOY_DEEPSTREAM=0; a desktop package is still built' \
		'               against the DeepStream .deb, so that artifact is still needed here).' \
		'undeploy       Remove HStream from comma-separated NODES without removing DeepStream.' \
		'wsl-deb        Alias for the Ubuntu .deb used by the Windows WSL bootstrapper.' \
		'windows-installer Build the small native Windows/WSL setup .exe on Ubuntu (requires NSIS).' \
		'publish        Build the selected packages, increment the vMAJOR.MINOR.PATCH tag, tag, and publish a GitHub release.' \
		'               Platforms: ubuntu24, ubuntu26, jetson, windows.' \
		'               EXCLUDE=jetson omits one (comma- or space-separated for several).' \
		'publish-dry-run Show the next tag and planned artifacts without building or publishing (honors EXCLUDE).' \
		'delete-release Delete a GitHub release, its assets, and tag (requires RELEASE_TAG=vX.Y.Z and confirmation).' \
		'' \
		'Tests' \
		'-----' \
		'test           Run Bazel tests with --config=opt.' \
		'hstream-workflow Build the task adapter and test the workflow controller.' \
		'qualify-native-onnx Run the non-skippable native/Python ONNX release gate.' \
		'test-amd-kernels Run the shared pixel and preprocessing tests on AMD.' \
		'test-amd-video Run VA/HIP hardware decode, processing and encode tests on AMD.' \
		'test-amd-import Run the VA import suite, the rink map and the scoreboard camera on AMD.' \
		'test-amd-inference Run native MIGraphX and detector preprocessing tests on AMD.' \
		'test-amd-tracking Test the shared rink filter, native tracking and Program camera policy.' \
		'test-amd-driver-interop Test MIGraphX, VA and EGL together (requires isolated SDK loader).' \
		'' \
		'Maintenance & Cleanup' \
		'---------------------' \
		'clean          bazel clean.' \
		'distclean      bazel clean --expunge (also aliased as expunge).' \
		'expunge        Same as distclean.' \
		'' \
		'Meta' \
		'----' \
		'print_targets  Shows this help text.'
