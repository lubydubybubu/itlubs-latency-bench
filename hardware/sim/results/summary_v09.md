Board values: **v0.9** (R25=100k, R26=100k, R74=1Meg, RSER=1m). Models: corner sweeps on the generic models, cross-checked against TI vendor models (OPA354=generic, OPA354=vendor, TLV3501=generic, TLV3501=vendor, TMUX1101=generic).

### 1. Closer → SENSE1 latency

CTRL1 50 % → SENSE1 50 % (TIM2_CH1 capture edge). Grid: DUT 1.8/3.3/5 V × pull-up 10k/47k/100k × C 0/1/10/100 nF × corners fast/typ/slow, J17 jumper off/on.

| edge | J17 | min µs | median µs | max µs | spread µs | typ-corner range µs |
|---|---|---|---|---|---|---|
| press | off | 0.048 | 0.244 | 1.664 | 1.615 | 0.071–0.715 |
| press | on (A) | 0.042 | 0.234 | 1.654 | 1.613 | 0.062–0.712 |
| release | off | 0.162 | 40.780 | 10598.365 | 10598.204 | 0.196–10597.695 |
| release | on (A) | 0.178 | 42.103 | 11818.731 | 11818.553 | 0.214–11817.806 |

Press latency split (J17 off):

| part | value | calibratable? |
|---|---|---|
| TMUX1101 turn-on (CTRL1 → node starts to fall) | 8.3–48.3 ns | yes (board constant, ±5 ns over temp) |
| node fall + divider RC + TLV3501, no DUT capacitor | 0.048–0.552 µs | fixed offset: calibrate with the typ value |
| extra from DUT capacitor (Ron·C, up to 100 nF) | up to 1.236 µs | no (depends on the DUT) |
| fixed offset (typ corner, C = 0, median DUT voltage) | **0.191 µs** | subtract |
| variable error after subtracting the offset | **-0.142 / +1.473 µs** | limit ±5 µs |

J17 on CH1_A shifts the press latency by at most 76.8 ns and the release by 1220.37 µs (worst DUT corner). Peak TMUX1101 current: 2555 mA (5 V DUT, 100 nF, fast corner, no R76), 2683 mA scaled to a 5.25 V DUT rail; Ipeak rating 300 mA. Pulse I²t 0.77 A²·µs.

Release: the long release latencies are the DUT's own RC (pull-up × node capacitance), not the board. SENSE1 falls when the node rises through ~0.9 V, before the DUT's 0.7·VDD input threshold: SENSE1 − DUT crossing = -7321.0 to +0.17 µs (negative = SENSE1 first; the small positive lag is a 1.8 V DUT with no capacitor, where 0.7·VDD is only 1.26 V); in 72 of 216 release cases the node never reaches 0.7·VDD (see the idle-level table). Release onsets therefore sit at the start of the DUT's RC edge, as for a mechanical switch opening.

DUT node idle level (closer open) vs 0.7·VDD (CMOS VIH), worst corner per pull-up:

| DUT | pull-up | idle, J17 off | idle, J17 on A | 0.7·VDD | OK |
|---|---|---|---|---|---|
| 1.8 V | 10k | 1.71 V (95 %) | 1.70 V (94 %) | 1.26 V | yes |
| 1.8 V | 47k | 1.46 V (81 %) | 1.40 V (78 %) | 1.26 V | yes |
| 1.8 V | 100k | 1.20 V (67 %) | 1.12 V (62 %) | 1.26 V | **no** |
| 3.3 V | 10k | 3.14 V (95 %) | 3.11 V (94 %) | 2.31 V | yes |
| 3.3 V | 47k | 2.67 V (81 %) | 2.57 V (78 %) | 2.31 V | yes |
| 3.3 V | 100k | 2.20 V (67 %) | 2.06 V (63 %) | 2.31 V | **no** |
| 5.0 V | 10k | 4.76 V (95 %) | 4.72 V (94 %) | 3.50 V | yes |
| 5.0 V | 47k | 4.05 V (81 %) | 3.90 V (78 %) | 3.50 V | yes |
| 5.0 V | 100k | 3.33 V (67 %) | 3.13 V (63 %) | 3.50 V | **no** |

