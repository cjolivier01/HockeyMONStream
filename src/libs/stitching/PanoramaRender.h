#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

#include "absl/status/status.h"
#include "absl/status/statusor.h"

// CPU renderer for the published two-camera stitching artifacts: the uint16
// coordinate maps, each camera's placement file, the seam and the panorama
// still.
//
// The geometry is Hugin's own. The renderer asks `pano_trafo -r` for the
// panorama-to-image transform on a coarse grid of panorama pixels, interpolates
// it per pixel and rounds exactly as nona does, so the maps equal nona's except
// where a coordinate lies within the interpolation error of a half pixel. A
// project whose interpolation misses kMaximumMapError where the renderer
// measures it is declined, and the caller renders it with nona and enblend
// instead. The comment at kMaximumMapError says where that is, and what the
// limit does not bound.
namespace hm::stitching {

// Source pixel of one camera for each integer panorama pixel, as `pano_trafo
// -r` prints it. The renderer calls it for both cameras at once, from
// different threads. A pixel Hugin cannot transform comes back non-finite or
// as Hugin's (-1, -1) marker; the renderer leaves both unmapped.
using PanoramaTransform =
    std::function<absl::Status(int camera, const std::vector<cv::Point>& panorama, std::vector<cv::Point2d>* source)>;

// The transform of a Hugin project, evaluated by one `pano_trafo -r` process a
// call. `is_cancelled` is polled while each process runs, from both cameras'
// threads at once, so it must be safe to call concurrently.
PanoramaTransform PanoTrafoTransform(
    std::string executable,
    std::filesystem::path project,
    std::function<bool()> is_cancelled = {});

// How far interpolated source coordinates may be from Hugin's, in source
// pixels before rounding, where the renderer measures it: at every grid node
// near an image, against the cubic through its neighbours at twice the step,
// and at about 8,000 exactly evaluated pixels a camera. For a smooth transform
// the node residual is some sixteen times the interpolation error, so the
// error is far below this. Where the slope of the transform jumps between two
// nodes the residual is no bound: a crease halfway between them puts the
// interpolation 1.5 times the largest residual off, up to 0.03 px in a project
// that passes, unless a sampled pixel lies on it. Measured on the 8K
// general-panini projects the difference is below 0.001 px, at the optical
// centre, where the lens polynomial has a discontinuous second derivative. A
// project accepted close to the limit could round a few percent of its
// coordinates, those within the error of a half pixel, to the neighbouring
// source pixel. The few dozen differing coordinates of the reference projects
// are a measurement of those projects.
inline constexpr double kMaximumMapError = 0.02;

struct PanoramaGeometry {
  // The project's crop rectangle in panorama pixels: the whole canvas when it has none.
  cv::Rect crop;
  std::array<cv::Size, 2> sources;
};

// Reads the canvas, crop and image sizes of a two-image project. Declines a
// project whose coverage is not the whole source rectangle (source crops,
// masks, disabled images), because only nona knows those.
absl::StatusOr<PanoramaGeometry> ReadPanoramaGeometry(const std::string& pto);

struct PanoramaCameraMap {
  // Bounding box of the panorama pixels this camera covers, in panorama pixels.
  cv::Rect rectangle;
  // The size of the source image the maps address. A still handed in with these maps must have it.
  cv::Size source;
  // CV_16UC1, rectangle-sized: the source column and row each pixel copies, 65535 where unmapped.
  cv::Mat x;
  cv::Mat y;
};

struct PanoramaMaps {
  std::array<PanoramaCameraMap, 2> cameras;
  // Union of the two rectangles: the canvas the live stitcher builds from the placement tags.
  cv::Rect canvas;
  int grid_step{0};
};

struct PanoramaSeam {
  // The camera that owns the left side of the seam.
  int left_camera{0};
  // Per canvas row: canvas pixels left of this column prefer left_camera.
  std::vector<int> column;
  // CV_8UC1, canvas-sized: 0 where camera 0 is used and 255 where camera 1 is. A pixel only one
  // camera covers has that camera's value whatever side of the seam it is on.
  cv::Mat labels;
  // The camera boundary these labels make, counted as kMaximumSeamEdgePixels describes, and the
  // part of it that lies on a camera's image edge.
  int64_t boundary_pixels{0};
  int64_t edge_pixels{0};
};

// A project the renderer will not render answers with a declined status that
// says why. Any other error is a failure of the render itself.
absl::Status PanoramaRenderDeclined(std::string reason);
bool IsPanoramaRenderDeclined(const absl::Status& status);

// The three steps below poll `is_cancelled` from their worker threads, several
// at once, so it must be safe to call concurrently.
//
// Maps for both cameras. Declines when the transform is not smooth enough for
// the grid, when pixels Hugin cannot transform touch a camera's image, when
// exact evaluations at sampled pixels disagree with the interpolation, when a
// camera covers nothing or more pixels than an image may have, and when the
// crop needs more than 2,097,152 grid nodes a camera. The crop itself may be
// larger than an image: the maps are sized by what each camera covers.
absl::StatusOr<PanoramaMaps> ComputePanoramaMaps(
    const PanoramaGeometry& geometry,
    const PanoramaTransform& transform,
    const std::function<bool()>& is_cancelled = {});

// How much of the camera boundary may lie on a camera's image edge: at most
// kMaximumSeamEdgePixels of its pixels, and at most kMaximumSeamEdgePercent of
// it in percent. The boundary is every change of camera between two
// neighbouring pixels that some camera covers. Where both cameras cover both
// pixels it is the seam, and a blend hides it. Where one of the two has a
// single camera, and that camera alone for the pixels beyond it (twice the seam
// search's block size, 16 at 8K), it is the other camera's image edge with
// picture on its far side: there is nothing to blend with, here or in the live
// stitcher, so a difference between the cameras stays a step along a straight
// line. A thinner strip of single coverage, which two outlines leave where
// they cross at a shallow angle, is counted as neither.
//
// One top-to-bottom path keeps off the edges when it enters and leaves the
// overlap where the two outlines cross. The search draws it to the overlap's
// first and last row and no further. Where the outlines cross steeply those
// rows are the crossings, to a few pixels. Where one camera's edge runs nearly
// level into a crossing the row is long, the path ends somewhere along it, and
// the boundary follows that edge from there to the crossing. Where the overlap
// ends inside the canvas somewhere else, as in a view rolled far against the
// cameras or with one camera above the other, it follows the edge much
// further.
//
// The pixel bound was chosen, and the share kept, from renders of the
// reference pair, each view framed as a calibration frames it, with an
// automatic field of view and canvas. The default framing, the baseline rink
// profiles, the reference leveling (0, -34, 4.3) and the saved, cropped
// calibration have 0 to 4 such pixels at full size, and at most 13 over 203
// renders at 38 canvas sizes from 6% of full size up (13 sizes for the saved
// one), with 6 or fewer in 197. Those sizes are samples. Between them a view
// that ships can have more: scaled as a stitched-width cap scales a canvas,
// the first baseline rink profile, (0, -23.8, 4.3), is declined at 5 of the
// 193 caps from 4096 to 16384 in steps of 64, with 17 to 27 such pixels, and
// has exactly 16 at 9216. None of the five is a multiple of 256, the step of
// the Max stitched width control. That sweep was made in review. The rolled
// views looked at have them in one run at a tip of the overlap. Seen at twice
// full size, runs of 11 to 44 pixels where the picture is plain and of 15 and
// 20 across a beam show at most a faint step, runs of 36, 56 and 77 across the
// beam a small one, and runs of 107 and 150 pixels, the default view rolled by
// 7 and by 7.5 degrees, cut a post off along a straight line. The share is the
// smaller bound where the boundary has fewer than 800 pixels, and 16 pixels
// are a larger part of the picture. Views a tenth of a degree apart can land
// on either side of the bounds. A declined one costs the time of nona and
// enblend. Drawing the path to the crossing of the two outlines would let
// those views render here; this search does not.
inline constexpr int kMaximumSeamEdgePixels = 16;
inline constexpr int kMaximumSeamEdgePercent = 2;

// A top-to-bottom seam through the overlap that follows the smallest
// gain-compensated difference between the two remapped stills: found on block
// means first, then to the pixel in a corridor around that path. Stills are
// CV_8UC3 or CV_16UC3 (BGR). Declines when the cameras do not overlap, when
// their rectangles are not side by side, and when more of the camera boundary
// would lie on an image edge than kMaximumSeamEdgePixels or
// kMaximumSeamEdgePercent allows.
absl::StatusOr<PanoramaSeam> ComputePanoramaSeam(
    const PanoramaMaps& maps,
    const std::array<cv::Mat, 2>& stills,
    const std::function<bool()>& is_cancelled = {});

// The canvas as RGBA in the stills' depth (RGB order, unassociated alpha): each
// camera's pixels copied through its integer maps, with a multi-band blend of
// the cameras' difference around the seam. This is the picture panorama.tif
// holds; a caller can also render a small preview from a reduced project with it.
absl::StatusOr<cv::Mat> ComposePanorama(
    const PanoramaMaps& maps,
    const PanoramaSeam& seam,
    const std::array<cv::Mat, 2>& stills,
    const std::function<bool()>& is_cancelled = {});

// What a render's files hold. Every reader of the published set here and in
// hm-cupano takes both forms: the maps, the seam labels and the placements
// they decode to are the same. HockeyMON's Python blender is the exception:
// it rebuilds a seam with enblend from the camera pixels of mapping_000N.tif,
// which the compact form does not hold, so a seam rebuild must not be forced
// on a compact generation (docs/dynamic-one-pass-stitching.md).
enum class PanoramaArtifactFormat {
  // mapping_000N_x.tif and mapping_000N_y.tif are Deflate-compressed strips.
  // mapping_000N.tif carries the camera's rectangle and placement tags over one
  // 8-bit sample a pixel, 255 where the camera has a source pixel and 0
  // elsewhere, instead of the camera's remapped pixels. seam_file.png is a
  // 1-bit grayscale PNG. panorama.tif is as in the classic form.
  kCompact,
  // The layout nona and enblend publish, uncompressed: 16-bit maps, each
  // camera's RGBA remap in mapping_000N.tif and an 8-bit seam.
  kClassic,
};

// HM_STITCH_ARTIFACT_FORMAT in the environment: unset, empty or "compact" for
// the compact form and "classic" for the classic one. A diagnostic switch, for
// comparing the two forms; any other value is an error.
absl::StatusOr<PanoramaArtifactFormat> PanoramaArtifactFormatFromEnvironment();

// What a render's files were encoded from: the maps as mapping_000N_x.tif and
// mapping_000N_y.tif hold them, with each camera's rectangle, and the labels
// seam_file.png holds (PanoramaSeam::labels). Both forms of the files are
// lossless, so decoding them gives these images back.
struct PanoramaRendered {
  PanoramaMaps maps;
  cv::Mat labels;
};

struct PanoramaArtifactOptions {
  PanoramaTransform transform;
  // The stills' pixels, from a caller that holds them: each as its encoder was given it, 8-bit BGR
  // or BGRA or 16-bit BGR. A still given here is not read from its file, which need not be
  // complete or exist yet, and the render writes the bytes it writes from the PNG cv::imwrite
  // makes of that image. A still left empty is decoded from left.png or right.png.
  std::array<cv::Mat, 2> stills;
  // Polled from many threads at once: the workers that interpolate, find the seam and fill the
  // strips, and the file writers. It must be safe to call concurrently.
  std::function<bool()> is_cancelled;
  // Unset: what PanoramaArtifactFormatFromEnvironment says.
  std::optional<PanoramaArtifactFormat> format;
  // Receives what the files of a render that succeeds were encoded from, for a caller that
  // checks or loads the images without decoding the files.
  PanoramaRendered* rendered{nullptr};
};

// Renders `directory/autooptimiser_out.pto` with `left.png` and `right.png`
// into the same directory: mapping_000N.tif, mapping_000N_x.tif,
// mapping_000N_y.tif, seam_file.png and panorama.tif, each synced before
// return. The seam is written once the six mapping files are complete, so it
// is never the older file: HockeyMON's blender takes a mapping file newer than
// the seam for a stale seam and builds its own. Nothing is left behind when it
// declines or fails.
absl::Status RenderPanoramaArtifacts(const std::filesystem::path& directory, const PanoramaArtifactOptions& options);

} // namespace hm::stitching
