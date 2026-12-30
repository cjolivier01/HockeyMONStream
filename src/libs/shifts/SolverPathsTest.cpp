// Holds decoder T of the shift solver three ways. To its description, rule by rule, on tracks, looks and
// beliefs made by hand: where two boxes are in contact, which rows a contact takes in, where a body stands
// still, which segment a look belongs to, what a read weighs, how a chain of segments is inferred, which
// numbers are discovered, how sightings become stays and stays shifts, each at the number where the rule
// turns. To the program it was ported from: every made-up game of solver_cases.py goes through the front end
// and the decoder, and that program's table has to come out again. And to what the cases are for: the
// claims of the measured program's own test, as far as they are this decoder's.
// usage: solver_paths_test BASELINE.yaml
#include "hstream/src/libs/shifts/SolverPaths.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "src/libs/shifts/testdata/SolverCases.h"
#include "yaml-cpp/yaml.h"

namespace {
using namespace hm::shifts;
using namespace hm::shifts::testdata;

int failures = 0;
void Expect(bool ok, const std::string& what) {
  if (ok)
    return;
  std::cerr << "FAILED: " << what << '\n';
  // A test that is wrong all over says so once, and not in a file without end.
  if (++failures >= 200) {
    std::cerr << "200 expectations failed: the test stops here\n";
    std::exit(1);
  }
}
template <class T>
T Take(absl::StatusOr<T> value, const std::string& what) {
  if (!value.ok()) {
    std::cerr << "FAILED: " << what << ": " << value.status().ToString() << '\n';
    std::exit(1);
  }
  return std::move(*value);
}
bool Refuses(const absl::Status& status, absl::StatusCode code, const std::string& words) {
  if (status.code() == code && status.message() == words)
    return true;
  std::cerr << "  answered: " << status.ToString() << '\n';
  return false;
}
bool Near(double a, double b, double tolerance = 1e-9) {
  return std::fabs(a - b) <= tolerance * std::max(1.0, std::fabs(b));
}
std::string Show(double value) {
  return std::to_string(value);
}

SolverFrontSettings front_baseline;
SolverPathsSettings paths_baseline;
SolverModel model;

constexpr double kStep = 0.1001;
// The time of a step of the ten-a-second grid, as the evidence gives it.
double At(int64_t step) {
  return static_cast<double>(step * 100100000) / 1e9;
}

// Tracks, looks and play made by hand.
struct Ice {
  SolverEvidence evidence;
  struct Row {
    int64_t step;
    uint64_t id;
    SolverBox box;
  };
  std::vector<Row> rows;

  // A box of an id at one step, and at every step from `first` to `last`.
  Ice& Box(int64_t step, uint64_t id, double left, double top, double width = 60, double height = 150) {
    rows.push_back({step, id, {left, top, width, height}});
    return *this;
  }
  Ice& Boxes(
      int64_t first,
      int64_t last,
      uint64_t id,
      double left,
      double top,
      double width = 60,
      double height = 150) {
    for (int64_t step = first; step <= last; ++step)
      Box(step, id, left, top, width, height);
    return *this;
  }
  Ice& Play(double start, double end) {
    evidence.play.push_back({start, end});
    return *this;
  }
  // A look of a tracker id at a time; looks are given in time order.
  size_t Look(double t, uint64_t track, bool in_source = true) {
    if (evidence.instant_t.empty() || evidence.instant_t.back() != t)
      evidence.instant_t.push_back(t);
    evidence.look_instant.push_back(static_cast<int64_t>(evidence.instant_t.size()) - 1);
    evidence.look_t.push_back(t);
    evidence.look_track.push_back(track);
    evidence.look_in_source.push_back(in_source);
    return evidence.looks() - 1;
  }
  // The rows in the order of an evidence file, and the clock.
  const SolverEvidence& Done() {
    std::stable_sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
      return a.step != b.step ? a.step < b.step : a.id < b.id;
    });
    evidence.track_sample.clear();
    evidence.track_t.clear();
    evidence.track_id.clear();
    evidence.track_box.clear();
    for (const auto& row : rows) {
      evidence.track_sample.push_back(row.step * 6 + 1);
      evidence.track_t.push_back(At(row.step));
      evidence.track_id.push_back(row.id);
      evidence.track_box.push_back(row.box);
    }
    evidence.clock = SolverClock(evidence.play);
    return evidence;
  }
};

// A front end made by hand over an evidence: the identities, one reader's reads a look, a value a look.
struct Reads {
  SolverFront front;
  explicit Reads(const SolverEvidence& evidence, std::vector<SolverIdentity> identities, bool second = false) {
    front.evidence = &evidence;
    front.identities = std::move(identities);
    const auto reader = [&](const char* name, double floor) {
      SolverReads reads;
      reads.reader = name;
      reads.floor = floor;
      reads.text.assign(evidence.looks(), SolverText());
      reads.confidence.assign(evidence.looks(), 0.0);
      front.reads.push_back(reads);
    };
    reader("stock", 0.65);
    if (second)
      reader("pinned", 0.8);
    front.z.assign(evidence.looks(), 0.0);
  }
  Reads& Stock(size_t look, const char* text, double confidence) {
    front.reads[0].text[look] = *SolverText::Of(text);
    front.reads[0].confidence[look] = confidence;
    return *this;
  }
  Reads& Pinned(size_t look, const char* text, double confidence) {
    front.reads[1].text[look] = *SolverText::Of(text);
    front.reads[1].confidence[look] = confidence;
    return *this;
  }
};

std::vector<SolverIdentity> Listed(
    std::initializer_list<int> a_skaters,
    std::initializer_list<int> b_skaters = {},
    std::initializer_list<int> a_goalies = {},
    std::initializer_list<int> b_goalies = {}) {
  SolverRoster roster;
  roster.a.skaters = a_skaters;
  roster.a.goalies = a_goalies;
  roster.b.skaters = b_skaters;
  roster.b.goalies = b_goalies;
  return Take(SolverIdentities(roster), "a roster");
}

// ---- T1 to T5: segments.

void TheContacts() {
  // Two boxes of 100 by 100 that share half: 5000 over 15000.
  const double third = 5000.0 / 15000.0;
  SolverPathsSettings settings = paths_baseline;
  Ice ice;
  ice.Box(0, 1, 0, 0, 100, 100).Box(0, 2, 50, 0, 100, 100).Box(1, 3, 0, 0, 100, 100);
  settings.iou_cut = third;
  auto segments = Take(CutPathSegments(ice.Done(), settings), "two boxes that share a third");
  Expect(segments.size() == 3, "Three ids of a row each: three segments");
  Expect(
      segments.contact == std::vector<bool>({true, true, false}),
      "Two boxes of one sample whose shared part reaches the cut are both in contact; a box of another sample is not");
  settings.iou_cut = std::nextafter(third, 1.0);
  segments = Take(CutPathSegments(ice.Done(), settings), "a cut a little higher");
  Expect(segments.contact == std::vector<bool>({false, false, false}), "A little under the cut: no contact");
  // Boxes that only touch share nothing, and boxes apart do not share a negative part.
  Ice apart;
  apart.Box(0, 1, 0, 0, 100, 100).Box(0, 2, 100, 0, 100, 100).Box(0, 3, 300, 300, 100, 100).Box(0, 4, 0, 100, 100, 100);
  settings.iou_cut = 0.0001;
  segments = Take(CutPathSegments(apart.Done(), settings), "boxes that touch");
  Expect(segments.contact == std::vector<bool>({false, false, false, false}), "Boxes side by side are not in contact");
  // Above and below count as left and right do.
  Ice stacked;
  stacked.Box(0, 1, 0, 0, 100, 100).Box(0, 2, 0, 50, 100, 100).Box(0, 3, 0, 300, 100, 50).Box(0, 4, 20, 310, 60, 30);
  settings.iou_cut = third;
  segments = Take(CutPathSegments(stacked.Done(), settings), "boxes one above the other");
  Expect(
      segments.contact == std::vector<bool>({true, true, true, true}),
      "Two boxes stacked by half are in contact, and so is a box inside another that fills a third of it");
  settings.iou_cut = 0.36;
  segments = Take(CutPathSegments(stacked.Done(), settings), "a box inside another");
  Expect(
      segments.contact == std::vector<bool>({false, false, true, true}),
      "1800 of 5000 pixels is 0.36: at a cut of 0.36 the box inside is in contact, the two stacked by half are not");
  settings.iou_cut = std::nextafter(0.36, 1.0);
  segments = Take(CutPathSegments(stacked.Done(), settings), "a box inside another, a cut a little higher");
  Expect(segments.contact == std::vector<bool>({false, false, false, false}), "A little under the cut: no contact");
  Ice inside;
  inside.Box(0, 3, 0, 300, 100, 50).Box(0, 4, 20, 310, 60, 30).Box(0, 5, 20, 310, 60, 30);
  segments = Take(CutPathSegments(inside.Done(), settings), "two boxes at one place");
  Expect(segments.contact == std::vector<bool>({false, true, true}), "Two boxes at one place share everything");
}

void TheRuns() {
  SolverPathsSettings settings = paths_baseline;
  // Id 1 for thirteen steps; id 2 on top of it at steps 2 and 7, five steps apart.
  Ice ice;
  ice.Boxes(0, 12, 1, 0, 0).Box(2, 2, 0, 0).Box(7, 2, 0, 0);
  auto segments = Take(CutPathSegments(ice.Done(), settings), "two contacts five steps apart");
  Expect(segments.id == std::vector<uint64_t>({1, 1, 1, 2}), "Three segments of id 1, one of id 2");
  Expect(segments.rows == std::vector<int64_t>({2, 6, 5, 2}), "The rows between two close contacts are in the contact");
  Expect(segments.contact == std::vector<bool>({false, true, false, true}), "Free, in contact, free; and the other id");
  Expect(
      segments.t0 == std::vector<double>({At(0), At(2), At(8), At(2)}) &&
          segments.t1 == std::vector<double>({At(1), At(7), At(12), At(7)}),
      "Each segment's first and last row");
  Expect(segments.parent == std::vector<int64_t>({-1, 0, 1, -1}), "A segment's parent is its id's segment before it");
  Expect(
      segments.stay == std::vector<double>({0.0, 0.95, 0.9, 0.0}),
      "Into a contact an id stays the same body at 0.95, out of one at 0.9, and a first segment has no parent");
  Expect(
      segments.order == std::vector<size_t>({0, 1, 3, 2}),
      "By the time of the first row; two segments that begin together stand in their own order");
  Expect(segments.parked == std::vector<double>({0.0, 0.0, 0.0, 0.0}), "Nobody stands still without play");

  // Six steps apart: two contacts, the rows between them free.
  Ice far;
  far.Boxes(0, 12, 1, 0, 0).Box(2, 2, 0, 0).Box(8, 2, 0, 0);
  segments = Take(CutPathSegments(far.Done(), settings), "two contacts six steps apart");
  Expect(segments.rows == std::vector<int64_t>({2, 1, 5, 1, 4, 2}), "Six steps apart are two contacts");
  Expect(segments.contact == std::vector<bool>({false, true, false, true, false, true}), "With free rows between");
  Expect(segments.stay == std::vector<double>({0.0, 0.95, 0.9, 0.95, 0.9, 0.0}), "Into, out of, into, out of");
  // Which is one contact again where contacts merge over 0.6 s: six steps.
  settings.contact_merge_s = 0.6;
  segments = Take(CutPathSegments(far.Done(), settings), "a longer merge");
  Expect(segments.rows == std::vector<int64_t>({2, 7, 4, 2}), "0.6 s are six steps");
  settings.contact_merge_s = 0.55;
  segments = Take(CutPathSegments(far.Done(), settings), "a merge of 0.55 s");
  Expect(
      segments.rows == std::vector<int64_t>({2, 1, 5, 1, 4, 2}), "0.55 s are five steps and a half: five, to the even");
  // The other id's two contact rows stand next to each other: nothing lies between them. And the last
  // contact row of one id is not joined to the first of the next.
  settings = paths_baseline;
  Ice next;
  next.Boxes(0, 3, 1, 0, 0).Boxes(2, 3, 2, 0, 0).Boxes(4, 6, 2, 500, 500).Boxes(5, 6, 3, 500, 500);
  segments = Take(CutPathSegments(next.Done(), settings), "contacts of two ids");
  Expect(
      segments.id == std::vector<uint64_t>({1, 1, 2, 3}) && segments.rows == std::vector<int64_t>({2, 2, 5, 2}),
      "Id 2 is in contact at steps 2, 3, 5 and 6: step 4 between them joins the contact");
  Expect(segments.contact == std::vector<bool>({false, true, true, true}), "And the ids' segments");
  // A step missing between an id's rows does not cut it.
  Ice gap;
  gap.Boxes(0, 3, 1, 0, 0).Boxes(40, 43, 1, 0, 0);
  segments = Take(CutPathSegments(gap.Done(), settings), "an id with a gap");
  Expect(
      segments.size() == 1 && segments.rows[0] == 8 && segments.t0[0] == At(0) && segments.t1[0] == At(43),
      "An id that is away for a while is one segment while nothing touches it");
  // Ids order as the 64-bit numbers they are.
  Ice large;
  large.Box(0, 0xFFFFFFFFFFFFFFF0ull, 0, 0).Box(0, 5, 500, 500).Box(1, 0x8000000000000000ull, 900, 900);
  segments = Take(CutPathSegments(large.Done(), settings), "large ids");
  Expect(
      segments.id == std::vector<uint64_t>({5, 0x8000000000000000ull, 0xFFFFFFFFFFFFFFF0ull}),
      "Ids above 2^63 stand last");
  // No rows, no segments; and no look has one.
  Ice none;
  none.Look(1.0, 7);
  segments = Take(CutPathSegments(none.Done(), settings), "no tracks");
  Expect(
      segments.size() == 0 && segments.look_segment == std::vector<int64_t>({-1}) && segments.order.empty(),
      "No tracks: no segment");
}