Vendor cross-check (TI TLV3501 + OPA354, typ corner, 72 cases): max |vendor − generic| = 7.4 ns on press; release within 2.9 % (TI's model has a 1 mV input offset, which moves the crossing of a slow RC edge).
 TI TMUX1101 model (5 V only) vs generic, 47k, 0–100 nF: max |Δ| = 35.0 ns.


### 2. MOTION → TIM2_CH3

Sensor pin 50 % → MOTION 50 %. Grid: VDDIO 1.8/3.3 V × fall time 5/50/300 ns × push-pull/open-drain (50k pull-up) × cable 10/50/150 pF × corners, J17 off/on.

| J17 | from pin 50 %: min–max ns | from edge start: min–max ns | spread ns |
|---|---|---|---|
| off | 3.8–84.6 | 9.5–243.4 | 233.9 |
| on (MOT) | 3.7–84.6 | 9.6–243.6 | 234.0 |

Idle level with J17 on and a 50k pull-up (open drain): 1.71 V at 1.8 V VDDIO. Fixed part (typ, 3.3 V, 50 ns, 50 pF): 18.1 ns; the rest is the sensor's own edge (fall time × threshold fraction).

Vendor cross-check (TI TLV3501, typ): max |vendor − generic| = 2.4 ns.



### 3. Solenoid driver

TSN0101B as 10 Ω + L (assumed 5–50 mH; not on the label), 12 V, BUK9M15-60E driven by 74AHCT1G125 + 22 Ω. `typ`: SMAJ18A mid VBR, 40 Ω driver, 25 °C. `worst`: SMAJ18A max VBR 22.1 V, 70 Ω driver, Vth 2.1 V, RDS(on) ×1.5, 70 °C. Pull-in current assumed between 0.6 A and 0.9 A.

| L | JP5 | corner | Vds peak V | % of 60 V | TVS E mJ | TVS P pk W | FET on→off ns | release to 10 % ms | cmd → 0.6 A ms | cmd → 0.9 A ms | SOL_SENSE µs | FET E/pulse µJ |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| 5 mH | fitted (slow) | typ | 12.1 | 20 % | 0.00 | 0.0 | 250.0 | 1.04 | 0.36 | 0.75 | 0.125 | 0.5 |
| 5 mH | fitted (slow) | worst | 12.1 | 20 % | 0.00 | 0.0 | 306.8 | 1.09 | 0.35 | 0.73 | 0.171 | 0.7 |
| 5 mH | open (fast) | typ | 33.8 | 56 % | 2.39 | 24.8 | 303.9 | 0.19 | 0.36 | 0.75 | 0.125 | 1.8 |
| 5 mH | open (fast) | worst | 34.9 | 58 % | 2.48 | 26.4 | 374.7 | 0.18 | 0.35 | 0.73 | 0.172 | 2.3 |
| 15 mH | fitted (slow) | typ | 12.1 | 20 % | 0.00 | 0.0 | 250.0 | 3.13 | 1.08 | 2.26 | 0.125 | 0.5 |
| 15 mH | fitted (slow) | worst | 12.2 | 20 % | 0.00 | 0.0 | 306.8 | 3.27 | 1.07 | 2.20 | 0.171 | 0.7 |
| 15 mH | open (fast) | typ | 33.8 | 56 % | 7.17 | 24.8 | 303.9 | 0.56 | 1.08 | 2.26 | 0.125 | 1.8 |
| 15 mH | open (fast) | worst | 34.9 | 58 % | 7.44 | 26.4 | 374.7 | 0.54 | 1.07 | 2.20 | 0.172 | 2.3 |
| 50 mH | fitted (slow) | typ | 12.2 | 20 % | 0.00 | 0.0 | 250.0 | 10.45 | 3.62 | 7.55 | 0.125 | 0.5 |
| 50 mH | fitted (slow) | worst | 12.2 | 20 % | 0.00 | 0.0 | 306.8 | 10.89 | 3.56 | 7.36 | 0.171 | 0.7 |
| 50 mH | open (fast) | typ | 33.8 | 56 % | 23.91 | 24.8 | 303.9 | 1.85 | 3.62 | 7.55 | 0.125 | 1.8 |
| 50 mH | open (fast) | worst | 35.0 | 58 % | 24.81 | 26.4 | 374.7 | 1.80 | 3.56 | 7.35 | 0.172 | 2.3 |

FET conduction loss at 1.18 A: 13 mW while on (typ) / 20 mW (worst); average at SOLRUN 300/150 ms incl. switching: 10 mW. TVS (fast decay, 50 mH, worst): 24.8 mJ per pulse, 83 mW average at 300 ms; peak 26 W vs 400 W (10/1000 µs). Scope divider max 3.18 V (OPA354 input limit 5.1 V).


### 4. 12 V rail

Adapter 12 V (0.1 or 0.3 Ω) + 470 µF, 1.5 m cable (1.2 µH, 60 mΩ), F2 at R1max 30 mΩ, F3 at 160 mΩ. Solenoid FET and EM switch on at the same instant.

| case | +12V min V | SOL_12V min V | +12V max V | F2 peak A | F3 peak A | F2 I²t A²s | F3 I²t A²s |
|---|---|---|---|---|---|---|---|
| L=5m solenoid only, adapter 0.1 ohm | 11.41 | 10.86 | 12.00 | 1.08 | 1.08 | 0.033 | 0.033 |
| L=5m solenoid only, weak adapter 0.3 ohm | 11.20 | 10.65 | 12.00 | 1.06 | 1.06 | 0.032 | 0.032 |
| L=5m + EM chopping at ITRIP 2.13 A, adapter 0.1 ohm | 10.68 | 10.50 | 12.30 | 2.65 | 1.85 | 0.103 | 0.036 |
| L=5m + EM chopping at ITRIP 2.13 A, weak adapter 0.3 ohm | 10.47 | 10.16 | 12.29 | 2.60 | 1.80 | 0.099 | 0.034 |
| L=5m + EM 2.0 A DC, adapter 0.1 ohm | 10.92 | 10.38 | 12.00 | 3.04 | 1.04 | 0.263 | 0.030 |
| L=5m + EM 2.0 A DC, weak adapter 0.3 ohm | 10.34 | 9.81 | 12.00 | 2.98 | 0.98 | 0.253 | 0.027 |
| L=50m solenoid only, adapter 0.1 ohm | 11.41 | 10.86 | 12.00 | 1.08 | 1.08 | 0.026 | 0.026 |
| L=50m solenoid only, weak adapter 0.3 ohm | 11.20 | 10.66 | 12.00 | 1.06 | 1.06 | 0.025 | 0.025 |
| L=50m + EM chopping at ITRIP 2.13 A, adapter 0.1 ohm | 10.68 | 10.51 | 12.31 | 2.65 | 1.85 | 0.089 | 0.028 |
| L=50m + EM chopping at ITRIP 2.13 A, weak adapter 0.3 ohm | 10.47 | 10.17 | 12.29 | 2.59 | 1.80 | 0.086 | 0.027 |
| L=50m + EM 2.0 A DC, adapter 0.1 ohm | 10.92 | 10.38 | 12.00 | 3.03 | 1.03 | 0.239 | 0.023 |
| L=50m + EM 2.0 A DC, weak adapter 0.3 ohm | 10.34 | 9.81 | 12.00 | 2.98 | 0.98 | 0.231 | 0.021 |
| hot-plug, caps discharged, adapter 0.1 ohm, 1.2 uH cable | — | — | 11.81 | 28.40 | 19.22 | 0.038 | 0.023 |
| hot-plug, caps discharged, adapter 0.05 ohm, 2.5 uH cable | — | — | 11.81 | 27.07 | 19.12 | 0.041 | 0.025 |

Hot-plug rows: board capacitors start discharged, so the minimum is not meaningful; the peak current is the capacitor charge through the cable (SS34 IFSM 80 A, polyfuse Imax 40–50 A).

Polyfuse steady-state check (RMS, the PTCs respond in seconds):

| case | F2 RMS A | F2 Ihold 20 °C / 40 °C | F3 RMS A | F3 Ihold 25 °C / 40 °C |
|---|---|---|---|---|
| SOLRUN 300/150 ms, EM off | 0.83 | 3.00 / 2.45 | 0.83 | 1.50 / 1.23 |
| SOLRUN 300/150 ms + EM 2.13 A for its 500 ms guard window | 2.78 | 3.00 / 2.45 | 0.83 | 1.50 / 1.23 |
| solenoid held 500 ms of every 501 ms (guard limit), EM off | 1.18 | 3.00 / 2.45 | 1.18 | 1.50 / 1.23 |


### 5. Scope buffer (OPA354, +5 V, R75 100 Ω)

| model | load | crossover MHz | phase margin ° | overshoot at OPA out % | overshoot at probe % | rise at probe ns | delay src→probe ns |
|---|---|---|---|---|---|---|---|
| vendor | lumped 0 pF + 0 pF | 89 | 52.5 | 6.0 | 3.7 | 8.6 | 7.4 |
| vendor | lumped 0 pF + 15 pF | 83 | 55.8 | 5.8 | 0.4 | 10.2 | 9.1 |
| vendor | lumped 100 pF + 15 pF | 78 | 63.0 | 3.5 | 0.0 | 29.1 | 16.2 |
| vendor | lumped 300 pF + 15 pF | 78 | 64.6 | 2.4 | 0.0 | 70.7 | 29.8 |
| vendor | lumped 1000 pF + 15 pF | 78 | 65.4 | 1.7 | 0.9 | 135.0 | 63.0 |
| vendor | 1 m 50 Ω coax + 15 pF | 87 | 52.9 | 2.9 | 0.0 | 24.8 | 16.1 |
| vendor | 1 m 50 Ω coax + 100 pF | 80 | 57.9 | 2.2 | 0.0 | 41.7 | 20.6 |
| generic | lumped 0 pF + 0 pF | 105 | 53.7 | 4.4 | 1.6 | 8.8 | 7.2 |
| generic | lumped 0 pF + 15 pF | 100 | 56.7 | 4.6 | 0.0 | 10.3 | 8.8 |
| generic | lumped 100 pF + 15 pF | 96 | 61.6 | 3.5 | 0.0 | 29.6 | 15.8 |
| generic | lumped 300 pF + 15 pF | 96 | 62.7 | 2.6 | 0.0 | 71.2 | 29.4 |
| generic | lumped 1000 pF + 15 pF | 96 | 63.1 | 2.0 | 0.9 | 135.2 | 62.6 |
| generic | 1 m 50 Ω coax + 15 pF | 100 | 56.8 | 3.1 | 0.0 | 25.5 | 15.6 |
| generic | 1 m 50 Ω coax + 100 pF | 96 | 61.0 | 1.7 | 0.0 | 42.2 | 20.2 |



### Checks

| # | check | value | limit | margin | result |
|---|---|---|---|---|---|
| 1 | closer press: variable error after offset | ±1.473 µs | ±5 µs | 3.53 µs | PASS |
| 2 | closer press: J17 (scope on A) shift | 76.8 ns | < 100 ns | 1× | PASS |
| 3 | closer: SENSE1 edge seen in every corner (press and release) | 0 missing | 0 | — | PASS |
| 4 | closer release: SENSE1 lag behind the DUT's 0.7·VDD crossing (worst) | 0.17 µs | ≤ 1 µs | 0.83 µs | PASS |
| 5 | closer: DUT idle level, worst (100k pull-up, J17 on) | 62 % VDD | ≥ 70 % VDD | -8 pt | **FAIL** |
| 6 | closer: TMUX1101 peak current, 100 nF DUT cap at 5.25 V (fast corner) | 2683 mA | ≤ 300 mA (Ipeak) | -2383 mA | **FAIL** |
| 7 | MOTION: delay spread (all corners, J17 on/off) | 234 ns | 5000 ns | 21× | PASS |
| 8 | solenoid: peak drain voltage (fast decay, worst) | 35.0 V | 48 V (80 % of 60 V) | 25.0 V to rating | PASS |
| 9 | solenoid: TVS peak power per pulse | 26 W | 400 W (10/1000 µs) | 15× | PASS |
| 10 | solenoid: TVS average power at SOLRUN 300 ms | 83 mW | ≤ 500 mW (SMA, derated) | 6.0× | PASS |
| 11 | solenoid: FET average dissipation | 10 mW | ≤ 500 mW (LFPAK33 on FR4) | 50× | PASS |
| 12 | 12 V rail: minimum during solenoid + EM start | 10.34 V | > 6.4 V (DRV8871 UVLO) | 3.9 V | PASS |
| 13 | 12 V rail: hot-plug overshoot | 12.31 V | < 16.7 V (SMAJ15A VBR min), 25 V caps | 4.4 V | PASS |
| 14 | F2 RMS, worst solenoid duty, EM off | 1.18 A | 2.45 A hold @ 40 °C | 2.1× | PASS |
| 15 | F3 RMS, worst solenoid duty (500/501 ms) | 1.18 A | 1.23 A hold @ 40 °C | 1.05× | PASS |
| 16 | polyfuse event I²t (hot-plug / start) vs F3 trip point 8 A × 0.5 s | 0.263 A²s | 32 A²s | 122× | PASS |
| 17 | scope buffer: phase margin, ≤ 300 pF + probe | 52.5° | ≥ 45° | +7.5° | PASS |
| 18 | scope buffer: solenoid divider input (12 V + flyback) | 3.18 V | ≤ 5.1 V | 1.92 V | PASS |
