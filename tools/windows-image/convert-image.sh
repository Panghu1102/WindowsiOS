#!/bin/sh
set -eu

if [ "$#" -ne 2 ]; then
    echo "Usage: $0 INPUT.vhdx|INPUT.qcow2 OUTPUT.raw" >&2
    exit 2
fi

input=$1
output=$2
if ! command -v qemu-img >/dev/null 2>&1; then
    echo "qemu-img is required for conversion; install QEMU from your OS package manager." >&2
    exit 1
fi
if [ ! -f "$input" ]; then
    echo "Input image does not exist: $input" >&2
    exit 1
fi
if [ -e "$output" ]; then
    echo "Refusing to overwrite existing output: $output" >&2
    exit 1
fi

format=$(qemu-img info --output=json "$input" | python3 -c 'import json,sys; print(json.load(sys.stdin)["format"])')
case "$format" in
    vhdx|qcow2|vpc) ;;
    *)
        echo "Unsupported input container format '$format'; expected VHDX, QCOW2, or VHD." >&2
        exit 1
        ;;
esac
qemu-img convert -p -f "$format" -O raw "$input" "$output"
if ! python3 "$(dirname "$0")/inspect_image.py" "$output"; then
    echo "Converted output failed validation; keeping it for inspection at: $output" >&2
    exit 1
fi
