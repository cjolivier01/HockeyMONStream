# Game storage

A game directory contains its recordings, intentional published outputs, and
one application-owned `_hockeymon/` directory. The storage contract is
`hockeymon-game-state-v1`. The native workflow capability is
`game-state-directory-v1`; paired web workers require it.

There is no flat-layout fallback or migration. A root `config.yaml`, old TIFFs,
or old experiment directories do not seed a new run. Configure the game again.
The application does not delete those historical files.

```text
game/
  original recordings or cam1/, cam2/, ...
  published MP4s, telemetry databases, portable archive sidecars
  shifts/                players' shift videos, sheets of shifts and grids of stills, which the inventory does not list
  _hockeymon/
    manifest.json
    .manifest.lock
    config.yaml
    rink-map.yaml
    highlights.json
    highlight-assets/
    hm_project.pto, autooptimiser_out.pto
    mapping_*.tif, panorama.tif, seam_file.png, s.png, rink_mask_*.png, panorama_crop_mask.png
    stitching_generation_id, stitching_canvas_provenance
    calibration-matches/, player-frame-inputs/, rink-mask-input/
    calibration-frame-inspection/, player-frame-inspection/
    stitching-experiments/
    .stitching-experiments-unusable-<UTC>/
    shifts/
    hstream-ui/, hstream-runtime/
    hstream-job-<run-id>.yaml
    transaction journals, locks, temporary work and publication staging
```

Existing bundle names stay intact within the private namespace. Manual matches,
selected calibration frames, experiments, configs and authoring assets are
durable work, not disposable cache. Reorganizing them does not reduce disk usage
or introduce automatic eviction.

## Path ownership

`common/GameStorage.h` exposes pure `StateDirectory(game)` and
`StatePath(game, relative)` helpers. Their game argument is always the logical
recording root. `EnsureStateDirectory` creates and validates the owned child;
it never migrates old state. A user-selected game-directory alias is supported,
but `_hockeymon` itself must not be a symlink. `EnsureStateDirectory` and
`ConfineWorkDirectory` reject a game whose own last component is `_hockeymon`,
so a caller that resolved the private directory and then passed it on cannot
create a nested copy whose locks and journals no other process reads. Only the
last component is checked: an experiment's candidate game legitimately lives
under one. A game whose own directory is named `_hockeymon` is therefore not
usable, which is the intended trade. The pure `StateDirectory`/`StatePath`
helpers are unchanged and will still build a nested path for a reader.

Normal stitching, GameConfig and HuginProject game APIs take the logical game
root. Low-level artifact-copy primitives use explicitly flat artifact
directories: `stitch_artifact_content_identity_locked`,
`validate_stitch_generation_artifact_bounds_at_directory`,
`HuginProject::ReadCanvasProvenanceAtDirectory` and temporary image-localization
helpers. Do not prefix those already-private scratch directories again.

Web request/control files live outside their private staged games and retain
their existing per-run locations. Source aliases at a staged game's root remain
available for native Auto discovery. They are explicit `input-reference` entries
and never confer ownership of their targets. Shared models and the external
output working root remain shared/external; they are not copied into every game.
If an explicitly configured working directory resolves inside the game,
`ConfineWorkDirectory` places it under `_hockeymon/work/` instead. This also
applies when an output-root plus game ID resolves back to the game itself.

## The play-tracker file a save generates

When a desktop save finds a tracker control away from its default it writes
`_hockeymon/hstream-ui/play_tracker_config_<uuid>.yaml` and names it in
`config.yaml` as `pipeline.ds-playtracker.config-file`. The same save records
under `hstream_ui` that the key is generated (`generated_runtime_keys`), the
name it wrote (`generated_runtime_values`) and what the file was made from
(`playtracker_config_base`: null for the configuration the game inherits,
otherwise the reference the game named before). The file is derived from the
settings. The next save that still finds a tracker control changed writes it
again, under a new name.

A game can name a generated file that is not there: a folder copied without
`_hockeymon/hstream-ui`, or a game saved by a release that wrote the file in
the flat layout (`hstream-ui/` beside the recordings, before that
`.hstream-ui/`), which no save writes now, where the folder no longer holds
it. A flat file that the folder still holds is read where it is, like any
file a game names. Where `config.yaml` lists the name as generated and still
records it, or records nothing for the key as older saves did, and the file
cannot be read, the settings are read with the recorded base in its place
(`hm::config::RestoreUnreadableGeneratedPlaytracker`, `common/ConfigLayers.h`):

