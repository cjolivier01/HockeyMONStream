# The shift tool, for a program that starts it

`hstream-shifts` is written for a person at a terminal: its answers are sentences. A program that starts
it, such as a window or a web job, needs three things a person does not: how far a long command is, why a
command refused, and an answer it can read without parsing prose. This page is the whole of that
contract. [docs/shift-videos.md](shift-videos.md) and [docs/shift-detection.md](shift-detection.md)
describe the commands themselves.

A program that links the shift library calls the same functions the tool calls and gets the same
answers as values: the last section says which.

## What a caller may rely on, and what it may not

It may rely on:

- the exit status, by the table below;
- the lines that begin `HSTREAM_SHIFTS `, by the two grammars below;
- the two documents a command prints for a program: `list GAME --json` and
  `roster GAME --suggest --json`;
- the documents a command writes into the game, which [docs/shift-videos.md](shift-videos.md) and
  [docs/shift-detection.md](shift-detection.md) describe member by member.

It may not rely on anything else a command prints. The sentences are for a person and are reworded
without notice; they name command-line options; their number, their order and which of the two streams
one is said on can change. A caller shows them in its log and acts on none of them. In particular:

- a warning's text and the order of warnings;
- the prose of a result, such as `scanned N instants ...` or `home:17: wrote PATH: ...`;
- the line `Downloading pretrained asset: PATH`, which the asset library says on the standard output;
- a progress line's stage for what to do next. A stage this page does not list may be said by a later
  build: show it by its name.

A caller reads the game again after every command, whatever the command ended with: `video` cuts the
other players when one has nothing to cut, and a command that fails after a save has saved.

## What kind of answer: the exit status

| Class | Exit status | What it is |
| --- | --- | --- |
| `done` | 0 | the command did what it was asked, or found it done |
| `failed` | 1 | an I/O error, a damaged file, an internal error |
| `usage` | 64 | a command line the tool does not take |
| `refused` | 65 | an input refused by name |
| `missing` | 69 | something the command needs is not there |
| `try-later` | 75 | an operation owns the game, a lock is held, a document changed under the command |
| `configuration` | 78 | a baseline key is missing or malformed |
| `stopped` | 130 | the command was asked to stop |

A command that is ended by a signal it does not take has no exit status of this table.

In the library the class is `AnswerClassOf(status)` (`src/libs/shifts/ShiftRefusal.h`), and the tool's
exit status is that class's number: a program that calls the library and one that starts the tool read
one answer alike. The class follows the status's code: `NotFound` is `missing`; `InvalidArgument`,
`FailedPrecondition` and `AlreadyExists` are `refused`; `Aborted` is `try-later`; `Cancelled` is
`stopped`; every other code is `failed`. Two things go before the code:

- A fault of the baseline is `configuration` whatever its code. The settings' resolvers answer a
  missing key with `InvalidArgument`, as a refused input is answered; `ReadShiftSettings`,
  `ReadSuggestionSettings` and `ReadMadeNow` mark what they return (`ConfigurationFault`), so that a
  caller tells a configuration that cannot be used from an input a person can change. A caller that
  resolves a section itself knows by where it asked.
- The words `no-decoder` and `no-model` are `missing` whatever code the library that found them out
  answered with.

## Progress lines

On the standard output, one line each, flushed:

```
HSTREAM_SHIFTS stage=STAGE[ player=SIDE:NUMBER] done=N total=M[ seconds=S]
```

The fields stand in this order with one blank between them. `STAGE` is a small letter followed by up to
31 small letters, digits, `_` and `-`. `N`, `M` and `S` are whole numbers without a sign.
`ParseProgressLine` (`src/libs/shifts/ShiftProgress.h`) reads a line and answers nothing for any other
text, so a caller asks it of every line of the standard output and shows the others as they are.

| `stage` | Said by | `done` of `total` | When |
| --- | --- | --- | --- |
| `model` | `scan`, `detect` | bytes of the number reader's model, of the bytes its server states; `total` is 0 until the server has stated them, and where it states none | only while the model is fetched, which the first scan of a home does: at the fetch's first report, then at most once a second, and once when every byte is there, with `done` equal to `total` |
| `telemetry` | `scan`, `detect` | samples of the run | at the first step, then at most once a second, once when through |
| `scan` | `scan`, `detect` | instants, the key pictures looked at | the same |
| `solve` | `solve`, `detect` | the solver's steps, 0 to 4 of 4 | before each step and when the last is through |
| `video` | `video`, with `player=` | bytes handed to the file system | once a second, and at the last byte |
| `cut` | `cut` | bytes | the same |
| `publish` | `cut`, `video` | bytes, with `seconds=` since the step began | when the step begins, then once a second |
| `discard` | `cut`, `video` | bytes, with `seconds=` since the step began | once a second while a staged file is given up |

