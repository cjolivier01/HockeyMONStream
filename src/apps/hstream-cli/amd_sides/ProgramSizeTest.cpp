// Program's size on AMD (ProgramSize.h), on made-up documents: the launcher's box as a resolved document
// gives it, and that box written into the cropper's section as its size, whatever the configurator wrote
// there. No GPU.
// docs/gpu-backend-one-application-plan.md, units 25 and 25d.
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

// A pipeline whose cropper's section holds `sizes` beside what a launch's has, its `no-crop` switch on or off.
YAML::Node Pipeline(const std::string& sizes, bool no_crop = false) {
  return YAML::Load(
      "hmstitcher: {enable: 1, output-width: \"12348\", output-height: \"3258\"}\n"
      "hmplaycropper:\n"
      "  enable: 1\n"
      "  gpu-id: 0\n"
      "  no-crop: " +
      std::string(no_crop ? "1" : "0") +
      "\n"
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

// The cropper's size after the step, for a document and the size the configurator wrote, in a section whose
// `no-crop` switch is on or off; or the error. A switch that the step changed is said beside the size.
std::string Sized(
    const YAML::Node& document,
    const std::string& width,
    const std::string& height,
    bool no_crop = false) {
  YAML::Node pipeline = Pipeline("  output-width: \"" + width + "\"\n  output-height: \"" + height + "\"\n", no_crop);
  const absl::Status status = FitProgramSize(document, pipeline);
  if (!status.ok())
    return std::string(status.message());
  const std::string kept = pipeline["hmplaycropper"]["no-crop"].Scalar();
  return kept == (no_crop ? "1" : "0") ? Sizes(pipeline) : Sizes(pipeline) + " with no-crop " + kept;
}

// The cropper's two pairs after the step, as `size | ceiling`, for a document and what the configurator
// wrote of the two; or the error.
std::string Pairs(const YAML::Node& document, const std::string& written) {
  YAML::Node pipeline = Pipeline(written);
  const absl::Status status = FitProgramSize(document, pipeline);
  return status.ok()
      ? Sizes(pipeline) + " | " + Sizes(pipeline, "runtime-output-max-width", "runtime-output-max-height")
      : std::string(status.message());
}

void TestTheBox() {
  const auto shipped = LauncherProgramBox(Document());
  Expect(shipped.ok() && shipped->width == 3840 && shipped->height == 2160, "the box is runtime.amd.output's");
  const auto larger = LauncherProgramBox(Document("{width: 7680, height: 4320}"));
  Expect(larger.ok() && larger->width == 7680 && larger->height == 4320, "whatever runtime.amd.output names");
  const auto text = LauncherProgramBox(Document("{width: \"1920\", height: \"1080\"}"));
  Expect(text.ok() && text->width == 1920 && text->height == 1080, "written as numbers or as their text");
  // Nine digits are the most a number is read from, and they are read.
  const auto nine = LauncherProgramBox(Document("{width: 100000000, height: 999999998}"));
  Expect(nine.ok() && nine->width == 100000000 && nine->height == 999999998, "a box of nine digits is read");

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
        Refused{"{output_width: 1920, output_height: 1080.5}", "video_out.output_height is not a positive even number"},
        Refused{"{output_width: 1920, output_height: -1080}", "video_out.output_height is not a positive even number"},
        Refused{"{output_width: 1920, output_height: 0}", "video_out.output_height is not a positive even number"},
        Refused{"{output_width: auto, output_height: high}", "video_out.output_height is not a positive even number"},
        Refused{"{output_width: auto, output_height: [1080]}", "video_out.output_height is not a positive even number"},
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

void TestTheSize() {
  // The launcher renders Program at its box and reads nothing of the canvas for it, so whatever the
  // configurator wrote, the cropper's size is the box. The configurator's own sizes
  // (Configurator::set_output_dimensions): 16:9 of the canvas's even height, cut to a whole even number and
  // put inside 7680 by 4320; under `no-crop` the canvas itself put inside 7680 by 4320. Only where the
  // even height is a multiple of 18 is that size 16 by 9 to the pixel.
  struct Written {
    const char* width;
    const char* height;
    const char* of;
    bool no_crop = false;
  };
  for (const Written& written :
       {Written{"5792", "3258", "the reference canvas, 12348 by 3258: 3258 is 18 times 181"},
        Written{"7466", "4200", "a canvas 4200 high, no multiple of 18"},
        Written{"7678", "4320", "a canvas 5139 high, no multiple of 18 and over the configurator's cap"},
        Written{"5788", "3256", "a canvas 3256 high, no multiple of 18"},
        Written{"3836", "2158", "a canvas 2158 high, just under the box"},
        Written{"3554", "2000", "a canvas 2000 high, under the box: enlarged, as the launcher enlarges it"},
        Written{"1920", "1080", "a canvas 1080 high, half the box"},
        Written{"3840", "2160", "a Program that is the box"},
        Written{"7680", "2026", "the reference canvas with no-crop on: the whole panorama, mapped onto the box", true},
        Written{"7678", "2586", "a canvas 15256 by 5139 with no-crop on", true},
        Written{"12348", "3258", "a Program of the canvas's own size"},
        Written{"2000", "3000", "a tall Program"},
        Written{"5", "3", "a small odd size"},
        Written{"1", "3258", "a size one wide"},
        Written{"99999", "2", "a size two high"},
        Written{"999999998", "123456788", "a size of nine digits, the most a number is read from"}}) {
    const std::string sized = Sized(Document(), written.width, written.height, written.no_crop);
    Expect(
        sized == "3840x2160",
        std::string("the configurator's ") + written.width + " by " + written.height + " (" + written.of +
            ") becomes the launcher's box: " + sized);
  }
  // Another box, whatever its shape and whichever is the larger: the box, not the configurator's size
  // inside it.
  struct Boxed {
    const char* output;
    const char* video;
    const char* width;
    const char* height;
    const char* size;
    const char* of;
    bool no_crop = false;
  };
  const char* automatic = "{output_width: auto, output_height: null}";
  const char* shipped = "{width: 3840, height: 2160}";
  for (const Boxed& boxed :
       {Boxed{"{width: 7680, height: 4320}", automatic, "5792", "3258", "7680x4320", "a box over the canvas's Program"},
        Boxed{"{width: 7680, height: 4320}", automatic, "7678", "4320", "7680x4320", "a box two wider than it"},
        Boxed{"{width: 1920, height: 1080}", automatic, "5792", "3258", "1920x1080", "a smaller box"},
        Boxed{"{width: 3840, height: 1000}", automatic, "5792", "3258", "3840x1000", "a box that is not 16 by 9"},
        Boxed{"{width: 1000, height: 3000}", automatic, "5792", "3258", "1000x3000", "a tall box"},
        Boxed{"{width: 3840, height: 1000}", automatic, "7680", "2026", "3840x1000", "such a box, no-crop on", true},
        Boxed{shipped, "{output_width: 1920, output_height: 1080}", "5792", "3258", "1920x1080", "video_out's two"},
        Boxed{shipped, "{output_width: 1280, output_height: 1024}", "5792", "3258", "1280x1024", "of another shape"},
        Boxed{shipped, "{output_width: 1000, output_height: auto}", "7466", "4200", "1000x562", "its width alone"},
        Boxed{shipped, "{output_width: null, output_height: 1440}", "7466", "4200", "2560x1440", "its height alone"}}) {
    const std::string sized = Sized(Document(boxed.output, boxed.video), boxed.width, boxed.height, boxed.no_crop);
    Expect(
        sized == boxed.size,
        std::string(boxed.of) + ", runtime.amd.output " + boxed.output + " under video_out " + boxed.video +
            ", over the configurator's " + boxed.width + " by " + boxed.height + ": " + sized);
  }

  // A canvas the configurator did not know: it writes a ceiling and no size, and the cropper would size
  // itself from its first picture, 16:9 of the canvas's even height inside the ceiling. The box is written
  // as the size, so that it never does, and the ceiling is the box as well.
  const std::string ceiling = "  runtime-output-max-width: \"7680\"\n  runtime-output-max-height: \"4320\"\n";
  Expect(
      Pairs(Document(), ceiling) == "3840x2160 | 3840x2160",
      "a ceiling and no size: the box is the size, and the ceiling: " + Pairs(Document(), ceiling));
  Expect(
      Pairs(Document("{width: 1920, height: 1080}"), ceiling) == "1920x1080 | 1920x1080",
      "under another box: " + Pairs(Document("{width: 1920, height: 1080}"), ceiling));
  Expect(
      Pairs(Document("{width: 3840, height: 1000}"), ceiling) == "3840x1000 | 3840x1000",
      "under a box of another shape the ceiling is the box, not 16 by 9 inside it: " +
          Pairs(Document("{width: 3840, height: 1000}"), ceiling));
  Expect(
      Pairs(
          Document("{width: 7680, height: 4320}"),
          "  runtime-output-max-width: 1920\n  runtime-output-max-height: 1080\n") == "7680x4320 | 7680x4320",
      "a ceiling under the box is raised to it");
  const std::string both =
      "  output-width: \"7466\"\n  output-height: \"4200\"\n  runtime-output-max-width: \"7680\"\n"
      "  runtime-output-max-height: \"4320\"\n";
  Expect(
      Pairs(Document(), both) == "3840x2160 | 3840x2160",
      "a size and a ceiling: both are the box: " + Pairs(Document(), both));
  Expect(
      Pairs(Document("{width: 1920, height: 1080}"), both) == "1920x1080 | 1920x1080",
      "and both another box: " + Pairs(Document("{width: 1920, height: 1080}"), both));
  // Neither a size nor a ceiling: the box is the size there too, and no ceiling is made.
  Expect(
      Pairs(Document(), "") == "3840x2160 | -x-",
      "no size and no ceiling: the box is written, and no ceiling: " + Pairs(Document(), ""));
  Expect(
      Pairs(Document(), "  output-width: \"7466\"\n  output-height: \"4200\"\n") == "3840x2160 | -x-",
      "a size and no ceiling: no ceiling is made");

  // What is written, and what is left alone.
  {
    YAML::Node pipeline = Pipeline("  output-width: 7466\n  output-height: 4200\n");
    const YAML::Node handle = pipeline;
    Expect(FitProgramSize(Document(), pipeline).ok(), "a size written as numbers is replaced");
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
    // A section in which the configurator wrote no size gains the two keys of the size and no other.
    YAML::Node pipeline = Pipeline("");
    const absl::Status status = FitProgramSize(Document(), pipeline);
    const YAML::Node cropper = pipeline["hmplaycropper"];
    Expect(
        status.ok() && Sizes(pipeline) == "3840x2160" && cropper.size() == 6 &&
            !cropper["runtime-output-max-width"].IsDefined() && !cropper["runtime-output-max-height"].IsDefined() &&
            cropper["no-crop"].Scalar() == "0" && cropper["num-output-buffers"].Scalar() == "3",
        "a section with no size is given the box as its size, and nothing else: " + Text(cropper));
  }
  {
    // `no-crop` is the launcher's too: the step leaves the switch as it is and writes the same box.
    YAML::Node pipeline = YAML::Load(
        "hmplaycropper: {enable: 1, gpu-id: 0, no-crop: 1, output-width: \"7680\", output-height: \"2026\"}\n");
    const absl::Status status = FitProgramSize(Document(), pipeline);
    Expect(
        status.ok() && Sizes(pipeline) == "3840x2160" && pipeline["hmplaycropper"]["no-crop"].Scalar() == "1",
        "under no-crop the size is the box and the switch stays: " + Text(pipeline["hmplaycropper"]));
  }
  {
    YAML::Node pipeline = YAML::Load("hmstitcher: {enable: 1}\n");
    const std::string before = Text(pipeline);
    Expect(
        FitProgramSize(Document(), pipeline).ok() && Text(pipeline) == before && !pipeline["hmplaycropper"].IsDefined(),
        "a pipeline with no cropper's section gets none");
    // No box is asked for where there is no cropper to size.
    Expect(FitProgramSize(YAML::Node(), pipeline).ok(), "and needs no box");
  }
  {
    // A pipeline that is no map is not read for a section, and is left what it was.
    YAML::Node nothing;
    Expect(
        FitProgramSize(Document(), nothing).ok() && nothing.IsNull(), "no pipeline is nothing to size, and stays none");
    YAML::Node word = YAML::Load("text");
    Expect(
        FitProgramSize(Document(), word).ok() && word.IsScalar() && word.Scalar() == "text",
        "a pipeline written as a text is left alone");
    YAML::Node listed = YAML::Load("[hmplaycropper, 2]");
    Expect(
        FitProgramSize(Document(), listed).ok() && listed.IsSequence() && listed.size() == 2,
        "and so is one written as a list");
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
        // Ten digits are no size: nine are the most a number is read from (the rows of nine are above).
        Bad{"  output-width: \"1000000000\"\n  output-height: \"3258\"\n",
            "pipeline.hmplaycropper.output-width is not a positive number"},
        Bad{"  output-width: \"5792\"\n  output-height: 1000000000\n",
            "pipeline.hmplaycropper.output-height is not a positive number"},
        Bad{"  runtime-output-max-width: \"7680\"\n",
            "pipeline.hmplaycropper.runtime-output-max-height is not a positive number"},
        Bad{"  output-width: \"5792\"\n  output-height: \"3258\"\n  runtime-output-max-height: \"4320\"\n",
            "pipeline.hmplaycropper.runtime-output-max-width is not a positive number"},
        Bad{"  output-width: \"5792\"\n  output-height: \"3258\"\n  runtime-output-max-width: \"7680\"\n"
            "  runtime-output-max-height: high\n",
            "pipeline.hmplaycropper.runtime-output-max-height is not a positive number"},
        Bad{"  runtime-output-max-width: 0\n  runtime-output-max-height: \"4320\"\n",
            "pipeline.hmplaycropper.runtime-output-max-width is not a positive number"},
        // The size is read first: a document that lacks both a whole size and a whole ceiling is refused by
        // the size's key.
        Bad{"  output-width: \"5792\"\n  runtime-output-max-width: \"7680\"\n",
            "pipeline.hmplaycropper.output-height is not a positive number"}}) {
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
  TestTheSize();
  std::cout << checked << " checks, " << failures << " failed" << std::endl;
  return failures == 0 ? 0 : 1;
}