void TheStandingStill() {
  SolverPathsSettings settings = paths_baseline;
  // 101 steps at one place, all of them in play: every window of ten seconds stands still.
  Ice still;
  still.Play(0, 100).Boxes(0, 100, 1, 100, 100);
  auto segments = Take(CutPathSegments(still.Done(), settings), "a body that stands");
  Expect(segments.size() == 1 && segments.parked[0] == 1.0, "A body that stands still in play is parked in every row");
  // An id is too short for a window under 8 s: 79 steps are 7.9079 s, 80 steps 8.008 s.
  for (const int64_t last : {79, 80}) {
    Ice shorter;
    shorter.Play(0, 100).Boxes(0, last, 1, 100, 100);
    segments = Take(CutPathSegments(shorter.Done(), settings), "a short stand");
    Expect(segments.parked[0] == (last == 80 ? 1.0 : 0.0), "An id of " + std::to_string(last) + " steps");
  }
  // A window is as long as the setting says: one of 12 s needs 9.6 s of rows.
  settings.park_window_s = 12;
  for (const int64_t last : {95, 96}) {
    Ice shorter;
    shorter.Play(0, 100).Boxes(0, last, 1, 100, 100);
    segments = Take(CutPathSegments(shorter.Done(), settings), "a short stand in a longer window");
    Expect(
        segments.parked[0] == (last == 96 ? 1.0 : 0.0),
        "A window of 12 s and an id of " + std::to_string(last) + " steps");
  }
  settings = paths_baseline;
  // A body that drifts a pixel a step for 90 steps: the first window holds all 91 rows and a range of 90,
  // which is 0.6 of the height of 150 and not under it; the window from the fifth row holds a range of 85.
  Ice drift;
  drift.Play(0, 100);
  for (int64_t step = 0; step <= 90; ++step)
    drift.Box(step, 1, static_cast<double>(step), 100);
  segments = Take(CutPathSegments(drift.Done(), settings), "a body that drifts");
  Expect(
      segments.parked[0] == 86.0 / 91.0,
      "A range of exactly 0.6 heights is not standing still, and windows begin every fifth row: " +
          Show(segments.parked[0]));
  // The same up and down: the feet count as the centre does.
  Ice sink;
  sink.Play(0, 100);
  for (int64_t step = 0; step <= 90; ++step)
    sink.Box(step, 1, 100, static_cast<double>(step));
  segments = Take(CutPathSegments(sink.Done(), settings), "a body that sinks");
  Expect(segments.parked[0] == 86.0 / 91.0, "The feet's range counts as the centre's does");
  // The centre is the left edge and half the width; the feet are the top and the height. A box that grows
  // to the right and downward moves both.
  Ice grow;
  grow.Play(0, 100);
  for (int64_t step = 0; step <= 90; ++step)
    grow.Box(step, 1, 100, 100, 60 + 2.0 * static_cast<double>(step), 150);
  segments = Take(CutPathSegments(grow.Done(), settings), "a box that widens");
  Expect(segments.parked[0] == 86.0 / 91.0, "A box that widens by two pixels a step moves its centre by one");
  // The share of a height is the setting's.
  settings.park_range_bh = 0.61;
  segments = Take(CutPathSegments(drift.Done(), settings), "a wider range");
  Expect(segments.parked[0] == 1.0, "Inside 0.61 heights the whole drift stands still");
  settings = paths_baseline;
  // The height is the window's median: a third of the rows a fifth as high do not change it.
  Ice mixed;
  mixed.Play(0, 100);
  for (int64_t step = 0; step <= 90; ++step)
    mixed.Box(
        step, 1, 100 + (step % 3 == 0 ? 85.0 : 0.0), step % 3 == 1 ? 220.0 : 100.0, 60, step % 3 == 1 ? 30.0 : 150.0);
  segments = Take(CutPathSegments(mixed.Done(), settings), "a body of two heights");
  Expect(segments.parked[0] == 1.0, "The median height of 150 allows a range of 85 where the mean of 110 would not");
  // Play: the window needs 0.8 of its length in play. Play up to 7.92 s is under 0.8 of the 9.9099 s the
  // first window spans, play up to 7.93 s is over; later windows hold less play.
  for (const double whistle : {7.92, 7.93}) {
    Ice partly;
    partly.Play(0, whistle).Boxes(0, 100, 1, 100, 100);
    segments = Take(CutPathSegments(partly.Done(), settings), "a stand partly in play");
    // 100 rows stand still in the first window; 80 of the 101 rows lie in play.
    Expect(
        segments.parked[0] == (whistle == 7.93 ? 100.0 / 80.0 : 0.0),
        "Play up to " + Show(whistle) + " s under a stand of ten seconds: " + Show(segments.parked[0]));
  }
  settings.park_play_share = 0.75;
  Ice less;
  less.Play(0, 7.5).Boxes(0, 100, 1, 100, 100);
  segments = Take(CutPathSegments(less.Done(), settings), "less play");
  Expect(segments.parked[0] == 100.0 / 75.0, "With a share of 0.75, play up to 7.5 s is enough");
  settings = paths_baseline;
  // A stand outside play is no stand, and its rows count over 1.
  Ice outside;
  outside.Play(50, 60).Boxes(0, 100, 1, 100, 100);
  segments = Take(CutPathSegments(outside.Done(), settings), "a stand in a stoppage");
  Expect(segments.parked[0] == 0.0, "Standing still outside play is not being parked");
  // Two segments of one id share the id's standing rows by their own rows in play.
  Ice cut;
  cut.Play(0, 100).Boxes(0, 100, 1, 100, 100).Boxes(60, 100, 2, 100, 100);
  segments = Take(CutPathSegments(cut.Done(), settings), "a stand that is cut");
  Expect(
      segments.size() == 3 && segments.parked == std::vector<double>({1.0, 1.0, 0.0}),
      "Each segment of a standing id is parked in all its rows; an id of four seconds is not");
}

// ---- T6: looks to segments.

void TheLooks() {
  SolverPathsSettings settings = paths_baseline;
  // Id 7 alone at steps 10 to 20, away for four steps, and under id 8 at steps 25 to 30.
  Ice ice;
  ice.Boxes(10, 20, 7, 0, 0).Boxes(25, 30, 7, 500, 500).Boxes(25, 30, 8, 500, 500);
  struct Case {
    double t;
    uint64_t track;
    int64_t segment;
    const char* why;
  };
  const Case cases[] = {
      {0.5, 7, 0, "the first id's first segment takes a look from before it began"},
      {0.5, 8, -1, "another id's look two seconds before its first row has no segment"},
      {1.5, 7, 0, "inside the first segment"},
      {2.05, 7, 0, "0.048 s after its last row: still inside"},
      {2.06, 7, 0, "0.058 s after its last row: in the cut, and the first segment is near"},
      {2.2, 7, 0, "0.198 s after it: near enough"},
      {2.25, 7, 0, "0.248 s after it and 0.2525 s before the next: the first is nearer"},
      {2.26, 7, 1, "0.258 s after it and 0.2425 s before the next: the next is nearer"},
      {2.3, 7, 1, "0.298 s after the first, 0.2025 s before the next: the next alone is near"},
      {2.45, 7, 1, "0.0525 s before the next segment begins: in the cut, and near it"},
      {2.46, 7, 1, "0.0425 s before the next segment begins: inside it, within the slack"},
      {2.3, 8, 2, "the other id, 0.2025 s before its first row"},
      {2.2, 8, -1, "the other id, 0.3025 s before its first row: too far"},
      {2.9, 8, 2, "inside the other id's segment"},
      {3.05, 7, 1, "0.047 s after the last row"},
      {3.06, 7, 1, "0.057 s after the last row: near"},
      {3.06, 8, 2, "the last id's segment likewise"},
      {3.3, 7, -1, "0.297 s after the last row: too far"},
      {3.3, 8, -1, "and so for the last id"},
      {2.9, 99, -1, "an id without a row"},
      {2.9, 1, -1, "an id below every id that has rows"},
  };
  std::vector<int64_t> expected;
  // Looks are given in time order.
  std::vector<Case> ordered(std::begin(cases), std::end(cases));
  std::stable_sort(ordered.begin(), ordered.end(), [](const Case& a, const Case& b) { return a.t < b.t; });
  for (const auto& one : ordered)
    ice.Look(one.t, one.track);
  const auto segments = Take(CutPathSegments(ice.Done(), settings), "segments with a cut");
  Expect(
      segments.id == std::vector<uint64_t>({7, 7, 8}) && segments.contact == std::vector<bool>({false, true, true}),
      "Id 7 free and in contact, id 8 in contact");
  for (size_t i = 0; i < ordered.size(); ++i)
    Expect(
        segments.look_segment[i] == ordered[i].segment,
        "A look of id " + std::to_string(ordered[i].track) + " at " + Show(ordered[i].t) + " s: " + ordered[i].why +
            " (segment " + std::to_string(segments.look_segment[i]) + ")");
  // A cut too wide to be near on both sides: 0.52 s between two rows leaves a look in the middle alone.
  Ice wide;
  wide.Boxes(10, 20, 7, 0, 0).Boxes(27, 30, 7, 500, 500).Boxes(27, 30, 8, 500, 500);
  wide.Look(2.26, 7);
  wide.Look(2.35, 7);
  wide.Look(2.45, 7);
  const auto apart = Take(CutPathSegments(wide.Done(), settings), "a wide cut");
  Expect(
      apart.look_segment == std::vector<int64_t>({0, -1, 1}),
      "A look more than 0.26 s from both segments beside it has none");
}

// ---- T10: the chain's posteriors.

// The posteriors by counting every assignment of identities to the nodes.
std::vector<double> ByCounting(
    const std::vector<double>& log_evidence,
    size_t columns,
    const std::vector<int64_t>& parent,
    const std::vector<double>& stay,
    const std::vector<double>& prior) {
  const size_t nodes = parent.size();
  std::vector<double> marginal(nodes * columns, 0.0);
  std::vector<size_t> who(nodes, 0);
  double total = 0.0;
  while (true) {
    double weight = 1.0;
    for (size_t v = 0; v < nodes; ++v) {
      const double draw = prior[who[v]];
      const double chain = parent[v] < 0
          ? draw
          : stay[v] * (who[v] == who[static_cast<size_t>(parent[v])] ? 1.0 : 0.0) + (1.0 - stay[v]) * draw;
      weight *= chain * std::exp(log_evidence[v * columns + who[v]]);
    }
    total += weight;
    for (size_t v = 0; v < nodes; ++v)
      marginal[v * columns + who[v]] += weight;
    size_t at = 0;
    while (at < nodes && ++who[at] == columns)
      who[at++] = 0;
    if (at == nodes)
      break;
  }
  for (double& value : marginal)
    value /= total;
  return marginal;
}

void TheChain() {
  // One node: the prior times its evidence.
  std::vector<double> rows = {0.0, std::log(2.0), std::log(4.0)};
  ChainPosteriors(&rows, 3, {-1}, {0.0}, {0.5, 0.25, 0.25}, {0});
  Expect(
      Near(rows[0], 0.25, 1e-14) && Near(rows[1], 0.25, 1e-14) && Near(rows[2], 0.5, 1e-14),
      "One node: its prior times its evidence, to a sum of 1");
  // The same whatever constant is added to the row.
  rows = {700.0, 700.0 + std::log(2.0), 700.0 + std::log(4.0)};
  ChainPosteriors(&rows, 3, {-1}, {0.0}, {0.5, 0.25, 0.25}, {0});
  Expect(Near(rows[0], 0.25, 1e-12) && Near(rows[2], 0.5, 1e-12), "Evidence counts up to a constant a row");
  rows = {-900.0, -900.0 + std::log(2.0), -900.0 + std::log(4.0)};
  ChainPosteriors(&rows, 3, {-1}, {0.0}, {0.5, 0.25, 0.25}, {0});
  Expect(Near(rows[0], 0.25, 1e-12) && Near(rows[2], 0.5, 1e-12), "Also far below zero");

  // A parent and a child that surely copies: both are the product of both rows and the prior.
  const std::vector<double> prior = {0.2, 0.3, 0.5};
  rows = {std::log(3.0), 0.0, std::log(2.0), 0.0, std::log(5.0), 0.0};
  ChainPosteriors(&rows, 3, {-1, 0}, {0.0, 1.0}, prior, {0, 1});
  // 0.2 * 3, 0.3 * 5, 0.5 * 2 = 0.6, 1.5, 1.0 of 3.1
  for (size_t v = 0; v < 2; ++v)
    Expect(
        Near(rows[v * 3 + 0], 0.6 / 3.1, 1e-13) && Near(rows[v * 3 + 1], 1.5 / 3.1, 1e-13) &&
            Near(rows[v * 3 + 2], 1.0 / 3.1, 1e-13),
        "A child that surely copies its parent: both nodes hold both rows' evidence");
  // A child that never copies: each node by itself.
  rows = {std::log(3.0), 0.0, std::log(2.0), 0.0, std::log(5.0), 0.0};
  ChainPosteriors(&rows, 3, {-1, 0}, {0.0, 0.0}, prior, {0, 1});
  // parent 0.6, 0.3, 1.0 of 1.9; child 0.2, 1.5, 0.5 of 2.2
  Expect(
      Near(rows[0], 0.6 / 1.9, 1e-13) && Near(rows[1], 0.3 / 1.9, 1e-13) && Near(rows[2], 1.0 / 1.9, 1e-13),
      "A child that never copies leaves its parent alone");
  Expect(
      Near(rows[3], 0.2 / 2.2, 1e-13) && Near(rows[4], 1.5 / 2.2, 1e-13) && Near(rows[5], 0.5 / 2.2, 1e-13),
      "And is left alone");

  // A tree of five nodes, counted out: a root with a chain of two and a branch of two more, the nodes
  // listed out of their numbers' order but parents first.
  const std::vector<int64_t> parent = {-1, 0, 1, 0, -1};
  const std::vector<double> stay = {0.0, 0.95, 0.9, 0.5, 0.0};
  const std::vector<double> evidence = {0.3, -1.2, 2.0, 0.0, 0.7, -0.4, -2.0, 1.1, 0.2, 3.0, 0.0, -1.0, 0.5, 0.5, 4.0};
  rows = evidence;
  ChainPosteriors(&rows, 3, parent, stay, prior, {4, 0, 3, 1, 2});
  const auto counted = ByCounting(evidence, 3, parent, stay, prior);
  for (size_t i = 0; i < rows.size(); ++i)
    Expect(
        Near(rows[i], counted[i], 1e-12),
        "The chain's posterior " + std::to_string(i) + " is what counting every assignment gives: " + Show(rows[i]) +
            " against " + Show(counted[i]));
  for (size_t v = 0; v < 5; ++v)
    Expect(Near(rows[v * 3] + rows[v * 3 + 1] + rows[v * 3 + 2], 1.0, 1e-13), "A node's posteriors sum to 1");
  // Another order with parents first gives the same.
  std::vector<double> again = evidence;
  ChainPosteriors(&again, 3, parent, stay, prior, {0, 1, 2, 3, 4});
  for (size_t i = 0; i < rows.size(); ++i)
    Expect(Near(again[i], rows[i], 1e-13), "Any order that names parents first gives the same posteriors");

  // What the prior rules out stays out; a node whose evidence and prior leave nothing is its prior.
  rows = {0.0, -std::numeric_limits<double>::infinity()};
  ChainPosteriors(&rows, 2, {-1}, {0.0}, {0.0, 1.0}, {0});
  Expect(rows[0] == 0.0 && rows[1] == 1.0, "Where nothing is left of a node, it is its prior");
  // A child's message that is nothing for an identity is not divided out of its parent.
  rows = {0.0, 0.0, 0.0, -2000.0};
  ChainPosteriors(&rows, 2, {-1, 0}, {0.0, 1.0}, {0.5, 0.5}, {0, 1});
  Expect(
      rows[0] == 1.0 && rows[1] == 0.0 && rows[2] == 1.0 && rows[3] == 0.0,
      "A child that rules an identity out rules it out for its parent, and nothing is divided by nothing");
  // No node, no column.
  rows.clear();
  ChainPosteriors(&rows, 3, {}, {}, prior, {});
  Expect(rows.empty(), "No node: nothing");
  ChainPosteriors(&rows, 0, {}, {}, {}, {});
  Expect(rows.empty(), "No column: nothing");
}

