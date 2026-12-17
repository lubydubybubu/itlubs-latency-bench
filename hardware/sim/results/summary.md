Board values: **current** (R25=330k, R26=330k, R74=10Meg, RSER=18). Models: corner sweeps on the generic models, cross-checked against TI vendor models (OPA365=generic, OPA365=vendor, TLV3501=generic, TLV3501=vendor, TMUX1101=generic).

### 1. Closer → SENSE1 latency

CTRL1 50 % → SENSE1 50 % (TIM2_CH1 capture edge). Grid: DUT 1.8/3.3/5 V × pull-up 10k/47k/100k × C 0/1/10/100 nF × corners fast/typ/slow, J17 jumper off/on.

| edge | J17 | min µs | median µs | max µs | spread µs | typ-corner range µs |
|---|---|---|---|---|---|---|
| press | off | 0.222 | 0.915 | 5.481 | 5.259 | 0.332–4.145 |
| press | on (A) | 0.219 | 0.915 | 5.479 | 5.259 | 0.328–4.143 |
| release | off | 0.270 | 37.903 | 8200.857 | 8200.587 | 0.335–8199.871 |
| release | on (A) | 0.312 | 38.385 | 8248.500 | 8248.188 | 0.384–8247.128 |

Press latency split (J17 off):

| part | value | calibratable? |
|---|---|---|
| TMUX1101 turn-on (CTRL1 → node starts to fall) | 8.4–59.3 ns | yes (board constant, ±5 ns over temp) |
| node fall + divider RC + TLV3501, no DUT capacitor | 0.222–1.806 µs | fixed offset: calibrate with the typ value |
| extra from DUT capacitor (Ron·C, up to 100 nF) | up to 3.732 µs | no (depends on the DUT) |
| fixed offset (typ corner, C = 0, median DUT voltage) | **0.669 µs** | subtract |
| variable error after subtracting the offset | **-0.447 / +4.812 µs** | limit ±5 µs |

J17 on CH1_A shifts the press latency by at most 27.4 ns and the release by 48.11 µs (worst DUT corner). Peak TMUX1101 current: 259 mA (5 V DUT, 100 nF, fast corner, R76 at −5 %), 272 mA scaled to a 5.25 V DUT rail; Ipeak rating 300 mA. Pulse I²t 0.07 A²·µs.

Release: the long release latencies are the DUT's own RC (pull-up × node capacitance), not the board. SENSE1 falls when the node rises through ~0.9 V, before the DUT's 0.7·VDD input threshold: SENSE1 − DUT crossing = -12282.6 to +0.74 µs (negative = SENSE1 first; the small positive lag is a 1.8 V DUT with no capacitor, where 0.7·VDD is only 1.26 V); in 0 of 216 release cases the node never reaches 0.7·VDD (see the idle-level table). Release onsets therefore sit at the start of the DUT's RC edge, as for a mechanical switch opening.

DUT node idle level (closer open) vs 0.7·VDD (CMOS VIH), worst corner per pull-up:

| DUT | pull-up | idle, J17 off | idle, J17 on A | 0.7·VDD | OK |
|---|---|---|---|---|---|
| 1.8 V | 10k | 1.77 V (99 %) | 1.77 V (98 %) | 1.26 V | yes |
| 1.8 V | 47k | 1.68 V (93 %) | 1.67 V (93 %) | 1.26 V | yes |
| 1.8 V | 100k | 1.56 V (87 %) | 1.55 V (86 %) | 1.26 V | yes |
| 3.3 V | 10k | 3.25 V (99 %) | 3.25 V (98 %) | 2.31 V | yes |
| 3.3 V | 47k | 3.08 V (93 %) | 3.07 V (93 %) | 2.31 V | yes |
| 3.3 V | 100k | 2.87 V (87 %) | 2.84 V (86 %) | 2.31 V | yes |
| 5.0 V | 10k | 4.93 V (99 %) | 4.92 V (98 %) | 3.50 V | yes |
| 5.0 V | 47k | 4.67 V (93 %) | 4.65 V (93 %) | 3.50 V | yes |
| 5.0 V | 100k | 4.34 V (87 %) | 4.30 V (86 %) | 3.50 V | yes |

