# itlubs-bench v1.0 회로 시뮬레이션 (ngspice)

주문 전에 보드의 아날로그 경로 다섯 개를 ngspice 42로 시뮬레이션합니다. 넷리스트는 `hardware/kicad`의 회로도 값을 그대로 옮긴 것이고(`kicad-cli sch export netlist`로 뽑아 블록별로 손질), 참조 번호도 회로도와 같습니다.

```
hardware/sim/
  run.py              모든 코너를 돌리고 results/에 표, JSON, PNG를 씀 (아래 결과 블록도 갱신)
  simlib.py           ngspice 실행, 파라미터 치환, 모델 선택, 교차 시각 계산
  fetch_models.sh     TI 벤더 모델을 models/vendor/로 내려받음 (git에 넣지 않음)
  decks/closer_sense.cir   1. 클로저(TMUX1101 → R76 18 Ω) → A 노드 → 1/2 분압 → TLV3501 → SENSE1, J17 스코프 경로
  decks/motion.cir         2. 센서 MOTION → 케이블 → J13 → 1k → TLV3501 → MOTION, J17 경로
  decks/solenoid.cir       3. F3 → SS34 → C52 → 솔레노이드 → BUK9M15, 74AHCT1G125 게이트, SS34+SMAJ18A 클램프, JP5
  decks/rail12.cir         4. 어댑터 → 케이블 → J1 → F2 → D2 → +12V(C51, D3) → DRV8871 부하 + F3 솔레노이드 가지
  decks/scope_buf.cir      5. OPA365 버퍼 + R75 100R → 케이블/프로브, 루프 이득(AC)과 스텝 응답
  models/generic/     이 저장소에서 데이터시트 값으로 만든 모델 (커밋됨)
  models/vendor/      fetch_models.sh가 받는 TI 모델 (.gitignore)
  poll_error_budget.py 실 폴링레이트(1e6/(√12·σ))에 보드 측정 오차가 주는 치우침, 1–32 kHz와 high-bandwidth
                      장치(해석식 + 몬테카를로, 표준 라이브러리만) → results/poll_error_budget.md
  power_budget.py     +3V3 / +5V 전력 예산과 AMS1117 여유, v0.9 대비 v1.0(기준 기기) → results/power_budget.md
  results/            summary.md, results.json, *.png (summary_v09.md = 변경 전 값)
```

## 실행

```sh
sudo apt-get install ngspice          # 42 이상
python3 -m pip install numpy matplotlib
./fetch_models.sh                     # 선택: TI TLV3501, OPA365, TMUX1101 모델
python3 run.py                        # 약 4분(4코어). 벤더 모델이 있으면 교차 검증까지 하고 이 README의 결과 블록을 갱신
python3 run.py --generic --no-plots --check   # CI와 같음: 공개 모델만, 약 2–3분, 실패하면 종료 코드 1
python3 run.py --board v0.9           # 이 PR의 값 변경 전(R25/R26 100k, R74 1M, R76 없음) 결과 → results/summary_v09.md
```

CI(`.github/workflows/ci.yml`의 `sim` 잡)는 `--generic --no-plots --check`를 돌립니다. 벤더 모델이 필요 없습니다. 같은 잡이 `python3 power_budget.py --check`(즉시: AMS1117 Tj ≤ 110 °C, F1 전류 ≤ 1.12 A, +3V3 ≤ 0.5 A, 5.00 V 입력 여유 ≥ 1.3 V)와 `python3 poll_error_budget.py --check`(약 5초)도 돌립니다. poll_error_budget: 8 kHz와 16 kHz 균등 간격에서 치우침 2 % 이하, high-bandwidth 장치(마이크로프레임당 2–3 트랜잭션, 시간순 전달, 1024바이트 트랜잭션 약 17.8 µs + 펌웨어 재활성화 **가정값** 0.3–2 µs)가 서비스 주기 8 kHz의 0.9배 이상이고 명목 리포트율(16/24 kHz)의 0.8배 이하로 읽히는지. 리포트 시각 지연 분포(U(0.1, 1), U(0, 6.5) µs)도 실측 전 가정값입니다. `python3 -m unittest test_poll_error_budget`는 버스트 자리 계산을 확인합니다: 2–3 트랜잭션에서 위상 범위 양쪽 절반 모두 마이크로프레임의 리포트가 서로 다른 자리(오래된 것부터 0, 1, 2)에 들어가고, 위상이 지연 기준 추정값을 0.5 % 넘게 움직이지 않는지.

## 모델