- a null, absent or empty base: the name is dropped, and the layers below the
  game supply the file, at their own rank;
- a relative base: it is the game's reference again;
- a base that is a full path: it is used where its file exists, and dropped
  where it does not.

The desktop does this when it loads and when it saves a game. Both launch
loaders (`Configurator::load_config`, `LoadProgramLaunchConfig`) do it to the
copy of the game's settings they merge, so Play, a Stitching Experiments
worker and an exported job read the file the desktop shows. Each says one
sentence (`GeneratedPlaytrackerNotice`): the desktop in its log at load, a
launch on its error output. The web service says the same sentence in the log
of a run of a registered game.

Reading writes nothing. `config.yaml` keeps the name, its record and its base
until an explicit save, and a launch saves the game back from its own
unchanged copy. A save writes the settings as they were read: a new file under
`_hockeymon/hstream-ui` when a tracker control is still away from its default,
otherwise the base or no name at all.

Nothing else is generated. A name the settings do not list, a name put where
the generated one was, and a relative base are somebody's own references, and
a missing one still stops the launch with `NOT_FOUND`. An empty name is left
as written. The defaults file's own generated play-tracker file is not
covered: a launch does not apply the rule to the user layer.

The web service applies the rule to a registered game within what it reads,
which is the registered state and its own deployment, so four things differ
there. It leaves out a name of the flat layout whether or not the folder
still holds the file. It never uses a base that is a full path. It stages a
relative base by name, and copies a file for it only where the base is itself
a registered sidecar under `_hockeymon/hstream-ui`; a base that is a file of
the game folder is not there for its launch. And a sidecar that was in the
folder when the game was registered is registered state: removed afterwards,
it stops the run before submission until the game is registered again. The
web repository's `docs/qt-web-parity.md`, "The play-tracker file a desktop
save wrote", has the comparison.

## Stitching artifacts

A calibration publishes one generation of stitching artifacts as flat files of
`_hockeymon/`: the two Hugin projects, `left.png` and `right.png`, the six
`mapping_*.tif` files, `seam_file.png`, `panorama.tif`,
`stitching_canvas_provenance` and the `stitching_generation_id` sidecar. The
sidecar's fingerprint is a SHA-256 over the bytes of the two projects, the six
mapping files, the seam, the provenance file and a reviewed crop mask when the
game has one, whatever those bytes hold; `panorama.tif` and the two stills are
outside it.
`docs/dynamic-one-pass-stitching.md` says what each file means.

What the mapping files and the seam hold depends on who rendered them:

| File | In-process render (`PanoramaRender`) | `nona` and `enblend` |
| --- | --- | --- |
| `mapping_000N_x.tif`, `mapping_000N_y.tif` | 16-bit, Deflate-compressed strips | 16-bit, uncompressed |
| `mapping_000N.tif` | Placement tags over one 8-bit coverage sample a pixel, Deflate-compressed | Placement tags over the camera's RGBA remap |
| `seam_file.png` | 1-bit grey | 8-bit grey |
| `panorama.tif` | RGBA in the stills' depth, uncompressed strips | RGBA, LZW-compressed |

Both columns decode to the same maps, labels and placements, and every reader
here and in hm-cupano takes either: a game can hold a generation of one kind
after one of the other, and experiments, promotion and export copy the files
as they are. The exception is outside both. HockeyMON's Python blender
(`stitching.python_blender`, not its default) rebuilds a seam with `enblend`
from the camera pixels of the two `mapping_000N.tif` files when the seam is
missing, older than a mapping file, or the rebuild is forced. The left column
has coverage there, not pixels, so a seam must not be rebuilt from it; the
render writes the seam last so that the file times never ask for one
(`docs/dynamic-one-pass-stitching.md`). Nothing converts an existing
generation. A generation that an in-process render
published before this form existed has the right column's layout with an
uncompressed panorama, and `HM_STITCH_ARTIFACT_FORMAT=classic` still writes it.
The seven files the stitcher loads are 25 MB for the 16526x5418 reference
canvas in the left column and 1.3 GB in the right one.

## Stitcher load snapshots

