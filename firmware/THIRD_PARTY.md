# Third-party notices (firmware/)

`firmware/` is GPL-3.0-only (`COPYING`). The files below contain third-party code and keep
their own notices; their licenses are GPL-compatible and apply in addition to the GPL.

## STMicroelectronics STM32CubeH7 HAL — BSD-3-Clause

| File | Origin | Changes |
|---|---|---|
| `h743/include/stm32h7xx_hal_conf.h` | STM32CubeH7 `Drivers/STM32H7xx_HAL_Driver/Inc/stm32h7xx_hal_conf_template.h` (github.com/STMicroelectronics/stm32h7xx-hal-driver) | HAL module selection only (unused modules commented out); ST's file header kept, license text added to it |

License text (the `LICENSE.md` of the HAL driver component, reproduced in full):

```
Copyright 2017 STMicroelectronics.
All rights reserved.

Redistribution and use in source and binary forms, with or without modification,
are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice, this
list of conditions and the following disclaimer.

2. Redistributions in binary form must reproduce the above copyright notice,
this list of conditions and the following disclaimer in the documentation and/or
other materials provided with the distribution.

3. Neither the name of the copyright holder nor the names of its contributors
may be used to endorse or promote products derived from this software without
specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND
ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR
ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
(INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON
ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

## Not included, used at build time

- **STM32CubeH7 framework** (HAL drivers, CMSIS device headers and `system_stm32h7xx.c`, ST USB
  device library): fetched by PlatformIO (`framework = stm32cube`) when `h743/` is built; not part
  of this repository. The licenses shipped with that package (each component's LICENSE file)
  apply to builds and binaries that contain them; a binary release of the H743 firmware must
  carry those notices. `h743/src/usbd_conf.c`, `usbd_desc.c`, `usbd_cdc_if.c` and `stm32h7xx_it.c` are this
  project's own glue to those libraries, not ST templates.
- **XLAT** (github.com/teamfinalmouse/xlat, GPL-3.0): `patches/` apply to an upstream checkout.
  Two patched upstream files carry their own third-party notices in XLAT —
  `src/config/FreeRTOSConfig.h` (FreeRTOS / ST) and `src/usb/usb_host.c` (ST CubeMX) — and the
  patches contain only a few context lines of them; the full files and notices are in XLAT.
  `xlat-itlubs-auto.patch` also touches `src/usb/usbh_conf.c` and `src/stm32f7xx_it.c` (ST CubeMX
  files in XLAT, ST notice) with the same few context lines plus our hook calls, and
  `src/usb/usbh_core.c` / `src/usb/usbh_hid.c` (ST USB host library as modified by Finalmouse, GPL-3.0).
  `xlat-auto/src/` is this project's own code (no third-party code).

## Checked, no third-party code

`h743/test/fake/stm32h7xx_hal.h` is a host stand-in written for the tests (register names
only). `refdev/` has no vendor code (`refdev/chip/README.md`).
