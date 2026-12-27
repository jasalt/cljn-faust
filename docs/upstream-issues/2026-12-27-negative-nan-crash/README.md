# NaN with the sign bit set crashes: it is taken for a pointer

Status: draft, not submitted. For https://github.com/clojurenative/clojurenative/issues
Duplicates: none found by GitHub search on 2026-12-27 (NaN, isnan, negative NaN, sqrt). Related,
closed: #772, which introduced NaN boxing for reals.

## Draft

Boxing a NaN whose sign bit is set gives SIGSEGV when the value is used. On x86_64 this is the NaN
that invalid operations produce, so ordinary arithmetic triggers it:

| Expression | Result |
|---|---|
| `(str ##NaN)` | `NaN` |
| `(str (/ @zero @zero))`, `zero` holding `0.0` | SIGSEGV |
| `(str (- @inf @inf))`, `inf` holding `##Inf` | SIGSEGV |
| `(str (cpp/std.sqrt (cpp/double -1.0)))` | SIGSEGV |

Run `./run.sh` (set `JANK` if `jank` isn't on `PATH`). It also boxes `0x7FF8000000000000`, which
works, and `0xFFF8000000000000`, which crashes. Seen with `5e6b01ef1` on x86_64 Linux.

Likely cause, from reading `oref.hpp`: `is_tagged_small_real` tests `bits < max_real`, with
`max_real` being `0xFFF8000000000000`, exactly this NaN. It is then neither a real nor an integer,
so it is treated as a pointer.

Possible fix, not tried: replace every NaN with the positive one in `tag(f64)`. That also covers
NaNs with other payloads, which could collide with the integer and pointer tags.
