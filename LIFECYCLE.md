# Program video output lifecycle

Desktop archive runs and exported jobs use the same native publication library.
`hstream-cli` encodes and records a run manifest; the UI or `hstream-finalize`
publishes the completed outputs and removes the run's working files. Successful
encoding alone is not successful publication.

## Responsibilities

| Operation | Owner |
| --- | --- |
| Process frames, encode video/audio, drain EOS, close containers and telemetry | `hstream-cli` |
| Record exact output paths, identities, required telemetry, and pipeline outcome | CLI/configurator and recording plugin, through `src/libs/publication` |
| Keep the scoreboard readings of a run that asks for it, and write them as one file when it ends well | `hstream-cli` (`scoreboard/GameTimeline`) |
| Remux MP4 with faststart, publish telemetry and archive sidecars, resume interrupted publication, clean owned scratch | `src/libs/publication` |
| Supervise a headless CLI process and report final job status | `hstream-finalize` |
| Display publication progress and results after a desktop run | `hstream-ui` |
| Save job arguments and portable game discovery in an executable script | `hstream-job` |

## Working storage

The output root resolves from `HM_OUTPUT_WORK_DIR`, then `paths.output-root` in
configuration, then `~/hstream_output`. The per-user configuration file is
`~/.hstream/hstream.yaml`.
Exported jobs resolve the baseline, user, game and saved CLI option layers on
first admission; `HM_OUTPUT_WORK_DIR` overrides those configured roots.

Managed runs have a private directory:

```text
<output-root>/<game-id>/runs/<run-id>/
    run.yaml
    pipeline.log                 # headless runner output
    tracking_output-with-audio.hstream-managed-....mkv
    program_4k_output-with-audio.hstream-managed-....mkv
    stitched_output-with-audio.hstream-managed-....mkv
    <game-id>_telemetry-N.db
    <game-id>_scoreboard.jsonl   # a run that kept its scoreboard readings, written when it ends
    runtime/                     # CLI runtime staging/cache for this run
    playtracker-runtime/         # effective per-run tracker configuration
```

For a quick look at the newest working directory, open
`<output-root>/<game-id>/runs/latest/`. Each new admission updates this
relative symlink through a private target in the adjacent
`.hstream-run-browser/` directory. The link survives a failed run so you
can inspect its logs. Successful cleanup removes the link if it still
points to that workspace. Older retained directories remain available by
their own names. Retrying an existing run leaves the selection alone.
Existing histories gain the shortcut on their next new admission.
HStream leaves an unrelated file, directory or symlink named `latest` in place.
Processing and publication continue if the filesystem cannot update the shortcut.
For commands and recovery, use the actual run ID, manifest or receipt.

Only enabled file sinks produce videos. The normal Program sink is `ENCODE_FILE`;
`ENCODE_PROGRAM_4K_FILE` and `ENCODE_STITCHED_FILE` select the other archives.
Rendering alone does not create an archive.

Bare configured archive filenames are placed in the run directory. Explicit
paths containing a directory are retained, including relative paths resolved
from the CLI's working directory. The manifest records the actual files so
cleanup never needs a filename glob. Custom telemetry paths are also recorded.
The CLI prints each resolved video path in `HSTREAM_OUTPUT type=archive ...`.
Managed archive reservations use a separate name from legacy working archives,
so a later run cannot rename an interrupted managed output during stale recovery.

## Exported jobs and retries

Generate a job with the UI's **Save job script** action or:

```bash
hstream-job --game-dir /path/to/games/game-42
/path/to/games/game-42/hstream-job.sh
```

