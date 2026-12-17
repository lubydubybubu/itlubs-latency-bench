# itlubs-bench 측정 보드 v0.8

오너가 지금 쓰고 있는 **STM32H743 측정 보드**(이하 '현행 보드')를 v0.7 기준선으로 삼아, 같은 구조와 측정 방식을 유지하면서 재작업(bodge) 흔적이 가리키는 문제를 고친 **v0.8** 설계 문서입니다. KiCad 9 회로도, STM32H743 펌웨어 골격, `web/benchmark`의 H743 프로토콜 어댑터를 함께 둡니다.

> **실보드 검증 미완료.** 이 문서의 회로도, 펌웨어, 웹 어댑터는 ERC, 넷리스트 대조, 펌웨어 빌드, 호스트 테스트, 페이지 스크립트 검사까지만 거쳤습니다. 실제 보드(현행 H743 보드 또는 v0.8 PCB)에서 USB 열거(장치 모드와 DUT 호스트 모드), 타이머 캡처, 클로저, 솔레노이드 구동, STOP 확인 응답, 측정값을 확인하는 물리 검증은 아직 하지 않았습니다(DUT 호스트 캡처의 확인 항목은 4.3.6).

```
hardware/
  README.md                  이 문서
  kicad/
    itlubs-bench.kicad_pro   프로젝트 (ERC 설정 포함)
    itlubs-bench.kicad_sch   루트 시트 (하위 시트 6개)
    power.kicad_sch          CONTROL USB 5 V → 3.3 V, VSW, VTH/VTHM, 12 V 잭 (EM OUT용)
    mcu.kicad_sch            STM32H743VIT6 코어, HSE 25 MHz, SWD, LED, MARKER
    usb.kicad_sch            CONTROL(FS CDC), HS 포트(USB3300 ULPI + FSUSB42: HS HID / DUT 호스트)
    closers.kicad_sch        직결 클로저 4채널, CONTACT, PC IN, MOTION 입력
    em.kicad_sch             EM OUT H-브리지 (원래 보드와 같음, 지그에서의 용도 불명 = 선택)
    sol.kicad_sch            센서 지그 솔레노이드: SOL12V 입력, 로우사이드 N-MOSFET, 클램프, 구동 시작 감지
    itlubs-bench.kicad_pcb   4층 PCB (배치, 배선 완료. 6장)
    itlubs-bench.kicad_dru   추가 DRC 규칙 (USB 쌍-채움, Closer-12 V 간격)
    sym-lib-table, fp-lib-table   KiCad 표준 라이브러리만 참조
    tools/gen_schematic.py   회로도 초기 생성 스크립트
    tools/build_pcb.py       PCB 배치, 넷 클래스, 스택업 (parts.py: LCSC 품번, pcb_template.kicad_pcb: 외곽선)
    tools/route_pcb.py       중요 넷 스크립트 배선 + Freerouting 2단계
    tools/repair_route.py    남은 미연결을 그리드 A* 배선으로 마무리
    tools/finish_pcb.py      GND 채움, 스티칭 비아, 실크 (--silk-only: 실크만 다시)
    tools/closer_terminals.py   배선된 보드에서 J7–J10을 2핀으로 바꾸고 JP6–JP9 추가 (부분 수정)
    tools/review_fixes.py    레이아웃 리뷰 반영 (패드 밖 비아, USB HS 기준면, EM 출력 경로)
    tools/check_via_in_pad.py   CI: SMD 패드에 걸친 비아 검사
    tools/check_ulpi.py      CI: ULPI 길이, USB HS B.Cu 구간 기준면 검사
    tools/make_fab.py        fab/ 생성 (Gerber, 드릴, JLC BOM/CPL, PDF, 렌더, DRC)
    fab/                     JLCPCB 제조 파일 (6.6)
firmware/h743/               STM32CubeH7 HAL + ST USB 디바이스 라이브러리, PlatformIO (pio run)
web/benchmark/index.html     기존 측정 페이지 + H743 프로토콜 어댑터
```

**오너 결정 사항** (이 문서의 전제)
- 측정 UI는 **웹 페이지**(`web/benchmark`, Web Serial)뿐이고 결과는 itlubs API에 저장합니다. **PC용 네이티브 헬퍼 앱은 두지 않습니다.**
- 모든 타임스탬프는 **보드의 타이머 하나**로 찍습니다. PC 시계와 PC 시간 동기는 측정 경로에 없습니다.
- 측정은 **PC 한 대**로 하고, XLAT처럼 **장치 자체의 성능**만 봅니다. 측정 대상 마우스/키보드(DUT)는 보드의 HS 포트(DUT 쪽 USB-A, USB3300 ULPI, FSUSB42를 DUT 쪽으로)에 꽂고, **보드가 USB 호스트**가 되어 HID 리포트를 자기 µs 타이머로 찍습니다(4.3). PC Raw Input, PC 쪽 네이티브 헬퍼, 두 번째 PC는 쓰지 않습니다. 같은 PC는 CONTROL CDC 포트로 `web/benchmark`만 돌립니다.
- 클릭과 키는 **직결**(스위치 접점 양단에 선을 연결하고 보드가 전기적으로 닫음)로 측정합니다. 솔레노이드로 버튼을 누르지 않습니다.
- 센서 지그는 **솔레노이드가 판을 움직입니다**(오너 정정: 지그의 `TSN0101B 12VDC 1.2A`는 전자석이 아니라 12 V 푸시풀 솔레노이드). 그래서 원래 보드처럼 솔레노이드 구동 채널(`SOL12V`, `SOL GATE`)을 둡니다.
- `EM OUT` H-브리지는 원래 보드와 같이 두지만, 지그에서 무엇을 구동했는지는 **불명**이라 선택 사항입니다.
- `web/benchmark`는 다시 만들지 않고, 보드 프로토콜만 추가해 같은 통계, 차트, 표, CSV가 나오게 합니다.

---

## 1. 기준선: 현행 STM32H743 보드

사진 한 장(앞면)으로 판독했습니다. 오너에게 이 보드의 설계 파일과 펌웨어는 없습니다. **[확실]**은 실크나 마킹으로 직접 읽은 것, **[추정]**은 배치와 배선으로 짐작한 것, **[불명]**은 사진만으로는 알 수 없는 것입니다.

### 1.1 부품과 커넥터

| 위치 / 실크 | 판독 | 확실도 |
|---|---|---|
| 중앙 LQFP-100 `STM32H743VIT6` | 메인 MCU (Cortex-M7, 최대 480 MHz, OTG_HS + OTG_FS) | **[확실]** 마킹 |
| USB-C `CONTROL` | PC 쪽 제어 포트. 웹 UI와 Web Serial(CDC)로 통신하는 것으로 봅니다. MCU의 OTG_FS(PA11/PA12)에 연결된 것으로 추정합니다. | 커넥터 [확실], 기능 [추정] |
| USB-C `HS HID` + 옆의 QFN | QFN은 USB HS ULPI PHY(USB3300/USB3320 계열)로 보입니다. 보드 자체가 PC에 **HS HID 장치로 열거**되어 클릭/움직임 리포트를 직접 만들어 보냅니다(오너 설명과 일치). | 커넥터 [확실], PHY 품번 [불명] |
| DC 잭 2개 (`12V C+`, `12V RST`), `SOL12V` / `SW` 단자, 큰 전해 커패시터 | 12 V 입력 두 개와 솔레노이드 12 V 출력(`SW` = 로우사이드 스위치 출력)입니다. | [추정] |
| 인덕터 `4R7`, 노란 퓨즈(`1A`로 보임), DPAK, SMA/SMB 다이오드 여러 개 | 12 V → 5 V 벅 컨버터와 입력 보호로 보입니다. | [추정] |
| TI H-브리지 + 패드 `IN1`, `IN2`, `SLEEP`, `VREF`, `CS`, `COIL A`, `COIL B` | DRV887x 계열 브러시드 모터 드라이버로 보입니다(nSLEEP, VREF, 전류 감지 핀이 있는 계열). `EM OUT OUT1/OUT2` 단자를 구동합니다. 실크 **`NO GND CLIP`**: H-브리지 출력이라 어느 쪽도 GND가 아니므로 접지 클립을 물리면 안 된다는 경고입니다. | 드라이버 [추정], 경고 [확실] |
| 큰 축형 다이오드(`5A`급 마킹) | `CONTACT` 단자 근처. 솔레노이드나 전자석의 프리휠 또는 역접 보호로 보입니다. | [추정] |
| `CONTACT` (SIG, GND) 단자 | DUT 스위치 노드를 감지하는 입력(XLAT 방식 트리거)입니다. | [추정] |
| `SENS OUT` A/B, `CLICK OUT` A/B 단자 | 절연된 스위치 출력(직결 '클로저'). `CLICK OUT`은 마우스 버튼, `SENS OUT`은 센서 경로 시험용 두 번째 채널로 보입니다. | [추정] |
| `PC IN` (GND, SIG) 단자 + 실드 케이블 | 외부 기준 입력입니다. 사진에서는 실드된 2심 케이블이 연결되어 있고, `MOT` 패드에서 흰 선이 이 단자 쪽으로 이어집니다. | 단자 [확실], 용도 [추정] |
| MCU 옆 TSSOP, 마킹 `MUX4511`과 비슷함 | 아날로그 멀티플렉서/스위치로 보입니다(감지 입력 선택 또는 클로저용). | [불명] |
| 테스트 패드 `SWDIO`, `NRST`, `BOOT0`, `GND`, `CLK` | SWD 디버그와 부트 | **[확실]** |
| 테스트 패드 `MOT`, `CONTACT`, `CLICK`, `SENS`, `MARKER`, `PC END`, `SOL GATE`, `VM`, `VM RST`, `2V2`, `12V`, `5V`, `VDDA` | 각 신호의 측정점입니다. `MOT` = 센서 MOTION 입력, `MARKER` = 동기 펄스 출력, `PC END` = PC 쪽 종료 신호, `SOL GATE` = 솔레노이드 FET 게이트, `VM`/`VM RST` = 모터 드라이버 전원과 리셋, `2V2` = 기준 전압(감지 임계값용으로 추정)입니다. | 실크 [확실], 기능 [추정] |
| 택트 스위치 (`CLICK` 패드 옆) | 사용자 버튼 또는 수동 클릭 | [추정] |
| 보드 | 4층 이상(HS USB와 ULPI 배선이 있음), 3D 프린트 받침대, M3 홀 4개 | 층수 [추정] |

### 1.2 블록 다이어그램 (추정)

```mermaid
flowchart LR
  PC1[PC: 웹 UI<br/>Web Serial] <-- USB FS<br/>CONTROL --> MCU[STM32H743VIT6]
  MCU -- ULPI --> PHY[HS PHY] -- USB HS<br/>HS HID --> PC2[PC: 입력 경로 측정 대상]
  J12[12 V 잭] --> BUCK[벅 4R7] --> V5[5 V / 3.3 V]
  J12 --> SOL[SOL GATE FET] --> SW[SOL12V / SW]
  J12 --> HB[TI H-브리지] --> EM[EM OUT<br/>NO GND CLIP]
  MCU --> CL[CLICK OUT / SENS OUT<br/>절연 클로저]
  CONTACT[CONTACT 입력] --> MCU
  PCIN[PC IN 입력] --> MCU
  MOT[MOT 패드] -. 재작업 선 .-> PCIN
```

### 1.3 이 보드로 가능한 측정 모드

1. **직결 클릭/키 지연**: `CLICK OUT`(또는 `SENS OUT`)으로 DUT 스위치를 닫고, `CONTACT`로 스위치 노드의 실제 엣지를 감지합니다.
2. **보드가 만든 HID 입력**: 보드가 HS HID 장치로 PC에 직접 클릭/움직임 리포트를 보냅니다. **실제 마우스 없이** PC 쪽 경로(OS, 게임, 화면)를 측정할 수 있습니다.
3. **센서(움직임) 지연**: 지그의 솔레노이드를 `SOL12V/SW`(`SOL GATE` FET)로 구동해 판을 밀고, 센서의 MOTION 핀(`MOT`)과 PC가 받은 움직임 리포트로 시간을 잽니다(3장).
4. **`EM OUT` H-브리지**: 지그에서의 용도는 불명입니다(선택).

### 1.4 재작업 흔적이 가리키는 문제

| 흔적 | 위치 | 해석 [추정] | v0.8 대응 |
|---|---|---|---|
| 스루홀 저항 1 | `SOL GATE`/`PC END` 옆 TSSOP의 핀 사이 | 게이트 드라이버나 레벨 변환기의 설정 저항(풀업/풀다운) 누락 또는 값 오류 | 솔레노이드 채널 유지. 게이트를 74AHCT1G125(5 V) + 22 Ω으로 구동하고 SOL_IN과 게이트에 각각 100 kΩ 풀다운. 다른 출력도 모두 100 kΩ 풀다운 |
| 스루홀 저항 2 | MCU 아래, `GND` 패드와 `VDDA` 근처 | 아날로그 기준(VDDA/VREF+) 또는 감지 임계값 분압의 값 수정 | VDDA를 페라이트 + 1 µF/100 nF로 분리하고, 감지 임계값을 별도 분압(VTH, VTHM)으로 고정 |
| 스루홀 저항 3 | `SENS OUT` 근처 소형 IC와 `VDDA` 패드 사이 | 클로저(포토MOS 등) LED 전류나 감지 입력 바이어스 수정 | 클로저를 TMUX1101 아날로그 스위치로 바꾸고 포토MOS는 저항 포함 옵션으로 둠 |
| 스루홀 저항 4 | H-브리지 옆 `CS` 패드 | 전류 감지/제한 저항 값 변경 | DRV8871의 ILIM 저항 하나로 전류 제한을 정하고 값을 문서화 |
| 흰 선: `MOT` 패드 → `PC IN` 단자 | 위쪽 | **센서 MOTION 입력 전용 단자가 없어** PC IN 단자를 빌려 쓴 것 | **MOTION 전용 입력** 추가(고임피던스, 짧은 GND 쌍, 하드웨어 입력 캡처) |
| 검은 선: `GND`/`CLK` 패드 → 오른쪽 | 위쪽 | 위 MOTION 선의 GND 귀선으로 보임 | MOTION 커넥터에 SIG/GND 쌍으로 포함 |
| 측정 결과가 PC Raw Input 캡처 (`...brawinput...` 파일) | — | 보드에 **USB 호스트가 없어** DUT 리포트를 보드에서 잡을 수 없음 | HS 포트를 **듀얼 롤**(HS HID 장치 / DUT 호스트)로 만듦 |

---

## 2. v0.8 설계

### 2.1 구조

```mermaid
flowchart LR
  W[web/benchmark<br/>Web Serial] <-- USB FS CDC<br/>CONTROL --> MCU[STM32H743VIT6<br/>TIM2 200 MHz 64비트]
  MCU -- ULPI --> PHY[USB3300] --> MUX{FSUSB42}
  MUX -- HSD1 --> HID[USB-C HS HID<br/>보드가 만든 입력 → PC]
  MUX -- HSD2 --> DUT[USB-A DUT<br/>보드가 호스트: 리포트 캡처]
  MCU -- CTRL1..4 --> CL[TMUX1101 클로저 x4<br/>옵션: 포토MOS] -- A/B --> SWN[DUT 스위치 접점]
  SWN -- A 노드 --> CMP1[1/2 분압 + TLV3501] -- SENSE1..4 --> MCU
  MOTION[MOTION 입력<br/>센서 pin 9/3] --> CMP2[1k + TLV3501<br/>VTHM 0.89 V] -- TIM2_CH3 --> MCU
  CONTACT[CONTACT] --> CMP1
  PCIN[PC IN] --> CMP1
  MCU -- SOL_IN --> SD[74AHCT1G125 → BUK9M15-60EX<br/>로우사이드] --> SOLO[SOL OUT → 지그 솔레노이드]
  SOLO -- SW 분압 --> SS[SOL_SENSE: 구동 시작] --> MCU
  MCU -- IN1/IN2 --> HB[DRV8871] --> EMO[EM OUT<br/>용도 불명, 선택]
```

현행 보드와 같은 구성(MCU, FS 제어 포트, HS 포트, 클로저, 입력 단자, 솔레노이드 출력, EM 출력)을 유지하고 다음을 바꿉니다.
1. **HS 포트 듀얼 롤**: USB3300 PHY 하나를 FSUSB42 USB 2.0 스위치로 두 커넥터에 나눕니다. HS HID 모드에서는 보드가 PC에 HS HID 장치(8 kHz, bInterval 1)로 보이고, DUT 호스트 모드에서는 DUT(마우스, 키보드, 무선 동글)를 보드가 직접 받아 **리포트 도착 시각을 보드 타이머로 찍습니다**(XLAT 방식). STM32H743에는 HS 컨트롤러가 하나뿐이라 두 역할을 동시에 할 수는 없고, 측정 모드마다 전환합니다.
2. **MOTION 전용 입력**과 하드웨어 입력 캡처(3장).
3. **클로저를 아날로그 스위치로**: ns 단위 턴온, 양방향(공통 GND형, 매트릭스형 모두), 포토MOS는 옵션.
4. 모든 감지 입력을 같은 비교기 전단(TLV3501, 히스테리시스)으로 통일하고, 임계값을 분압으로 고정합니다.
5. 12 V 벅을 뺍니다. 로직은 CONTROL USB 5 V로 동작합니다. 솔레노이드는 원래 보드처럼 별도 `SOL12V` 입력을 쓰고(2.6), 12 V 잭은 EM OUT H-브리지용입니다.

### 2.2 MCU와 타임베이스