Vendor cross-check (TI TLV3501 + OPA365, typ corner, 72 cases): max |vendor − generic| = 14.2 ns on press; release within 1.9 % (TI's model has a 1 mV input offset, which moves the crossing of a slow RC edge).
 TI TMUX1101 model (5 V only) vs generic, 47k, 0–100 nF: max |Δ| = 35.2 ns.


### 2. MOTION → TIM2_CH3

Sensor pin 50 % → MOTION 50 %. Grid: VDDIO 1.8/3.3 V × fall time 5/50/300 ns × push-pull/open-drain (50k pull-up) × cable 10/50/150 pF × corners, J17 off/on.

| J17 | from pin 50 %: min–max ns | from edge start: min–max ns | spread ns |
|---|---|---|---|
| off | 3.8–84.6 | 9.5–243.4 | 233.9 |
| on (MOT) | 3.8–84.5 | 9.7–243.6 | 233.8 |

Idle level with J17 on and a 50k pull-up (open drain): 1.79 V at 1.8 V VDDIO. Fixed part (typ, 3.3 V, 50 ns, 50 pF): 18.1 ns; the rest is the sensor's own edge (fall time × threshold fraction).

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

FET conduction loss at 1.18 A: 13 mW while on (typ) / 20 mW (worst); average at SOLRUN 300/150 ms incl. switching: 10 mW. TVS (fast decay, 50 mH, worst): 24.8 mJ per pulse, 83 mW average at 300 ms; peak 26 W vs 400 W (10/1000 µs). Scope divider max 3.18 V (OPA365 input limit 5.1 V).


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


### 5. Scope buffer (OPA365, +5 V, R75 100 Ω)

| model | load | crossover MHz | phase margin ° | overshoot at OPA out % | overshoot at probe % | rise at probe ns | delay src→probe ns |
|---|---|---|---|---|---|---|---|
| vendor | lumped 0 pF + 0 pF | 43 | 68.3 | 1.3 | 1.2 | 46.6 | 32.6 |
| vendor | lumped 0 pF + 15 pF | 39 | 67.3 | 1.6 | 1.1 | 47.2 | 35.1 |
| vendor | lumped 100 pF + 15 pF | 33 | 74.8 | 1.7 | 0.0 | 56.4 | 48.3 |
| vendor | lumped 300 pF + 15 pF | 32 | 78.8 | 1.1 | 0.1 | 87.8 | 65.7 |
| vendor | lumped 1000 pF + 15 pF | 32 | 80.7 | 0.3 | 1.4 | 124.3 | 92.6 |
| vendor | 1 m 50 Ω coax + 15 pF | 32 | 77.9 | 1.8 | 0.1 | 54.6 | 48.4 |
| vendor | 1 m 50 Ω coax + 100 pF | 32 | 84.3 | 1.6 | 0.0 | 66.6 | 57.1 |
| generic | lumped 0 pF + 0 pF | 39 | 57.6 | 1.5 | 1.3 | 48.6 | 32.6 |
| generic | lumped 0 pF + 15 pF | 37 | 56.6 | 1.8 | 1.0 | 49.0 | 34.5 |
| generic | lumped 100 pF + 15 pF | 33 | 61.8 | 2.1 | 0.0 | 56.5 | 46.4 |
| generic | lumped 300 pF + 15 pF | 33 | 64.6 | 1.9 | 0.1 | 88.0 | 63.2 |
| generic | lumped 1000 pF + 15 pF | 33 | 66.0 | 1.1 | 1.3 | 125.9 | 90.5 |
| generic | 1 m 50 Ω coax + 15 pF | 33 | 64.1 | 2.0 | 0.0 | 54.3 | 46.5 |
| generic | 1 m 50 Ω coax + 100 pF | 33 | 68.5 | 1.9 | 0.0 | 66.7 | 54.8 |



### Checks

| # | check | value | limit | margin | result |
|---|---|---|---|---|---|
| 1 | closer press: variable error after offset | ±4.812 µs | ±5 µs | 0.19 µs | PASS |
| 2 | closer press: J17 (scope on A) shift | 27.4 ns | < 100 ns | 4× | PASS |
| 3 | closer: SENSE1 edge seen in every corner (press and release) | 0 missing | 0 | — | PASS |
| 4 | closer release: SENSE1 lag behind the DUT's 0.7·VDD crossing (worst) | 0.74 µs | ≤ 1 µs | 0.26 µs | PASS |
| 5 | closer: DUT idle level, worst (100k pull-up, J17 on) | 86 % VDD | ≥ 70 % VDD | +16 pt | PASS |
| 6 | closer: TMUX1101 peak current, 100 nF DUT cap at 5.25 V (fast corner) | 272 mA | ≤ 300 mA (Ipeak) | 28 mA | PASS |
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
| 17 | scope buffer: phase margin, ≤ 300 pF + probe | 56.6° | ≥ 45° | +11.6° | PASS |
| 18 | scope buffer: solenoid divider input (12 V + flyback) | 3.18 V | ≤ 5.1 V | 1.92 V | PASS |
