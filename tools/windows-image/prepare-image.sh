#!/bin/sh
set -eu

if [ "$#" -ne 2 ]; then
    echo "Usage: $0 INPUT.raw OUTPUT.hvsparse" >&2
    exit 2
fi

root=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
input=$1
output=$2
python3 "$root/tools/windows-image/inspect_image.py" "$input"
if [ ! -x "$root/build/hvsparse" ]; then
    echo "Missing build/hvsparse; build it with 'make build/hvsparse' first." >&2
    exit 1
fi
"$root/build/hvsparse" pack "$input" "$output"
echo "Prepared transfer image: $output"
