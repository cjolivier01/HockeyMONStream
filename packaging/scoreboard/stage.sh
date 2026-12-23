#!/bin/sh
set -eu
stage=$1
source_dir=$(dirname -- "$0")
prefix=$stage/opt/hstream
mkdir -p "$prefix/share"
mv -- "$prefix/configs/scoreboard-layouts" "$prefix/share/scoreboard-layouts"
for name in preinst postinst postrm; do
  cat "$source_dir/hook-header" "$source_dir/$name" > "$stage/DEBIAN/$name"
  chmod 0755 "$stage/DEBIAN/$name"
done
