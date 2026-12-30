#!/usr/bin/env bash
# Fill the per-user model cache with the pretrained assets a package ships.
#
# Native calibration models live in a content-addressed per-user cache that a
# package build only reads: the desktop builder mounts it read-only and the
# Jetson builder copies it to its build host, so neither can fetch a model the
# cache is missing.  make_deb.sh requires every asset declared redistributable
# to exist and match its digest, but those declarations are also on-demand: a
# machine that never ran the matcher has no copy, and the staging step fails
# only after a full compile.  Prefetching on the host, against the same config
# make_deb.sh verifies, reports a missing or corrupt model in seconds instead.
#
# make_deb_docker.sh prefetches for its own build.  deploy.sh prefetches once
# before it starts any build, because its builds run at the same time: a
# builder that copies the cache must not read it while another one downloads
# into it.
#
# Source this file; it defines functions and changes no shell options.  The
# caller must have TOPDIR set to the repository root.

package_model_cache_dir() {
  printf '%s' "${HSTREAM_MODEL_CACHE_DIR:-${HOME}/.hstream/models}"
}

# prefetch_package_assets LABEL
#
# LABEL names the caller in what is printed.  Fails when an asset can be
# neither found nor fetched, or does not match its digest.
prefetch_package_assets() {
  local label="$1"
  local cache
  cache="$(package_model_cache_dir)"
  if ! python3 -c "import yaml" >/dev/null 2>&1; then
    # Never turn a missing host interpreter into a build failure: make_deb.sh
    # still verifies these assets, just later and with a less direct message.
    echo "[${label}] WARNING: python3 with PyYAML is unavailable; skipping the pretrained asset prefetch." >&2
    return 0
  fi
  echo "[${label}] Prefetching package-owned pretrained assets into ${cache}..."
  "${TOPDIR}/scripts/setup_pretrained_assets.py" \
    --redistributable-only \
    --model-cache-dir="${cache}" \
    "${TOPDIR}/configs/ds_hockey_app_config.yaml"
}
