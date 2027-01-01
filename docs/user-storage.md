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
managed run its runtime directory and any private scratch the worker supplies.
The worker removes its scratch after retirement. A home on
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

## Plugin registries

A registry in `gstreamer-1.0` is a cache that GStreamer checks on every start.
It keeps an entry only while the plugin file the entry describes has the same
path, size and modification time; a file that moved or changed is scanned
again, and an entry whose file is not in the directories searched is dropped.
The file name carries the architecture, the host and the build configuration
(`registry.hstream.native-onnx-v1.<arch>.<host>.<configuration>.bin`), so a
build for another of those keeps its own file. Checkouts built with one
configuration share a file: each start scans the plugins at its own paths, and
the rest of the entries serve both. A plugin can also name what else it
depends on. `vaapi` names `DISPLAY` and `WAYLAND_DISPLAY` among others, and a
start whose display differs from the last writer's scans that one plugin
again. A plugin that failed to load is kept too, as blacklisted, for as long
as its file is unchanged, even after the library it lacked has been installed.
Deleting the registry file makes the next start scan everything again.

`hstream-cli` keeps its registry in `gstreamer-1.0` under its runtime cache. A
launcher that gives a run a private runtime cache can name another directory in
`HSTREAM_GST_REGISTRY_DIR`; the file name is still the CLI's own. The desktop
does this for the runs it manages, those that write an archive or telemetry:
their libraries are staged in the run's `runtime/` directory as before, and the
registry is the one in `gstreamer-1.0` here, which the desktop's other launches
already use. A registry inside the run starts empty, so the first process of
every such run scanned every plugin. That scan also found a plugin again that
an earlier start had blacklisted; a managed run now shares the blacklist with
the desktop's other launches, as an ordinary Play always has. A name that is
not absolute, or a directory that neither exists nor can be created, is
ignored and the launch keeps its own registry.

The registry is the one part of a managed run's launch runtime that is not
kept in the run's own directory. The run can add to it or rewrite it, and
GStreamer replaces the file by rename, as it does for every other launch.

Exported jobs, workflow stages and browser sessions name no directory. Their
registry stays in their own runtime cache, which also works when HOME is unset
or unwritable. Where that cache is new, as it is for each browser session, the
first process still scans every plugin; whatever launches them would have to
name a directory to avoid that. The AMD desktop needed no change: it selects
its registry at startup and its children, managed or not, inherit that
selection.

A source build stages its own plugins under a per-launch directory, so their
paths change with every launch and GStreamer scans those few again each time.
An installed build keeps its plugins at fixed paths, where an unchanged entry
needs no scan.

## What ONNX Runtime kept and sent

ONNX Runtime 1.30 and later hold an event client of Microsoft's, on by
default. HStream has linked 1.30.0 on x86-64 (NVIDIA and AMD builds alike) and
on ARM64/SBSA since September 17, 2026, and 1.32.0 on the Jetson since
November 14, 2026; the 1.23.2 before had no such client, and the Jetson's
1.24.0 in between was not examined. Until the change that added this section,
a program of HStream that made an ONNX session started that client with it:
the rink model that camera orientation and the ice mask use, a neural matcher
where one is selected, the scoreboard proposal and the rink landmark model,
in `hstream-cli` and its plugins, the desktop and `hstream-web-job`, and in
their tests. With the process's first session the client made
`~/.cache/Microsoft/DeveloperTools/.onnxruntime/` (under `XDG_CACHE_HOME`
instead where that is an absolute path) with `deviceid`, a random identifier
of the account on that computer, and `onnxruntime.db`, the events not sent
yet; it left `.ses` in `TMPDIR`, or in `/tmp` without one, and 1.30.0 also
left a `mat-debug-<pid>.log` there for each process, which the client does not
remove. That file is empty unless the client wrote an error into it, as when
several processes used the store at once. Nine seconds later, and again at
longer and longer intervals, it connected to
`mobile.events.data.microsoft.com` over HTTPS, through `https_proxy` where one
is set. The events of a process that ended sooner stayed in the store, and the
runtime's source says the next run sends them. HStream's programs now start no
such client. What is already on a computer can be removed by hand while no
HStream program runs: that `.onnxruntime` directory, `/tmp/.ses` and
`/tmp/mat-debug-*.log`, and the same two names under `TMPDIR` where one was
set. Another copy of ONNX Runtime on the computer, such as a Python package,
makes them again unless it is given the variable below.

