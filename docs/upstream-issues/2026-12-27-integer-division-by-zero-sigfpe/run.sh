#!/usr/bin/env bash
# Env: JANK (default: jank)
cd "$(dirname "$0")" || exit 1
for c in literal boxed; do
  echo "== $c"; CASE=$c "${JANK:-jank}" run repro.jank; echo "exit status $?"
done