// ---- T7 to T9, T11: what a segment's looks say.

// One id alone for ten steps with looks at its fourth step: one segment without a parent. Its posterior
// is the prior times exp of what each column's reads, colour and standing add up to.
struct Alone {
  Ice ice;
  std::vector<size_t> looks;
  explicit Alone(size_t count, bool play = false) {
    ice.Boxes(0, 9, 5, 100, 100);
    if (play)
      ice.Play(0, 100);
    for (size_t i = 0; i < count; ++i)
      looks.push_back(ice.Look(0.25 + 0.001 * static_cast<double>(i), 5));
    ice.Done();
  }
};
// The posterior of a segment without a parent from the logarithm of each column's evidence.
std::vector<double> Posterior(const std::vector<double>& log_evidence, double p_other = 0.3) {
  std::vector<double> out(log_evidence.size());
  double sum = 0.0;
  for (size_t x = 0; x < out.size(); ++x) {
    const double prior = x == 0 ? p_other : (1.0 - p_other) / static_cast<double>(out.size() - 1);
    sum += out[x] = prior * std::exp(log_evidence[x]);
  }
  for (double& value : out)
    value /= sum;
  return out;
}
bool Same(const SolverPathBeliefs& beliefs, const std::vector<double>& expected, const std::string& what) {
  bool same = beliefs.columns == expected.size() && beliefs.posterior.size() == expected.size();
  for (size_t x = 0; same && x < expected.size(); ++x)
    same = Near(beliefs.Posterior(0, x), expected[x], 1e-12);
  if (!same) {
    std::cerr << "  " << what << ": ";
    for (const double p : beliefs.posterior)
      std::cerr << p << ' ';
    std::cerr << "against ";
    for (const double p : expected)
      std::cerr << p << ' ';
    std::cerr << '\n';
  }
  return same;
}

void TheReadWeights() {
  const SolverPathsSettings settings = paths_baseline;
  const auto listed = Listed({17, 18});
  // One look of 17 at a confidence; what it adds for 17.
  const std::pair<double, double> at[] = {
      {0.65, 3.0}, {0.6499, 1.5}, {0.5, 1.5}, {0.4999, 0.0}, {0.95, 4.0}, {0.9499, 3.0}, {0.99, 4.0}, {0.8, 3.0}};
  for (const auto& [confidence, weight] : at) {
    Alone alone(1);
    Reads reads(alone.ice.evidence, listed);
    reads.Stock(0, "17", confidence);
    const auto segments = Take(CutPathSegments(alone.ice.evidence, settings), "one segment");
    const auto beliefs = Take(InferPathIdentities(reads.front, segments, settings, model.paths), "beliefs");
    Expect(segments.size() == 1 && segments.look_segment == std::vector<int64_t>({0}), "One segment holds the look");
    Expect(
        Same(beliefs, Posterior({0.0, weight, 0.0}), "a read at " + Show(confidence)),
        "A read of 17 at " + Show(confidence) + " weighs " + Show(weight));
    Expect(
        beliefs.Reads(0, 1) == (weight > 0 ? 1 : 0) && beliefs.Reads(0, 2) == 0 && beliefs.Reads(0, 0) == 0,
        "And counts as a read of 17 where it weighs anything");
    Expect(beliefs.colour == std::vector<double>({0.0}), "Without colour");
  }
  // The table the reads were weighed with.
  {
    Alone alone(1);
    Reads reads(alone.ice.evidence, Listed({17, 18, 7, 10}, {44}));
    const auto segments = Take(CutPathSegments(alone.ice.evidence, settings), "one segment");
    const auto beliefs = Take(InferPathIdentities(reads.front, segments, settings, model.paths), "beliefs");
    for (int number = 0; number < 100; ++number) {
      const auto& stock = beliefs.weights[1][static_cast<size_t>(number)];
      const bool two_digit = number == 17 || number == 18 || number == 44;
      Expect(
          stock.has == (two_digit || number == 7 || number == 10),
          "The stock reader has a weight for each listed number");
      if (two_digit)
        Expect(stock.floor == 3.0 && stock.sure == 4.0, "A two-digit number's weights are the model's");
      Expect(!beliefs.weights[0][static_cast<size_t>(number)].has, "A reader that is not in use has no weight");
    }
    Expect(beliefs.columns == 6, "Nobody of the roster, and five listed");
  }

  // Several looks add up, to the cap and no further.
  {
    Alone alone(4);
    Reads reads(alone.ice.evidence, listed);
    reads.Stock(0, "17", 0.7).Stock(1, "18", 0.99).Stock(2, "17", 0.6);
    const auto segments = Take(CutPathSegments(alone.ice.evidence, settings), "one segment");
    auto beliefs = Take(InferPathIdentities(reads.front, segments, settings, model.paths), "beliefs");
    Expect(Same(beliefs, Posterior({0.0, 4.5, 4.0}), "three reads"), "3 and 1.5 for 17, 4 for 18");
    Expect(beliefs.Reads(0, 1) == 2 && beliefs.Reads(0, 2) == 1, "Two looks read 17 and one 18");
    reads.Stock(0, "17", 0.99).Stock(2, "17", 0.99).Stock(3, "17", 0.99);
    beliefs = Take(InferPathIdentities(reads.front, segments, settings, model.paths), "beliefs");
    Expect(Same(beliefs, Posterior({0.0, 8.0, 4.0}), "the cap"), "Three sure reads are 12 and count for 8");
    Expect(beliefs.Reads(0, 1) == 3, "All three are counted");
    SolverPathsSettings wide = settings;
    wide.w_segment_cap = 20;
    beliefs = Take(InferPathIdentities(reads.front, segments, wide, model.paths), "beliefs");
    Expect(Same(beliefs, Posterior({0.0, 12.0, 4.0}), "a wide cap"), "Under a cap of 20 they count for 12");
    SolverPathsSettings narrow = settings;
    narrow.w_segment_cap = 3.5;
    beliefs = Take(InferPathIdentities(reads.front, segments, narrow, model.paths), "beliefs");
    Expect(Same(beliefs, Posterior({0.0, 3.5, 3.5}), "a narrow cap"), "Under a cap of 3.5 both count for 3.5");
  }
  // What does not weigh: a number nobody lists, a text with a zero before its digit, nothing; and a look
  // without a segment.
  {
    Alone alone(4);
    const size_t far = alone.ice.Look(30.0, 5);
    Reads reads(alone.ice.evidence, Listed({17, 7}));
    reads.Stock(0, "99", 0.99).Stock(1, "07", 0.99).Stock(2, "", 0.99).Stock(3, "71", 0.99).Stock(far, "17", 0.99);
    const auto segments = Take(CutPathSegments(alone.ice.evidence, settings), "one segment");
    const auto beliefs = Take(InferPathIdentities(reads.front, segments, settings, model.paths), "beliefs");
    Expect(segments.look_segment[far] == -1, "A look 29 s after the id's last row has no segment");
    Expect(
        Same(beliefs, Posterior({0.0, 0.0, 0.0}), "reads of nobody"),
        "A number nobody lists, 07, nothing and a read without a segment weigh nothing");
    Expect(beliefs.Reads(0, 1) == 0 && beliefs.Reads(0, 2) == 0, "And no read is counted");
  }
  // The stock reader's texts under its floor: two-digit numbers only, from 0.5 on, and not at all where
  // their weight is 0.
  {
    Alone alone(2);
    Reads reads(alone.ice.evidence, Listed({17, 7, 10}));
    reads.Stock(0, "7", 0.6).Stock(1, "10", 0.6);
    const auto segments = Take(CutPathSegments(alone.ice.evidence, settings), "one segment");
    auto beliefs = Take(InferPathIdentities(reads.front, segments, settings, model.paths), "beliefs");
    Expect(
        Same(beliefs, Posterior({0.0, 0.0, 0.0, 0.0}), "weak numbers under the floor"),
        "A one-digit number and a 10 under the floor weigh nothing");
    reads.Stock(0, "17", 0.6);
    SolverPathsSettings off = settings;
    off.w2_stock_min = 0.0;
    beliefs = Take(InferPathIdentities(reads.front, segments, off, model.paths), "beliefs");
    Expect(
        Same(beliefs, Posterior({0.0, 0.0, 0.0, 0.0}), "no weight under the floor"),
        "At a weight of 0 a two-digit number under the floor weighs nothing");
    Expect(beliefs.Reads(0, 1) == 0, "And is not counted");
    SolverPathsSettings more = settings;
    more.w2_stock_min = 2.25;
    more.conf_min_stock = 0.6;
    beliefs = Take(InferPathIdentities(reads.front, segments, more, model.paths), "beliefs");
    Expect(
        Same(beliefs, Posterior({0.0, 2.25, 0.0, 0.0}), "another weight under the floor"),
        "The weight under the floor and the confidence it begins at are the settings'");
    more.conf_min_stock = 0.6001;
    beliefs = Take(InferPathIdentities(reads.front, segments, more, model.paths), "beliefs");
    Expect(
        Same(beliefs, Posterior({0.0, 0.0, 0.0, 0.0}), "under the least confidence"), "Under that confidence: nothing");
    // The sure confidence is a setting too: a tier is one for the floor and one for the sure confidence.
    reads.Stock(0, "17", 0.7).Stock(1, "", 0.0);
    more = settings;
    more.conf_hi = 0.7;
    beliefs = Take(InferPathIdentities(reads.front, segments, more, model.paths), "beliefs");
    Expect(
        Same(beliefs, Posterior({0.0, 4.0, 0.0, 0.0}), "sure at 0.7"),
        "Where 0.7 is sure, a read at 0.7 is a sure read");
    more.conf_hi = 0.7001;
    beliefs = Take(InferPathIdentities(reads.front, segments, more, model.paths), "beliefs");
    Expect(
        Same(beliefs, Posterior({0.0, 3.0, 0.0, 0.0}), "not sure at 0.7"),
        "And just under the sure confidence it is not");
  }
  // The model's weights are what is used.
  {
    Alone alone(2);
    Reads reads(alone.ice.evidence, listed);
    reads.Stock(0, "17", 0.7).Stock(1, "18", 0.99);
    const auto segments = Take(CutPathSegments(alone.ice.evidence, settings), "one segment");
    SolverModel::Paths other = model.paths;
    other.w2_stock = {1.25, 2.5};
    const auto beliefs = Take(InferPathIdentities(reads.front, segments, settings, other), "beliefs");
    Expect(Same(beliefs, Posterior({0.0, 1.25, 2.5}), "another model"), "The weights are the model's");
  }
  // The prior is the setting's.
  {
    Alone alone(1);
    Reads reads(alone.ice.evidence, listed);
    reads.Stock(0, "17", 0.7);
    const auto segments = Take(CutPathSegments(alone.ice.evidence, settings), "one segment");
    SolverPathsSettings other = settings;
    other.p_other = 0.6;
    auto beliefs = Take(InferPathIdentities(reads.front, segments, other, model.paths), "beliefs");
    Expect(Same(beliefs, Posterior({0.0, 3.0, 0.0}, 0.6), "another prior"), "Nobody of the roster at 0.6");
    // Nobody listed: one column, which is sure.
    Reads nobody(alone.ice.evidence, {});
    beliefs = Take(InferPathIdentities(nobody.front, segments, settings, model.paths), "beliefs of nobody");
    Expect(
        beliefs.columns == 1 && beliefs.posterior == std::vector<double>({1.0}),
        "With nobody listed everybody is nobody");
  }
}

void TheTwoReaders() {
  const SolverPathsSettings settings = paths_baseline;
  const auto listed = Listed({17, 18});
  struct Case {
    const char* stock;
    double stock_confidence;
    const char* pinned;
    double pinned_confidence;
    double for_17, for_18;
    int reads_17, reads_18;
    const char* why;
  };
  const Case cases[] = {
      {"", 0.0, "17", 0.8, 1.4, 0.0, 1, 0, "the second reader at its floor"},
      {"", 0.0, "17", 0.7999, 0.0, 0.0, 0, 0, "under its floor"},
      {"", 0.0, "17", 0.95, 2.8, 0.0, 1, 0, "a sure read"},
      {"", 0.0, "17", 0.9499, 1.4, 0.0, 1, 0, "not quite sure"},
      {"17", 0.7, "17", 0.9, 3.5, 0.0, 1, 0, "both give it: the larger weight, and what agreeing adds"},
      {"17", 0.99, "17", 0.99, 4.5, 0.0, 1, 0, "both sure"},
      {"17", 0.7, "18", 0.9, 3.0, 1.4, 1, 1, "each its own number"},
      {"17", 0.6, "17", 0.9, 2.0, 0.0, 1, 0, "the stock reader under its floor and the second reader: 1.5, and 0.5"},
      {"17", 0.7, "17", 0.7, 3.0, 0.0, 1, 0, "the second reader under its floor adds nothing"},
      {"17", 0.4, "17", 0.9, 1.4, 0.0, 1, 0, "the stock reader too low to count adds nothing"},
      {"17", 0.4, "17", 0.7, 0.0, 0.0, 0, 0, "neither counts"},
      {"07", 0.99, "17", 0.9, 1.4, 0.0, 1, 0, "the stock reader's 07 is no 17"},
  };
  for (const auto& one : cases) {
    Alone alone(1);
    Reads reads(alone.ice.evidence, listed, true);
    reads.Stock(0, one.stock, one.stock_confidence).Pinned(0, one.pinned, one.pinned_confidence);
    const auto segments = Take(CutPathSegments(alone.ice.evidence, settings), "one segment");
    const auto beliefs = Take(InferPathIdentities(reads.front, segments, settings, model.paths), "beliefs");
    Expect(Same(beliefs, Posterior({0.0, one.for_17, one.for_18}), one.why), std::string("Two readers: ") + one.why);
    Expect(
        beliefs.Reads(0, 1) == one.reads_17 && beliefs.Reads(0, 2) == one.reads_18,
        std::string("Two readers, the reads counted: ") + one.why);
    Expect(
        beliefs.weights[0][17].has && beliefs.weights[0][17].floor == 1.4 && beliefs.weights[0][17].sure == 2.8 &&
            beliefs.weights[1][17].has,
        "Both readers have their weights");
  }
  // What agreeing adds is the model's.
  Alone alone(1);
  Reads reads(alone.ice.evidence, listed, true);
  reads.Stock(0, "17", 0.7).Pinned(0, "17", 0.9);
  const auto segments = Take(CutPathSegments(alone.ice.evidence, settings), "one segment");
  SolverModel::Paths other = model.paths;
  other.w2_agree = 1.25;
  other.w2_pinned = {3.5, 5.0};
  const auto beliefs = Take(InferPathIdentities(reads.front, segments, settings, other), "beliefs");
  Expect(
      Same(beliefs, Posterior({0.0, 4.75, 0.0}), "another model"),
      "The second reader's larger weight, and 1.25 for agreeing");
  // The second reader alone: no stock reader, no text under a floor.
  Reads only(alone.ice.evidence, listed);
  only.front.reads[0].reader = "pinned";
  only.front.reads[0].floor = 0.8;
  only.Stock(0, "17", 0.7);
  auto alone_beliefs = Take(InferPathIdentities(only.front, segments, settings, model.paths), "beliefs");
  Expect(
      Same(alone_beliefs, Posterior({0.0, 0.0, 0.0}), "the second reader alone, under its floor"),
      "Without the stock reader nothing counts under a floor");
  Expect(
      !alone_beliefs.weights[1][17].has && alone_beliefs.weights[0][17].has, "And only the second reader has weights");
  only.Stock(0, "17", 0.8);
  alone_beliefs = Take(InferPathIdentities(only.front, segments, settings, model.paths), "beliefs");
  Expect(Same(alone_beliefs, Posterior({0.0, 1.4, 0.0}), "the second reader alone"), "At its floor: 1.4");
}