A game on a filesystem whose metadata cannot stand in for file content (NFS,
SMB, FUSE, FAT, exFAT) is loaded from a private copy of its stitching
artifacts: the stitcher decodes the copy, the copy is hashed, and the
published files are hashed again afterwards. That copy is not game state.
`stitching/LoadSnapshotScratch` puts it on local disk, in
`hstream-stitch-load-<uid>-<host>/snapshot-XXXXXX` under the first of these
that qualifies:

1. `HSTREAM_RUNTIME_CACHE_DIR`, the launch's runtime cache: the directory a
   supervisor gave the run, or the one the desktop or the NVIDIA `hstream-cli`
   chose for the launch and exported (`select_runtime_cache_root` in
   `DeepStreamApplicationStartup.cpp`). An ordinary launch chooses `~/.hstream`
   (`docs/user-storage.md`), which qualifies when the home is on local disk.
   The AMD `hstream-cli` exports none, so it has this candidate only when its
   launcher set it.
2. `TMPDIR`, which a batch system points at storage on the node.
3. `/var/tmp`.

A managed run, one with `HSTREAM_JOB_MANAGED_RUNTIME=1`, is offered the first
alone. Every job script that `hstream-job` exports and every task the workflow
executor starts is one. Its supervisor owns that directory and removes it with
the run, so a run that is killed leaves nothing elsewhere on the host. Such a
run usually has that directory on the shared storage that holds the game,
where it does not qualify, and then keeps the copy in the game. A run the
desktop starts itself is not managed in this sense, with or without an
archive.

A candidate qualifies when it is an existing absolute directory on a local,
disk-backed filesystem that keeps timestamps to the nanosecond, its per-user
directory belongs to the user with no access for anyone else, and the snapshot
fits in half of the space that is free there. The filesystems above are left
out for the reason the game needs a copy; tmpfs and ramfs are left out because
a snapshot of a gigabyte or more would be memory the host cannot reclaim. The
timestamps matter because the copies carry their sources' modification times
and the load compares them with those of the two stills, which it reads in the
game: on scratch that rounds to whole seconds (ext3, ext4 with 128-byte
inodes) a project would look older than a still written earlier in the same
second, and a sound calibration would load as not configured.

The per-user directory is named for the host as well as the user. `<host>` is
the first 16 hexadecimal digits of the SHA-256 of the host's name, the key
that names a launch's library staging (`docs/user-storage.md`). A snapshot
counts as abandoned when its lock can be taken, and on a filesystem that
several nodes mount with locks local to each node, a node could take the lock
of a snapshot that another node is using. With the host in the name a node
looks only at directories it made itself.

When no candidate qualifies the copy is made in the game, as
`_hockeymon/hstream-control-mask-snapshot-XXXXXX`. It is made there too when a
copy on scratch fails while it is written, for instance against a quota that
free space does not show; the load says so in one line on stderr. The load's
`load-snapshot` timing record says why the copy is in the game: its detail is
`copy in the game: ` followed by what is wrong with each candidate in the
order they were tried (`/var/tmp/hstream-stitch-load-1000-<host> belongs to
another user`), by `the copy on local scratch failed`, or by `kept there by
the diagnostic switch`. A copy that a killed run left in the game is removed
by the next load of that game. That directory is also where a game on a
trusted filesystem keeps the links to its pinned files.
`HSTREAM_STITCH_LOAD_SNAPSHOT_IN_GAME=1` forces the in-game copy for
diagnosis.

The stitcher's first load after its own configure or reframe call rendered and
published the generation makes no snapshot in either place: it is handed the
renderer's images and reads no artifact content before its masks exist
(`docs/dynamic-one-pass-stitching.md`). Its verification afterwards is the one
described above, on the published files. A hash that does not match there is
not believed at once either: the stage loads the generation once more, from
the files, which is the load described here with its second reading.

The snapshot is removed when the load releases it; the empty per-user
directory stays. Each snapshot holds an exclusive `flock` on its own directory
until then, and creating one first removes every sibling whose lock can be
taken: those are snapshots of processes that died. Before a load chooses a
candidate it does the same in the per-user directory of every candidate it is
offered, so that a copy a killed process left under `/var/tmp` does not stay
there because later loads all find room under `TMPDIR`. Under a candidate it
only looks at, a load creates nothing and waits for no lock. A managed run is
offered its runtime directory alone and looks nowhere else. A load whose
snapshot is on scratch refreshes the inventory only when it removed a snapshot
that a killed load had left in the game. The per-user directory's own lock is
taken under the artifact lock, and nothing is waited for while it is held: the
siblings' locks and the new snapshot's are only tried. It is itself waited for
one second at most, after which the candidate is passed over.

