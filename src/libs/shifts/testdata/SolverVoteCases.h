#pragma once

// What the measured shift solver, whole, made of the made-up games of SolverCases.h, and what its roster
// suggestion made of them. SolverVote.cpp and SolverSuggest.cpp are a port of a solver that was written and
// measured in Python; solver_vote_cases.py names the runs, which are solver_cases.py's and a few more that
// change the vote's settings or leave a decoder out, and the suggestion's cases; a tool beside that program
// hands them to it, and solver_vote_cases.inc is what it answered. Nothing here is by hand, and nothing is
// of a real game.

#include <cstddef>
#include <cstdint>
#include <vector>

namespace hm::shifts::testdata {

// One row of solver_vote_cases.inc is one macro call; each table here defines the row it reads and leaves
// the others empty.

struct SolverVoteCaseSettingRow {
  const char* run;
  const char* key;
  double value;
};
struct SolverVoteCaseDecodersRow {
  const char* run;
  bool lineup, paths, presence;
};
struct SolverVoteCaseRunRow {
  const char* run;
  const char* of;
  int64_t seconds;
  bool lineup, paths, presence;
  size_t skaters, shifts, candidates, unnamed;
  uint64_t unnamed_digest;
};
struct SolverVoteCaseSkaterRow {
  const char* run;
  char team;
  int number;
  bool never_read;
  size_t shifts;
  uint64_t places, rounded;
  double confidence, votes, posterior;
  size_t candidates;
  uint64_t candidate_places, candidate_rounded;
  double candidate_confidence, candidate_posterior;
};
struct SolverSuggestCaseSettingRow {
  const char* name;
  const char* key;
  double value;
};
struct SolverSuggestCaseKnownRow {
  const char* name;
  char team;
  const char* run;
};
struct SolverSuggestCaseRow {
  const char* name;
  const char* game;
  bool found;
  size_t one, other;
};
struct SolverSuggestCaseNumberRow {
  const char* name;
  int side, number;
  int64_t sightings, minutes;
};

#define SOLVER_VOTE_CASE_SETTING(...)
#define SOLVER_VOTE_CASE_DECODERS(...)
#define SOLVER_VOTE_CASE_RUN(...)
#define SOLVER_VOTE_CASE_SKATER(...)
#define SOLVER_SUGGEST_CASE_SETTING(...)
#define SOLVER_SUGGEST_CASE_KNOWN(...)
#define SOLVER_SUGGEST_CASE(...)
#define SOLVER_SUGGEST_CASE_NUMBER(...)

inline const std::vector<SolverVoteCaseSettingRow> kSolverVoteCaseSettings = {
#undef SOLVER_VOTE_CASE_SETTING
#define SOLVER_VOTE_CASE_SETTING(run, key, value) {#run, #key, value},
#include "src/libs/shifts/testdata/solver_vote_cases.inc"
#undef SOLVER_VOTE_CASE_SETTING
#define SOLVER_VOTE_CASE_SETTING(...)
};
inline const std::vector<SolverVoteCaseDecodersRow> kSolverVoteCaseDecoders = {
#undef SOLVER_VOTE_CASE_DECODERS
#define SOLVER_VOTE_CASE_DECODERS(run, lineup, paths, presence) {#run, lineup, paths, presence},
#include "src/libs/shifts/testdata/solver_vote_cases.inc"
#undef SOLVER_VOTE_CASE_DECODERS
#define SOLVER_VOTE_CASE_DECODERS(...)
};
inline const std::vector<SolverVoteCaseRunRow> kSolverVoteCaseRuns = {
#undef SOLVER_VOTE_CASE_RUN
#define SOLVER_VOTE_CASE_RUN(run, of, seconds, lineup, paths, presence, skaters, shifts, candidates, unnamed, digest) \
  {#run, #of, seconds, lineup, paths, presence, skaters, shifts, candidates, unnamed, digest},
#include "src/libs/shifts/testdata/solver_vote_cases.inc"
#undef SOLVER_VOTE_CASE_RUN
#define SOLVER_VOTE_CASE_RUN(...)
};
inline const std::vector<SolverVoteCaseSkaterRow> kSolverVoteCaseSkaters = {
#undef SOLVER_VOTE_CASE_SKATER
#define SOLVER_VOTE_CASE_SKATER( \
    run,                         \
    team,                        \
    number,                      \
    never_read,                  \
    shifts,                      \
    places,                      \
    rounded,                     \
    confidence,                  \
    votes,                       \
    posterior,                   \
    candidates,                  \
    candidate_places,            \
    candidate_rounded,           \
    candidate_confidence,        \
    candidate_posterior)         \
  {#run,                         \
   team,                         \
   number,                       \
   never_read,                   \
   shifts,                       \
   places,                       \
   rounded,                      \
   confidence,                   \
   votes,                        \
   posterior,                    \
   candidates,                   \
   candidate_places,             \
   candidate_rounded,            \
   candidate_confidence,         \
   candidate_posterior},
#include "src/libs/shifts/testdata/solver_vote_cases.inc"
#undef SOLVER_VOTE_CASE_SKATER
#define SOLVER_VOTE_CASE_SKATER(...)
};
inline const std::vector<SolverSuggestCaseSettingRow> kSolverSuggestCaseSettings = {
#undef SOLVER_SUGGEST_CASE_SETTING
#define SOLVER_SUGGEST_CASE_SETTING(name, key, value) {#name, #key, value},
#include "src/libs/shifts/testdata/solver_vote_cases.inc"
#undef SOLVER_SUGGEST_CASE_SETTING
#define SOLVER_SUGGEST_CASE_SETTING(...)
};
inline const std::vector<SolverSuggestCaseKnownRow> kSolverSuggestCaseKnown = {
#undef SOLVER_SUGGEST_CASE_KNOWN
#define SOLVER_SUGGEST_CASE_KNOWN(name, team, run) {#name, team, #run},
#include "src/libs/shifts/testdata/solver_vote_cases.inc"
#undef SOLVER_SUGGEST_CASE_KNOWN
#define SOLVER_SUGGEST_CASE_KNOWN(...)
};
inline const std::vector<SolverSuggestCaseRow> kSolverSuggestCases = {
#undef SOLVER_SUGGEST_CASE
#define SOLVER_SUGGEST_CASE(name, game, found, one, other) {#name, #game, found, one, other},
#include "src/libs/shifts/testdata/solver_vote_cases.inc"
#undef SOLVER_SUGGEST_CASE
#define SOLVER_SUGGEST_CASE(...)
};
inline const std::vector<SolverSuggestCaseNumberRow> kSolverSuggestCaseNumbers = {
#undef SOLVER_SUGGEST_CASE_NUMBER
#define SOLVER_SUGGEST_CASE_NUMBER(name, side, number, sightings, minutes) {#name, side, number, sightings, minutes},
#include "src/libs/shifts/testdata/solver_vote_cases.inc"
#undef SOLVER_SUGGEST_CASE_NUMBER
#define SOLVER_SUGGEST_CASE_NUMBER(...)
};
#undef SOLVER_VOTE_CASE_SETTING
#undef SOLVER_VOTE_CASE_DECODERS
#undef SOLVER_VOTE_CASE_RUN
#undef SOLVER_VOTE_CASE_SKATER
#undef SOLVER_SUGGEST_CASE_SETTING
#undef SOLVER_SUGGEST_CASE_KNOWN
#undef SOLVER_SUGGEST_CASE
#undef SOLVER_SUGGEST_CASE_NUMBER

} // namespace hm::shifts::testdata