void TheColourAndTheStanding() {
  const SolverPathsSettings settings = paths_baseline;
  // 17 on both teams; three looks inside the picture and one outside it.
  {
    Alone alone(4);
    alone.ice.evidence.look_in_source[3] = false;
    Reads reads(alone.ice.evidence, Listed({17}, {17}));
    reads.Stock(0, "17", 0.7);
    reads.front.z = {1.5, 1.0, -0.25, 5.0};
    const auto segments = Take(CutPathSegments(alone.ice.evidence, settings), "one segment");
    auto beliefs = Take(InferPathIdentities(reads.front, segments, settings, model.paths), "beliefs");
    Expect(beliefs.colour == std::vector<double>({2.25}), "A segment's colour: its looks inside the picture, summed");
    Expect(
        Same(beliefs, Posterior({0.0, 3.0 + 1.125, 3.0 - 1.125}), "colour"),
        "Half the colour for team A's 17, half against team B's");
    Expect(beliefs.Best(0) == 1, "Team A's 17 is the best");
    reads.front.z = {-1.5, -1.0, 0.25, 5.0};
    beliefs = Take(InferPathIdentities(reads.front, segments, settings, model.paths), "beliefs");
    Expect(beliefs.colour == std::vector<double>({-2.25}) && beliefs.Best(0) == 2, "The other way round: team B's");
    // Bounded both ways.
    reads.front.z = {4.0, 4.0, 4.0, 0.0};
    beliefs = Take(InferPathIdentities(reads.front, segments, settings, model.paths), "beliefs");
    Expect(beliefs.colour == std::vector<double>({6.0}), "A segment's colour is kept inside 6");
    reads.front.z = {-4.0, -4.0, -4.0, 0.0};
    beliefs = Take(InferPathIdentities(reads.front, segments, settings, model.paths), "beliefs");
    Expect(beliefs.colour == std::vector<double>({-6.0}), "Both ways");
    Expect(Same(beliefs, Posterior({0.0, 0.0, 6.0}), "bounded colour"), "And half of that bound is what counts");
    SolverPathsSettings wide = settings;
    wide.colour_segment_cap = 10;
    beliefs = Take(InferPathIdentities(reads.front, segments, wide, model.paths), "beliefs");
    Expect(beliefs.colour == std::vector<double>({-10.0}), "The bound is the setting's");
    // Without a read and without colour the two 17 are alike, and the first of equals is the best.
    Reads blank(alone.ice.evidence, Listed({17}, {17}));
    beliefs = Take(InferPathIdentities(blank.front, segments, settings, model.paths), "beliefs");
    Expect(beliefs.Best(0) == 1 && beliefs.Posterior(0, 1) == beliefs.Posterior(0, 2), "Of two alike the first");
    SolverPathsSettings certain = settings;
    certain.p_other = 0.5;
    beliefs = Take(InferPathIdentities(blank.front, segments, certain, model.paths), "beliefs");
    Expect(beliefs.Best(0) == 0, "And nobody of the roster where he is the most probable");
  }
  // A body that stands still in play is no skater: the penalty takes the skater's column down, and leaves
  // a goalie's and nobody's.
  {
    Ice ice;
    ice.Play(0, 100).Boxes(0, 100, 5, 100, 100);
    const size_t look = ice.Look(2.0, 5);
    ice.Done();
    Reads reads(ice.evidence, Listed({17}, {}, {30}));
    reads.Stock(look, "17", 0.7);
    const auto segments = Take(CutPathSegments(ice.evidence, settings), "a standing segment");
    Expect(segments.parked == std::vector<double>({1.0}), "The body stands");
    auto beliefs = Take(InferPathIdentities(reads.front, segments, settings, model.paths), "beliefs");
    Expect(
        Same(beliefs, Posterior({0.0, 3.0 - 30.0, 0.0}), "a standing body"),
        "30 against the skater, nothing against the goalie");
    SolverPathsSettings mild = settings;
    mild.park_penalty = 2.0;
    beliefs = Take(InferPathIdentities(reads.front, segments, mild, model.paths), "beliefs");
    Expect(Same(beliefs, Posterior({0.0, 1.0, 0.0}), "a mild penalty"), "The penalty is the setting's");
    reads.Stock(look, "30", 0.7);
    beliefs = Take(InferPathIdentities(reads.front, segments, settings, model.paths), "beliefs");
    Expect(
        Same(beliefs, Posterior({0.0, -30.0, 3.0}), "a standing goalie"),
        "A goalie who stands and is read is the goalie");
  }
  // Two segments of one id: what is read on one counts for the other through the chain.
  {
    Ice ice;
    ice.Boxes(0, 9, 5, 100, 100).Boxes(10, 19, 5, 500, 500).Boxes(10, 19, 6, 500, 500);
    const size_t look = ice.Look(0.5, 5);
    ice.Done();
    Reads reads(ice.evidence, Listed({17, 18}));
    reads.Stock(look, "17", 0.99);
    const auto segments = Take(CutPathSegments(ice.evidence, settings), "a free segment and a contact");
    Expect(segments.stay == std::vector<double>({0.0, 0.95, 0.0}), "Id 5's contact continues its free segment");
    const auto beliefs = Take(InferPathIdentities(reads.front, segments, settings, model.paths), "beliefs");
    const std::vector<double> prior = {0.3, 0.35, 0.35};
    const auto counted = ByCounting({0.0, 4.0, 0.0, 0.0, 0.0, 0.0}, 3, {-1, 0}, {0.0, 0.95}, prior);
    for (size_t i = 0; i < 6; ++i)
      Expect(
          Near(beliefs.posterior[i], counted[i], 1e-12), "A read on one segment counts for the id's next, less surely");
    Expect(
        beliefs.Posterior(1, 1) < beliefs.Posterior(0, 1) && beliefs.Posterior(1, 1) > 0.9,
        "Less surely, and still surely");
    Expect(
        Near(beliefs.Posterior(2, 0), 0.3, 1e-13) && Near(beliefs.Posterior(2, 1), 0.35, 1e-13),
        "The other id, which nothing was read on, is its prior");
  }
}

void TheWeakNumbers() {
  const SolverPathsSettings settings = paths_baseline;
  // Team A lists 7, 18 and 27. Id 1 is surely 18, which holds no 7: ten looks inside the picture, three
  // sure reads of 18 among them, and one of the others reads 7. Id 2 is surely 27, which holds a 7: its
  // looks do not count. Id 3 is read 18 once: not surely anybody.
  const auto build = [&](int hits, int more_looks, bool outside) {
    auto ice = std::make_unique<Ice>();
    ice->Boxes(0, 9, 1, 100, 100).Boxes(0, 9, 2, 600, 600).Boxes(0, 9, 3, 1100, 1100);
    std::vector<std::pair<size_t, const char*>> texts;
    for (int i = 0; i < 3; ++i)
      texts.emplace_back(ice->Look(0.25, 1), "18");
    for (int i = 0; i < 7 + more_looks; ++i)
      texts.emplace_back(ice->Look(0.25, 1), i < hits ? "7" : "");
    for (int i = 0; i < 3; ++i)
      texts.emplace_back(ice->Look(0.25, 2), "27");
    for (int i = 0; i < 4; ++i)
      texts.emplace_back(ice->Look(0.25, 2), "7");
    texts.emplace_back(ice->Look(0.25, 3), "18");
    for (int i = 0; i < 5; ++i)
      texts.emplace_back(ice->Look(0.25, 3), "7");
    if (outside)
      texts.emplace_back(ice->Look(0.25, 1, false), "7");
    ice->Done();
    return std::make_pair(std::move(ice), texts);
  };
  const auto weight = [&](double hits, double other, const SolverPathsSettings& with, double hit_rate) {
    const double invented = std::max((hits + 0.5) / (other + with.rate_prior_looks), with.invented_floor);
    return std::min(with.w1_cap, std::max(0.0, with.w1_scale * std::log(hit_rate / invented)));
  };
  const auto infer = [&](const Ice& ice,
                         const std::vector<std::pair<size_t, const char*>>& texts,
                         const SolverPathsSettings& with,
                         double confidence = 0.99) {
    Reads reads(ice.evidence, Listed({7, 18, 27}));
    for (const auto& [look, text] : texts)
      reads.Stock(look, text, std::string(text) == "7" ? confidence : 0.99);
    const auto segments = Take(CutPathSegments(ice.evidence, with), "three segments");
    return Take(InferPathIdentities(reads.front, segments, with, model.paths), "beliefs");
  };
  {
    const auto [ice, texts] = build(1, 0, false);
    const auto beliefs = infer(*ice, texts, settings);
    const double w = weight(1, 10, settings, 0.03);
    Expect(
        beliefs.weights[1][7].has && beliefs.weights[1][7].floor == w && beliefs.weights[1][7].sure == w + 0.5,
        "One read of 7 in ten looks on a body that is surely 18: " + Show(beliefs.weights[1][7].floor) + " against " +
            Show(w));
    Expect(w > 0.9 && w < 0.95, "Which is 0.4 times the logarithm of 0.03 over 1.5 in 510");
    // The second pass uses it: id 3, read 18 once and 7 five times, is 7 now.
    Expect(beliefs.Best(2) == 1 && beliefs.Reads(2, 1) == 5 && beliefs.Reads(2, 2) == 1, "And the weak number counts");
  }
  {
    // More reads of 7 on the sure body, more looks; a look outside the picture is not counted.
    const auto [ice, texts] = build(3, 5, true);
    const auto beliefs = infer(*ice, texts, settings);
    Expect(beliefs.weights[1][7].floor == weight(3, 15, settings, 0.03), "Three reads of 7 in fifteen looks");
    // At the reader's floor a read counts; under it, it does not.
    Expect(
        infer(*ice, texts, settings, 0.65).weights[1][7].floor == weight(3, 15, settings, 0.03),
        "A read at the floor counts");
    Expect(
        infer(*ice, texts, settings, 0.6499).weights[1][7].floor == weight(0, 15, settings, 0.03),
        "A text under the floor is no read of 7");
    // The settings: the hit rate, the floor of the invented rate, the looks that smooth it, the scale and
    // the cap, and what a sure read adds.
    SolverPathsSettings other = settings;
    other.hit_rate.stock = 0.06;
    Expect(infer(*ice, texts, other).weights[1][7].floor == weight(3, 15, other, 0.06), "Another hit rate");
    other = settings;
    other.invented_floor = 0.02;
    Expect(
        infer(*ice, texts, other).weights[1][7].floor == weight(3, 15, other, 0.03) &&
            weight(3, 15, other, 0.03) == 0.4 * std::log(0.03 / 0.02),
        "The invented rate is not taken below its floor");
    other = settings;
    other.rate_prior_looks = 50;
    Expect(infer(*ice, texts, other).weights[1][7].floor == weight(3, 15, other, 0.03), "Fewer smoothing looks");
    other = settings;
    other.w1_scale = 5.0;
    Expect(
        infer(*ice, texts, other).weights[1][7].floor == 4.0 && infer(*ice, texts, other).weights[1][7].sure == 4.5,
        "The weight is kept at its cap");
    other.w1_cap = 2.5;
    other.w1_hi_bonus = 1.25;
    Expect(
        infer(*ice, texts, other).weights[1][7].floor == 2.5 && infer(*ice, texts, other).weights[1][7].sure == 3.75,
        "The cap and what a sure read adds are the settings'");
    // A reader that gives the number too often on other bodies has no weight for it.
    other = settings;
    other.hit_rate.stock = 0.006;
    Expect(
        !infer(*ice, texts, other).weights[1][7].has,
        "Where the invented rate reaches the hit rate, the number weighs nothing");
    // A body is sure from the posterior the setting says.
    other = settings;
    other.sure_body = 0.999999;
    Expect(
        infer(*ice, texts, other).weights[1][7].floor == weight(0, 0, other, 0.03),
        "With no body sure enough, no look counts");
  }
  {
    // 10 shares a digit in its place: a 1 first or a 0 second. Bodies that are surely 18 and 30 do not
    // count for it, a body that is surely 27 does.
    Ice ice;
    ice.Boxes(0, 9, 1, 100, 100).Boxes(0, 9, 2, 600, 600).Boxes(0, 9, 3, 1100, 1100).Boxes(0, 9, 4, 1600, 1600);
    std::vector<std::pair<size_t, const char*>> texts;
    for (const uint64_t id : {1, 2, 3, 4})
      for (int i = 0; i < 3; ++i)
        texts.emplace_back(ice.Look(0.25, id), id == 1 ? "18" : id == 2 ? "30" : id == 3 ? "27" : "41");
    for (int i = 0; i < 6; ++i) {
      texts.emplace_back(ice.Look(0.25, 1), "10");
      texts.emplace_back(ice.Look(0.25, 2), "10");
    }
    for (int i = 0; i < 2; ++i)
      texts.emplace_back(ice.Look(0.25, 3), "10");
    texts.emplace_back(ice.Look(0.25, 4), "");
    ice.Done();
    Reads reads(ice.evidence, Listed({10, 18, 27, 30, 41, 1, 0, 4}));
    for (const auto& [look, text] : texts)
      reads.Stock(look, text, 0.99);
    const auto segments = Take(CutPathSegments(ice.evidence, settings), "four segments");
    const auto beliefs = Take(InferPathIdentities(reads.front, segments, settings, model.paths), "beliefs");
    // Other bodies for 10: those of 27 (5 looks, 2 reads of 10) and 41 (4 looks, none).
    Expect(
        beliefs.weights[1][10].floor == weight(2, 9, settings, 0.03),
        "10 is measured on bodies without a 1 first or a 0 second");
    // For 1: the bodies of 30 and 27 (9 and 5 looks); for 0: 18, 27 and 41; for 4: 18, 30 and 27.
    Expect(beliefs.weights[1][1].floor == weight(0, 14, settings, 0.03), "1 on bodies whose number holds no 1");
    Expect(beliefs.weights[1][0].floor == weight(0, 18, settings, 0.03), "0 on bodies whose number holds no 0");
    Expect(beliefs.weights[1][4].floor == weight(0, 23, settings, 0.03), "4 on bodies whose number holds no 4");
  }
}

// ---- T12: numbers the roster lacks.

