#!/bin/bash
# shots.sh <folder> [from-to]: the test cameras of cameras.txt as <folder>/<name>.png, four to a run of the viewer.
# Run it before and after a change and compare. The viewer must not be open twice (GPU memory).
here="$(cd "$(dirname "$0")" && pwd)"; out="$1"; mkdir -p "$out"; range="${2:-1-99}"
sed -n "${range%-*},${range#*-}p" "$here/cameras.txt" | grep -v '^#' > "$out/.list"
cd "$here/../.." || exit 1
split -l 4 "$out/.list" "$out/.part_"
for part in "$out"/.part_*; do
    read -r n1 c1 < "$part"; tail -n +2 "$part" | while read -r n c; do echo "$(cygpath -w "$out/$n.png")|$c,0,0"; done > "$out/.shots"
    TTPF_TIME=${TTPF_TIME:-10} timeout 115 ./LeonidaWalker.exe --world --world-tile all --capture "$(cygpath -w "$out/$n1.png")" --world-cam "$c1,0,0" \
        --shots "$(cygpath -w "$out/.shots")" --frames 200 || echo "failed: $n1 ..."
done
rm -f "$out"/.part_* "$out/.shots" "$out/.list"; ls "$out"
