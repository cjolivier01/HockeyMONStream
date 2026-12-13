# Persistent user storage

HStream stores downloaded models, prepared engines and private runtimes beneath
`$HOME/.hstream`. This directory shares the existing home of `hstream.yaml`;
changing the storage layout does not rewrite that preferences file. A shared
home exposes the same artifacts on each compute host even when `.cache` is a
separate local mount. `XDG_CACHE_HOME` does not redirect these HStream defaults.

| Directory | Contents |
| --- | --- |
| `models` | Declared ONNX assets, labels and explicitly prepared detector engines |
| `tensorrt` | Managed detector engines, runtime inference configs and recording INT8 bundles |
| `player-models` | Native player-analytics assets and engine bundles |
| `migraphx` | Compiled AMD detector programs |
| `gstva-*`, `migraphx-core-*` | Private AMD runtimes, selected against the installed SDK |
| `gstreamer-1.0` | Host-specific plugin registries |
| `gst-plugin-path`, `runtime-lib-path` | Per-launch native library staging |
| `hstream-stitch-load-<uid>-<host>` | Private copies of a game's stitching artifacts, each for the seconds one stitcher load lasts |

The last row is not persistent. An ordinary launch uses `~/.hstream` as its
runtime cache, and the stitcher loads a game on NFS, SMB or FUSE from a private
copy that it puts under the launch's runtime cache when that is on local disk
(`docs/game-storage.md`). A copy is as large as the game's stitch maps, 1.3 GB
for an uncropped 8K pair, and is removed when the load releases it. One left
by a killed process is removed by that user's next such load on the host that
is offered the directory it lies under, wherever that load puts its own copy:
an ordinary load is offered its runtime cache, `TMPDIR` and `/var/tmp`, a
managed run its runtime directory alone. The empty directory stays. A home on
a shared filesystem never holds one: the copy then goes to `TMPDIR` or
`/var/tmp`.

Native library staging includes the host identity and process ID so simultaneous
launches on different hosts cannot replace one another's files. The host
identity is the first 16 hexadecimal digits of the SHA-256 of the host's name,
and it is the `<host>` of the snapshot directory too: hosts that share a
scratch filesystem each keep their own. Managed jobs keep
their explicitly owned `HSTREAM_RUNTIME_CACHE_DIR`; they do not stage libraries in
another job's directory. The browser binds only the `models` and `player-models`
children into a private run home and passes an explicit shared TensorRT directory.
It never exposes the operator's preferences or runtime-library staging through
that private home.

Asset declarations implicitly authorize only the `models` and `player-models`
children. Sharing their parent with `hstream.yaml` does not grant a model download
permission to replace preferences or staged runtime libraries.

Explicit `HSTREAM_TENSORRT_CACHE_DIR`, `HSTREAM_RUNTIME_CACHE_DIR`, native-model
and AMD runtime overrides retain their existing precedence. The AMD compiled-model
directory remains a required value in the shared baseline; its shipped value is
`{user_home}/.hstream/migraphx`. Existing explicit `{user_cache}` overlays remain
readable.

Shared storage does not make an engine portable to every GPU or SDK. Engine
compatibility, model digests and GPU-specific cache identities still apply.
Prepared INT8 bundles retain their calibration samples and immutable provenance.

## Moving existing files

Stop preparations and playback before moving their cache. Copy the complete old
`~/.cache/hstream/` tree into `~/.hstream/`, preserve timestamps and links, and
verify file contents before removing the old copies. Preserve `hstream.yaml`
and any existing destination files. When combining host-local caches, retain
different files with the same name separately instead of overwriting them.

An old `~/.cache/hstream` symlink to `~/.hstream`, or to that host's complete
import under `~/.hstream/cache-imports/<host>`, keeps existing saved absolute
paths and older installations usable during the transition. Keeping each host's
import intact also preserves colliding files at the paths its old runtime uses.
New installations
and prepared selections use the new paths directly. Do not rewrite immutable
workflow pins or calibration manifests merely to change their path spelling.