// Bodies made by hand: a colour each, a best column each, and the stock reader's looks on them.
struct Bodies {
  SolverEvidence evidence;
  SolverPathSegments segments;
  SolverPathBeliefs beliefs;
  std::vector<std::pair<SolverText, double>> texts;
  std::vector<SolverIdentity> identities;

  explicit Bodies(std::vector<SolverIdentity> listed) : identities(std::move(listed)) {
    beliefs.columns = identities.size() + 1;
  }
  // A body of that colour that is most probably `column`, at that posterior.
  size_t Body(double colour, size_t column = 0, double posterior = 1.0) {
    const size_t v = segments.size();
    segments.id.push_back(v + 1);
    beliefs.colour.push_back(colour);
    for (size_t x = 0; x < beliefs.columns; ++x)
      beliefs.posterior.push_back(
          x == column ? posterior : (1.0 - posterior) / static_cast<double>(beliefs.columns - 1));
    return v;
  }
  // `count` looks on a body, or on none, at which the stock reader gives a text.
  Bodies& Looks(int64_t body, const char* text, int count, double confidence = 0.8) {
    for (int i = 0; i < count; ++i) {
      evidence.instant_t.push_back(static_cast<double>(evidence.instant_t.size()));
      evidence.look_instant.push_back(static_cast<int64_t>(evidence.instant_t.size()) - 1);
      evidence.look_t.push_back(evidence.instant_t.back());
      evidence.look_track.push_back(1);
      evidence.look_in_source.push_back(true);
      segments.look_segment.push_back(body);
      texts.emplace_back(*SolverText::Of(text), confidence);
    }
    return *this;
  }
  std::vector<SolverDiscovery> Discover(const SolverPathsSettings& settings, const char* reader = "stock") {
    SolverFront front;
    front.evidence = &evidence;
    front.identities = identities;
    SolverReads reads;
    reads.reader = reader;
    reads.floor = 0.65;
    for (const auto& [text, confidence] : texts) {
      reads.text.push_back(text);
      reads.confidence.push_back(confidence);
    }
    front.reads.push_back(reads);
    front.z.assign(evidence.looks(), 0.0);
    return DiscoverNumbers(front, segments, beliefs, settings);
  }
};

void TheDiscovery() {
  const SolverPathsSettings settings = paths_baseline;
  using Found = std::vector<SolverDiscovery>;
  // 21 on four bodies of team A's colour, three looks each: found for team A.
  const auto four = [&](std::vector<SolverIdentity> listed, double colour = 3.0, int each = 3) {
    Bodies bodies(std::move(listed));
    for (int i = 0; i < 4; ++i)
      bodies.Looks(static_cast<int64_t>(bodies.Body(colour)), "21", each);
    return bodies;
  };
  Expect(
      four(Listed({17}, {44})).Discover(settings) == Found({{SolverTeam::kA, 21, 12, 4, 0.0}}),
      "Twelve looks of 21 on four bodies of team A's colour: found for team A");
  Expect(
      four(Listed({17}, {44}), -3.0).Discover(settings) == Found({{SolverTeam::kB, 21, 12, 4, 0.0}}),
      "On bodies of team B's colour: found for team B");
  Expect(four(Listed({17, 21}, {44})).Discover(settings).empty(), "A number team A lists is not found for it");
  Expect(four(Listed({17}, {44, 21}), -3.0).Discover(settings).empty(), "Nor one team B lists for team B");
  Expect(four(Listed({17}, {44}), 2.999).Discover(settings).empty(), "Bodies of too little colour do not count");
  Expect(four(Listed({17}, {44}), -2.999).Discover(settings).empty(), "For either team");
  Expect(four(Listed({17}, {44}), 0.0).Discover(settings).empty(), "Bodies of no colour are no team's");
  Expect(four({}, 3.0).Discover(settings) == Found({{SolverTeam::kA, 21, 12, 4, 0.0}}), "With nobody listed at all");
  // The looks it needs: twelve, at the confidence that counts here, on a body.
  {
    Bodies bodies(Listed({17}, {44}));
    for (int i = 0; i < 4; ++i)
      bodies.Looks(static_cast<int64_t>(bodies.Body(3.0)), "21", i == 3 ? 2 : 3);
    Expect(bodies.Discover(settings).empty(), "Eleven looks are too few");
    bodies.Looks(3, "21", 1, 0.7999);
    Expect(bodies.Discover(settings).empty(), "A look under the confidence that counts for discovery is none");
    bodies.Looks(-1, "21", 5);
    Expect(bodies.Discover(settings).empty(), "Nor is a look without a body");
    bodies.Looks(3, "21", 1);
    Expect(bodies.Discover(settings) == Found({{SolverTeam::kA, 21, 12, 4, 0.0}}), "The twelfth look");
    SolverPathsSettings fewer = settings;
    fewer.discover_min_looks = 13;
    Expect(bodies.Discover(fewer).empty(), "Where thirteen are needed, twelve are too few");
    fewer.discover_min_looks = 0;
    Expect(bodies.Discover(fewer).empty(), "And where none is needed, nothing is discovered");
    fewer = settings;
    fewer.discover_confidence = 0.7999;
    Expect(bodies.Discover(fewer) == Found({{SolverTeam::kA, 21, 13, 4, 0.0}}), "The confidence is the setting's");
    Expect(bodies.Discover(settings, "pinned").empty(), "Without the stock reader nothing is discovered");
  }
  // Twelve looks of which too few lie on bodies of the team's colour.
  {
    Bodies bodies(Listed({17}, {44}));
    for (int i = 0; i < 4; ++i)
      bodies.Looks(static_cast<int64_t>(bodies.Body(i == 0 ? 2.5 : 3.0)), "21", 3);
    Expect(
        bodies.Discover(settings).empty(),
        "Nine looks on the team's colour are too few, though there are twelve in all");
    SolverPathsSettings lower = settings;
    lower.discover_colour = 2.5;
    Expect(
        bodies.Discover(lower) == Found({{SolverTeam::kA, 21, 12, 4, 0.0}}),
        "The colour a body needs is the setting's");
  }
  // The bodies with two looks: four.
  {
    Bodies bodies(Listed({17}, {44}));
    for (int i = 0; i < 3; ++i)
      bodies.Looks(static_cast<int64_t>(bodies.Body(3.0)), "21", 4);
    Expect(bodies.Discover(settings).empty(), "Three bodies are too few");
    bodies.Looks(static_cast<int64_t>(bodies.Body(3.0)), "21", 1);
    Expect(bodies.Discover(settings).empty(), "A fourth body with one look does not count");
    bodies.Looks(3, "21", 1);
    Expect(bodies.Discover(settings) == Found({{SolverTeam::kA, 21, 14, 4, 0.0}}), "With two it does");
    SolverPathsSettings more = settings;
    more.discover_min_segments = 5;
    Expect(bodies.Discover(more).empty(), "Where five bodies are needed, four are too few");
  }
  // A number the other team lists: enough looks beside those on the other team's colour.
  {
    Bodies bodies = four(Listed({17}, {44, 21}));
    const auto theirs = static_cast<int64_t>(bodies.Body(-3.0));
    bodies.Looks(theirs, "21", 48);
    Expect(
        bodies.Discover(settings) == Found({{SolverTeam::kA, 21, 12, 4, 0.0}}),
        "Twelve looks on team A's colour beside 48 on team B's: a quarter, enough");
    bodies.Looks(theirs, "21", 1);
    Expect(bodies.Discover(settings).empty(), "Beside 49: too few");
    SolverPathsSettings less = settings;
    less.discover_other_team_share = 0.2;
    Expect(bodies.Discover(less) == Found({{SolverTeam::kA, 21, 12, 4, 0.0}}), "The share is the setting's");
    // A number the other team does not list needs no share.
    Bodies free = four(Listed({17}, {44}));
    free.Looks(static_cast<int64_t>(free.Body(-2.0)), "21", 500);
    Expect(
        free.Discover(settings) == Found({{SolverTeam::kA, 21, 12, 4, 0.0}}),
        "Unlisted by both: no share is asked for");
  }
  // Looks a listed number explains.
  {
    // Three of twelve looks on a body that is 17: a quarter, allowed. Four: a third, not.
    for (const int on_listed : {3, 4}) {
      Bodies bodies(Listed({17, 7}, {44}));
      bodies.Looks(static_cast<int64_t>(bodies.Body(3.0, 1, 0.5)), "21", on_listed);
      for (int i = 0; i < 3; ++i)
        bodies.Looks(static_cast<int64_t>(bodies.Body(3.0)), "21", 3);
      const auto found = bodies.Discover(settings);
      if (on_listed == 3)
        Expect(
            found == Found({{SolverTeam::kA, 21, 12, 4, 0.25}}),
            "A quarter of the looks on a listed player's body: found");
      else
        Expect(found.empty(), "A third of the looks on a listed player's body: explained");
    }
    // A body that is a listed player at less than even odds explains nothing.
    Bodies unsure(Listed({17, 7}, {44}));
    unsure.Looks(static_cast<int64_t>(unsure.Body(3.0, 1, 0.4999)), "21", 6);
    for (int i = 0; i < 3; ++i)
      unsure.Looks(static_cast<int64_t>(unsure.Body(3.0)), "21", 2);
    Expect(
        unsure.Discover(settings) == Found({{SolverTeam::kA, 21, 12, 4, 0.0}}),
        "A body under even odds explains nothing");
    // A body that is the other team's player of this very number explains nothing.
    Bodies same(Listed({17}, {44, 21}));
    same.Looks(static_cast<int64_t>(same.Body(3.0, 3)), "21", 6);
    for (int i = 0; i < 3; ++i)
      same.Looks(static_cast<int64_t>(same.Body(3.0)), "21", 2);
    Expect(
        same.Discover(settings) == Found({{SolverTeam::kA, 21, 12, 4, 0.0}}),
        "A body of the same number explains nothing");
    // A body that is a weak number explains the looks only where that number is read on it as often.
    for (const int sevens : {5, 6}) {
      Bodies weak(Listed({17, 7}, {44}));
      const auto body = static_cast<int64_t>(weak.Body(3.0, 2));
      weak.Looks(body, "21", 6).Looks(body, "7", sevens);
      for (int i = 0; i < 3; ++i)
        weak.Looks(static_cast<int64_t>(weak.Body(3.0)), "21", 2);
      const auto found = weak.Discover(settings);
      if (sevens == 5)
        Expect(
            found == Found({{SolverTeam::kA, 21, 12, 4, 0.0}}),
            "A 7 read five times beside six looks of 21 explains nothing");
      else
        Expect(found.empty(), "A 7 read six times explains them: half of twelve");
    }
    // The share that is allowed is the setting's; the share found is told to two decimals.
    Bodies third(Listed({17, 7}, {44}));
    third.Looks(static_cast<int64_t>(third.Body(3.0, 1)), "21", 4);
    for (int i = 0; i < 4; ++i)
      third.Looks(static_cast<int64_t>(third.Body(3.0)), "21", 2);
    SolverPathsSettings more = settings;
    more.discover_max_explained = 0.34;
    Expect(third.Discover(more) == Found({{SolverTeam::kA, 21, 12, 5, 0.33}}), "A third, where 0.34 is allowed");
  }
  // A listed one-digit team-mate whose digit the number holds, read on those bodies.
  {
    for (const int digit : {2, 1}) {
      for (const int reads : {5, 6}) {
        Bodies bodies = four(Listed({17, digit}, {44}));
        bodies.Looks(0, digit == 2 ? "2" : "1", reads);
        const auto found = bodies.Discover(settings);
        if (reads == 5)
          Expect(
              found == Found({{SolverTeam::kA, 21, 12, 4, 0.0}}), "A listed digit read five times beside twelve looks");
        else
          Expect(found.empty(), "A listed digit read six times: half, too often");
      }
    }
    // Read on another body, or listed by the other team alone, or under the confidence: no matter.
    Bodies elsewhere = four(Listed({17, 2}, {44}));
    elsewhere.Looks(static_cast<int64_t>(elsewhere.Body(3.0)), "2", 50);
    Expect(elsewhere.Discover(settings) == Found({{SolverTeam::kA, 21, 12, 4, 0.0}}), "A digit read on another body");
    Bodies theirs = four(Listed({17}, {44, 2}));
    theirs.Looks(0, "2", 50);
    Expect(theirs.Discover(settings) == Found({{SolverTeam::kA, 21, 12, 4, 0.0}}), "A digit the other team lists");
    Bodies low = four(Listed({17, 2}, {44}));
    low.Looks(0, "2", 50, 0.79);
    Expect(low.Discover(settings) == Found({{SolverTeam::kA, 21, 12, 4, 0.0}}), "A digit read under the confidence");
    SolverPathsSettings ratio = settings;
    ratio.discover_digit_ratio = 0.4;
    Bodies bodies = four(Listed({17, 2}, {44}));
    bodies.Looks(0, "2", 5);
    Expect(bodies.Discover(ratio).empty(), "The ratio is the setting's: five of twelve reach 0.4");
    // A number of one digit twice: 22 with a listed 2.
    Bodies twice(Listed({17, 2}, {44}));
    for (int i = 0; i < 4; ++i)
      twice.Looks(static_cast<int64_t>(twice.Body(3.0)), "22", 3);
    twice.Looks(0, "2", 5);
    Expect(twice.Discover(settings) == Found({{SolverTeam::kA, 22, 12, 4, 0.0}}), "22 beside five reads of a listed 2");
  }
  // What is never discovered: one digit, 10, a zero before a digit; and several numbers come by number
  // and then team.
  {
    Bodies bodies(Listed({17}, {44}));
    for (const char* text : {"7", "10", "07", "00", "34", "21"})
      for (int i = 0; i < 4; ++i)
        bodies.Looks(static_cast<int64_t>(bodies.Body(std::string(text) == "34" ? -3.0 : 3.0)), text, 3);
    for (int i = 0; i < 4; ++i)
      bodies.Looks(static_cast<int64_t>(bodies.Body(-3.0)), "21", 4);
    Expect(
        bodies.Discover(settings) ==
            Found(
                {{SolverTeam::kA, 21, 12, 4, 0.0}, {SolverTeam::kB, 21, 16, 4, 0.0}, {SolverTeam::kB, 34, 12, 4, 0.0}}),
        "Two-digit numbers alone, by number and then team");
    Bodies edges(Listed({17}, {44}));
    for (const char* text : {"11", "99"})
      for (int i = 0; i < 4; ++i)
        edges.Looks(static_cast<int64_t>(edges.Body(3.0)), text, 3);
    Expect(
        edges.Discover(settings) == Found({{SolverTeam::kA, 11, 12, 4, 0.0}, {SolverTeam::kA, 99, 12, 4, 0.0}}),
        "11 and 99 are numbers to discover");
  }
}

// ---- T14 to T16: stays and shifts.