- **STM32H743VIT6 (LQFP-100)** 유지. 펌웨어 골격은 400 MHz(VOS1, HSE 25 MHz)로 설정했습니다.
- **타임베이스**: TIM2(32비트)를 200 MHz(5 ns)로 자유 동작시키고 오버플로를 세어 64비트로 확장합니다. 모든 이벤트가 이 시계 하나로 찍힙니다.
- **하드웨어 입력 캡처**(엣지 순간에 카운터가 하드웨어로 래치되므로 인터럽트 지연이 결과에 들어가지 않음): TIM2_CH1 PA15 = SENSE1(CLICK), TIM2_CH2 PA1 = SENSE2, **TIM2_CH3 PA2 = MOTION**.
- 나머지 입력(SENSE3 PA0, SENSE4 PD14, CONTACT PD12, PC_IN PD13)은 TIM5_CH1, TIM4_CH1–3에 배치했습니다. 골격에서는 EXTI 진입 시 TIM2 카운터를 읽고(1 µs 미만), 다음 단계에서 TIM2에 동기화한 TIM4/TIM5 캡처로 옮깁니다.
- ULPI: CK PA5, D0 PA3, D1 PB0, D2 PB1, D3 PB10, D4 PB11, D5 PB12, D6 PB13, D7 PB5, STP PC0, **DIR PC2_C, NXT PC3_C**. LQFP-100에서 PC2_C/PC3_C는 SYSCFG 아날로그 스위치를 닫아야 디지털 기능이 연결됩니다(펌웨어 `HAL_SYSCFG_AnalogSwitchConfig`).

### 2.3 직결 클로저 (4채널: CLICK, SENS, KEY1, KEY2)

| 방식 | 턴온 | 양방향 | 절연 | 비고 |
|---|---|---|---|---|
| 포토MOS (AQY21x, CPC1017N 급) | 0.1–1 ms, LED 전류와 온도에 따라 변함 | 예 | 예 | 현행 보드 방식 |
| 고속 포토릴레이 | 수십–수백 µs | 예 | 예 | 데이터시트로 확인 필요 |
| 포토트랜지스터 커플러 (PC817 급) | 3–20 µs | 아니요 | 예 | 역병렬 2개가 필요하고 Vce(sat)이 남음 |
| **아날로그 스위치 TMUX1101** | **수십 ns** | **예** | 아니요(GND 공통) | **기본값** |

- 시작 시각은 **스위치 노드에서 직접** 잽니다(SENSE). 따라서 소자의 턴온 지연과 지터는 결과에 들어가지 않습니다. 아날로그 스위치를 기본으로 한 이유는 속도보다 **양방향성과 매트릭스 키보드 대응**(아래) 때문입니다.
- DUT는 DUT 호스트 포트나 같은 PC를 통해 이미 GND를 공유하므로 절연의 이득이 작습니다. 특수한 경우를 위해 채널마다 CPC1017N + 220 Ω 자리를 DNP로 둡니다.
- 단자: 채널당 **2핀 5.08 mm**(KF128-5.08-2P C474952, J14/J15와 같은 부품). A = 스위치 **입력(신호) 단자**(DUT가 풀업/스캔하는 노드, SENSE가 보는 쪽), B = 스위치 **GND 단자**(공통 GND형) 또는 반대쪽(VCC형, 매트릭스). 클로저 출력(TMUX1101, 옵션 CPC1017N)은 A와 B 사이에만 걸립니다. VSW 점퍼로 3.3 V / 5 V DUT 로직을 고릅니다.
- **v0.8 초안의 G 핀(3번)을 뺀 이유**: G는 보드 GND 그 자체였고(`closers.kicad_sch`에서 J7–J10 3번 = GND), 클로저 경로에는 쓰이지 않았습니다. 하는 일은 DUT GND와 보드 GND를 묶어 **SENSE 비교기(A 노드를 보드 GND 기준 1/2 분압으로 봄)와 TMUX1101(A/B가 0 V–VSW 안이어야 함)에 기준을 주는 것** 하나입니다. 유선 DUT는 보드의 DUT 포트(또는 같은 PC)로 GND가 이미 공통이라 G가 필요 없습니다. 보드와 GND가 이어지지 않는 DUT(배터리로 도는 무선 마우스: 동글만 DUT 포트에 꽂힘)만 기준이 필요하고, 그 경우 공통 GND형 배선에서 B 리드가 바로 마우스 GND이므로 **채널마다 둔 솔더 점퍼 `JP6`–`JP9`(B=GND, 기본 열림)를 납으로 이어** B를 보드 GND에 묶습니다. 예전 G 리드와 같은 연결입니다. VCC형과 매트릭스 배선에서는 B가 VCC나 스캔 선이므로 점퍼를 **잇지 않습니다**(DUT 전원/스캔 선 단락). 무선 DUT를 VCC형이나 매트릭스로 잴 일이 있으면 DUT GND를 `CONTACT`/`PC IN` 단자(J11/J12)의 GND 핀이나 점퍼의 GND 쪽 패드에 따로 잇습니다(4.4.2).
- **감지**: A 노드 → 100k/100k 분압 → TLV3501(+ 0.42 V 기준, 1 MΩ 히스테리시스). DUT 쪽 임계값은 약 0.84 V라 1.8/3.3/5 V 로직에서 모두 동작합니다.
- **극성과 배선**: 채널마다 배선(`gnd`/`vcc`/`matrix`)을 정하고, 펌웨어는 그 배선에서 닫힘(누름)/열림(뗌) 쪽으로 가는 **첫 SENSE 엣지**를 온셋으로 씁니다. 공통 GND형(대부분의 마우스 버튼)은 그 엣지가 실제 닫힘 시각입니다. 공통 VCC형은 극성이 반대입니다. **매트릭스 키보드**는 읽기 선이 스캔 선이 구동될 때만 LOW가 되므로, 누름 온셋은 클로저가 닫힌 뒤 **키보드가 그 키를 볼 수 있는 첫 스캔**이고(`onset_us` = 스캔 대기), 뗌은 노드에서 보이지 않아 클로저 명령 시각을 씁니다. 리드 연결과 한계는 4.4.

### 2.4 USB

| 포트 | 연결 | 용도 |
|---|---|---|
| CONTROL (USB-C) | OTG_FS PA11/PA12, 내장 FS PHY, USBLC6-2SC6, CC 5.1 kΩ | CDC(Web Serial). 보드 전원(5 V, 폴리퓨즈 1.5 A) |
| HS HID (USB-C) | USB3300 → FSUSB42 HSD1, CC 5.1 kΩ, VBUS는 분압해 PD0으로 감지만 함 | 보드가 HS HID 장치(부트 마우스 리포트, bInterval 1 = 125 µs) |
| DUT (USB-A) | USB3300 → FSUSB42 HSD2, TPS2051C(0.5 A, EN = PHY CPEN, FLT → PE3), 150 µF | 보드가 DUT의 호스트. HS/FS/LS 모두 가능 |

HS 배선(ULPI 12가닥 60 MHz, D+/D− 90 Ω)과 연속된 GND면 때문에 PCB는 4층(F.Cu / GND / PWR / B.Cu)입니다.

### 2.5 전원

- CONTROL VBUS → 폴리퓨즈 → +5V → AMS1117-3.3 → +3V3. 예상 부하는 MCU 약 200 mA, PHY 약 50 mA, 비교기와 스위치 수 mA, DUT VBUS 최대 500 mA입니다.
- 12 V 잭(센터 +) → 폴리퓨즈 2 A → SS34 역접 보호 → SMAJ15A → 330 µF/35 V → DRV8871 VM. **EM OUT을 쓸 때만** 필요합니다.
- `SOL12V` 단자(+, GND) → 폴리퓨즈 1.5 A → SS34 역접 보호 → SMAJ15A → 220 µF/25 V → 솔레노이드. 헤더 `SOL<-12V`(기본 개방)를 꽂으면 12 V 잭에서 공급합니다.
- VTH(0.42 V)와 VTHM(0.89 V)은 +3V3 분압 + 100 nF로 만듭니다.

### 2.6 솔레노이드 구동 (`sol.kicad_sch`)

원래 H743 보드의 `SOL12V` 단자, `SOL GATE` 패드와 그 옆 파워 MOSFET에 해당하는 채널입니다. 지그의 솔레노이드(TSN0101B, 12 V, 1.2 A, 약 10 Ω)가 판을 센서 아래로 밉니다.

| 부분 | 구성 | 이유 |
|---|---|---|
| 입력 | `SOL12V` 단자 → 폴리퓨즈 1.5 A(1812) → SS34 → SMAJ15A, 220 µF + 100 nF | 1.2 A 연속 전류, 역접과 과전압 보호. 헤더 `SOL<-12V`로 12 V 잭 공급도 가능 |
| 출력 | `SOL OUT` 단자(1 = +12 V, 2 = SW) | 솔레노이드를 +12 V와 SW 사이에 연결(로우사이드) |
| 스위치 | BUK9M15-60EX(60 V, 로직 레벨, 5 V에서 13 mΩ, LFPAK33) | 1.2 A에서 손실 약 20 mW. 60 V라 빠른 감쇠 클램프 전압을 견딤 |
| 게이트 | SOL_IN(PE13, 3.3 V) → 74AHCT1G125(+5 V, TTL 입력) → 22 Ω → 게이트, 게이트 100 kΩ 풀다운, SOL_IN 100 kΩ 풀다운 | Rds(on)이 정해진 5 V로 구동. 리셋이나 전원 투입 중에는 꺼진 상태 |
| 클램프 | SW → SS34 → SMAJ18A → SOL_12V, SMAJ18A 양단 점퍼 `SLOW DECAY` | 점퍼 끼움(기본): 일반 프리휠(느린 감쇠, Vds ≈ 12.5 V). 점퍼 뺌: 빠른 감쇠(Vds ≈ 12 + 29 + 0.5 ≈ 42 V < 60 V), 판이 더 빨리 풀림 |
| 구동 시작 감지 | SW → 33k/10k 분압(12 V → 2.8 V) → BAT54S로 +3V3/GND 클램프 → SOL_SENSE(PD15, TIM4_CH4 예정, 골격은 EXTI15 + TIM2) | FET가 켜져 SW가 떨어지는 순간을 하드웨어로 찍음 = **솔레노이드 구동 시작** |
| 테스트 패드 | `SOL GATE`, `SOL SW` | 원래 보드와 같은 측정점 |

솔레노이드는 버튼을 누르는 데 쓰지 않습니다(버튼은 직결 클로저).

### 2.7 EM OUT H-브리지 (`em.kicad_sch`)

원래 보드의 `EM OUT`(OUT1/OUT2, `NO GND CLIP`)을 DRV8871로 그대로 둡니다. 지그에서 무엇을 구동했는지는 **불명**이라 선택 사항이며, 측정 실행(`SOLRUN`)은 이 출력을 쓰지 않습니다. 펌웨어에서는 `EMOUT FWD|REV|OFF`로 수동 구동만 할 수 있고, `STOP`은 항상 이 출력도 끕니다.

---

## 3. 센서(움직임) 지연 모드

### 3.1 지그 (오너 사진과 영상)

- 껍데기를 벗긴 마우스 PCB를 3D 프린트 바이스 지그에 고정합니다. 센서 아래에 미끄럼판이 있고, **12 V 푸시풀 솔레노이드**(라벨 `TSN0101B`, 12 VDC, 1.2 A)가 판을 밀어 센서 아래 표면을 움직입니다(**솔레노이드가 판을 움직임**). 솔레노이드는 보드의 `SOL OUT`(로우사이드 FET, 2.6)으로 구동합니다.
- 빨간 클립(2심 케이블)은 **센서 pin 3(GND)과 pin 9(MOTION)**에 물립니다(오너 확인). 지그의 센서는 PixArt PAW3950이며 PAW3395와 핀 배치가 같습니다. MOTION은 평소 HIGH이고 움직임을 감지하면 LOW로 내려가는 출력입니다(PAW3395 기준, 엣지 수백 ns).

### 3.2 측정 순서와 세 시각

```
솔레노이드 구동 시작 (t_drive) ──▶ MOTION 하강 (t_motion) ──▶ HID 리포트 (t_rpt, DUT 움직임 리포트)
        └─ 기계 이동 + 센서 감지 ─┘   └──── 마우스 MCU + USB ────┘
```

| 값 | 식 | 의미 | 웹 표 열 |
|---|---|---|---|
| latency (응답 시간) | t_rpt − t_motion | 센서가 움직임을 알린 뒤 리포트가 나오기까지: **마우스 MCU 처리 + 폴링 대기 + USB** | 응답 시간, CSV 2열 |
| motion | t_motion − t_drive | 솔레노이드 구동 시작부터 센서 감지까지: 솔레노이드와 판의 기계 지연 + 센서 감지 시간 | `MOTION 추가 falling` |
| total | t_rpt − t_drive | 전체 | 총 시간 |

예시 파일(110개, latency 520–2130 µs, 평균 1566 µs, 중앙값 1548.5 µs)은 평균 근처에서 약 1.6 ms 폭으로 퍼져 있어, 1 kHz 폴링 장치의 폴링 대기(0–1 ms)가 latency에 그대로 들어 있는 모양입니다.

### 3.3 MOTION 입력 회로

- 2.54 mm 2핀 헤더(SIG, GND). **SIG와 GND를 짧게 꼬아** 클립까지 연결합니다(현행 보드의 재작업 선을 대체).
- **고임피던스**: 1 kΩ 직렬 + TLV3501 입력(풀업, 풀다운, 분압 없음). 센서 출력에 거의 부하를 주지 않습니다. ESD9B5.0ST5G로 보호합니다.
- **임계값 0.89 V**(VTHM), 1 MΩ 히스테리시스. 1.8 V와 3.3 V 센서 로직 모두에서 동작하고 3.3 V를 넘지 않습니다.
- 비교기 출력은 노드가 LOW일 때 HIGH이므로, MOTION 하강은 MCU 입력의 상승 엣지입니다. **TIM2_CH3 하드웨어 캡처**로 5 ns 단위로 찍습니다.

### 3.4 솔레노이드 구동 타이밍

- 명령 `SOLRUN <interval_ms> <duration_ms> <count>`: interval마다 `duration` 동안 솔레노이드를 켜고(SOL_IN = 1), 끝나면 꺼서 스프링이 판을 되돌립니다. 예시 파일의 설정은 300 ms / 150 ms / 110회입니다. `EMRUN`은 예전 웹 페이지와의 호환용 별칭이며 똑같이 **솔레노이드**를 구동합니다(EM OUT이 아님).
- **t_drive(구동 시작)**: SOL_SENSE에서 SW가 떨어지는 엣지(하드웨어로 본 FET 턴온)를 씁니다. 그 엣지를 못 보면 게이트 명령 시각(SOL_IN GPIO 쓰기와 같은 임계 구역에서 찍음)을 씁니다. `RES`의 `drive=sense|cmd`가 어느 쪽인지, `drive_us`가 명령부터 감지 엣지까지의 시간을 알려 줍니다. `MARKER` 출력이 게이트 명령을 따라갑니다(로직 분석기 확인용).
- 결과 플래그(4.3.4, 모든 측정 모드 공통): 0 = 리포트를 잡음, 1 = 다음 구동까지 MOTION 하강 없음, 2 = MOTION 뒤 움직임 리포트 없음, 3 = DUT가 열거되어 있지 않음, 4 = MOTION과 리포트 사이에 리포트를 잃었을 수 있음. 0이 아닌 행의 latency 칸은 측정값이 아니라 자리 채움 0입니다.

### 3.5 Raw Input 캡처와 보드 호스트 캡처의 관계

- 예시 파일은 **PC Raw Input**으로 리포트 시각을 찍었습니다(파일 이름의 `b` 필드 = `rawinput`). 이 값에는 마우스 MCU + USB 외에 **PC의 USB 호스트 컨트롤러, Windows HID 스택, Raw Input 전달, 프로세스 스케줄링**이 더해지고, PC 시계와 보드 시계를 맞추는 오차도 들어갑니다.
- v0.8의 **보드 호스트 캡처**(`b` 필드 = `board-host`, 4.3)는 DUT를 보드의 USB-A에 꽂고 리포트의 DATA 패킷이 보드에 들어온 순간을 같은 타이머로 찍습니다. PC가 경로에 없으므로 **board-host ≤ rawinput**이고, 둘의 차이가 대략 PC 쪽 입력 스택 지연입니다. 측정 기준은 이 방식 하나이며, rawinput은 과거 결과와 비교할 때만 의미가 있습니다.
- 두 방식의 결과를 섞어 비교하지 않도록 파일 이름에 캡처 방식을 반드시 남깁니다. 같은 마우스를 두 방식으로 한 번씩 측정해 차이를 기록해 두면 과거 Raw Input 결과와 비교할 수 있습니다.

### 3.6 결과 파일 형식 (기존과 호환)

- 본문: 헤더 없이 `index,latency,flag` (latency는 µs 정수). 펌웨어는 `RES;<index>,<latency_us>,<flag>;motion_us=…;total_us=…;drive=…;drive_us=…` 줄을 보내고, 웹 페이지가 앞부분을 그대로 CSV 행으로 씁니다. 플래그가 0이 아닌 행도 플래그와 함께 CSV에 그대로 남습니다.
- 이름: `<YYYYMMDD>_<HHMMSS>_timing_interval<ms>ms_duration<ms>ms_count<n>_pcStatus<status>_v<version>b<capture>m<mode>env<env>.csv`
  - 예시: `20261216_171047_timing_interval300ms_duration150ms_count110_pcStatusFRESH_v0.2.43brawinputmmouse-move-latchenv3f5.09.csv` → 버전 `0.2.43`, 캡처 `rawinput`, 모드 `mouse-move-latch`, env `3f5.09`.
  - `b` 필드를 **캡처 방식** 필드로 해석했습니다(`rawinput` 또는 `board-host`). `pcStatus`와 `env`의 의미는 확인이 필요합니다(5장). 어댑터는 모를 때 `NA`를 씁니다.

### 3.7 통계 식 (오너의 측정 페이지와 같은 값)

