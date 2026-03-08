#!/bin/bash
# Convert SVG text elements to paths using headless Inkscape,
# then strip Inkscape/Sodipodi metadata for a clean output.
#
# Usage: scripts/convert-svg.sh res/src/Panel.svg res/Panel.svg

set -euo pipefail

INPUT="$1"
OUTPUT="$2"
TMPFILE=$(mktemp /tmp/svg-convert-XXXXXX.svg)

# Convert text to paths
inkscape --batch-process \
    --actions="select-all;object-to-path;export-filename:${TMPFILE};export-type:svg;export-do" \
    "$INPUT" 2>/dev/null

# Strip Inkscape/Sodipodi metadata and clean up
sed -E \
    -e 's/ xmlns:inkscape="[^"]*"//g' \
    -e 's/ xmlns:sodipodi="[^"]*"//g' \
    -e 's/ xmlns:svg="[^"]*"//g' \
    -e 's/ inkscape:[a-zA-Z-]+="[^"]*"//g' \
    -e 's/ sodipodi:[a-zA-Z-]+="[^"]*"//g' \
    -e '/<sodipodi:namedview/,/\/>/d' \
    -e '/<defs/,/\/>/d' \
    -e 's/ version="[^"]*"//g' \
    -e 's/ standalone="no"//' \
    -e '/^[[:space:]]*$/d' \
    "$TMPFILE" > "$OUTPUT"

rm -f "$TMPFILE"
echo "Converted: $INPUT -> $OUTPUT"