What an event holds was read from the stores of probes that ran with a home
of their own and no network. Each event carries a hash of the identifier, an
identifier of the process, the operating system's release and the path the
program was started by, which under a home directory holds the account's
name. Once for a process: the CPU's model, the number of processors, the
memory, and the cost and kind of the network. For a session: the model file's
name without its directory, the graph's name, producer, opsets and whole
metadata map, the execution providers and the devices' vendor ids. Then the
number of runs and their duration by batch size, with the process's peak
memory, CPU times, page faults and context switches.

The runtime reads `ORT_DISABLE_TELEMETRY` once, when a process makes its first
environment, and for `1` (also `true`, `yes`, `on` and `y`) makes no client:
no store, no file, no thread, no connection. It does not read the variable
when the library is loaded, nor again at a session, and a value such as `0` or
`2` leaves the client on. The runtime's own `DisableTelemetryEvents()` is no
substitute: the client is made before the call can be, the store and the files
are still there, and a probe that made the call right after its environment
still asked for the collector, five times in 95 seconds.

`src/libs/onnx/` therefore writes `ORT_DISABLE_TELEMETRY=1` itself, over any
other value: when the library is loaded, and again where it makes the
process's one environment if the variable does not read `1` there. No
environment is made otherwise. In a program that links the library the load is
before `main`, so the children that program starts inherit the variable,
whichever copy of the runtime they load. The C library does not promise that a
`setenv` is safe against a `getenv` on another thread, which is why the write
is at the load and the later look writes only when a caller has changed the
variable in between. A plugin that carries the library into a program that
does not link it writes when the plugin is loaded, whatever threads that
program has by then.

The `onnxruntime` Python package makes the same client when it is imported,
and a script can load that package without naming it. In a model-preparation
environment (Python 3.14, kornia 0.8.3, mmcv 2.2.0, the PyPI `onnxruntime`
1.30.0) with the client left on, an import of `kornia` loaded it, because
kornia 0.8.3 imports it for its LightGlue ONNX module, and so did an import of
what imports kornia there: `lightglue`, and that environment's build of
`mmcv` with `mmdet`, `mmpose` and `mmaction` over it. `torchmetrics` 1.9.0
was read, not run: it imports the package where `librosa` and `requests` are
installed too, `pytorch_lightning` imports torchmetrics, and the `strhub`
modules the scripts use import pytorch_lightning. So the scripts under
`scripts/` that import `onnxruntime` or one of those packages set the variable
before their first import from outside the standard library,
`src/libs/stitching/CalibrationParityReference.py`, which imports mmdet, does
the same, and `scripts/create_player_model_export_env.sh` sets it on its two
import checks. That is a list of what was seen or read in one environment:
a package that loads the runtime and is not on it is not covered, nor is one
that loads it later, inside a call. Other projects' scripts kept in this tree,
the exporters under `utils/` and the scripts under `skills/deepstream/`, set
nothing.

`//src/libs/onnx:telemetry_test` makes a first session from memory and one
from a file, each in a process started with `ORT_DISABLE_TELEMETRY=0`, a home
and a `TMPDIR` of its own and a loopback listener named as the proxy, and
fails on anything left in either directory and on anything that asks the
listener within twelve seconds. `//scripts:onnxruntime_telemetry_test` reads
the `.py` and `.sh` files directly under `scripts/` and that one file of
`src/libs/stitching/`. It keeps the list of those packages, and fails for a
script that imports one of them and does not set the variable first. In a
shell script it goes by the line: it fails for a line, comments apart, that
names `python` and holds, after that, an import statement of one of them,
`import NAME` or `from NAME import`, and does not begin with
`ORT_DISABLE_TELEMETRY=1`. It does not look for Python text on another line
than its interpreter, for an interpreter under a name without `python`, for a
module run with `-m`, or for an import made without an import statement.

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
