#include "hstream/src/libs/stitching/RecordedSourceNames.h"
#include "hstream/src/libs/common/GameStorage.h"

#include <unistd.h>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>

namespace fs = std::filesystem;
using namespace hm::stitching;

namespace {
void check(bool condition, const char* message) {
  if (!condition)
    throw std::runtime_error(message);
}

StitchCameraOptics optics(double horizontal_fov, double vertical_fov = 70) {
  StitchCameraOptics camera;
  camera.horizontal_fov = horizontal_fov;
  camera.vertical_fov = vertical_fov;
  return camera;
}

StitchCameraSelection selection(const StitchInputCameras& cameras) {
  StitchCameraSelection camera;
  camera.input_cameras = cameras;
  return camera;
}

fs::path recording(const fs::path& path) {
  fs::create_directories(path.parent_path());
  std::ofstream(path) << "recording";
  return path;
}

// A game staged under names of its own, as the web service stages one: every
// recording stays where it is, and the game holds a link to it in a directory
// of that source, both listed in the game's inventory as input references.
struct Staged {
  fs::path game;

  explicit Staged(const fs::path& directory) : game(directory) {
    fs::create_directories(game);
    check(hm::game_storage::EnsureStateDirectory(game).ok(), "create the staged game's private state");
  }
  void list(const std::string& name) const {
    check(
        hm::game_storage::RegisterInput(game, fs::path(name).parent_path(), "source-staging").ok() &&
            hm::game_storage::RegisterInput(game, name, "source-staging").ok(),
        "list a staged link in the inventory");
  }
  std::string link(const std::string& role, const fs::path& target, bool listed = true) const {
    const std::string directory = "_hockeymon/hstream-ui/" + role + "/set-" + role;
    const std::string name = directory + "/" + target.filename().string();
    fs::create_directories(game / directory);
    fs::create_symlink(target, game / name);
    if (listed)
      list(name);
    return name;
  }
};

bool corresponds(const std::optional<StitchCameraSelection>& restated, const StitchCameraSelection& recorded) {
  return restated.has_value() && *restated == recorded;
}

void run(const fs::path& root) {
  // The game the calibration was made in holds its recordings under these
  // names, and the calibration's record of its canvas names them so.
  const fs::path original = root / "original";
  const fs::path first = recording(original / "GX01.MP4"), second = recording(original / "GX02.MP4");
  const auto wide = optics(125.1), narrow = optics(97.1, 60);
  const auto recorded = selection({{"GX01.MP4", wide}, {"GX02.MP4", narrow}});

  // Both sources through listed links into one directory. The staged names
  // sort the other way round than the recorded ones: the pairing is by the
  // recording a link leads to, never by position.
  {
    const Staged staged(root / "staged");
    const auto right = staged.link("right", first), left = staged.link("left", second);
    check(left < right, "the staged names order the sources the other way round");
    const auto same = selection({{"GX01.MP4", wide}, {"GX02.MP4", wide}});
    check(
        corresponds(
            stitch_cameras_under_recorded_names(staged.game, same, selection({{right, wide}, {left, wide}})), same),
        "two equal records under staged names are the recorded ones");
    const auto restated =
        stitch_cameras_under_recorded_names(staged.game, recorded, selection({{right, wide}, {left, narrow}}));
    check(corresponds(restated, recorded), "two different records are compared each with its own source's");
    check(
        restated->input_cameras.count("GX01.MP4") == 1 && restated->input_cameras.count("GX02.MP4") == 1,
        "the configured records come back under the recorded names");
    const auto swapped =
        stitch_cameras_under_recorded_names(staged.game, recorded, selection({{right, narrow}, {left, wide}}));
    check(swapped.has_value() && *swapped != recorded, "two records exchanged between the sources are a change");
    const auto changed =
        stitch_cameras_under_recorded_names(staged.game, recorded, selection({{right, wide}, {left, optics(98, 60)}}));
    check(changed.has_value() && *changed != recorded, "one source's changed record is a change");
    // A flip is part of a source's record.
    auto flipped = narrow;
    flipped.flip.horizontal = true;
    const auto with_flip =
        stitch_cameras_under_recorded_names(staged.game, recorded, selection({{right, wide}, {left, flipped}}));
    check(with_flip.has_value() && *with_flip != recorded, "a flip on one source is a change");
    const auto recorded_flip = selection({{"GX01.MP4", wide}, {"GX02.MP4", flipped}});
    check(
        corresponds(
            stitch_cameras_under_recorded_names(
                staged.game, recorded_flip, selection({{right, wide}, {left, flipped}})),
            recorded_flip),
        "a recorded flip stays with its own source");
    // The game reached through another path is the same game.
    fs::create_directory_symlink(staged.game, root / "staged-alias");
    check(
        corresponds(
            stitch_cameras_under_recorded_names(
                root / "staged-alias", recorded, selection({{right, wide}, {left, narrow}})),
            recorded),
        "a game directory named through a link is resolved first");
  }

  // Names that lie below directories of the game, as the main window's own
  // import leaves them.
  {
    const fs::path game = root / "imported";
    const auto left = recording(game / "_hockeymon/hstream-ui/left/GX03.MP4"),
               right = recording(game / "_hockeymon/hstream-ui/right/GX04.MP4");
    const auto names =
        selection({{"_hockeymon/hstream-ui/left/GX03.MP4", wide}, {"_hockeymon/hstream-ui/right/GX04.MP4", narrow}});
    const Staged staged(root / "staged-imported");
    const auto a = staged.link("left", left), b = staged.link("right", right);
    check(
        corresponds(
            stitch_cameras_under_recorded_names(staged.game, names, selection({{a, wide}, {b, narrow}})), names),
        "a recorded name of several components is the end of the recording's path");
  }

  // The game the calibration was made in may itself name a recording by a link
  // it keeps to it, as the main window's import does: the recorded name is
  // that link's path, and it leads to the recording.
  {
    const fs::path game = root / "linked";
    const auto left = recording(game / "GX07.MP4"), right = recording(game / "GX08.MP4");
    fs::create_directories(game / "_hockeymon/hstream-ui/left");
    fs::create_directories(game / "_hockeymon/hstream-ui/right");
    fs::create_symlink(left, game / "_hockeymon/hstream-ui/left/GX07.MP4");
    fs::create_symlink(right, game / "_hockeymon/hstream-ui/right/GX08.MP4");
    const auto names =
        selection({{"_hockeymon/hstream-ui/left/GX07.MP4", wide}, {"_hockeymon/hstream-ui/right/GX08.MP4", narrow}});
    const Staged staged(root / "staged-linked");
    const auto a = staged.link("left", left), b = staged.link("right", right);
    check(
        corresponds(
            stitch_cameras_under_recorded_names(staged.game, names, selection({{a, wide}, {b, narrow}})), names),
        "a recorded name that is the first game's own link leads to the recording");
    const auto exchanged = stitch_cameras_under_recorded_names(staged.game, names, selection({{a, narrow}, {b, wide}}));
    check(exchanged.has_value() && *exchanged != names, "and its records exchanged are a change");
    // The same file names elsewhere are other recordings than the links lead to.
    const Staged other(root / "staged-linked-elsewhere");
    const auto c = other.link("left", recording(root / "second-card/GX07.MP4")),
               d = other.link("right", recording(root / "second-card/GX08.MP4"));
    check(
        !stitch_cameras_under_recorded_names(other.game, names, selection({{c, wide}, {d, narrow}})).has_value(),
        "recordings of the same file names that the recorded links do not lead to correspond to nothing");
  }

  // Other footage under the staged names: no correspondence, whatever its optics.
  {
    const Staged staged(root / "other-footage");
    const auto a = staged.link("left", recording(root / "elsewhere/A001.MP4")),
               b = staged.link("right", recording(root / "elsewhere/A002.MP4"));
    check(
        !stitch_cameras_under_recorded_names(staged.game, recorded, selection({{a, wide}, {b, narrow}})).has_value(),
        "recordings that are not the recorded names correspond to nothing");
    // The same file names in another place than the other source's.
    const Staged split(root / "two-directories");
    const auto c = split.link("left", first), d = split.link("right", recording(root / "moved/GX02.MP4"));
    check(
        !stitch_cameras_under_recorded_names(split.game, recorded, selection({{c, wide}, {d, narrow}})).has_value(),
        "the two recordings have their recorded names in one directory or in none");
  }

  // What a relative name cannot tell is a game from a copy of it: it says
  // where a file is in its game, not where the game is. The recorded names in
  // one other directory correspond, as a copied game's recordings do.
  {
    const Staged staged(root / "copied-game");
    const auto a = staged.link("left", recording(root / "copy-of-original/GX01.MP4")),
               b = staged.link("right", recording(root / "copy-of-original/GX02.MP4"));
    check(
        corresponds(
            stitch_cameras_under_recorded_names(staged.game, recorded, selection({{a, wide}, {b, narrow}})), recorded),
        "recordings under the recorded names in one other directory are those of a copy of the game");
  }

  // Names that fit both ways round: one directory above the recordings holds
  // each recorded name as a link to the other's recording. Which source is
  // which is then not on disk, and no order of trying may decide it.
  {
    const fs::path inner = root / "crossed/inner";
    const auto one = recording(inner / "GX01.MP4"), other = recording(inner / "GX02.MP4");
    fs::create_symlink(other, root / "crossed/GX01.MP4");
    fs::create_symlink(one, root / "crossed/GX02.MP4");
    // The staged names sort one way, then the other.
    for (const bool reversed : {false, true}) {
      const Staged staged(root / (reversed ? "crossed-staged-reversed" : "crossed-staged"));
      const auto a = staged.link(reversed ? "right" : "left", one), b = staged.link(reversed ? "left" : "right", other);
      check(
          !stitch_cameras_under_recorded_names(staged.game, recorded, selection({{a, wide}, {b, narrow}})).has_value(),
          "names that lead to the recordings both ways round say nothing of which is which");
    }
  }

  // A record whose names the game itself has is that game's own: compared by
  // name, and never read above the recordings. The links of a game the main
  // window imported can cross the names of the place their recordings are in
  // (two cards that hold one file name, the second camera imported first):
  // read there, each name would be the other source's file.
  {
    const fs::path footage = root / "footage";
    const auto one = recording(footage / "cam1/X.MP4"), other = recording(footage / "cam2/X.MP4");
    const Staged imported(root / "crossed-import");
    const auto import = [&](const std::string& name, const fs::path& target) {
      fs::create_directories((imported.game / name).parent_path());
      fs::create_symlink(target, imported.game / name);
      imported.list(name);
    };
    import("cam1/X.MP4", other);
    import("cam2/X.MP4", one);
    const auto names = selection({{"cam1/X.MP4", wide}, {"cam2/X.MP4", narrow}});
    check(
        !stitch_cameras_under_recorded_names(
             imported.game, names, selection({{"cam1/X.MP4", narrow}, {"cam2/X.MP4", wide}}))
             .has_value(),
        "a game's own recorded names are compared by name, whatever answers to them above their recordings");
    // A source imported again under a third name: the game still has both recorded names.
    import("cam3/X.MP4", one);
    check(
        !stitch_cameras_under_recorded_names(
             imported.game, names, selection({{"cam1/X.MP4", narrow}, {"cam3/X.MP4", wide}}))
             .has_value(),
        "a game that has both recorded names is compared by name under whatever names it is configured");
  }

  // A staged name can be a recorded name too, of another recording: the web
  // service stages a camera folder's recordings one directory on (`cam2/` as
  // `cam3/`, `cam3/` as `cam4/`). The staged game has not both recorded
  // names, so they are read, and each through its own link.
  {
    const fs::path folder = root / "camera-folders";
    const auto second_camera = recording(folder / "cam2/X.MP4"), third_camera = recording(folder / "cam3/X.MP4");
    const Staged staged(root / "staged-camera-folders");
    fs::create_directories(staged.game / "cam3");
    fs::create_directories(staged.game / "cam4");
    fs::create_symlink(second_camera, staged.game / "cam3/X.MP4");
    fs::create_symlink(third_camera, staged.game / "cam4/X.MP4");
    staged.list("cam3/X.MP4");
    staged.list("cam4/X.MP4");
    const auto names = selection({{"cam2/X.MP4", wide}, {"cam3/X.MP4", narrow}});
    check(
        corresponds(
            stitch_cameras_under_recorded_names(
                staged.game, names, selection({{"cam3/X.MP4", wide}, {"cam4/X.MP4", narrow}})),
            names),
        "a staged name that is another recording's recorded name is read through its own link");
    const auto exchanged = stitch_cameras_under_recorded_names(
        staged.game, names, selection({{"cam3/X.MP4", narrow}, {"cam4/X.MP4", wide}}));
    check(exchanged.has_value() && *exchanged != names, "and the two records exchanged are a change there");
  }

  // A link the inventory does not list.
  {
    const Staged staged(root / "unlisted");
    const auto a = staged.link("left", first), b = staged.link("right", second, /*listed=*/false);
    check(
        !stitch_cameras_under_recorded_names(staged.game, recorded, selection({{a, wide}, {b, narrow}})).has_value(),
        "a link nobody registered as an input stands for nothing");
    staged.list(b);
    check(
        corresponds(
            stitch_cameras_under_recorded_names(staged.game, recorded, selection({{a, wide}, {b, narrow}})), recorded),
        "the same link, listed, stands for its recording");
  }

  // A directory above a listed link that has become a link itself.
  {
    const Staged staged(root / "indirect-parent");
    const auto a = staged.link("left", first), b = staged.link("right", second);
    const fs::path directory = (staged.game / b).parent_path();
    fs::rename(directory, directory.parent_path() / "moved");
    fs::create_directory_symlink(directory.parent_path() / "moved", directory);
    check(fs::canonical(staged.game / b) == second, "the name still leads to the recording");
    check(
        !stitch_cameras_under_recorded_names(staged.game, recorded, selection({{a, wide}, {b, narrow}})).has_value(),
        "a link below a directory that is itself a link is not followed");
  }

  // A listed link whose recording is gone, or that leads to no recording.
  {
    const Staged staged(root / "missing-target");
    const auto gone = recording(root / "temporary/GX02.MP4");
    const auto a = staged.link("left", first), b = staged.link("right", gone);
    fs::remove(gone);
    check(
        !stitch_cameras_under_recorded_names(staged.game, recorded, selection({{a, wide}, {b, narrow}})).has_value(),
        "a link without its recording stands for nothing");
    const fs::path game = root / "directories";
    fs::create_directories(game / "GX05.MP4");
    fs::create_directories(game / "GX06.MP4");
    const Staged folders(root / "directory-targets");
    const auto c = folders.link("left", game / "GX05.MP4"), d = folders.link("right", game / "GX06.MP4");
    check(
        !stitch_cameras_under_recorded_names(
             folders.game, selection({{"GX05.MP4", wide}, {"GX06.MP4", narrow}}), selection({{c, wide}, {d, narrow}}))
             .has_value(),
        "a link that leads to a directory stands for no recording");
  }

  // A listed name that is a file of the game now, not a link.
  {
    const Staged staged(root / "copied");
    fs::create_directories(staged.game / "cam");
    fs::create_symlink(first, staged.game / "cam/GX01.MP4");
    fs::create_symlink(second, staged.game / "cam/GX02.MP4");
    staged.list("cam/GX01.MP4");
    staged.list("cam/GX02.MP4");
    const auto configured = selection({{"cam/GX01.MP4", wide}, {"cam/GX02.MP4", narrow}});
    check(
        corresponds(stitch_cameras_under_recorded_names(staged.game, recorded, configured), recorded),
        "two listed links in one directory of the game");
    for (const char* name : {"cam/GX01.MP4", "cam/GX02.MP4"}) {
      fs::remove(staged.game / name);
      std::ofstream(staged.game / name) << "a copy";
    }
    check(
        !stitch_cameras_under_recorded_names(staged.game, recorded, configured).has_value(),
        "a file that replaced a listed link is not the recording the link led to");
  }

  // Recorded names that are absolute: the file itself.
  {
    const auto far = recording(root / "library/a/FAR1.MP4"), near = recording(root / "library/b/NEAR1.MP4");
    fs::create_directory_symlink(root / "library/b", root / "library-b");
    // One name is written through a directory link, as a game may have reached it.
    const auto absolute = selection({{far.string(), wide}, {(root / "library-b/NEAR1.MP4").string(), narrow}});
    const Staged staged(root / "absolute");
    const auto a = staged.link("left", far), b = staged.link("right", near);
    check(
        corresponds(
            stitch_cameras_under_recorded_names(staged.game, absolute, selection({{a, wide}, {b, narrow}})), absolute),
        "an absolute recorded name is that file, by whatever path it is written");
    const Staged copies(root / "absolute-copies");
    const auto c = copies.link("left", far), d = copies.link("right", recording(root / "copy/NEAR1.MP4"));
    check(
        !stitch_cameras_under_recorded_names(copies.game, absolute, selection({{c, wide}, {d, narrow}})).has_value(),
        "another file of the same name is not the absolute recorded one");
    // One recording cannot stand for both recorded names.
    const auto twice = selection({{far.string(), wide}, {"FAR1.MP4", narrow}});
    const Staged doubled(root / "one-recording-twice");
    const auto e = doubled.link("left", far), f = doubled.link("right", far);
    check(
        !stitch_cameras_under_recorded_names(doubled.game, twice, selection({{e, wide}, {f, narrow}})).has_value(),
        "two links to one recording are not two sources");
    // Nor can one file that has two names of its own.
    fs::create_hard_link(first, original / "GX09.MP4");
    const Staged named_twice(root / "one-file-two-names");
    const auto g = named_twice.link("left", first), h = named_twice.link("right", original / "GX09.MP4");
    check(
        !stitch_cameras_under_recorded_names(
             named_twice.game,
             selection({{"GX01.MP4", wide}, {"GX09.MP4", narrow}}),
             selection({{g, wide}, {h, narrow}}))
             .has_value(),
        "two names of one file are not two sources");
    fs::remove(original / "GX09.MP4");
  }

  // Links that lead round in a circle, and recorded names that climb out of
  // their game: each is no correspondence, never an error and never a match.
  {
    const Staged staged(root / "circles");
    const auto a = staged.link("left", first);
    const std::string directory = "_hockeymon/hstream-ui/right/set-right";
    fs::create_directories(staged.game / directory);
    fs::create_symlink(staged.game / directory / "other.MP4", staged.game / directory / "GX02.MP4");
    fs::create_symlink(staged.game / directory / "GX02.MP4", staged.game / directory / "other.MP4");
    staged.list(directory + "/GX02.MP4");
    check(
        !stitch_cameras_under_recorded_names(
             staged.game, recorded, selection({{a, wide}, {directory + "/GX02.MP4", narrow}}))
             .has_value(),
        "a staged link that leads round in a circle stands for nothing");
    const Staged listed(root / "climbing-names");
    const auto b = listed.link("left", first), c = listed.link("right", second);
    fs::create_symlink(original / "ring.MP4", original / "ring.MP4");
    for (const char* name : {"ring.MP4", "../original/GX02.MP4", "inside/../GX02.MP4", "./GX02.MP4"})
      check(
          !stitch_cameras_under_recorded_names(
               listed.game, selection({{"GX01.MP4", wide}, {name, narrow}}), selection({{b, wide}, {c, narrow}}))
               .has_value(),
          "a recorded name that circles or is not a plain path below its game names nothing");
    fs::remove(original / "ring.MP4");
  }

  // The links are read for which file a name is, and for nothing else: no
  // byte of a recording is read, so one that cannot be opened still corresponds.
  {
    const Staged staged(root / "unreadable");
    const auto a = staged.link("left", first), b = staged.link("right", second);
    fs::permissions(first, fs::perms::none);
    fs::permissions(second, fs::perms::none);
    const bool opens = std::ifstream(first).good();
    const auto restated =
        stitch_cameras_under_recorded_names(staged.game, recorded, selection({{a, wide}, {b, narrow}}));
    fs::permissions(first, fs::perms::owner_read | fs::perms::owner_write);
    fs::permissions(second, fs::perms::owner_read | fs::perms::owner_write);
    check(opens == (::geteuid() == 0), "a recording without permissions opens for the superuser alone");
    check(corresponds(restated, recorded), "a recording that cannot be opened is still the recorded one");
  }

  // Names that are no links of the game at all, and selections without two records.
  {
    const Staged staged(root / "plain");
    const auto a = staged.link("left", first), b = staged.link("right", second);
    check(
        !stitch_cameras_under_recorded_names(
             original, recorded, selection({{"GX01.MP4", wide}, {"GX02.MP4", optics(98, 60)}}))
             .has_value(),
        "recordings under their own names are compared by those names, as before");
    check(
        !stitch_cameras_under_recorded_names(
             staged.game, recorded, selection({{first.string(), wide}, {"../original/GX02.MP4", narrow}}))
             .has_value(),
        "a configured name outside the game is no link of it");
    const auto c = staged.link("third", recording(original / "GX10.MP4"));
    check(
        !stitch_cameras_under_recorded_names(staged.game, selection({}), selection({{a, wide}, {b, narrow}}))
                .has_value() &&
            !stitch_cameras_under_recorded_names(staged.game, recorded, selection({})).has_value() &&
            !stitch_cameras_under_recorded_names(staged.game, recorded, selection({{a, wide}})).has_value() &&
            !stitch_cameras_under_recorded_names(staged.game, recorded, selection({{a, wide}, {b, narrow}, {c, wide}}))
                 .has_value() &&
            !stitch_cameras_under_recorded_names(
                 staged.game,
                 selection({{"GX01.MP4", wide}, {"GX02.MP4", narrow}, {"GX10.MP4", wide}}),
                 selection({{a, wide}, {b, narrow}}))
                 .has_value(),
        "only two recorded sources and two configured ones correspond");
    check(
        !stitch_cameras_under_recorded_names(root / "no-such-game", recorded, selection({{a, wide}, {b, narrow}}))
             .has_value(),
        "a game that is not there holds no links");
  }
}
} // namespace

int main() {
  const fs::path root =
      fs::temp_directory_path() / ("hstream-recorded-names-test-" + std::to_string(static_cast<long>(::getpid())));
  fs::remove_all(root);
  fs::create_directories(root);
  int result = 0;
  try {
    run(fs::canonical(root));
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    result = 1;
  }
  fs::remove_all(root);
  return result;
}