| 부품 | 사용한 모델 | 비고 |
|---|---|---|
| TLV3501 | TI PSpice(SBOMBU5)로 교차 검증, 코너 스윕은 generic | TI 파일은 "All rights reserved", 재배포 허가 없음 → `fetch_models.sh`로 받음. generic과 차이: 누름 15 ns 이하, 뗌 2 % 이하(TI 모델의 1 mV 입력 오프셋) |
| OPA365 | TI(SBOC133, PSpice 문법)와 generic 둘 다 표에 | generic(SBOS365G typ: GBW 50 MHz, 25 V/µs, 개루프 출력 30 Ω)은 둘째 극을 보수적으로 둬 위상 여유가 TI 모델보다 10–16° 낮음 |
| TMUX1101 | generic(Ron 1.8/4.5 Ω @5 V, 3.7/9.5 Ω @3.3 V, tTRAN 12/17 ns, SCDS410D) | TI 모델(SCDM242)은 VDD 5 V ±2 %에서만 동작하고 Ron 코너가 없어, 5 V에서만 교차 검증(35 ns 이내) |
| BUK9M15-60E | generic VDMOS(RDS(on) 13 mΩ @5 V, Vth 1.7 V, Ciss 1.3 nF, Crss 70 pF) | Nexperia 사이트가 스크립트 다운로드를 막음(HTTP 403) |
| SMAJ15A/18A | generic 다이오드(VBR 최소/중간/최대, VC에서 동적 저항) | Littelfuse/Bourns 403 |
| SS34, BAT54, ESD9B5.0 | generic(Vf 곡선, Cj; ESD9B5.0 12.5 pF) | Diodes 403. ESD9B5.0 값은 onsemi 데이터시트 |
| DRV8871 | 모델 없음: VM에서 끌어가는 전류원(ITRIP에서 초핑, 켜짐 emon / 꺼짐 emoff, 또는 2 A DC). ITRIP은 A_ITRIP 59/64/69 kV ÷ R60 30 kΩ ± 1 % = 1.95/2.13/2.32 A, 켜짐 5–400 µs, 꺼짐 25 µs(50 % 듀티는 20/25/30 µs)로 스윕(`ITRIP_CASES`, `CHOP_TIMES`) | EM 부하가 불명이라 최악 경우로 둠 |
| 폴리퓨즈 F2/F3 | 저항(R1max) + 데이터시트 정격(1812L300/24SL, 1812L150/24GR, LCSC 데이터시트) | |

## 가정

- DUT 리드: 15 cm 꼰 선(L 100 nH, 50 mΩ), `gnd` 배선, B = DUT GND = 보드 GND(USB). DUT 노드: 풀업 10k/47k/100k를 1.8/3.3/5 V로(VSW는 5 V DUT일 때만 5 V), 커패시터 0/1/10/100 nF, 핀 10 pF.
- 코너: `fast` = Ron ×0.75, 0 °C, tpd 4 ns, 비교기 입력 부유 용량 1 pF / `typ` = 데이터시트 typ, 25 °C, 2 pF / `slow` = Ron 데이터시트 최대, 70 °C, tpd 10 ns, 5 pF.
- 지연은 CTRL1 50 % → SENSE1 50 %(TIM2_CH1 캡처 엣지). "고정 오프셋"은 typ 코너, C = 0, 3.3 V DUT 값이고 보드 상수로 빼면 되는 부분, "가변 오차"는 그 뒤 남는 폭입니다.
- MOTION: 센서 핀이 1 µs에서 5/50/300 ns 동안 풀다운을 켬(푸시풀 50 Ω, 또는 오픈 드레인 + 50k 풀업), 30 cm 꼰 선 10–150 pF.
- 솔레노이드: TSN0101B는 라벨상 12 V 1.2 A → 10 Ω. **인덕턴스는 라벨에 없어 5/15/50 mH로 스윕**합니다. 풀인 전류도 모르므로 0.6 A와 0.9 A(정격의 50 %, 75 %)까지의 시간을 냅니다. 플런저가 움직일 때의 역기전력은 넣지 않았습니다.
- 12 V: 어댑터 12 V, 출력 저항 0.1 Ω(약한 어댑터 0.3 Ω), 출력 470 µF, 1.5 m 케이블 1.2 µH. 핫플러그는 보드 커패시터가 방전된 상태에서 꽂음.
- 스코프: 1 m 동축은 100 pF 집중 또는 50 Ω 5 ns 전송선, 끝에 15 pF(10× 프로브) 또는 100 pF.

## 회로 변경 (이 PR)