The generated script resolves `hstream-finalize` and `hstream-cli` from `PATH`
on the execution host. Ordinary exports save CLI arguments and the game's path
relative to the script, without a run ID or export-host output root. Move the
script with the game, or set `HM_GAME_DIR` to the execution host's games root
when copying only the script. For Slurm, submit from the script's directory
(Slurm supplies `SLURM_SUBMIT_DIR`), or set `HM_GAME_DIR` explicitly. The selected
CLI discovers its own configs and runtime libraries. The finalizer's `--new-run`
creates a fresh identity on every invocation, including after failed runs or
deleted scratch. It creates its working directories as needed. After admitting a new
encoding run, the supervisor assigns its private `runtime/` directory before
starting the CLI. Busy and completed retries create no runtime staging.
The installed launcher passes managed-job arguments through unchanged and uses
that private directory for its GStreamer registry, including when HOME is unset
or unwritable. A run the desktop starts stages there as well, but keeps its
registry with the desktop's other launches, which saves that run a scan of
every plugin (`docs/user-storage.md`). The launcher recognizes an encoding job
by its `--encode-job` argument and
an interactive or runtime-only session by the `HSTREAM_JOB_MANAGED_RUNTIME` its
script exports, so the installed package must be at least as new as the
exporter that wrote the script. An older launcher ignores the marker and
applies its ordinary rewriting: a second `-c`, which the CLI buckets into the
same stage and runs as a second pipeline, the install prefix in place of the
script's own working directory, and sources, audio options and a sink for a
session that selected none.
Explicit `--runner`, `--finalizer`, `--config` and `--working-directory`
overrides remain available for custom runtimes; their values must work on the
execution host. `HM_CONFIG_ROOT` and `HM_OUTPUT_WORK_DIR` are read there rather
than captured at export. Derived desktop telemetry directory/game arguments are
omitted; the admitted native run supplies them. Saved explicit configuration
overrides still apply. Portable scripts require a finalizer supporting `--new-run`.
Older scripts containing fixed run IDs or paths must be exported again after deployment;
installing a package does not rewrite saved scripts or Slurm's submitted copies.
The finalizer supervises `hstream-cli --encode-job`, forwards cancellation, and
requires both a successful exit and the CLI's completed manifest before
publication. The supervisor saves the observed successful exit; an `encoded`
manifest alone cannot authorize a retry after a crash or unsuccessful exit.
Managed encoding uses the configured working container, normally
MKV; final publication produces MP4.

Interactive Program sessions with telemetry capture and no video archive use
`hstream-job --interactive-publication`. The saved recipe must explicitly request
capture. The exporter passes `--telemetry-only` to the finalizer, which records
that output contract at admission. Completion requires a telemetry database and
forbids video outputs; the producer cannot clear telemetry capture. Ordinary
archive admissions still require video. Both modes retain exact file checks,
completed-database validation, runner-success fencing and retryable cleanup.
A scoreboard timeline is published with either kind of run and is neither its
video nor its telemetry: a run that produced nothing else has not completed.

Before encoding, `_hockeymon/hstream-job-<run-id>.yaml` inside the game records the
admitted working directory and its identity. Retries follow that binding even if
the configured output root changes; missing or replaced working data is an error.
The same file becomes the publication receipt, so no extra permanent file is
needed.

Repeating an ordinary exported script starts another encoding run and output
generation. It neither adopts nor removes a previous run's files. Failed or
interrupted encoding retains its files and log.

Explicit `hstream-job --run-id ID` exports and managed interactive publication
scripts retain the supervisor's fixed game paths and run identity. Repeating
those scripts resumes publication/cleanup for that exact run; a completed run is
verified without encoding again. Missing or replaced admitted working data
remains an error for explicit recovery. A fresh invocation never weakens those
receipt checks or treats incomplete encoding as complete.

Publication can also be resumed directly:

```bash
hstream-finalize --manifest /path/to/run/run.yaml
# The durable admission record/receipt can also be used:
hstream-finalize --manifest /path/to/game/_hockeymon/hstream-job-RUN-ID.yaml
```

