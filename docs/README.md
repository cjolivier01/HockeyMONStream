# Documentation

- [Distributed experiment workflows](distributed-workflows.md)
- [Slurm and Dagster deployment](workflow-deployment.md)
- [IMU synchronization for GoPro and Insta360 recordings](imu-synchronization.md)

This repository can generate API documentation from the source code using Doxygen.

- Build: `bazelisk build //docs:site`
- Open: `bazel-bin/docs/site_html/html/index.html`

Notes
- Requires `doxygen` in `/usr/bin`, where a package manager installs it: the build's `PATH` is the one `tools/bazel` gives Bazel, not your shell's.
- The docs include source browsing and cross-references (who-references / referenced-by).
- CUDA sources (`.cu/.cuh`) are mapped to C++ for parsing.
