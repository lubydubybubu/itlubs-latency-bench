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
| 5 mH | open (fast) | typ | 33.7 | 56 % | 2.39 | 24.8 | 303.9 | 0.19 | 0.36 | 0.75 | 0.125 | 1.8 |
| 5 mH | open (fast) | worst | 34.9 | 58 % | 2.48 | 26.4 | 374.8 | 0.18 | 0.35 | 0.73 | 0.172 | 2.3 |
| 15 mH | fitted (slow) | typ | 12.1 | 20 % | 0.00 | 0.0 | 250.0 | 3.13 | 1.08 | 2.26 | 0.125 | 0.5 |
| 15 mH | fitted (slow) | worst | 12.2 | 20 % | 0.00 | 0.0 | 306.8 | 3.27 | 1.07 | 2.20 | 0.171 | 0.7 |
| 15 mH | open (fast) | typ | 33.8 | 56 % | 7.17 | 24.8 | 303.9 | 0.56 | 1.08 | 2.26 | 0.125 | 1.8 |
| 15 mH | open (fast) | worst | 34.9 | 58 % | 7.44 | 26.4 | 374.8 | 0.54 | 1.07 | 2.20 | 0.172 | 2.3 |
| 50 mH | fitted (slow) | typ | 12.2 | 20 % | 0.00 | 0.0 | 250.0 | 10.45 | 3.62 | 7.55 | 0.125 | 0.5 |
| 50 mH | fitted (slow) | worst | 12.2 | 20 % | 0.00 | 0.0 | 306.8 | 10.89 | 3.56 | 7.36 | 0.171 | 0.7 |
| 50 mH | open (fast) | typ | 33.8 | 56 % | 23.91 | 24.8 | 303.9 | 1.85 | 3.62 | 7.55 | 0.125 | 1.8 |
| 50 mH | open (fast) | worst | 35.0 | 58 % | 24.81 | 26.4 | 374.8 | 1.80 | 3.56 | 7.35 | 0.172 | 2.3 |

FET conduction loss at 1.18 A: 13 mW while on (typ) / 20 mW (worst); average at SOLRUN 300/150 ms incl. switching: 10 mW. TVS (fast decay, 50 mH, worst): 24.8 mJ per pulse, 83 mW average at 300 ms; peak 26 W vs 400 W (10/1000 µs). Scope divider max 3.18 V (OPA365 input limit 5.1 V).


### 4. 12 V rail

Adapter 12 V (0.1 or 0.3 Ω) + 470 µF, 1.5 m cable (1.2 µH, 60 mΩ), F2 at R1max 30 mΩ, F3 at 160 mΩ. Solenoid FET and EM switch on at the same instant.

| case | +12V min V | SOL_12V min V | +12V max V | F2 peak A | F3 peak A | F2 I²t A²s | F3 I²t A²s |
|---|---|---|---|---|---|---|---|
| L=5m solenoid only, adapter 0.1 ohm | 11.41 | 10.86 | 12.00 | 1.08 | 1.08 | 0.033 | 0.033 |
| L=5m solenoid only, weak adapter 0.3 ohm | 11.20 | 10.65 | 12.00 | 1.06 | 1.06 | 0.032 | 0.032 |
| L=5m + EM chopping at ITRIP 2.13 A, adapter 0.1 ohm | 11.10 | 10.61 | 12.00 | 2.19 | 1.25 | 0.097 | 0.032 |
| L=5m + EM chopping at ITRIP 2.13 A, weak adapter 0.3 ohm | 10.75 | 10.27 | 12.00 | 2.15 | 1.21 | 0.093 | 0.030 |
| L=5m + EM 2.0 A DC, adapter 0.1 ohm | 10.92 | 10.38 | 12.00 | 3.04 | 1.04 | 0.263 | 0.030 |
| L=5m + EM 2.0 A DC, weak adapter 0.3 ohm | 10.34 | 9.81 | 12.00 | 2.98 | 0.98 | 0.253 | 0.027 |
| L=50m solenoid only, adapter 0.1 ohm | 11.41 | 10.86 | 12.00 | 1.08 | 1.08 | 0.026 | 0.026 |
| L=50m solenoid only, weak adapter 0.3 ohm | 11.20 | 10.66 | 12.00 | 1.06 | 1.06 | 0.025 | 0.025 |
| L=50m + EM chopping at ITRIP 2.13 A, adapter 0.1 ohm | 11.10 | 10.62 | 12.00 | 2.19 | 1.25 | 0.083 | 0.025 |
| L=50m + EM chopping at ITRIP 2.13 A, weak adapter 0.3 ohm | 10.75 | 10.27 | 12.00 | 2.15 | 1.21 | 0.080 | 0.024 |
| L=50m + EM 2.0 A DC, adapter 0.1 ohm | 10.92 | 10.38 | 12.00 | 3.03 | 1.03 | 0.239 | 0.023 |
| L=50m + EM 2.0 A DC, weak adapter 0.3 ohm | 10.34 | 9.81 | 12.00 | 2.98 | 0.98 | 0.231 | 0.021 |
| hot-plug, caps discharged, adapter 0.1 ohm, 1.2 uH cable | — | — | 11.80 | 43.64 | 18.03 | 0.062 | 0.022 |
| hot-plug, caps discharged, adapter 0.05 ohm, 2.5 uH cable | — | — | 11.81 | 39.11 | 19.39 | 0.067 | 0.025 |

