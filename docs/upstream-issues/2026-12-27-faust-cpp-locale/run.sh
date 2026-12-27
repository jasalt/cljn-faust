#!/usr/bin/env bash
# Env: FAUST_PREFIX, an installed Faust with libfaust.
cd "$(dirname "$0")" || exit 1
out=$(mktemp -d); trap 'rm -rf "$out"' EXIT
c++ -std=c++17 repro.cpp -I"$FAUST_PREFIX/include" -L"$FAUST_PREFIX/lib" -Wl,-rpath,"$FAUST_PREFIX/lib" -lfaust -o "$out/repro" || exit 1
for m in cpp cpp-group llvm llvm-group; do echo "== $m"; "$out/repro" $m; echo "exit status $?"; done