Nothing on scratch is synced, recorded in a transaction or listed in
`manifest.json`. Each copy is written once into a file that was just created
and is never truncated: on ext4 a truncate to nothing followed by writes marks
the file as one being replaced, and `close()` then sends it to the disk. What
the kernel has not written by the time the snapshot is removed is dropped
unwritten (`docs/calibration-wall-time.md` has what was measured).

A load never reflinks. A copy on scratch reads each published file once; a
copy in the game reads and writes files of 64 MiB or less and hands larger
ones to `copy_file_range`, which on NFS is a copy made by the server. A
reflink of a file written moments earlier can block for seconds there, so
neither place depends on how old the artifacts are. In both places
`left.png` and `right.png` are links to the pinned files, removed once the
snapshot has been checked: the stitcher does not read them, they are not part
of the generation's identity, and the dependency check needs their timestamps
only. The load follows each link once and compares the file it reaches with
the pin. On a filesystem without symbolic links, or where a link does not
lead to its pinned file (a mount with `nosymfollow`, a network filesystem that
resolves links itself), the snapshot holds copies of the two instead. A
generation whose provenance records no source sizes gets them from the PNG
headers of the two pinned stills.

### What a load compares

The copy is checked and hashed before the stitcher decodes it, and the
published files are hashed again after the stitcher has loaded the copy. Both
hashes have to give the fingerprint that the generation's version-3 identity
records. A copy on scratch is filled by one reading of the published files
through this host's page cache, and both hashes then normally run from memory:
the first over the copy, the second over the cached pages the copy was read
from. So they prove that the bytes this host read have the recorded
fingerprint and were still the published bytes afterwards, as this host sees
them. A rewrite from another host is seen, because the client drops its cached
pages of a file whose attributes changed on the server. That was checked on
this export: a 64 MB file this host had cached was rewritten in place from
another host with its modification time put back, and the next open here
fetched all 64 MB again.

What one reading cannot show is a page that is wrong in this host's memory
alone: it would be in the copy and in both hashes. Before the copy moved to
scratch that case failed the load on a server that can clone files, because
the copy was a clone made by the server and hashed from bytes fetched from it,
and the two hashes disagreed. So a copy that does not have the fingerprint its
identity records is not believed at once. The load drops this host's cached
pages of the pinned published files (`posix_fadvise` with
`POSIX_FADV_DONTNEED`, after which a read on NFS comes from the server), makes
the copies again, and checks and hashes them again. A second copy that matches
is loaded under the generation it has: the identity file is not touched, and
one line on stderr says that the first reading was wrong. Only when the second
copy disagrees as well does the load conclude that the published files changed
without their identity and give them a new generation, as it did before, which
unbinds the rink mask and the scoreboard from the old one. Dropping pages is
advice that the kernel may decline for a page that is mapped or being written,
so this is a second reading and not a proof. It costs one more read of the
generation in that case and nothing in any other; the timing records
`load-snapshot`, `load-snapshot-check` and `load-identity` then appear twice,
the second `load-snapshot` with the detail `second copy on local scratch` or
`second copy in the game`. A generation without a version-3 identity records
no fingerprint to disagree with and is given an identity as before. A copy
kept in the game is read again in the same way; where the server makes the
copy of a large file (`copy_file_range` on NFS), that copy never passed
through this host's memory in the first place.

## Inventory

`manifest.json` is UTF-8 JSON with `schema_version: 1`,
`layout: "hockeymon-game-state-v1"`, `updated_by`, and a `files` array. Each entry
has a game-relative `path`, `kind` (`file`, `directory`, `symlink`), `role`,
`producer`, and `state: "present"`. Regular files also have `size_bytes`;
explicit publication entries may have `run_id`.

Roles distinguish `saved-state`, `cache`, `temporary`, `recovery`, `published`
and `input-reference`. Unknown internal files are conservatively classified as
saved state. The producer is the operation that first registered/observed the
entry; it is descriptive provenance, not a verified publication receipt.
Existing bundle manifests and publication receipts retain their exact hashes,
dependencies and transaction identities; the index does not rehash large files.