Hot-plug rows (C51 at its nominal value and 30 mΩ): board capacitors start discharged, so the minimum is not meaningful; the peak current is the capacitor charge through the cable. Corners per case in "Hot-plug" below.

Polyfuse steady-state check (RMS, the PTCs respond in seconds):

| case | F2 RMS A | F2 Ihold 20 °C / 40 °C | F3 RMS A | F3 Ihold 25 °C / 40 °C |
|---|---|---|---|---|
| SOLRUN 300/150 ms, EM off | 0.83 | 3.00 / 2.45 | 0.83 | 1.50 / 1.23 |
| SOLRUN 300/150 ms + EM 2.13 A for its 500 ms guard window | 2.78 | 3.00 / 2.45 | 0.83 | 1.50 / 1.23 |
| solenoid held 500 ms of every 501 ms (guard limit), EM off | 1.18 | 3.00 / 2.45 | 1.18 | 1.50 / 1.23 |


#### C51 (DRV8871 VM bulk) corners

- CapXon PM101M025E077PTR (C2858382, solid polymer, review r2): 80uF / 120uF (± 20 %), ESR 0.01 / 0.09 Ω, ripple rating 2.67 A rms at 100 kHz / 105 °C, frequency multipliers 0.05 / 0.3 / 0.7 / 1 (< 1 kHz / 1–10 kHz / 10–100 kHz / ≥ 100 kHz)
- Lelon HBO151M1ETR-0608 (C23692907, hybrid, review r1, replaced): 120uF / 180uF (± 20 %), ESR 0.01 / 0.15 Ω, ripple rating 1.80 A rms at 100 kHz / 125 °C, frequency multipliers 0.1 / 0.3 / 0.6 / 1 (< 1 kHz / 1–10 kHz / 10–100 kHz / ≥ 100 kHz)
- JIERR RVT25V150M6X8 (C49233127, v1.1 before review, rejected): 120uF / 180uF (± 20 %), ESR 0.1 / 2.83 Ω, ripple rating 0.14 A rms at ≥ 10 kHz / 105 °C, frequency multipliers 0.74 / 0.74 / 1 / 1 (< 1 kHz / 1–10 kHz / 10–100 kHz / ≥ 100 kHz)

Every rail case above at each corner of the chosen part (worst over the 14 cases), the other parts on the EM-chopping (weak adapter) and hot-plug cases. Ripple here is at ITRIP typ and 14 µs on; the ITRIP / on-time sweep is below.