A receipt initially records the working-directory binding, then publication
progress, destination file identities, and cleanup state. It survives removal of
the working directory. A job exits zero only after all required outputs are
published, synchronized, and its owned scratch is
removed. A cleanup failure returns failure and can be retried without encoding.

## Finalization and faststart

Finalization uses ffmpeg with stream copy, equivalent to:

```bash
ffmpeg -hide_banner -nostdin -n -progress pipe:1 -nostats \
  -i "$working_video" \
  -map 0:v:0 -map '0:a?' -map_metadata 0 \
  -c copy -movflags +faststart \
  -f mp4 "$staging_file"
```

HEVC also receives `-tag:v hvc1`. Video and audio are not re-encoded. On Linux,
the video input is passed through an inherited `/proc/self/fd/<fd>` so ffmpeg
reads the opened source file. `HSTREAM_FFMPEG` can select the executable; the
legacy `HSTREAM_UI_FFMPEG` override is also accepted.

Faststart is added during this remux, placing the MP4 index/header metadata ahead
of the media payload for progressive playback.

A telemetry snapshot is a copy made with SQLite's backup. The finalizer writes
the copy, and then checks its tables (`PRAGMA quick_check`), through
connections that take none of SQLite's file locks (the `unix-none` VFS): the
copy is the finalizer's own file until it is published, and nothing else opens
it. A lock taken on a file makes an NFS client drop the pages of that file it
holds in its file cache, and SQLite's ordinary VFS takes one to write a
database and one for every query, so the check had the file server send the
copy again, page by page as it walked the tables. The schema's identity
(`Validate`) is read last, through an ordinary connection, when nothing needs
the cached pages any more. Measured in one job on a compute host whose
workspace was on NFS, with a 488 MB copy: written without locks, the check
took 0.7 s; after a query through the ordinary VFS had then taken a lock on
that copy, 180 s; and of a copy written through the ordinary VFS, 177 s.

The finalizer prepares video, validated SQLite telemetry snapshots, archive
origin sidecars, and a copy of the run's scoreboard timeline where it kept one
(`rink.scoreboard.readings.record`). It publishes each without overwriting
existing files and synchronizes files and directories. All outputs from the run
share one positive numeric generation, for example:

```text
<game-dir>/game-42-tracking_output-with-audio-1.mp4
<game-dir>/game-42-program_4k_output-with-audio-1.mp4
<game-dir>/game-42-stitched_output-with-audio-1.mp4
<game-dir>/game-42_telemetry-1.db
<game-dir>/game-42_scoreboard-1.jsonl
<game-dir>/<video-name>.mp4.hstream-archive.json
<game-dir>/_hockeymon/hstream-job-<run-id>.yaml
```

The game root resolves from `HM_GAME_DIR`, then `paths.game-root`, then `~/Videos`.
Published videos have temporary `.hstream-pin` guards inside `_hockeymon` while the transaction is
unfinished, so archive discovery does not offer them prematurely. The receipt's
`state: complete` identifies successful publication and cleanup of the whole set.

## Why staging sometimes uses the game directory

When working storage and the game directory are on the same filesystem mount, the
finalizer stages under the working run's `publication/` directory. It publishes
using hard links, with no additional full-file copy.

When they are on different mounts, it uses one private hidden directory:

```text
<game-dir>/_hockeymon/.hstream-finalize-<run-id>/
```

ffmpeg writes its final MP4 bytes directly on the destination filesystem. This
allows atomic publication with a hard link and avoids first producing an MP4 on
working storage and then copying the whole file across filesystems. The hidden
directory belongs to one run and is removed on success. An interrupted run
retains it for retry.
Separate bind mounts also require destination staging even when they expose the
same filesystem: Linux does not allow hard links across their mount boundary.
If the kernel cannot report mount identity, destination staging is the fallback.

Cleanup briefly creates private `.hstream-cleanup-<id>` directories beside the
files being removed. It atomically moves a name there and checks its identity
before deleting it, so a replacement at the original path cannot be deleted by
mistake. These moves do not copy media. The receipt records interrupted moves;
all cleanup directories disappear on success.

