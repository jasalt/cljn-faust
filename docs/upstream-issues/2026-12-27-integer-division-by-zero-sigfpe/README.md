# (/ 1 0) kills the process with SIGFPE

Status: draft, not submitted. For https://github.com/clojurenative/clojurenative/issues
Duplicates: #330 "divide by 0 is wrong" (closed 2025-06-30) reported a result of 0 for the same
expression. PR #342 proposed throwing, but was closed without being merged. #848 fixed `rem`. No
report of the SIGFPE was found by GitHub search on 2026-12-27.

## Draft

`(/ 1 0)` ends the process with SIGFPE, even inside `try`. So does `(/ @one @zero)` with atoms.
Clojure throws `ArithmeticException`, "Divide by zero".

Run `./run.sh` (set `JANK` if `jank` isn't on `PATH`). Both cases exit with status 136. Seen with
`5e6b01ef1` on x86_64 Linux.

The `div` overloads in `runtime/core/math.hpp` divide without checking for an integer zero. `rem`
and `quot` in `math.cpp` do check, and throw. Doing the same in `div` for integers should be
enough; division of reals by zero must keep giving infinity or NaN.