| 부품 | v0.9 | 변경 | 이유 |
|---|---|---|---|
| R25, R26 (SENSE1 1/2 분압) | 100k / 100k | **330k / 330k** (0603WAF3303T5E, C23137) | 200k 분압이 DUT 풀업 100k와 나뉘어 열린 상태 노드가 **VDD의 67 %**(J17을 A에 끼우면 62 %)로, CMOS VIH(0.7·VDD)보다 낮았음. DUT가 뗌을 못 읽거나 불안정할 수 있음. 660k로 87 %(86 %) |
| R74 (스코프 버퍼 입력 풀다운) | 1M | **10M** (0603WAF1005T5E, C7250) | J17을 A에 끼우면 1M이 같은 노드에 더해짐(Astra 지적). 10M이면 노드 수준 변화 1 %p, 뗌 지연 변화 1.2 ms → 49 µs |
| **R76 (새 부품)**: U9 TMUX1101 pin 1과 CH1_A 사이 직렬 | 없음(TMUX가 A 노드에 직결) | **18 Ω 0402** (0402WGF180JTCE, C25084) | 5 V DUT의 100 nF 디바운스 커패시터를 닫을 때 TMUX1101 피크가 약 2.6 A로 Ipeak 300 mA를 넘었음. 18 Ω으로 272 mA(5.25 V DUT 레일, fast 코너, 저항 −5 %) |

R25/R26/R74는 값만 바꿨습니다(풋프린트 그대로). R76은 회로도에 새 넷 `/Closers/CL1_S`(U9.1–R76.1)로 넣고, PCB는 `hardware/kicad/tools/rework_closer_r76.py`로 U9 옆에만 국소 수정했습니다(CH1_A 스텁 4개와 비아 1개를 지우고 비아를 0.13 mm 옮김, R76을 R70과 R28 사이에 놓고 배선, R28 참조 번호를 R28 위로 이동). ULPI, USB 쌍과 다른 배선은 그대로이고, DRC는 오류 0, 미연결 0, 실크 경고 17개로 전과 같습니다. Gerber, 드릴, BOM, CPL, PDF, 렌더를 `make_fab.py`로 다시 만들었습니다.

R76 값 고르기: 요구는 22 Ω이었지만 시뮬레이션에서 22 Ω은 누름 가변 오차가 +5.53 µs로 5 µs 한계를 넘었습니다(Ron 최대 + 저항 + 100 nF의 RC가 지연에 그대로 더해짐). 20 Ω도 5 µs를 넘고, **18 Ω**이 피크 ≤ 300 mA와 가변 오차 < 5 µs를 함께 지키는 가장 큰 E 계열 값입니다.

| 항목 | R76 없음 (330k/10M, 직전 커밋 c5d984c) | 22 Ω | **18 Ω (채택)** |
|---|---|---|---|
| TMUX1101 피크(100 nF, 5.25 V DUT, fast 코너) | 2.68 A — **정격 초과** | 227 mA | 272 mA (한계 300 mA) |
| 누름 지연 범위(모든 코너, J17 off) | 0.22–2.6 µs | — | 0.222–5.481 µs |
| 누름 가변 오차(고정 오프셋 0.669 µs 뺀 뒤) | −0.45 / +1.96 µs | +5.53 µs — **FAIL** | −0.447 / +4.812 µs (한계 ±5 µs) |
| J17 on/off에 따른 누름 지연 변화 | 14 ns | — | 27 ns |

늘어난 몫은 100 nF DUT 커패시터가 있을 때뿐입니다(18 Ω × 100 nF ≈ 1.8 µs, 임계값까지 약 2 τ). 커패시터가 없거나 10 nF 이하인 DUT에서는 지연이 거의 같습니다. 18 Ω은 DUT 노드가 GND로 내려가는 깊이를 바꾸지 않습니다(5 V, 풀업 10k에서 약 10 mV).

R25/R26/R74 변경 전후(같은 스윕, R76 없음):

| 항목 | v0.9 (100k/100k, 1M) | 변경 후 (330k/330k, 10M) |
|---|---|---|
| 열린 노드 최저 수준(100k 풀업) | 62 % VDD — **FAIL** | 86 % VDD |
| 누름 지연 고정 오프셋 | 0.191 µs | 0.668 µs |
| 누름 가변 오차(오프셋 뺀 뒤) | −0.14 / +1.47 µs | −0.45 / +1.96 µs (한계 ±5 µs) |
| J17 on/off에 따른 누름 지연 변화 | 77 ns | 14 ns |
| J17 on/off에 따른 뗌 지연 변화 | 1221 µs | 49 µs |

