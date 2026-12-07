# grbl/ — upstream submodule (DO NOT EDIT)

`grbl/` is a **git submodule** of the unmodified upstream library. It was
initially vendored in-tree (commit `fadcbbf`, 2026-12-06) and converted to a
submodule on 2026-12-07 so it is structurally obvious that this code is not
ours and must not be patched here.

- **Upstream:** https://github.com/gnea/grbl
- **Pinned commit:** `bfb67f0c7963fe3ce4aaf8a97f9009ea5a8db36e`
  ("Update README.md"; describe `v1.1h.20190825-3-gbfb67f0` — the repo's HEAD)
- **Version:** GRBL 1.1h (build 20190830)
- **License:** GPLv3 (see `grbl/COPYING`)
- **Layout note:** upstream keeps the library in its own `grbl/` subdirectory,
  so this build consumes `grbl/grbl/*.c|h` (include path `-Igrbl/grbl`).

## Unmodified verification (2026-12-07)

The in-tree copy was diffed against a fresh `gnea/grbl` clone at `bfb67f0`
before conversion: **all 39 `*.c`/`*.h` files byte-identical**. The only
deltas were intentional: `examples/` excluded from the copy, `COPYING` taken
from the repo root, and this provenance file (now outside the submodule).

Re-verify any time (status must show `bfb67f0…` with no `+`/`-` prefix, and
the submodule checkout must be pristine):

```sh
git submodule update --init
git submodule status
git -C grbl status --short        # empty = pristine checkout
```

## NO-EDIT policy (decision D-2)

`grbl/` is an **unmodified library**. The MCU-shaped port surface —
`main.c`, `serial.c`, `stepper.c`, `eeprom.c`, `cpu_map.h`, `config.h` — is
**replaced by our code outside this directory** (`hal/`, `drivers/`,
`features/`), not patched here. The build compiles our replacements and
excludes the vendored AVR-specific originals; `cpu_map.h` / `config.h` are
shadowed via include-path order (`-Ihal/gd32f103/avr_compat` first).
Rationale: keep upstream pristine for provenance + re-verification
(spec `12` §7).