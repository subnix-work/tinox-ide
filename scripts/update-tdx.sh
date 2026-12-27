#!/usr/bin/env bash
# Takes over the text and the terminal component of the Tinox Desktop (subnix-work/tinox-tdx, directories
# text/ and terminal/) into bridge/text and bridge/terminal. They are copies, so that the IDE can be built
# offline and from a release archive. Never edit them: change them in tinox-tdx and run this again.
#   scripts/update-tdx.sh [tinox-tdx checkout] [revision]     default: ../tinox-tdx HEAD
set -euo pipefail
here=$(cd "$(dirname "$0")/.." && pwd)
source=${1:-$here/../tinox-tdx}
revision=$(git -C "$source" rev-parse --verify "${2:-HEAD}^{commit}")
fresh=$(mktemp -d)
trap 'rm -rf -- "$fresh"' EXIT
git -C "$source" archive "$revision" text terminal third_party/libvterm | tar -x -C "$fresh"
rm -rf -- "$fresh/text/tests" "$fresh/terminal/tests"
mv "$fresh/third_party/libvterm" "$fresh/terminal/libvterm"
for part in text terminal; do
    [ -f "$fresh/$part/widget.h" ] || { echo "error: $source has no $part component at $revision" >&2; exit 1; }
    printf 'https://github.com/subnix-work/tinox-tdx\n%s\n' "$revision" > "$fresh/$part/UPSTREAM"
done
for part in text terminal; do
    rm -rf -- "$here/bridge/$part"
    cp -r "$fresh/$part" "$here/bridge/$part"
done
echo "bridge/text and bridge/terminal are now tinox-tdx $revision"