| part | C51 | ESR Ω | +12V min V | +12V max V | hot-plug peak A | hot-plug I²t A²s | C51 peak A | C51 ripple A rms | ripple at 100 kHz eq. A | rating / eq. | D3 clamp peak W |
|---|---|---|---|---|---|---|---|---|---|---|---|
| PM101M025E077PTR | 80uF | 0.01 | 10.34 | 12.00 | 43.9 | 0.060 | 33.2 | 1.07 | 1.47 | 1.81 | 0.0 |
| PM101M025E077PTR | 80uF | 0.09 | 10.34 | 12.00 | 38.1 | 0.057 | 24.3 | 0.76 | 1.04 | 2.58 | 0.0 |
| PM101M025E077PTR | 120uF | 0.01 | 10.34 | 12.00 | 47.2 | 0.077 | 37.9 | 1.05 | 1.45 | 1.84 | 0.0 |
| PM101M025E077PTR | 120uF | 0.09 | 10.34 | 12.00 | 39.9 | 0.071 | 26.9 | 0.76 | 1.03 | 2.59 | 0.0 |
| HBO151M1ETR-0608 | 120uF | 0.01 | 10.77 | 12.00 | 47.2 | 0.077 | 37.9 | 1.04 | 1.67 | 1.08 | 0.0 |
| HBO151M1ETR-0608 | 120uF | 0.15 | 10.71 | 12.00 | 36.7 | 0.067 | 22.1 | 0.62 | 0.97 | 1.85 | 0.0 |
| HBO151M1ETR-0608 | 180uF | 0.01 | 10.80 | 12.00 | 50.3 | 0.102 | 42.3 | 1.03 | 1.64 | 1.10 | 0.0 |
| HBO151M1ETR-0608 | 180uF | 0.15 | 10.70 | 12.00 | 37.8 | 0.085 | 23.7 | 0.62 | 0.97 | 1.86 | 0.0 |
| RVT25V150M6X8 | 120uF | 0.1 | 10.75 | 12.00 | 39.3 | 0.070 | 26.0 | 0.73 | 0.73 | 0.19 | 0.0 |
| RVT25V150M6X8 | 120uF | 2.83 | 8.45 | 12.85 | 23.8 | 0.038 | 2.7 | 0.09 | 0.09 | 1.46 | 0.0 |
| RVT25V150M6X8 | 180uF | 0.1 | 10.76 | 12.00 | 40.8 | 0.089 | 28.1 | 0.72 | 0.72 | 0.19 | 0.0 |
| RVT25V150M6X8 | 180uF | 2.83 | 8.47 | 12.85 | 23.8 | 0.040 | 2.8 | 0.09 | 0.09 | 1.46 | 0.0 |

##### C51 ripple: ITRIP × chopping on/off time

DRV8871 ITRIP = A_ITRIP / R60 with A_ITRIP 59 / 64 / 69 kV (min / typ / max, SLVSCY9 6.5, specified at 1 A and used as the spread at 2 A too) and R60 30 kΩ ± 1 %; tOFF 25 µs (typ) slow decay; the on-time depends on the EM coil (unknown) and is swept, 50 % duty (largest AC RMS) also at tOFF 20 / 30 µs. Solenoid on, adapter 0.1 and 0.3 Ω, every C51 corner. The capacitor current's spectrum is split into the datasheet's frequency bands and referred to the rated frequency (√Σ (I_band / multiplier)², equal ESR heating). Worst row per ITRIP case and on/off time:

