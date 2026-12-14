#include "hstream/src/libs/stitching/VideoDiscovery.h"

#include <algorithm>
#include <cassert>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <iterator>
#include <regex>
#include <set>
#include <vector>

#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/common/ConfigLayers.h"
#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/common/StatusMacros.h"
#include "hstream/src/libs/common/UserConfig.h"
#include "hstream/src/libs/common/utils.h"

namespace hm::stitching {
namespace fs = std::filesystem;

namespace {
/** @brief Regular expression for GoPro files.
 *
 * Pattern: ^G[A-Z][0-9]{6}\.(MP4|mp4)$
 */
constexpr const char* GOPRO_FILE_PATTERN = R"(^G[A-Z][0-9]{6}\.(MP4|mp4)$)";

/** @brief Regular expression for Insta360 files.
 *
 * Pattern: ^VID_[0-9]{8}_[0-9]{6}_[0-9]{3}\.(MP4|mp4)$
 */
constexpr const char* INSTA360_FILE_PATTERN = R"(^(VID_[0-9]{8}_[0-9]{6}_[0-9]{3}\.(MP4|mp4))$)";

/** @brief Regular expression for left part files.
 *
 * Pattern: left-[0-9]\.mp4$
 */
constexpr const char* LEFT_PART_FILE_PATTERN = R"(left-[0-9]+\.(mp4|mkv|m4v)$)";

/** @brief Regular expression for right part files.
 *
 * Pattern: right-[0-9]\.mp4$
 */
constexpr const char* RIGHT_PART_FILE_PATTERN = R"(right-[0-9]+\.(mp4|mkv|m4v)$)";

/** @brief Regular expression for a plain left file.
 *
 * Pattern: left.mp4
 */
constexpr const char* LEFT_FILE_PATTERN = R"(left\.(mp4|mkv|m4v)$)";

/** @brief Regular expression for a plain right file.
 *
 * Pattern: right.mp4
 */
constexpr const char* RIGHT_FILE_PATTERN = R"(right\.(mp4|mkv|m4v)$)";

/** @brief Regular expression for a pre-stitched file.
 *
 * Pattern: stitched_output-with-audio\.(mp4|mkv)
 */
constexpr const char* STITCHED_FILE_PATTERN = R"(stitched_output-with-audio\.(mp4|mkv)$)";

/**
 * @brief Extracts the video and chapter numbers from a GoPro file name.
 *
 * The GoPro file pattern is assumed to be of the form "GXzzxxxx.mp4" where:
 * - 'G' is the first character.
 * - The second character is an uppercase GoPro file-type code.
 * - Characters at positions 2-3 (zero-indexed) represent the chapter number.
 * - Characters at positions 4-7 represent the video number.
 *
 * @param filename The path of the file.
 * @return A pair (video_number, chapter_number).
 */
std::pair<int, int> gopro_get_video_and_chapter(const fs::path& filename) {
  // Get the stem (filename without extension)
  std::string name = filename.stem().string();
  // Validate the pattern assumptions.
  assert(!name.empty() && name[0] == 'G');
  assert(name.size() >= 8 && std::isupper(static_cast<unsigned char>(name[1])));
  // Extract video number from characters at positions 4 to 7.
  int video = std::stoi(name.substr(4, 4));
  // Extract chapter number from characters at positions 2 to 3.
  int chapter = std::stoi(name.substr(2, 2));
  return {video, chapter};
}

/**
 * @brief Extracts the video identifier and chapter number from an Insta360 file name.
 *
 * Expected pattern (stem): VID_<YYYYMMDD>_<HHMMSS>_<chapter>
 *
 * @param filename The path of the file.
 * @param out_video_id Output parameter for the combined video identifier.
 * @param out_chapter Output parameter for the chapter number.
 * @return true if parsing succeeded, false otherwise.
 */
bool insta360_get_video_and_chapter(const fs::path& filename, long& out_video_id, int& out_chapter) {
  std::string name = filename.stem().string();
  std::vector<std::string> tokens;
  size_t start = 0;
  while (true) {
    size_t pos = name.find('_', start);
    if (pos == std::string::npos) {
      tokens.emplace_back(name.substr(start));
      break;
    }
    tokens.emplace_back(name.substr(start, pos - start));
    start = pos + 1;
  }
  if (tokens.size() < 4) {
    return false;
  }
  if (tokens[0] != "VID") {
    return false;
  }
  const std::string& date_token = tokens[1];
  const std::string& video_token = tokens[2];
  const std::string& chapter_token = tokens[3];
  try {
    out_video_id = std::stol(date_token + video_token);
    out_chapter = std::stoi(chapter_token);
  } catch (const std::exception&) {
    return false;
  }
  return true;
}

/**
 * @brief Gets the left/right part number from a file name.
 *
 * The function splits the file stem on '-' and returns the last token as an integer.
 *
 * @param filename The filename as a string.
 * @return The part number.
 */
int get_lr_part_number(const std::string& filename) {
  fs::path p(filename);
  std::string name = p.stem().string();
  // Split the name by '-' using find and substr.
  size_t pos = 0;
  size_t last_pos = 0;
  while ((pos = name.find('-', last_pos)) != std::string::npos) {
    last_pos = pos + 1;
  }
  // The last token is after the final '-'
  return std::stoi(name.substr(last_pos));
}

/**
 * @brief Finds all files in a directory that match a given regex pattern.
 *
 * This function iterates over the files in the specified directory and returns
 * a sorted vector of full file paths that match the provided regex.
 *
 * @param re_pattern The regex pattern as a string.
 * @param directory The directory to search.
 * @return A sorted vector of matching file paths.
 */
absl::StatusOr<std::vector<std::string>> find_matching_files(
    const std::string& re_pattern,
    const std::string& directory,
    const std::set<fs::path>& excluded) {
  std::regex pattern(re_pattern);
  std::vector<std::string> matching_files;
  if (!fs::is_directory(directory)) {
    return absl::InvalidArgumentError(TO_STRING("Directory \"" << directory << " doesn't exist or is not a directory"));
  }
  // Iterate over each file in the directory.
  for (const auto& entry : fs::directory_iterator(directory)) {
    std::string filename = entry.path().filename().string();
    if (std::regex_search(filename, pattern) && !excluded.count(fs::weakly_canonical(entry.path()))) {
      matching_files.push_back(entry.path().string());
    }
  }
  std::sort(matching_files.begin(), matching_files.end());
  return matching_files;
}

/**
 * @brief Prunes chapters from the videos dictionary.
 *
 * This function is intended to remove videos that do not have matching chapters.
 * Currently it is a placeholder that returns the original videos dictionary and an empty dictionary.
 *
 * @param videos The videos dictionary.
 * @return A pair where the first element is the pruned videos and the second element is the discarded videos.
 */
std::pair<VideosDict, VideosDict> prune_chapters(const VideosDict& videos) {
  // Placeholder: no pruning is performed.
  return {videos, VideosDict{}};
}

/**
 * @brief Find vendor-specific (GoPro / Insta360) chapter files in a directory.
 *
 * Returns a list of ((video_id, chapter), full_path) sorted by (video_id, chapter).
 */
absl::StatusOr<std::vector<std::pair<std::pair<long, int>, std::string>>> find_vendor_chapter_pairs(
    const std::string& directory,
    const std::set<fs::path>& excluded) {
  std::vector<std::pair<std::pair<long, int>, std::string>> pairs;

  // GoPro
  std::vector<std::string> files;
  HM_ASSIGN_OR_RETURN(files, find_matching_files(GOPRO_FILE_PATTERN, directory, excluded));
  for (const auto& f : files) {
    try {
      auto vc = gopro_get_video_and_chapter(fs::path(f));
      pairs.emplace_back(vc, f);
    } catch (const std::exception&) {
      continue;
    }
  }

  // Insta360
  HM_ASSIGN_OR_RETURN(files, find_matching_files(INSTA360_FILE_PATTERN, directory, excluded));
  for (const auto& f : files) {
    long video_id = 0;
    int chapter = 0;
    if (!insta360_get_video_and_chapter(fs::path(f), video_id, chapter)) {
      continue;
    }
    pairs.emplace_back(std::make_pair(video_id, chapter), f);
  }

  std::sort(pairs.begin(), pairs.end());
  return pairs;
}

/**
 * @brief Flatten vendor chapter pairs into a 1..N -> file map.
 */
VideoChapter pairs_to_linear_chapter_map(const std::vector<std::pair<std::pair<long, int>, std::string>>& pairs) {
  VideoChapter chapter_map;
  int chapter_index = 1;
  for (const auto& item : pairs) {
    chapter_map[chapter_index++] = item.second;
  }
  return chapter_map;
}

/**
 * @brief Collect left/right single or part files into a chapter map.
 *
 * If renumber is true, chapters are returned as 1..N in file order; otherwise
 * they retain the part number from the filename (e.g., left-3.mp4 -> 3).
 */
absl::StatusOr<VideoChapter> collect_lr_chapters(
    const std::string& directory,
    bool left_side,
    bool renumber,
    const std::set<fs::path>& excluded) {
  VideoChapter chapter_map;
  const char* single_pattern = left_side ? LEFT_FILE_PATTERN : RIGHT_FILE_PATTERN;
  const char* parts_pattern = left_side ? LEFT_PART_FILE_PATTERN : RIGHT_PART_FILE_PATTERN;

  // Single file (left.mp4 / right.mp4)
  std::vector<std::string> files;
  HM_ASSIGN_OR_RETURN(files, find_matching_files(single_pattern, directory, excluded));
  if (!files.empty()) {
    // Expect exactly one plain file; use the first.
    chapter_map[1] = files.front();
    return chapter_map;
  }

  // Parts (left-1.mp4, left-2.mp4, ...)
  HM_ASSIGN_OR_RETURN(files, find_matching_files(parts_pattern, directory, excluded));
  if (!files.empty()) {
    std::sort(files.begin(), files.end(), [](const std::string& a, const std::string& b) {
      return get_lr_part_number(a) < get_lr_part_number(b);
    });

    if (renumber) {
      int chapter_index = 1;
      for (const auto& f : files) {
        chapter_map[chapter_index++] = f;
      }
    } else {
      for (const auto& f : files) {
        chapter_map[get_lr_part_number(f)] = f;
      }
    }
  }

  return chapter_map;
}

/**
 * @brief Collect and order chapter files inside a directory.
 *
 * Strategy: prefer vendor-specific patterns (GoPro, Insta360) if found;
 * otherwise fall back to left/right patterns or one unnumbered video. Output keys are 1..N in
 * the discovered order.
 */
absl::StatusOr<VideoChapter> collect_chapters_for_dir(
    const std::string& directory,
    const std::set<fs::path>& excluded) {
  // Vendor-specific (GoPro, Insta360)
  std::vector<std::pair<std::pair<long, int>, std::string>> pairs;
  HM_ASSIGN_OR_RETURN(pairs, find_vendor_chapter_pairs(directory, excluded));
  if (!pairs.empty()) {
    return pairs_to_linear_chapter_map(pairs);
  }

  // Plain left/right within this directory, renumbered 1..N
  VideoChapter chapter_map;
  HM_ASSIGN_OR_RETURN(chapter_map, collect_lr_chapters(directory, /*left_side=*/true, /*renumber=*/true, excluded));
  if (!chapter_map.empty()) {
    return chapter_map;
  }
  HM_ASSIGN_OR_RETURN(chapter_map, collect_lr_chapters(directory, /*left_side=*/false, /*renumber=*/true, excluded));
  if (!chapter_map.empty()) {
    return chapter_map;
  }
  // Add imports each unnumbered file into its own camN directory. Do not infer
  // a chapter order if a manually assembled directory contains several files.
  for (const auto& entry : fs::directory_iterator(directory)) {
    if (entry.is_regular_file() && IsStandaloneCameraFile(entry.path().filename().string()) &&
        !excluded.count(fs::weakly_canonical(entry.path()))) {
      if (!chapter_map.empty()) {
        return absl::InvalidArgumentError("Auto requires one unnumbered recording per camera directory: " + directory);
      }
      chapter_map[1] = entry.path().string();
    }
  }
  return chapter_map;
}

int cam_index(const std::string& name) {
  for (size_t i = 0; i < name.size(); ++i) {
    if (std::isdigit(static_cast<unsigned char>(name[i]))) {
      size_t j = i;
      while (j < name.size() && std::isdigit(static_cast<unsigned char>(name[j]))) {
        ++j;
      }
      try {
        return std::stoi(name.substr(i, j - i));
      } catch (const std::exception&) {
        return 0;
      }
    }
  }
  return 0;
}

} // namespace

bool IsStandaloneCameraFile(const std::string& filename) {
  static const std::regex pattern(kStandaloneCameraFilePattern, std::regex::icase);
  return std::regex_match(filename, pattern);
}

absl::Status ValidateCameraChapters(const std::map<std::string, std::vector<std::string>>& cameras) {
  using Chapters = std::map<std::pair<size_t, int>, std::string>;
  std::map<std::string, std::vector<std::pair<std::string, Chapters>>> references;
  static const std::regex gopro(GOPRO_FILE_PATTERN), insta360(INSTA360_FILE_PATTERN);
  static const std::regex parts(R"((left|right)-([0-9]+)\.(mp4|mkv|m4v)$)", std::regex::icase);
  for (const auto& [camera, files] : cameras) {
    std::map<std::string, std::map<long, std::map<int, std::string>>> recordings;
    for (const auto& file : files) {
      const auto name = fs::path(file).filename().string();
      std::smatch match;
      if (std::regex_match(name, gopro)) {
        const auto [recording, chapter] = gopro_get_video_and_chapter(name);
        recordings["GoPro"][recording][chapter] = name;
      } else if (std::regex_match(name, insta360)) {
        long recording;
        int chapter;
        if (insta360_get_video_and_chapter(name, recording, chapter))
          recordings["Insta360"][recording][chapter] = name;
      } else if (std::regex_search(name, match, parts)) {
        try {
          recordings["numbered parts"][0][std::stoi(match[2].str())] = name;
        } catch (const std::exception&) {
          return absl::InvalidArgumentError("Invalid chapter number in " + name);
        }
      }
    }
    for (const auto& [scheme, groups] : recordings) {
      Chapters chapters;
      size_t recording = 0;
      for (const auto& [id, group] : groups) {
        ++recording;
        for (const auto& [chapter, name] : group)
          chapters[{recording, chapter}] = name;
      }
      const auto missing = [&](const std::string& absent,
                               const Chapters& available,
                               const std::string& present,
                               const Chapters& expected) {
        for (const auto& [key, name] : expected) {
          const auto first = available.lower_bound({key.first, 0});
          if (first == available.end() || first->first.first != key.first)
            continue;
          const auto last = std::prev(available.lower_bound({key.first + 1, 0}));
          // Cameras can roll chapters at different rates or stop at different
          // times. Extra trailing chapters do not establish a missing input.
          if (key.second > last->first.second)
            continue;
          if (!available.count(key))
            return absl::InvalidArgumentError(
                "Camera " + absent + " is missing " + scheme + " chapter " + std::to_string(key.second) +
                " in recording " + std::to_string(key.first) + "; camera " + present + " has " + name + ".");
        }
        return absl::OkStatus();
      };
      for (const auto& [peer, peer_chapters] : references[scheme]) {
        HM_RETURN_IF_ERROR(missing(camera, chapters, peer, peer_chapters));
        HM_RETURN_IF_ERROR(missing(peer, peer_chapters, camera, chapters));
      }
      references[scheme].emplace_back(camera, std::move(chapters));
    }
  }
  return absl::OkStatus();
}

absl::Status ValidateDiscoveredCameraChapters(const VideosDict& cameras) {
  std::map<std::string, std::vector<std::string>> playlists;
  const bool paired = cameras.count("left") && cameras.count("right");
  for (const auto& [camera, chapters] : cameras)
    if (camera != "stitched" && (!paired || camera == "left" || camera == "right"))
      for (const auto& [number, file] : chapters)
        playlists[camera].push_back(file);
  return ValidateCameraChapters(playlists);
}

/**
 * @brief Retrieves available videos in the given directory.
 *
 * The function searches for files that match the GoPro pattern as well as left/right file patterns.
 * It builds a dictionary mapping each video (or left/right identifier) to a mapping of chapter numbers to filenames.
 *
 * @param dir_name The directory name.
 * @param prune If true, prunes videos that don't have matching chapters.
 * @return The videos dictionary.
 */
static absl::StatusOr<VideosDict> discover_videos(
    const std::string& dir_name,
    bool prune,
    const std::set<fs::path>& excluded) {
  if (!fs::is_directory(dir_name)) {
    return absl::InvalidArgumentError(
        TO_STRING("Directory \"" << dir_name << "\" doesn't exist or is not a directory"));
  }

  VideosDict videos_dict;

  // Prefer camera-specific subdirectories cam1, cam2, ... when present.
  std::vector<std::string> cam_dirs;
  std::regex cam_pattern(R"(cam[0-9]+)", std::regex::icase);
  for (const auto& entry : fs::directory_iterator(dir_name)) {
    if (entry.is_symlink() || !entry.is_directory()) {
      continue;
    }
    const std::string name = entry.path().filename().string();
    if (std::regex_match(name, cam_pattern)) {
      cam_dirs.push_back(name);
    }
  }

  if (!cam_dirs.empty()) {
    std::sort(cam_dirs.begin(), cam_dirs.end(), [](const std::string& a, const std::string& b) {
      return cam_index(a) < cam_index(b);
    });

    for (const auto& cam_name : cam_dirs) {
      std::string cam_path = (fs::path(dir_name) / cam_name).string();
      VideoChapter chapter_map;
      HM_ASSIGN_OR_RETURN(chapter_map, collect_chapters_for_dir(cam_path, excluded));
      if (!chapter_map.empty()) {
        videos_dict[cam_name] = std::move(chapter_map);
      }
    }

    if (!videos_dict.empty()) {
      if (prune) {
        auto [pruned, discarded] = prune_chapters(videos_dict);
        if (!discarded.empty()) {
          std::cout << "Discarding videos:" << std::endl;
          for (const auto& [key, _] : discarded) {
            std::cout << "Key: " << key << std::endl;
          }
        }
        return pruned;
      }
      return videos_dict;
    }
  }

  // Fallback: scan the root directory.
  std::vector<std::pair<std::pair<long, int>, std::string>> vendor_pairs;
  HM_ASSIGN_OR_RETURN(vendor_pairs, find_vendor_chapter_pairs(dir_name, excluded));
  for (const auto& item : vendor_pairs) {
    long video_id = item.first.first;
    int chapter = item.first.second;
    const std::string& file = item.second;
    std::string video_key = std::to_string(video_id);
    videos_dict[video_key][chapter] = file;
  }

  // Plain left/right in the root directory (non-renumbered chapters).
  VideoChapter left_map;
  HM_ASSIGN_OR_RETURN(left_map, collect_lr_chapters(dir_name, /*left_side=*/true, /*renumber=*/false, excluded));
  if (!left_map.empty()) {
    videos_dict["left"] = left_map;
  }
  VideoChapter right_map;
  HM_ASSIGN_OR_RETURN(right_map, collect_lr_chapters(dir_name, /*left_side=*/false, /*renumber=*/false, excluded));
  if (!right_map.empty()) {
    videos_dict["right"] = right_map;
  }

  // Process any pre-stitched files.
  std::vector<std::string> stitched_files;
  HM_ASSIGN_OR_RETURN(stitched_files, find_matching_files(STITCHED_FILE_PATTERN, dir_name, excluded));
  if (!stitched_files.empty()) {
    std::sort(stitched_files.begin(), stitched_files.end());
    videos_dict["stitched"][1] = stitched_files.back();
  }

  // Optionally prune chapters.
  if (prune) {
    auto [pruned, discarded] = prune_chapters(videos_dict);
    if (!discarded.empty()) {
      std::cout << "Discarding videos:" << std::endl;
      for (const auto& [key, chapters] : discarded) {
        std::cout << "Key: " << key << std::endl;
      }
    }
    return pruned;
  }

  return videos_dict;
}

static absl::StatusOr<VideosDict> discover_camera_recordings(
    const std::string& directory,
    bool prune,
    const YAML::Node* effective_config,
    const std::vector<std::string>& assigned_files) {
  try {
    const auto baseline = baseline_config::load();
    if (!baseline.ok())
      return baseline.status();
    YAML::Node owned = YAML::Clone(baseline->values);
    if (!effective_config) {
      // Library callers without a user home have no personal overlay. An
      // explicitly pinned workflow snapshot remains authoritative without HOME.
      if (std::getenv("HOME") || std::getenv("HSTREAM_USER_CONFIG_SNAPSHOT")) {
        const auto user = user_config::load_snapshot();
        if (!user.ok())
          return user.status();
        owned = config::MergeNodes(owned, user->values, false);
      }
      const auto path = fs::path(directory) / "_hockeymon/config.yaml";
      if (fs::exists(path))
        owned = config::MergeNodes(owned, YAML::LoadFile(path.string()), false);
    } else
      owned = config::MergeNodes(owned, *effective_config, false);
    const auto camera = owned["rink"]["scoreboard"]["camera"];
    // Disabling the overlay does not turn its configured recordings into
    // game cameras. Clearing the file selection releases that separate role.
    std::set<fs::path> excluded;
    for (const auto& path : assigned_files)
      excluded.insert(fs::weakly_canonical(fs::path(directory) / path));
    for (const auto& file : camera["files"])
      excluded.insert(fs::weakly_canonical(fs::path(directory) / file.as<std::string>()));
    return discover_videos(directory, prune, excluded);
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(std::string("Cannot resolve scoreboard-only camera recordings: ") + error.what());
  }
}

absl::StatusOr<VideosDict> get_available_videos(
    const std::string& directory,
    bool prune,
    const YAML::Node* effective_config) {
  return discover_camera_recordings(directory, prune, effective_config, {});
}

namespace {
std::vector<std::string> sequence_path_values(const YAML::Node& root, const std::string& path) {
  const auto node = get_node(root, path);
  return node && node->IsSequence() ? node->as<std::vector<std::string>>() : std::vector<std::string>{};
}

std::string explicit_file_chapter_key(const std::string& file) {
  const std::string filename = fs::path(file).filename().string();
  std::smatch match;
  static const std::regex gopro_pattern(R"(^G[A-Z]([0-9]{2})([0-9]{4})\.(MP4|mp4)$)");
  static const std::regex insta360_pattern(R"(^VID_([0-9]{8})_([0-9]{6})_([0-9]{3})\.(MP4|mp4)$)");
  static const std::regex left_right_pattern(R"((left|right)(?:-([0-9]+))?\.(mp4|mkv|m4v)$)", std::regex::icase);
  if (std::regex_search(filename, match, gopro_pattern)) {
    return "gopro:" + match[2].str() + ":" + match[1].str();
  }
  if (std::regex_search(filename, match, insta360_pattern)) {
    return "insta360:" + match[1].str() + ":" + match[2].str() + ":" + match[3].str();
  }
  if (std::regex_search(filename, match, left_right_pattern)) {
    std::string part = match[2].matched ? match[2].str() : "1";
    const size_t first_nonzero = part.find_first_not_of('0');
    part = first_nonzero == std::string::npos ? "0" : part.substr(first_nonzero);
    const std::string digits = std::to_string(part.size());
    return "lr:" + std::string(10 - std::min<size_t>(digits.size(), 10), '0') + digits + ":" + part;
  }
  return {};
}

bool normalize_playlist(const std::vector<std::string>& files, std::vector<std::string>& normalized) {
  std::map<std::string, std::string> indexed;
  std::set<std::string> schemes;
  std::set<std::string> unique_paths;
  for (const std::string& file : files) {
    if (!unique_paths.insert(file).second) {
      return false;
    }
    const std::string chapter = explicit_file_chapter_key(file);
    if (!chapter.empty() && !indexed.emplace(chapter, file).second) {
      return false;
    }
    if (!chapter.empty()) {
      schemes.insert(chapter.substr(0, chapter.find(':')));
    }
  }
  if (indexed.size() == files.size() && schemes.size() == 1) {
    for (const auto& [_, file] : indexed) {
      normalized.emplace_back(file);
    }
  } else {
    normalized = files;
  }
  return true;
}

} // namespace

bool refresh_generated_camera_roles(
    const YAML::Node& config,
    const ExplicitStitchingVideoSelection& selection,
    const stitching::VideosDict& discovered) {
  if (selection.ui_roles_are_authoritative || (!selection.left_is_explicit && !selection.right_is_explicit) ||
      discovered.empty() || discovered.count("left") || discovered.count("right"))
    return false;
  static const std::regex cam_pattern(R"(cam[0-9]+)", std::regex::icase);
  if (std::any_of(discovered.begin(), discovered.end(), [](const auto& item) {
        return std::regex_match(item.first, cam_pattern);
      }))
    return true;
  // Root GoPro and Insta360 recordings use numeric group IDs. Their generated
  // roles also expire when a source edit changes the pixels used to infer them.
  return discovered.size() == 2 && !discovered.count("stitched") &&
      get_node_value<std::string>(config, "hstream_ui.stitching_calibration.stale_from", "") == "input";
}

ExplicitStitchingVideoSelection select_explicit_stitching_videos(const YAML::Node& config, bool force) {
  ExplicitStitchingVideoSelection selection;
  const std::vector<std::string> ui_left = sequence_path_values(config, "hstream_ui.video_roles.left");
  const std::vector<std::string> ui_right = sequence_path_values(config, "hstream_ui.video_roles.right");
  selection.ui_roles_are_authoritative = !ui_left.empty() || !ui_right.empty();

  if ((!ui_left.empty() && !normalize_playlist(ui_left, selection.left)) ||
      (!ui_right.empty() && !normalize_playlist(ui_right, selection.right))) {
    selection.error = "Explicit UI Left/Right roles have incompatible or duplicate chapter names";
    return selection;
  }

  if (!ui_left.empty() && !ui_right.empty()) {
    // Chapter gaps are advisory: the UI confirms them and unattended launches log a warning.
    selection.left_is_explicit = true;
    selection.right_is_explicit = true;
  } else if (!ui_left.empty()) {
    selection.left_is_explicit = true;
  } else if (!ui_right.empty()) {
    selection.right_is_explicit = true;
  } else if (!force) {
    selection.left = sequence_path_values(config, "game.videos.left");
    selection.right = sequence_path_values(config, "game.videos.right");
    auto has_duplicate_path = [](const std::vector<std::string>& files) {
      std::set<std::string> unique;
      return std::any_of(
          files.begin(), files.end(), [&](const std::string& file) { return !unique.insert(file).second; });
    };
    if (has_duplicate_path(selection.left) || has_duplicate_path(selection.right)) {
      selection.error = "Persisted Left/Right camera playlists contain a duplicate path";
      return selection;
    }
    selection.left_is_explicit = !selection.left.empty();
    selection.right_is_explicit = !selection.right.empty();
  }
  return selection;
}

absl::Status validate_mixed_explicit_auto_playlists(
    bool left_is_explicit,
    bool right_is_explicit,
    size_t auto_left_chapters,
    size_t auto_right_chapters) {
  if (left_is_explicit == right_is_explicit) {
    return absl::OkStatus();
  }
  const size_t auto_chapters = left_is_explicit ? auto_right_chapters : auto_left_chapters;
  if (auto_chapters <= 1) {
    return absl::OkStatus();
  }
  return absl::InvalidArgumentError(
      "Mixed Explicit/Auto camera selection is ambiguous when the Auto side has multiple physical chapter files. "
      "Select both Left and Right explicitly, or use Auto for both cameras.");
}

absl::StatusOr<VideosDict> SelectDecodePlaylists(const std::string& game, const YAML::Node& config) {
  const auto roles = select_explicit_stitching_videos(config, false);
  if (!roles.error.empty())
    return absl::InvalidArgumentError(roles.error);
  // Center can stand alone or accompany the pair. UI imports live outside
  // discovery, but a saved role can also point at an ordinary camera chapter.
  std::vector<std::string> center;
  if (!normalize_playlist(sequence_path_values(config, "hstream_ui.video_roles.center"), center))
    return absl::InvalidArgumentError("Explicit Center playlist has duplicate chapters");
  VideosDict found;
  HM_ASSIGN_OR_RETURN(found, discover_camera_recordings(game, false, &config, center));
  const bool refresh = refresh_generated_camera_roles(config, roles, found);
  found.erase("stitched");
  VideosDict selected;
  auto add_files = [&](const std::string& name, const std::vector<std::string>& files) {
    int chapter = 0;
    for (const auto& file : files)
      selected[name][++chapter] = (fs::path(game) / file).string();
  };
  if (!refresh && (roles.left_is_explicit || roles.right_is_explicit)) {
    auto count = [&](const char* name) { return found.count(name) ? found.at(name).size() : 0; };
    HM_RETURN_IF_ERROR(validate_mixed_explicit_auto_playlists(
        roles.left_is_explicit, roles.right_is_explicit, count("left"), count("right")));
    for (const std::string name : {"left", "right"}) {
      const auto& files = name == "left" ? roles.left : roles.right;
      if (files.empty()) {
        if (found.count(name))
          selected[name] = found.at(name);
        else if (!found.count("left") && !found.count("right")) {
          // An explicit single camera can also appear in discovery. Any other
          // unnamed group leaves the Auto side ambiguous, just as in stitching.
          std::set<fs::path> assigned;
          for (const auto& file : (name == "left" ? roles.right : roles.left))
            assigned.insert(fs::weakly_canonical(fs::path(game) / file));
          for (const auto& [key, chapters] : found) {
            const bool same_camera = std::any_of(chapters.begin(), chapters.end(), [&](const auto& chapter) {
              return assigned.count(fs::weakly_canonical(chapter.second));
            });
            if (!same_camera)
              return absl::InvalidArgumentError("Cannot infer the Auto side of a partial camera selection");
          }
        }
      } else {
        add_files(name, files);
      }
    }
  } else if (found.count("left") && found.count("right")) {
    selected = {{"left", found.at("left")}, {"right", found.at("right")}};
  } else {
    selected = std::move(found);
  }
  add_files("center", center);
  if (selected.empty())
    return absl::NotFoundError("No camera recordings selected in " + game);
  return selected;
}

} // namespace hm::stitching