// Segments of given times with a posterior for one skater each, over a clock.
struct Sightings {
  SolverEvidence evidence;
  SolverPathSegments segments;
  SolverPathBeliefs beliefs;
  SolverFront front;
  explicit Sightings(std::vector<SolverIdentity> listed, std::vector<SolverSpan> play) {
    evidence.play = std::move(play);
    evidence.clock = SolverClock(evidence.play);
    front.evidence = &evidence;
    front.identities = std::move(listed);
    beliefs.columns = front.identities.size() + 1;
  }
  // A segment from `t0` to `t1` that is identity `x` (from 0) at posterior `p`, with `reads` looks of his number.
  Sightings& Seen(size_t x, double t0, double t1, double p = 1.0, int32_t reads = 1) {
    segments.id.push_back(segments.size() + 1);
    segments.t0.push_back(t0);
    segments.t1.push_back(t1);
    for (size_t column = 0; column < beliefs.columns; ++column) {
      beliefs.posterior.push_back(column == x + 1 ? p : 0.0);
      beliefs.reads.push_back(column == x + 1 ? reads : 0);
    }
    return *this;
  }
  std::vector<std::vector<SolverPathStay>> Stays(const SolverPathsSettings& settings) {
    segments.order.resize(segments.size());
    for (size_t v = 0; v < segments.size(); ++v)
      segments.order[v] = v;
    std::stable_sort(segments.order.begin(), segments.order.end(), [&](size_t a, size_t b) {
      return segments.t0[a] < segments.t0[b];
    });
    return PathStays(front, segments, beliefs, settings);
  }
};
// A stay as {first, last, start, end, p, reads}.
bool Is(const SolverPathStay& stay, double first, double last, double start, double end, double p, int64_t reads) {
  const bool same = stay.first == first && stay.last == last && stay.start == start && stay.end == end && stay.p == p &&
      stay.reads == reads;
  if (!same)
    std::cerr << "  a stay first seen " << stay.first << ", last " << stay.last << ", from " << stay.start << " to "
              << stay.end << ", p " << stay.p << ", reads " << stay.reads << '\n';
  return same;
}

void TheStays() {
  const SolverPathsSettings settings = paths_baseline;
  const std::vector<SolverSpan> play = {{100, 150}, {200, 250}};
  const auto listed = Listed({17, 18}, {44}, {30});
  // A sighting ends a step after its last row.
  {
    Sightings one(listed, play);
    one.Seen(0, 60, 70, 0.6, 3);
    const auto stays = one.Stays(settings);
    Expect(
        stays.size() == 4 && stays[0].size() == 1 && stays[1].empty() && stays[2].empty() && stays[3].empty(),
        "One stay of the first skater");
    Expect(Is(stays[0][0], 60, 70 + kStep, 60, 70 + kStep, 0.6, 3), "A sighting in a stoppage: as it was seen");
  }
  // A goalie has no stays, and a segment under the posterior that counts is no sighting.
  {
    Sightings none(listed, play);
    none.Seen(2, 110, 120).Seen(0, 110, 120, 0.4999).Seen(1, 110, 120, 0.5).Seen(3, 110, 120);
    const auto stays = none.Stays(settings);
    Expect(
        stays[2].empty() && stays[0].empty() && stays[1].size() == 1 && stays[3].size() == 1,
        "No goalie's stay; a sighting from 0.5 on");
    SolverPathsSettings higher = settings;
    higher.node_min = 0.5001;
    Expect(none.Stays(higher)[1].empty(), "The posterior that counts is the setting's");
  }
  // Joining: sightings that overlap; sightings in one stoppage, however far apart; sightings in one play
  // stretch when both are probably real and probably one stay.
  {
    Sightings overlap(listed, play);
    overlap.Seen(0, 60, 70, 0.6, 2).Seen(0, 70 + kStep, 80, 0.9, 5).Seen(0, 65, 66, 0.7, 1);
    auto stays = overlap.Stays(settings);
    Expect(
        stays[0].size() == 1 && Is(stays[0][0], 60, 80 + kStep, 60, 80 + kStep, 0.9, 8),
        "Sightings that touch are one stay: the largest posterior, the reads summed");
    Sightings stoppage(listed, play);
    stoppage.Seen(0, 151, 152, 0.5).Seen(0, 198, 199, 0.5);
    stays = stoppage.Stays(settings);
    Expect(
        stays[0].size() == 1 && stays[0][0].first == 151 && stays[0][0].last == 199 + kStep,
        "Two sightings in one stoppage are one stay, 46 s apart");
    Sightings before(listed, play);
    before.Seen(0, 10, 20, 0.5).Seen(0, 90, 95, 0.5).Seen(0, 160, 170, 0.5);
    stays = before.Stays(settings);
    Expect(
        stays[0].size() == 2 && stays[0][0].last == 95 + kStep && stays[0][1].first == 160,
        "Before the first faceoff is a stoppage of its own; after the first whistle is another");
    Sightings across(listed, play);
    across.Seen(0, 140, 149.5).Seen(0, 150.5, 160);
    stays = across.Stays(settings);
    Expect(stays[0].size() == 2, "A sighting in play and one in the stoppage after it are two stays");
    Sightings stretches(listed, play);
    stretches.Seen(0, 140, 145).Seen(0, 201, 210);
    stays = stretches.Stays(settings);
    Expect(stays[0].size() == 2, "Sightings in two play stretches are two stays");
  }
  {
    // In one stretch, at posterior 1 each: 36 s apart is one stay at 0.464, 37 s apart two at 0.429.
    for (const double gap : {36.0, 37.0}) {
      Sightings stretch(listed, play);
      stretch.Seen(0, 101, 105 - kStep).Seen(0, 105 + gap, 149);
      const auto stays = stretch.Stays(settings);
      Expect(stays[0].size() == (gap == 36.0 ? 1u : 2u), "Two sure sightings " + Show(gap) + " s apart in one stretch");
    }
    // At posterior 0.9 each the product is 0.81: 33 s apart is one stay, 34 s apart two.
    for (const double gap : {33.0, 34.0}) {
      Sightings stretch(listed, play);
      stretch.Seen(0, 101, 105 - kStep, 0.9).Seen(0, 105 + gap, 149, 0.9);
      const auto stays = stretch.Stays(settings);
      Expect(stays[0].size() == (gap == 33.0 ? 1u : 2u), "Two sightings at 0.9 " + Show(gap) + " s apart");
    }
    // The stay's own posterior is its largest so far: a third sighting joins on that.
    Sightings three(listed, play);
    three.Seen(0, 101, 102 - kStep, 1.0).Seen(0, 103, 104 - kStep, 0.6).Seen(0, 104 + 33, 149, 0.82);
    Expect(three.Stays(settings)[0].size() == 1, "A stay is as probable as its surest sighting, not as its last");
    Sightings weak(listed, play);
    weak.Seen(0, 101, 102 - kStep, 0.7).Seen(0, 103, 104 - kStep, 0.7).Seen(0, 104 + 33, 149, 0.82);
    Expect(weak.Stays(settings)[0].size() == 2, "Without a sure one the same gap is too wide");
    // The settings: where the curve is half, its slope, and what joining needs.
    SolverPathsSettings other = settings;
    other.same_stay_g50_s = 40;
    Sightings wider(listed, play);
    wider.Seen(0, 101, 105 - kStep).Seen(0, 105 + 41, 149);
    Expect(wider.Stays(settings)[0].size() == 2 && wider.Stays(other)[0].size() == 1, "Half at 40 s: 41 s apart join");
    other = settings;
    other.same_stay_slope_s = 40;
    Expect(wider.Stays(other)[0].size() == 1, "A flatter curve joins 41 s too");
    other = settings;
    other.bridge_min = 0.29;
    Expect(wider.Stays(other)[0].size() == 1, "And so does a lower bar");
  }
  // Where a stay begins: at the faceoff when it is first seen within 22 s of it, at its first sighting
  // otherwise; where it ends: at the whistle.
  {
    for (const double first : {122.0, 122.1}) {
      Sightings stretch(listed, play);
      stretch.Seen(0, first, 140);
      const auto stays = stretch.Stays(settings);
      Expect(
          Is(stays[0][0], first, 140 + kStep, first == 122.0 ? 99.5 : first, 150.5, 1.0, 1),
          "First seen " + Show(first - 100) + " s after the faceoff, last seen in play");
    }
    SolverPathsSettings other = settings;
    other.snap_start_s = 30;
    Sightings later(listed, play);
    later.Seen(0, 130, 140);
    Expect(
        later.Stays(other)[0][0].start == 99.5 && later.Stays(settings)[0][0].start == 130,
        "The reach of a faceoff is the setting's");
    // A stay under the probability to extend is left as it was seen; at it, it is moved.
    for (const double p : {0.6999, 0.7}) {
      Sightings unsure(listed, play);
      unsure.Seen(0, 110, 140, p);
      const auto stays = unsure.Stays(settings);
      Expect(
          Is(stays[0][0], 110, 140 + kStep, p == 0.7 ? 99.5 : 110, p == 0.7 ? 150.5 : 140 + kStep, p, 1),
          "A stay at " + Show(p) + " is moved to the faceoff and the whistle only from 0.7");
    }
    other = settings;
    other.extend_min = 0.6;
    Sightings low(listed, play);
    low.Seen(0, 110, 140, 0.65);
    Expect(
        low.Stays(other)[0][0].start == 99.5 && low.Stays(other)[0][0].end == 150.5,
        "That probability is the setting's");
    // First seen in a stoppage and last seen in play; first seen in play and last seen in a stoppage.
    Sightings early(listed, play);
    early.Seen(0, 95, 99).Seen(0, 99.05, 140);
    Expect(
        Is(early.Stays(settings)[0][0], 95, 140 + kStep, 95, 150.5, 1.0, 2),
        "First seen before the faceoff: from there");
    Sightings late(listed, play);
    late.Seen(0, 110, 149.95).Seen(0, 150, 155);
    Expect(
        Is(late.Stays(settings)[0][0], 110, 155 + kStep, 99.5, 155 + kStep, 1.0, 2),
        "Last seen after the whistle: to there");
    // The second stretch's faceoff and whistle are its own.
    Sightings second(listed, play);
    second.Seen(0, 205, 240);
    Expect(Is(second.Stays(settings)[0][0], 205, 240 + kStep, 199.5, 250.5, 1.0, 1), "In the second stretch");
  }
  // Leaving on the fly: a team-mate first seen late in the stretch, more than a second after the stay was
  // last seen, ends it 3.5 s after he came.
  {
    const auto stay_of_17 = [&](double entry, const SolverPathsSettings& with, size_t who = 1, double p = 1.0) {
      Sightings fly(listed, play);
      fly.Seen(0, 105, 130 - kStep).Seen(who, entry, 149, p);
      return fly.Stays(with)[0][0];
    };
    Expect(stay_of_17(135, settings).end == 138.5, "A team-mate who comes on at 135: off at 138.5");
    Expect(
        stay_of_17(131.001, settings).end == 131.001 + 3.5, "One who comes just over a second after the last sighting");
    Expect(
        stay_of_17(131, settings).end == 150.5, "One who comes a second after it, and no more, is no reason to leave");
    Expect(stay_of_17(127, settings).end == 150.5, "One who came before the stay was last seen is none either");
    Expect(stay_of_17(135, settings, 3).end == 150.5, "The other team's entry is none");
    Expect(stay_of_17(135, settings, 1, 0.69).end == 150.5, "An entry that is not probable enough is none");
    Expect(stay_of_17(148, settings).end == 150.5, "The whistle and a half second is the latest end");
    Expect(stay_of_17(146.9, settings).end == 150.4, "An entry 3.6 s before that ends the stay a little earlier");
    SolverPathsSettings other = settings;
    other.exit_lag_s = 5;
    Expect(stay_of_17(135, other).end == 140, "The lag is the setting's");
    other = settings;
    other.exit_entry_after_s = 6;
    Expect(
        stay_of_17(135, other).end == 150.5 && stay_of_17(136.1, other).end == 139.6,
        "And so is how late an entry has to be");
    // An entry may count from before the stay was last seen: the stay then ends no earlier than that.
    other = settings;
    other.exit_lag_s = 0;
    other.exit_entry_after_s = -10;
    Sightings seen(listed, play);
    seen.Seen(0, 105, 130 - kStep).Seen(1, 124, 149);
    Expect(seen.Stays(other)[0][0].end == 130, "Never before it was last seen");
    // The earliest of several entries that are late enough is the one.
    const auto more = Listed({17, 18, 19, 20}, {44});
    Sightings many(more, play);
    many.Seen(0, 105, 130 - kStep).Seen(1, 140, 149).Seen(2, 125, 126).Seen(3, 136, 149);
    Expect(
        many.Stays(settings)[0][0].end == 139.5,
        "Of entries at 125, 136 and 140 the one at 136 ends a stay last seen at 130");
    // A team-mate first seen soon after the faceoff did not come on the fly.
    Sightings faceoff(listed, play);
    faceoff.Seen(0, 101, 105 - kStep).Seen(1, 121.9, 149);
    Expect(
        faceoff.Stays(settings)[0][0].end == 150.5,
        "A team-mate first seen within 22 s of the faceoff came at the faceoff");
    // An entry in another stretch is none for this one, and the player's own entry is none for himself.
    Sightings other_stretch(listed, play);
    other_stretch.Seen(0, 105, 130 - kStep).Seen(1, 235, 249);
    Expect(other_stretch.Stays(settings)[0][0].end == 150.5, "An entry in the next stretch");
    Sightings own(listed, play);
    own.Seen(0, 130, 135);
    Expect(
        Is(own.Stays(settings)[0][0], 130, 135 + kStep, 130, 150.5, 1.0, 1),
        "A player's own entry does not end his stay");
  }
}

