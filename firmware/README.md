Patches against teamfinalmouse/xlat v1.4.0. Licensed GPL-3.0-only like the upstream project (see COPYING). See ../README.md for build steps.

## License

Everything under `firmware/` is GPL-3.0-only (`COPYING`):

- `patches/` — modifications of XLAT; XLAT © Finalmouse and contributors, modifications © 2026-2027 lubydubybubu.
- `xlat-auto/` — new source files of the `xlat-itlubs-auto` XLAT variant (copied into the XLAT tree by `xlat-auto/build.sh`, with `patches/xlat-itlubs-auto.patch`) and their host tests — © 2027 lubydubybubu. See `../docs/xlat-improved.md`.
- `h743/`, `refdev/`, `jlink/` — © 2026-2027 lubydubybubu. The H743 build pulls ST's STM32CubeH7 framework through PlatformIO at build time (not included here; ST's own terms). Exception: `h743/include/stm32h7xx_hal_conf.h` is ST's HAL configuration template, edited; it keeps ST's notice and the full BSD-3-Clause text (GPL-compatible) in its header. All third-party notices: `THIRD_PARTY.md`. `refdev/` contains no vendor code (`refdev/chip/README.md`).