예시 CSV로 검산한 식입니다(평균 1.57 ms, 표준편차 0.32 ms, 중앙값 1.55 ms, MAD 0.21 ms).
- **유효 폴링레이트** = 1 / (표본 표준편차 × √12) → 894 Hz. 균일 분포 폭 W의 표준편차가 W/√12인 것을 이용해 폴링 간격 W를 거꾸로 구한 값입니다.
- **MAD 유효 폴링레이트** = 1 / (4 × MAD) → 1188 Hz. 균일 분포의 MAD가 W/4인 것을 이용합니다(이상치에 강함).

**주의**: 저장소의 `web/benchmark/index.html`은 현재 `1,000,000 ÷ (중앙값 + MAD)`처럼 다른 식을 씁니다. 지시에 따라 페이지는 고치지 않고 H743 프로토콜만 추가했으므로, 오너 페이지와 같은 숫자를 내려면 이 두 식으로 맞추는 작업이 따로 필요합니다.

---

## 4. 펌웨어와 웹

### 4.1 펌웨어 골격 (`firmware/h743`, 0.10.0)

STM32CubeH7 HAL과 ST USB 디바이스 라이브러리(PlatformIO `framework = stm32cube`)로 작성했습니다. CI의 `h743` 잡이 `pio run`으로 빌드합니다.

| 부분 | 상태 |
|---|---|
| 클럭 400 MHz, HSI48 → OTG_FS | 구현 |
| TIM2 64비트 타임베이스, CH1–3 하드웨어 캡처(SENSE1, SENSE2, MOTION) | 구현 |
| SENSE3/4, CONTACT, PC_IN (EXTI + TIM2 카운터) | 구현, TIM4/TIM5 캡처로 이전 예정 |
| CONTROL CDC 명령 파서와 출력 | 구현 |
| HS HID 장치(ULPI, 부트 마우스, IN 완료 시각 = `HID` 이벤트) | 구현(실보드 검증 전) |
| 클로저 `CLOSE/OPEN/PULSE`, `MARKER` 미러 | 구현 |
| `SOLRUN`(별칭 `EMRUN`) 솔레노이드 센서 실행, 구동 시작/MOTION/리포트 짝짓기, `RES` 결과 | 구현 |
| `EMOUT` H-브리지 수동 구동 | 구현(용도 불명) |
| 구동 출력 가드(SOL_IN, EM IN1/IN2 = TIM1 하드웨어 차단, TIM6 펄스 차단, TIM7 최대 ON 500 ms, 차단 래치) | 구현(실보드 검증 전, 아래 4.1.1 벤치 확인 항목) |
| DUT 호스트 캡처(ULPI 호스트, HID 열거와 디스크립터 해석, bInterval 폴링, OTG_HS 인터럽트 타임스탬프, 4.3) | 구현(실보드 검증 전, 4.3.6) |
| `CLICKCH`/`CLICKRUN` 클릭/키 실행(채널 4개까지 채널별 타깃·배선, 번갈아/연속, 클로저 → 배선 방향의 SENSE 엣지 → 해당 버튼/키 리포트, 누름과 뗌, 4.4) | 구현(실보드 검증 전, 4.4.6) |

명령: `STATUS`, `CLOSE/OPEN <ch>`, `PULSE <ch> <ms>`, `SOLRUN <interval> <duration> <count>`(별칭 `EMRUN`), `CLICKCH <ch> <b<n>|k<usage>|off> [gnd|vcc|matrix] [sense|act]`, `CLICKRUN <ch[,ch..]> <interval> <hold> <count> [alt|seq]`(옛 형식 `CLICKRUN <ch> <interval> <hold> <count> <b<n>|k<usage>> [act]`도 받음, `gnd` 배선), `EMOUT FWD|REV|OFF`, `HIDMOVE <dx> <dy>`, `HIDCLICK <ms>`, `HSMODE HID|HOST`, `DUTPOLL BINTERVAL|FRAME`, `RPTLOG ON|OFF`, `STOP`. (펌웨어 0.10.0)
출력: `EV;src=<sense1..4|motion|contact|pcin|sol>;node=<low|high>;t_us=`(`sol` = 솔레노이드 SW 노드, low = 구동 중), `ACT;…`, `SOL;n=;on=;t_us=`(게이트 명령), `EMOUT;…`, `HID;t_us=`, `DUT;…`, `DUTIF;…`, `DUTRATE;…`, `RPT;…`(`RPTLOG ON`일 때만), `RES;…`, `CLICKCH;…`, `DONE;…`, `STOPPED`, `STATE;…`(`dut=`, `dut_vid`, `dut_pid`, `dut_speed`, `dut_binterval`, `dut_period_us`, `dut_lost`, `dut_resync` 포함), `ERR;…`(가드 동작 시 `ERR;cmd=GUARD;reason=pulse|max_on;trips=<n>`, 가드 수준에 다른 인터럽트가 있으면 `ERR;cmd=GUARD;reason=prio;irq=<n>`). `STATE;…`에는 `guard_latched`(0이 아니면 구동 거부 중)와 `guard_crit_cyc`(가드가 PRIMASK로 인터럽트를 막은 가장 긴 구간, 400 MHz CPU 사이클)가 붙습니다.

명령 수신: USB 인터럽트가 줄을 4칸 큐에 넣고 메인 루프가 하나씩 처리합니다. `STOP`은 큐를 거치지 않고 인터럽트에서 바로 우선 플래그를 세우므로, 큐가 차 있거나 `STATUS` 등이 처리 대기 중이어도 버려지지 않습니다. 메인 루프는 STOP 확인과 줄 꺼내기를 **한 임계 구역**(`cmdq_next`)에서 하므로, 그 사이에 다른 줄과 STOP이 끼어들 수 없습니다. STOP을 받으면 STOP보다 먼저 받은 줄을 모두 버리고, 상태 플래그와 상관없이 **모든 구동 출력(솔레노이드 게이트, EM OUT IN1/IN2, MARKER)을 무조건 끄고**, 클로저를 모두 열고 HID 클릭을 놓은 뒤 `STOPPED`를 보냅니다. 호스트가 읽지 않아 전송이 실패하면 성공할 때까지 다시 보내며, 그동안 STOP 뒤에 온 줄은 실행하지 않습니다. 실행 중에 `SOLRUN`을 다시 받아도 먼저 솔레노이드를 끄고 시작합니다. 큐가 넘쳐 다른 줄을 버리면 `ERR;cmd=RX;reason=overflow;dropped=<n>`을 보냅니다.

이 경로는 HAL 없는 `src/ctl.c` + `src/cmdq.c`에 있고, 호스트 테스트(`test/test_ctl.c`, CI `h743-host-test`, ASan/UBSan)가 같은 파일을 그대로 링크합니다. 테스트는 솔레노이드가 켜진 상태에서 `EMRUN`/`SOLRUN` 다음 `STOP`이 STOP 확인과 꺼내기 사이(임계 구역 안에서 올라온 인터럽트는 해제 순간 처리됨)와 루프의 모든 인터럽트 허용 지점에 도착하는 경우를 모두 돌리고, `STOPPED`가 쓰이는 순간 모든 출력이 꺼져 있는지 검사합니다.

**솔레노이드 실행 규칙 (`ctl.c`).** 끄는 시점(off edge)은 실행 중이든 아니든 매 폴링마다 처리합니다. 펄스가 켜져 있는 동안에는 실행을 끝내거나 `DONE`을 보내거나 결과를 내거나 다음 펄스를 시작하지 않습니다. 다음 펄스는 이전 펄스가 꺼진 뒤 최소 `interval − duration`이 지나야 시작하므로, 폴링이 늦어도 두 펄스가 하나로 붙지 않습니다. 따라서 `DONE`과 `STOPPED`가 쓰이는 순간 출력은 항상 꺼져 있습니다. (e36575b까지는 첫 펄스가 늦으면 `off_at` 전에 `DONE`이 나가고 그 뒤 폴링이 바로 반환되어 SOL/MARKER가 켜진 채 남았습니다.)

**구동 출력 가드 (`src/guard.c`).** SOL_IN, EM IN1/IN2, MARKER의 모든 쓰기는 `guard.c`(`port_sol/port_em/port_marker/port_guard_pulse`)만 합니다. 모든 타이머는 200 MHz/2000 = 10 µs 틱, 16비트입니다.

| 출력 | 핀 | 차단 방식 |
|---|---|---|
| SOL_IN | PE13 = TIM1_CH3 | **하드웨어**: TIM1 단발 실행이 끝나는 타이머 클럭에 핀이 내려감. 2차로 TIM6/TIM7 ISR |
| EM IN1 | PE9 = TIM1_CH1 | **하드웨어**(위와 같음). 2차로 TIM6/TIM7 ISR |
| EM IN2 | PE11 = TIM1_CH2 | **하드웨어**(위와 같음). 2차로 TIM6/TIM7 ISR |
| MARKER | PD8 (GPIO, 타이머 채널 없음) | **ISR**: TIM6 펄스 차단, TIM7 최대 ON |

- **TIM1 하드웨어 차단.** 세 핀은 GPIO가 아니라 TIM1 출력(AF1)입니다. 켜기 = 채널을 PWM 모드 2(CNT ≥ CCR = 1이면 high)로, 끄기 = 강제 비활성 모드로. TIM1은 단발(OPM) 모드로 돌고, CNT가 ARR에 닿으면 0으로 돌아가며 멈추므로 같은 타이머 클럭에 출력이 low가 됩니다. 소프트웨어, 인터럽트, 메인 루프가 전혀 필요 없습니다(코어가 멈춰도, 인터럽트가 막혀도, 캡처 인터럽트가 몰려도). 규칙: TIM1 실행은 TIM1이 멈춰 있고 켜진 TIM1 채널이 없을 때만 시작하고, 길이는 직전에 무장한 펄스 차단(`duration + 2 ms`) 또는 500 ms 이하입니다. TIM1이 도는 중에 켠 채널은 그 실행에 **합류**할 뿐이며, 도는 TIM1을 다시 시작하거나 ARR을 바꾸는 코드는 없습니다. 따라서 반복 `EMOUT`도, FWD → REV 전환도 실행 끝을 늦출 수 없습니다. 마지막 TIM1 채널을 끄면 TIM1을 멈춥니다. 차단은 BDTR MOE=0(OSSI=1, 유휴 레벨 0)으로도 걸 수 있어 `guard_all_off`(HardFault 포함)가 이것을 씁니다. 브레이크 입력은 쓰지 않습니다: TIM1_BKIN(PE15)은 클로저 핀이고, TIM1에는 다른 타이머에서 오는 내부 브레이크 소스가 없습니다. CH1N–CH3N(PE8/10/12, 클로저)은 꺼 둡니다.
- **TIM6 펄스 차단(ISR).** 솔레노이드 펄스는 켜기 직전에 `duration + 2 ms`로, `EMOUT FWD/REV`는 500 ms로 무장합니다. 출력이 켜져 있는 동안에는 차단 시점을 앞당기기만 하고 늦추지 않습니다. 펄스 중에 온 `EMOUT`은 그 펄스의 차단 시점에 함께 꺼집니다. MARKER와, TIM1 실행에 합류한 SOL 펄스의 폭을 지킵니다.
- **TIM7 최대 ON(ISR).** 모든 출력이 꺼져 있다가 하나가 켜질 때 500 ms로 시작하고, 켜진 출력이 있는 동안에는 다시 시작하지 않습니다. MARKER의 절대 상한입니다. 500 ms보다 오래 잡은 `CLOSE`/`PULSE`는 클로저는 그대로 두고 MARKER 미러만 500 ms에서 꺼집니다.
- **차단 래치.** 하드웨어가 UIF를 세운 순간부터(ISR이 아직 실행되지 않았어도, 예를 들어 PRIMASK 구간 안이라도) 그 만료는 "대기 중"입니다. UIF는 그 타이머의 ISR만 지우고, UIF가 선 타이머는 아무도 다시 무장하지 않습니다. 구동이나 무장이 래치 또는 대기 중인 만료를 보면 대신 모든 출력을 끄고 래치를 세웁니다(트립 1회). 래치는 메인 루프의 `guard_report`만 지우며, 그 조건은 트립을 `ERR;cmd=GUARD`로 보냈고 네 핀이 모두 패드에서(IDR) low로 읽히는 것입니다. 그 전까지 모든 구동이 거부됩니다(호스트가 읽지 않으면 계속 거부). 5526714에서는 반복 `EMOUT`이 PRIMASK 구간에서 만료를 만나면 OPM이 이미 CEN을 지운 것을 보고 두 타이머를 다시 시작하며 대기 중인 UIF를 지워, 같은 출력이 500 ms 더 켜져 있었습니다.
- **인터럽트 우선순위 (`include/irq.h`).** 0 = 가드(TIM1 갱신, TIM6, TIM7)만, 1 = TIM2 캡처, 2 = EXTI, 5/6 = USB, 15 = SysTick. 다른 코드의 임계 구역(`port_irq_save`, `events.c`, `timebase.c`, 클로저)은 PRIMASK가 아니라 BASEPRI(우선순위 1 이상 차단)를 쓰므로 가드 인터럽트를 막지 않습니다. PRIMASK는 `guard.c` 안의 고정된 레지스터 접근 몇 개(30개 미만, 반복·외부 호출 없음)에만 쓰고, 그 최장 길이를 DWT 사이클 카운터로 재서 `STATUS`의 `guard_crit_cyc`로 보여 줍니다. 부팅 때 `guard_audit`가 NVIC를 훑어 가드 수준에 다른 인터럽트가 있으면 `ERR;cmd=GUARD;reason=prio`를 보냅니다. 5526714에서는 TIM2(IRQ 28)가 가드(54/55)와 같은 우선순위 0이라, 캡처가 계속 몰리면 테일 체이닝에서 번호가 낮은 TIM2가 매번 이겨 차단이 무한정 밀릴 수 있었습니다.
- `SOLRUN`의 `duration`은 최대 498 ms(500 − 2)입니다. 가드가 출력을 끄면 웹 페이지가 `ERR;cmd=GUARD`를 토스트로 표시합니다.

호스트 테스트는 다섯 개입니다(CI `h743-host-test`, ASan/UBSan, `make -C firmware/h743/test`). DUT 호스트 캡처용 `test_usbh`, `test_hidparse`, `test_match`와 `test_ctl`의 `dut`, `drain` 그룹은 4.3.5에 정리했습니다.

`test/test_ctl.c`는 `ctl.c` + `cmdq.c`를 가드 모델과 함께 링크합니다(`port_guard_pulse`가 차단 시점을, 출력이 모두 꺼진 상태에서 켜지면 최대 ON 시점을 잡고, 그 시각에 모든 출력을 끔).

- `astra`: 리뷰 사례 `SOLRUN 10 9 1`, 첫 펄스 12 ms. 20 ms에 `DONE`이 나가지 않고, 21 ms에 꺼지고, 그 뒤 `DONE`, 120 ms에도 꺼져 있음. 첫 폴링 지연 0–30 ms 전부. 가드 모델 끔/켬 모두.
- `sweep`: 무작위 interval/duration/count, 폴링 간격 지터(50 µs–30 ms, 드물게 최대 700 ms 정지), 무작위 `STOP` 시점, 실행 중 재시작, `EMOUT`을 섞은 6000회와 펄스 간격만 보는 2000회. `DONE`/`STOPPED` 순간 출력 꺼짐, 매 폴링 뒤 켜진 펄스의 경과 시간 < duration(ctl.c 단독), 펄스 간 꺼짐 ≥ interval − duration, 가드 켬에서는 폴링과 상관없이 SOL/MARKER ≤ duration + 2 ms, 모든 출력 ≤ 500 ms, 끝난 뒤 100 ms 동안 꺼짐 유지.
- `guard`: 메인 루프가 멈춘 상태에서 펄스 차단, `EMOUT` 500 ms 차단, 펄스 차단이 무장되지 않아도 최대 ON 500 ms, 켜진 EM이 최대 ON을 다시 무장하지 않음, `duration` 상한.
- 수정을 되돌리면 실패합니다: e36575b의 `ctl.c`는 `astra`, `sweep`(`DONE` 때 출력 켜짐)에서, 펄스 차단 무장을 뺀 `ctl.c`는 `sweep`, `guard`에서, 차단 시점을 늦출 수 있게 한 가드 모델(`-DFAKE_GUARD_EXTENDS`)은 `sweep`에서, 최대 ON을 뺀 모델(`-DFAKE_NO_MAXON`)은 `guard`에서 실패합니다.

`test/test_guard.c`는 **실제 `guard.c`** 를 `ctl.c`, `cmdq.c`와 함께 가짜 STM32H7 레지스터(`test/fake/stm32h7xx_hal.h`) 위에 그대로 링크합니다. 시뮬레이터가 TIM1/TIM6/TIM7을 200 MHz 커널 클럭과 프리스케일러로 돌리고(업카운트, CNT = ARR에서 갱신, OPM이면 CEN 해제, UIF), CCMR/CCER/BDTR/CNT/CCR로 TIM1 출력을, BSRR/ODR로 GPIO를, MODER/AFR로 핀이 어느 쪽인지(입력·아날로그면 풀다운 0)를 계산해 IDR에 넣습니다. 가드 인터럽트는 NVIC 규칙대로만 실행됩니다(PRIMASK 해제, BASEPRI보다 높은 우선순위, 실행 중인 캡처 인터럽트보다 높거나 테일 체이닝에서 이길 때). 우선순위는 `guard_init`이 실제로 설정한 값과 `IRQ_PRIO_CAPTURE`입니다. 또 코드 안에서도 시간이 흐릅니다: 지정한 k번째 훅(`__disable_irq`, `__DSB`, `__ISB`, `port_irq_save`)에서 다음 타이머 만료까지 건너뛰므로, 만료가 가드·명령 경로의 모든 지점(마스크된 곳 포함)에 떨어집니다. 모든 그룹에서 검사: 어떤 핀(그리고 EM 코일 = IN1 또는 IN2)도 500 ms를 넘지 않음, 대기 중인 UIF를 그 ISR 밖에서 지우지 않음, 래치가 선 동안 핀이 high가 아님.