## Cleanup and failure behavior

No working source is deleted until every required video, database, and sidecar
has been published and synchronized. Cleanup removes the exact recorded source
files, prepared-file links, temporary guards, owned runtime staging, and the
private run directory. Working telemetry database copies and working logs are
removed along with the videos. The small final receipt remains under `_hockeymon` in the game
directory as the run result and recovery record.

Cleanup checks file identities, including run metadata and externally configured
archive logs. Replaced files or unknown entries prevent
successful cleanup rather than being swept away. It never recursively purges the
shared game working directory. Shared model caches, game calibration, source
recordings, other runs, and persistent publication locks are not scratch.
Process diagnostics retain their separate bounded history as described in
[crash diagnostics](docs/crash-diagnostics.md).

Legacy Qt runners use a separate identity-guard protocol in `HStreamWindow`.
On NFS, source and log descriptors reopen on verified guard or durable recovery
names before their previous names are removed. A source descriptor remains
available for recovery until deletion commits. If its final `.nfs*` tombstone
temporarily prevents metadata retirement, the finalizer keeps both directory
locks, verifies that the transaction and tombstones belong to that exact source,
closes the source descriptor, then retires that transaction. A metadata failure
after this commit keeps the completed MP4 and displays a warning; it cannot
withdraw the MP4 through raw-source recovery. Unrelated files and unverified
tombstones still prevent cleanup. These legacy warnings do not count as a
managed receipt's successful cleanup or suppress requested telemetry publication.

Failures retain recoverable data. An interrupted publication may already have
some final filenames; retries verify those files and continue the same
transaction rather than allocating a second generation. A receipt marked
`published` still has cleanup to finish; only `complete` means the job succeeded.
Retries currently require the same filesystem mount identities; moving a receipt
to another machine or remounting its filesystems can fail identity verification.

Calibration preparation reservations are scratch rather than required outputs.
When calibration restarts the processing graph, the old telemetry database is
explicitly retired and only the final recording is required for publication.
Initial caps negotiation may also replace an empty telemetry database; that
replacement is refused if the previous database contains recorded samples.

## Desktop and legacy/direct runs

The UI starts managed publication only after normal CLI exit with code zero,
without a user Stop or incomplete calibration. Clicking **Stop** retains the
working archive and does not publish a completed recording. The UI uses the same
finalizer library in a background worker and prevents closing during publication.

Older runners that leave the manifest untouched retain the existing UI
publication path. A failed or malformed managed manifest cannot use this
fallback. The compatibility path finalizes videos individually and retains
working telemetry/logs and the reserved managed workspace; it does not provide
the managed job's cleanup contract.

A direct `hstream-cli` invocation without a managed run still writes under
`<output-root>/<game-id>/` and leaves its files there. `run.sh` does not add a
publication step. Direct `--encode-job` without a manifest writes MP4 in working
storage and currently does not enable faststart. Use an exported managed job for
an autonomous encode, publish, and cleanup lifecycle.

Source: [publication library](src/libs/publication/Publication.cpp),
[headless finalizer](src/apps/hstream-finalize/main.cpp),
[job exporter](src/apps/hstream-job/main.cpp),
[CLI output configuration](src/apps/hstream-cli/configurator.cpp), and
[desktop integration](src/apps/hstream-ui/HStreamWindow.cpp).

## Game-owned state

All private game state uses `_hockeymon/`; recordings and published video,
telemetry and portable archive sidecars remain at the game root.
`_hockeymon/manifest.json` inventories internal files and explicitly registered
outputs. It is an index, not publication or cleanup authority. See
[game storage](docs/game-storage.md) for the layout, inventory schema and
operation boundaries. Flat game configurations/calibration are not imported or
read; configure each game afresh. Existing files are never migrated or removed.
