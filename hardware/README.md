# itlubs-bench 측정 보드 v0.8

오너가 지금 쓰고 있는 **STM32H743 측정 보드**(이하 '현행 보드')를 v0.7 기준선으로 삼아, 같은 구조와 측정 방식을 유지하면서 재작업(bodge) 흔적이 가리키는 문제를 고친 **v0.8** 설계 문서입니다. KiCad 9 회로도, STM32H743 펌웨어 골격, `web/benchmark`의 H743 프로토콜 어댑터를 함께 둡니다.

> **실보드 검증 미완료.** 이 문서의 회로도, 펌웨어, 웹 어댑터는 ERC, 넷리스트 대조, 펌웨어 빌드, 페이지 스크립트 검사까지만 거쳤습니다. 실제 보드(현행 H743 보드 또는 v0.8 PCB)에서 USB 열거, 타이머 캡처, 클로저, 솔레노이드 구동, STOP 확인 응답, 측정값을 확인하는 물리 검증은 아직 하지 않았습니다.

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
    itlubs-bench.kicad_pcb   빈 4층 보드 (외곽선만 있음)
    sym-lib-table, fp-lib-table   KiCad 표준 라이브러리만 참조
    tools/gen_schematic.py   회로도 초기 생성 스크립트
firmware/h743/               STM32CubeH7 HAL + ST USB 디바이스 라이브러리, PlatformIO (pio run)
web/benchmark/index.html     기존 측정 페이지 + H743 프로토콜 어댑터
```

**오너 결정 사항** (이 문서의 전제)
- 측정 UI는 **웹 페이지**(`web/benchmark`, Web Serial)뿐이고 결과는 itlubs API에 저장합니다. **PC용 네이티브 헬퍼 앱은 두지 않습니다.**
- 모든 타임스탬프는 **보드의 타이머 하나**로 찍습니다. PC 시계와 PC 시간 동기는 측정 경로에 없습니다.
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
2. **보드가 만든 HID 입력**: 보드가 HS HID 장치로 PC에 직접 클릭/움직임 리포트를 보냅니다. **실제 마우스 없이** PC 쪽 경로(OS, 게임, 화면)를 측정할 수 있습니다. 오너가 강조한 v0.6 대비 가장 큰 차이입니다.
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
  MCU -- CTRL1..4 --> CL[TMUX1101 클로저 x4<br/>옵션: 포토MOS] -- A/B/G --> SWN[DUT 스위치 접점]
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
| 포토MOS (AQY21x, CPC1017N 급) | 0.1–1 ms, LED 전류와 온도에 따라 변함 | 예 | 예 | 현행 보드와 v0.6 방식 |
| 고속 포토릴레이 | 수십–수백 µs | 예 | 예 | 데이터시트로 확인 필요 |
| 포토트랜지스터 커플러 (PC817 급) | 3–20 µs | 아니요 | 예 | 역병렬 2개가 필요하고 Vce(sat)이 남음 |
| **아날로그 스위치 TMUX1101** | **수십 ns** | **예** | 아니요(GND 공통) | **기본값** |

- 시작 시각은 **스위치 노드에서 직접** 잽니다(SENSE). 따라서 소자의 턴온 지연과 지터는 결과에 들어가지 않습니다. 아날로그 스위치를 기본으로 한 이유는 속도보다 **양방향성과 매트릭스 키보드 대응**(아래) 때문입니다.
- DUT는 DUT 호스트 포트나 같은 PC를 통해 이미 GND를 공유하므로 절연의 이득이 작습니다. 배터리로 도는 무선 마우스는 채널 단자 `G`를 마우스 GND에 연결합니다. 특수한 경우를 위해 채널마다 CPC1017N + 220 Ω 자리를 DNP로 둡니다.
- 단자: 채널당 3핀(A = DUT가 풀업/스캔하는 노드, B = 반대쪽, G = DUT GND). VSW 점퍼로 3.3 V / 5 V DUT 로직을 고릅니다.
- **감지**: A 노드 → 100k/100k 분압 → TLV3501(+ 0.42 V 기준, 1 MΩ 히스테리시스). DUT 쪽 임계값은 약 0.84 V라 1.8/3.3/5 V 로직에서 모두 동작합니다.
- **극성**: 공통 GND형(대부분의 마우스 버튼)은 SENSE 엣지가 실제 닫힘 시각입니다. 공통 VCC형은 극성이 반대이므로 웹에서 채널 극성으로 처리합니다. **매트릭스 키보드**는 노드가 행 스캔 때만 LOW가 되므로 첫 SENSE 펄스가 이미 스캔 지연을 포함합니다. 이 경우 아날로그 스위치의 명령(ACT) 시각을 닫힘 시각으로 씁니다(턴온 수십 ns).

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
- 결과 플래그: 0 = 정상, 1 = 다음 구동까지 MOTION 하강 없음, 2 = MOTION 뒤 리포트 없음. 플래그 1/2 행의 latency 칸은 측정값이 아니라 자리 채움 0입니다.

### 3.5 Raw Input 캡처와 보드 호스트 캡처의 관계

- 예시 파일은 **PC Raw Input**으로 리포트 시각을 찍었습니다(파일 이름의 `b` 필드 = `rawinput`). 이 값에는 마우스 MCU + USB 외에 **PC의 USB 호스트 컨트롤러, Windows HID 스택, Raw Input 전달, 프로세스 스케줄링**이 더해지고, PC 시계와 보드 시계를 맞추는 오차도 들어갑니다.
- v0.8의 **보드 호스트 캡처**(`b` 필드 = `board-host`)는 DUT를 보드의 USB-A에 꽂고 리포트 전송이 끝나는 순간을 같은 타이머로 찍습니다. PC가 경로에 없으므로 **board-host ≤ rawinput**이고, 둘의 차이가 대략 PC 쪽 입력 스택 지연입니다.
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

### 4.1 펌웨어 골격 (`firmware/h743`, 0.8.0)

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
| DUT 호스트 모드(ULPI 호스트, 리포트 = `RPT` 이벤트) | **TODO** (`HSMODE HOST`는 현재 오류 응답). 이것이 없으면 `SOLRUN` 결과는 플래그 2가 됩니다. |

명령: `STATUS`, `CLOSE/OPEN <ch>`, `PULSE <ch> <ms>`, `SOLRUN <interval> <duration> <count>`(별칭 `EMRUN`), `EMOUT FWD|REV|OFF`, `HIDMOVE <dx> <dy>`, `HIDCLICK <ms>`, `HSMODE HID|HOST`, `STOP`.
출력: `EV;src=<sense1..4|motion|contact|pcin|sol>;node=<low|high>;t_us=`(`sol` = 솔레노이드 SW 노드, low = 구동 중), `ACT;…`, `SOL;n=;on=;t_us=`(게이트 명령), `EMOUT;…`, `HID;t_us=`, `RPT;…`, `RES;…`, `DONE;…`, `STOPPED`, `STATE;…`, `ERR;…`(가드 동작 시 `ERR;cmd=GUARD;reason=pulse|max_on;trips=<n>`, 가드 수준에 다른 인터럽트가 있으면 `ERR;cmd=GUARD;reason=prio;irq=<n>`). `STATE;…`에는 `guard_latched`(0이 아니면 구동 거부 중)와 `guard_crit_cyc`(가드가 PRIMASK로 인터럽트를 막은 가장 긴 구간, 400 MHz CPU 사이클)가 붙습니다.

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

호스트 테스트는 두 개입니다(CI `h743-host-test`, ASan/UBSan, `make -C firmware/h743/test`).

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
- VID 0x1209 / PID 0x0001 포트를 고르면 `h743` 프로토콜로 연결합니다.
- '웹에서 측정 시작' 버튼이 `SOLRUN 300 150 110`(기본값, `h743Run` 객체)을 보내고 다시 누르면 `STOP`을 보냅니다. 페이지는 펌웨어의 `STOPPED`를 받은 뒤에만 대기 상태로 돌아갑니다. 2초 안에 응답이 없으면 오류 상태("STOP 확인 없음")를 띄우고 중지 버튼을 그대로 두어 다시 보낼 수 있게 합니다.
- `RES` 줄을 샘플로 넣으므로 기존 통계, 차트, 표가 그대로 동작합니다. 단, 플래그가 0이 아닌 행(MOTION 없음, DUT 리포트 없음)은 지연값이 없으므로 평균, 표준편차, 중앙값, MAD, 유효 폴링레이트와 차트에서 빼고, 표에는 `FLAG n`으로 표시하며, CSV에는 플래그와 함께 남깁니다.
- CSV 내보내기는 위 3.6의 형식과 파일 이름으로 씁니다.

PC 쪽 네이티브 코드는 없습니다. 선택적으로 웹 페이지가 `event.timeStamp`로 브라우저 이벤트 시각을 함께 기록해 참고값을 보여 줄 수는 있지만, 결과값은 항상 보드 타임스탬프입니다.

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
- PCB 배치와 배선은 다음 단계입니다. `.kicad_pcb`에는 4층 설정과 외곽선만 있습니다.

### 데이터시트로 확정할 항목
- TMUX1101: VSW 5 V에서 SEL 입력 임계값(3.3 V 구동), Ron, 누설.
- TLV3501: SHDN 극성(현재 GND = 동작으로 가정).
- FSUSB42: 480 Mbit/s 대역폭과 아이 마진(필요하면 TS3USB30 등으로 교체).
- DRV8871: ILIM 값(현재 30 kΩ). EM OUT 부하는 불명입니다.
- 솔레노이드: TSN0101B의 코일 저항과 인덕턴스(1.2 A 가정), SMAJ18A 클램프 전압, BUK9M15-60EX의 5 V Rds(on)과 LFPAK33 발열, 빠른 감쇠/느린 감쇠 중 기본값.
- USB3300: VBUS 핀 처리(장치 모드에서는 VBUS 감지를 끔), 1.8 V 핀 커패시터 값과 배치.
- H743 VOS0(480 MHz) 사용 여부(현재 400 MHz).

---

## 6. 기록: 눈쟁이 벤치마크 v0.6

오너가 이전에 쓰던 보드입니다(제작: 류현오(Horyu) with 눈쟁전자, 사진 두 장으로 판독). Adafruit ItsyBitsy M4 Express(SAMD51, USB FS) 소켓, 12 V 잭 + 330 µF/35 V, DPAK 로우사이드 FET 두 개로 `전자석`/`솔레노이드` 단자 구동, `센서 직결` A/B(6핀 SOP 두 개: 포토MOS로 추정)로 DUT 접점 직결, 교체형 SOT-23 MOSFET 소켓 H1/H2(`클릭`, `움직` 출력으로 추정), 각 채널 제어선을 뺀 2핀 헤더와 D0–D5 헤더, 2층 수작업 납땜 보드였습니다. 측정 프로그램은 Web Serial 웹 페이지였고 PC 쪽 훅 프로그램은 없었습니다.

v0.6의 한계(보드에서 DUT 리포트를 받을 수 없음, 동작 시각을 측정하지 않고 가정, 3.3 V로 DPAK 게이트 직접 구동, 12 V 입력 보호 없음)는 현행 H743 보드에서 일부 해결되었고, 나머지는 v0.8에서 다룹니다. 중간 단계로 검토한 Teensy 4.1 캐리어 안은 오너가 H743 보드를 기준으로 하기로 하면서 폐기했습니다.

`bridge/`(TAB Rabbit 브리지)는 레거시입니다.

## 7. 후속 단계 (메모)

- **Hall/자석축 키보드 작동점**: 접점이 없어 직결이 불가합니다. 리니어 스테이지로 키를 일정 속도로 누르고, 위치와 첫 리포트 시각을 같은 타이머로 찍어 작동점과 지연을 함께 구합니다.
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
