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
`hstream-stitch-load-<uid>/snapshot-XXXXXX` under the first of these that
qualifies:

1. `HSTREAM_RUNTIME_CACHE_DIR`, the launch's runtime cache: the directory a
   supervisor gave the run, or the one the desktop or the NVIDIA `hstream-cli`
   chose for the launch and exported (`select_runtime_cache_root` in
   `PipelineApp.cpp`). An ordinary launch chooses `~/.hstream`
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

When no candidate qualifies the copy is made in the game, as
`_hockeymon/hstream-control-mask-snapshot-XXXXXX`. It is made there too when a
copy on scratch fails while it is written, for instance against a quota that
free space does not show; the load says so in one line on stderr. A copy that
a killed run left in the game is removed by the next load of that game. That
directory is also where a game on a trusted filesystem keeps the links to its
pinned files. `HSTREAM_STITCH_LOAD_SNAPSHOT_IN_GAME=1` forces the in-game copy
for diagnosis.

The stitcher's first load after its own configure or reframe call rendered and
published the generation makes no snapshot in either place: it is handed the
renderer's images and reads no artifact content before its masks exist
(`docs/dynamic-one-pass-stitching.md`). Its verification afterwards is the one
described above, on the published files.

The snapshot is removed when the load releases it; the empty per-user
directory stays. Each snapshot holds an exclusive `flock` on its own directory
until then, and creating one first removes every sibling whose lock can be
taken: those are snapshots of processes that died. Nothing on scratch is
synced, journalled or listed in `manifest.json`. A load whose snapshot is on
scratch refreshes the inventory only when it removed a snapshot that a killed
load had left in the game. The per-user directory's own lock is taken under
the artifact lock, and nothing is waited for while it is held: the siblings'
locks and the new snapshot's are only tried. It is itself waited for one
second at most, after which the candidate is passed over.

A load never reflinks. A copy on scratch reads each published file once; a
copy in the game reads and writes files of 64 MiB or less and hands larger
ones to `copy_file_range`, which on NFS is a copy made by the server. A
reflink of a file written moments earlier can block for seconds there, so
neither place depends on how old the artifacts are. In both places
`left.png` and `right.png` are links to the pinned files, removed once the
snapshot has been checked: the stitcher does not read them, they are not part
of the generation's identity, and the dependency check needs their timestamps
only. A snapshot kept on a filesystem without symbolic links holds copies of
the two instead.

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
claiming ownership of its target. Arbitrary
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
