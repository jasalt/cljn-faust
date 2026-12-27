# C++ streams group digits under en_US.UTF-8, which breaks C++ libraries

Status: draft, not submitted. For https://github.com/clojurenative/clojurenative/issues
Duplicates: none found by GitHub search on 2026-12-27 (locale, std::locale, LC_NUMERIC). Related,
closed: #1095 and #1099, which set `LC_NUMERIC` for C. In `../jankyard`, `jank-utf8-locale` is a
different problem with the same call.

## Draft

`jank_init_base` sets the global C++ locale from the environment, then resets `LC_NUMERIC` with
`std::setlocale`. That covers C functions but not C++ streams, so under `LANG=en_US.UTF-8`:

```
C++ stream prints 4096 as 4,096
```

Libraries that write numbers with streams then produce wrong output. libfaust, for example, writes
`4,096` into the code it generates, and crashes.

Run `./run.sh` (set `JANK` if `jank` isn't on `PATH`). Seen with `5e6b01ef1` on x86_64 Linux.

Possible fix: keep the classic numeric facets:

```cpp
std::locale::global(std::locale(std::locale(""), std::locale::classic(), std::locale::numeric));
```

We use the same construction from our own code after startup and it works there. We haven't tried it
in `jank_init_base`. It makes the locale unnamed, so `std::locale::global` would no longer set the
C locale, and `LC_CTYPE` would then need its own `setlocale` call for UTF-8.
