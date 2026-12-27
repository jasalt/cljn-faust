# libfaust generates broken code when the global C++ locale groups digits

Status: draft, not submitted. For https://github.com/grame-cncm/faust/issues
Duplicates: none found by GitHub search on 2026-12-27 (std::locale, LC_NUMERIC, thousands separator,
setlocale, numpunct). Related, closed: #376, about `setlocale` and memory.

## Draft

If a host program sets a global C++ locale that groups digits, such as `en_US.UTF-8`, libfaust
writes numbers of 1000 and more with separators. For `process = @(3000);` the C++ backend gives

```cpp
for (int l0 = 0; l0 < 4,096; l0 = faust_wrap_add(l0, 1)) {
```

which means something else in C++ or doesn't compile. With the LLVM backend, the instance reports
-1 inputs and outputs, and the process aborts with heap corruption.

`repro.cpp` shows both. It builds its own grouping locale, so none needs to be installed. Run
`FAUST_PREFIX=/path/to/faust ./run.sh`.

Seen with 2.95.5 on x86_64 Linux. The compiler calls `setlocale(LC_ALL, "C")` in `global.cpp`, but
that doesn't change `std::locale`, which C++ streams use. We found no `imbue` or `std::locale` in
`compiler/` at commit 1044cc6.

Possible fix: imbue `std::locale::classic()` in the streams that write code and JSON. We haven't
tried it. Our workaround is to set a global locale with classic number formatting before calling
libfaust.