| part | ITRIP | on / off µs | ITRIP A | worst corner | C51 A rms | 10–100 kHz A | ≥ 100 kHz A | at 100 kHz eq. A | rating / eq. |
|---|---|---|---|---|---|---|---|---|---|
| PM101M025E077PTR | ITRIP min (59 kV / 30.3k) | 5 / 25 | 1.947 | 80uF 0.01 Ω, 0.3 Ω adapter | 0.74 | 0.62 | 0.42 | 0.98 | 2.71 |
| PM101M025E077PTR | ITRIP min (59 kV / 30.3k) | 14 / 25 | 1.947 | 80uF 0.01 Ω, 0.1 Ω adapter | 0.97 | 0.91 | 0.35 | 1.34 | 1.99 |
| PM101M025E077PTR | ITRIP min (59 kV / 30.3k) | 25 / 25 | 1.947 | 120uF 0.01 Ω, 0.1 Ω adapter | 0.99 | 0.94 | 0.29 | 1.37 | 1.95 |
| PM101M025E077PTR | ITRIP min (59 kV / 30.3k) | 40 / 25 | 1.947 | 120uF 0.01 Ω, 0.1 Ω adapter | 0.91 | 0.88 | 0.24 | 1.29 | 2.08 |
| PM101M025E077PTR | ITRIP min (59 kV / 30.3k) | 75 / 25 | 1.947 | 120uF 0.01 Ω, 0.1 Ω adapter | 0.74 | 0.72 | 0.20 | 1.04 | 2.56 |
| PM101M025E077PTR | ITRIP min (59 kV / 30.3k) | 150 / 25 | 1.947 | 120uF 0.01 Ω, 0.1 Ω adapter | 0.56 | 0.51 | 0.15 | 0.97 | 2.76 |
| PM101M025E077PTR | ITRIP min (59 kV / 30.3k) | 400 / 25 | 1.947 | 120uF 0.01 Ω, 0.1 Ω adapter | 0.36 | 0.31 | 0.09 | 0.70 | 3.81 |
| PM101M025E077PTR | ITRIP min (59 kV / 30.3k) | 20 / 20 | 1.947 | 80uF 0.01 Ω, 0.1 Ω adapter | 1.01 | 0.97 | 0.30 | 1.41 | 1.89 |
| PM101M025E077PTR | ITRIP min (59 kV / 30.3k) | 30 / 30 | 1.947 | 120uF 0.01 Ω, 0.1 Ω adapter | 0.95 | 0.92 | 0.24 | 1.34 | 1.99 |
| PM101M025E077PTR | ITRIP typ (64 kV / 30k) | 5 / 25 | 2.133 | 80uF 0.01 Ω, 0.1 Ω adapter | 0.82 | 0.66 | 0.47 | 1.06 | 2.52 |
| PM101M025E077PTR | ITRIP typ (64 kV / 30k) | 14 / 25 | 2.133 | 80uF 0.01 Ω, 0.1 Ω adapter | 1.07 | 1.00 | 0.38 | 1.47 | 1.81 |
| PM101M025E077PTR | ITRIP typ (64 kV / 30k) | 25 / 25 | 2.133 | 120uF 0.01 Ω, 0.1 Ω adapter | 1.08 | 1.03 | 0.32 | 1.50 | 1.77 |
| PM101M025E077PTR | ITRIP typ (64 kV / 30k) | 40 / 25 | 2.133 | 120uF 0.01 Ω, 0.1 Ω adapter | 1.00 | 0.97 | 0.26 | 1.41 | 1.90 |
| PM101M025E077PTR | ITRIP typ (64 kV / 30k) | 75 / 25 | 2.133 | 120uF 0.01 Ω, 0.1 Ω adapter | 0.81 | 0.78 | 0.22 | 1.14 | 2.34 |
| PM101M025E077PTR | ITRIP typ (64 kV / 30k) | 150 / 25 | 2.133 | 120uF 0.01 Ω, 0.1 Ω adapter | 0.62 | 0.56 | 0.16 | 1.06 | 2.52 |
| PM101M025E077PTR | ITRIP typ (64 kV / 30k) | 400 / 25 | 2.133 | 120uF 0.01 Ω, 0.1 Ω adapter | 0.40 | 0.34 | 0.10 | 0.77 | 3.48 |
| PM101M025E077PTR | ITRIP typ (64 kV / 30k) | 20 / 20 | 2.133 | 80uF 0.01 Ω, 0.1 Ω adapter | 1.11 | 1.06 | 0.33 | 1.55 | 1.72 |
| PM101M025E077PTR | ITRIP typ (64 kV / 30k) | 30 / 30 | 2.133 | 120uF 0.01 Ω, 0.1 Ω adapter | 1.04 | 1.01 | 0.26 | 1.47 | 1.82 |
| PM101M025E077PTR | ITRIP max (69 kV / 29.7k) | 5 / 25 | 2.323 | 80uF 0.01 Ω, 0.1 Ω adapter | 0.89 | 0.75 | 0.50 | 1.18 | 2.27 |
| PM101M025E077PTR | ITRIP max (69 kV / 29.7k) | 14 / 25 | 2.323 | 80uF 0.01 Ω, 0.1 Ω adapter | 1.16 | 1.09 | 0.41 | 1.61 | 1.66 |
| PM101M025E077PTR | ITRIP max (69 kV / 29.7k) | 25 / 25 | 2.323 | 120uF 0.01 Ω, 0.1 Ω adapter | 1.18 | 1.12 | 0.35 | 1.64 | 1.63 |
| PM101M025E077PTR | ITRIP max (69 kV / 29.7k) | 40 / 25 | 2.323 | 120uF 0.01 Ω, 0.1 Ω adapter | 1.09 | 1.05 | 0.28 | 1.53 | 1.74 |
| PM101M025E077PTR | ITRIP max (69 kV / 29.7k) | 75 / 25 | 2.323 | 120uF 0.01 Ω, 0.1 Ω adapter | 0.89 | 0.85 | 0.24 | 1.24 | 2.15 |
| PM101M025E077PTR | ITRIP max (69 kV / 29.7k) | 150 / 25 | 2.323 | 120uF 0.01 Ω, 0.1 Ω adapter | 0.67 | 0.61 | 0.17 | 1.15 | 2.31 |
| PM101M025E077PTR | ITRIP max (69 kV / 29.7k) | 400 / 25 | 2.323 | 120uF 0.01 Ω, 0.1 Ω adapter | 0.43 | 0.37 | 0.11 | 0.83 | 3.20 |
| PM101M025E077PTR | ITRIP max (69 kV / 29.7k) | 20 / 20 | 2.323 | 80uF 0.01 Ω, 0.1 Ω adapter | 1.21 | 1.15 | 0.35 | 1.69 | 1.58 |
| PM101M025E077PTR | ITRIP max (69 kV / 29.7k) | 30 / 30 | 2.323 | 120uF 0.01 Ω, 0.1 Ω adapter | 1.14 | 1.10 | 0.29 | 1.60 | 1.67 |
| HBO151M1ETR-0608 | ITRIP max (69 kV / 29.7k) | 5 / 25 | 2.323 | 180uF 0.01 Ω, 0.1 Ω adapter | 0.86 | 0.72 | 0.50 | 1.30 | 1.39 |
| HBO151M1ETR-0608 | ITRIP max (69 kV / 29.7k) | 14 / 25 | 2.323 | 120uF 0.01 Ω, 0.1 Ω adapter | 1.15 | 1.07 | 0.41 | 1.83 | 0.98 |
| HBO151M1ETR-0608 | ITRIP max (69 kV / 29.7k) | 25 / 25 | 2.323 | 120uF 0.01 Ω, 0.1 Ω adapter | 1.18 | 1.12 | 0.35 | 1.90 | 0.95 |
| HBO151M1ETR-0608 | ITRIP max (69 kV / 29.7k) | 40 / 25 | 2.323 | 180uF 0.01 Ω, 0.1 Ω adapter | 1.11 | 1.07 | 0.28 | 1.82 | 0.99 |
| HBO151M1ETR-0608 | ITRIP max (69 kV / 29.7k) | 75 / 25 | 2.323 | 180uF 0.01 Ω, 0.1 Ω adapter | 0.93 | 0.90 | 0.24 | 1.52 | 1.18 |
| HBO151M1ETR-0608 | ITRIP max (69 kV / 29.7k) | 150 / 25 | 2.323 | 180uF 0.01 Ω, 0.1 Ω adapter | 0.71 | 0.63 | 0.17 | 1.42 | 1.26 |
| HBO151M1ETR-0608 | ITRIP max (69 kV / 29.7k) | 400 / 25 | 2.323 | 180uF 0.01 Ω, 0.1 Ω adapter | 0.46 | 0.38 | 0.11 | 1.01 | 1.78 |
| HBO151M1ETR-0608 | ITRIP max (69 kV / 29.7k) | 20 / 20 | 2.323 | 120uF 0.01 Ω, 0.1 Ω adapter | 1.20 | 1.14 | 0.35 | 1.93 | 0.93 |
| HBO151M1ETR-0608 | ITRIP max (69 kV / 29.7k) | 30 / 30 | 2.323 | 180uF 0.01 Ω, 0.1 Ω adapter | 1.15 | 1.11 | 0.29 | 1.88 | 0.96 |

