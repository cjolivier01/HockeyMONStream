// Program's size on AMD (ProgramSize.h), on made-up documents: the launcher's box as a resolved document
// gives it, and the configurator's size fitted inside it as the cropper's section is rewritten. No GPU.
// docs/gpu-backend-one-application-plan.md, unit 25.
#include <iostream>
#include <string>

#include "src/apps/hstream-cli/amd_sides/ProgramSize.h"

namespace {
using hm::application::amd::FitProgramSize;
using hm::application::amd::LauncherProgramBox;

int failures = 0;
int checked = 0;

void Expect(bool condition, const std::string& what) {
  ++checked;
  if (!condition) {
    ++failures;
    std::cout << "FAILED: " << what << std::endl;
  }
}

// A resolved document with `runtime.amd.output` as the baseline ships it and `video_out` as given.
YAML::Node Document(
    const std::string& output = "{width: 3840, height: 2160}",
    const std::string& video = "{output_width: auto, output_height: null}") {
  return YAML::Load("runtime: {amd: {gpu_id: 0, output: " + output + "}}\nvideo_out: " + video + "\n");
}

// A pipeline whose cropper's section holds `sizes` beside what a launch's has.
YAML::Node Pipeline(const std::string& sizes) {
  return YAML::Load(
      "hmstitcher: {enable: 1, output-width: \"12348\", output-height: \"3258\"}\n"
      "hmplaycropper:\n"
      "  enable: 1\n"
      "  gpu-id: 0\n"
      "  no-crop: 0\n"
      "  num-output-buffers: 3\n" +
      sizes);
}

std::string Text(const YAML::Node& node) {
  YAML::Emitter out;
  out << node;
  return out.c_str();
}

std::string Sizes(
    const YAML::Node& pipeline,
    const char* width = "output-width",
    const char* height = "output-height") {
  const YAML::Node cropper = pipeline["hmplaycropper"];
  const YAML::Node w = cropper[width], h = cropper[height];
  return (w.IsDefined() ? w.Scalar() : std::string("-")) + "x" + (h.IsDefined() ? h.Scalar() : std::string("-"));
}

// The cropper's size after the fit, for a document and the size the configurator wrote; or the error.
std::string Fitted(const YAML::Node& document, const std::string& width, const std::string& height) {
  YAML::Node pipeline = Pipeline("  output-width: \"" + width + "\"\n  output-height: \"" + height + "\"\n");
  const absl::Status status = FitProgramSize(document, pipeline);
  return status.ok() ? Sizes(pipeline) : std::string(status.message());
}

void TestTheBox() {
  const auto shipped = LauncherProgramBox(Document());
  Expect(shipped.ok() && shipped->width == 3840 && shipped->height == 2160, "the box is runtime.amd.output's");
  const auto larger = LauncherProgramBox(Document("{width: 7680, height: 4320}"));
  Expect(larger.ok() && larger->width == 7680 && larger->height == 4320, "whatever runtime.amd.output names");
  const auto text = LauncherProgramBox(Document("{width: \"1920\", height: \"1080\"}"));
  Expect(text.ok() && text->width == 1920 && text->height == 1080, "written as numbers or as their text");

  const auto both =
      LauncherProgramBox(Document("{width: 3840, height: 2160}", "{output_width: 1920, output_height: 1080}"));
  Expect(both.ok() && both->width == 1920 && both->height == 1080, "video_out's two numbers are the box");
  // One of video_out's two alone takes the other from the configured shape, cut to the even number below,
  // as the launcher's arithmetic gives it (program/ProgramOutputConfig.cpp).
  struct Alone {
    const char* output;
    const char* video;
    int width, height;
  };
  for (const Alone& alone :
       {Alone{"{width: 3840, height: 2160}", "{output_width: 1920, output_height: null}", 1920, 1080},
        Alone{"{width: 3840, height: 2160}", "{output_width: 1920, output_height: auto}", 1920, 1080},
        Alone{"{width: 3840, height: 2160}", "{output_width: auto, output_height: 1080}", 1920, 1080},
        Alone{"{width: 3840, height: 2160}", "{output_width: null, output_height: 1440}", 2560, 1440},
        // A shape that does not divide: 1000 * 2160 / 3840 is 562 and a half.
        Alone{"{width: 3840, height: 2160}", "{output_width: 1000, output_height: auto}", 1000, 562},
        Alone{"{width: 3840, height: 2160}", "{output_width: 1002, output_height: auto}", 1002, 562},
        Alone{"{width: 4096, height: 2304}", "{output_width: auto, output_height: 1000}", 1776, 1000},
        // A width alone larger than the configured one: the launcher takes it.
        Alone{"{width: 1920, height: 1080}", "{output_width: 7680, output_height: auto}", 7680, 4320},
        // Nothing named: the configured size, in either way of naming nothing.
        Alone{"{width: 3840, height: 2160}", "{output_width: null, output_height: null}", 3840, 2160},
        Alone{"{width: 3840, height: 2160}", "{output_width: auto, output_height: auto}", 3840, 2160}}) {
    const auto box = LauncherProgramBox(Document(alone.output, alone.video));
    Expect(
        box.ok() && box->width == alone.width && box->height == alone.height,
        std::string("video_out ") + alone.video + " over " + alone.output + ": " +
            (box.ok() ? std::to_string(box->width) + " by " + std::to_string(box->height)
                      : std::string(box.status().message())));
  }
  // What the launcher ends a launch for, this refuses: a key of the two that is not there, and one that
  // holds neither nothing, `auto` nor a positive even number.
  struct Refused {
    const char* video;
    const char* words;
  };
  for (const Refused& refused :
       {Refused{"{output_width: 1920}", "video_out.output_height is missing"},
        Refused{"{output_height: 1080}", "video_out.output_width is missing"},
        Refused{"{}", "video_out.output_width is missing"},
        Refused{"null", "video_out.output_width is missing"},
        Refused{"[1920, 1080]", "video_out.output_width is missing"},
        Refused{"{output_width: 1920.5, output_height: 1080}", "video_out.output_width is not a positive even number"},
        Refused{"{output_width: -1920, output_height: 1080}", "video_out.output_width is not a positive even number"},
        Refused{"{output_width: 0, output_height: 1080}", "video_out.output_width is not a positive even number"},
        Refused{"{output_width: wide, output_height: auto}", "video_out.output_width is not a positive even number"},
        Refused{"{output_width: [1920], output_height: auto}", "video_out.output_width is not a positive even number"},
        Refused{"{output_width: auto, output_height: 1081}", "video_out.output_height is not a positive even number"},
        Refused{"{output_width: 1921, output_height: auto}", "video_out.output_width is not a positive even number"},
        // 2 * 2160 / 3840 is 1, and the even number below it is none.
        Refused{
            "{output_width: 2, output_height: auto}",
            "video_out.output_width alone leaves no size in the shape of runtime.amd.output"}}) {
    const auto box = LauncherProgramBox(Document("{width: 3840, height: 2160}", refused.video));
    Expect(
        !box.ok() && box.status().message() == refused.words,
        std::string("video_out ") + refused.video + " is refused: " +
            (box.ok() ? std::to_string(box->width) + " by " + std::to_string(box->height)
                      : std::string(box.status().message())));
  }
  const auto narrow =
      LauncherProgramBox(Document("{width: 2, height: 2160}", "{output_width: auto, output_height: 2}"));
  Expect(
      !narrow.ok() &&
          narrow.status().message() ==
              "video_out.output_height alone leaves no size in the shape of runtime.amd.output",
      "a height alone that leaves no width: " + std::string(narrow.status().message()));
  // The configured size is asked first: a document without one is refused for it whatever video_out holds.
  const auto first = LauncherProgramBox(Document("{width: 3841, height: 2160}", "{}"));
  Expect(
      !first.ok() && first.status().message() == "runtime.amd.output.width is not a positive even number",
      "runtime.amd.output is read before video_out: " + std::string(first.status().message()));
  const auto odd =
      LauncherProgramBox(Document("{width: 3840, height: 2160}", "{output_width: 1921, output_height: 1080}"));
  Expect(
      !odd.ok() && odd.status().message() == "video_out.output_width is not a positive even number",
      "an odd number of video_out's two is refused by its key: " + std::string(odd.status().message()));
  const auto odd_height =
      LauncherProgramBox(Document("{width: 3840, height: 2160}", "{output_width: 1920, output_height: 1081}"));
  Expect(
      !odd_height.ok() && odd_height.status().message() == "video_out.output_height is not a positive even number",
      "and its height by its own: " + std::string(odd_height.status().message()));

  struct Bad {
    const char* output;
    const char* words;
  };
  for (const Bad& bad :
       {Bad{"{width: 3841, height: 2160}", "runtime.amd.output.width is not a positive even number"},
        Bad{"{width: 3840, height: 2161}", "runtime.amd.output.height is not a positive even number"},
        Bad{"{width: 0, height: 2160}", "runtime.amd.output.width is not a positive even number"},
        Bad{"{width: 3840, height: -2}", "runtime.amd.output.height is not a positive even number"},
        Bad{"{height: 2160}", "runtime.amd.output.width is not a positive even number"},
        Bad{"{width: 3840}", "runtime.amd.output.height is not a positive even number"},
        Bad{"{width: wide, height: 2160}", "runtime.amd.output.width is not a positive even number"},
        Bad{"{width: 3840.0, height: 2160}", "runtime.amd.output.width is not a positive even number"},
        Bad{"{width: 12345678901, height: 2160}", "runtime.amd.output.width is not a positive even number"},
        Bad{"{width: \"\", height: 2160}", "runtime.amd.output.width is not a positive even number"},
        Bad{"null", "runtime.amd.output.width is not a positive even number"}}) {
    const auto box = LauncherProgramBox(Document(bad.output));
    Expect(
        !box.ok() && box.status().message() == bad.words,
        std::string("runtime.amd.output ") + bad.output +
            " is refused by its key: " + std::string(box.status().message()));
  }
  const auto none = LauncherProgramBox(YAML::Load("video_out: {output_width: auto}"));
  Expect(
      !none.ok() && none.status().message() == "runtime.amd.output.width is not a positive even number",
      "a document without runtime.amd is refused by the key it lacks");
  const auto empty = LauncherProgramBox(YAML::Node());
  Expect(!empty.ok(), "and so is no document");
  // A section that is written as a text holds no key: the box's own key is what is missing.
  const std::string automatic = "video_out: {output_width: auto, output_height: auto}\n";
  for (const char* runtime : {"runtime: text\n", "runtime: {amd: text}\n", "runtime: {amd: {output: text}}\n"}) {
    const auto box = LauncherProgramBox(YAML::Load(runtime + automatic));
    Expect(
        !box.ok() && box.status().message() == "runtime.amd.output.width is not a positive even number",
        std::string(runtime) + "a section written as a text is refused by the key it does not hold: " +
            std::string(box.status().message()));
  }
  const auto video =
      LauncherProgramBox(YAML::Load("runtime: {amd: {output: {width: 3840, height: 2160}}}\nvideo_out: text\n"));
  Expect(
      !video.ok() && video.status().message() == "video_out.output_width is missing",
      "a `video_out` written as a text holds neither number: " + std::string(video.status().message()));
}

void TestTheFit() {
  // The reference game's canvas is 12348 by 3258; the configurator's Program for it is 16:9 of the
  // canvas's height.
  Expect(
      Fitted(Document(), "5792", "3258") == "3840x2160",
      "the reference canvas's Program becomes the launcher's: " + Fitted(Document(), "5792", "3258"));
  Expect(Fitted(Document(), "3414", "1920") == "3414x1920", "a Program inside the box is left as it is");
  Expect(Fitted(Document(), "3840", "2160") == "3840x2160", "one that is the box is left as it is");
  Expect(
      Fitted(Document(), "12348", "3258") == "3840x1012",
      "under no-crop the canvas's shape is kept: " + Fitted(Document(), "12348", "3258"));
  Expect(Fitted(Document(), "2000", "3000") == "1440x2160", "a tall Program is fitted by its height");
  Expect(
      Fitted(Document("{width: 7680, height: 4320}"), "5792", "3258") == "5792x3258",
      "a box of 7680 by 4320 leaves the application's size");
  Expect(
      Fitted(Document("{width: 3840, height: 2160}", "{output_width: 1920, output_height: 1080}"), "5792", "3258") ==
          "1920x1080",
      "video_out's box is fitted into");
  Expect(
      Fitted(Document("{width: 3840, height: 1000}"), "5792", "3258") == "1776x1000",
      "a box of another shape keeps Program's shape");
  Expect(
      Fitted(Document(), "5790", "3256") == "3840x2158",
      "the fitted size is even: " + Fitted(Document(), "5790", "3256"));
  Expect(Fitted(Document(), "5", "3") == "4x2", "a small odd size is made even");

  // The pair for a canvas that is sized as the run begins.
  {
    YAML::Node pipeline = Pipeline("  runtime-output-max-width: \"7680\"\n  runtime-output-max-height: \"4320\"\n");
    const absl::Status status = FitProgramSize(Document(), pipeline);
    Expect(
        status.ok() && Sizes(pipeline, "runtime-output-max-width", "runtime-output-max-height") == "3840x2160" &&
            Sizes(pipeline) == "-x-",
        "the run's ceiling is fitted likewise, and no size is invented beside it: " + std::string(status.message()));
  }
  {
    YAML::Node pipeline = Pipeline(
        "  output-width: \"5792\"\n  output-height: \"3258\"\n  runtime-output-max-width: \"7680\"\n"
        "  runtime-output-max-height: \"4320\"\n");
    const absl::Status status = FitProgramSize(Document("{width: 1920, height: 1080}"), pipeline);
    Expect(
        status.ok() && Sizes(pipeline) == "1920x1080" &&
            Sizes(pipeline, "runtime-output-max-width", "runtime-output-max-height") == "1920x1080",
        "both pairs are fitted where both are there");
  }

  // What is written, and what is left alone.
  {
    YAML::Node pipeline = Pipeline("  output-width: 5792\n  output-height: 3258\n");
    const YAML::Node handle = pipeline;
    Expect(FitProgramSize(Document(), pipeline).ok(), "a size written as numbers is fitted");
    const YAML::Node cropper = handle["hmplaycropper"];
    Expect(
        cropper["output-width"].Scalar() == "3840" && cropper["output-height"].Scalar() == "2160",
        "the write is seen through every handle on the document");
    Expect(
        cropper["enable"].Scalar() == "1" && cropper["gpu-id"].Scalar() == "0" && cropper["no-crop"].Scalar() == "0" &&
            cropper["num-output-buffers"].Scalar() == "3" && cropper.size() == 6,
        "the section's other keys are as they were, and none is added");
    Expect(
        handle["hmstitcher"]["output-width"].Scalar() == "12348" && handle.size() == 2,
        "and so is the stitcher's section");
  }
  {
    YAML::Node pipeline = Pipeline("");
    const std::string before = Text(pipeline);
    Expect(
        FitProgramSize(Document(), pipeline).ok() && Text(pipeline) == before,
        "a section with no size is left as it is");
  }
  {
    YAML::Node pipeline = YAML::Load("hmstitcher: {enable: 1}\n");
    const std::string before = Text(pipeline);
    Expect(
        FitProgramSize(Document(), pipeline).ok() && Text(pipeline) == before && !pipeline["hmplaycropper"].IsDefined(),
        "a pipeline with no cropper's section gets none");
    // No box is asked for where there is nothing to fit.
    Expect(FitProgramSize(YAML::Node(), pipeline).ok(), "and needs no box");
  }
  {
    YAML::Node nothing;
    Expect(FitProgramSize(Document(), nothing).ok(), "no pipeline is nothing to fit");
    YAML::Node list = YAML::Load("hmplaycropper: [1, 2]\n");
    Expect(FitProgramSize(Document(), list).ok(), "a cropper's section that is no map is left to the parser");
    YAML::Node text = YAML::Load("hmplaycropper: text\n");
    Expect(
        FitProgramSize(Document(), text).ok() && Text(text) == "hmplaycropper: text",
        "and so is one that is written as a text: " + Text(text));
  }

  // What is refused.
  struct Bad {
    const char* sizes;
    const char* words;
  };
  for (const Bad& bad :
       {Bad{"  output-width: \"5792\"\n", "pipeline.hmplaycropper.output-height is not a positive number"},
        Bad{"  output-height: \"3258\"\n", "pipeline.hmplaycropper.output-width is not a positive number"},
        Bad{"  output-width: wide\n  output-height: \"3258\"\n",
            "pipeline.hmplaycropper.output-width is not a positive number"},
        Bad{"  output-width: \"5792\"\n  output-height: 0\n",
            "pipeline.hmplaycropper.output-height is not a positive number"},
        Bad{"  output-width: -5792\n  output-height: 3258\n",
            "pipeline.hmplaycropper.output-width is not a positive number"},
        Bad{"  output-width: 5792.0\n  output-height: 3258\n",
            "pipeline.hmplaycropper.output-width is not a positive number"},
        Bad{"  output-width: [5792]\n  output-height: 3258\n",
            "pipeline.hmplaycropper.output-width is not a positive number"},
        Bad{"  runtime-output-max-width: \"7680\"\n",
            "pipeline.hmplaycropper.runtime-output-max-height is not a positive number"},
        Bad{"  output-width: \"5792\"\n  output-height: \"3258\"\n  runtime-output-max-height: \"4320\"\n",
            "pipeline.hmplaycropper.runtime-output-max-width is not a positive number"},
        Bad{"  output-width: \"1\"\n  output-height: \"3258\"\n",
            "pipeline.hmplaycropper.output-width and output-height, 1 by 3258, do not fit inside AMD's Program size "
            "of 3840 by 2160"},
        Bad{"  output-width: \"99999\"\n  output-height: \"2\"\n",
            "pipeline.hmplaycropper.output-width and output-height, 99999 by 2, do not fit inside AMD's Program size "
            "of 3840 by 2160"}}) {
    YAML::Node pipeline = Pipeline(bad.sizes);
    const std::string before = Text(pipeline);
    const absl::Status status = FitProgramSize(Document(), pipeline);
    Expect(
        absl::IsInvalidArgument(status) && status.message() == bad.words,
        std::string("refused by its key: ") + std::string(status.message()));
    Expect(Text(pipeline) == before, std::string("and nothing is written: ") + bad.sizes);
  }
  {
    YAML::Node pipeline = Pipeline("  output-width: \"5792\"\n  output-height: \"3258\"\n");
    const std::string before = Text(pipeline);
    const absl::Status status = FitProgramSize(Document("{width: 3841, height: 2160}"), pipeline);
    Expect(
        !status.ok() && status.message() == "runtime.amd.output.width is not a positive even number" &&
            Text(pipeline) == before,
        "a box that is refused leaves the section as it was");
  }
}
} // namespace

int main() {
  TestTheBox();
  TestTheFit();
  std::cout << checked << " checks, " << failures << " failed" << std::endl;
  return failures == 0 ? 0 : 1;
}
