#pragma once

#include "hockeymon/csrc/play_tracker/PlayTracker.h"

#include <array>
#include <cstdint>
#include <functional>
#include <vector>

// The play-tracking debug drawing: what the camera is steering toward, the
// thresholds it holds inside, and which rule moved it this frame. Everything is
// read from the tracker after a step; nothing here changes camera motion.
// docs/play-tracking-overlay.md describes each mark.
namespace gst_hm_playtracker::overlay {

// What a primitive depicts. Rendering ignores it.
enum class Part : uint8_t {
  kArena,
  kCluster,
  kClusterOutlier,
  kPlayRegion,
  kProgramFrame,
  kProgramCrop,
  kPinnedEdge,
  kZoomBand,
  kZoomThreshold,
  kZoomWanted,
  kZoomHold,
  kZoomDrive,
  kPanFreezeZone,
  kPanReleaseZone,
  kPanTarget,
  kPanLeash,
  kPanSpeed,
  kHardStop,
  kEdgeSpeed,
  kBrakePlan,
  kBrakeSpeed,
  kSkaterMotion,
  kVote,
  kVoteThreshold,
  kBreakawayTarget,
  kBreakawayLeader,
};

struct Color {
  uint8_t r{0}, g{0}, b{0}, a{255};
};

// Positions and radii are in drawing coordinates; line and border widths are in
// output pixels, which is how the preview renders them.
struct Rect {
  hm::BBox box;
  // Zero draws no outline.
  float border{0.0F};
  Color color;
  // Zero alpha draws no fill.
  Color fill{0, 0, 0, 0};
  Part part{Part::kArena};
};
struct Line {
  hm::Point from{0.0F, 0.0F};
  hm::Point to{0.0F, 0.0F};
  float width{1.0F};
  Color color;
  Part part{Part::kArena};
};
struct Circle {
  hm::Point center{0.0F, 0.0F};
  float radius{0.0F};
  Color color;
  // A disc when the alpha is nonzero, otherwise a ring.
  Color fill{0, 0, 0, 0};
  Part part{Part::kArena};
};

struct Drawing {
  std::vector<Rect> rects;
  std::vector<Line> lines;
  std::vector<Circle> circles;
};

// Frames a hard-stop mark stays visible, at the cadence the camera's tuning is
// written for. Scaled motion keeps the mark for as long at any frame rate.
inline constexpr int kHardStopFrames = 24;

// What each camera box did on the frames before this one, which the engine does
// not keep. Update() runs once after every step; Build() only reads it.
class MotionHistory {
 public:
  struct Stop {
    // The box centre on the frame the motion was lost, and the motion lost.
    hm::Point at{0.0F, 0.0F};
    hm::PointDiff lost{0.0F, 0.0F};
    int age{0};
  };
  struct Brake {
    bool active{false};
    // The box centre before the first braking frame, the speed it entered with
    // on this axis, and the frames the brake promised to stop in.
    hm::Point origin{0.0F, 0.0F};
    float speed{0.0F};
    int frames{0};
  };
  struct Box {
    bool seen{false};
    bool moved{false};
    hm::Point center{0.0F, 0.0F};
    // The centre's displacement on the last step.
    hm::PointDiff velocity{0.0F, 0.0F};
    // The box's width, and whether the last step changed it.
    float width{0.0F};
    bool resized{false};
    // Whether a breakaway catch-up window was running after the last step.
    bool catching_up{false};
    std::vector<Stop> stops;
    // X, then Y.
    std::array<Brake, 2> brakes;
  };

  // `applied` is the configuration in force on `tracker`.
  void Update(const hm::play_tracker::PlayTracker& tracker, const hm::play_tracker::PlayTrackerConfig& applied);
  void Reset() {
    boxes_.clear();
  }
  const std::vector<Box>& boxes() const {
    return boxes_;
  }

 private:
  std::vector<Box> boxes_;
};

struct View {
  // The tracker's arena, in tracker coordinates like everything else read here.
  hm::BBox arena;
  // False when the arena is the whole picture and not worth a rectangle.
  bool draw_arena{true};
  // Tracker coordinates times this are drawing coordinates.
  float scale_x{1.0F};
  float scale_y{1.0F};
};

// A pan zone: the offsets a distance measure puts at `size`, around `center`.
// A measure that is a multiple of plain distance gives a circle, and `outline`
// is empty. Any other measure gives its sampled outline, and no radius. Both
// are empty when the measure or the size is not positive.
struct ZoneShape {
  float radius{0.0F};
  std::vector<hm::Point> outline;
};
ZoneShape PanZoneShape(const std::function<float(const hm::PointDiff&)>& measure, hm::Point center, float size);

// `applied` is the configuration in force on `tracker`, live changes included.
// `results` is what the step returned; its last box may have been replaced by
// rink-aware framing, in which case both the camera's own box and the crop are
// drawn.
Drawing Build(
    const hm::play_tracker::PlayTracker& tracker,
    const hm::play_tracker::PlayTrackerConfig& applied,
    const hm::play_tracker::PlayTrackerResults& results,
    const MotionHistory& history,
    const View& view);

} // namespace gst_hm_playtracker::overlay