Solenoid clamp (fast decay, worst corner) at the chosen part's C51 corners:

| L | C51 | ESR Ω | Vds peak V | TVS P pk W | TVS E mJ |
|---|---|---|---|---|---|
| 5 mH | 80uF | 0.01 | 34.9 | 26 | 2.5 |
| 50 mH | 80uF | 0.01 | 35.0 | 26 | 24.8 |
| 5 mH | 80uF | 0.09 | 34.9 | 26 | 2.5 |
| 50 mH | 80uF | 0.09 | 35.0 | 26 | 24.8 |
| 5 mH | 120uF | 0.01 | 34.9 | 26 | 2.5 |
| 50 mH | 120uF | 0.01 | 35.0 | 26 | 24.8 |
| 5 mH | 120uF | 0.09 | 34.9 | 26 | 2.5 |
| 50 mH | 120uF | 0.09 | 35.0 | 26 | 24.8 |

##### Hot-plug (board plugged into a live adapter, all capacitors discharged)

Peak current and I²t per case and C51 corner. The plug contact closes in 10 ns at t = 10 µs; the pulse width is the full width at half maximum of the F2 / D2 current.

| part | C51 | ESR Ω | adapter / cable | peak A | FWHM µs | I²t A²s |
|---|---|---|---|---|---|---|
| PM101M025E077PTR | 80uF | 0.01 | 0.1 Ω / 1.2 µH | 43.87 | 29.8 | 0.0559 |
| PM101M025E077PTR | 80uF | 0.01 | 0.05 Ω / 2.5 µH | 38.42 | 46.5 | 0.0596 |
| PM101M025E077PTR | 80uF | 0.09 | 0.1 Ω / 1.2 µH | 38.14 | 40.5 | 0.0524 |
| PM101M025E077PTR | 80uF | 0.09 | 0.05 Ω / 2.5 µH | 34.85 | 56.0 | 0.0566 |
| PM101M025E077PTR | 120uF | 0.01 | 0.1 Ω / 1.2 µH | 47.21 | 34.5 | 0.0710 |
| PM101M025E077PTR | 120uF | 0.01 | 0.05 Ω / 2.5 µH | 42.09 | 52.0 | 0.0769 |
| PM101M025E077PTR | 120uF | 0.09 | 0.1 Ω / 1.2 µH | 39.94 | 47.5 | 0.0645 |
| PM101M025E077PTR | 120uF | 0.09 | 0.05 Ω / 2.5 µH | 37.09 | 64.0 | 0.0707 |
| HBO151M1ETR-0608 | 120uF | 0.01 | 0.1 Ω / 1.2 µH | 47.21 | 34.5 | 0.0710 |
| HBO151M1ETR-0608 | 120uF | 0.01 | 0.05 Ω / 2.5 µH | 42.09 | 52.0 | 0.0769 |
| HBO151M1ETR-0608 | 120uF | 0.15 | 0.1 Ω / 1.2 µH | 36.75 | 55.5 | 0.0614 |
| HBO151M1ETR-0608 | 120uF | 0.15 | 0.05 Ω / 2.5 µH | 34.67 | 71.0 | 0.0674 |
| HBO151M1ETR-0608 | 180uF | 0.01 | 0.1 Ω / 1.2 µH | 50.33 | 40.9 | 0.0926 |
| HBO151M1ETR-0608 | 180uF | 0.01 | 0.05 Ω / 2.5 µH | 45.76 | 60.0 | 0.1024 |
| HBO151M1ETR-0608 | 180uF | 0.15 | 0.1 Ω / 1.2 µH | 37.78 | 66.5 | 0.0759 |
| HBO151M1ETR-0608 | 180uF | 0.15 | 0.05 Ω / 2.5 µH | 36.12 | 83.0 | 0.0845 |
| RVT25V150M6X8 | 120uF | 0.1 | 0.1 Ω / 1.2 µH | 39.31 | 49.0 | 0.0639 |
| RVT25V150M6X8 | 120uF | 0.1 | 0.05 Ω / 2.5 µH | 36.62 | 65.0 | 0.0701 |
| RVT25V150M6X8 | 120uF | 2.83 | 0.1 Ω / 1.2 µH | 23.77 | 78.0 | 0.0354 |
| RVT25V150M6X8 | 120uF | 2.83 | 0.05 Ω / 2.5 µH | 23.02 | 90.0 | 0.0378 |
| RVT25V150M6X8 | 180uF | 0.1 | 0.1 Ω / 1.2 µH | 40.76 | 59.0 | 0.0803 |
| RVT25V150M6X8 | 180uF | 0.1 | 0.05 Ω / 2.5 µH | 38.58 | 76.0 | 0.0894 |
| RVT25V150M6X8 | 180uF | 2.83 | 0.1 Ω / 1.2 µH | 23.78 | 79.0 | 0.0371 |
| RVT25V150M6X8 | 180uF | 2.83 | 0.05 Ω / 2.5 µH | 23.04 | 91.5 | 0.0396 |

