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
| `jetson-release-build` | Shared repository downloads and per-builder Bazel state for Jetson packages |

Native library staging includes the host identity and process ID so simultaneous
launches on different hosts cannot replace one another's files. Managed jobs keep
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

For `jetson-release-build`, only `repository/` needs copying. Bazel output
trees contain absolute links. The Jetson packager starts a fresh build tree
when the build host or the physical cache path changes, then reuses it for
subsequent releases.

An old `~/.cache/hstream` symlink to `~/.hstream`, or to that host's complete
import under `~/.hstream/cache-imports/<host>`, keeps existing saved absolute
paths and older installations usable during the transition. Keeping each host's
import intact also preserves colliding files at the paths its old runtime uses.
New installations
and prepared selections use the new paths directly. Do not rewrite immutable
workflow pins or calibration manifests merely to change their path spelling.