Nothing is said between a stage's last line and the command's end: the copy of the evidence into the
game, a save, the refresh of the game's inventory. A full bar is not a finished command; the exit
status is.

The model's fetch has a whole limit of 900 s and says a line a second, so a caller shows it as a stage
of its own. Where the model is in the home already, no `stage=model` line is said at all. A stop during
the fetch ends it within about a second and leaves no part of the model.

## Why a command refused: the line

On the standard error, directly after the sentence of the refusal:

```
HSTREAM_SHIFTS refused=WORD[ player=SIDE:NUMBER]
```

`WORD` is a small letter followed by up to 63 small letters, digits and hyphens. `ParseRefusalLine`
(`src/libs/shifts/ShiftProgress.h`) reads the line, and `ParseToolLine` reads a line of either grammar
for a caller that has the two outputs as one stream; `RefusalFromWord` (`ShiftRefusal.h`) gives the word
of a spelling this build knows.

- A command says at most one line without `player=`, and it is of the refusal that ends the command.
- `scan` and `detect` run the scan in a program of its own, `hstream-shifts-scan`; that program says
  the line, and it reaches the caller of `hstream-shifts` unchanged, on the same standard error.
- `video` names one player or several and goes on past a player it cannot cut. For each such player it
  says one line with `player=SIDE:NUMBER`: `nothing-to-cut` for a named player none of whose shifts a
  video would hold, `player-not-listed` for one the list does not hold. Where the command runs to its
  last player, its exit status is the first such finding's, 65 or 69. A refusal that ends the command
  at once, such as `no-room`, is said without a player and ends it with its own status. A team
  (`--own`, `--team`) has no such finding: a player of it with nothing to cut is one sentence and no
  refusal.
- A refusal without a word says no such line. Most refusals have none: a caller can only show them.
- A later build may say a word this page does not list. A caller that meets one shows the sentence and
  acts as for the exit status.

## Why a command refused: the words

Which refusal has a word is decided by what a caller does differently for it. "Made in" is the function
that sets the word on the status it returns; a program that calls the library reads it there with
`RefusalOf(status)`.

| Word | Exit status | Said by | Made in | What a caller does |
| --- | --- | --- | --- | --- |
| `game-start-wanted` | 65 | `scan`, `detect`; `solve --evidence` | `FindRunOrigin`, handed on by `FindGameScanSources`; `SolveClockOf` | asks at which game time the run begins, and asks again with `--game-start` |
| `scan-work-differs` | 65, or 1 where the work is damaged | `scan`, `detect` | the scan's program, where it names `--restart` | offers a scan anew, which is `--restart` and costs the whole scan |
| `no-work-directory` | 65 | `scan`, `detect` | `ChooseWorkDirectory`, `CheckNamedWorkDirectory` | asks for a directory on a local disk and asks again with `--work-dir` |
| `no-decoder` | 69 | `scan`, `detect`, `scan --can-scan` | `ArchivePictures`, `CheckScanDecoder` | offers no scan on this computer; a desktop scans, and this one solves what it scanned |
| `no-model` | 69 | `scan`, `detect` | `OpenNumberReader` | says that the number reader's model could not be fetched; the next scan tries again |
| `no-helper` | 69 | `scan`, `detect`, `scan --can-scan` | the tool, where it starts the scan's program | says that the installation lacks `hstream-shifts-scan` |
| `scan-at-work` | 75 | `scan`, `detect` | the scan's program, at its lock | waits for the other scan of the run, or shows it |
| `game-owned` | 75 | `import`, `video`, `roster`, `correct`, `sheet`, `solve`, `scan`, `detect`: a command that writes into a game | `CheckGameIsFree` | shows the owner's record and the way to the desktop's Review ownership |
| `lock-held` | 75 | `import`, `video`, `roster`, `correct`, `solve`, `scan`, `detect`, under `--no-wait` | `ShiftLock::Take` | tries again, or waits as the library waits |
| `no-evidence` | 69 | `solve`, `roster --suggest` | `FindGameEvidence` | offers a scan |
| `no-roster` | 69 | `solve`, `detect`, `roster --show`, `video --own` | `SolveToList`, `OwnTeam`; `solve`, `detect` and `roster` for a game without the file | asks for the roster, the own side first |
| `roster-numbers-clash` | 65 | `solve`, `roster --suggest` | `SolverSidesOf` | has one of the two numbers marked as not dressed or taken out, and saves no such roster |
| `nothing-to-cut` | 65 | `video` for a named player, with `player=`; `list --format times` | the tool, from the plan's `why_nothing` | says so in the player's row |
| `player-not-listed` | 69 | `video` for a named player, with `player=`; `list --player`, `correct` | `PlanPlayerVideo`, `PlanCorrection`; `list` | reads the list again: its table is of another list |
| `no-room` | 65 | `video` | `ExportPlayerVideo`, `CheckPlayerVideoExport` | asks before it cuts, with the plan's bytes and the free bytes |
| `changed-since-read` | 75 | `correct`, `roster`, where another program saved the document between the command's read and its save | `RunCorrectionStep`, `CheckNoCompetingSave`, `CheckNoCompetingRosterSave` | reads the game again and shows what changed; nothing was written |
| `too-few-looks` | 65 | `scan`, `detect` | `LookAtArchive` | hands the scan another archive of the run; with none left, says that the run cannot be scanned |
| `corrections-other-clock` | 65 | `list`, `video`, `correct`, `sheet` | `CheckSameClock` | puts the game's corrections aside: they were made for another list |
| `list-changed-since-video` | 65 | `correct` | `PlanCorrection` | cuts the review file again, or names the video the person watched |

