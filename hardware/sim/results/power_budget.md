# +3V3 / +5V power budget (v0.9 vs v1.0)

`python3 hardware/sim/power_budget.py` (CI `sim` job: `--check`). Loads and assumptions:

| load | rail | typ mA | max mA | in v0.9 | source |
|---|---|---|---|---|---|
| STM32H743VIT6, 400 MHz, OTG_FS + OTG_HS (ULPI) on | 3V3 | 120 | 200 | yes | README 2.5 budget (200 mA design maximum) |
| USB3300 ULPI PHY, HS | 3V3 | 40 | 60 | yes | README 2.5 (about 50 mA), +20 % |
| TLV3501 x2 (SENSE1, MOTION) | 3V3 | 6.4 | 8.4 | yes | TLV3501 datasheet 3.2 / 4.2 mA each |
| LEDs D1 (power, red), D4 (status, white) | 3V3 | 1.8 | 2.2 | yes | (3.3 - Vf) / 1k: red Vf 1.8-2.4 V, white 2.6-3.1 V (v1.1 basic LEDs) |
| VTH / VTHM dividers, pull-ups | 3V3 | 0.3 | 0.5 | yes | resistor values |
| CH32V305RBT6, 144 MHz, all peripherals on | 3V3 | 22.4 | 30 | v1.0 | CH32V30x DS V3.9 table 4-6 (22.4 mA typ), max assumed |
| CH32V305 USBHS PHY transmitting (HS) | 3V3 | 25 | 45 | v1.0 | not in the WCH datasheet: assumed, same order as the USB3300 |
| reference LED D22 (white) + REF_STIM 10k pull-up (low) | 3V3 | 0.9 | 1.1 | v1.0 | (3.3 - Vf) / 1k + 3.3 / 10k (v1.1 white LED, Vf 2.6-3.1 V) |
| OPA365 scope buffer | 5V | 4.6 | 5 | yes | OPA365 datasheet 4.6 / 5 mA |
| 74AHCT1G125, TMUX1101, misc +5V | 5V | 0.1 | 0.5 | yes | datasheets (uA class) |

DUT VBUS 500 mA (TPS2051C limit). AMS1117 Iq 5/10 mA, dropout 1.1/1.3 V, 75 degC/W (assumed), ambient 40 degC. F1 0.12/0.2 ohm (assumed), hold 1.5 A.

| board | DUT on J6 | VBUS in | loads | +3V3 mA | +5V mA | +5V at U1 | headroom V | AMS1117 W | Tj degC |
|---|---|---|---|---|---|---|---|---|---|
| v0.9 | none | 5.00 V | typ | 168 | 178 | 4.98 | 1.68 | 0.31 | 63 |
| v0.9 | none | 5.00 V | max | 271 | 287 | 4.94 | 1.64 | 0.49 | 77 |
| v0.9 | none | 4.40 V | typ | 168 | 178 | 4.38 | 1.08 | 0.20 | 55 |
| v0.9 | none | 4.40 V | max | 271 | 287 | 4.34 | 1.04 | 0.33 | 64 |
| v0.9 | none | 5.25 V | typ | 168 | 178 | 5.23 | 1.93 | 0.35 | 66 |
| v0.9 | none | 5.25 V | max | 271 | 287 | 5.19 | 1.89 | 0.57 | 82 |
| v0.9 | 500 mA | 5.00 V | typ | 168 | 678 | 4.92 | 1.62 | 0.30 | 62 |
| v0.9 | 500 mA | 5.00 V | max | 271 | 787 | 4.84 | 1.54 | 0.47 | 75 |
| v0.9 | 500 mA | 4.40 V | typ | 168 | 678 | 4.32 | 1.02 | 0.19 | 54 |
| v0.9 | 500 mA | 4.40 V | max | 271 | 787 | 4.24 | 0.94 | 0.30 | 62 |
| v0.9 | 500 mA | 5.25 V | typ | 168 | 678 | 5.17 | 1.87 | 0.34 | 66 |
| v0.9 | 500 mA | 5.25 V | max | 271 | 787 | 5.09 | 1.79 | 0.54 | 80 |
| v1.0 | none (reference device on the loop cable) | 5.00 V | typ | 217 | 227 | 4.97 | 1.67 | 0.39 | 69 |
| v1.0 | none (reference device on the loop cable) | 5.00 V | max | 347 | 363 | 4.93 | 1.63 | 0.61 | 86 |
| v1.0 | none (reference device on the loop cable) | 4.40 V | typ | 217 | 227 | 4.37 | 1.07 | 0.25 | 59 |
| v1.0 | none (reference device on the loop cable) | 4.40 V | max | 347 | 363 | 4.33 | 1.03 | 0.40 | 70 |
| v1.0 | none (reference device on the loop cable) | 5.25 V | typ | 217 | 227 | 5.22 | 1.92 | 0.44 | 73 |
| v1.0 | none (reference device on the loop cable) | 5.25 V | max | 347 | 363 | 5.18 | 1.88 | 0.70 | 93 |
| v1.0 | 500 mA | 5.00 V | typ | 217 | 726 | 4.91 | 1.61 | 0.37 | 68 |
| v1.0 | 500 mA | 5.00 V | max | 347 | 863 | 4.83 | 1.53 | 0.58 | 83 |
| v1.0 | 500 mA | 4.40 V | typ | 217 | 726 | 4.31 | 1.01 | 0.24 | 58 |
| v1.0 | 500 mA | 4.40 V | max | 347 | 863 | 4.23 | 0.93 | 0.36 | 67 |
| v1.0 | 500 mA | 5.25 V | typ | 217 | 726 | 5.16 | 1.86 | 0.43 | 72 |
| v1.0 | 500 mA | 5.25 V | max | 347 | 863 | 5.08 | 1.78 | 0.67 | 90 |

v1.0 adds 48 mA typ / 76 mA max on +3V3.

## Checks

- AMS1117 Tj at 5.25 V in, all loads max, DUT 500 mA: 90 degC (limit 110)
- +5V through F1 at 4.40 V in, all max, DUT 500 mA: 0.86 A (limit 1.12 A, 75% of the 1.5 A hold)
- +3V3 at all max: 0.35 A (limit 0.5 A, half the AMS1117 1 A rating)
- headroom at 5.00 V in, all max, DUT 500 mA: 1.53 V (limit: max dropout 1.3 V)

## Note: low VBUS

At the USB 2.0 worst-case device input (4.40 V) with a 500 mA DUT and every load at maximum the regulator has 0.93 V of headroom (v0.9: 0.94 V), under the 1.1-1.3 V dropout: +3V3 then sags to about 2.93-3.13 V (USB PHYs need 3.0 V). That was already so in v0.9; the reference device adds about 15 mV. Feed CONTROL from a port or hub that holds VBUS near 5 V (USB-C ports advertising 1.5 A or more, which the 5.1k Rd on J4 accepts); with the reference device on the loop cable there is no DUT load on J6 and the headroom is 1.03 V.

Result: all checks pass