`RefreshManifest` inventories private descendants without following symlinks
and preserves explicitly registered root outputs and input references.
`RegisterPublished` registers an exact output path after publication.
`RegisterInput` records an explicitly imported recording/directory/alias without
claiming ownership of its target. `RegisteredInputLinkProducer` answers which
producer registered a path as such a reference, when the inventory lists it as
one and it was a symbolic link then. It reads the published inventory without
the writers' lock, which a complete document renamed into place allows, and
creates nothing; a game without private state lists nothing. Stitching
Experiments asks it about a link that leads out of the game, to tell the main
window's import from a link somebody dropped there and from a candidate's own
(`docs/stitching-experiments.md`). It says who made a name, not where the name
leads: the caller inspects the link it is about to follow. The canvas
compatibility check asks it too (`stitching/RecordedSourceNames.*`, below).
Arbitrary
root files and original recordings are never inferred to be owned from their
names. Removed entries disappear on refresh. Directory entries and child files
are both recorded; apparent file sizes are not deduplicated disk-usage totals.
`CheckManifest` runs the same scan against the same limits and publishes
nothing. It is for a caller that changes private state provisionally and has
to be able to put it back without the inventory ever having described the
provisional layout. It can list one entry directly under private state under
the name the caller is about to give it, so that what is checked is what a
refresh will find after that rename.

Writers serialize read/update/replace through `_hockeymon/.manifest.lock`,
publish an exclusive temporary file with atomic rename, and fsync the result.
The manifest itself is excluded to avoid self-referential size updates.
Abandoned `.manifest.tmp-*` files are inventoried as temporary state; the current
atomic update is created only after the scan. Inventory limits are 100,000 entries,
64 directory levels and a 32 MiB document. Refresh runs at configuration,
calibration, authoring, staging, publication and cleanup boundaries, never from
video-frame processing or browser polling. Active operations may have newer
files until their next boundary.

The index cannot authorize cleanup, establish calibration validity, or complete
a run. Existing journals, immutable bundle receipts and publication records
remain authoritative. The mutable inventory and its lock must not enter an
immutable calibration receipt. Same-filesystem publication staging stays under
the game's `_hockeymon` so atomic publication and recovery keep their filesystem
requirements.

Native archive runs require the current managed publication protocol. A runner
that exits without the completed run manifest is rejected and its work is
retained; it cannot fall back to the older game-root finalizer layout.

## Shift documents

`_hockeymon/shifts/` holds what the shift-video commands keep of a game
(`docs/shift-videos.md`). `shifts/ShiftStorage.*` owns it.

```text
_hockeymon/shifts/
  shifts-3.json             the list detected in the run of <game-id>_telemetry-3.db
  shifts--<label>-3.json    the same for a run with a label
  imported-<name>.json      a list somebody imported under that name
  corrections.json          what a person said of the game's shifts, for every list
  roster.json               the numbers each side wore, and which side is the owner's
  shifts-3.evidence         what a scan of that run read (`docs/shift-detection.md`)
  .lock                     the one lock of the directory
  work/                     where a document is written before it gets its name
  work/export-XXXXXX/       where a player's video is cut before it is published
```