void TheShifts() {
  const SolverPathsSettings settings = paths_baseline;
  const SolverClock clock({{100, 150}, {200, 250}});
  const auto stay = [](double start, double end, double p = 1.0, int64_t reads = 1) {
    SolverPathStay made;
    made.first = made.start = start;
    made.last = made.end = end;
    made.p = p;
    made.reads = reads;
    return made;
  };
  using Shifts = std::vector<SolverPathShift>;
  Expect(PathShifts({}, clock, settings).empty(), "No stay, no shift");
  Expect(
      PathShifts({stay(110, 113)}, clock, settings) == Shifts({{110, 113, 1.0, 1}}),
      "A stay of three seconds is a shift");
  Expect(PathShifts({stay(110, 112.999)}, clock, settings).empty(), "A shorter one is dropped");
  SolverPathsSettings longer = settings;
  longer.min_shift_s = 10;
  Expect(
      PathShifts({stay(110, 119.9), stay(125, 135)}, clock, longer) == Shifts({{125, 135, 1.0, 1}}),
      "The shortest shift is the setting's");
  // A stay's start and end count, not where it was seen.
  SolverPathStay moved = stay(120, 121);
  moved.start = 99.5;
  moved.end = 150.5;
  Expect(
      PathShifts({moved}, clock, settings) == Shifts({{99.5, 150.5, 1.0, 1}}),
      "A shift is from the stay's start to its end");
  // Stays that touch are one shift.
  Expect(
      PathShifts({stay(110, 120, 0.6, 2), stay(120, 130, 0.9, 3)}, clock, settings) == Shifts({{110, 130, 0.9, 5}}),
      "A stay that starts where the one before ends joins it: the larger posterior, the reads summed");
  Expect(
      PathShifts({stay(110, 130, 0.9, 3), stay(115, 120, 0.6, 2)}, clock, settings) == Shifts({{110, 130, 0.9, 5}}),
      "A stay inside the one before it does not shorten it");
  Expect(
      PathShifts({stay(110, 120), stay(120.001, 130)}, clock, settings).size() == 2,
      "Stays apart in play are two shifts");
  // Stays that only a stoppage separates are one shift.
  Expect(
      PathShifts({stay(110, 155), stay(190, 240)}, clock, settings) == Shifts({{110, 240, 1.0, 2}}),
      "One ends in the stoppage the other starts in: one shift");
  Expect(
      PathShifts({stay(110, 150), stay(190, 240)}, clock, settings).size() == 2,
      "One that ends at the whistle ends in play: two shifts");
  Expect(
      PathShifts({stay(110, 155), stay(200, 240)}, clock, settings).size() == 2,
      "One that starts at the faceoff starts in play: two shifts");
  Expect(
      PathShifts({stay(10, 20), stay(30, 40)}, clock, settings) == Shifts({{10, 40, 1.0, 2}}),
      "Two stays before the first faceoff are one shift");
  Expect(
      PathShifts({stay(60, 90), stay(160, 190)}, clock, settings).size() == 2,
      "A stay before the first faceoff and one after the first whistle are two");
  Expect(
      PathShifts({stay(160, 170), stay(260, 270)}, clock, settings).size() == 2,
      "Stays in two stoppages are two shifts");
  // A dropped stay joins nothing.
  Expect(
      PathShifts({stay(110, 120), stay(120, 121), stay(125, 135)}, clock, settings) ==
          Shifts({{110, 120, 1.0, 1}, {125, 135, 1.0, 1}}),
      "A stay too short does not bridge two others");
  // Three in a row.
  Expect(
      PathShifts({stay(110, 155, 0.7, 1), stay(160, 165, 0.8, 2), stay(170, 240, 0.9, 4)}, clock, settings) ==
          Shifts({{110, 240, 0.9, 7}}),
      "Three stays across one stoppage are one shift");
  // The mask of a skater's shifts.
  const auto mask = PathMask({{10.5, 12.5, 1.0, 1}, {20.4, 22.6, 1.0, 1}}, 30);
  for (size_t s = 0; s < 30; ++s)
    Expect(
        mask[s] == (s == 10 || s == 11 || s == 20 || s == 21 || s == 22),
        "Second " + std::to_string(s) + " of two shifts");
  Expect(PathMask({}, 5) == std::vector<bool>(5, false), "No shift, no second");
}

// ---- The measured solver: the table.

struct Solved {
  SolverCaseGame game;
  SolverEvidence view;
};
std::map<std::string, std::unique_ptr<Solved>> solved_games;
const Solved& GameOf(const std::string& name) {
  auto& entry = solved_games[name];
  if (!entry) {
    entry = std::make_unique<Solved>();
    entry->game = MakeSolverCaseGame(SolverCaseGames().at(name));
    entry->view = Take(MakeSolverEvidence(SolverCaseEvidence(entry->game)), name + ": the evidence");
  }
  return *entry;
}
SolverFrontSettings FrontOf(const SolverCaseRun& run) {
  SolverFrontSettings settings = front_baseline;
  if (run.both)
    settings.readers = {"pinned", "stock"};
  return settings;
}
SolverPaths Solve(const SolverCaseRun& run) {
  const Solved& made = GameOf(run.game);
  return Take(
      SolvePaths(made.view, SolverCaseRoster(run, made.game), FrontOf(run), paths_baseline, model),
      run.name + ": the front end and decoder T");
}
SolverCaseRun RunOf(const std::string& name) {
  for (const auto& run : SolverCaseRuns())
    if (run.name == name)
      return run;
  std::cerr << "FAILED: no run is called " << name << '\n';
  std::exit(1);
}
char Name(SolverTeam team) {
  return SolverTeamName(team);
}

void TheMeasuredSolver() {
  const auto games = SolverCaseGames();
  Expect(kSolverCaseGames.size() == games.size(), "The table has a row for each game");
  for (const auto& row : kSolverCaseGames) {
    if (!games.count(row.game)) {
      Expect(false, std::string("The table's game ") + row.game + " is none of the header's");
      continue;
    }
    const SolverCaseGame& game = GameOf(row.game).game;
    Expect(
        SolverCaseGameDigest(game) == row.digest,
        std::string(row.game) + ": the game is the one the table was made from");
    Expect(
        game.instants.size() == row.instants && game.looks.size() == row.looks && game.tracks.size() == row.tracks &&
            game.play.size() == row.play,
        std::string(row.game) + ": its instants, looks, rows and play stretches");
  }
  const auto runs = SolverCaseRuns();
  Expect(kSolverCaseColours.size() == runs.size(), "The table has a colour row for each run");
  size_t ran = 0, discovered = 0, replaced = 0, shifts = 0;
  for (const auto& run : runs) {
    const Solved& made = GameOf(run.game);
    const SolverPaths paths = Solve(run);
    // The numbers discovered and replaced.
    std::vector<SolverDiscovery> found;
    for (const auto& row : kSolverCaseDiscovered)
      if (run.name == row.run)
        found.push_back(
            {row.team == 'A' ? SolverTeam::kA : SolverTeam::kB, row.number, row.looks, row.segments, row.explained});
    Expect(paths.discovered == found, run.name + ": the numbers discovered, in their order");
    std::array<std::vector<int>, 2> off;
    for (const auto& row : kSolverCaseReplaced)
      if (run.name == row.run)
        off[row.team == 'A' ? 0 : 1].push_back(row.number);
    Expect(paths.replaced == off, run.name + ": the numbers replaced");
    discovered += found.size();
    replaced += off[0].size() + off[1].size();
    // The skaters, their read instants and decoder T's shifts.
    std::vector<const SolverCaseSkaterRow*> rows;
    for (const auto& row : kSolverCaseSkaters)
      if (run.name == row.run)
        rows.push_back(&row);
    Expect(
        paths.skaters.size() == rows.size() && paths.shifts.size() == rows.size(),
        run.name + ": " + std::to_string(paths.skaters.size()) + " skaters");
    for (size_t s = 0; s < std::min(rows.size(), paths.skaters.size()); ++s) {
      const std::string who = run.name + ", " + std::string(1, rows[s]->team) + " " + std::to_string(rows[s]->number);
      Expect(
          Name(paths.skaters[s].team) == rows[s]->team && paths.skaters[s].number == rows[s]->number,
          who + ": the skater at this place");
      Expect(
          static_cast<int64_t>(OwnReadInstants(paths.front, paths.skaters[s].team, paths.skaters[s].number).size()) ==
              rows[s]->instants,
          who + ": the instants that read him");
      SolverCaseDigest digest;
      double sum = 0.0;
      for (const auto& shift : paths.shifts[s]) {
        digest.Add(shift.start);
        digest.Add(shift.end);
        digest.Add(shift.reads);
        sum += shift.p;
      }
      Expect(
          paths.shifts[s].size() == rows[s]->shifts, who + ": " + std::to_string(paths.shifts[s].size()) + " shifts");
      Expect(digest.value() == rows[s]->digest, who + ": his shifts' bounds and reads, bit for bit");
      Expect(Near(sum, rows[s]->sum_p), who + ": his shifts' posteriors, " + Show(sum));
      shifts += paths.shifts[s].size();
    }
    // The segments and the beliefs, where decoder T ran.
    const SolverCaseSegmentsRow* segment_row = nullptr;
    for (const auto& row : kSolverCaseSegments)
      if (run.name == row.run)
        segment_row = &row;
    const SolverCaseBeliefsRow* belief_row = nullptr;
    for (const auto& row : kSolverCaseBeliefs)
      if (run.name == row.run)
        belief_row = &row;
    Expect(
        paths.ran == (segment_row != nullptr) && paths.ran == (belief_row != nullptr),
        run.name + ": whether decoder T ran");
    if (!paths.ran || !segment_row || !belief_row)
      continue;
    ++ran;
    const auto segments = Take(CutPathSegments(made.view, paths_baseline), run.name + ": the segments");
    SolverCaseDigest of_segments, of_looks, of_reads;
    for (size_t v = 0; v < segments.size(); ++v) {
      of_segments.Add(segments.id[v]);
      of_segments.Add(segments.rows[v]);
      of_segments.Add(static_cast<int64_t>(segments.contact[v] ? 1 : 0));
      of_segments.Add(segments.parent[v]);
      of_segments.Add(segments.t0[v]);
      of_segments.Add(segments.t1[v]);
      of_segments.Add(segments.parked[v]);
      of_segments.Add(segments.stay[v]);
    }
    for (const int64_t segment : segments.look_segment)
      of_looks.Add(segment);
    Expect(segments.size() == segment_row->segments, run.name + ": " + std::to_string(segments.size()) + " segments");
    Expect(of_segments.value() == segment_row->digest, run.name + ": the segments, bit for bit");
    Expect(of_looks.value() == segment_row->look_digest, run.name + ": each look's segment");
    const auto beliefs =
        Take(InferPathIdentities(paths.front, segments, paths_baseline, model.paths), run.name + ": the beliefs");
    double colour = 0.0, weighted = 0.0;
    for (const double value : beliefs.colour)
      colour += value;
    for (size_t i = 0; i < beliefs.posterior.size(); ++i)
      weighted += beliefs.posterior[i] * static_cast<double>(i % 97 + 1);
    for (const int32_t count : beliefs.reads)
      of_reads.Add(static_cast<int64_t>(count));
    Expect(Near(colour, segment_row->colour_sum), run.name + ": the segments' colours, " + Show(colour));
    Expect(beliefs.columns == belief_row->columns, run.name + ": the columns");
    Expect(of_reads.value() == belief_row->reads_digest, run.name + ": the reads counted on each segment");
    Expect(Near(weighted, belief_row->weighted), run.name + ": the posteriors, " + Show(weighted));
  }
  Expect(
      ran >= 18 && discovered == 4 && replaced == 4 && shifts > 800,
      "The runs make decoder T run, discover and replace: " + std::to_string(ran) + " ran, " +
          std::to_string(discovered) + " discovered, " + std::to_string(replaced) + " replaced, " +
          std::to_string(shifts) + " shifts");
}

// ---- What the cases are for: the measured program's own claims, as far as they are decoder T's.

std::vector<bool> Seconds(const std::vector<std::pair<double, double>>& intervals) {
  std::vector<bool> mask(1000, false);
  for (const auto& [a, b] : intervals)
    for (int64_t s = static_cast<int64_t>(RoundHalfEven(a)); s < static_cast<int64_t>(RoundHalfEven(b)); ++s)
      mask[static_cast<size_t>(s)] = true;
  return mask;
}
struct Tally {
  int64_t both = 0, wrong = 0, missed = 0;
  double F1() const {
    return 2.0 * static_cast<double>(both) / static_cast<double>(std::max<int64_t>(1, 2 * both + wrong + missed));
  }
};
struct Looked {
  SolverCaseRun run;
  const SolverCaseGame* game;
  SolverPaths paths;
  std::vector<bool> play;
  explicit Looked(const std::string& name) : run(RunOf(name)), game(&GameOf(run.game).game), paths(Solve(run)) {
    std::vector<std::pair<double, double>> stretches;
    for (const auto& stretch : game->schedule)
      stretches.emplace_back(static_cast<double>(stretch.first) / 1000.0, static_cast<double>(stretch.second) / 1000.0);
    play = Seconds(stretches);
  }
  // The play seconds a player was on, and those decoder T shows him.
  std::vector<bool> Truth(char team, int number) const {
    std::vector<std::pair<double, double>> on;
    const auto found = game->truth.find({team, number});
    if (found != game->truth.end())
      for (const auto& stay : found->second)
        on.emplace_back(static_cast<double>(stay.first) / 1000.0, static_cast<double>(stay.second) / 1000.0);
    return And(Seconds(on), play);
  }
  const std::vector<SolverPathShift>* Shifts(char team, int number) const {
    for (size_t s = 0; s < paths.skaters.size(); ++s)
      if (Name(paths.skaters[s].team) == team && paths.skaters[s].number == number)
        return &paths.shifts[s];
    return nullptr;
  }
  std::vector<bool> Shown(char team, int number) const {
    std::vector<std::pair<double, double>> on;
    if (const auto* shifts = Shifts(team, number))
      for (const auto& shift : *shifts)
        on.emplace_back(shift.start, shift.end);
    return And(Seconds(on), play);
  }
  static std::vector<bool> And(std::vector<bool> a, const std::vector<bool>& b) {
    for (size_t i = 0; i < a.size(); ++i)
      a[i] = a[i] && b[i];
    return a;
  }
  static int64_t Count(const std::vector<bool>& mask) {
    return std::count(mask.begin(), mask.end(), true);
  }
  // Seconds in `a` and in `b`; and in `a` and not in `b`.
  static int64_t In(const std::vector<bool>& a, const std::vector<bool>& b) {
    return Count(And(a, b));
  }
  static int64_t Out(const std::vector<bool>& a, const std::vector<bool>& b) {
    return Count(a) - In(a, b);
  }
  Tally Score() const {
    Tally tally;
    std::set<SolverCasePlayer> players;
    for (const auto& entry : game->truth)
      players.insert(entry.first);
    for (const auto& skater : paths.skaters)
      players.insert({Name(skater.team), skater.number});
    for (const auto& player : players) {
      const auto truth = Truth(player.first, player.second), shown = Shown(player.first, player.second);
      tally.both += In(truth, shown);
      tally.wrong += Out(shown, truth);
      tally.missed += Out(truth, shown);
    }
    return tally;
  }
};

