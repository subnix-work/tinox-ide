#!/usr/bin/env bash
# Takes over the text component of the Tinox Desktop (subnix-work/tinox-tdx, directory text/) into
# bridge/text. It is a copy, so that the IDE can be built offline and from a release archive.
# Never edit the copy: change it in tinox-tdx and run this again.
#   scripts/update-text.sh [tinox-tdx checkout] [revision]     default: ../tinox-tdx HEAD
set -euo pipefail
here=$(cd "$(dirname "$0")/.." && pwd)
source=${1:-$here/../tinox-tdx}
revision=$(git -C "$source" rev-parse --verify "${2:-HEAD}^{commit}")
target=$here/bridge/text
fresh=$(mktemp -d)
trap 'rm -rf -- "$fresh"' EXIT
git -C "$source" archive "$revision" text | tar -x -C "$fresh"
rm -rf -- "$fresh/text/tests"
[ -f "$fresh/text/widget.h" ] || { echo "error: $source has no text component at $revision" >&2; exit 1; }
printf 'https://github.com/subnix-work/tinox-tdx\n%s\n' "$revision" > "$fresh/text/UPSTREAM"
rm -rf -- "$target"
cp -r "$fresh/text" "$target"
echo "bridge/text is now tinox-tdx $revision"