대가로 비교기 입력의 분압 RC(165k × 수 pF)가 커져 누름 지연이 약 0.5 µs 늘고 폭이 0.5 µs 넓어졌습니다. 둘 다 5 µs 한계 안이며, 고정 부분은 보드 상수로 뺄 수 있습니다.

## 결과

<!-- results:begin -->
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
<!-- results:end -->

![closer latency](results/closer_latency.png)
![closer waveform](results/closer_wave.png)
![motion](results/motion_wave.png)
![solenoid](results/solenoid.png)
![12 V rail](results/rail12.png)
![scope step](results/scope_step.png)

## 해석과 남은 위험

- **클로저 피크 전류**: 직렬 저항이 없던 v0.9에서는 5 V DUT의 100 nF 디바운스 커패시터를 TMUX1101이 닫을 때 리드 인덕턴스와 Ron으로 정해지는 피크가 약 2.6 A였습니다(TMUX1101 Ipeak 300 mA 초과). **R76 18 Ω**을 넣어 피크가 259 mA(5 V), 5.25 V DUT 레일로 환산해 272 mA가 되었습니다(fast 코너, Ron ×0.75, R76 −5 %). 펄스 I²t는 0.07 A²·µs입니다. 대가로 100 nF DUT에서 누름 지연이 약 3 µs 늘지만, 가변 오차는 +4.81 µs로 5 µs 한계 안입니다(여유 0.19 µs이므로 R76을 더 키우면 안 됨).
- **뗌 지연**은 DUT 자신의 RC(풀업 × 노드 C)가 대부분입니다(100k × 100 nF면 수 ms). SENSE1은 노드가 약 0.9 V를 지날 때 떨어지므로 DUT의 0.7·VDD보다 먼저(또는 1.8 V DUT에서 1 µs 이내) 엣지를 봅니다.
- **F3**: 솔레노이드를 가드 한계(500 ms 켜짐 / 1 ms 꺼짐)로 계속 돌리면 RMS 1.18 A로, 40 °C에서의 유지 전류 1.23 A와 거의 같습니다(50 °C 1.09 A). 펌웨어 0.11.6부터는 솔레노이드 한계(1회 100 ms, 이동 듀티 20 %, `hardware/README.md` 4.1)가 이런 구동을 받지 않아 F3 RMS는 1.18 A × √0.2 = 0.53 A 이하입니다(유지 전류의 43 %). 0.11.5까지의 기본 예시 `SOLRUN 300 150`(50 %, 0.83 A)은 0.11.6에서 거부되고, 지금 기본(`SOLRUN 300 50`, 16.7 %)은 약 0.48 A입니다. 이 값들은 명목값의 장시간 평균 추정입니다. 코일이 데워지면 저항이 올라 전류가 줄어듭니다.
- **C51 리플**: C51 전류의 스펙트럼을 데이터시트 주파수 구간별로 나눠 정격 주파수(100 kHz)로 환산합니다(√Σ(I/k)²). 검사는 ITRIP × 초핑 시간 × C51 코너의 최악이 정격의 1.2배 이상이어야 통과합니다. PM101M025E077PTR은 최악(2.32 A, 20/20 µs, 80 µF·10 mΩ) 1.69 A 환산 / 2.67 A = 1.58배, 리뷰 1차의 하이브리드는 0.93배였습니다.
- **핫플러그**: 피크와 I²t를 경우별로 따로 적습니다(최대 피크 47.2 A, 0.1 Ω·1.2 µH, 반치폭 34 µs; 최대 I²t 0.077 A²s, 0.05 Ω·2.5 µH). 접점이 닫히는 시각(10 µs)은 펄스 폭이 아닙니다. 잭을 먼저 꽂고 어댑터를 켜면 이 펄스가 없습니다.
- **F2**: 솔레노이드 + EM 2.13 A를 동시에 계속 켜면 2.78 A로 40 °C 유지 전류(2.45 A)를 넘지만, EM은 펌웨어 가드로 500 ms까지만 켜집니다. 폴리퓨즈는 6 A에서도 트립에 초 단위가 걸립니다.
- **솔레노이드 인덕턴스와 풀인 전류**는 가정입니다(5–50 mH, 0.6–0.9 A, `tech-debt-tracker.md`). 받은 뒤 재야 합니다. 실제 값으로 `run.py`의 `study_solenoid` 목록을 바꾸면 됩니다.
- **스코프 버퍼**: 케이블 용량이 커질수록 R75가 격리해 위상 여유가 오히려 커집니다(최소는 부하 없음에서 약 53°). 1 nF처럼 긴 케이블에서는 화면의 상승 시간이 135 ns로 무뎌집니다(측정 노드에는 영향 없음).