- `hw`: 가드 ISR이 전혀 실행되지 않고 메인 루프도 멈춘 상태에서 TIM1만으로 IN1이 500 ms, SOL_IN이 152 ms(150 + 2)에 꺼짐.
- `masked`: 리뷰 사례. `EMOUT FWD` 뒤 500 ms 직전(0–100 µs 앞)에 `EMOUT FWD`를 다시 보내고, 그 명령 경로의 모든 훅에 만료를 넣음(첫 타이머만 / 1 ms 안의 모든 타이머), 76가지. 그 뒤 20 ms마다 `EMOUT FWD`를 계속 보냄. IN1은 500 ms에 꺼지고, 트립이 보고되고, 실제로 low 구간이 생김.
- `repeat`: 만료 전 반복 `EMOUT FWD`(100–499 ms)는 아무것도 늘리지 않음, 래치가 풀린 뒤에는 다시 구동됨, FWD → REV에서 코일 연속 ON ≤ 500 ms.
- `solrun`: 정상 실행 12회와 최대 폭 498 ms 2회에서 트립 없음, 폭 정확.
- `load`: TIM2 캡처 인터럽트가 3초 동안 연달아 들어와도 MARKER가 500 ms에 꺼짐(ISR 지연 0), 가드 ISR이 없어도 IN1은 TIM1이 끔. 우선순위 표 검사, 가드 수준에 다른 IRQ를 넣으면 `reason=prio` 보고.
- `mask`: `port_irq_save` 구간을 80 ms 잡고 있어도 MARKER가 500 ms에 꺼짐.
- `latch`: 트립을 보고하기 전(CDC 실패)이나 패드가 high로 읽히는 동안에는 래치가 풀리지 않고 구동이 거부됨, 둘 다 해소되면 풀림.
- `fuzz`: `EMOUT`/`SOLRUN`/`STOP`/MARKER, 메인 루프 정지(최대 700 ms), 캡처 폭주, 긴 BASEPRI 구간, 무작위 훅의 만료를 섞은 300회. 위 공통 검사 + SOL_IN ≤ duration + 2 ms + 1틱.
- 되돌리면 실패합니다(로컬에서 확인): 5526714 전체(옛 `guard.c` + PRIMASK 임계 구역)는 `masked`(IN1 1000 ms), `load`(IN1 3100 ms), `mask`(MARKER 560 ms)에서; 옛 `guard.c`만은 `masked`(대기 UIF 지움)에서; `restart()`가 UIF를 지우고 대기 중 만료를 무시하게 하면 `masked`, `fuzz`에서; 래치를 빼면 `masked`, `latch`, `fuzz`에서; 합류할 때 TIM1을 다시 시작하고 TIM6/TIM7을 다시 무장하게 하면 `repeat`(코일 800 ms), `fuzz`에서; `-DIRQ_PRIO_CAPTURE=0`이면 `load`(MARKER 3000 ms)에서; `irq_mask_save`를 PRIMASK로 바꾸면 `mask`(MARKER 560 ms)에서 실패합니다.

#### 4.1.1 실보드에서 확인할 것 (벤치)

시뮬레이터는 레지스터 의미를 데이터시트대로 옮긴 것이라, 다음은 실제 보드에서 로직 분석기(PE9, PE11, PE13, PD8, SOL_SENSE)로 확인해야 합니다.

1. **리셋·부팅 중 핀 레벨.** 리셋부터 `gpio_init`까지 PE9/PE11/PE13/PD8은 아날로그(Hi-Z)이고 보드 풀다운(SOL_IN 100 kΩ, DRV8871 IN1/IN2 내부 풀다운)만으로 low여야 합니다. 전원 투입, NRST, SWD 리셋, 부트로더 진입에서 각각 글리치가 없는지, 그리고 `guard_init`에서 GPIO → TIM1 AF로 넘길 때 글리치가 없는지.
2. **TIM1 차단 시각.** `EMOUT FWD`만 보내고 아무것도 안 할 때 IN1 high 폭이 500 ms(−10 µs 이내)인지, `SOLRUN` 펄스를 켠 직후 디버거로 코어를 멈췄을 때 SOL_IN이 `duration + 2 ms`에 꺼지는지(DBGMCU에서 TIM1 정지 비트를 켜지 않아야 함).
3. **캡처 부하에서의 차단 지연.** SENSE1/SENSE2/MOTION에 신호 발생기로 고주파 에지(예: 각 500 kHz)를 넣은 채 `CLOSE 1`(MARKER) 500 ms 차단과 `EMOUT` 차단을 재서, MARKER 차단 지연(가드 ISR 진입 지연)이 수 µs 이내이고 TIM1 핀은 지연이 없는지.
4. **PRIMASK 구간 길이.** 위 부하와 `SOLRUN`/`EMOUT` 반복 중에 `STATUS`의 `guard_crit_cyc`가 400 MHz 기준 수 µs(예: 2000 사이클 = 5 µs) 이하인지.
5. **켜짐 지연.** SOL_IN 명령(`SOL;on=1` 시각)에서 핀 상승까지가 GPIO 때와 같은 수준(1 µs 미만)인지. 측정값은 SOL_SENSE 에지 기준이라 결과에는 영향이 없어야 합니다.
6. **래치 동작.** 500 ms를 넘긴 `EMOUT` 뒤 `ERR;cmd=GUARD;reason=max_on`이 오고, 그 전까지 다음 `EMOUT`이 핀을 올리지 않는지.

USB VID/PID는 pid.codes VID(0x1209)에 임시 PID 0x0001/0x0002를 썼습니다. 배포 전에 정식 PID를 받아야 합니다.

### 4.2 웹 (`web/benchmark`)

기존 페이지에 H743 어댑터만 추가했습니다.
- VID 0x1209 / PID 0x0001 포트를 고르면 `h743` 프로토콜로 연결하고, 곧바로 `HSMODE HOST`를 보내 HS 포트를 DUT 호스트로 돌립니다.
- 'BOARD-HOST CAPTURE · DUT' 패널이 DUT의 VID/PID, 속도(High/Full/Low), bInterval과 그에 따른 폴링 주기, 보드가 잰 리포트 간격(`DUTRATE`의 평균, 최소–최대), 인터페이스 목록, 리포트 손실 수를 보여 줍니다. 결과 제목 아래 연결 기기 줄에도 `DUT VID:PID · 속도 · bInterval`이 나옵니다. 기존 'USB POLLING' 패널은 bInterval로 정한 값과 `DUTRATE`로 잰 값을 씁니다.
- 측정 종류: 센서(`SOLRUN`), 클릭/키(`CLICKCH` + `CLICKRUN`). 클릭/키는 채널 표에서 채널 1–4를 켜고 채널마다 타깃(L/R/M/BACK/FWD = 버튼 1–5, 또는 키 usage, `0x2C`처럼 16진도 가능), 배선(GND 공통 / VCC 공통 / 매트릭스), 온셋(SENSE 노드 / 명령 시각)을 고릅니다. 채널 순서(번갈아 / 채널별 연속), interval, duration(hold), count(채널당), DUT 폴링 방식(`DUTPOLL`)은 실행 공통입니다. 페이지는 켠 채널마다 `CLICKCH`를 보내고 보드의 `CLICKCH;` 응답을 하나씩 기다린 뒤(명령 큐 4칸이 넘치지 않게) `CLICKRUN`을 보냅니다. `ERR;cmd=CLICKCH`가 오면 실행하지 않습니다.
- '웹에서 측정 시작' 버튼이 고른 명령(센서 기본값 `SOLRUN 300 150 110`)을 보내고 다시 누르면 `STOP`을 보냅니다. 페이지는 펌웨어의 `STOPPED`를 받은 뒤에만 대기 상태로 돌아갑니다. 2초 안에 응답이 없으면 오류 상태("STOP 확인 없음")를 띄우고 중지 버튼을 그대로 두어 다시 보낼 수 있게 합니다.
- `RES` 줄을 샘플로 넣으므로 기존 통계, 차트, 표가 그대로 동작합니다. 클릭/키 실행의 `edge=press|release`는 기존 PRESS/RELEASE 패널로 나뉩니다. 플래그가 0이 아닌 행(4.3.4)은 지연값이 없으므로 평균, 표준편차, 중앙값, MAD, 유효 폴링레이트와 차트에서 빼고, 표에는 `FLAG n`으로 표시하며, CSV에는 플래그와 함께 남깁니다.
- 채널이 둘 이상이면 결과 제목 아래 **결과 채널** 선택(모든 채널 / CH n · 타깃)이 나타나고, PRESS/RELEASE 통계, 차트, 최근 샘플 표가 그 채널만 보여 줍니다. 표의 행 이름은 `CH n 타깃 · #회차`입니다.
- DUT 패널의 `REPORT LOST · RESYNC` 칸이 `STATE`의 `dut_lost`(잃었을 수 있는 리포트, 플래그 4의 원인)와 `dut_resync`(요청 없이 온 DATA 패킷, DATA 없는 완료: 손실은 아니지만 계속 늘면 USB 경로 점검, 4.3.3)를 보여 줍니다.
- CSV 내보내기는 위 3.6의 형식과 파일 이름으로 씁니다(`b` = `board-host`). 센서 실행은 `m` = `mouse-move-latch` 파일 하나, 클릭/키 실행은 edge마다 파일 하나씩(`m` = `mouse-click-latch-press` / `-release`, `key-latch-press` / `-release`, 타깃이 버튼이면 click, 키면 key)이며 `duration`은 클로저를 잡고 있는 시간, `count`는 채널당 회수입니다. 채널이 둘 이상인 실행은 채널마다 edge별 파일을 쓰고 이름이 겹치지 않게 모드 뒤에 `-ch<n>`을 붙입니다(예: `…mmouse-click-latch-press-ch2env…`). 본문 `index,latency,flag`의 index는 그 채널의 회차입니다. 유효 폴링레이트 식은 바꾸지 않았습니다(3.7의 주의 그대로).

PC 쪽 네이티브 코드는 없습니다. 선택적으로 웹 페이지가 `event.timeStamp`로 브라우저 이벤트 시각을 함께 기록해 참고값을 보여 줄 수는 있지만, 결과값은 항상 보드 타임스탬프입니다.

### 4.3 DUT 호스트 캡처 (`board-host`)

`src/usbh.c`(USB 호스트), `src/hidparse.c`(디스크립터), `src/match.c`(온셋-리포트 짝짓기), `src/ctl.c`(측정 실행). `HSMODE HOST`가 OTG_HS의 장치 스택을 내리고 FSUSB42 SEL을 DUT 쪽(HSD2)으로 돌린 뒤 USB3300을 리셋하고 HAL HCD로 호스트를 시작합니다(VBUS = PHY CPEN → TPS2051C). `HSMODE HID`는 반대로 HS HID 장치로 돌아갑니다. H743의 HS 코어는 하나라 두 역할을 동시에 하지 않습니다.

#### 4.3.1 열거 범위

- 보드 USB-A에 **직접** 꽂힌 장치 하나. **허브는 범위 밖**입니다(장치 디스크립터의 클래스가 허브면 `DUT;state=error;reason=hub`). 허브 안의 장치, 허브를 내장한 키보드도 마찬가지입니다.
- 속도: High speed(480M, 8 kHz 마우스), Full speed(12M, 1 kHz 장치), Low speed(1.5M). 속도는 포트 리셋 뒤 코어가 판정합니다(USB3300이 HS chirp 처리).
- 절차: 연결 디바운스 200 ms → 포트 리셋 50 ms(메인 루프를 막지 않는 상태 기계) → 장치 디스크립터 8바이트(EP0 MPS) → `SET_ADDRESS 1` → 장치 디스크립터(VID/PID) → 구성 디스크립터 → `SET_CONFIGURATION` → HID 인터페이스마다 `SET_IDLE 0`(STALL 허용), 부트 인터페이스면 `SET_PROTOCOL report`, 리포트 디스크립터 읽기와 해석. 각 단계 실패는 포트 리셋부터 3번까지 다시 하고, 그래도 안 되면 `DUT;state=error;step=…;reason=…`.
- **리포트 프로토콜**을 씁니다(PC와 같음. 8 kHz 등 고속 모드는 대부분 리포트 프로토콜에서만 동작). 리포트 디스크립터에서 버튼, X/Y, 키를 찾지 못한 부트 인터페이스만 부트 프로토콜과 고정 레이아웃으로 바꿉니다. 장치가 `SET_PROTOCOL boot`를 거부(STALL, 오류, 시간 초과)하면 부트 레이아웃을 쓰지 않습니다. 해석한 리포트 디스크립터에 쓸 것이 있으면 리포트 프로토콜 그대로 그것을 쓰고, 없으면 그 인터페이스를 쓰지 않습니다(`DUTIF;…;proto=none;polled=0;…;err=set_protocol`, 웹 페이지 "사용 불가"). 쓸 수 있는 인터페이스가 하나도 없으면 `DUT;state=error;step=start;reason=no_usable_iface`입니다.
- 알트 세팅 0의 HID 인터페이스 중 인터럽트 IN 엔드포인트가 있는 것을 최대 4개까지, 그중 버튼/X/Y/키가 있는 것을 모두 동시에 폴링합니다(게이밍 마우스와 키보드는 인터페이스가 여러 개이고 키가 NKRO 인터페이스로 나오는 경우가 많음). 버튼과 키 상태는 인터페이스를 합쳐(OR) 판정합니다.
- 리포트 디스크립터 해석(`hidparse.c`): Input 항목만, 리포트 ID별 비트 위치. Button 페이지(버튼 1–32), Generic Desktop X/Y/휠(크기 1–32비트, 12비트 묶음 포함, 논리 최소값이 음수면 부호 있음. X/Y는 Relative 항목만 움직임으로 봅니다. 조이스틱, 태블릿, 디지타이저의 Absolute X/Y는 위치라서 움직임 판정에 쓰지 않습니다), Keyboard 페이지의 비트맵(수식키, NKRO)과 배열(6KRO, ErrorRollOver면 이전 상태 유지). 확장(4바이트) usage, Push/Pop, long item. Consumer와 벤더 페이지는 건너뜁니다. 리포트는 앞 64바이트까지 해석합니다.
- 범위 밖: 허브, HS high-bandwidth 엔드포인트(mult > 0, 마이크로프레임당 한 트랜잭션만 씀), 등시 전송, 서스펜드/원격 깨우기, Output 리포트(LED).

#### 4.3.2 폴링

- **PC와 같은 주기**(기본, `DUTPOLL BINTERVAL`): HS는 2^(bInterval−1) × 125 µs(bInterval 1 = 8 kHz), FS/LS는 bInterval ms를 2의 거듭제곱으로 내린 값(최대 32 ms, EHCI/xHCI와 같음). `DUTPOLL FRAME`은 매 (마이크로)프레임 폴링합니다(PC보다 빠름, 비교용).
- 다음 IN 요청은 완료나 NAK 직후 **인터럽트 안에서** 냅니다(다음 프레임이 차례면 바로, 아니면 그 한 프레임 전 SOF 인터럽트에서). 메인 루프가 바빠도 폴링이 밀리지 않습니다. HAL은 URB_DONE 콜백 뒤에 데이터 토글을 바꾸므로 재요청은 HAL 처리기가 끝난 뒤에 합니다.
- 장치는 보드의 프레임 시계와 상관없이 움직임/클릭을 만들므로, PC에서처럼 폴링 대기(0 ~ 주기)가 결과에 균일하게 섞입니다. 3.7의 유효 폴링레이트 식이 기대는 성질 그대로입니다.
- **설정 주기**는 `DUTIF`의 `binterval`, `period_us`로, **잰 리포트 간격**은 `DUTRATE`(1초마다 인터페이스별 리포트 수, 평균, 최소, 최대 µs)로 보냅니다. 마우스는 움직일 때만 리포트를 보내므로(멈춰 있으면 NAK) 잰 간격은 계속 움직이는 동안의 값입니다.

#### 4.3.3 타임스탬프 위치와 남는 오차

리포트 시각 = **DATA 패킷의 RX FIFO 항목을 꺼낸(GRXSTSP pop) 직후의 TIM2**(64비트, 5 ns). `usbh_irq`는 HAL보다 먼저 RX FIFO를 직접 비웁니다(`rx_drain`: RXFLVL이 서 있는 동안 항목을 하나씩 꺼내고, 꺼낸 직후 `tb_now()`). pop이 성공했다는 것은 그 패킷이 읽기 전에 이미 FIFO에 있었다는 뜻이므로, 처리기가 어디서 선점되든 **찍힌 시각은 패킷보다 이르지 않습니다**(불변식, `test_usbh stamp`). 예전처럼 진입 시각을 먼저 읽고 상태를 나중에 읽으면, 그 사이 선점 중에 들어온 패킷에 더 이른 시각이 붙을 수 있었습니다. 더 늦은 전송 완료(XFRC) 인터럽트 시각은 쓰지 않습니다.

RX FIFO를 먼저 비우는 이유: HAL은 채널 인터럽트(HCINT)를 RXFLVL보다 먼저 처리하므로, XFRC와 RXFLVL이 함께 서 있으면 받은 바이트 수 0으로 전송 완료를 처리해 리포트가 조용히 사라질 수 있습니다. HAL이 도는 동안 RXFLVL은 마스크해 HAL은 FIFO를 읽지 않고, 그 사이 들어온 패킷은 인터럽트를 다시 걸어 `rx_drain`이 처리합니다.

