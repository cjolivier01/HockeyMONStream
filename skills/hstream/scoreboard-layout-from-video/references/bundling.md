# Bundling a layout

A layout that passed the checks of `SKILL.md` becomes an installed layout by one file, tests that
hold it, a section of the document, and a copy in the web repository. No product source, build file
or packaging script changes: `configs/BUILD.bazel` globs `scoreboard-layouts/*.json`, the package
copies the directory, and both arena lists read it.

Follow `AGENTS.md` for the rest: a sibling worktree for each repository, the build and test matrix,
the review cycle, full pull request URLs, `Companion PR:` links, no attribution.

## Native repository (this one)

1. **The file.** `configs/scoreboard-layouts/<id>.json`. The identifier is the file's name: letters,
   digits, `-` and `_`, not `custom` or `managed`. `name` inside is what both arena lists show.
   Both are the rink's: the name the scoresheet has on its RINK line, with the sheet's own word for
   one of several (`all-seasons-red`, "All Seasons Red").
   Two orders are held by tests: the desktop's `scoreboard_controls_test` expects
   `sharks-ice-fremont` right after `sharks-ice`, and the web's browser test expects
   `all-seasons-red` to be the first packaged entry. An identifier that sorts before `all-seasons`,
   or between the two Sharks Ice files, has to change those tests.
2. **`scripts/read_scoreboard_test.py`.**
   - Add the identifier to the tuple in `test_validation_and_shipped_layouts`. It asks every
     shipped layout for `home_score`, `away_score`, `game_clock` and `period`: a board that has no
     digits for one of them needs that assertion to name the exception, with the reason.
   - Add a case of its own, modelled on `test_sharks_ice_layouts_are_regular_and_read_drawn_boards`
     or `test_dublin_iceland_layout_is_regular_and_reads_drawn_boards`: the exact field set, size,
     radius and illumination; one size and one pitch for each display, with the measured numbers
     written out; the tenths format on the minutes format's boxes; penalty rows on one lattice; a
     board drawn in the file's own boxes that reads as drawn, in minutes and in the last minute;
     a digit drawn in each box the footage never lit; the board moved by a few pixels reading the
     same; whatever is particular to the board (red light, an implicit decimal, dead segments).
   - The case has to fail when a number of the file changes. Change every number of the file by one,
     one at a time, and run the case: say in the pull request how many of them fail it.
3. **`scripts/install_scoreboard_layouts_test.py`.** Add the identifier to the set of installed
   layouts it expects.
4. **`src/apps/hstream-ui/ScoreboardControlsTest.cpp`.** Add the layout's presence and label beside
   the checks for `vallco` and the Sharks Ice files.
5. **`docs/scoreboard-readings.md`.**
   - "Choose a display": the list of bundled layouts and a paragraph for this one (the game it was
     measured on, its fields, digit sizes and pitches, the radius, where to mark the corners, what
     was never seen).
   - Sentences that count the layouts ("All eight bundled layouts read final-minute tenths").
   - A section under "Checks on arena footage" like "Vallco", "Sharks Ice" and "Dublin Iceland": the
     recording, how the boards were checked by eye, a table of right, wrong and lit-and-unread
     readings for each field from Program at ten readings a second, a run at the default rate, why
     the unread ones are unread, what the footage never showed and how those boxes were checked, how
     far the board moved, and how far the layout can move.

Tests to run before the pull request (the Python ones need NumPy, OpenCV and PyAV in `python3`;
`-B` keeps their bytecode out of the checkout):

```sh
python3 -B scripts/read_scoreboard_test.py
python3 -B scripts/install_scoreboard_layouts_test.py
python3 -B scripts/scoreboard_reading_filter_test.py
bazelisk test --config=opt --cpu=k8 //src/apps/hstream-ui:scoreboard_controls_test \
  //src/apps/hstream-ui:scoreboard_layout_dialog_test //scripts:install_scoreboard_layouts_test \
  //scripts:scoreboard_reading_filter_test //src/libs/scoreboard/... //src/libs/program/...
```

`//scripts:read_scoreboard_test` and `//src/libs/scoreboard:reading_gpu_test` are tagged `manual`:
name them to run them. Under Bazel a Python test runs the system's `python3`, whatever the shell's
is (`AGENTS.md`, `tools/bazel`).

## Web repository (HockeyMONWeb)

The browser lists the same layouts from a copy the web keeps, and its contract check fails until
the copy exists. In a worktree of the web repository, with the native change committed:

```sh
python3 tools/webapp/scripts/sync_stream_contract.py --hstream-root <native worktree>          # writes
python3 tools/webapp/scripts/sync_stream_contract.py --hstream-root <native worktree> --check  # exit 0
```

The first command writes `tools/webapp/django_app/stream/scoreboard_kernel/<id>.json` and the
`native_revision` line of `native_contract.json`; nothing else should change. Run it again whenever
the native head moves. Then:

- `docs/qt-web-parity.md`: the sentence that lists the installed profiles by name.
- `tests/test_webapp_stream_scoreboard_browser.py`: the two order checks named above, if the
  identifier disturbs them.
- Run the scoreboard test files and the contract files as that repository's notes say
  (`tests/test_webapp_stream_scoreboard*.py`, `tests/test_webapp_stream_contract_build.py`,
  `tests/test_webapp_stream_qt_contract.py`).

Merge the native pull request first and the web one right after it: the web's contract names a
native commit, and a browser that lists a layout the processing host lacks ends a run with
"Missing scoreboard layout file".

## What the pull requests say

The native one: the board (what it shows, the corner outline), each display's box size and pitch,
which numerals every position was seen with and what was never seen, the tables of the checks, the
commands, the single-edit count of step 2, and what was not run. Pictures help a reader and are not
committed: a contact sheet and an `--inspect` picture, hosted outside the repository. The web one:
what the sync wrote, the check's result and the tests run.

Nobody is assigned the layout by merging it. A game selects it under **Arena layout**, or the
owner makes it a rink's default in **Manage scoreboard layouts…**; say so in the hand-over.
