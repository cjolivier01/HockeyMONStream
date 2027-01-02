#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "hstream/src/libs/media/KeyframeReader.h"
#include "hstream/src/libs/media/Mp4Splice.h"
#include "hstream/src/libs/shifts/EffectiveShifts.h"
#include "hstream/src/libs/shifts/ShiftCorrections.h"
#include "hstream/src/libs/shifts/ShiftList.h"
#include "hstream/src/libs/shifts/ShiftSettings.h"
#include "hstream/src/libs/shifts/ShiftStorage.h"

// Stills: what a person is shown of a player's shifts as pictures. A detection keeps, for each shift and each
// candidate that a read of the player's number supports, the surest of those reads: a sample of the archive
// that was scanned and a box in that archive's pixels (`best_look`). Cut out of that one key picture, the box
// shows who was read. All of a player's crops on one grid show the shift that is somebody else's.
//
// Three things are made here: the crops of a player's shifts, a picture in memory each, with what a caller
// shows beside it; the key pictures around one shift; and the grid, all of the crops as one PNG. What
// maps a shift to its look reads no file. The pictures are read through media::KeyframeReader, which decodes
// on the CPU: the library that holds this is linked by who asks for pictures, and by nothing else.
// docs/shift-videos.md, "A grid of stills".
//
// The pictures show children. One function here writes a picture to a disk, `PublishGameStills`: the grid its
// caller hands it, into the game its caller names, under the game's private state while it is staged and
// under its name in GAME/shifts/ afterwards.
namespace hm::shifts {

// ---- Which look a shift has. Nothing here reads a file.

// What a cell shows.
enum class StillKind {
  // The list holds no look for it: `reason` says why.
  kNone,
  // A read of the player's number: the surest look the list holds of him, among his shifts and candidates,
  // at a time inside the cell's span.
  kRead,
  // Only a place: a look the list holds of another player, at a time that a person's word gives to this
  // player and takes from the other. It shows who was read there as the other's number, which is who the
  // person says this player is: a shift that was given to him. No read of his own number supports it.
  kPlace,
};

// Why a cell has no look.
enum class StillReason {
  kNone, // it has one
  kImported, // the list is an import's, which holds no looks
  kAdded, // a person added the shift: the list found nothing there
  kNoRead, // no read of the number supports it: a shift that is a guess, a candidate without a read
  kNotInPicture, // its reads have no place in the archive's picture, so the list kept none of them
  kTakenOut, // the list's look of it lies in time a person took out of it
};
// Words that fit a cell: `imported: no look`, `added by hand`, `no read of the number`, `read outside the
// picture`, `its look was cut away`. Empty for a cell that has a look.
const char* StillReasonWords(StillReason reason);

// One cell of a player's grid: a shift of his, or a candidate of the list.
struct StillCell {
  // A shift as `EffectiveShifts` numbers it, or a candidate as the list does: shift 5, candidate c3.
  bool candidate = false;
  int number = 0;
  int64_t start_ms = 0, end_ms = 0;
  // What became of the shift; a candidate is as it was detected.
  ShiftState state = ShiftState::kDetected;
  StillKind kind = StillKind::kNone;
  StillReason reason = StillReason::kNone;
  // Of a read and of a place, as the list has it: the time, the sample, the box in the archive's pixels,
  // what was read and how surely.
  Look look;
  // Of a place: whom the list read there.
  PlayerKey read_as;
};
// `5`, `c3`: what `list` calls the shift or the candidate.
std::string StillCellName(const StillCell& cell);
// What is said beside a cell's picture, on one line: its name; what became of a shift that is not as it was
// found; and, where it has a look, the look's position in the archive, which is what a player shows while
// the archive plays, with what was read and how surely, or `place, read SIDE:NUMBER` for a place.
// `5  12:34  17 .99`, `7 added  1:02:03  place, read home:23`, `c3`. `archive_start_ms` is the game time of
// the archive's first picture.
std::string StillCaption(const StillCell& cell, int64_t archive_start_ms);

// The cells of a player: his shifts as the effective list has them, the dropped among them, in their order;
// then the candidates of his that nobody has answered, in the list's order. `effective` is the list with
// `corrections` applied.
//   A shift's look is the surest of the looks the list holds of the player, of his shifts and of his
//   candidates, whose time lies inside the shift as it stands; of two that are as sure, the earlier. A look
//   of the list that a person's statement left outside the shift is not the shift's.
//   A shift that stands and has no such look shows a place where there is one: the surest look of another
//   player of the list at a time inside the shift that this player's `on` statements speak for and that is
//   the other's off-time.
//   A candidate's look is its own.
// NotFound for a player of whom neither the list nor a statement says anything.
absl::StatusOr<std::vector<StillCell>> PlanStills(
    const ShiftList& list,
    const Corrections& corrections,
    const EffectiveList& effective,
    const PlayerKey& player);

// ---- The archive. A look names a sample of the archive that was scanned, and its box is in that archive's
// ---- pixels: no other archive of the run can show it.

// Whether an archive is the one a list's looks are of: it has the name of the list's own archive, and its
// size, its number of pictures and their size are what the list recorded, as far as it recorded them.
// `archive_name` is the file's name as the run published it, whatever path it is read through.
// FailedPrecondition says which is another, by name; and for a list that names no archive, an import's.
absl::Status CheckStillArchive(const ShiftList& list, const std::string& archive_name, const media::Mp4Index& index);

// The pictures of one archive, one at a time. One source is for one thread.
class StillPictures {
 public:
  virtual ~StillPictures() = default;
  // Video sample `sample` of the archive, from 0, whole.
  virtual absl::StatusOr<media::RgbPicture> Read(int64_t sample) = 0;
};
// Whether this build can decode an archive's pictures at all, asked before anything is opened.
// Unimplemented, by name, in a build whose libavcodec decodes neither H.264 nor HEVC in software, which is
// the Jetson's: stills are made on a desktop.
absl::Status CheckStillDecoder();
// The pictures of an archive over media::KeyframeReader, with its answers; Unimplemented, in the words of
// `CheckStillDecoder`, where this build has no software decoder for the archive's codec.
absl::StatusOr<std::unique_ptr<StillPictures>> OpenStillPictures(
    const std::filesystem::path& archive,
    const media::Mp4Index& index);

// ---- The crops.

// A rectangle of an archive's picture, in its pixels: left, top, width, height.
struct StillRegion {
  int left = 0, top = 0, width = 0, height = 0;
};
// What a crop shows of a picture around a look's box: the box with `margin` of its larger side added on each
// side, widened or heightened to a cell's shape, so that nothing is stretched. A region that would reach over
// the picture's edge is moved inside the picture; one that is wider or higher than the picture is centred on
// it and reaches over it on both sides, and what lies outside the picture is shown as the grid's ground.
StillRegion StillCropRegion(
    const std::array<int64_t, 4>& archive_box,
    int picture_width,
    int picture_height,
    const StillSettings& settings);

// A cell with its picture.
struct StillCrop {
  StillCell cell;
  // Of a cell's size, rows packed; no pixel for a cell without a look.
  media::RgbPicture picture;
  // The look's box inside the picture: left, top, width, height. It can reach over the picture's edges.
  std::array<int, 4> box{};
};
// How far the reading is: `done` of the `total` pictures it reads.
using StillTold = std::function<void(size_t done, size_t total)>;
// The crops of cells, in the cells' order: each look's picture is read and the region around its box is
// scaled to a cell. A picture two cells share is read once. `cancelled` is asked before each picture:
// Cancelled where it says yes. A look whose sample the archive does not have, or has no key picture at, is
// the picture source's refusal, with the cell's name before it: the archive is then not what was scanned.
absl::StatusOr<std::vector<StillCrop>> ReadStillCrops(
    const std::vector<StillCell>& cells,
    StillPictures& pictures,
    const StillSettings& settings,
    const std::function<bool()>& cancelled = {},
    const StillTold& told = {});

// ---- The key pictures around one shift: what a person steps through where a crop is not enough, or where
// ---- there is none.

struct KeyPicture {
  int64_t sample = 0; // the archive's video sample, from 0
  int64_t time_ms = 0; // game time
  bool look = false; // the cell's look is on this picture
};
// The archive's key pictures from `around_ms` before a cell's span to `around_ms` after it, in their order.
// `archive_start_ms` is the game time of the archive's first picture, which for a list's own archive is the
// list's origin.
std::vector<KeyPicture> KeyPicturesAround(
    const media::Mp4Index& index,
    int64_t archive_start_ms,
    const StillCell& cell,
    const StillSettings& settings);

struct KeyPictureShown {
  media::RgbPicture picture;
  // The look's box in the picture as it is returned, where the picture is the look's.
  std::optional<std::array<int, 4>> box;
};
// One key picture, whole, or scaled down so that neither side is longer than `longest_side` pixels (0: as it
// is); never scaled up.
absl::StatusOr<KeyPictureShown> ReadKeyPicture(
    const KeyPicture& picture,
    const StillCell& cell,
    StillPictures& pictures,
    int longest_side);

// ---- The grid.

struct StillGridShape {
  int columns = 0, rows = 0; // the cells a row holds, and the rows
  int width = 0, height = 0; // the grid's pixels
};
// A grid of `cells` cells: as many columns as there are cells, up to `columns`; a strip at the top; under
// each cell's picture its caption; `gap` between two cells and around the grid. InvalidArgument for no cell,
// and for a grid of more than `kMaximumGridPixels` pixels.
inline constexpr int64_t kMaximumGridPixels = int64_t{100} * 1000 * 1000;
absl::StatusOr<StillGridShape> StillGridShapeOf(size_t cells, const StillSettings& settings);
// Where a cell's picture lies on a grid: the cell at `index`, from 0, row by row. Its caption is the strip
// of `caption_height` under it.
StillRegion StillCellPlace(size_t index, const StillGridShape& shape, const StillSettings& settings);

// What a grid says beside its cells.
struct StillGrid {
  // The strip at the top: whose grid it is, such as `home:17  shifts-3`.
  std::string title;
  // The game time of the archive's first picture: a caption says a look's time as a position in the archive,
  // which is what a player shows while the archive plays.
  int64_t archive_start_ms = 0;
};
// The colours of a grid, as red, green and blue: its ground, a cell without a look, what is written, the
// outline of a read's box, the outline and the frame of a place, the frame of a shift a person dropped.
inline constexpr std::array<uint8_t, 3> kStillGround = {24, 24, 28}, kStillEmptyCell = {52, 52, 60},
                                        kStillText = {236, 236, 236}, kStillReadBox = {80, 220, 120},
                                        kStillPlaceBox = {255, 170, 40}, kStillDropped = {220, 70, 70};
// How wide a box's outline is, and how wide the frame around a cell's picture, in pixels.
inline constexpr int kStillOutline = 2, kStillFrame = 3;
// The grid: every crop at its place with the look's box outlined, and under it its caption: the cell's
// name, what became of a shift that is not as it was detected, the look's position in the archive, and what
// was read and how surely. A place is marked: its box and a frame around its picture are amber where a
// read's box is green, and its caption says `place` and whom the list read there. A cell without a look
// says why in the picture's place. A shift a person dropped has a red frame.
absl::StatusOr<media::RgbPicture> DrawStillGrid(
    const std::vector<StillCrop>& crops,
    const StillGrid& grid,
    const StillSettings& settings);
// A picture as the bytes of a PNG file.
absl::StatusOr<std::string> EncodeStillPng(const media::RgbPicture& picture);

// ---- A game's layout: which list and which archive a game's stills are of, and where a grid goes.

struct GameStillsRequest {
  std::filesystem::path game;
  std::string game_id;
  // Which list: one by its name, or the detection of a run; with neither, the game's choice (`ChooseList`).
  std::string list;
  std::optional<int64_t> run;
  CorrectionSettings correct;
};
struct GameStills {
  std::filesystem::path game;
  std::string list_name; // without `.json`
  ShiftList list;
  Corrections corrections;
  EffectiveList effective;
  // The list's own archive by its name in the game directory; empty for a list that names none.
  std::string archive_name;
  std::filesystem::path archive_path;
  // As a file's name has them: the archive's route and number, `archive` and 0 for a name that is no
  // published archive's.
  std::string route;
  int64_t generation = 0;
  // The game time of the archive's first picture: the list's origin; 0 where the list states none.
  int64_t archive_start_ms = 0;
  // What the person should read: what was taken on trust.
  std::vector<std::string> notes;
};
// A game's list with its corrections applied, and the list's own archive by name. No archive is opened.
// NotFound where the game has no such list; FailedPrecondition where the corrections were made on another
// clock than the list's.
absl::StatusOr<GameStills> OpenGameStills(const GameStillsRequest& request);
// The index of the archive a game's stills are read from, held to the list: NotFound where the list names no
// archive or the archive is not in the game; FailedPrecondition where it is another file than the list knew.
absl::StatusOr<media::Mp4Index> ReadGameStillArchive(const GameStills& stills);

// A grid's name before its version: GAME-shifts-SIDE-NUMBER-ROUTE[-N]-stills, a video's name with the
// form `stills`, which no video has. Empty where the game directory's name gives a file no name.
std::string StillsPrefix(const std::filesystem::path& game, const GameStills& stills, const PlayerKey& player);
// PREFIX-vK.png.
std::string StillsFileName(const std::string& prefix, int64_t version);

// How a grid is written into a game.
struct StillsPublication {
  std::chrono::milliseconds patience{0}; // how long a busy game admission is asked again
  Waiting waiting; // for the shift lock; `cancelled` also stops the write before the grid has its name
  // Called with the name the grid is about to get, before it gets it.
  std::function<void(const std::string& file_name)> before_publish;
};
// Writes a grid into GAME/shifts/ under one more than the highest version an entry there carries under the
// prefix (`HighestVersion`), without replacing a file, and answers its path. Under the game's shift lock, as
// a player's video is written: the game is asked for an owner; what a dead command left under
// `_hockeymon/shifts/work/` is removed; the bytes are written there as `stills.png`, synchronized, and linked
// into GAME/shifts, which is made where it is not there and refused where it is a symbolic link, no
// directory, or on another filesystem than the game's private state; the staged file is then removed. So a
// grid stands under the private state while it is written, and a process that is killed meanwhile leaves it
// there until the next command that opens `work/` under the lock. Cancelled, and nothing published or left
// staged, where it is stopped before the grid has its name. A failure after the grid has its name says that
// it stands and is left. Nothing is registered in the game's inventory: the caller refreshes it, as after a
// video.
absl::StatusOr<std::filesystem::path> PublishGameStills(
    const std::filesystem::path& game,
    const std::string& prefix,
    std::string_view png,
    const StillsPublication& how);

// Whether a picture may be written to a file a person names. InvalidArgument for a name that does not end in
// `.png`; for a file in the game's private state, which holds what the game keeps, whatever path names it
// (through `..`, through a link into it, and where the game's `_hockeymon` is itself a link, in the directory
// that link leads to); and for a name whose stem is that of a video file beside it (`.mp4`, `.mkv`, `.m4v`,
// `.mov`, `.avi`): another program's cleaning of a game directory removes the picture of a video's stem.
// NotFound for a directory that is not there.
absl::Status CheckStillsOutput(const std::filesystem::path& game, const std::filesystem::path& file);

} // namespace hm::shifts