진입 시 비운 뒤 HAL이 HCINT를 보기 전에 DATA 패킷과 XFRC가 들어오는 경우도 있습니다. 예전에는 HAL이 0바이트로 완료하고 파이프를 다시 걸어, FIFO에 남은 패킷이 다음 요청에 들어가 다음 패킷과 한 리포트로 합쳐졌습니다(bInterval 1, MPS 8에서 3바이트 두 개 → 6바이트 하나, gap 0, 손실 0). 지금은: 인터럽트 IN 요청 하나 = 패킷 하나(길이 MPS)이므로 **리포트 = DATA 패킷 하나**이고, `rx_drain`이 pop할 때 바로 링에 넣습니다. 채널 완료(XFRC/NAK/halt 콜백)는 장부만 정리하며, 그 직전과 파이프를 다시 걸기 직전(`pipe_submit`)에 RXFLVL이 꺼질 때까지 FIFO를 다시 비웁니다. 그래서 완료보다 먼저 온 패킷은 항상 자기 요청에 붙고, 두 패킷이 한 리포트로 합쳐지는 일은 구조적으로 없습니다. 어긋남(손실 아님)은 `dut_resync`로 셉니다: 기다리는 요청이 없는 DATA 패킷(그래도 따로 리포트), DATA 없는 완료. 담을 수 없는 패킷(파이프가 멈춘 채널, 링 넘침)은 버리되 손실로 셉니다(다음 리포트의 gap → 플래그 4).

| 구간 | 크기 | 이유 |
|---|---|---|
| IN 토큰 시작 → DATA 패킷 끝 (버스 위 트랜잭션 자체) | HS 8바이트 약 0.5 µs, 64바이트 약 1.5 µs. FS 8바이트 약 12 µs, 64바이트 약 50 µs. LS 8바이트 약 100 µs | 패킷이 다 들어와 CRC가 확인돼야 코어가 FIFO에 넣습니다. 보드는 패킷의 **끝**을 찍습니다. PC 호스트 컨트롤러도 패킷이 다 와야 쓸 수 있으므로 같은 기준점입니다. |
| DATA 패킷 끝 → RXFLVL | 약 0.1 µs | USB3300 수신 경로와 ULPI(60 MHz) 몇 클록, 코어의 FIFO 기록 |
| RXFLVL → 처리기 진입 | 보통 0.1 µs 미만, 최악 수 µs(실측 필요) | 진입 12사이클(400 MHz). 더 높은 우선순위(가드 0, TIM2 캡처 1, EXTI 2)의 짧은 처리기와 `irq_mask_save`(BASEPRI) 구간이 앞서면 그만큼 늦어집니다. OTG_HS 처리기가 HAL 부분(SOF, 채널 인터럽트, 재요청)을 실행하는 중에 들어온 패킷은 그 처리기가 끝나고 다시 진입할 때까지(한 번 실행 시간, 약 1–3 µs 추정) 늦어집니다. |
| 진입 → pop 뒤 TIM2 읽기 | 약 0.05–0.1 µs, 같은 인터럽트에서 앞선 항목이 있으면 그 FIFO 읽기만큼 더(64바이트 약 0.1 µs) | GINTSTS 읽기, GRXSTSP pop, `tb_now`. 늦어지는 쪽으로만 작용합니다. |
| 장치가 리포트를 준비한 시각 → 토큰 | 0 ~ 폴링 주기 | 오차가 아니라 측정하려는 값(장치 + 폴링 대기)의 일부입니다. PC도 같은 대기를 겪습니다. |

`OTG_HS`는 호스트 모드에서 우선순위 3(`IRQ_PRIO_USBH`, `irq.h`)입니다. EXTI(2)보다 낮게 두어 긴 USB 처리기가 SENSE3/4·CONTACT·SOL_SENSE의 엣지 시각을 밀지 않게 했고, CDC(OTG_FS, 6)보다 높습니다. MOTION과 SENSE1/2는 TIM2 하드웨어 캡처라 인터럽트 지연과 상관없습니다.

#### 4.3.4 측정 모드와 결과

| 모드 | 명령 | 온셋(보드 타이머) | 리포트 조건 | 창(타임아웃) |
|---|---|---|---|---|
| 센서 | `SOLRUN <interval> <duration> <count>` | 구동 시작(3.4) 뒤 첫 MOTION 하강(TIM2_CH3 캡처) | X 또는 Y가 0이 아닌 첫 리포트 | 다음 구동까지 |
| 클릭 | `CLICKCH <ch> b<n> …` + `CLICKRUN <ch[,ch..]> <interval> <hold> <count> [alt|seq]` | 클로저를 닫은(연) 명령 뒤 그 채널 SENSE에서 **배선이 정한 방향**(닫힘 = `gnd`/`matrix`는 LOW, `vcc`는 HIGH)의 첫 엣지(SENSE1/2 = TIM2 캡처, 3/4 = EXTI). 반대 방향 글리치와 첫 엣지 뒤의 채터는 무시. `act`면 명령 시각. `matrix`의 뗌은 항상 명령 시각(4.4) | 누름: 그 리포트 뒤 상태에서 버튼 n이 눌림. 뗌: 놓임 | 누름: 클로저를 여는 시점까지(hold). 뗌: 다음 닫음까지 |
| 키 | `CLICKCH <ch> k<usage> …` (`k4` = A, `k0x2C` = Space) | 같음. 매트릭스 키보드는 `matrix` 배선(4.4) | 키 usage가 눌림 / 놓임(부트 6키 배열, NKRO 비트맵, 인터페이스 합침) | 같음 |

- 결과 줄. 센서: `RES;<i>,<latency_us>,<flag>;motion_us=;total_us=;drive=;drive_us=`(3.6과 같음). 클릭/키: `RES;<i>,<latency_us>,<flag>;edge=press|release;onset=sense|act;onset_us=<온셋 − 명령>;total_us=<리포트 − 명령>;target=b1|k4;ch=<n>`(index = 그 채널의 회차). latency = 리포트 − 온셋.
- **플래그**: 0 = 리포트를 잡음, 1 = 창 안에 온셋 엣지 없음, 2 = 온셋 뒤 조건에 맞는 리포트 없이 창이 끝남(타임아웃), 3 = 창을 열 때 DUT가 열거되어 있지 않음(0이 아닌 다른 플래그를 덮음), 4 = 온셋과 짝 리포트 사이(짝이 없으면 창 끝까지)에 리포트를 잃었을 수 있음(링 넘침, 3회 전송 오류, babble, STALL, 응답 없는 요청, 담을 수 없어 버린 DATA 패킷), 5 = 온셋 직전에 이미 그 상태(누름 측정인데 이미 눌려 있음, 뗌 측정인데 이미 놓여 있음).
- 짝짓기는 시각으로만 합니다. 엣지 큐와 리포트 큐를 메인 루프가 시각 순서로 합쳐 꺼내고, 온셋보다 늦은 리포트가 온셋보다 먼저 처리되어도 `match.c`가 보관했다가 온셋이 오면 다시 봅니다.
- 타임아웃은 큐를 비운 뒤에만 판정합니다(`loop.c`). 메인 루프는 매 회 그 회의 시각(now)까지 찍힌 엣지와 리포트를 개수 제한 없이 모두 넘긴 다음 `ctl_poll(now)`로 창의 끝을 봅니다. 그래서 창 안에서 이미 잡힌 리포트가 큐에 남아 타임아웃(플래그 1, 2)으로 보고되는 일이 없습니다.

#### 4.3.5 호스트 테스트 (CI, 하드웨어 없이)

- `test_usbh`(`usbh.c` + `hidparse.c` 그대로, `fake/stm32h7xx_hal.h` 위의 OTG_HS 코어/HAL HCD/장치 시뮬레이터. HAL 처리 순서는 실제와 같게 SOF → 채널 인터럽트 → RXFLVL): `stamp` = 처리기의 k번째 타이머 읽기 직후에 패킷이 들어와도 리포트 시각 ≥ 패킷 시각, `order` = XFRC와 RXFLVL이 함께 서 있어도 리포트가 남음, `drop` = 한 요청에 온 두 번째 패킷은 따로 리포트(합쳐지지 않음, `resync`로 셈), 담을 수 없는 패킷은 손실로 세어지고 다음 리포트에 gap, `interleave` = 진입 시 비운 뒤 HAL 진입에서 DATA+XFRC가 들어와도 3바이트 리포트 두 개(합쳐지지 않음), `sweep` = 패킷 B를 처리기의 모든 시험 지점(진입 비움 후, HAL 진입, SOF 후, HCINT 읽은 뒤 콜백 전, 콜백 안 비움 후, HCINT 후, HAL 복귀 후, 파이프 재요청 직전, 다음 SOF 인터럽트들)에 넣어도 패킷마다 리포트 하나, 크기 정확, gap·손실 0(물리 모드: 장치는 걸린 요청에만 응답, resync 0 / 원시 모드: 상태와 상관없이 그 지점에 넣음; XFRC 동시/마커 pop 시; 앞선 패킷 A 있음/없음), `boot` = `SET_PROTOCOL boot` 수락(부트 레이아웃), 거부(인터페이스 사용 불가, `no_usable_iface`), 한 인터페이스만 거부(나머지는 리포트 프로토콜로 폴링). `stamp`/`order`/`drop`/`boot`는 해당 수정 전 `usbh.c`에서, `interleave`/`sweep`은 ea5da6c의 `usbh.c`에서 실패하는 것을 확인했습니다(6바이트로 합쳐진 리포트).
- `test_hidparse`(`hidparse.c` 그대로): HID 1.11 부록의 부트 마우스와 부트 키보드, 조이스틱과 상대/절대 포인터 혼합 장치(절대 X/Y는 움직임 아님), 리포트 ID와 16비트 X/Y·16버튼·휠·Consumer가 섞인 게이밍 마우스, 12비트 묶음 X/Y, NKRO 비트맵 키보드(실행 병합), 확장 usage·Push/Pop·long item, 잘린 항목·ID 0·짝 없는 Pop·거꾸로 된 범위·벤더 전용 디스크립터, 짧은 리포트, ErrorRollOver, 복합 장치 구성 디스크립터(OUT 엔드포인트, 알트 세팅, 벤더 인터페이스, wTotalLength, mult), bInterval → 주기(HS/FS/LS).
- `test_match`(`match.c` 그대로): 온셋-리포트 짝짓기, 온셋보다 이른 리포트, 큐 순서가 뒤바뀐 경우, 첫 온셋만 인정, 누름/뗌(상태형), 이미 그 상태(플래그 5)와 그 판정을 뒤집는 리포트, 리포트 손실(짝 전/후, 온셋 전/후, 손실 목록 넘침), 타임아웃(플래그 1, 2).
- `test_ctl`의 `dut` 그룹(`ctl.c` + `match.c`): `CLICKRUN` 2주기의 누름/뗌 `RES` 줄과 값, 다른 채널 엣지 무시, 온셋 없음, 이미 놓임, `act` 온셋의 키 실행과 뗌 타임아웃, 손실(플래그 4), DUT 없음(플래그 3), 큐 순서가 뒤바뀐 센서 짝짓기, 인자 검사, 누름 창 중 `STOP`. `drain` 그룹(`loop.c`): 창 끝 시점에 SENSE 엣지와 짝 리포트(앞에 리포트 0개 또는 150개)가 아직 큐에 있어도 타임아웃이 아니라 결과가 나옴(예전 순서에서는 플래그 1, 순서만 고치고 64개 제한을 두면 플래그 2).
- `test_ctl`의 `click` 그룹(`ctl.c` + `match.c` + `hidparse.c`, 리포트는 실제 디코더 `hid_apply`를 거침): 4.4.5.
- 짝짓기 검사를 빼거나(대기 리포트 재검사, 손실 시각 비교, 이미-그-상태 판정) 키 배열과 비트맵의 처리 순서를 바꾸면 해당 테스트가 실패하는 것을 로컬에서 확인했습니다.
- `pio run`(CI `h743`)이 `usbh.c`를 포함한 펌웨어 전체를 경고 없이 빌드합니다. `test_usbh`의 HAL은 실제 HAL의 처리 순서를 흉내 낸 것이고, 실제 코어의 타이밍, 8 kHz 지속 폴링, 타임스탬프 오차의 크기는 실보드에서만 확인됩니다(4.3.6의 3, 4).

#### 4.3.6 실보드에서 확인할 것 (DUT 호스트)

1. **호스트 기동**: `HSMODE HOST`에서 FSUSB42 SEL = HSD2, USB3300 CPEN → TPS2051C로 DUT VBUS가 켜지는지, 과전류 FLT(PE3). HS 장치의 chirp와 HS 판정, FS/LS 장치 판정, 뽑고 다시 꽂기, `HSMODE HID` ↔ `HOST` 반복 뒤 PC가 HS HID 장치를 다시 인식하는지.
2. **열거**: 8 kHz HS 마우스, 1 kHz FS 마우스, 무선 동글(복합), NKRO 키보드, 부트 전용 키보드, LS 장치에서 `DUT`/`DUTIF` 줄(VID/PID, 속도, bInterval, 프로토콜, xy/buttons/keys)이 맞는지. 허브를 꽂으면 `reason=hub`.
3. **폴링 주기**: 마우스를 계속 움직일 때 `DUTRATE` 평균이 HS bInterval 1에서 125 µs, FS 1 kHz에서 1000 µs 근처인지, `dut_lost`가 0으로 남는지(CDC가 바쁠 때 포함). USB 프로토콜 분석기(예: Total Phase Beagle USB 480)로 보드가 실제로 그 주기로 IN 토큰을 내는지.
4. **타임스탬프 오차**: 분석기의 DATA 패킷 시각과 보드 `RPT` 시각(`RPTLOG ON`)을 공통 기준(MARKER 펄스를 분석기 디지털 입력에)으로 맞춰 비교. 목표는 보통 1 µs 미만, 최악 수 µs, 항상 보드 시각 ≥ 패킷 끝(코드의 불변식은 `test_usbh stamp`가 보지만, 크기는 실측으로만 확정). DWT로 OTG_HS 처리기 실행 시간을 재서 4.3.3의 최악값을 확정.
5. **우선순위 영향**: 8 kHz 마우스를 움직이는 동안 SENSE3/4에 신호 발생기 엣지를 넣어 EXTI 시각의 흔들림이 USB 부하 없을 때와 같은지.
6. **종단 비교**: 같은 유선 마우스의 클릭을 `CLICKRUN 1 … b1`과 XLAT로 각각 재서 분포가 맞는지(폴링 대기만큼의 폭, 평균 차이). 센서 지그(PAW3950)로 `SOLRUN`을 돌려 과거 `rawinput` 결과보다 작거나 같은지(3.5).
7. **클로저와 SENSE 극성**: 4.4.6.
8. **DUT 전원**: 고전력 키보드에서 VBUS 500 mA 제한(8장 6번)과 열거 안정성.

### 4.4 클릭/키 직결 측정 (`CLICKCH`, `CLICKRUN`)

오너 방식 그대로입니다. 마우스 버튼이나 키보드 키 스위치의 **입력(신호) 단자와 GND 단자**에 리드를 연결하고, 보드가 클로저(TMUX1101 채널)로 그 스위치를 전기적으로 닫고, **스위치 노드에서 실제로 닫힌 순간**을 SENSE로 찍습니다. DUT는 보드의 HS 포트(DUT 쪽 USB-A)에 꽂고, 보드가 USB 호스트로서 그 버튼/키가 바뀐 첫 HID 리포트를 같은 타이머로 찍습니다(4.3). PC는 한 대, 측정 UI는 `web/benchmark`뿐입니다.

#### 4.4.1 채널 설정과 실행

- `CLICKCH <ch> <타깃> [배선] [온셋]`: 채널 1–4(1 CLICK, 2 SENS, 3 KEY1, 4 KEY2)마다 타깃(`b1`–`b32` = 버튼 번호, L = `b1`, R = `b2`, M = `b3`, BACK = `b4`, FWD = `b5` / `k4`–`k255` = 키 usage), 배선(`gnd` 기본, `vcc`, `matrix`), 온셋(`sense` 기본, `act`)을 저장합니다. `off`는 채널을 끕니다. 응답 `CLICKCH;ch=;target=;wiring=;onset=`. 실행 중에는 `ERR;cmd=CLICKCH;reason=busy`.
- `CLICKRUN <ch[,ch..]> <interval> <hold> <count> [alt|seq]`: 나열한 채널을 **한 번에 하나씩** 닫습니다. `alt`(번갈아) = 1, 2, 3, 1, 2, 3, …, `seq`(기본) = 첫 채널 `count`회, 다음 채널 `count`회. `count`는 채널당 회수, `interval`은 한 회차(닫음)에서 다음 회차까지, `hold`는 닫고 있는 시간입니다. 각 회차가 누름 창(닫음 → 열기 직전)과 뗌 창(열기 → 다음 닫음)을 만듭니다. 설정하지 않은 채널이 있으면 `ERR;cmd=CLICKRUN;reason=unconfigured;ch=<n>`.
- `RUN;mode=click|key|mixed;actuator=closer;ch=1,2;order=alt|seq;interval_ms=;duration_ms=;count=;target=b1,b2;wiring=gnd,gnd;onset=sense,sense;capture=board-host`, 회차마다 `RES;<index>,<latency_us>,<flag>;edge=press|release;onset=sense|act;onset_us=;total_us=;target=;ch=<n>`, 끝에 `DONE;count=<전체 회차>`.
- PR #3의 한 채널 형식 `CLICKRUN <ch> <interval> <hold> <count> <b<n>|k<usage>> [act]`도 받습니다(그 채널을 `gnd` 배선으로 설정하고 실행). 0.9.0과 다른 점: 온셋 엣지의 방향을 봅니다(0.9.0은 방향과 상관없이 첫 엣지).

#### 4.4.2 리드 연결 (단자 A, B)

채널 단자(J7 CLICK, J8 SENS, J9 KEY1, J10 KEY2)는 2핀입니다. 실크 `CLICK  A B`: 단자 블록의 1번(오른쪽, ▲ 표시) = A, 2번 = B.