A document is one JSON object that a command replaces whole: written into a
temporary under `work/`, synchronized, renamed into place, and the directory
synchronized. So a reader takes no lock and finds the document from before a
save or the one after it. A save that fails leaves the document from before,
but for one failure: the synchronization of the directory comes after the
rename, so where it fails the document from after the save stands, whole. The
save's answer says so (`shifts::SavedUnflushed` tells it from every other), the
command refreshes the inventory all the same, says that the document is saved
and which step failed, and ends as failed. A document names files by their
names in the game directory, never by a path. It has no member for a person's
name either (`docs/shift-videos.md`, "A game registered with the web
service").

Every change of a document is made under `.lock`, an exclusive `flock` on a
descriptor that is open for writing, which a lock over NFS needs. A command
writes its temporary under `work/` while it holds that lock, so a file that
stands there when a command takes the lock is what a process that died left,
and the command removes the files and links it finds there before it writes,
and a directory with its files, as an export stages them. A directory that
lies deeper is no command's and stays, with the one above it, and where that
one has the name of a document's temporary (`work/imported-a.json.tmp`) it
makes the save of that document fail until it is taken away. The directory,
the lock and `work/` are created with the first document, for their owner
alone (0700, a file 0600), as `_hockeymon` itself is. Taking the lock makes
the directory and the lock, so `correct` asks for its list and `roster` tries
its edit before they take it: refused, neither leaves anything in a game that
had no private state.

The inventory lists a document as `saved-state`, the lock as `recovery` and
what stands under `work/` as `temporary`, by the rules it has for every path;
`game_storage_test` holds the three. A command refreshes the inventory once,
after it has written, with the producer `shifts`, and outside the shift lock,
because a refresh scans all of the game's private state.

Those rules go by parts of a name, so a document's own name counts: a list
imported under a name that holds `journal`, `recovery` or `hstream-finalize-`
would be listed as `recovery`. `import` refuses such a name before it reads
anything. It keeps no words of its own: `game_storage::InventoryRole` says
what a refresh will list a path as, and `shifts::FindImportNameConflict` asks
it about the name and about its parts, to say which part it was.
`game_storage_test` holds the first to what a refresh writes, and
`shift_storage_test` the second.

A game's first shift document can be the first file of its private state. Such
a game has `_hockeymon` with the inventory and `shifts/` and no `config.yaml`,
and the desktop shows it as it shows a game without settings; `hstream_ui_test`
has the case.

A shift command takes no claim on the game. Before its first write it looks
once whether an operation owns the game (`game_operation::Inspect`) and writes
nothing where one does. While the game's admission is busy, which a save of
the game's settings makes it for a moment, it asks again for
`workflow.poll_interval_ms`. `video` looks before each player's video, and
once more when it has the shift lock; `solve` looks before it solves, and
again before it writes.

`corrections.json` and `roster.json` are saved as a list is, with one rule
more: under the lock the file is read again, and the save is refused where it
is no longer the file the edit began from (`SaveCorrections`, `SaveRoster`).
The two are the documents a person changes, through `hstream-shifts correct`
and `hstream-shifts roster`, which read, change and save under the lock; a
save writes the document's tree as it was read with the edit applied, so a
member a later build wrote stays.

### Players' videos: `<game>/shifts/`

`hstream-shifts video` publishes a player's video and its sidecar into
`<game>/shifts/`, outside `_hockeymon` (`shifts/ShiftVideos.*`,
`docs/shift-videos.md`):

```text
<game>/shifts/
  <game>-shifts-home-17-program_4k-3-v1.mp4
  <game>-shifts-home-17-program_4k-3-v1.mp4.hstream-shift-video.json
```

**The inventory does not list these files, and nothing registers them.** An
inventory update inspects every path that is registered as published and
opens each parent without following links. Registered videos would tie every
later update of the game, a run's own publication among them, to
`<game>/shifts` staying a real directory, and a directory of tens of
gigabytes is exactly what somebody moves to another disk and links back. The
inventory describes and authorizes nothing, no code reads a `published` row
of a player's video, and the sidecar beside each video is its record. So
`GameStorage.*` knows nothing of this directory, and a game whose `shifts`
was moved away is as usable as before.

A video is cut into `_hockeymon/shifts/work/export-XXXXXX/`, on the game's
filesystem, synchronized, and hard-linked into `<game>/shifts/` under a
version no entry there has, without replacing a file; the sidecar follows.
The export holds the shift lock throughout, so whatever stands under `work/`
when a command takes the lock is what a dead one left, and is removed. For
that link `<game>/shifts` has to be a directory of the game's own
filesystem: a symbolic link, a file, or a directory on another device is
refused by name. The application never replaces or removes a published
video. No name in the directory ends in `-<digits>`, which a game's next run
number is read from, and none is an archive's or an export's name
(`publication_test`, `find_obsolete_mp4s_test` and `shift_videos_test` hold
that).

`hstream-shifts sheet` writes one more kind of file there, a sheet of a
list's shifts for a spreadsheet program, which a person changes and hands to
`hstream-shifts correct --sheet` (`docs/shift-videos.md`, "Correct with a
spreadsheet"):

```text
<game>/shifts/
  <game>-sheet-shifts-3-v1.csv
  <game>-sheet-imported-<name>-v2.csv
```

A sheet is no document of the game: it is not registered, `correct --sheet`
is the one command that reads one, and it is written under a version no entry of
the directory has, without replacing a file and without the shift lock. It
is there and not beside the recordings for what it is for. The web service
pins a `.csv` that lies directly in a registered game's directory as one of
the game's results and refuses the game once that file is changed, and a
sheet is a file to change; `_hockeymon` holds what the game keeps, and a
sheet is not kept. So the command refuses to write one directly into the
game directory or anywhere under `_hockeymon`, also where `--out` names the
place. Its name ends in `-v<digits>.csv`, which is no run's number and no
name the sweep of superseded exports takes (`find_obsolete_mp4s_test`).

`hstream-shifts stills` writes a third kind of file there, a grid of
stills: one PNG of one player, a crop for each of his shifts
(`shifts/ShiftStills.*`, `docs/shift-videos.md`, "A grid of stills"):

```text
<game>/shifts/
  <game>-shifts-home-17-program_4k-3-stills-v1.png
```

The name is a player's video's with the form `stills`, which no video has,
and `.png`. A grid is written as a video is: under the shift lock, staged
as `_hockeymon/shifts/work/stills.png`, synchronized, and hard-linked into
`<game>/shifts/` under a version no entry there has, without replacing a
file; the staged file is then removed. Nothing registers it, for a video's
reason, and the command refreshes the inventory once for what it touched of
the private state. **The picture shows players, who in most games here are
children: its place is `<game>/shifts/` or the file its maker names, and it
belongs in no repository.** Under `_hockeymon` it is only staged, and has
left when it has its name: a command that is killed in between leaves
`work/stills.png`, the picture or a part of it, until the next command that
saves a list, the game's corrections or its roster, writes a player's video
or writes a grid without `--out`, each of which empties `work/` first. A file
that `--out` names is staged in that file's own directory, and is refused
under `_hockeymon`, also where `_hockeymon` is a link to a directory elsewhere.
One rule is the directory's and not the inventory's: no PNG under a game
directory may be named as a video beside it but for its ending, because a
cleaning step of the Python stitcher removes such a picture with the video's
extracted frames. A grid's own name is never one, and the command refuses a
name of a person's choosing that is (`shift_stills_test`); the sweep of
superseded exports takes no grid's name either (`find_obsolete_mp4s_test`).

## A staged game's input links and a calibration's own record

A calibration keeps a record of what its canvas was made from
(`_hockeymon/stitching_canvas_provenance`), and that record names each source
by the path of its recording in the game the calibration was made in:
relative to that game, or absolute for a recording outside it. Before a saved
canvas is loaded the record is compared with the game's configuration
(`check_stitch_algorithm_provenance_compatibility`), per source where both
hold a record for each source.

A game can hold the same recordings under other names. The web service stages
every recording of a run under an alias of its own, as a symbolic link to the
recording, and registers each link as an input reference before anything
native runs; its staged configuration and calibration claim name the sources
by those aliases. `stitch_cameras_under_recorded_names` says which configured
source is which recorded one from what is on disk, without guessing:

- the names are read only in a game that does not itself have every recorded
  name: a record whose names the game has is that game's own, and is compared
  by name. A name written in full, for a recording outside its game, is no
  entry of the game: a record that holds one is never the game's own;
- a configured source counts only when its name is a symbolic link directly
  below directories that are the game's own, the inventory lists that name as
  an input reference that was a link, and the link leads to a regular file;
- it corresponds to a recorded name when that name leads to the same file: an
  absolute name as the file itself, a relative name read in a directory above
  the recording, where it is the recording's own path or that of a link the
  first game kept to it (the main window's import);
- every relative name has to be read in the same directory, the two sources
  have to be two different recordings, and the names have to fit one way
  round only.

Each configured record is then compared with the recorded record of its own
source, by the equality the comparison already used. Records exchanged between
the two sources, one changed record, or a flip on one source are a change.
Where any of the conditions fails the comparison is by name as before, and
the canvas is regenerated: a game that has the recorded names itself, other
recordings under the staged names, a link the inventory does not list, a link
below a directory that is itself a link, a link whose recording is gone,
recordings that the recorded names lead to from two different directories
only or both ways round, two names of one file.

### What a link is read for

The links are read for which file a name is, and for nothing else. No byte of
a recording is read through them here, and the pipeline opens what it opened
before, by the playlists. The comparison authorizes nothing: it only decides
whether a saved canvas is loaded or regenerated, and a recording is admitted
where it always was. No root holds a link here: one that the inventory lists
is followed wherever it leads, and corresponds only where the calibration's
own record names that very file. A link that leads anywhere else, round in a
circle, to a directory or to nothing, a recorded name that is not a plain path
below its game (`..`, a name that is not normalized), and two sources that are
one file, by a second link or a hard link, are each no correspondence. None of
them is an error and none stops a Play: the canvas is regenerated.

A link that is changed after the comparison and before the pipeline opens its
recordings can at worst let a saved canvas be used for other footage under the
same name. That window is not new: a recording replaced in place has it, and
so has every staged game whose names already compare equal. The recordings'
frame geometry is checked against the calibration's in the same pass as this
comparison, through the playlists
(`HuginProject::CheckSavedRecordingGeometry`), and has the same window.

### What a recorded name binds, and what it does not

A recorded name binds a file. The configured source has to be that same file,
reached through a link the inventory lists; every relative name has to be read
in one directory, the same for both sources; an absolute name is that very
file, and no other of its name.

It does not bind which directory a relative name is read in. The name says
where a file is in its game, not where the game is, and a staged game holds no
trace of the game its calibration was made in. So recordings that lie under
the recorded names in one other directory correspond, exactly as a game folder
that is copied or moved keeps its calibration on the desktop
(`RecordedSourceNamesTest`: "recordings under the recorded names in one other
directory are those of a copy of the game"). What keeps another game's
recordings from being staged under a calibration is the stager's own identity
check, which stays where it is: the web service stages a calibration only into
a run of the same uploads.

Because the directory is not bound, a name is read above a recording only
where the game does not say what it is. A record whose names the game itself
has, every one an entry of the game, was made in that game, and the
comparison by name has answered for it: its names are never looked for above
a recording. The main window's import keeps a link `camN/<file>` to each
recording, and the place the recordings are in can hold the same two names
the other way round, two cards with one file name whose second camera was
imported first. Read there, each recorded name would be the other source's
file, and two records exchanged under the game's own names would pass for the
canvas's own (`ConfigureStitchingTest`: "two records exchanged under the
game's own names must regenerate the canvas"). A source imported again under
a third name while its old link is still in the game changes nothing in that:
the game still has both recorded names. Where the old link is gone, as after
the window removes a video set and adds it again, the game no longer has that
recorded name and the names are read above the recordings. That is the limit
stated above, and in the crossed layout it answers the wrong way round:
records that are unchanged regenerate the canvas, and two exchanged records
keep it. The window plans a new canvas by name before that, as below; a
configuration written by hand is what reaches it.
A staged game has names of its own and not the recorded ones. One of them
can be a recorded name too, of another recording: the web service stages a
camera folder's recordings one directory on, `cam2/` as `cam3/` and `cam3/`
as `cam4/`, and each is read through its own link (`RecordedSourceNamesTest`:
"a staged name that is another recording's recorded name is read through its
own link"). That is why the rule is not the stricter one, any name both sides
have compared by name: it would refuse that staging. And where one directory
above the recordings holds each recorded name as a link to the other's
recording, the names fit both ways round, nothing on disk says which source
is which, and nothing is answered ("names that lead to the recordings both
ways round say nothing of which is which").

Considered and not taken: holding that directory to the calibration by
evidence, so that it would have to hold this calibration's own canvas record
in its private state. A staged run would then read the private state of the
game it was staged from, a shared read it does not make today; a game whose
desktop calibration changed after a staged copy was taken would be solved
again; and two games with the same names, cameras and settings can hold
identical records, so the evidence would not be proof.

### What still compares by name

Only this comparison reads names through the links. The planner still compares
the saved camera selection with the desired one by name, and the launch check
still holds the calibration claim to the cameras it resolves by the playlists'
names. On the desktop both come first: a game whose recordings were renamed or
imported again is planned for a new canvas as before, and the pipeline is not
started on a configuration that names its sources otherwise than its claim.
Whoever stages a game under names of its own therefore restates the source
maps of the configuration and of the calibration claim under those names, as
the web service does, and leaves the canvas record as it is: the record is
bound into the generation's identity and is not the stager's to rewrite.

