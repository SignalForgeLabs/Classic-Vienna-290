#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

if [ -d "$REPO_ROOT/assets" ]; then
    ASSETS_DIR="$REPO_ROOT/assets"
elif [ -d "$REPO_ROOT/Assets" ]; then
    ASSETS_DIR="$REPO_ROOT/Assets"
else
    echo "ERROR: Neither assets/ nor Assets/ directory found in $REPO_ROOT" >&2
    exit 1
fi

SVG_NAME="Classic 290.svg"
SLUG="classic_290"
SVG_PATH="${ASSETS_DIR}/${SVG_NAME}"

if [ ! -f "$SVG_PATH" ]; then
    echo "ERROR: Source SVG not found at \"$SVG_PATH\"" >&2
    exit 1
fi

PNG_DIR="${ASSETS_DIR}/icons/exported/png"
ICO_DIR="${ASSETS_DIR}/icons/exported/ico"
mkdir -p "$PNG_DIR" "$ICO_DIR"

export_png() {
    local size="$1"
    local out_path="$2"

    if command -v rsvg-convert >/dev/null 2>&1; then
        rsvg-convert -w "$size" -h "$size" "$SVG_PATH" -o "$out_path"
    elif command -v inkscape >/dev/null 2>&1; then
        inkscape "$SVG_PATH" --export-type=png --export-filename="$out_path" -w "$size" -h "$size"
    else
        echo "ERROR: Neither inkscape nor rsvg-convert is installed." >&2
        exit 1
    fi
}

echo "Exporting PNG icons from \"$SVG_PATH\"..."
export_png 1024 "${PNG_DIR}/${SLUG}_1024.png"
export_png 512  "${PNG_DIR}/${SLUG}_512.png"
export_png 128  "${PNG_DIR}/${SLUG}_128.png"

ICO_OUT="${ICO_DIR}/${SLUG}.ico"
echo "Exporting multi-resolution Windows ICO to \"$ICO_OUT\"..."
if command -v magick >/dev/null 2>&1; then
    magick "${PNG_DIR}/${SLUG}_1024.png" -define icon:auto-resize=256,128,64,48,32,16 "$ICO_OUT"
elif command -v convert >/dev/null 2>&1; then
    convert "${PNG_DIR}/${SLUG}_1024.png" -define icon:auto-resize=256,128,64,48,32,16 "$ICO_OUT"
else
    echo "ERROR: Neither ImageMagick 'magick' nor 'convert' is installed." >&2
    exit 1
fi

echo "Done! Exported icon assets:"
ls -lh "${PNG_DIR}/${SLUG}_1024.png" "${PNG_DIR}/${SLUG}_512.png" "${PNG_DIR}/${SLUG}_128.png" "$ICO_OUT"