| 경우 | A (SENSE 노드) | B | `JPn` B=GND | 배선 | 노드 |
|---|---|---|---|---|---|
| 공통 GND 스위치 (대부분의 마우스 버튼, 사이드 버튼, GND로 떨어지는 직결 키) | 스위치의 **입력(신호) 단자**(MCU 쪽, 풀업) | 스위치의 **GND 단자** | 열림. 보드와 GND가 이어지지 않은 DUT(배터리 무선 마우스)만 납으로 이음 | `gnd` | 닫히면 LOW |
| 공통 VCC 스위치 (드묾: 풀다운 입력, 스위치가 VCC로) | 입력 단자 | VCC 단자 | **열림** (이으면 DUT VCC 단락) | `vcc` | 닫히면 HIGH |
| 키보드 매트릭스 (어느 쪽도 GND가 아님) | **읽기 선**(풀업이 걸린 열/행, 키보드 MCU 입력) 쪽 스위치 단자 | **스캔 선**(차례로 LOW로 구동되는 행/열) 쪽 스위치 단자 | **열림** (이으면 스캔 선 단락) | `matrix` | 닫혀 있고 그 스캔 선이 구동되는 동안만 LOW |

- 점퍼: JP6 = CLICK, JP7 = SENS, JP8 = KEY1, JP9 = KEY2. 각 단자 블록 왼쪽(JP9만 배선 때문에 KEY2 단자 왼쪽 위), 실크 `B=GND` 아래의 열린 솔더 점퍼입니다.
- 클로저는 A와 B만 잇는 양방향 아날로그 스위치라 (점퍼가 열려 있으면) 어느 쪽도 보드 GND에 묶지 않습니다. 그래서 행/열 쌍 사이에서도 동작합니다. 조건: A, B 전압이 0 V–VSW 안(VSW 점퍼를 DUT 로직 전압 3.3 V / 5 V에 맞춤), DUT GND와 보드 GND가 공통. 유선 DUT는 DUT 포트(또는 같은 PC)로 이미 공통입니다. 배터리 무선 DUT는 `gnd` 배선이면 `JPn`을 잇고, `vcc`/`matrix`이면 DUT GND를 `CONTACT`/`PC IN`(J11/J12) GND 핀이나 `JPn`의 GND 쪽 패드에 따로 잇습니다. 기준이 없으면 A 노드 전압이 보드 기준으로 정해지지 않아(SENSE 분압 200 kΩ이 A를 보드 GND로 끌어당김) 열림/닫힘을 잘못 읽습니다.
- 리드는 **스위치의 두 단자에 바로** 답니다. 키마다 다이오드가 있는 키보드에서도 다이오드는 리드 바깥(스위치와 스캔 선 사이)에 그대로 남아 실제 키 누름과 같은 경로가 됩니다. 다이오드 방향은 상관없습니다(클로저가 양방향).
- 매트릭스에서 읽기 선과 스캔 선 구분: 클로저를 연 채(`OPEN n`) `EV;src=sense<n>`이 계속 나오면 A가 스캔 선에 붙은 것입니다(스캔 선은 키와 상관없이 매 스캔 LOW). A와 B를 바꿉니다. 바르게 붙이면 열려 있는 동안 EV가 없고, `CLOSE n` 동안 스캔 주기마다 LOW 펄스가 나옵니다.
- 실제 스위치는 누르지 않습니다(리드가 스위치와 병렬). 측정 중에 같은 버튼/키, 매트릭스의 같은 읽기 선에 있는 다른 키를 누르지 마세요.

#### 4.4.3 온셋과 결과의 의미

| 배선 | 누름 온셋 | 뗌 온셋 | 누름 결과 | 뗌 결과 |
|---|---|---|---|---|
| `gnd`, `vcc` (`sense`) | 닫힌 쪽으로 가는 첫 SENSE 엣지 = 스위치 노드가 실제로 닫힌 순간 | 열린 쪽으로 가는 첫 SENSE 엣지 | 닫힘 → 첫 '눌림' 리포트: 장치 디바운스/처리 + 폴링 대기 | 열림 → 첫 '놓임' 리포트 |
| `matrix` (`sense`) | 닫힌 뒤 노드가 처음 LOW가 된 순간 = **키보드가 그 키를 볼 수 있는 첫 스캔** | **클로저 명령 시각**(노드에서 뗌이 보이지 않음) | 첫 스캔 → 리포트: 스캔 대기를 뺀 디바운스/처리 + 폴링 대기. `onset_us` = 스캔 대기(0 – 스캔 주기), `total_us` = 닫힘 → 리포트(실제 누름이 겪는 전체) | 열림 → 리포트: 스캔 대기 + 디바운스/처리 + 폴링 대기(누름의 `total_us`와 비교할 값) |
| 아무 배선 (`act`) | 클로저 명령 시각(턴온 수십 ns) | 명령 시각 | 닫힘 → 리포트 전체 | 열림 → 리포트 전체 |

- 채터/바운스: 창 안에서 반대 방향 엣지(글리치)는 온셋이 아니고, 첫 온셋 뒤의 엣지(바운스, 매트릭스의 다음 스캔 펄스)는 무시합니다. 클로저 자체는 바운스가 없습니다.
- 매트릭스와 스캔 레이트: 스캔 주기 T이면 누름의 `onset_us`가 0–T에 고르게 퍼지고, 그 최댓값이 대략 T입니다. 누름 `latency`(첫 스캔 기준)와 뗌 `latency`(명령 기준)는 기준점이 다르므로 매트릭스 키보드의 누름/뗌 비교는 누름 `total_us`와 뗌 `latency`로 합니다. 유효 폴링레이트 식(3.7)은 균일한 대기 하나를 가정하므로, 매트릭스의 뗌(스캔 대기 + 폴링 대기 두 개가 섞임)에서는 폴링레이트로 읽지 마세요.
- 한계: 매트릭스 노드의 LOW 수준은 스캔 선 LOW + 다이오드 순방향 전압(실리콘 0.6–0.7 V, 쇼트키 0.3 V)이라 SENSE 임계값(DUT 쪽 약 0.84 V, 2.3)에 가깝습니다. 실리콘 다이오드 키보드는 4.4.6의 3으로 확인하세요. 스캔 슬롯이 수 µs보다 짧으면 KEY1/KEY2(SENSE3/4, EXTI)에서 놓칠 수 있습니다. 액티브 HIGH 스캔 매트릭스는 `vcc` + `act`로만 잴 수 있습니다. 홀/자석축(접점 없음)은 센서 출력 핀 직결로 잽니다(4.4.7).
- 플래그는 4.3.4 그대로입니다. `matrix` 누름에서 스캔이 hold 안에 오지 않으면(또는 A/B가 바뀌어 반대 방향만 보이면) 플래그 1입니다.

#### 4.4.4 웹

4.2 참고. 채널 표(켜기, 타깃, 키 usage, 배선, 온셋), 채널 순서, 결과 채널 선택, 채널×edge별 CSV(`-ch<n>`), `REPORT LOST · RESYNC`.

#### 4.4.5 호스트 테스트 (`test_ctl click`)