void TheCases() {
  {
    // Two lines a team, alternating at stoppages: every skater's shifts are found.
    const Looked game("two_lines");
    const Tally tally = game.Score();
    Expect(tally.F1() > 0.97, "Two lines: the cell F1 of decoder T is " + Show(tally.F1()));
    Expect(
        game.paths.skaters.size() == 20 && game.paths.ran && game.paths.front.fitted(),
        "Twenty skaters, a colour model");
    for (const auto& shifts : game.paths.shifts)
      Expect(!shifts.empty(), "Every skater has a shift");
    Expect(
        game.paths.discovered.empty() && game.paths.replaced[0].empty() && game.paths.replaced[1].empty(),
        "Nothing is discovered in a game whose roster is right");
  }
  {
    // The same evidence gives the same answer.
    const SolverCaseRun run = RunOf("same_twice");
    const SolverPaths a = Solve(run), b = Solve(run);
    Expect(
        a.shifts == b.shifts && a.skaters == b.skaters && a.discovered == b.discovered && a.front.z == b.front.z &&
            a.replaced == b.replaced,
        "The same twice");
    Expect(!a.shifts.empty() && !a.shifts[0].empty(), "And it is an answer");
  }
  {
    // 17 is worn by both teams: colour gives each read to its team.
    const Looked game("number_on_both_teams");
    for (const char team : {'A', 'B'}) {
      const auto truth = game.Truth(team, 17), shown = game.Shown(team, 17);
      Expect(
          Looked::In(shown, truth) > 0.9 * Looked::Count(truth) &&
              Looked::Out(shown, truth) < 0.1 * Looked::Count(truth),
          std::string("Team ") + team +
              "'s 17 is shown in its own stretches: " + std::to_string(Looked::In(shown, truth)) + " of " +
              std::to_string(Looked::Count(truth)) + " s, " + std::to_string(Looked::Out(shown, truth)) + " false");
    }
  }
  {
    // A 13 leaves 23 s into the third stretch and A 21 comes on 2 s later, on the fly: decoder T puts 21's
    // start at his first tracked second and 13's end 3.5 s after it.
    const Looked game("change_on_the_fly");
    const double s0 = static_cast<double>(game.game->schedule[2].first) / 1000.0;
    const double e0 = static_cast<double>(game.game->schedule[2].second) / 1000.0;
    std::vector<double> off, on;
    for (const auto& shift : *game.Shifts('A', 13))
      if (shift.start < s0 + 23 && s0 + 23 < shift.end + 30)
        off.push_back(shift.end);
    for (const auto& shift : *game.Shifts('A', 21))
      if (s0 < shift.start && shift.start < e0)
        on.push_back(shift.start);
    Expect(!on.empty() && std::fabs(on[0] - (s0 + 25)) <= 1.0, "21 comes on at his first tracked second");
    Expect(!off.empty() && std::fabs(off[0] - (s0 + 25 + 3.5)) <= 1.0, "13 goes off 3.5 s after 21 came");
    Expect(game.Score().F1() > 0.97, "And everybody else is where he was");
  }
  {
    // The roster lists A 99, who is not there: no shift of his, and no look reads him.
    const Looked game("roster_line_nobody_wears");
    const auto* shifts = game.Shifts('A', 99);
    Expect(shifts && shifts->empty(), "A roster line nobody wears has no shift");
    Expect(OwnReadInstants(game.paths.front, SolverTeam::kA, 99).empty(), "And is never read");
    Expect(game.paths.skaters.size() == 21 && game.Score().F1() > 0.95, "The others are found");
  }
  {
    // The roster prints 75 where 21 is worn: 21 is discovered and named, 75 is taken off.
    const Looked game("number_the_roster_lacks");
    Expect(
        game.paths.discovered.size() == 1 && game.paths.discovered[0].team == SolverTeam::kA &&
            game.paths.discovered[0].number == 21,
        "21 is discovered for team A");
    Expect(game.paths.replaced[0] == std::vector<int>({75}) && game.paths.replaced[1].empty(), "75 is taken off");
    const auto truth = game.Truth('A', 21), shown = game.Shown('A', 21);
    Expect(Looked::In(shown, truth) > 0.9 * Looked::Count(truth), "21 is shown where he plays");
    Expect(!game.Shifts('A', 75), "75 is no skater any more");
    Expect(
        game.paths.skaters.back() == SolverSkater{SolverTeam::kA, 21} && game.paths.skaters.size() == 20,
        "The discovered number stands last");
    Expect(game.paths.front.identities.size() == 20, "And the front end is of the final list");
  }
  {
    // A 15's number is never read: decoder T never names him, and nobody is shown in his place.
    const Looked game("player_never_read");
    Expect(
        game.Shifts('A', 15) && game.Shifts('A', 15)->empty(),
        "A player who is never read gets no shift from decoder T");
    Expect(OwnReadInstants(game.paths.front, SolverTeam::kA, 15).empty(), "No look reads him");
    int64_t false_seconds = 0;
    for (const auto& skater : game.paths.skaters)
      if (skater.team == SolverTeam::kA && skater.number != 15)
        false_seconds += Looked::Out(game.Shown('A', skater.number), game.Truth('A', skater.number));
    Expect(false_seconds < 0.1 * Looked::Count(game.Truth('A', 15)), "His team-mates are not shown in his place");
  }
  {
    // Team A's goalie stands in his crease all game and is read 1: he is never a skater.
    const Looked game("goalie_stands");
    Expect(!game.Shifts('A', 1), "A goalie is no skater");
    bool listed = false;
    for (const auto& identity : game.paths.front.identities)
      listed = listed || (identity.goalie && identity.team == SolverTeam::kA && identity.number == 1);
    Expect(listed && game.Score().F1() > 0.95, "He is listed as goalie, and the skaters are found");
  }
  {
    // A body that stands still all game and reads 12: decoder T does not take it for the skater A 12.
    const Looked game("standing_body");
    const int64_t false_seconds = Looked::Out(game.Shown('A', 12), game.Truth('A', 12));
    Expect(
        false_seconds <= 5, "A standing body that reads 12 is not A 12: " + std::to_string(false_seconds) + " false s");
    Expect(
        Looked::In(game.Shown('A', 12), game.Truth('A', 12)) > 0.9 * Looked::Count(game.Truth('A', 12)),
        "And A 12 is shown where he plays");
  }
  {
    // A 18 is read as 13 one time in five: A 13 gets no shift in the stretches only 18 plays.
    const Looked game("misread_team_mate");
    const auto truth = game.Truth('A', 13), shown = game.Shown('A', 13);
    Expect(
        Looked::Out(shown, truth) <= 10 && Looked::In(shown, truth) > 0.9 * Looked::Count(truth),
        "A 13 is shown where he plays and not where 18 is misread");
  }
  {
    // A 7 plays in place of A 14 and B 10 in place of B 41: both are named.
    const Looked game("one_digit_number");
    for (const auto& [team, number] : {std::pair{'A', 7}, std::pair{'B', 10}}) {
      const auto truth = game.Truth(team, number), shown = game.Shown(team, number);
      Expect(
          Looked::In(shown, truth) > 0.9 * Looked::Count(truth),
          std::string(1, team) + " " + std::to_string(number) + " is named: " +
              std::to_string(Looked::In(shown, truth)) + " of " + std::to_string(Looked::Count(truth)) + " s");
    }
  }
  {
    // A burst of reads every 45 s only: most of the ice time is still found, and what is lost is missing.
    const Looked game("few_reads");
    const Tally tally = game.Score();
    Expect(tally.F1() > 0.85, "Few reads: the cell F1 of decoder T is " + Show(tally.F1()));
    Expect(
        static_cast<double>(tally.wrong) < 0.5 * static_cast<double>(tally.missed) + 200,
        "What is lost is missing, not wrong");
  }
  {
    // Both teams list the same ten numbers: no colour model is fitted, and decoder T names nobody.
    const Looked game("no_colour_labels");
    Expect(
        !game.paths.front.fitted() && game.paths.ran,
        "Without a number that tells the teams apart no colour model is fitted");
    for (const auto& shifts : game.paths.shifts)
      Expect(shifts.empty(), "And nobody is given to a team");
  }
  {
    // An empty roster, and a game without detected play: nothing, and no error.
    const Looked empty("empty_roster");
    Expect(
        empty.paths.skaters.empty() && empty.paths.shifts.empty() && !empty.paths.ran && empty.paths.discovered.empty(),
        "An empty roster: nobody");
    const Looked still("no_play");
    Expect(
        still.paths.skaters.size() == 20 && still.paths.shifts.size() == 20 && !still.paths.ran,
        "Without play decoder T does not run");
    for (const auto& shifts : still.paths.shifts)
      Expect(shifts.empty(), "And nobody has a shift");
    Expect(still.paths.front.fitted(), "The front end still tells the teams apart");
  }
  {
    // Team B has four skaters in all: they are on all game.
    const Looked game("short_bench");
    for (const int number : {31, 32, 33, 34})
      Expect(
          Looked::Count(game.Shown('B', number)) > 0.9 * Looked::Count(game.play),
          "B " + std::to_string(number) + " is on all game");
  }
  {
    // With the second reader configured, and reading nothing: the same shifts.
    const SolverPaths one = Solve(RunOf("one_reader")), both = Solve(RunOf("both_readers"));
    Expect(
        one.shifts == both.shifts && one.skaters == both.skaters, "A second reader that reads nothing changes nothing");
    Expect(one.front.reads.size() == 1 && both.front.reads.size() == 2, "Though it is in use");
  }
}

// ---- The driver: stopping, refusals, and what it does without tracks.

void TheDriver() {
  const SolverCaseRun run = RunOf("number_the_roster_lacks");
  const Solved& made = GameOf(run.game);
  const SolverRoster roster = SolverCaseRoster(run, made.game);
  // How often the solve asks whether it is stopped; and that it stops at each of those.
  int asked = 0;
  const auto whole = Take(
      SolvePaths(
          made.view,
          roster,
          FrontOf(run),
          paths_baseline,
          model,
          [&] {
            ++asked;
            return false;
          }),
      "a solve that is asked and not stopped");
  Expect(
      asked >= 6 && whole.discovered.size() == 1,
      "The solve asks whether it is stopped: " + std::to_string(asked) + " times");
  for (int stop_at = 1; stop_at <= asked; ++stop_at) {
    int count = 0;
    const auto stopped =
        SolvePaths(made.view, roster, FrontOf(run), paths_baseline, model, [&] { return ++count >= stop_at; });
    Expect(
        Refuses(stopped.status(), absl::StatusCode::kCancelled, "The solve was stopped"),
        "Stopped at question " + std::to_string(stop_at));
    Expect(count == stop_at, "And nothing is asked after the answer");
  }
  // The steps stop too.
  Expect(
      Refuses(
          CutPathSegments(made.view, paths_baseline, [] { return true; }).status(),
          absl::StatusCode::kCancelled,
          "The solve was stopped"),
      "Cutting segments stops");
  {
    const auto segments = Take(CutPathSegments(made.view, paths_baseline), "segments");
    int count = 0;
    for (const int stop_at : {1, 2}) {
      count = 0;
      Expect(
          Refuses(
              InferPathIdentities(
                  whole.front, segments, paths_baseline, model.paths, [&] { return ++count >= stop_at; })
                  .status(),
              absl::StatusCode::kCancelled,
              "The solve was stopped"),
          "Inferring stops at question " + std::to_string(stop_at));
    }
    count = 0;
    Expect(
        InferPathIdentities(whole.front, segments, paths_baseline, model.paths, [&] { return ++count >= 3; }).ok() &&
            count == 2,
        "Which asks twice");
  }
  // A long game asks while it walks the ids too: 1,100 ids of a row each.
  {
    Ice many;
    for (uint64_t id = 1; id <= 1100; ++id)
      many.Box(0, id, 200.0 * static_cast<double>(id), 0);
    int count = 0;
    Expect(
        CutPathSegments(
            many.Done(),
            paths_baseline,
            [&] {
              ++count;
              return false;
            }).ok() &&
            count == 1,
        "One sample of 1,100 ids: asked once, between the ids");
    Expect(
        Refuses(
            CutPathSegments(many.Done(), paths_baseline, [] { return true; }).status(),
            absl::StatusCode::kCancelled,
            "The solve was stopped"),
        "And stopped there");
  }

  // What the roster and the front end refuse, the driver refuses.
  SolverRoster wrong = roster;
  wrong.b.skaters.push_back(100);
  Expect(
      Refuses(
          SolvePaths(made.view, wrong, FrontOf(run), paths_baseline, model).status(),
          absl::StatusCode::kInvalidArgument,
          "The roster's team B lists 100: a number worn is 0 to 99"),
      "A roster number that is none");
  SolverFrontSettings other = FrontOf(run);
  other.rules = {"legs"};
  Expect(
      Refuses(
          SolvePaths(made.view, roster, other, paths_baseline, model).status(),
          absl::StatusCode::kFailedPrecondition,
          "The evidence has no band legs (it has band, torso)"),
      "A band the evidence does not know");

  // Discovery can be switched off and bounded.
  SolverPathsSettings settings = paths_baseline;
  settings.discover_min_looks = 0;
  auto paths = Take(SolvePaths(made.view, roster, FrontOf(run), settings, model), "no discovery");
  const auto skates = [&](int number) {
    return std::find(paths.skaters.begin(), paths.skaters.end(), SolverSkater{SolverTeam::kA, number}) !=
        paths.skaters.end();
  };
  Expect(
      paths.discovered.empty() && paths.replaced[0].empty() && paths.skaters.size() == 20 && skates(75) && !skates(21),
      "With discovery off the roster stays as it was printed");
  settings = paths_baseline;
  settings.discover_rounds = 0;
  paths = Take(SolvePaths(made.view, roster, FrontOf(run), settings, model), "no round");
  Expect(paths.discovered.empty(), "In no round nothing is discovered");
  const SolverCaseRun two = RunOf("two_numbers_lacking");
  settings.discover_rounds = 1;
  paths = Take(SolvePaths(made.view, SolverCaseRoster(two, made.game), FrontOf(two), settings, model), "one round");
  Expect(
      paths.discovered.size() == 1 && paths.discovered[0].number == 19 && paths.replaced[0] == std::vector<int>({75}),
      "In one round the number read most is discovered, and one listed number makes room");
  // A listed number is replaced only where decoder T hardly names it.
  settings = paths_baseline;
  settings.replace_max_stay_s = 500;
  paths = Take(SolvePaths(made.view, roster, FrontOf(run), settings, model), "a wide replacement");
  Expect(paths.replaced[0] == std::vector<int>({75}), "Of the numbers that could make room, the one seen least does");
  // Without tracks decoder T does not run, and the front end still does.
  Evidence bare = SolverCaseEvidence(made.game);
  bare.tracks10.clear();
  const SolverEvidence view = Take(MakeSolverEvidence(bare), "an evidence without tracks");
  paths = Take(SolvePaths(view, roster, FrontOf(run), paths_baseline, model), "no tracks");
  Expect(
      !paths.ran && paths.skaters.size() == 20 && paths.shifts.size() == 20 && paths.front.fitted(), "Without tracks");
  Evidence blind = SolverCaseEvidence(made.game);
  blind.looks.clear();
  blind.reads.clear();
  for (auto& instant : blind.instants)
    instant.looks = 0;
  const SolverEvidence unseen = Take(MakeSolverEvidence(blind), "an evidence without looks");
  paths = Take(SolvePaths(unseen, roster, FrontOf(run), paths_baseline, model), "no looks");
  Expect(!paths.ran && paths.skaters.size() == 20, "Without looks");
}

} // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "usage: solver_paths_test BASELINE.yaml\n";
    return 2;
  }
  const YAML::Node baseline = YAML::LoadFile(argv[1]);
  front_baseline = Take(ResolveSolverFrontSettings(baseline), "the baseline's front block");
  paths_baseline = Take(ResolveSolverPathsSettings(baseline), "the baseline's paths block");
  model = Take(LoadSolverModel(Take(ResolveSolverModelId(baseline), "the baseline's model")), "the model");
  TheContacts();
  TheRuns();
  TheStandingStill();
  TheLooks();
  TheChain();
  TheReadWeights();
  TheTwoReaders();
  TheColourAndTheStanding();
  TheWeakNumbers();
  TheDiscovery();
  TheStays();
  TheShifts();
  TheMeasuredSolver();
  TheCases();
  TheDriver();
  if (failures) {
    std::cerr << failures << " expectations failed\n";
    return 1;
  }
  std::cout << "solver_paths_test: all expectations hold\n";
  return 0;
}
