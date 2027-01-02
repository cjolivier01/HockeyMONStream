#include "hstream/src/libs/stitching/GameConfig.h"

#include <iostream>
#include <string>

using namespace hm::stitching;

namespace {
bool expect(bool value, const char* message) {
  if (!value)
    std::cerr << "FAIL: " << message << '\n';
  return value;
}
} // namespace

int main() {
  StitchInputLens lens;
  lens.projection = "full-frame-fisheye";
  lens.optimization = "fixed";
  lens.distortion = {0, 0.0208293582808693, 0};
  lens.center_offset = {-10.102540338009 / 7680, 620.178405843678 / 4320};
  auto parsed = ParseStitchInputLens(SerializeStitchInputLens(lens));
  bool ok = expect(parsed.ok() && *parsed == lens, "optics must round-trip at full precision");
  for (const auto* invalid :
       {"[]",
        "{projection: panini}",
        "{optimization: guess}",
        "{distortion: [0, 1]}",
        "{distortion: [0, .nan, 0]}",
        "{center_offset: [0, 1]}",
        "{typo: 1}"})
    ok &= expect(!ParseStitchInputLens(invalid).ok(), "invalid optics must fail validation");
  const std::string pto =
      "p f19 w1920 h1080 v200 P\"100 -10 -10\"\n"
      "i w7680 h4320 f0 v121.413487813061 a0 b0 c0 d0 e0 r0 p0 y0 n\"left.png\"\n"
      "i w7680 h4320 f0 v=0 a=0 b=0 c=0 d=0 e=0 r0 p0 y0 n\"right.png\"\n"
      "v v0 a0 b0 c0 d0 e0 r0 p0 r1 p1 y1\nv\nc n0 N1 x12 y13 X14 Y15 t0\n"
      "#hugin_optimizerMasterSwitch 1\n";
  auto legacy = ApplyStitchInputLens(pto, {});
  ok &= expect(legacy.ok() && *legacy == pto, "legacy defaults must preserve PTO bytes");
  auto fixed = ApplyStitchInputLens(pto, lens);
  ok &= expect(fixed.ok(), "fixed optics must apply");
  if (fixed.ok()) {
    ok &= expect(
        fixed->find("#hugin_optimizerMasterSwitch 0\n") != std::string::npos &&
            fixed->find("#hugin_optimizerMasterSwitch 1") == std::string::npos,
        "explicit optics must disable the Hugin preset that replaces custom optimizer variables");
    ok &= expect(
        fixed->find("p f19 w1920 h1080 v200 P\"100 -10 -10\"") == 0,
        "input optics must leave the output General Panini projection untouched");
    ok &= expect(
        fixed->find("f3 v121.413487813061") != std::string::npos &&
            fixed->find("d-10.102540338") != std::string::npos && fixed->find("e620.178405843") != std::string::npos &&
            fixed->find("a=0 b=0 c=0 d=0 e=0") != std::string::npos &&
            fixed->find("v r0 p0 r1 p1 y1\nv\n") != std::string::npos && fixed->find("v v0") == std::string::npos,
        "fixed optics must scale center shifts and optimize only camera poses");
  }
  lens.optimization = "refine";
  auto refine = ApplyStitchInputLens(pto, lens);
  ok &= expect(
      refine.ok() && refine->find("#hugin_optimizerMasterSwitch 0\n") != std::string::npos &&
          refine->find("v r0 p0 r1 p1 y1 v0 b0 d0 e0\nv") != std::string::npos,
      "refine must fit FOV, b and center while retaining a and c");
  lens.center_offset = {-0.01, 0.125};
  auto scaled = ApplyStitchInputLens("i w1920 h1080 f0\ni w1920 h1080 f0\n", lens);
  ok &= expect(
      scaled.ok() && scaled->find("d-19.199") != std::string::npos && scaled->find("e135") != std::string::npos,
      "center offsets must scale with source resolution");
  const std::string mixed = "i w1920 h1080 f0 v110\ni w7680 h4320 f0 v=0 d=0 e=0\n";
  const auto unlinked = ApplyStitchInputLens(mixed, lens);
  ok &= expect(
      unlinked.ok() && unlinked->find("v110 d-76.799") != std::string::npos &&
          unlinked->find("e540") != std::string::npos && unlinked->find("e135") != std::string::npos &&
          unlinked->find("=0") == std::string::npos,
      "mixed source dimensions require independent FOV and per-image pixel shifts");
  const auto automatic = ApplyStitchInputLens(mixed, {});
  ok &= expect(
      automatic.ok() && automatic->find("v=0") == std::string::npos &&
          automatic->find("v1 b1 d1 e1") != std::string::npos,
      "automatic mixed-size optics must refine both cameras independently");
  std::vector<std::string> fields{
      "version=25", "source-0-width=7680", "source-0-height=4320", "source-1-width=3840", "source-1-height=2160"};
  auto tagged = fields;
  tagged.front() = "version=29";
  bool oriented = false;
  auto tagged_sizes = ReadStitchSourceSizeSuffix(tagged, &oriented);
  ok &= expect(
      tagged_sizes.ok() && oriented && tagged.front() == "version=21",
      "Tagged camera solve must preserve its display-orientation marker and dimensions");
  auto sizes = ReadStitchSourceSizeSuffix(fields, &oriented);
  ok &= expect(
      sizes.ok() && !oriented && fields == std::vector<std::string>{"version=21"} &&
          CheckStitchSourceSizes(*sizes, {{{7680, 4320}, {3840, 2160}}}).ok() &&
          !CheckStitchSourceSizes(*sizes, {{{3840, 2160}, {7680, 4320}}}).ok(),
      "provenance must bind both decoded sizes in calibration order");
  fields = {"version=24"};
  ok &= expect(!ReadStitchSourceSizeSuffix(fields).ok(), "new provenance requires both source sizes");
  YAML::Node config;
  StitchCameraSelection camera{"gopro-hero-11", 121.413487813061, 90, lens};
  write_stitch_camera_selection(config, camera);
  auto loaded = read_stitch_camera_selection(config);
  ok &= expect(loaded.ok() && *loaded == camera, "camera selection must retain input optics");
  auto changed = camera;
  changed.input_lens.center_offset[1] += 0.01;
  ok &= expect(changed != camera, "lens changes must change calibration ownership");
  camera.input_lens = {};
  write_stitch_camera_selection(config, camera);
  ok &= expect(
      config["stitching"]["input_lens"].IsMap() &&
          read_stitch_camera_selection(config)->input_lens == StitchInputLens{},
      "saving default optics must explicitly override inherited correction");
  std::array<StitchCameraOptics, 2> separate{
      {{125.12273264892974, 70.3657608, lens}, {97.077571333536923, 54.5934677, lens}}};
  separate[0].flip = {true, false};
  separate[1].flip = {false, true};
  separate[0].input_lens.optimization = "fixed";
  separate[1].input_lens.optimization = "refine";
  separate[1].input_lens.distortion[1] = 0.021905029420311552;
  separate[0].input_lens.center_offset = {0.125, -0.125};
  separate[1].input_lens.center_offset = {0.125, -0.125};
  const auto independent = ApplyStitchInputCameras(pto, separate);
  ok &= expect(
      independent.ok() && independent->find("d-960 e-540") != std::string::npos &&
          independent->find("d960 e540") != std::string::npos && independent->find("v=0") == std::string::npos &&
          independent->find("b=0") == std::string::npos &&
          independent->find("v97.077571333536923") != std::string::npos &&
          independent->find("v125.12273264892974") != std::string::npos &&
          independent->find("v r0 p0 r1 p1 y1 v1 b1 d1 e1") != std::string::npos,
      "Separate camera optics must unlink FOV and radial terms while honoring each optimization policy");
  camera.input_cameras = {{"GX010103.MP4", separate[0]}, {"GX010104.MP4", separate[1]}};
  write_stitch_camera_selection(config, camera);
  loaded = read_stitch_camera_selection(config);
  ok &= expect(loaded.ok() && *loaded == camera, "Both source-bound prescriptions must round-trip exactly");
  auto per_camera_controls = camera;
  per_camera_controls.input_cameras.at("GX010103.MP4").configuration = "manual";
  per_camera_controls.input_cameras.at("GX010103.MP4").auto_fov = false;
  per_camera_controls.input_cameras.at("GX010103.MP4").auto_lens = true;
  per_camera_controls.input_cameras.at("GX010103.MP4").frozen = true;
  YAML::Node per_camera_config = YAML::Clone(config);
  write_stitch_camera_selection(per_camera_config, per_camera_controls);
  const auto policies = read_stitch_camera_selection(per_camera_config);
  ok &= expect(
      policies.ok() && policies->same_automation(per_camera_controls, true) &&
          !policies->for_source("GX010103.MP4").automatic_fov() &&
          policies->for_source("GX010103.MP4").automatic_lens() && *policies == camera,
      "Per-camera profile, Auto and frozen controls persist separately from solved geometry");
  auto first_only = WriteStitchInputCameras(per_camera_controls.input_cameras);
  first_only.remove("GX010104.MP4");
  ok &= expect(ReadStitchInputCameras(first_only).ok(), "One camera can be saved while awaiting the second");
  auto changed_shared_defaults = camera;
  changed_shared_defaults.horizontal_fov = 108;
  changed_shared_defaults.vertical_fov = 90;
  changed_shared_defaults.input_lens = {};
  ok &= expect(
      changed_shared_defaults == camera,
      "Unused shared defaults must not invalidate an unchanged source-bound calibration");
  auto neutral = camera;
  neutral.input_cameras = {{"left.mp4", {108, 90, {}}}, {"right.mp4", {108, 90, {}}}};
  ok &= expect(
      !neutral.requires_lens_mapping(),
      "Identical neutral cameras retain OpenCV compatibility despite unused shared defaults");
  neutral.input_cameras.at("right.mp4").horizontal_fov = 109;
  ok &= expect(neutral.requires_lens_mapping(), "Different camera FOV requires the independent mapping backend");
  auto same_shared = camera;
  same_shared.input_cameras.at("GX010104.MP4").horizontal_fov += 1;
  ok &= expect(same_shared != camera, "Changing only the second camera must invalidate calibration ownership");
  config["game"]["videos"]["left"].push_back("GX010104.MP4");
  config["game"]["videos"]["right"].push_back("GX010103.MP4");
  const auto ordered = resolve_stitch_input_camera_order("/game", config, camera);
  ok &= expect(
      ordered.ok() && (*ordered)[0] == separate[1] && (*ordered)[1] == separate[0],
      "Camera optics must follow discovered orientation, not enumeration order");
  StitchCameraSelection inherited{"auto", 108, 90, {}};
  inherited.input_cameras = {{"GX010103.MP4", {108, 90, {}}}, {"GX010104.MP4", {108, 90, {}}}};
  inherited.input_cameras.at("GX010103.MP4").configuration = "auto";
  const auto auto_policies = resolve_stitch_input_camera_order("/game", config, inherited);
  ok &= expect(
      auto_policies.ok() && (*auto_policies)[0].auto_fov == true && (*auto_policies)[0].auto_lens == true &&
          (*auto_policies)[1].auto_fov == true && (*auto_policies)[1].auto_lens == true,
      "The solver must see both inherited Auto and a source's own Auto selector when flags are absent");
  inherited.configuration = "manual";
  inherited.input_cameras.at("GX010103.MP4").auto_fov = false;
  const auto mixed_policies = resolve_stitch_input_camera_order("/game", config, inherited);
  ok &= expect(
      mixed_policies.ok() && (*mixed_policies)[0].auto_fov == false && (*mixed_policies)[0].auto_lens == false &&
          (*mixed_policies)[1].auto_fov == false && (*mixed_policies)[1].auto_lens == true,
      "A source override must preserve explicit false while the other camera inherits manual optics");
  auto reused = YAML::Clone(config);
  // A workspace reusing selected player frames copies chronological playback
  // order into the explicit roles, even when chapter two supplied the camera key.
  reused["hstream_ui"]["video_roles"]["left"] = YAML::Load("[earlier.MP4, GX010104.MP4]");
  const auto reordered = resolve_stitch_input_camera_order("/game", reused, camera);
  ok &= expect(
      reordered.ok() && (*reordered)[0] == separate[1],
      "Reused player frames must keep the selected camera optics and flip across chapter sorting");
  reused["hstream_ui"]["video_roles"]["left"].push_back("GX010103.MP4");
  ok &= expect(
      !resolve_stitch_input_camera_order("/game", reused, camera).ok(),
      "A recording cannot claim two camera prescriptions");
  config["game"]["videos"]["left"][0] = "replacement.MP4";
  ok &= expect(
      !resolve_stitch_input_camera_order("/game", config, camera).ok(),
      "A saved camera snapshot must reject different source recordings");
  camera.input_cameras.begin()->second.source_size = std::array<int, 2>{7680, 4320};
  camera.input_cameras.rbegin()->second.source_size = std::array<int, 2>{7680, 4320};
  const auto encoded = SerializeStitchInputCameras(camera.input_cameras);
  const auto decoded = ParseStitchInputCameras(encoded);
  ok &= expect(decoded.ok() && *decoded == camera.input_cameras, "Provenance serialization must retain both optics");
  auto invalid_cameras = WriteStitchInputCameras(camera.input_cameras);
  invalid_cameras["GX010103.MP4"]["input_lens"]["projection"] = YAML::Node();
  ok &= expect(!ReadStitchInputCameras(invalid_cameras).ok(), "Independent prescriptions cannot omit a lens component");
  for (const auto* invalid_size : {"null", "[0, 4320]", "[7680]", "[7680, 32769]"}) {
    auto invalid = WriteStitchInputCameras(camera.input_cameras);
    invalid["GX010103.MP4"]["source_size"] = YAML::Load(invalid_size);
    ok &= expect(!ReadStitchInputCameras(invalid).ok(), "Malformed original dimensions cannot enter saved optics");
  }
  auto snapshot = camera;
  auto current = camera;
  current.auto_fov = true;
  current.auto_lens = false;
  current.input_cameras.at("GX010104.MP4").input_lens.center_offset[0] = 0.04;
  const auto merged = merge_stitch_camera_snapshot(snapshot, current);
  ok &= expect(
      merged.input_cameras.at("GX010104.MP4").input_lens.center_offset[0] == 0.04 &&
          merged.input_cameras.at("GX010103.MP4") == snapshot.input_cameras.at("GX010103.MP4"),
      "Frozen automatic FOV must retain each source's manual lens correction");
  snapshot.input_cameras.clear();
  const auto from_shared = merge_stitch_camera_snapshot(snapshot, current);
  ok &= expect(
      from_shared.input_cameras.size() == 2 &&
          from_shared.input_cameras.at("GX010104.MP4").input_lens.center_offset[0] == 0.04 &&
          from_shared.input_cameras.at("GX010104.MP4").horizontal_fov == snapshot.horizontal_fov,
      "A shared frozen FOV must retain new independent manual lens corrections");
  return ok ? 0 : 1;
}