`ctl.c` + `match.c` + `hidparse.c`를 그대로 링크하고, 리포트는 실제 디스크립터 디코더(`hid_apply`)와 인터페이스 합침(`hid_state_merge`)을 거칩니다.
- 마우스 비트 마스크: 5버튼 마우스(리포트 디스크립터 해석) L/R/M/FWD를 채널 1–4에 두고 `alt` 2회. 다른 버튼이 눌린 리포트는 짝이 아니고 타깃 비트만 판정, 다른 채널의 SENSE 엣지 무시, 채널별 회차(index)와 `ch=`. `seq` 순서와 채널별 index.
- 키보드: 부트 인터페이스(6키 배열, 수식키, 배열 안 위치 무관, ErrorRollOver는 상태 유지 = 거짓 뗌 없음)와 NKRO 비트맵 인터페이스(리포트 ID 4)를 한 장치로 합쳐 같은 키를 어느 인터페이스에서 받아도 판정.
- 스위치 노드의 채터: 닫힘 전 반대 방향 글리치, 닫힘 뒤 바운스(누름/뗌 모두), 반대 방향 엣지만 있으면 플래그 1, `vcc` 배선의 반대 극성.
- 매트릭스: 첫 스캔 펄스가 온셋(`onset_us` = 스캔 대기), 다음 스캔 펄스 무시, 뗌은 `onset=act`.
- 리포트 손실: 누름 온셋 뒤 손실 → 플래그 4, 짝 리포트 자체의 gap → 4, 창 사이(이전 창) 손실은 영향 없음, 눌림 리포트를 잃고 다음 상태 리포트가 온 경우 4.
- 타임아웃(플래그 2, 누름과 뗌), 이미 눌린 상태(플래그 5), 인자 검사(`CLICKCH`, 채널 목록 `1,1`·`1,`·`5`·`12`, 순서 인자), 설정 안 된 채널, 실행 중 `CLICKCH` 거부.
- 방향 검사를 빼거나, 매트릭스 뗌을 `act`로 바꾸지 않거나, `alt` 순서를 `seq`로 바꾸면 해당 테스트가 실패하는 것을 로컬에서 확인했습니다. `dut`, `drain` 그룹(PR #3)은 새 형식의 `RUN`/`RES` 줄로 그대로 통과합니다.
- CI: `h743-host-test`(`make -C firmware/h743/test`)와 `h743`(`pio run`, 경고 없음).

#### 4.4.6 실보드에서 확인할 것 (클릭/키)

1. **리드와 극성**: 유선 마우스 L 버튼(`gnd`)에서 `CLOSE 1` → `EV;src=sense1;node=low`가 `ACT` 뒤 1 µs 안에, `OPEN 1` → `node=high`. `vcc` 장치가 있으면 반대. 리드를 단 채 열려 있는 동안 리포트가 나오지 않는지(클로저 누설로 인한 유령 클릭 없음, 긴 `interval`에서 플래그 5가 0).
2. **채널 간 간섭**: L/R/M/사이드 4채널 `alt` 실행에서 한 채널을 닫는 동안 다른 버튼 비트가 리포트에 나오지 않는지, 다른 채널의 SENSE에 엣지가 없는지.
3. **매트릭스 수준**: 매트릭스 키보드(실리콘 다이오드, 쇼트키, 다이오드 없음)에서 `CLOSE 3` 동안 A 노드를 스코프로 보고 LOW 수준이 SENSE 임계값(DUT 쪽 약 0.84 V)보다 충분히 낮은지, `EV;src=sense3` 펄스가 스캔 주기마다 빠짐없이 나오는지(짧은 스캔 슬롯과 EXTI).
4. **매트릭스 온셋**: `onset_us` 분포가 0 – 스캔 주기에 고르게 퍼지는지(키보드의 알려진 스캔 레이트와 비교), `act` 실행의 누름 latency 분포 ≈ `sense` 실행의 `total_us` 분포인지.
5. **A/B 뒤바뀜 진단**: 일부러 바꿔 달았을 때 `OPEN` 상태에서 스캔 펄스가 보이는지(4.4.2의 진단이 맞는지).
6. **온셋 시각 정확도**: 스코프/로직 분석기로 A 노드 엣지와 MARKER(클로저 명령 미러)를 함께 찍어, 보드의 `onset_us`가 실제 엣지와 맞는지. SENSE1/2(TIM2 캡처)와 SENSE3/4(EXTI, 4.3.3 우선순위) 차이.
7. **종단 비교**: 같은 유선 마우스 L 클릭을 `CLICKRUN`과 XLAT로 각각 재서 분포(폴링 대기만큼의 폭, 평균 차이)가 맞는지(4.3.6의 6). 무선 마우스는 `JP6`(B=GND)을 이어서(`gnd` 배선).
8. **웹**: 4채널 `alt` 실행에서 결과 채널 선택, 채널×edge별 CSV 이름과 본문, `REPORT LOST · RESYNC` 값이 `STATUS`와 같은지.

#### 4.4.7 홀/자석축 스위치 (SOT-23 출력 직결)

홀(자석축) 키보드는 접점이 없으므로, 키 아래 **홀 센서(SOT-23)의 출력 핀**에 리드를 납땜하고 클로저로 그 출력을 **센서 GND로 잠깐 끌어** "끝까지 눌림"을 흉내 냅니다. 이것은 구동 중인 출력을 일부러 단락시키는 일이라, 아래 조건을 모두 지킬 때만 합니다. 회로 변경은 없습니다(지금의 2핀 단자와 TMUX1101 경로).

**먼저 출력 형식을 확인합니다** (센서 데이터시트, 모르면 품번으로 찾기):
- **오픈 드레인 / 풀업 출력**(디지털 홀 스위치 다수): 끌어내리는 동안 흐르는 전류는 풀업 저항이 정합니다(3.3 V / 10 kΩ = 0.33 mA). 직결해도 됩니다.
- **푸시풀 출력**(선형 홀 센서 49E 급, 대부분의 아날로그 출력): 끌어내리면 출력단이 자기 전류 한계까지 GND로 흘립니다. 데이터시트에 **출력 단락 전류 또는 출력 전류 정격(source current, short-circuit current)**이 있고, 그 값이 TMUX1101 연속 정격(150 mA @ 25 °C, 120 mA @ 85 °C)과 센서 자체의 절대 최대 정격 안일 때만 직결합니다.
- **출력 형식이나 출력 전류 정격을 알 수 없으면 직결하지 마세요.** 이 보드에는 직렬 전류 제한이 없습니다(센서가 망가지거나, 정격 밖 단락이 반복되어 수명이 줄 수 있음).

**연결: B는 항상 센서 GND, VCC에는 절대 잇지 않습니다.**
1. 키보드 회로도나 실측으로 센서의 VCC/GND/OUT 핀을 찾습니다. 센서 전원 전압(3.3 V/5 V)을 재서 **VSW 점퍼를 같은 전압**으로 맞춥니다.
2. 키를 끝까지 눌렀을 때 OUT 전압이 쉴 때보다 **내려가는** 배치일 때만 직결로 잽니다(OUT → GND가 곧 "눌림"). 눌렀을 때 **올라가는** 배치는 VCC로 끌어야 하므로 이 방법으로 재지 않습니다(VCC로 끄는 것은 금지, 아래). 자석 방향에 따라 다르므로 한 키에서 재 봅니다.
3. 리드: **A = 센서 OUT 핀, B = 센서 GND 핀**. 짧게(10 cm 안팎), 꼬아서. DUT USB(보드 DUT 포트)로 GND가 공통이므로 `JPn`(B=GND)은 열어 둡니다.
4. `CLICKCH <ch> k<usage> gnd sense`(쉴 때 OUT이 SENSE 임계값보다 충분히 높을 때) 또는 `CLICKCH <ch> k<usage> gnd act`(그렇지 않거나 스캔 키보드일 때, 아래). 키보드 소프트웨어의 작동점/래피드 트리거 설정은 측정 중 고정하고 기록합니다.

**구동은 시간이 정해진 펄스로만** (`PULSE`, `CLICKRUN`). **`CLOSE n`은 쓰지 않습니다.** `CLOSE`는 `OPEN`/`STOP`이 올 때까지 무기한 닫혀 있고, 웹 페이지가 닫히거나 PC가 멈추면 단락이 그대로 남습니다.
- 펌웨어가 클로저에 강제하는 한계는 넓습니다. `PULSE <ch> <ms>`는 1–5000 ms(메인 루프가 시각에 풀어 줌), `CLICKRUN`은 `hold < interval ≤ 60000 ms`, 횟수 ≤ 100000뿐입니다. 클로저는 SOL/EM/MARKER의 하드웨어 가드(`CTL_MAX_ON_MS` = 500 ms, `guard.c`) 대상이 **아니며**, 듀티 제한도 `hold < interval` 외에는 없습니다. 그러므로 아래 값은 **사람이 지키는 규칙**입니다.
- 푸시풀 출력: **hold ≤ 20 ms, 듀티(hold/interval) ≤ 10 %** (예: `CLICKRUN <ch> 200 20 <count>`, 확인용 `PULSE <ch> 20`). 키보드가 눌림을 인식하는 데 스캔 몇 번(수 ms)이면 충분하므로 20 ms로 측정에 지장이 없습니다. 데이터시트가 단락 지속 시간을 더 짧게 정하면 그 값을 씁니다.
- 오픈 드레인 / 풀업 출력: 전류가 풀업으로 제한되므로 일반 클릭과 같은 hold를 써도 되지만, 그래도 `CLOSE`는 쓰지 않습니다.
- 처음 확인도 `PULSE <ch> 20`으로 합니다. 키 하나가 잠깐 눌렸다 떼어지는지, 다른 키가 같이 바뀌지 않는지 봅니다.

동작과 한계(회로도 `closers.kicad_sch`, 펌웨어 `match.c`/`ctl.c` 기준):
- **SENSE 온셋(`gnd sense`)**: 쉴 때 선형 센서의 OUT은 보통 VCC/2 근처(3.3 V에서 약 1.65 V)라 SENSE 임계값(DUT 쪽 약 0.84 V)보다 높고, 클로저가 닫히면 0 V 가까이 떨어져 엣지가 생깁니다(클로저 엣지 = 노드가 임계값을 지난 순간). 노드가 레일로 가는 시간은 리드와 센서 출력 커패시턴스로 정해지며 µs 미만입니다. 쉴 때 OUT이 0.84 V에 가깝거나 아래인 센서/자석 배치에서는 엣지가 없거나 흔들리므로 `act`(클로저 명령 시각, TMUX 턴온 수십 ns)를 씁니다.
- **센서 전원을 스캔하는 키보드**(행마다 센서 전원을 껐다 켜는 방식): 전원이 꺼진 동안 OUT이 0 V라 열린 상태에서도 SENSE에 스캔 펄스가 보입니다(`EV;src=sense<n>`이 계속 나옴). 이 경우 `gnd act`를 씁니다. 꺼진 센서의 OUT을 VCC로 끌면 출력 핀 ESD 다이오드로 센서에 역전류가 들어가므로, 이 점에서도 **B를 VCC에 잇지 않습니다**.
- 키보드 펌웨어가 보정 범위를 벗어난 값(레일에 붙은 값)을 센서 고장으로 보고 무시하면 측정이 안 됩니다. 첫 `PULSE` 확인에서 리포트가 나오지 않으면 이 경우입니다.
- 결과는 "센서 출력이 GND로 간 순간 → 첫 리포트"입니다. 실제 키 누름에는 자석이 작동점까지 움직이는 시간과 키보드의 ADC 필터/작동점 판정이 더 있으므로, 작동점 자체는 7장(리니어 스테이지)의 일입니다. 직결할 수 없는 센서(푸시풀 정격 미상, 눌림 = OUT 상승)도 7장 방법으로 잽니다.

---

## 5. 회로도와 ERC

- 계층 구조: 루트 + 하위 시트 6개(Power, MCU, USB, Closers, EM driver, Solenoid driver). 시트 사이는 글로벌 레이블, 전원은 파워 심볼과 PWR_FLAG로 연결했습니다. MCU의 미사용 핀은 모두 No-Connect입니다.
- **KiCad 9 표준 라이브러리만** 씁니다.
- 검증(KiCad 9.0.9, `kicad-cli sch erc --severity-all`): **오류 0, 경고 1, 제외 1**.
  - 경고: USB3300 `REG_EN`(양방향)이 +3V3(AMS1117 출력)에 연결됨. 내부 1.8 V 레귤레이터를 켜기 위한 의도된 연결입니다.
  - 제외: USB3300 15번과 26번 핀(VDD1.8)은 데이터시트(DS00001783C)에 따라 하나의 디지털 1.8 V 레일(`PHY_VDD18`, 4.7 µF 2개)로 묶었습니다. 29번 핀(VDDA1.8)은 데이터시트대로 별도 넷 `PHY_VDDA18`(4.7 µF)로 둡니다. KiCad 심볼은 15번과 26번 핀을 둘 다 Power output으로 정의해 이 연결에 "Power output 대 Power output" 오류를 내므로, 이 핀 쌍 하나만 `itlubs-bench.kicad_pro`의 `erc_exclusions`에 사유와 함께 제외했습니다(생성기의 UUID가 결정적이라 다시 생성해도 유지됩니다). 다른 Power output 충돌은 그대로 오류로 잡힙니다.
  - 내보낸 넷리스트를 생성 스크립트의 의도 넷 113개와 비교해 모두 일치함을 확인했습니다(우발적 단락 없음).
- H743의 VCAP 두 핀은 심볼에서 Power output이라 같은 넷이면 ERC 오류가 나므로 VCAP1/VCAP2로 나누고 각각 2.2 µF를 달았습니다(칩 내부에서 연결됨).
- `different_unit_net` 규칙은 프로젝트에서 꺼 두었습니다(KiCad 9.0.9 `kicad-cli`가 PWR_FLAG가 있는 넷에서 이 검사 중 segfault). 다중 유닛 심볼이 없어 놓치는 검사는 없습니다.
- CI: `kicad-erc` 잡이 `--severity-error --exit-code-violations`로 실행합니다.
- `tools/gen_schematic.py`는 초기 생성용입니다. GUI에서 편집을 시작하면 다시 생성하지 마세요.
- PCB 배치와 배선은 6장에 있습니다.

### 데이터시트로 확정할 항목
- TMUX1101: VSW 5 V에서 SEL 입력 임계값(3.3 V 구동), Ron, 누설.
- TLV3501: SHDN 극성(현재 GND = 동작으로 가정).
- FSUSB42: 480 Mbit/s 대역폭과 아이 마진(필요하면 TS3USB30 등으로 교체).
- DRV8871: ILIM 값(현재 30 kΩ). EM OUT 부하는 불명입니다.
- 솔레노이드: TSN0101B의 코일 저항과 인덕턴스(1.2 A 가정), SMAJ18A 클램프 전압, BUK9M15-60EX의 5 V Rds(on)과 LFPAK33 발열, 빠른 감쇠/느린 감쇠 중 기본값.
- USB3300: VBUS 핀 처리(장치 모드에서는 VBUS 감지를 끔), 1.8 V 핀 커패시터 값과 배치.
- H743 VOS0(480 MHz) 사용 여부(현재 400 MHz).

---

## 6. PCB 레이아웃 (v0.8)

> **주문 전 상태.** 아래 파일은 제조사에 올리지 않았고 주문도 하지 않았습니다. 6.7의 확인 항목을 끝낸 뒤 주문하세요.

### 6.1 보드와 커넥터 배치

- **크기 100 × 100 mm, 1.6 mm, 4층**, 모서리 M3 구멍 4개(현행 보드와 같음). 부품은 **윗면에만** 실장합니다(SMT 166개, 스루홀 21개).
- 현행 보드(`reference photo, not in repo`)의 커넥터 면을 유지했습니다.
  - 왼쪽 변: 12 V 잭(J1, 위), `SOL12V` 입력(J15), `SOL OUT`(J16), `EM OUT`(J14, 아래).
  - 오른쪽 변: `CONTROL` USB-C(J4, 위), `DUT` USB-A(J6, 가운데), `HS HID` USB-C(J5, 아래).
  - 아래 변: 클로저 단자 `CLICK`, `SENS`, `KEY1`, `KEY2`(J7–J10, 각 A/B 2핀 5.08 mm, KF128-5.08-2P C474952)와 각 단자 왼쪽의 솔더 점퍼 `B=GND`(JP6–JP9, 열림. JP9는 KEY2 왼쪽 위). A(1번)와 B(2번) 핀 위치는 3핀 블록 때와 같습니다.
  - 위 변: `MOTION`(J13), `CONTACT`(J11), `PC IN`(J12).
- **커넥터 표와 실크**. 사용자가 배선하는 커넥터마다 영문 이름/핀 극성 라벨 옆에 **한글 용도 라벨**을 넣었습니다(TrueType `Noto Sans CJK KR`, 1.2 mm. Gerber에서 외곽선으로 바뀌므로 제조사에는 글꼴이 필요 없음). 앞면에 자리가 없으면 커넥터 바로 뒤의 **뒷면 실크**에 넣었습니다(아래 "면" 열). 위치는 `tools/finish_pcb.py`의 `KLABELS`가 패드, 부품 외곽, 다른 실크를 피해 고릅니다.

  | Ref | 커넥터 | 실크(영문, 핀 순서) | 실크(한글 용도) | 면 |
  |---|---|---|---|---|
  | J1 | 12 V 배럴 잭 | `12V (EM)` | 12V 전원 (EM용) | 앞 |
  | J15 | 5.08 mm 2핀 | `SOL12V + GND` | 솔레노이드 12V 전원 | 앞 |
  | J16 | 5.08 mm 2핀 | `SOL OUT +12V SW` | 솔레노이드 출력 | 앞 |
  | J14 | 5.08 mm 2핀 | `EM OUT  NO GND CLIP` | 전자석(EM) 출력 | 앞 |
  | J7 | 5.08 mm 2핀 | `CLICK  A B` | 마우스 클릭 직결 | 앞 |
  | J8 | 5.08 mm 2핀 | `SENS  A B` | 마우스 버튼2 직결 | **뒤** |
  | J9 | 5.08 mm 2핀 | `KEY1  A B` | 키보드 키1 직결 | **뒤** |
  | J10 | 5.08 mm 2핀 | `KEY2  A B` | 키보드 키2 직결 | 앞 |
  | JP6–JP9 | 솔더 점퍼(열림) | `B=GND` | (4.4.2) | 앞 |
  | J13 | 2.54 mm 2핀 헤더 | `MOTION SIG GND` | 센서 MOTION 9번 / GND 3번 | 앞 |
  | J11 | 5.08 mm 2핀 | `CONTACT SIG GND` | 스위치 접점 감지 입력 | **뒤** |
  | J12 | 5.08 mm 2핀 | `PC IN SIG GND` | 외부 기준 입력 (포토다이오드) | **뒤** |
  | J3 | 2.54 mm 2핀 헤더 | `MARKER`, 핀 옆 `OUT`/`GND` | 마커 출력 (로직 분석기) | **뒤** |
  | J4 | USB-C | `CONTROL` | PC 연결 (웹, 전원) | 앞 |
  | J5 | USB-C | `HS HID` | PC HID 출력 | 앞 |
  | J6 | USB-A | `DUT` | 측정 장비(DUT) | 앞 |

  J8 `SENS`는 현행 보드의 `SENS OUT` 단자 이름을 이어받은 두 번째 클로저 채널(CLICKCH 2)입니다. 웹의 기본 타깃이 마우스 R 버튼(`b2`)이라 "마우스 버튼2 직결"로 적었고, 실제로는 어떤 스위치에도 쓸 수 있습니다. J8/J9의 한글 라벨은 앞면에서 들어갈 자리가 두 채널 사이(이웃 채널 라벨처럼 읽히는 곳)뿐이라 뒷면의 자기 단자 핀 바로 아래에 넣었습니다(`finish_pcb.py`의 `KBACK`). 보드 이름(`itlubs-bench v0.8`)은 앞면에서 J8 단자 몸체에 가려져 있어 뒷면(오른쪽 아래, J5 뒤쪽)으로 옮겼습니다.
- 현행 보드와 다른 점과 이유:
  - **CONTACT를 위 변으로 옮김**: 타이밍 입력(MOTION, CONTACT, PC IN)을 한 변에 모아 솔레노이드/EM 12 V 루프(왼쪽 변)에서 떼어 놓았습니다.
  - **KEY1/KEY2 단자 추가**(v0.8 회로도의 4채널 클로저).
  - **DUT USB-A를 CONTROL과 HS HID 사이에** 둠: FSUSB42 핀 순서(HSD2가 HSD1보다 위)에서 쌍이 서로 교차하지 않는 유일한 배치입니다.
  - **EM OUT을 왼쪽 변 아래로**: 12 V 잭과 DRV8871을 같은 변에 두어 고전류 경로를 짧게 했습니다.
  - **DC 잭은 하나**(v0.8 회로도). SOL12V는 단자 입력이고, `JP4`(SOL<-12V)를 꽂으면 잭에서 공급합니다.

### 6.2 적층 (JLCPCB JLC04161H-7628)

| 층 | 두께 | 용도 |
|---|---|---|
| F.Cu | 35 µm (1 oz) | 부품, 신호, USB 차동쌍, GND 채움 |
| 프리프레그 7628 | 0.2104 mm, εr 4.4 | |
| In1.Cu | 15.2 µm | **GND 전면** (끊김 없음) |
| 코어 | 1.065 mm, εr 4.6 | |
| In2.Cu | 15.2 µm | **+3V3 전면** |
| 프리프레그 7628 | 0.2104 mm | |
| B.Cu | 35 µm | 신호, 점퍼, GND 채움 |

마감은 무연 HASL입니다. 스택업은 `.kicad_pcb`의 Board Setup에 들어 있습니다.

**4층 + 한 면 실장을 고른 이유.** 오너는 양면 실장과 2층도 허용했지만, 2층에서는 USB HS 쌍과 ULPI 12가닥 밑에 끊기지 않는 GND 기준면을 둘 수 없습니다(신호와 전원이 같은 두 층을 나눠 써야 함). 2층 1.6 mm에서 90 Ω 차동을 만들려면 선폭이 1 mm 가까이 되어 USB-C/QFN 패드에 들어가지 않습니다. 4층 JLC 표준 스택업은 추가 비용 없이 0.21 mm 프리프레그 위 마이크로스트립을 주므로 그대로 썼습니다. 부품은 위에 모두 들어가서 양면 실장(PCBA 비용 증가)은 쓰지 않았습니다.

### 6.3 넷 클래스와 규칙

| 클래스 | 선폭 | 간격 | 넷 |
|---|---|---|---|
| Default | 0.2 | 0.15 | 나머지 |
| Power | 0.4 | 0.15 | +5V, +3V3, VSW, PHY 1.8 V 등 |
| HighCurrent | 1.0 | 0.25 | +12V, SOL_*, EM 출력 |
| USB_HS / USB_FS | 0.28 (쌍 간격 0.17) | 0.15 | PHY/HID/DUT D±, CTL D± |
| ULPI | 0.2 | 0.15 | ULPI_D0–D7, CK, DIR, NXT, STP, RST |
| Closer | 0.3 | **0.3** | 클로저 A/B 노드, 외부 입력 |

`itlubs-bench.kicad_dru`의 추가 규칙: USB 쌍과 바깥층 GND 채움 사이 0.5 mm, Closer와 HighCurrent 사이 **1.0 mm**, HighCurrent와 채움 사이 0.4 mm. 제조 규칙은 JLC 4층 기준(최소 선폭/간격 0.127 mm, 비아 0.45/0.2 mm, 외곽까지 0.3 mm)입니다.

### 6.4 중요 넷에서 지킨 것

- **USB HS D+/D− 90 Ω 차동**: L1 마이크로스트립(In1 GND 기준), 선폭 0.28 mm, 간격 0.17 mm. Hammerstad–Jensen + 결합 보정으로 약 90 Ω(솔더마스크 아래에서는 몇 Ω 낮음)입니다. 쌍은 스크립트로 직접 그렸습니다(`route_pcb.py preroute()`): PHY → FSUSB42 → USBLC6 → HS HID USB-C / DUT USB-A, CONTROL은 MCU → USBLC6 → USB-C. 극성이 맞지 않는 곳(PHY → FSUSB42)은 D+를 비아로 한 번 B.Cu로 내려 D− 아래를 건너게 했고, USB-C의 A6/B6, A7/B7은 패드 뒤 작은 비아(0.45/0.2)와 B.Cu 점퍼로 묶었습니다. B.Cu에서 가장 가까운 면은 In2(+3V3)이므로, **PHY_DP 교차 구간(3.0 mm)과 HS HID USB-C 점퍼 밑에는 In2에 GND 섬**(구간 양옆 1 mm, `review_fixes.py`)을 두어 HS 쌍이 어디서나 GND를 기준으로 합니다. 쌍이 층을 바꾸는 비아마다 0.65 mm(HID 점퍼는 0.65–1.53 mm) 안에 GND 복귀 비아가 있고, 이 비아가 In1 GND와 In2 GND 섬을 잇습니다. `tools/check_ulpi.py`가 USB_HS 넷의 B.Cu 구간이 +3V3 면 위를 지나지 않는지 CI에서 검사합니다(리뷰 전 보드에서는 PHY_DP 2.1 mm로 실패). 쌍 근처 바깥층 채움은 0.5 mm 떨어뜨려 코플래너가 되지 않게 했습니다. KiCad는 `DP/DM` 이름을 차동쌍으로 인식하지 못해 차동쌍 DRC는 적용되지 않습니다(기하는 스크립트가 보장).
- **ULPI**: PHY(U8)를 MCU 바로 아래에 두고, ULPI 넷을 다른 넷보다 먼저 배선해 잠갔습니다(Freerouting 1단계). MCU의 ULPI 핀이 패키지 세 변에 흩어져 있어(STP/DIR/NXT 왼쪽, D0–D6/CK 아래, D7 위) 길이가 7.7–36.6 mm로 벌어집니다.

  | 넷 | 길이 (mm) | CK 대비 (mm / ps) |
  |---|---|---|
  | ULPI_CK | 19.9 | 0 |
  | D0 / D1 / D2 / D3 | 21.0 / 7.7 / 7.7 / 9.4 | +1.1 / −12.2 / −12.2 / −10.5 → +6 / −74 / −74 / −64 |
  | D4 / D5 / D6 / D7 | 9.4 / 13.5 / 15.7 / 25.9 | −10.5 / −6.4 / −4.2 / +6.0 → −64 / −39 / −25 / +36 |
  | NXT / STP / DIR | 28.3 / 36.6 / 34.3 | +8.3 / +16.6 / +14.4 → +51 / +101 / +87 |

  사행(미앤더) 맞춤은 하지 않았습니다. 60 MHz(주기 16.7 ns)에서 전체 편차 28.9 mm ≈ 175 ps, CK 대비 최대 +16.6 mm ≈ +101 ps(약 6 ps/mm)로 주기의 1 % 안쪽이고, USB3300 출력 지연과 STM32H7 셋업/홀드 여유(ns 단위)에 비해 작습니다. 사행을 넣으면 MCU-PHY 사이의 좁은 공간에서 다른 신호와 결합이 늘어 득보다 실이 크다고 봤습니다. `tools/check_ulpi.py`가 CI에서 각 선 ≤ 40 mm, 전체 편차 ≤ 32 mm, CK 대비 ≤ ±18 mm를 검사합니다. KiCad 9.0.9는 `.kicad_dru`에 간격 규칙이 함께 있으면 `length`/`skew` 규칙을 적용하지 않아 스크립트로 검사합니다. ULPI_RST는 정적 신호라 제외했습니다. F.Cu 구간은 끊김 없는 In1 GND면을 기준으로 하고, 비아 두 개로 B.Cu를 지나는 구간(CK, D5–D7, NXT, STP, DIR)은 In2 +3V3면을 기준으로 합니다(두 면은 디커플링 커패시터로 묶여 있고, 60 MHz 단일 종단 신호에서는 문제 되지 않는 수준). 층을 바꾸는 비아 12개마다 GND 비아를 붙였습니다: 10개는 1.6 mm 안(대부분 0.7 mm), MCU 쪽 D7 비아는 LQFP 패드 열과 신호선 사이에 자리가 없어 2.45 mm(MCU 몸체 아래), PHY 쪽 STP 비아는 기존 GND 비아까지 2.2 mm입니다.
- **EM OUT (DRV8871, 최대 3.6 A)**: EM_OUT1/EM_OUT2 모두 1.5 mm입니다. EM_OUT2는 F.Cu로 J14 2번까지 그대로 가고, EM_OUT1은 U24 6번 핀에서 1.2 mm로 위(북쪽)로 빠져 0.6/0.3 mm 비아 3개(0.75 mm 간격)로 B.Cu에 내려간 뒤 1.5 mm로 J14 1번까지 갑니다(전에는 패드 안의 0.45 mm 비아 1개와 0.8 mm 선). PGND(7번) → C50(VM 바이패스) GND 연결은 이 비아 열 위쪽(0.3 mm)으로 옮겼습니다.
- **패드 밖 비아**: SMD 패드에 걸친 비아는 모두 패드 밖으로 옮기고 짧은 선으로 이었습니다(도그본, `review_fixes.py`: D8/D10/D12 1번, U7 5번, U17 5번, J4 A9/B4, U1 1번, Y1 2번, C18 2번, U3/U5 5번). U3 5번은 이미 있던 같은 넷 비아로 합쳤고, U5 5번(DUT ESD의 VBUS)은 DUT 쌍의 45° 꺾임 두 곳을 0.2 mm 동쪽으로 밀어 자리를 만들었습니다(쌍 길이, 쌍 내 길이 차 변화 없음). 남은 것은 **USB3300(U8) 노출 패드의 GND 비아 4개**뿐이며, 패드가 QFN 핀으로 둘러싸여 패드 밖으로 뺄 곳이 없어 그대로 두고 **비아 메움+캡(via-in-pad) 공정으로 주문**합니다(6.8의 11번, `fab/FAB-NOTES.txt`). `tools/check_via_in_pad.py`가 CI에서 SMD 패드에 걸친 비아를 찾고, 허용 목록은 U8 33번 패드 하나입니다.
- **크리스털**: HSE 25 MHz(Y1)는 MCU OSC 핀에서 패드 중심 기준 4–6 mm, PHY 24 MHz(Y2)는 XI/XO 핀에서 5–7 mm입니다. 부하 커패시터는 크리스털 패드에 붙였고, 크리스털 아래는 In1 GND면입니다.
- **디커플링**: VDD 핀마다 100 nF를 그 핀 바로 옆에 두고(배치 스크립트의 `ANCHOR`), 핀 → 커패시터 → 비아(In2 +3V3) 순서로 짧게 연결했습니다. 커패시터 GND 패드는 가장 가까운 비아로 In1에 내립니다. VCAP 2.2 µF와 PHY 1.8 V 4.7 µF도 같은 방식입니다.
- **솔레노이드/EM 고전류 루프**: 왼쪽 변에 모았습니다. J15 → F3 → D16 → SOL_12V 노드(C52, D17, D19) → J16 → Q1 드레인 → Q1 소스 → GND 비아. 1.0 mm 선이고, 루프 부품 전체가 약 26 × 19 mm 안에 들어갑니다(실제 전류 루프는 그보다 작음). 가장 가까운 타이밍 입력 비교기(U23)까지 약 28 mm, 클로저 채널(U11)까지 약 20 mm 떨어져 있고, Closer 넷과는 DRC 규칙으로 1.0 mm 이상 떨어집니다.
- **클로저 채널**: 4채널을 아래 변을 따라 16.4 mm 간격으로 같은 모양으로 배치했습니다(단자 → ESD → TMUX1101 / CPC1017(미실장) → 분압 → TLV3501). A/B 노드는 Closer 클래스(0.3 mm 간격)이고, 채널 사이에는 GND 채움과 스티칭 비아가 들어갑니다.
- **MOTION/SENSE 입력**: 비교기(U21–U23)를 위 변 단자 바로 아래에 두어 입력선이 짧고, 각 입력 옆에 단자의 GND 핀이 있어 복귀 경로가 같은 커넥터로 돌아갑니다. 비교기 히스테리시스 저항은 핀 옆에 고정했습니다.
- **GND**: In1 전면 + F/B.Cu 남는 곳 GND 채움 + 4 mm 격자 스티칭 비아 154개.

### 6.5 DRC

`kicad-cli pcb drc --severity-all --schematic-parity` (KiCad 9.0.9) 결과: **오류 0, 미연결 0, 회로도 불일치 0**. CI(`kicad-drc` 작업)가 같은 검사를 `--severity-error --exit-code-violations`로 돌려 오류가 하나라도 있으면 실패하고, `tools/check_ulpi.py`로 ULPI 길이와 USB HS 기준면을, `tools/check_via_in_pad.py`로 패드에 걸친 비아를 검사합니다. 보고서 전체는 `fab/drc.rpt`에 있습니다.

남은 경고 83개는 모두 실크 관련이며 아래 이유로 면제했습니다.

| 경고 | 개수 | 이유 |
|---|---|---|
| `silk_edge_clearance` | 26 | 판 가장자리에 걸치는 커넥터(USB-C, USB-A, 배럴 잭, 터미널 블록)의 외곽 실크가 판 밖으로 나감. 부품 모양 그대로이고, JLC는 판 밖 실크를 잘라냄 |
| `silk_overlap` | 46 | 커넥터 옆 기능 라벨과 부품 번호가 부품 외곽선(주로 D18/D19, C7, 단자)에 닿음. 전기적 문제는 없지만, 3D 렌더에서 몇몇 라벨이 부품에 일부 가려짐(아래 6.8의 10번) |
| `silk_over_copper` | 11 | 커넥터 라벨이 구리 위에 걸침. Gerber를 `--subtract-soldermask`로 내보내 패드 위 실크는 잘려 나감 |

한글 라벨은 TrueType 글꼴이라 CI 러너처럼 `Noto Sans CJK KR`이 없는 환경에서는 KiCad가 대체 글꼴로 크기를 계산해 실크 경고 개수가 조금 다를 수 있습니다(경고라 CI 결과에는 영향 없음). `fab/` 파일은 글꼴이 설치된 환경에서 만들었습니다(`fonts-noto-cjk`). `finish_pcb.py`는 글꼴이 없으면 멈춥니다.

라우팅 과정에서 실제로 고친 것(경고로 남기지 않음): 스크립트 사전 배선끼리 겹치거나 교차하던 같은 넷 선분(Freerouting 정규화가 멈추는 원인), 수리 배선이 기존 비아 위에 비아를 겹쳐 놓던 문제(구멍 간격 0 mm), J2 9번 GND 핀의 열 스포크 부족(솔리드 연결로 변경), DNP/장착 구멍의 BOM 속성과 `NC/TDI` 넷 이름의 회로도 불일치.

### 6.6 제조 파일 (`hardware/kicad/fab/`)

| 파일 | 내용 |
|---|---|
| `itlubs-bench-v0.8-gerbers.zip`, `gerbers/` | Gerber X2(4층, 마스크, 실크, 페이스트, 외곽) + Excellon 드릴(PTH/NPTH 분리) |
| `bom-jlcpcb.csv` | JLCPCB BOM (Comment, Designator, Footprint, LCSC Part #). SMT 부품만 |
| `cpl-jlcpcb.csv` | JLCPCB CPL (Designator, Mid X/Y, Layer, Rotation). 회전은 JLC 보정 포함 |
| `bom-full.csv` | 전체 부품(스루홀 수작업, 미실장 포함), MPN과 LCSC 번호 |
| `itlubs-bench-v0.8.pdf` | 층별 도면 |
| `render-top.png`, `render-bottom.png` | `kicad-cli pcb render` 3D 렌더 |
| `drc.rpt` | DRC 보고서 |
| `FAB-NOTES.txt` | 주문 옵션 메모 (비아 메움+캡, 스택업, 마감) |

다시 만드는 순서(`hardware/kicad`에서, KiCad 9.0, Freerouting 1.9.0 + Java 21):

```
python3 tools/build_pcb.py        # 회로도 넷리스트 → 부품 배치, 판, 넷 클래스, 스택업
python3 tools/route_pcb.py --workdir /tmp/fr --freerouting ~/tools/freerouting-1.9.0.jar
                                  # USB 쌍/고전류/디커플링 스크립트 배선 → Freerouting 2단계
python3 tools/repair_route.py     # Freerouting이 남긴 미연결을 A* 미로 배선으로 마무리
python3 tools/finish_pcb.py       # GND 채움, 스티칭 비아, 실크 라벨, 채움 계산
python3 tools/review_fixes.py     # 리뷰 반영: 패드 밖 비아, In2 GND 섬 + 복귀 비아, EM 출력 1.5 mm / 비아 3개
python3 tools/make_fab.py         # fab/ 전체
```

v0.8의 2핀 클로저 단자(J7–J10)와 `B=GND` 점퍼(JP6–JP9)는 전체를 다시 배선하지 않고 **배선된 보드를 부분 수정**해 넣었습니다. Freerouting은 매번 결과가 달라, 다시 돌린 네 번 모두 MCU 아래쪽에 미연결이 남거나 ULPI 길이 검사(`check_ulpi.py`)를 넘지 못했기 때문입니다(기존 배선은 CK 19.9 mm, 퍼짐 28.9 mm로 통과). 그래서 현재 보드는 아래 순서로 만들었습니다.

```
python3 tools/gen_schematic.py    # 회로도 (J7–J10 2핀, JP6–JP9)
python3 tools/closer_terminals.py # 같은 자리에서 J7–J10 풋프린트 교체, 패드 넷 갱신, JP6–JP9를 가장 가까운 빈자리에
python3 tools/repair_route.py     # JP와 바뀐 단자 패드까지 A* 배선
python3 tools/finish_pcb.py --silk-only   # 영문/한글 라벨, 부품 번호, 채움 (GND 채움/스티칭은 그대로)
python3 tools/review_fixes.py     # 패드 위 비아 정리 (JP9 1번의 CH4_B 비아를 도그본으로)
python3 tools/make_fab.py
```

처음부터 다시 만들 때는 위의 전체 순서를 쓰면 되고(`build_pcb.py`가 J7–J10 2핀과 JP6–JP9 자리를 이미 갖고 있음), 그 경우 `closer_terminals.py`는 필요 없습니다. 어느 경우든 `review_fixes.py`는 보드 파일 옆에 `.kicad_pro`가 있는 자리에서 돌리세요(없으면 채움이 기본 규칙으로 계산되어 DRC 간격 오류가 납니다).

CI의 `kicad-drc` 잡이 `kicad-cli pcb drc --severity-error --schematic-parity --exit-code-violations`로 오류(미연결 포함)가 있으면 실패합니다.

### 6.7 JLCPCB 예상 비용 (5장, 2026-12 기준 추정)

| 항목 | 금액(USD) |
|---|---|
| PCB 4층 100×100 mm, 5장, JLC04161H-7628, 무연 HASL | 약 15–30 |
| PCBA 셋업 + 스텐실 | 약 10–35 |
| 확장(Extended) 부품 로딩비 24종 × $3 | 약 72 |
| SMT 부품값 (LCSC 가격, 최소 수량 반영) | 약 197 |
| SMT 조인트 589개 × 5장 | 약 5 |
| 비아 메움+캡 (via-in-pad, U8 노출 패드 때문에 필요) | 견적에서 확인 (위 합계에 없음) |
| 스루홀 부품값 (단자, USB-A, 잭, 헤더, 330 µF; 직접 납땜 또는 JLC THT) | 약 28 |
| **합계 (배송, 관세 제외)** | **약 330–370** |

부품값의 큰 몫은 STM32H743VIT6($55), TLV3501 7개($49), TMUX1101 4개($46)입니다. TLV3501은 MX3501T23(C5359092), TMUX1101은 TPTMUX1101(C47117642)로 바꾸면 수십 달러 줄지만 데이터시트 확인이 필요합니다.

### 6.8 주문 전에 확인할 것

1. **임피던스** (주문 전 확인으로 남김): JLC 임피던스 계산기에서 JLC04161H-7628, L1 기준 차동 0.28/0.17 mm가 90 Ω ± 10 %인지 확인하고, 주문 시 해당 스택업을 지정하세요. 다르면 `route_pcb.py`의 `W_PAIR`, `GAP`만 바꾸고 다시 생성합니다.
2. **CPL 회전** (주문 전 확인으로 남김): JLC 주문 화면의 부품 배치 미리보기에서 모든 IC(특히 LQFP-100, QFN-32, MSOP-10, SOT-23-6, HTSOP-8, LFPAK33, SOP-4)와 전해 커패시터, 다이오드 방향을 확인하세요.
3. **0.2 mm 드릴 비아**: USB-C 점퍼와 차동쌍 비아는 0.45/0.2 mm입니다. 견적의 최소 비아 옵션 비용을 확인하고, 비싸면 0.3 mm로 바꿀 수 있는지 문의하세요.
4. **재고** (주문 전 확인으로 남김): Q1 BUK9M15-60EX(C550010) 재고가 매우 적습니다(조회 시 11개). TMUX1101(C1852057, 155개), 배럴 잭(C22434582, 277개), 150 µF(C970688, 210개)도 적습니다. 없으면 대체품을 고르세요.
5. **전해 커패시터**: 150 µF(C26)와 47 µF(C51)는 6.3×5.4 mm 부품을 6.3×7.7 mm 풋프린트에 올립니다(패드 호환). 220 µF/25 V(C52, 솔레노이드, 방사형 D8)는 LCSC 품번이 없어 직접 구해 납땜하고, 330 µF/35 V(C7)는 스루홀입니다.
6. **크리스털 부하**: Y1(C21/C22 12 pF)과 Y2(C29/C30 18 pF)의 부하 커패시터를 실제 크리스털 CL과 기판 부유 용량에 맞춰 확인하세요.
7. **스루홀 부품**(단자, USB-A, 잭, 헤더, 330 µF)은 BOM-JLC에 없습니다. 직접 납땜하거나 JLC THT 조립을 따로 고르세요.
8. **미실장**: CPC1017N(U10, U13, U16, U19)과 220 Ω(R24, R30, R36, R42)은 DNP입니다.
9. 3D 렌더와 PDF로 커넥터 방향(특히 USB-C 두 개와 단자 블록의 전선 방향)을 한 번 더 보세요.
10. **실크 라벨**: `CONTACT SIG GND`, `PC IN SIG GND`(JP2/JP3 아래), 세로 `SOL OUT +12V SW`와 `SLOW DECAY`(D18/D19/JP5 근처), `DUT`(J6 아래)가 부품에 일부 가려집니다. 기능 문제가 아니라 v0.8은 **그대로 주문**하고, 저장소 루트 `tech-debt-tracker.md`에 기록했습니다.
11. **비아 메움+캡(via-in-pad)**: U8(USB3300) 노출 패드 안에 GND 비아 4개(0.6/0.3)가 있습니다. 주문 화면에서 비아 처리를 **Epoxy Filled & Capped**로 고르세요(JLC는 판 전체 비아에 적용, 4층은 추가 비용). 열린 비아로 주문하면 리플로 때 노출 패드 땜납이 비아로 빠져 U8 GND 접합이 약해질 수 있습니다. `fab/FAB-NOTES.txt`에 같은 내용이 있습니다.
12. **클로저 점퍼 JP6–JP9는 열린 채로 주문**: 맨 솔더 점퍼 패드라 BOM/CPL에 없습니다. 받은 뒤에도 열어 두고, B 리드 쪽에 GND가 없는 장치(무선 마우스 등, 4.4.2)에만 그 채널 점퍼를 납땜으로 잇습니다. `vcc`/`matrix` 배선에서 이으면 장치 전원이나 키 매트릭스가 보드 GND에 단락됩니다.
13. **한글 실크**: Gerber 뷰어(또는 JLC 주문 화면의 미리보기)에서 F/B Silkscreen의 한글 라벨이 깨지지 않고 외곽선으로 들어갔는지 확인하세요. 1.2 mm, 선폭은 글꼴 그대로입니다.

---

## 7. 후속 단계 (메모)

- **Hall/자석축 키보드 작동점**: 센서 출력 직결(4.4.7, 펄스로만)은 출력이 GND로 간 순간부터 리포트까지의 전기적 지연만 잽니다. 작동점(몇 mm에서 눌림으로 보는지)은 리니어 스테이지로 키를 일정 속도로 누르고, 위치와 첫 리포트 시각을 같은 타이머로 찍어 작동점과 지연을 함께 구합니다.
- **클릭-투-포톤**: HS HID 모드에서 보드가 클릭 리포트를 보내고(`HID` 이벤트), 모니터에 붙인 포토다이오드를 PC IN으로 받아 PC + 디스플레이 전체 지연을 잽니다. 실제 마우스가 필요 없습니다.

## 8. 오너에게 확인할 사항

1. **현행 보드의 불명 부품**: HS PHY 품번, `MUX4511`처럼 보이는 칩의 정체와 용도, TI 모터 드라이버 품번, `SENS OUT` 단자의 실제 용도를 알려 주세요.
2. **재작업 내용**: 스루홀 저항 4개가 각각 무엇을 고친 것인지(값과 이유) 기억하시나요? 1.4절의 추정을 확정하거나 바로잡을 수 있습니다.
3. **제작자와 수량**: 이 보드는 누가 설계했고 몇 장이 있나요? v0.8 시제품을 몇 장, 어떤 예산(PCBA 포함 여부)으로 만들지도 정해 주세요.
4. **파일 이름 필드**: `pcStatus`(예: `FRESH`)와 `env`(예: `3f5.09`)는 무엇을 뜻하나요? `b` 필드를 캡처 방식으로 해석한 것이 맞나요?
5. **측정 프로그램 v0.2.43b**: 예시 CSV를 만든 페이지(산점도, 히스토그램, 박스, 레인클라우드, `MOTION 추가 falling` 열)가 저장소의 `web/benchmark`와 다른 버전으로 보입니다. 그 페이지를 저장소에 반영할 수 있나요?
6. **DUT 전원**: 500 mA를 넘는 장치(고전력 RGB 키보드 등)를 DUT 포트에 꽂나요? 그렇다면 DUT VBUS를 별도 5 V로 공급하는 옵션을 추가하겠습니다.
7. **채널 수**: 클로저 4채널(CLICK, SENS, KEY1, KEY2)이면 충분한가요?
8. **EM OUT**: 원래 보드의 `EM OUT` H-브리지는 무엇을 구동했나요? 쓰지 않는다면 v0.8에서 뺄 수 있습니다.
