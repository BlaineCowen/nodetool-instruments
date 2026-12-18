#!/bin/bash
# Regression gate for the Physix Brass articulation layer.
# With every articulation axis at its neutral value the engine must reproduce
# the upstream engine (nodetool-ai/nodetool-instruments 7d122b6) sample for sample:
# the ensemble patch and the solo horn, trombone, clarinet and flute. The solo trumpet was
# retuned on purpose and is checked against a sampled trumpet by articulation/trumpet_timbre.py.
# Builds tools/render_brass.cpp against both engines and compares the WAVs byte for byte.
#   usage: plugins/physix/tools/brass_regress.sh [upstream-ref]
set -euo pipefail
REF=${1:-7d122b6}
ROOT=$(git -C "$(dirname "$0")" rev-parse --show-toplevel)
TMP=$(mktemp -d)
trap 'git -C "$ROOT" worktree remove --force "$TMP/base" >/dev/null 2>&1 || true; rm -rf "$TMP"' EXIT
git -C "$ROOT" worktree add --detach "$TMP/base" "$REF" >/dev/null 2>&1
cp "$ROOT/plugins/physix/tools/render_brass.cpp" "$TMP/base/plugins/physix/tools/render_brass.cpp"
clang++ -std=c++20 -O2 -DPHYSIX_BRASS_BASELINE -o "$TMP/render_base" "$TMP/base/plugins/physix/tools/render_brass.cpp"
clang++ -std=c++20 -O2 -o "$TMP/render_new" "$ROOT/plugins/physix/tools/render_brass.cpp"
status=0
for s in "$ROOT"/plugins/physix/tools/brass_scripts/regress_*.txt; do
  n=$(basename "$s" .txt)
  "$TMP/render_base" "$s" "$TMP/$n.base.wav"
  "$TMP/render_new"  "$s" "$TMP/$n.new.wav"
  if cmp -s "$TMP/$n.base.wav" "$TMP/$n.new.wav"; then echo "$n: BIT-EXACT"; else echo "$n: DIFFERS from $REF"; status=1; fi
done
exit $status
