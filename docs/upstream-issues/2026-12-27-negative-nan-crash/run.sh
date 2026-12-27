#!/usr/bin/env bash
# Env: JANK (default: jank)
cd "$(dirname "$0")" || exit 1
for c in reader sign-bit-clear sign-bit-set zero-by-zero inf-minus-inf sqrt; do
  CASE=$c "${JANK:-jank}" run repro.jank; echo "   $c: exit status $?"
done