Of `scan`: where the game has more than one archive of the run and refuses each, the word is the
first refusal's, as the exit status is; an archive that is passed over for another is no refusal. Of
`solve --evidence FILE --roster FILE --out FILE`: a roster file that is not there is `no-roster` too.
Of `changed-since-read`: a command reads and saves under the game's shift lock, so no other shift
command's save lies between; the word is for a program that writes a document without that lock, and
for the library's steps, which a window calls with the documents its table was drawn from
(`CorrectionStep::drawn_from`) and which refuse where the list or the corrections are other ones now.

A refusal is told from a failure by where its status was made, not by its code alone. The settings'
readers answer a baseline's fault with a refusal's code (above), and a document that does not read is
`InvalidArgument` or `DataLoss` by what is wrong with it. Every word in the table is set by a function
that refuses an input or a state of the game, never by a read of the settings.

## Whether this build can scan

```
hstream-shifts scan --can-scan
```

It asks the scan's program whether its build decodes an archive's pictures at all, without a game, a
baseline or a model: 23 ms on a desktop and 35 ms on the Jetson. It ends with 0 and one sentence on the
standard output where it can. Where
it cannot, it ends with 69, the sentence a scan of any archive would say here and
`HSTREAM_SHIFTS refused=no-decoder`: the Jetson's libavcodec has hardware decoders alone. Where the
scan's program is not installed beside the tool, the tool ends with 69 and `refused=no-helper`. The
switch goes alone. In the library the question is `CheckScanDecoder()` (`ShiftScan.h`), which only a
program that links the decoder can ask; a window asks the tool. A scan of an archive answers the same:
the tool's test holds the two to each other on every build.

## A run chosen by its list's name

`solve GAME` and `roster GAME --suggest` take `--shifts NAME` where `list`, `video` and `correct` take
it, beside `--run N`: `NAME` is the run's list, `shifts--frame135-8` for the evidence
`shifts--frame135-8.evidence`, whether or not the game holds that list yet. A run's own publishing
never gives two labels one number, so a name is needed only where files were renamed or copied. The
refusals are `list`'s: both options together are a usage error (64), a name that is no list's is
refused (65) in `list`'s sentence, and a name the game has no evidence of is `no-evidence` (69).

## `roster GAME --suggest --json`

One document on the standard output, and nothing else there. The command ends with 0 only when all of
it is written.

```json
{
  "version": 1,
  "evidence": "shifts-3.evidence",
  "found": true,
  "first_is": "home",
  "sides": [
    [{"number": 17, "sightings": 40, "minutes": 12}, {"number": 4, "sightings": 31, "minutes": 11}],
    [{"number": 9, "sightings": 35, "minutes": 10}]
  ],
  "texts": ["4,17", "9"],
  "numbers_read": [{"text": "17", "looks": 412}, {"text": "4", "looks": 380}, {"text": "9", "looks": 377}]
}
```

- `version` is 1. A member is added without a new version; a member that changes its meaning gets one.
- `evidence` is the evidence file's name in the game's shift directory.
- `found` is false where the evidence holds too few repeated reads of two-digit numbers for two sides
  to be told apart by their sweaters. Both sides are then empty.
