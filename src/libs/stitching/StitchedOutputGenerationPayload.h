#pragma once

#include <nvdsmeta.h>

#include <array>
#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace hm::stitching {

// What a stitched frame says of its scoreboard to whatever reads the board from the panorama.
//
// A high-bit stitch applies the shadow lift and the exposure to the panorama it gives, and leaves
// the pixels inside the scoreboard's corners as the cameras gave them where it has those corners.
// Every other stitch gives the panorama untoned, and so does a high-bit one while its lift and
// its exposure are both zero. The stitcher has the corners later than the play cropper: it is
// given a selection's after the frames it stitched while the operator chose, and some corners it
// is never given. Each frame says what was done to its own pixels, so a reader need not know when
// the stitcher was given what.
struct StitchedScoreboardTone {
  // Four corners in the frame's pixels, x then y: a `scoreboard::Polygon`.
  using Corners = std::array<std::array<float, 2>, 4>;
  // Corners travel to the stitcher as text with six decimals. Two sets are the same corners when
  // no coordinate differs by more than this, a hundredth of a pixel. The stitcher leaves two
  // pixels around its corners untoned as well, which is what a read at their border takes.
  static constexpr float kSameCorner = 0.01f;

  // The stitcher changed this frame's tones.
  bool toned = false;
  // Of a toned frame: the corners inside which its pixels are as the cameras gave them. None
  // where the frame was toned whole.
  std::optional<Corners> untoned;

  // Whether the pixels inside `corners` are as the cameras gave them: everywhere in a frame that
  // is not toned, and in a toned one only where `corners` are the corners it left.
  bool Leaves(const Corners& corners) const {
    if (!toned)
      return true;
    if (!untoned)
      return false;
    for (size_t corner = 0; corner < corners.size(); ++corner)
      for (size_t axis = 0; axis < 2; ++axis)
        if (!(std::fabs((*untoned)[corner][axis] - corners[corner][axis]) <= kSameCorner))
          return false;
    return true;
  }

  friend bool operator==(const StitchedScoreboardTone& a, const StitchedScoreboardTone& b) {
    return a.toned == b.toned && a.untoned == b.untoned;
  }
  friend bool operator!=(const StitchedScoreboardTone& a, const StitchedScoreboardTone& b) {
    return !(a == b);
  }
};

class StitchedOutputGenerationPayload {
 public:
  explicit StitchedOutputGenerationPayload(
      std::string generation,
      std::string authorization_id = {},
      std::string scoreboard_property_value = {},
      std::string hugin_generation = {},
      StitchedScoreboardTone scoreboard_tone = {})
      : generation_(std::move(generation)),
        authorization_id_(std::move(authorization_id)),
        scoreboard_property_value_(std::move(scoreboard_property_value)),
        hugin_generation_(std::move(hugin_generation)),
        scoreboard_tone_(std::move(scoreboard_tone)) {}

  const std::string& generation() const {
    return generation_;
  }

  const std::string& authorization_id() const {
    return authorization_id_;
  }

  const std::string& scoreboard_property_value() const {
    return scoreboard_property_value_;
  }

  const std::string& hugin_generation() const {
    return hugin_generation_;
  }

  // What the stitcher did to the scoreboard's tones on this frame. A frame that says nothing is
  // not toned.
  const StitchedScoreboardTone& scoreboard_tone() const {
    return scoreboard_tone_;
  }

 private:
  std::string generation_;
  std::string authorization_id_;
  std::string scoreboard_property_value_;
  std::string hugin_generation_;
  StitchedScoreboardTone scoreboard_tone_;
};

inline NvDsMetaType stitched_output_generation_meta_type() {
  static const NvDsMetaType type = nvds_get_user_meta_type(const_cast<gchar*>("HSTREAM.STITCHED_OUTPUT_GENERATION"));
  return type;
}

inline gpointer copy_stitched_output_generation_meta(gpointer data, gpointer) noexcept {
  try {
    auto* user_meta = static_cast<NvDsUserMeta*>(data);
    const auto* payload =
        user_meta ? static_cast<const StitchedOutputGenerationPayload*>(user_meta->user_meta_data) : nullptr;
    return payload ? static_cast<gpointer>(new StitchedOutputGenerationPayload(*payload)) : nullptr;
  } catch (...) {
    return nullptr;
  }
}

inline void release_stitched_output_generation_meta(gpointer data, gpointer) noexcept {
  auto* user_meta = static_cast<NvDsUserMeta*>(data);
  if (!user_meta)
    return;
  delete static_cast<StitchedOutputGenerationPayload*>(user_meta->user_meta_data);
  user_meta->user_meta_data = nullptr;
}

inline const StitchedOutputGenerationPayload* find_stitched_output_generation_meta(
    const NvDsFrameMeta* frame_meta) noexcept {
  if (!frame_meta)
    return nullptr;
  for (const NvDsMetaList* item = frame_meta->frame_user_meta_list; item; item = item->next) {
    const auto* user_meta = static_cast<const NvDsUserMeta*>(item->data);
    if (user_meta && user_meta->base_meta.meta_type == stitched_output_generation_meta_type())
      return static_cast<const StitchedOutputGenerationPayload*>(user_meta->user_meta_data);
  }
  return nullptr;
}

inline bool add_stitched_output_generation_meta(
    NvDsFrameMeta* frame_meta,
    std::string generation,
    std::string authorization_id = {},
    std::string scoreboard_property_value = {},
    std::string hugin_generation = {},
    StitchedScoreboardTone scoreboard_tone = {}) noexcept {
  try {
    if (!frame_meta || !frame_meta->base_meta.batch_meta || generation.empty())
      return false;
    if (const auto* existing = find_stitched_output_generation_meta(frame_meta))
      return existing->generation() == generation && existing->authorization_id() == authorization_id &&
          existing->scoreboard_property_value() == scoreboard_property_value &&
          existing->hugin_generation() == hugin_generation && existing->scoreboard_tone() == scoreboard_tone;
    auto payload = std::make_unique<StitchedOutputGenerationPayload>(
        std::move(generation),
        std::move(authorization_id),
        std::move(scoreboard_property_value),
        std::move(hugin_generation),
        std::move(scoreboard_tone));
    NvDsUserMeta* user_meta = nvds_acquire_user_meta_from_pool(frame_meta->base_meta.batch_meta);
    if (!user_meta)
      return false;
    user_meta->user_meta_data = payload.release();
    user_meta->base_meta.meta_type = stitched_output_generation_meta_type();
    user_meta->base_meta.copy_func = copy_stitched_output_generation_meta;
    user_meta->base_meta.release_func = release_stitched_output_generation_meta;
    nvds_add_user_meta_to_frame(frame_meta, user_meta);
    return true;
  } catch (...) {
    return false;
  }
}

} // namespace hm::stitching
