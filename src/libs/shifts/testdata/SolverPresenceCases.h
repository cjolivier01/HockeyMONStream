#pragma once

// What the measured shift solver's decoder P made of the made-up games of SolverCases.h. SolverPresence.cpp
// is a port of a decoder that was written and measured in Python; solver_presence_cases.py names the runs,
// which are solver_cases.py's and a few more that change the decoder's settings or where the play begins, a
// tool beside that program hands them to it, and solver_presence_cases.inc is what it answered. Nothing here is by
// hand, and nothing is of a real game.

#include <cstddef>
#include <cstdint>
#include <vector>

namespace hm::shifts::testdata {

// One row of solver_presence_cases.inc is one macro call; each table here defines the row it reads and
// leaves the others empty.

struct SolverPresenceCaseCleanupRow {
  double gap, shortest;
};
struct SolverPresenceCaseSettingRow {
  const char* run;
  const char* key;
  double value, second;
};
struct SolverPresenceCaseFaceoffRow {
  const char* run;
  int64_t second;
};
struct SolverPresenceCaseRunRow {
  const char* run;
  const char* of;
  bool ran;
  int64_t seconds, play, active;
  size_t sightings;
  uint64_t digest;
  double colour;
};
struct SolverPresenceCaseSkaterRow {
  const char* run;
  char team;
  int number;
  size_t sightings;
  int64_t covered;
  double multiplier_on, multiplier_off, sum, weighted;
  int64_t on;
  uint64_t on_digest;
  int64_t cleaned;
  uint64_t cleaned_digest;
  double margin;
};

#define SOLVER_PRESENCE_CASE_CLEANUP(...)
#define SOLVER_PRESENCE_CASE_SETTING(...)
#define SOLVER_PRESENCE_CASE_FACEOFF(...)
#define SOLVER_PRESENCE_CASE_RUN(...)
#define SOLVER_PRESENCE_CASE_SKATER(...)

inline const std::vector<SolverPresenceCaseCleanupRow> kSolverPresenceCaseCleanups = {
#undef SOLVER_PRESENCE_CASE_CLEANUP
#define SOLVER_PRESENCE_CASE_CLEANUP(gap, shortest) {gap, shortest},
#include "src/libs/shifts/testdata/solver_presence_cases.inc"
#undef SOLVER_PRESENCE_CASE_CLEANUP
#define SOLVER_PRESENCE_CASE_CLEANUP(...)
};
inline const std::vector<SolverPresenceCaseSettingRow> kSolverPresenceCaseSettings = {
#undef SOLVER_PRESENCE_CASE_SETTING
#define SOLVER_PRESENCE_CASE_SETTING(run, key, value, second) {#run, #key, value, second},
#include "src/libs/shifts/testdata/solver_presence_cases.inc"
#undef SOLVER_PRESENCE_CASE_SETTING
#define SOLVER_PRESENCE_CASE_SETTING(...)
};
inline const std::vector<SolverPresenceCaseFaceoffRow> kSolverPresenceCaseFaceoffs = {
#undef SOLVER_PRESENCE_CASE_FACEOFF
#define SOLVER_PRESENCE_CASE_FACEOFF(run, second) {#run, second},
#include "src/libs/shifts/testdata/solver_presence_cases.inc"
#undef SOLVER_PRESENCE_CASE_FACEOFF
#define SOLVER_PRESENCE_CASE_FACEOFF(...)
};
inline const std::vector<SolverPresenceCaseRunRow> kSolverPresenceCaseRuns = {
#undef SOLVER_PRESENCE_CASE_RUN
#define SOLVER_PRESENCE_CASE_RUN(run, of, ran, seconds, play, active, sightings, digest, colour) \
  {#run, #of, ran, seconds, play, active, sightings, digest, colour},
#include "src/libs/shifts/testdata/solver_presence_cases.inc"
#undef SOLVER_PRESENCE_CASE_RUN
#define SOLVER_PRESENCE_CASE_RUN(...)
};
inline const std::vector<SolverPresenceCaseSkaterRow> kSolverPresenceCaseSkaters = {
#undef SOLVER_PRESENCE_CASE_SKATER
#define SOLVER_PRESENCE_CASE_SKATER( \
    run,                             \
    team,                            \
    number,                          \
    sightings,                       \
    covered,                         \
    on_ice,                          \
    off_ice,                         \
    sum,                             \
    weighted,                        \
    on,                              \
    on_digest,                       \
    cleaned,                         \
    cleaned_digest,                  \
    margin)                          \
  {#run,                             \
   team,                             \
   number,                           \
   sightings,                        \
   covered,                          \
   on_ice,                           \
   off_ice,                          \
   sum,                              \
   weighted,                         \
   on,                               \
   on_digest,                        \
   cleaned,                          \
   cleaned_digest,                   \
   margin},
#include "src/libs/shifts/testdata/solver_presence_cases.inc"
#undef SOLVER_PRESENCE_CASE_SKATER
#define SOLVER_PRESENCE_CASE_SKATER(...)
};
#undef SOLVER_PRESENCE_CASE_CLEANUP
#undef SOLVER_PRESENCE_CASE_SETTING
#undef SOLVER_PRESENCE_CASE_FACEOFF
#undef SOLVER_PRESENCE_CASE_RUN
#undef SOLVER_PRESENCE_CASE_SKATER

} // namespace hm::shifts::testdata