- `first_is` is `home` or `away` where the roster lists that side's players and not the other's: the
  first side is then that side, and the second is the one to type. It is empty where the roster lists
  neither side or both: nothing then says which of the two is home, and a caller does not fill Home and
  Away by their order.
- `sides` has two entries always. A number has the sightings of it that count on its side and the
  different minutes of the game those begin in. A side's numbers stand by falling sightings, then by
  rising number.
- `texts` has each side as `roster GAME --set SIDE=` takes it: its numbers by rising value with commas
  between them, empty for a side without one. A goalie's number is among them as a skater's.
- `numbers_read` is each number the scan read with a confidence of `shifts.scan.summary_confidence` or
  more, most read first, with the looks that read it: what the two sides were taken from, and what they
  left out. The prose form names the forty most read.

Without `--json` the command prints what it printed before. In the library the document's value is
`ReadRosterSuggestion` (`ShiftSuggestion.h`): it reads the evidence file whole, 83 to 156 MB and about
half a second, so a window calls it on a worker.

## Whether a list is old

A detected list records what it was solved with. `list GAME` holds it to what would solve it now and
says each difference among its checks; `list GAME --json` has the answers as one member:

```json
"made_with": {"solver": "same", "settings": "other", "scanner": "same", "evidence": "not-asked"}
```

| Member | `other` means | What it costs |
| --- | --- | --- |
| `solver` | the list was solved by another version of the solver than this build's | nothing |
| `settings` | the baseline's `shifts.solver` section is not the one the list was solved with | nothing |
| `scanner` | the list's evidence was read by another version of the scan than this build runs | nothing |
| `evidence` | the evidence file in the game is not the one the list was solved from | a read of the whole evidence file, 83 to 156 MB |

Each is `same`, `other` or `unknown`. `unknown` is an answer of its own: the list does not record the
thing, as an imported list records none of the four and a list of an earlier build may lack one; for
`evidence`, also that the game holds no file of the name the list records; for `settings`, also that
this baseline's `shifts.solver` section does not resolve, under which `list` still shows a list and
`solve` ends with 78. A list that is `unknown` is not old, and nothing is said of it among the checks.
`evidence` is `not-asked` unless the command is given `--check-evidence`, which goes with the whole
list and with `--json`, and with neither `--player` nor `--review`: the comparison is never made
unasked. A list that is `other` in `solver` or `settings` is brought up to date by a solve, which is
seconds; in `scanner` or `evidence`, by a scan anew and a solve.

`made_with` is the one member `list --json` gained, after the members it had, which are as they were.

In the library: `ReadMadeNow()` and `CheckList(..., &now)` (`ShiftListAge.h`, `ShiftReview.h`) for the
first three, into `ListChecks::made_with`; `CheckListEvidence(game, list)` for the fourth, on a worker.
`ReadMadeNow` answers a baseline whose solver section does not resolve as a fault of the configuration;
`MadeNowOfBuild()` is what `list` falls back to there.

## What a program that links the library calls

| It needs | Function | Header |
| --- | --- | --- |
| an answer's class and its word | `AnswerClassOf`, `AnswerClassWord`, `RefusalOf`, `RefusalWord` | `ShiftRefusal.h` |
| the class of a command's exit status | `AnswerClassOfExitStatus` | `ShiftRefusal.h` |
| a command's lines | `ParseProgressLine`, `ParseRefusalLine`; `ParseToolLine` for a stream that holds both | `ShiftProgress.h` |
| a roster suggestion | `ReadSuggestionSettings`, `ReadRosterSuggestion`, `RosterSuggestionOf` | `ShiftSuggestion.h` |
| whether a list is old | `ReadMadeNow`, `MadeNowOfBuild`, `CheckList`, `MadeWithOf`, `CheckListEvidence` | `ShiftListAge.h`, `ShiftReview.h` |
| the candidates a person answered | `AnsweredCandidates` beside `OpenCandidates` | `ShiftReview.h` |
| why a plan holds nothing to cut | `PlayerVideoPlan::why_nothing` beside the sentence `nothing` | `ShiftVideos.h` |
| the model's fetch | `OpenNumberReader(..., fetched)`; its lines through `StageTeller` | `NumberReader.h`, `ShiftProgress.h` |

A candidate is what exactly one of the solver's decoders shows. Its number, `c3`, is its place among the
player's candidates in the list, and no statement moves it: not an answer, not an undo, not a redo. So
a table shows an answered candidate under the number it had, with the answer (`confirmed`, `dropped`,
`given` and to whom) and the action that answered it, and a wrong "no" is taken back by a `--confirm`
of the same number. A candidate that is neither open nor answered lies in a shift the list itself
holds.