Chosen part: largest peak 47.2 A (120uF, 10 mΩ, adapter 0.1 Ω, cable 1.2 µH; 34 µs FWHM, 0.071 A²s); largest I²t 0.077 A²s (120uF, 10 mΩ, adapter 0.05 Ω, cable 2.5 µH; 42.1 A peak, 52 µs FWHM). D2 SS34: IFSM 80 A for one 8.3 ms half sine (I²t 26.6 A²s). F2's 50 A Imax is its interrupt rating at 24 V; here F2 only conducts a short charging pulse at ≤ 1.5 V and its I²t is far below the polyfuse trip energy (polyfuse I²t check), so the 50 A rating neither qualifies nor disqualifies it. Bring-up order: plug the 12 V jack in first, then switch the adapter on (its soft start charges the capacitors, no pulse); hot-plugging into a live adapter stays within the numbers above for occasional use.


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
| 13 | 12 V rail: hot-plug overshoot | 12.00 V | < 16.7 V (SMAJ15A VBR min), 25 V caps | 4.7 V | PASS |
| 14 | F2 RMS, worst solenoid duty, EM off | 1.18 A | 2.45 A hold @ 40 °C | 2.1× | PASS |
| 15 | F3 RMS, worst solenoid duty (500/501 ms) | 1.18 A | 1.23 A hold @ 40 °C | 1.05× | PASS |
| 16 | polyfuse event I²t (hot-plug / start) vs F3 trip point 8 A × 0.5 s | 0.263 A²s | 32 A²s | 122× | PASS |
| 17 | 12 V rail minimum, C51 80uF/120uF × ESR 0.01/0.09 Ω | 10.34 V | > 6.4 V (DRV8871 UVLO) | 3.9 V | PASS |
| 18 | 12 V rail maximum incl. hot-plug, C51 80uF/120uF × ESR 0.01/0.09 Ω | 12.00 V | < 16.7 V (SMAJ15A VBR min), 25 V caps | 4.7 V | PASS |
| 19 | hot-plug peak current (SS34 D2), C51 80uF/120uF × ESR 0.01/0.09 Ω; 120uF 10 mΩ, 0.1 Ω / 1.2 µH, 34 µs FWHM | 47.2 A | 80 A (SS34 IFSM) | 1.7× | PASS |
| 20 | hot-plug I²t (SS34 D2), C51 80uF/120uF × ESR 0.01/0.09 Ω; 120uF 10 mΩ, 0.05 Ω / 2.5 µH | 0.077 A²s | 26.6 A²s (80 A, 8.3 ms half sine) | 345× | PASS |
| 21 | C51 ripple, worst of ITRIP 59–69 kV / R60 ± 1 % × on-time 5–400 µs × C51 80uF/120uF × ESR 0.01/0.09 Ω; ITRIP max (69 kV / 29.7k), on 20 / off 20 µs, 80uF 10 mΩ (1.21 A rms) | 1.69 A at 100 kHz eq. | 2.67 A (100 kHz / 105 °C) / 1.20 | 1.58× | PASS |
| 22 | D3 SMAJ15A clamp peak power, C51 80uF/120uF × ESR 0.01/0.09 Ω | 0.0 W | 400 W (10/1000 µs) | — | PASS |
| 23 | solenoid clamp at C51 80uF/120uF × ESR 0.01/0.09 Ω: drain peak / TVS peak power | 35.0 V / 26 W | 48 V / 400 W | 13.0 V | PASS |
| 24 | scope buffer: phase margin, ≤ 300 pF + probe | 56.6° | ≥ 45° | +11.6° | PASS |
| 25 | scope buffer: solenoid divider input (12 V + flyback) | 3.18 V | ≤ 5.1 V | 1.92 V | PASS |
