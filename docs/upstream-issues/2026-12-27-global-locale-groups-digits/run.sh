#!/usr/bin/env bash
# Env: JANK (default: jank). Needs the en_US.UTF-8 locale.
cd "$(dirname "$0")" || exit 1
unset LC_ALL LC_NUMERIC
for l in C.UTF-8 en_US.UTF-8; do echo "== LANG=$l"; LANG=$l "${JANK:-jank}" run repro.jank; done
