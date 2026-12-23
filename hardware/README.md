# itlubs-bench 측정 보드 v1.0

오너가 지금 쓰고 있는 **STM32H743 측정 보드**(이하 '현행 보드')를 v0.7 기준선으로 삼아, 같은 구조와 측정 방식을 유지하면서 재작업(bodge) 흔적이 가리키는 문제를 고친 설계 문서입니다. 현재 판은 **v1.0**입니다(v0.9에 측정 체인 검증용 **기준 기기**를 더한 판, 2.9절. v0.9는 v0.8에서 HS HID 포트, CONTACT/PC IN 입력, 별도 솔레노이드 입력, 클로저 3채널을 빼고 오실로스코프 포트를 더한 판. 오너 결정 사항 참고). KiCad 9 회로도, STM32H743 펌웨어 골격, `web/benchmark`의 H743 프로토콜 어댑터를 함께 둡니다.

> **실보드 검증 미완료.** 이 문서의 회로도, 펌웨어, 웹 어댑터는 ERC, 넷리스트 대조, 펌웨어 빌드, 호스트 테스트, 페이지 스크립트 검사까지만 거쳤습니다. 실제 보드(현행 H743 보드 또는 v0.9/v1.0 PCB)에서 USB 열거(CONTROL 장치와 DUT 호스트), 타이머 캡처, 클로저, 솔레노이드 구동, STOP 확인 응답, 측정값을 확인하는 물리 검증은 아직 하지 않았습니다(DUT 호스트 캡처의 확인 항목은 4.3.6, 기준 기기는 2.9.5).

```
hardware/
  README.md                  이 문서
  kicad/
    itlubs-bench.kicad_pro   프로젝트 (ERC 설정 포함)
    itlubs-bench.kicad_sch   루트 시트 (하위 시트 7개)
    power.kicad_sch          CONTROL USB 5 V → 3.3 V, VSW, VTH/VTHM, 12 V 잭 (솔레노이드·EM 공용)
    mcu.kicad_sch            STM32H743VIT6 코어, HSE 25 MHz, SWD, LED, MARKER
    usb.kicad_sch            CONTROL(FS CDC), DUT 호스트 포트(USB3300 ULPI → ESD → USB-A)
    closers.kicad_sch        직결 클로저 1채널, MOTION 입력, 오실로스코프 포트(선택 헤더 + 버퍼)
    em.kicad_sch             EM OUT H-브리지 (원래 보드와 같음, 지그에서의 용도 불명 = 선택)
    sol.kicad_sch            센서 지그 솔레노이드: 12 V 잭에서 고정 공급, 로우사이드 N-MOSFET, 클램프, 구동 시작 감지
    refdev.kicad_sch         기준 기기 (v1.0): CH32V305RBT6 HS HID 장치, USB-C J19, 디버그 J20, BOOT0 JP7
    itlubs-bench.kicad_pcb   4층 PCB (배치, 배선 완료. 6장)
    itlubs-bench.kicad_dru   추가 DRC 규칙 (USB 쌍-채움, Closer-12 V 간격)
    sym-lib-table, fp-lib-table   KiCad 표준 라이브러리만 참조
    tools/gen_schematic.py   회로도 초기 생성 스크립트
    tools/build_pcb.py       PCB 배치, 넷 클래스, 스택업 (parts.py: LCSC 품번, pcb_template.kicad_pcb: 외곽선)
    tools/route_pcb.py       중요 넷 스크립트 배선 + Freerouting 2단계
    tools/repair_route.py    남은 미연결을 그리드 A* 배선으로 마무리
    tools/finish_pcb.py      GND 채움, 스티칭 비아, 실크 (--silk-only: 실크만 다시)
    tools/review_fixes.py    레이아웃 리뷰 반영 (패드 밖 비아, USB HS 기준면, 고전류 선폭)
    tools/ulpi_v08.json      v0.8에서 검증된 ULPI 배선 기하 (U2 기준 상대 좌표, route_pcb.py가 복사)
    tools/check_via_in_pad.py   CI: SMD 패드에 걸친 비아 검사
    tools/check_ulpi.py      CI: ULPI 길이, USB HS B.Cu 구간 기준면 검사
    tools/rework_refdev.py   v0.9 배선 보드에 기준 기기를 국소로 더함 (판 위로 22 mm, 6.6)
    tools/rework_refdev_boot1.py  리뷰 반영: U27 BOOT1(PB2) 10k 풀다운 R87 배치/배선 (6.6)
    tools/make_fab.py        fab/ 생성 (Gerber, 드릴, JLC BOM/CPL, PDF, 렌더, DRC)
    fab/                     JLCPCB 제조 파일 (6.6)
  sim/                       ngspice 회로 시뮬레이션 (클로저, MOTION, 솔레노이드, 12 V, 스코프 버퍼, 5.1절, sim/README.md)
                             + power_budget.py (+3V3/+5V 전력 예산, AMS1117 여유)
firmware/h743/               STM32CubeH7 HAL + ST USB 디바이스 라이브러리, PlatformIO (pio run)
firmware/refdev/             기준 기기 펌웨어 0.1.0 (CH32V305, Makefile + xPack RISC-V GCC, 호스트 테스트, WCH EVT 헤더 최소 동봉)
web/benchmark/               v0.9/v1.0 보드 전용 측정 페이지 (4.2)
web/benchmark-legacy/        기존 측정 페이지 + H743 프로토콜 어댑터 (레거시, 동작 그대로 옮김)
```

**오너 결정 사항** (이 문서의 전제)
- 측정 UI는 **웹 페이지**(`web/benchmark`, Web Serial)뿐이고 결과는 itlubs API에 저장합니다. **PC용 네이티브 헬퍼 앱은 두지 않습니다.**
- 모든 타임스탬프는 **보드의 타이머 하나**로 찍습니다. PC 시계와 PC 시간 동기는 측정 경로에 없습니다.
- 측정은 **PC 한 대**로 하고, XLAT처럼 **장치 자체의 성능**만 봅니다. 측정 대상 마우스/키보드(DUT)는 보드의 DUT 포트(USB-A J6, USB3300 ULPI)에 꽂고, **보드가 USB 호스트**가 되어 HID 리포트를 자기 µs 타이머로 찍습니다(4.3). PC Raw Input, PC 쪽 네이티브 헬퍼, 두 번째 PC는 쓰지 않습니다. 같은 PC는 CONTROL CDC 포트로 `web/benchmark`만 돌립니다.
- 클릭과 키는 **직결**(스위치 접점 양단에 선을 연결하고 보드가 전기적으로 닫음)로 측정합니다. 솔레노이드로 버튼을 누르지 않습니다.
- 센서 지그는 **솔레노이드가 판을 움직입니다**(오너 정정: 지그의 `TSN0101B 12VDC 1.2A`는 전자석이 아니라 12 V 푸시풀 솔레노이드). 그래서 원래 보드처럼 솔레노이드 구동 채널(`SOL GATE`)을 둡니다. v0.9부터 솔레노이드는 12 V 잭(J1)에서 바로 공급합니다.
- `EM OUT` H-브리지는 원래 보드와 같이 두지만, 지그에서 무엇을 구동했는지는 **불명**이라 선택 사항입니다.
- (처음 방침) `web/benchmark`는 다시 만들지 않고, 보드 프로토콜만 추가해 같은 통계, 차트, 표, CSV가 나오게 합니다. → 이후 v0.9 전용 페이지를 새로 만들었고, 이 방침으로 만든 페이지는 `web/benchmark-legacy`로 옮겼습니다(4.2).
- **v0.9 (2026-12)**: 보드는 DUT만 잽니다.
  1. HS HID 포트(J5)와 FSUSB42(U7)를 뺐습니다. USB3300 → ESD(U5) → DUT USB-A(J6) 직결, 90 Ω 쌍은 GND 기준 그대로. 펌웨어의 `HSMODE`와 HS HID 장치 스택도 뺐고, HS 코어는 부팅 때부터 호스트입니다.
  2. `CONTACT`(J11), `PC IN`(J12) 입력과 그 앞단, JP2/JP3를 뺐습니다. MOTION(J13)과 MARKER(J3)는 그대로입니다.
  3. 별도 솔레노이드 입력(J15 `SOL12V`)과 `JP4`를 뺐습니다. 솔레노이드는 J1 12 V에서 고정 공급(폴리퓨즈 F3, 보호, 벌크 커패시터는 그대로)합니다. **12 V 3 A 이상 어댑터 하나**가 솔레노이드와 EM을 함께 공급합니다.
  4. 클로저는 **한 채널**(J7 `클릭·키 직결`, JP6 `B=GND`)만 남겼습니다. 펌웨어 `CLICKCH`/`CLICKRUN`과 웹도 한 채널입니다.
  5. **오실로스코프 포트**(J8, 2.5절)를 더했습니다.
  6. 보드를 다시 배치/배선해 100 × 100 mm에서 **84 × 72 mm**로 줄였습니다(6.1).
- **v1.0 (2026-12)**: 주문 전에 **기준 기기**(지연을 아는 USB HID 장치)를 보드에 넣었습니다(2.9).
  1. 독립된 두 번째 MCU **CH32V305RBT6**(U27, 내장 480 Mbit/s HS PHY)이 마우스 + 키보드 HID 장치로 동작합니다. 검증 범위는 **FS 1 kHz와 HS bInterval 1(8 kHz)**입니다. high-bandwidth 인터럽트(마이크로프레임당 2/3 트랜잭션)는 실험 모드이며, 버스 트레이스로 두 컨트롤러(H743 호스트, CH32 장치)에서 서비스가 확인되기 전에는 검증 주장에 넣지 않습니다(2.9.1).
  2. J6 HS 쌍에는 스텁도 스위치도 없습니다. 기준 기기는 **자기 USB-C(J19)**를 쓰고, **루프 케이블**(USB-A ↔ USB-C)로 J6에 꽂습니다. 전원은 보드 +3V3, VBUS는 감지에만 씁니다.
  3. 자극: 클로저 출력(J7 A/B 노드) 또는 H743 GPIO(PB8)를 헤더 **J18**(기본 열림)로 기준 기기의 타이머 캡처 입력(PA8, TIM1_CH1)에 넣습니다. 기준 기기는 자기 타이머로 잰 엣지 → 전송 시간을 각 리포트의 벤더 필드에 넣습니다.
  4. 판은 위로 **22 mm 커져 84 × 94 mm**입니다(v0.9 부품 좌표는 그대로, 6.1). 판 이름과 실크 판 번호는 v1.0입니다.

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
| 측정 결과가 PC Raw Input 캡처 (`...brawinput...` 파일) | — | 보드에 **USB 호스트가 없어** DUT 리포트를 보드에서 잡을 수 없음 | HS 포트를 **DUT 호스트**로 만듦(v0.8은 HS HID 장치와 듀얼 롤, v0.9는 호스트 전용) |

---

## 2. v0.9 설계 (+ v1.0 기준 기기)

### 2.1 구조

```mermaid
flowchart LR
  W[web/benchmark<br/>Web Serial] <-- USB FS CDC<br/>CONTROL J4 --> MCU[STM32H743VIT6<br/>TIM2 200 MHz 64비트]
  MCU -- ULPI --> PHY[USB3300] -- ESD --> DUT[USB-A DUT J6<br/>보드가 호스트: 리포트 캡처]
  MCU -- CTRL --> CL[TMUX1101 클로저 x1] -- A/B --> SWN[DUT 스위치 접점<br/>J7 클릭·키 직결]
  SWN -- A 노드 --> CMP1[1/2 분압 + TLV3501] -- SENSE1 TIM2_CH1 --> MCU
  MOTION[MOTION 입력 J13<br/>센서 pin 9/3] --> CMP2[1k + TLV3501<br/>VTHM 0.89 V] -- TIM2_CH3 --> MCU
  J1[12 V 잭 J1<br/>3 A 이상] --> SD
  MCU -- SOL_IN --> SD[74AHCT1G125 → BUK9M15-60EX<br/>로우사이드] --> SOLO[SOL OUT J16 → 지그 솔레노이드]
  SOLO -- SW 분압 --> SS[SOL_SENSE: 구동 시작] --> MCU
  J1 --> HB
  MCU -- IN1/IN2 --> HB[DRV8871] --> EMO[EM OUT J14<br/>용도 불명, 선택]
  SWN -. 220R .-> SEL{J17 점퍼}
  MOTION -. 220R .-> SEL
  SOLO -. 10k/1k + 220R .-> SEL
  MCU -- MARKER J3 --> SEL
  SEL --> BUF[OPA365 버퍼 + 100R] --> SCOPE[오실로스코프 J8]
  SWN -. J18 1-2 / 3-4 .-> REF[기준 기기 CH32V305<br/>v1.0, TIM1_CH1 캡처]
  MCU -. PB8 REF_TRIG, J18 5-6 .-> REF
  REF -- USB HS<br/>USB-C J19 --> LOOP[루프 케이블] --> DUT
```

현행 보드와 같은 구성(MCU, FS 제어 포트, HS 포트, 클로저, MOTION 입력, 솔레노이드 출력, EM 출력)을 유지하고 다음을 바꿉니다.
1. **HS 포트 = DUT 호스트 전용**: USB3300 PHY → ESD(USBLC6) → DUT USB-A. DUT(마우스, 키보드, 무선 동글)를 보드가 직접 받아 **리포트 도착 시각을 보드 타이머로 찍습니다**(XLAT 방식). v0.8의 HS HID 장치 포트(J5)와 FSUSB42 스위치는 v0.9에서 뺐습니다(보드는 DUT만 잼).
2. **MOTION 전용 입력**과 하드웨어 입력 캡처(3장).
3. **클로저를 아날로그 스위치로**: ns 단위 턴온, 양방향(공통 GND형, 매트릭스형 모두). 한 채널.
4. 감지 입력을 같은 비교기 전단(TLV3501, 히스테리시스)으로 통일하고, 임계값을 분압으로 고정합니다.
5. 12 V 벅을 뺍니다. 로직은 CONTROL USB 5 V로 동작합니다. 12 V 잭 하나(3 A 이상 어댑터)가 솔레노이드(2.6)와 EM OUT을 공급합니다.
6. **오실로스코프 포트**(2.8): 점퍼로 고른 신호 하나를 버퍼를 거쳐 단자로 냅니다.

### 2.2 MCU와 타임베이스

- **STM32H743VIT6 (LQFP-100)** 유지. 펌웨어 골격은 400 MHz(VOS1, HSE 25 MHz)로 설정했습니다.
- **타임베이스**: TIM2(32비트)를 200 MHz(5 ns)로 자유 동작시키고 오버플로를 세어 64비트로 확장합니다. 모든 이벤트가 이 시계 하나로 찍힙니다.
- **하드웨어 입력 캡처**(엣지 순간에 카운터가 하드웨어로 래치되므로 인터럽트 지연이 결과에 들어가지 않음): TIM2_CH1 PA15 = SENSE1(클로저 A 노드), **TIM2_CH3 PA2 = MOTION**. 두 타이밍 입력이 모두 하드웨어 캡처입니다.
- 클로저 제어 CTRL은 PE8, SOL_SENSE(솔레노이드 구동 시작)는 PD15(EXTI15 + TIM2 카운터, TIM4_CH4 캡처로 이전 예정)입니다.
- ULPI: CK PA5, D0 PA3, D1 PB0, D2 PB1, D3 PB10, D4 PB11, D5 PB12, D6 PB13, D7 PB5, STP PC0, **DIR PC2_C, NXT PC3_C**. LQFP-100에서 PC2_C/PC3_C는 SYSCFG 아날로그 스위치를 닫아야 디지털 기능이 연결됩니다(펌웨어 `HAL_SYSCFG_AnalogSwitchConfig`).

### 2.3 직결 클로저 (1채널, J7 `클릭·키 직결`)

| 방식 | 턴온 | 양방향 | 절연 | 비고 |
|---|---|---|---|---|
| 포토MOS (AQY21x, CPC1017N 급) | 0.1–1 ms, LED 전류와 온도에 따라 변함 | 예 | 예 | 현행 보드 방식 |
| 고속 포토릴레이 | 수십–수백 µs | 예 | 예 | 데이터시트로 확인 필요 |
| 포토트랜지스터 커플러 (PC817 급) | 3–20 µs | 아니요 | 예 | 역병렬 2개가 필요하고 Vce(sat)이 남음 |
| **아날로그 스위치 TMUX1101** | **수십 ns** | **예** | 아니요(GND 공통) | **기본값** |

- 시작 시각은 **스위치 노드에서 직접** 잽니다(SENSE). 따라서 소자의 턴온 지연과 지터는 결과에 들어가지 않습니다. 아날로그 스위치를 기본으로 한 이유는 속도보다 **양방향성과 매트릭스 키보드 대응**(아래) 때문입니다.
- DUT는 DUT 호스트 포트나 같은 PC를 통해 이미 GND를 공유하므로 절연의 이득이 작습니다. 특수한 경우를 위해 CPC1017N + 220 Ω(U10, R24) 자리를 DNP로 둡니다.
- 단자: **2핀 5.08 mm** J7(KF128-5.08-2P C474952, J14/J16/J8과 같은 부품), 실크 `클릭·키 직결`, 핀 옆 `A`/`B`. A = 스위치 **입력(신호) 단자**(DUT가 풀업/스캔하는 노드, SENSE가 보는 쪽), B = 스위치 **GND 단자**(공통 GND형) 또는 반대쪽(VCC형, 매트릭스). 클로저 출력(TMUX1101, 옵션 CPC1017N)은 A와 B 사이에만 걸립니다. TMUX1101과 A 사이에는 직렬 18 Ω(R76)이 있어, DUT 디바운스 커패시터(5 V, 100 nF)를 닫을 때 피크 전류를 TMUX1101 정격 300 mA 아래(272 mA)로 제한합니다. VSW 점퍼로 3.3 V / 5 V DUT 로직을 고릅니다.
- **v0.8 초안의 G 핀(3번)을 뺀 이유**: G는 보드 GND 그 자체였고(3핀 단자의 3번 = GND), 클로저 경로에는 쓰이지 않았습니다. 하는 일은 DUT GND와 보드 GND를 묶어 **SENSE 비교기(A 노드를 보드 GND 기준 1/2 분압으로 봄)와 TMUX1101(A/B가 0 V–VSW 안이어야 함)에 기준을 주는 것** 하나입니다. 유선 DUT는 보드의 DUT 포트(또는 같은 PC)로 GND가 이미 공통이라 G가 필요 없습니다. 보드와 GND가 이어지지 않는 DUT(배터리로 도는 무선 마우스: 동글만 DUT 포트에 꽂힘)만 기준이 필요하고, 그 경우 공통 GND형 배선에서 B 리드가 바로 마우스 GND이므로 **단자 옆 솔더 점퍼 `JP6`(B=GND, 기본 열림)을 납으로 이어** B를 보드 GND에 묶습니다. 예전 G 리드와 같은 연결입니다. VCC형과 매트릭스 배선에서는 B가 VCC나 스캔 선이므로 점퍼를 **잇지 않습니다**(DUT 전원/스캔 선 단락). 무선 DUT를 VCC형이나 매트릭스로 잴 일이 있으면 DUT GND를 `TP3`(프로브 GND 고리), MOTION(J13) GND 핀, 또는 점퍼의 GND 쪽 패드에 따로 잇습니다(4.4.2).
- **감지**: A 노드 → 330k/330k 분압(R25/R26) → TLV3501(+ 0.42 V 기준, 1 MΩ 히스테리시스). DUT 쪽 임계값은 약 0.84 V라 1.8/3.3/5 V 로직에서 모두 동작합니다. 분압은 처음 100k/100k였는데, 시뮬레이션(`sim/`)에서 200k가 DUT 풀업 100k와 나뉘어 열린 노드가 VDD의 67 %로 CMOS VIH(0.7·VDD)보다 낮게 나와 330k/330k(660k, 87 %)로 올렸습니다. 클로저 명령 → SENSE1 엣지는 0.22–5.5 µs(모든 DUT 조건과 코너, R76 18 Ω 포함), 고정 오프셋 0.67 µs를 빼면 −0.45/+4.81 µs입니다(한계 ±5 µs). 긴 쪽은 100 nF 디바운스 커패시터가 있는 DUT뿐이며 (Ron + 18 Ω) × C로 정해집니다.
- **극성과 배선**: 배선(`gnd`/`vcc`/`matrix`)을 정하고, 펌웨어는 그 배선에서 닫힘(누름)/열림(뗌) 쪽으로 가는 **첫 SENSE 엣지**를 온셋으로 씁니다. 공통 GND형(대부분의 마우스 버튼)은 그 엣지가 실제 닫힘 시각입니다. 공통 VCC형은 극성이 반대입니다. **매트릭스 키보드**는 읽기 선이 스캔 선이 구동될 때만 LOW가 되므로, 누름 온셋은 클로저가 닫힌 뒤 **키보드가 그 키를 볼 수 있는 첫 스캔**이고(`onset_us` = 스캔 대기), 뗌은 노드에서 보이지 않아 클로저 명령 시각을 씁니다. 리드 연결과 한계는 4.4.

### 2.4 USB

| 포트 | 연결 | 용도 |
|---|---|---|
| CONTROL (USB-C) | OTG_FS PA11/PA12, 내장 FS PHY, USBLC6-2SC6, CC 5.1 kΩ | CDC(Web Serial). 보드 전원(5 V, 폴리퓨즈 1.5 A) |
| DUT (USB-A J6) | USB3300 → USBLC6-2SC6(U5) → USB-A 직결, TPS2051C(0.5 A, EN = PHY CPEN, FLT → PE3), 150 µF | 보드가 DUT의 호스트. HS/FS/LS 모두 가능 |
| 기준 기기 (USB-C J19, v1.0) | CH32V305 USBHS(PB6/PB7, 내장 HS PHY) → USBLC6-2SC6(U28) → USB-C, CC 5.1 kΩ, 실드 1 MΩ ∥ 4.7 nF | HS HID 장치. **루프 케이블로 J6에 꽂음**(2.9). VBUS는 감지 분압에만 연결 |

HS 배선(ULPI 12가닥 60 MHz, D+/D− 90 Ω)과 연속된 GND면 때문에 PCB는 4층(F.Cu / GND / PWR / B.Cu)입니다.

### 2.5 전원

- CONTROL VBUS → 폴리퓨즈 → +5V → AMS1117-3.3 → +3V3. 예상 부하는 MCU 약 200 mA, PHY 약 50 mA, 비교기와 스위치 수 mA, DUT VBUS 최대 500 mA입니다.
- 12 V 잭 J1(센터 +, 실크 `12V 전원 (솔레노이드·EM, 3A 이상)`) → 폴리퓨즈 F2 3 A → SS34 역접 보호 → SMAJ15A → +12V. +12V는 솔레노이드(2.6, 자기 폴리퓨즈 F3 1.5 A와 220 µF)와 DRV8871 VM(47 µF)에 **고정 연결**됩니다. **12 V 3 A 이상 어댑터 하나**로 둘 다 공급합니다(솔레노이드 1.2 A + EM, 기동 서지 여유). 잭 쪽 330 µF는 뺐습니다(벌크는 부하 옆의 C52, C51).
- 직결 클릭/키 측정만 할 때는 12 V가 필요 없습니다.
- VTH(0.42 V)와 VTHM(0.89 V)은 +3V3 분압 + 100 nF로 만듭니다.
- **v1.0 전력 예산**(`sim/power_budget.py`, CI `sim` 잡): 기준 기기(CH32V305 144 MHz + HS PHY 송신 + LED)가 +3V3에 일반 49 mA / 최대 77 mA를 더해 +3V3 최대 0.35 A, +5V(DUT 500 mA 포함) 최대 0.86 A(F1 한계 1.12 A), AMS1117 Tj 최대 90 °C(5.25 V 입력)입니다. 5.00 V 입력에서 레귤레이터 여유는 1.53 V(최대 드롭아웃 1.3 V)입니다. USB 최저 4.40 V 입력에 500 mA DUT와 모든 최대 부하가 겹치면 여유가 0.93 V로 드롭아웃 아래라 +3V3이 2.93–3.13 V로 내려갈 수 있는데, v0.9(0.94 V)에서도 같았고 기준 기기의 몫은 약 15 mV입니다. 기준 기기를 루프 케이블로 꽂은 동안에는 J6에 다른 DUT가 없어 4.40 V에서도 여유가 1.03 V입니다. CONTROL은 VBUS를 5 V 가까이 유지하는 포트(1.5 A 이상 USB-C 포트, 허브)에 꽂으세요.

### 2.6 솔레노이드 구동 (`sol.kicad_sch`)

원래 H743 보드의 `SOL12V`/`SW` 출력, `SOL GATE` 패드와 그 옆 파워 MOSFET에 해당하는 채널입니다. 지그의 솔레노이드(TSN0101B, 12 V, 1.2 A, 약 10 Ω)가 판을 센서 아래로 밉니다.

| 부분 | 구성 | 이유 |
|---|---|---|
| 입력 | J1 +12V(고정) → 폴리퓨즈 F3 1.5 A(1812) → SS34 → SMAJ15A, 220 µF + 100 nF | 1.2 A 연속 전류, 과전압 보호. SS34가 솔레노이드 벌크를 EM 쪽과 분리. v0.8의 별도 입력 J15와 `JP4`는 뺌 |
| 출력 | `SOL OUT` 단자(1 = +12 V, 2 = SW) | 솔레노이드를 +12 V와 SW 사이에 연결(로우사이드) |
| 스위치 | BUK9M15-60EX(60 V, 로직 레벨, 5 V에서 13 mΩ, LFPAK33) | 1.2 A에서 손실 약 20 mW. 60 V라 빠른 감쇠 클램프 전압을 견딤 |
| 게이트 | SOL_IN(PE13, 3.3 V) → 74AHCT1G125(+5 V, TTL 입력) → 22 Ω → 게이트, 게이트 100 kΩ 풀다운, SOL_IN 100 kΩ 풀다운 | Rds(on)이 정해진 5 V로 구동. 리셋이나 전원 투입 중에는 꺼진 상태 |
| 클램프 | SW → SS34 → SMAJ18A → SOL_12V, SMAJ18A 양단 점퍼 `SLOW DECAY` | 점퍼 끼움(기본): 일반 프리휠(느린 감쇠, Vds ≈ 12.5 V). 점퍼 뺌: 빠른 감쇠(Vds ≈ 12 + 29 + 0.5 ≈ 42 V < 60 V로 잡은 상한, 1.2 A에서의 시뮬레이션은 35 V), 판이 더 빨리 풀림(10 %까지 약 1/6 시간) |
| 구동 시작 감지 | SW → 33k/10k 분압(12 V → 2.8 V) → BAT54S로 +3V3/GND 클램프 → SOL_SENSE(PD15, TIM4_CH4 예정, 골격은 EXTI15 + TIM2) | FET가 켜져 SW가 떨어지는 순간을 하드웨어로 찍음 = **솔레노이드 구동 시작** |
| 테스트 패드 | `SOL GATE`, `SOL SW` | 원래 보드와 같은 측정점 |

솔레노이드는 버튼을 누르는 데 쓰지 않습니다(버튼은 직결 클로저).

### 2.7 EM OUT H-브리지 (`em.kicad_sch`)

원래 보드의 `EM OUT`(OUT1/OUT2, `NO GND CLIP`)을 DRV8871로 그대로 둡니다. 지그에서 무엇을 구동했는지는 **불명**이라 선택 사항이며, 측정 실행(`SOLRUN`)은 이 출력을 쓰지 않습니다. 펌웨어에서는 `EMOUT FWD|REV|OFF`로 수동 구동만 할 수 있고, `STOP`은 항상 이 출력도 끕니다.

### 2.8 오실로스코프 포트 (J8, `closers.kicad_sch`)

스코프로 타이밍을 직접 확인하는 디버그 출력입니다. 단자 J8(KF128-5.08-2P C474952, v0.8 `SENS` 단자와 같은 부품), 실크 `오실로스코프 (SIG GND)`, 왼쪽 나사 = SIG, 오른쪽 = GND.

| J17 점퍼 | 소스 | 경로 |
|---|---|---|
| 1-2 (`A`) | 클로저 A 노드(CH1_A) | 220 Ω(R70) |
| 3-4 (`MOT`) | 센서 MOTION(J13 입력, 비교기 앞) | 220 Ω(R71) |
| 5-6 (`SOL`) | 솔레노이드 드레인 SW | 10k/1k 분압(R68/R69, 1/11) → 220 Ω(R72) |
| 7-8 (`MRK`) | MARKER | 220 Ω(R73) |

- 2×4 2.54 mm 헤더 J17에 **점퍼 하나**를 끼워 고릅니다(홀수 핀 = 소스, 짝수 핀 = 공통 SCOPE_IN). 점퍼가 없으면 R74(10 MΩ)가 입력을 GND로 둡니다.
- **버퍼(OPA365, U26, +5 V 단일 전원, 50 MHz, 25 V/µs, 레일-투-레일 입출력)를 둔 이유**: 클로저 A 노드는 DUT MCU의 약한 풀업(내부 10–100 kΩ)이고, 같은 노드를 SENSE 비교기가 봅니다. 스코프 케이블(수십–100 pF)이나 J8 단락이 220 Ω만 거쳐 그 노드에 걸리면 엣지가 느려지거나 가짜 엣지가 생겨 측정값 자체가 바뀝니다. 고저항 직렬(예: 100 kΩ)로 막으면 노드는 보호되지만 프로브 입력 용량과 RC(100 kΩ × 15 pF ≈ 1.5 µs)로 스코프 화면의 엣지가 µs 단위로 무뎌져 디버그 포트의 쓸모가 없습니다. 그래서 선택한 소스는 **OPA365 입력(CMOS, pA 바이어스, 수 pF)만** 구동하고, 프로브와 단락은 버퍼 출력의 R75(100 Ω) 뒤에만 걸리게 했습니다. MOTION도 오픈 드레인일 수 있어 같은 이유로 버퍼 뒤에 둡니다. R74는 처음 1 MΩ이었는데, CH1_A를 고르면 분압과 함께 100 kΩ 풀업을 더 끌어내려(열린 노드 62 % VDD) 10 MΩ으로 바꿨습니다. 시뮬레이션에서 J17을 A에 끼워도 누름 엣지 시각은 27 ns 이내, 뗌 엣지는 DUT RC가 가장 느린 경우(100k × 100 nF)에도 49 µs 이내로만 바뀝니다.
- 각 소스의 220 Ω은 헤더와 점퍼, 잘못 끼운 점퍼(두 소스 단락)가 측정 노드에 직접 닿지 않게 합니다.
- 솔레노이드 드레인은 12 V(빠른 감쇠 플라이백은 약 42 V)라 10k/1k로 1/11(12 V → 1.09 V, 42 V → 3.8 V)로 낮춰 OPA365 입력 범위(−0.1…5.1 V) 안에 둡니다. 게이트가 아니라 드레인을 고른 이유: FET가 실제로 켜지는 순간(SOL_SENSE와 같은 엣지)과 플라이백 모양을 함께 봅니다.
- 출력: R75 100 Ω → J8, ESD9B5.0ST5G(D21). 50 Ω 종단 입력이 아니라 1 MΩ 입력(10× 프로브 또는 BNC-클립)을 씁니다.
- **TP3**(Keystone 5001, 스루홀 고리, 실크 `프로브 GND`)는 프로브 GND 클립용입니다. 스코프 트리거는 그대로 **J3 MARKER**를 씁니다(클로저/솔레노이드 명령을 따라감).
- 펌웨어 변경은 없습니다(순수 하드웨어 경로).

### 2.9 기준 기기 (v1.0, `refdev.kicad_sch`)

측정 체인(클로저 → 스위치 노드 → 장치 → USB → H743 DUT 호스트 → 웹)을 **지연을 아는 장치**로 처음부터 끝까지 검증하는 회로입니다. 실제 마우스/키보드를 재기 전과 후에, 같은 보드에서 같은 경로로 잽니다. 펌웨어는 [`firmware/refdev`](../firmware/refdev)(0.1.0, CI에서 빌드와 호스트 테스트, 실보드 실행 전)이고, 동작, 벤더 필드, 콘솔 명령, 플래싱, 핀 배치는 [`firmware/refdev/README.md`](../firmware/refdev/README.md)에 있습니다.

#### 2.9.1 MCU 선택: CH32V305RBT6

| 후보 | HS PHY | JLC 재고 / 개당 (2026-12-23) | 판단 |
|---|---|---|---|
| **CH32V305RBT6** (LCSC C5187529, LQFP-64M 10×10) | **내장** 480 Mbit/s(USBHS, PB6/PB7), 엔드포인트 16개, 최대 1024바이트, 더블 버퍼 | **496 / $2.98** | **선택**. 외부 PHY, ULPI, 외부 플래시가 필요 없고 KiCad 표준 심볼/풋프린트(`CH32V30xRxTx`, LQFP-64)와 핀이 맞음. BOOT0 핀이 있음 |
| CH32V307VCT6 | 내장 | 8,145 | LQFP-100이라 자리가 큼. 재고가 부족해지면 대체 후보 |
| CH32V305 LQFP-48 / TSSOP20 / QFN28 | 내장 | — | LQFP-48은 표준 심볼과 핀이 다름, TSSOP20/QFN28은 BOOT0 핀이 없음 |
| STM32F723 (내장 HS PHY) | 내장 | 63 이하 / 약 $20 | BGA 또는 LQFP176, 비쌈 |
| STM32U5A5 / U595 / H7S3 | 내장 | 20 이하 / $12–30 | 재고 부족 |
| LPC55S69 / LPC5516 | 내장 | 적음 | 재고 부족 |
| i.MX RT1011 | 내장 | — | 외부 플래시 필요, 인터럽트 엔드포인트의 high-bandwidth(Mult)는 등시성 전용 |

- 데이터시트(CH32V30x V3.9): HSE 3–25 MHz, 144 MHz 전체 주변 장치 동작에서 일반 22.4 mA. USBHS의 HS PHY 전류는 데이터시트에 없어 전력 예산에서는 25/45 mA로 가정했습니다(2.5).
- **검증 범위는 FS 1 kHz와 HS 8 kHz(bInterval 1)뿐입니다.** WCH의 USBHS HID 예제는 HS bInterval 1(8 kHz 기회)까지 보여 주고, 마이크로프레임당 2/3 트랜잭션의 지속 서비스를 보인 WCH 예는 찾지 못했습니다. high-bandwidth 인터럽트 모드는 **실험용**이며, USB 분석기 버스 트레이스로 H743 OTG_HS(호스트, USB3300)가 마이크로프레임마다 IN을 2/3번 내고 CH32 USBHS(장치)가 둘째, 셋째 IN에 데이터로 답하는 것을 **두 컨트롤러 모두에서** 확인하기 전에는 검증 주장에 쓰지 않습니다(2.9.5).
  - **합법적인 디스크립터**: USB 2.0 표 9-14(5.9.1절)에 따라 wMaxPacketSize 비트 10..0은 트랜잭션 2개(비트 12..11 = 01)일 때 **513–1024바이트**, 3개(10)일 때 **683–1024바이트**여야 합니다. 작은 HID 패킷 크기에 비트 12..11만 켠 디스크립터는 무효입니다.
  - **호스트 동작**: 호스트는 한 마이크로프레임 안의 IN을 붙여서 낼 수 있고, 짧은 패킷이나 NAK이 그 주기를 끝냅니다. 그래서 트랜잭션 수는 독립된 리포트 갱신 수가 아니고, 폴링 대기를 62.5/41.7 µs 균등 분포로 볼 수 없습니다(2.9.4).
  - 인터럽트 엔드포인트는 트랜잭션마다 DATA0/DATA1만 씁니다(DATA2/MDATA는 등시성 전용). 펌웨어는 마이크로프레임 안에서 더블 버퍼로 다시 준비해야 합니다.

#### 2.9.2 연결

- **USB**: 기준 기기는 자기 USB-C **J19**(`기준 기기 USB (DUT 포트로 루프)`)를 씁니다. 짧은 **USB-A ↔ USB-C 케이블**로 J19를 보드의 **DUT 포트 J6**에 꽂으면, H743은 실제 DUT와 똑같이 열거하고 리포트를 찍습니다. **J6의 HS 쌍에는 스텁도 스위치도 없습니다**(v0.9 배선 그대로). 루프 케이블을 빼고 실제 DUT를 J6에 꽂으면 v0.9와 같습니다.
- **전원**: U27은 보드 **+3V3**으로 동작합니다(케이블과 무관하게 보드가 켜져 있으면 동작). 케이블의 VBUS(= J6이 공급하는 5 V)는 47k/68k 분압(5.0 V → 2.95 V)으로 PB12 `REF_VBUS_DET`에만 들어갑니다. 펌웨어는 이 신호가 높을 때만 D+ 풀업을 켭니다.
- **자극 선택 J18**(2×3 2.54 mm, `기준 기기 입력 선택`, **기본: 점퍼 없음**): 홀수 핀 = 소스, 짝수 핀 = 목적지.

  | J18 점퍼 | 핀 라벨 | 연결 | 용도 |
  |---|---|---|---|
  | 없음 (기본) | | `REF_STIM`은 10k 풀업으로 높음 | 일반 DUT 측정. 기준 기기 입력은 아무 데도 닿지 않음 |
  | **1-2 + 3-4** (점퍼 2개) | `A`–`IN`, `B`–`GND` | 클로저 A 노드(CH1_A) → 220 Ω(R77) → `REF_STIM`, 클로저 B 노드 → GND | **클로저 모드**: J7 대신 기준 기기가 "스위치"가 됨. TMUX1101이 닫히면 `REF_STIM`이 내려가고(누름 = 하강 엣지), H743은 같은 노드를 SENSE1로 봄. `CLICKRUN`(배선 `gnd`)으로 실제 마우스 버튼과 같은 순서로 잼 |
  | **5-6** | `TRG`–`IN` | H743 PB8 `REF_TRIG` → 100 Ω(R86) → `REF_STIM` | **GPIO 모드**: H743이 엣지를 직접 냄(하강 = 누름). H743 펌웨어 명령은 아직 없음(후속) |

  - 클로저 모드에서 **J7에 다른 장치를 물리지 마세요**(A 노드가 그 장치와 기준 기기에 함께 걸림). 3-4 점퍼는 B를 GND에 묶으므로 JP6(B=GND)과 같은 연결이고, JP6은 열어 두어도 됩니다.
  - 5-6과 1-2를 함께 끼우면 H743 PB8과 클로저 노드가 220 Ω + 100 Ω으로 맞물립니다. 한 모드만 씁니다.
- **디버그**: **J20**(1×6 2.54 mm, `기준 기기 디버그 (SWD·UART)`): 1 `3V3`, 2 `GND`, 3 `DIO`(SWDIO PA13), 4 `CLK`(SWCLK PA14), 5 `TX`(PA9), 6 `RX`(PA10). WCH-LinkE 핀 순서입니다. 1번은 **보드 +3V3 전체**(H743 포함)이므로 프로브의 3.3 V 출력은 잇지 말고 보드는 CONTROL로 켭니다. **JP7**(1×2, `기준 기기 BOOT0`, 기본 열림): 점퍼를 끼우고 보드 전원을 다시 넣으면 시스템 부트로더(USART1 ISP)로 들어갑니다. BOOT1(PB2)은 10k(R87)로 GND에 묶여 있어, BOOT0 높음 + BOOT1 낮음 = 시스템 부트로더가 항상 선택됩니다(떠 있으면 SRAM 부팅이 될 수 있음). 상태 LED **D22**(초록, PB8), 스코프용 테스트 패드 **TP4**(`기준 기기 마커`, PB9, 리포트를 넣는 순간 토글).

#### 2.9.3 핀 요약 (U27)

| 핀 | 넷 | 용도 |
|---|---|---|
| 58 / 59 (PB6 / PB7) | REF_DM / REF_DP | USBHS D− / D+ → U28 → J19 (90 Ω 쌍, 6.4) |
| 41 (PA8) | REF_STIM | **TIM1_CH1 입력 캡처** (자극 엣지), 10k 풀업 |
| 33 (PB12) | REF_VBUS_DET | 루프 케이블 VBUS 감지 |
| 5 / 6 | REF_XI / REF_XO | HSE 24 MHz Y3 (18 pF), 144 MHz PLL |
| 60 | REF_BOOT0 | 10k 풀다운, JP7 → +3V3 |
| 28 (PB2) | REF_BOOT1 | BOOT1, 10k 풀다운 R87(0402) |
| 7 | REF_NRST | 100 nF (내부 풀업) |
| 46 / 49 (PA13 / PA14) | REF_SWDIO / REF_SWCLK | J20 |
| 42 / 43 (PA9 / PA10) | REF_TX / REF_RX | USART1, J20 |
| 61 / 62 (PB8 / PB9) | REF_LED / REF_MARK | D22 / TP4 |
| 1, 13, 19, 32, 48, 64 | +3V3 | 100 nF씩, VDDA 1 µF, 10 µF 벌크 |

H743 쪽에서 새로 쓰는 핀은 **PB8 = `REF_TRIG`**(95번 핀, `firmware/h743/include/board.h`) 하나입니다.

#### 2.9.4 리포트와 판정

기준 기기는 자기 TIM1(144 MHz)로 자극 엣지를 하드웨어 캡처하고, 리포트마다 **벤더 필드**(24바이트, 벤더 정의 usage page라 호스트는 무시, H743 HID 파서도 건너뜀)에 리포트 번호 `seq`, 엣지 번호 `edge_seq`, 플래그(모드, 새 엣지, 눌림, 치팅 빠른 경로, 늦은 캡처), 더한 지연 `delay_us`, 기기 µs 시계의 엣지 시각과 적재 시각, **엣지 → 엔드포인트 버퍼 적재(arm, 다 만든 리포트를 컨트롤러에 넘긴 시각) 틱**, 직전 엣지 리포트의 **엣지 → 전송 완료 인터럽트가 그 전송을 본 시각 틱**을 넣습니다(바이트 배치: [`firmware/refdev/README.md`](../firmware/refdev/README.md#vendor-field-24-bytes-little-endian-at-byte-6-of-the-mouse--byte-8-of-the-keyboard-report)). 보드는 클로저 명령, SENSE1 엣지, 리포트 도착(IN 트랜잭션 완료)을 TIM2(5 ns)로 찍습니다. 두 시계는 서로 독립이라 차이 값(엣지 → 적재, 엣지 → ACK)과 번호만 씁니다.

**판정은 측정한 IN 시각으로 합니다**(가정한 균등 분포가 아님):

1. 각 엣지의 적재 시각 = SENSE1 엣지 + 엣지 → 적재(벤더 필드, 클럭 차이 보정).
2. 그 런에서 H743이 찍은 **실제 IN 트랜잭션 시각**에서, 적재 시각 뒤에 그 리포트를 처음 실어 간 트랜잭션(벤더 `seq`가 바뀐 첫 패킷)을 찾습니다. 예상 대기 = 그 트랜잭션 시각 − 적재 시각입니다.
3. 측정 체인이 맞으면 온셋 → 리포트 = 엣지 → 적재 + 예상 대기 + 호스트 쪽 상수이고, 잔차(측정 − 예상)는 좁고 평균이 일정해야 합니다. 꼬리, 두 번째 봉우리, 평균 이동이 보이면 장치가 아니라 측정 체인의 오차입니다. **주의: 이 잔차로는 적재 시각을 검증할 수 없습니다.** 예상 대기를 같은 성공 IN에서 구하므로 엣지 → 적재 + (IN − 적재) = IN − 엣지가 되어 적재 항이 대수적으로 지워집니다. 잔차가 보는 것은 SENSE1 → IN 시각 → 리포트 타임스탬프로 이어지는 H743 쪽 체인뿐이고, 적재 시각이 틀려도, 적재 뒤 IN이 NAK을 받아 폴링을 놓쳐도 잔차는 좁게 나옵니다.
4. **적재 시각과 놓친 폴링은 따로 검증합니다.** (a) 스코프로 PA8 → TP4(마우스 엣지 리포트의 ACK 응답을 쓴 직후 토글)와 `edge_to_arm`을 비교합니다. 차이는 캡처 필터 8틱 + `arm_slack_max_ticks`(`REFSTAT`, 적재 시각 → ACK 응답 쓰기의 최악값) 안이어야 합니다. (b) 적재는 "처음 실을 수 있는 IN"이 아닙니다. 컨트롤러는 INT_BUSY 때문에 `UIF_TRANSFER`가 지워질 때까지 모든 토큰에 NAK하므로, 완료 인터럽트 안에서(또는 다른 엔드포인트의 완료가 대기 중일 때) 적재한 리포트는 그 USB ISR이 끝나야 실릴 수 있습니다(`arm_held`가 그런 엣지 적재 수). 적재와 첫 데이터 IN 사이에 NAK 받은 IN이 있었는지는 **USB 분석기 버스 트레이스**(TP4 토글 뒤의 IN/NAK/DATA 순서)로만 셀 수 있고, 판정 주장 전에 FS 1 kHz와 HS 8 kHz에서 한 번씩 확인합니다. 기준 기기의 엣지 → 완료 인터럽트 시간(`prev_edge_to_ack`)은 ISR이 전송을 본 시각이라 버스 핸드셰이크 뒤 인터럽트 진입 지연만큼 늦습니다.
5. **트랜잭션과 리포트 갱신을 구분합니다.** 같은 `seq`를 다시 실은 트랜잭션(또는 NAK)은 갱신이 아니며, 실 폴링레이트와 대기 분포는 `seq`가 바뀐 패킷만으로 셉니다. high-bandwidth에서는 한 마이크로프레임의 트랜잭션이 붙어서 나오므로(짧은 패킷이나 NAK이면 그 주기 끝) 대기는 62.5/41.7 µs 균등이 아닙니다.

FS 1 kHz와 HS 8 kHz에서는 호스트가 (마이크로)프레임마다 IN을 하나 내므로 예상 대기가 거의 한 간격(1 ms, 125 µs) 폭의 균등 분포가 됩니다. 이것은 일관성 확인일 뿐이고 판정 기준은 위의 측정 IN 시각입니다. 검증 주장은 이 두 모드에 한정합니다(2.9.1).

#### 2.9.5 실보드에서 확인할 것 (기준 기기)

1. **전원과 클럭**: +3V3 전류 증가(일반 약 50 mA), HSE 24 MHz 발진(Y3 부하 18 pF가 크리스털 CL에 맞는지), 144 MHz PLL과 USBHS PLL 기준 분주(24/6 = 4 MHz, 참조 매뉴얼 RCC_CFGR2로 확인).
2. **디버그와 부트**: WCH-LinkE로 J20 SDI 연결, JP7 + 전원 재투입으로 USART1 ISP 진입, D22 점멸.
3. **USB HS 열거**: 루프 케이블로 J6에 꽂았을 때 `REF_VBUS_DET`이 높아지고, H743 DUT 호스트가 HS로 열거해 두 HID 인터페이스를 보는지(웹의 DUT 표시). FS 1 kHz 모드도 열거되는지.
4. **폴링률**: FS bInterval 1에서 1 kHz, HS bInterval 1에서 8 kHz(웹의 실 폴링레이트, H743 `POLLRATE`, `seq`가 바뀐 패킷 기준). high-bandwidth(실험 모드)는 합법적인 wMaxPacketSize(2개 513–1024, 3개 683–1024바이트)로만 시도하고, **USB 분석기 버스 트레이스**로 마이크로프레임당 IN 2/3번과 둘째, 셋째 IN의 데이터 응답을 확인하기 전에는 검증 범위를 FS 1 kHz와 HS 8 kHz로 둡니다.
5. **J18 두 모드**: 클로저 모드(1-2 + 3-4)에서 `CLICKRUN`의 SENSE1 엣지와 기준 기기 캡처가 함께 찍히는지, GPIO 모드(5-6)에서 PB8 엣지가 PA8에 도착하는지(스코프로 TP4와 함께).
6. **J18 열림의 기생 부하**: 점퍼가 없어도 클로저 A 노드에는 R77(220 Ω)까지의 스텁과 J18 핀이, B 노드(CH1_B)에는 J18까지 약 14 mm 동박이 더 붙어 있습니다. J18 열림으로 실제 DUT(디바운스 커패시터 없음과 100 nF 둘 다)를 `CLICKRUN`으로 재서 클로저 명령 → SENSE1 시간과 노드 파형(스코프 J8)이 v0.9 시뮬레이션 범위(2.3, −0.45/+4.81 µs)를 지키는지, 링잉이나 오검출이 없는지 확인합니다.
7. **판정 검사**: 2.9.4의 측정 IN 시각 기준 잔차가 FS 1 kHz와 HS 8 kHz에서 좁고 평균이 일정한지(H743 쪽 체인 확인). 적재 시각과 놓친 폴링은 잔차가 아니라 2.9.4의 4(TP4 스코프, 버스 트레이스)로 확인합니다.
8. **+3V3 레일과 U1 온도(낮은 VBUS)**: 4.4 V에서 여유 0.93 V는 AMS1117 드롭아웃(최대 1.3 V) 아래라 정격 보장이 없습니다. CONTROL을 4.4–4.75 V 포트(또는 가변 전원)에 물리고 최대 부하(H743 + USB3300 + 기준 기기 HS 송신 + 500 mA DUT 또는 루프 케이블)에서 +3V3(3.0 V 이상인지, U27·U2 리셋 없는지)과 U1 탭 온도(열화상 또는 열전대, 5 V에서 Tj 추정 약 83 °C)를 10분 이상 재서 2.5의 가정(PHY 전류, 열저항)을 확인합니다.
9. **BOOT1**: R87로 PB2가 낮은지(약 0 V), JP7 + 전원 재투입을 여러 번 해도 매번 USART1 ISP로 들어가는지.

**펌웨어로 하는 검증(`firmware/refdev` 0.1.0).** 위 1–9를 마친 뒤 [`firmware/refdev/README.md`의 Bring-up and validation](../firmware/refdev/README.md#bring-up-and-validation) 순서를 따릅니다. 요약(콘솔은 J20 5/6번, 921600 8N1, HSE가 안 뜨면 115200):

10. **플래싱과 부팅**: WCH-LinkE(SDI)로 `wlink flash build/refdev.bin`, 또는 JP7 + 전원 재투입 후 USART1 ISP(끝나면 JP7 제거). 콘솔 첫 줄 `REF;boot=1;…;clock=hse144`(`hsi8-FAIL`이면 24 MHz 발진 실패).
11. **열거(hs8k, 전원 기본값)**: 루프 케이블을 꽂으면 `VBUS;on=1`, D22 켜짐(3초마다 2번 꺼짐). H743 `DUT`/`DUTIF`가 VID 1209 PID 0001, 인터페이스 두 개(0x81 마우스, 0x82 키보드), HS, 주기 125 µs. 기준 기기 콘솔 `ENUMCHECK`가 `profile=win;complete=1;resets_ok=1`, `gap_min_us` ≥ 1000이고, H743 `ENUM MIN` 후 다시 꽂으면 `profile=min;complete=1`. 두 `ENUMLOG`를 [ENUMERATION.md](../firmware/h743/ENUMERATION.md)의 분석기 비교 기록 옆에 남깁니다(장치 쪽 기록).
12. **열거(fs1k)**: `MODE fs1k` → 분리 후 FS로 다시 열거, D22 1번 꺼짐, 주기 1000 µs, `ENUMCHECK`의 `resets_mid=1`(FS 두 번째 리셋).
13. **폴링률**: `TX STREAM` + `MOTION 1`에서 H743 `POLLRATE`가 125 µs(hs8k) / 1000 µs(fs1k), 웹 실 폴링레이트 약 8000 / 1000 Hz, `seq`가 리포트마다 정확히 1씩.
14. **엣지 진실값(J18 클로저 모드, `TX EVENT` 기본)**: `CLICKCH b1 gnd` + `CLICKRUN 100 40 200`. 스코프로 PA8과 TP4: TP4가 엣지 뒤 1–2 µs에 토글하고, PA8 → TP4와 `arm0_us`의 차이가 `arm_slack_max_ticks` 안인지. `EDGE` 줄의 `arm0_us` 약 0.5–2 µs, `ack0_us − arm0_us` < 125 µs(hs8k) / 1000 µs(fs1k), `REFSTAT`의 `glitches=0;late=0;overflow=0`. `TX STREAM`에서도 모든 엣지가 한 번씩(`edge_seq` 빠짐 없음, 분석기에 깨진 패킷 없음; `MIS_ST.SIE_FREE` 의미 확인).
15. **판정 잔차(2.9.4)**: 같은 런에서 잔차가 좁고 평균이 일정한지(hs8k, fs1k). `DELAY 500`이면 결과가 정확히 500 µs 밀리는지. 잔차는 적재 항이 지워지므로 적재 시각을 검증하지 않습니다: 분석기로 TP4 뒤 첫 데이터 IN 전에 NAK 받은 IN이 있는지(놓친 폴링) 세어 함께 남깁니다.
16. **실험 모드 hs2x/hs3x**: 열거(`DUTIF` hb 2/3)만 확인하고, 갱신은 약 8 kHz로 예상합니다(INT_BUSY로 둘째·셋째 IN은 NAK일 가능성이 큼). USB 분석기 트레이스 전에는 주장하지 않습니다(2.9.1).
17. **치팅 검사 끝까지**: `STIM AB 200 60 140 20 60` + `CLICKRUN 100 40 6400`을 `CHEAT OFF`(판정 차이 없음)와 `CHEAT 3000`(판정 패턴 감지 의심, A가 약 3 ms 빠름)으로 한 번씩.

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

- **5.08 mm 2핀 나사 단자 J13**(KF128-5.08-2P, C474952: 클릭 단자 J7과 같은 부품). 센서 **pin 9(MOTION) → `MOTION(9번)` 나사, pin 3(GND) → `GND(3번)` 나사**에 리드를 물리고 조입니다. **SIG와 GND를 짧게 꼬아** 클립까지 연결합니다(현행 보드의 재작업 선을 대체).
- **고임피던스**: 1 kΩ 직렬 + TLV3501 입력(풀업, 풀다운, 분압 없음). 센서 출력에 거의 부하를 주지 않습니다. ESD9B5.0ST5G로 보호합니다.
- **임계값 0.89 V**(VTHM), 1 MΩ 히스테리시스. 1.8 V와 3.3 V 센서 로직 모두에서 동작하고 3.3 V를 넘지 않습니다.
- 비교기 출력은 노드가 LOW일 때 HIGH이므로, MOTION 하강은 MCU 입력의 상승 엣지입니다. **TIM2_CH3 하드웨어 캡처**로 5 ns 단위로 찍습니다.

### 3.4 솔레노이드 구동 타이밍

- 명령 `SOLRUN <interval_ms> <duration_ms> <count>`: interval마다 `duration` 동안 솔레노이드를 켜고(SOL_IN = 1), 끝나면 꺼서 스프링이 판을 되돌립니다. 예시 파일의 설정은 300 ms / 150 ms / 110회입니다. `EMRUN`은 예전 웹 페이지와의 호환용 별칭이며 똑같이 **솔레노이드**를 구동합니다(EM OUT이 아님).
- **t_drive(구동 시작)**: SOL_SENSE에서 SW가 떨어지는 엣지(하드웨어로 본 FET 턴온)를 씁니다. 그 엣지를 못 보면 게이트 명령 시각(SOL_IN GPIO 쓰기와 같은 임계 구역에서 찍음)을 씁니다. `RES`의 `drive=sense|cmd`가 어느 쪽인지, `drive_us`가 명령부터 감지 엣지까지의 시간을 알려 줍니다. `MARKER` 출력이 게이트 명령을 따라갑니다(로직 분석기 확인용).
- 결과 플래그(4.3.4, 모든 측정 모드 공통): 0 = 리포트를 잡음, 1 = 다음 구동까지 MOTION 하강 없음, 2 = MOTION 뒤 움직임 리포트 없음, 3 = DUT가 열거되어 있지 않음, 4 = MOTION과 리포트 사이에 리포트를 잃었을 수 있음. 0이 아닌 행의 latency 칸은 측정값이 아니라 자리 채움 0입니다.

### 3.5 Raw Input 캡처와 보드 호스트 캡처의 관계

- 예시 파일은 **PC Raw Input**으로 리포트 시각을 찍었습니다(파일 이름의 `b` 필드 = `rawinput`). 이 값에는 마우스 MCU + USB 외에 **PC의 USB 호스트 컨트롤러, Windows HID 스택, Raw Input 전달, 프로세스 스케줄링**이 더해지고, PC 시계와 보드 시계를 맞추는 오차도 들어갑니다.
- v0.8부터의 **보드 호스트 캡처**(`b` 필드 = `board-host`, 4.3)는 DUT를 보드의 USB-A에 꽂고 리포트의 DATA 패킷이 보드에 들어온 순간을 같은 타이머로 찍습니다. PC가 경로에 없으므로 **board-host ≤ rawinput**이고, 둘의 차이가 대략 PC 쪽 입력 스택 지연입니다. 측정 기준은 이 방식 하나이며, rawinput은 과거 결과와 비교할 때만 의미가 있습니다.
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

**측정 오차가 주는 치우침(8 / 16 kHz).** 보드 잡음 e(온셋 입력, 리포트 시각, TIM2 5 ns 양자화)는 폴링 대기와 독립이라 분산이 더해집니다: σ² = T²/12 + σ_e², 추정값 = f / √(1 + 12σ_e²/T²). **잡음은 추정값을 낮추기만 합니다.** `sim/poll_error_budget.py`(결과 `sim/results/poll_error_budget.md`, CI `sim` 잡에서 `--check`)의 값:

| 잡음 | σ_e | 8 kHz (T 125 µs, σ 36.1 µs) | 16 kHz 균등 간격 (T 62.5 µs, σ 18.0 µs) | 32 kHz (참고) |
|---|---|---|---|---|
| 센서(MOTION 폭 0.25 µs + 리포트 시각 U(0.1, 1) µs) | 0.29 µs | −0.00 % | −0.01 % | −0.2 % |
| 클릭·키 최악(클로저 가변 오차 −0.45/+4.81 µs를 양 끝 두 점으로 + 리포트 시각 U(0, 6.5) µs) | 3.23 µs | −0.40 % | −1.57 % | −5.9 % |
| 스트레스: σ_e = 5 µs | 5 µs | −0.95 % | −3.6 % | −12 % |

표본 수에서 오는 흔들림(1 sd)은 N = 1010에서 1.4 %, N = 30에서 8 %로, 16 kHz까지는 보드 잡음보다 같거나 큽니다. 그래서 **지원 범위는 리포트 간격 62.5 µs(16 kHz)까지**이고, 그보다 촘촘하면 클릭·키 최악 조건에서 치우침이 수 %가 됩니다. 단, USB 2.0 HS 인터럽트 엔드포인트의 서비스 주기는 125 µs가 최소라, 16 kHz 균등 간격은 HS 장치로는 나올 수 없습니다. High-bandwidth "16/24 kHz" 장치는 리포트가 125 µs 서비스마다 몰려 나가, 모델에서 평균 약 10.1–10.2 kHz(2 × 1024 B) / 12.8–13.1 kHz(3 × 1024 B)로 읽힙니다. 한 측정(N = 1010)의 값은 9.8–10.6 / 12.5–13.5 kHz이고, 장치 틱과 호스트 마이크로프레임의 위상은 이 값을 0.5 % 미만 움직일 뿐이라 흔들림은 주로 표본 수에서 옵니다. 재활성화 지연과 리포트 시각 지연은 **가정값**입니다(4.3.2, 같은 스크립트, 실보드 확인 전). 장치 자체의 흔들림(디바운스, 센서 프레임, MCU 루프)은 이 표에 없고 같은 방향(낮게)으로 더해집니다.

**주의**: 레거시 페이지 `web/benchmark-legacy/index.html`은 `1,000,000 ÷ (중앙값 + MAD)`처럼 다른 식을 씁니다. 지시에 따라 페이지는 고치지 않고 H743 프로토콜만 추가했으므로, 오너 페이지와 같은 숫자를 내려면 이 두 식으로 맞추는 작업이 따로 필요합니다.

---

## 4. 펌웨어와 웹

### 4.1 펌웨어 골격 (`firmware/h743`, 0.11.5)

STM32CubeH7 HAL과 ST USB 디바이스 라이브러리(PlatformIO `framework = stm32cube`)로 작성했습니다. CI의 `h743` 잡이 `pio run`으로 빌드합니다.

| 부분 | 상태 |
|---|---|
| 클럭 400 MHz, HSI48 → OTG_FS | 구현 |
| TIM2 64비트 타임베이스, CH1/CH3 하드웨어 캡처(SENSE1, MOTION) | 구현 |
| SOL_SENSE (EXTI + TIM2 카운터) | 구현, TIM4 캡처로 이전 예정 |
| CONTROL CDC 명령 파서와 출력 | 구현 |
| 클로저(1채널) `CLOSE/OPEN/PULSE`, `MARKER` 미러 | 구현. 0.11.5부터 클로저 핀도 가드가 씀(ISR 차단, 아래) |
| 클로저 한계(0.11.5): 모든 클로저 경로(`CLOSE`, `PULSE`, `CLICKRUN` 고정/RAND/AB/ABX)에 1회 최대 닫힘 시간과 이동 듀티 한계를 펌웨어가 강제, `CLOSERLIM SWITCH|HALL|<max_ms> <duty_pct>`, `STATE`에 표시 | 구현(실보드 검증 전, 4.1.1의 7–9) |
| 페일세이프 정지(0.11.5): 호스트 하트비트(`HEARTBEAT`, 기본 10 s), CONTROL USB 해제·서스펜드, 포트 닫힘(DTR), 측정 중 DUT 분리, 측정 중 가드 트립 → 모든 출력 끄고 `ERR;cmd=FAILSAFE;reason=` + `STOPPED`. IWDG(약 1 s), 부팅 첫 명령에서 모든 출력 low, 리셋 원인 `STATE reset=`, 타이밍 인자 엄격 파싱 | 구현(실보드 검증 전, 4.1.1의 10–14) |
| `SOLRUN`(별칭 `EMRUN`) 솔레노이드 센서 실행, 구동 시작/MOTION/리포트 짝짓기, `RES` 결과 | 구현 |
| `EMOUT` H-브리지 수동 구동 | 구현(용도 불명) |
| 구동 출력 가드(SOL_IN, EM IN1/IN2 = TIM1 하드웨어 차단, TIM6 펄스 차단, TIM7 최대 ON 500 ms, 차단 래치) | 구현(실보드 검증 전, 아래 4.1.1 벤치 확인 항목) |
| DUT 호스트 캡처(ULPI 호스트, HID 열거와 디스크립터 해석, bInterval 폴링, OTG_HS 인터럽트 타임스탬프, 4.3) | 구현(실보드 검증 전, 4.3.6) |
| `POLLRATE` 폴링레이트 캡처(움직이는 인터페이스의 연속 리포트 n개를 TIM2로 찍어 간격을 `PRD` 줄로 출력, `src/pollrate.c`, 0.11.1) | 구현(실보드 검증 전) |
| HS high-bandwidth 인터럽트 IN(mult 1, 2: 마이크로프레임당 2–3 트랜잭션, 패킷마다 리포트와 시각, `DUTIF` `hb`/`svc_us`, 0.11.2), 리포트 링 1024, RPTLOG 비차단, `STATUS`의 처리량 지표(4.3.7) | 구현(실보드 검증 전) |
| `CLICKCH`/`CLICKRUN` 클릭/키 실행(타깃·배선·온셋, 클로저 → 배선 방향의 SENSE 엣지 → 해당 버튼/키 리포트, 누름과 뗌, 4.4) | 구현(실보드 검증 전, 4.4.6) |
| `STIM` 자극 타이밍(다음 `CLICKRUN`/`SOLRUN` 한 번: 고정, 무작위 간격·유지 + 0–999 µs 위상, A/B 블록 쌍(쌍마다 무작위 순서), 하드웨어 RNG seed와 오류 복구(`src/rngseed.c`), `src/stim.c`, [`firmware/h743/STIMULUS.md`](../firmware/h743/STIMULUS.md), 0.11.3) | 구현(실보드 검증 전, RNG 하드웨어 미확인) |
| `ENUM` DUT 열거 프로필: 기본 `WIN` = Windows 10/11과 같은 요청 순서와 간격(첫 장치 디스크립터 64바이트, LS/FS 두 번째 리셋, 구성 255바이트, MS OS 0xEE·시리얼·언어·BOS·제품 문자열, `SET_PROTOCOL` 없음, 리포트 디스크립터 길이 + 0x40, 키보드 LED Output 리포트, 요청 사이 ms 간격), 선택 요청은 STALL 허용, `MIN` = 0.11.3 순서, `DUTENUM` 줄, [`firmware/h743/ENUMERATION.md`](../firmware/h743/ENUMERATION.md), 0.11.4 | 구현(실보드 검증 전, Windows 캡처와 비교 전: 4.3.6의 11) |

명령: `STATUS`, `CLOSE`, `OPEN`, `PULSE <ms>`(0.11.5: 1–`max_ms`, `CLOSE` = `PULSE max_ms`), `CLOSERLIM [SWITCH|HALL|<max_ms> <duty_pct>]`(0.11.5), `HEARTBEAT [<ms>]`(0.11.5, 2000–60000), `SOLRUN <interval> <duration> <count>`(별칭 `EMRUN`, 0.11.3부터 interval ≤ 60000), `CLICKCH <b<n>|k<usage>|off> [gnd|vcc|matrix] [sense|act]`, `CLICKRUN <interval> <hold> <count>`, `EMOUT FWD|REV|OFF`, `DUTPOLL BINTERVAL|FRAME`, `RPTLOG ON|OFF`, `POLLRATE <10..4000>|OFF`(0.11.1), `STIM [OFF|FIXED|RAND <iv_min> <iv_max> <hold_min> <hold_max> [seed]|AB|ABX <block> <iv_min> <iv_max> <hold_min> <hold_max> [seed]]`(0.11.3, 다음 실행 한 번에만 적용, `STOP`이 해제), `ENUM [WIN [<leds>]|MIN]`(0.11.4, 다음 연결부터), `STOP`. (펌웨어 0.11.5. 0.10.0의 채널 인자, `HSMODE`, `HIDMOVE`, `HIDCLICK`은 v0.9 보드에 해당 하드웨어가 없어 뺐습니다.)
출력: `EV;src=<sense|motion|sol>;node=<low|high>;t_us=`(`sol` = 솔레노이드 SW 노드, low = 구동 중), `ACT;on=;t_us=`, `SOL;n=;on=;t_us=`(게이트 명령), `EMOUT;…`, `DUT;…`, `DUTIF;…`, `DUTRATE;…`, `RPT;…`(`RPTLOG ON`일 때만), `POLLRATE;state=armed|dumping|idle|done;…`, `PRD;i=<첫 인덱스>;d=<틱>,…`(간격, 200 MHz 틱, 줄당 20개, 실행 중에는 미뤘다가 CDC가 받을 때까지 다시 보냄, `STOP`이 버림), `RES;…`(0.11.3부터 끝에 `stim=<fixed|rand>;blk=;iv_us=;hold_us=;phase_us=;dt_us=`), `RUN;…`/`DONE;…`(0.11.3부터 `stim=<mode>`, 무작위면 `seed=0x…`), `STIM;…`, `CLICKCH;…`, `STOPPED`, `STATE;…`(한 줄 최대 509자: `out()`은 CDC 송신 버퍼 512바이트에 맞춤, 예전 253자 제한으로 0.11.2의 뒤쪽 필드가 잘렸음. `dut=`, `dut_vid`, `dut_pid`, `dut_speed`, `dut_binterval`, `dut_period_us`(서비스 주기, 정수), `dut_lost`, `dut_resync`, 0.11.2부터 그 뒤에 `dut_hb`, `dut_report_period_us`(서비스 주기 / hb, 소수 가능), `dut_pid_odd`, `dut_q_max`, `usbh_isr_max_cyc`, `usbh_isr_mean_cyc`, `rpt_max_cyc`, `rptlog_skipped`, `tx_refused`(4.3.7) 포함), `ERR;…`(가드 동작 시 `ERR;cmd=GUARD;reason=pulse|max_on;trips=<n>`, 가드 수준에 다른 인터럽트가 있으면 `ERR;cmd=GUARD;reason=prio;irq=<n>`, 0.11.5부터 보드가 스스로 멈추면 `ERR;cmd=FAILSAFE;reason=heartbeat|usb|port|dut|guard` 다음 `STOPPED`, 클로저 한계 `ERR;cmd=CLICKRUN;reason=hold|duty`, `ERR;cmd=CLOSE|PULSE;reason=duty;wait_ms=<n>`, `ERR;cmd=PULSE;reason=hold_ms;max_ms=<n>`, 래치 중 구동 명령 `ERR;cmd=<명령>;reason=guard`, 실행 중 수동 클로저 `reason=busy`), `CLOSERLIM;profile=;max_ms=;duty_pct=`, `HEARTBEAT;ms=`. `STATE;…`에는 `guard_latched`(0이 아니면 구동 거부 중)와 `guard_crit_cyc`(가드가 PRIMASK로 인터럽트를 막은 가장 긴 구간, 400 MHz CPU 사이클)가 붙고, 0.11.5부터 맨 뒤에 `closer_lim=switch|hall|custom;closer_max_ms=;closer_duty_pct=;closer_waits=`(듀티 때문에 늦춘 닫힘 수)`;hb_ms=;failsafes=;failsafe=<마지막 이유|none>;reset=por|pin|bor|sw|iwdg|wwdg|lpwr|other`가 붙습니다(기존 필드와 순서는 그대로, 한 줄 최대 765자: CDC 송신 버퍼 768바이트).

명령 수신: USB 인터럽트가 줄을 4칸 큐에 넣고 메인 루프가 하나씩 처리합니다. `STOP`은 큐를 거치지 않고 인터럽트에서 바로 우선 플래그를 세우므로, 큐가 차 있거나 `STATUS` 등이 처리 대기 중이어도 버려지지 않습니다. 메인 루프는 STOP 확인과 줄 꺼내기를 **한 임계 구역**(`cmdq_next`)에서 하므로, 그 사이에 다른 줄과 STOP이 끼어들 수 없습니다. STOP을 받으면 STOP보다 먼저 받은 줄을 모두 버리고, 상태 플래그와 상관없이 **모든 구동 출력(솔레노이드 게이트, EM OUT IN1/IN2, MARKER)을 무조건 끄고**, 클로저를 연 뒤 `STOPPED`를 보냅니다. 같은 묶음 안의 `PULSE`/`CLOSE`/`CLICKRUN`도 STOP보다 먼저 왔으면 실행되지 않습니다(`test_ctl closer`). 호스트가 읽지 않아 전송이 실패하면 성공할 때까지 다시 보내며, 그동안 STOP 뒤에 온 줄은 실행하지 않습니다. 실행 중에 `SOLRUN`을 다시 받아도 먼저 솔레노이드를 끄고 시작합니다. 큐가 넘쳐 다른 줄을 버리면 `ERR;cmd=RX;reason=overflow;dropped=<n>`을 보냅니다.

이 경로는 HAL 없는 `src/ctl.c` + `src/cmdq.c`에 있고, 호스트 테스트(`test/test_ctl.c`, CI `h743-host-test`, ASan/UBSan)가 같은 파일을 그대로 링크합니다. 테스트는 솔레노이드가 켜진 상태에서 `EMRUN`/`SOLRUN` 다음 `STOP`이 STOP 확인과 꺼내기 사이(임계 구역 안에서 올라온 인터럽트는 해제 순간 처리됨)와 루프의 모든 인터럽트 허용 지점에 도착하는 경우를 모두 돌리고, `STOPPED`가 쓰이는 순간 모든 출력이 꺼져 있는지 검사합니다.

**솔레노이드 실행 규칙 (`ctl.c`).** 끄는 시점(off edge)은 실행 중이든 아니든 매 폴링마다 처리합니다. 펄스가 켜져 있는 동안에는 실행을 끝내거나 `DONE`을 보내거나 결과를 내거나 다음 펄스를 시작하지 않습니다. 다음 펄스는 이전 펄스가 꺼진 뒤 최소 `interval − duration`이 지나야 시작하므로, 폴링이 늦어도 두 펄스가 하나로 붙지 않습니다. 따라서 `DONE`과 `STOPPED`가 쓰이는 순간 출력은 항상 꺼져 있습니다. (e36575b까지는 첫 펄스가 늦으면 `off_at` 전에 `DONE`이 나가고 그 뒤 폴링이 바로 반환되어 SOL/MARKER가 켜진 채 남았습니다.)

**구동 출력 가드 (`src/guard.c`).** SOL_IN, EM IN1/IN2, MARKER의 모든 쓰기는 `guard.c`(`port_sol/port_em/port_marker/port_guard_pulse`)만 합니다. 모든 타이머는 200 MHz/2000 = 10 µs 틱, 16비트입니다.

| 출력 | 핀 | 차단 방식 |
|---|---|---|
| SOL_IN | PE13 = TIM1_CH3 | **하드웨어**: TIM1 단발 실행이 끝나는 타이머 클럭에 핀이 내려감. 2차로 TIM6/TIM7 ISR |
| EM IN1 | PE9 = TIM1_CH1 | **하드웨어**(위와 같음). 2차로 TIM6/TIM7 ISR |
| EM IN2 | PE11 = TIM1_CH2 | **하드웨어**(위와 같음). 2차로 TIM6/TIM7 ISR |
| MARKER | PD8 (GPIO, 타이머 채널 없음) | **ISR**: TIM6 펄스 차단, TIM7 최대 ON |
| 클로저 CTRL (0.11.5) | PE8 (GPIO, 타이머 기능은 EM IN1의 보수 출력 TIM1_CH1N뿐이라 독립 차단 불가) | **ISR**: TIM6 펄스 차단(닫힘마다 `hold + 2 ms`), TIM7 최대 ON 500 ms, 래치. `guard_all_off`(폴트 포함)가 엽니다 |

- **TIM1 하드웨어 차단.** 세 핀은 GPIO가 아니라 TIM1 출력(AF1)입니다. 켜기 = 채널을 PWM 모드 2(CNT ≥ CCR = 1이면 high)로, 끄기 = 강제 비활성 모드로. TIM1은 단발(OPM) 모드로 돌고, CNT가 ARR에 닿으면 0으로 돌아가며 멈추므로 같은 타이머 클럭에 출력이 low가 됩니다. 소프트웨어, 인터럽트, 메인 루프가 전혀 필요 없습니다(코어가 멈춰도, 인터럽트가 막혀도, 캡처 인터럽트가 몰려도). 규칙: TIM1 실행은 TIM1이 멈춰 있고 켜진 TIM1 채널이 없을 때만 시작하고, 길이는 직전에 무장한 펄스 차단(`duration + 2 ms`) 또는 500 ms 이하입니다. TIM1이 도는 중에 켠 채널은 그 실행에 **합류**할 뿐이며, 도는 TIM1을 다시 시작하거나 ARR을 바꾸는 코드는 없습니다. 따라서 반복 `EMOUT`도, FWD → REV 전환도 실행 끝을 늦출 수 없습니다. 마지막 TIM1 채널을 끄면 TIM1을 멈춥니다. 차단은 BDTR MOE=0(OSSI=1, 유휴 레벨 0)으로도 걸 수 있어 `guard_all_off`(HardFault 포함)가 이것을 씁니다. 브레이크 입력은 쓰지 않습니다(TIM1에는 다른 타이머에서 오는 내부 브레이크 소스가 없음). CH1N–CH3N은 꺼 둡니다(PE8은 클로저 CTRL).
- **TIM6 펄스 차단(ISR).** 솔레노이드 펄스는 켜기 직전에 `duration + 2 ms`로, `EMOUT FWD/REV`는 500 ms로 무장합니다. 출력이 켜져 있는 동안에는 차단 시점을 앞당기기만 하고 늦추지 않습니다. 펄스 중에 온 `EMOUT`은 그 펄스의 차단 시점에 함께 꺼집니다. MARKER와, TIM1 실행에 합류한 SOL 펄스의 폭을 지킵니다.
- **TIM7 최대 ON(ISR).** 모든 출력이 꺼져 있다가 하나가 켜질 때 500 ms로 시작하고, 켜진 출력이 있는 동안에는 다시 시작하지 않습니다. MARKER와 클로저의 절대 상한입니다. (0.11.4까지는 클로저가 가드 밖이라 500 ms보다 오래 잡은 `CLOSE`/`PULSE`는 MARKER 미러만 꺼지고 클로저는 그대로였습니다. 0.11.5부터 클로저 핀도 `guard.c`가 쓰고, 명령 자체가 498 ms를 넘지 못합니다.)
- **차단 래치.** 하드웨어가 UIF를 세운 순간부터(ISR이 아직 실행되지 않았어도, 예를 들어 PRIMASK 구간 안이라도) 그 만료는 "대기 중"입니다. UIF는 그 타이머의 ISR만 지우고, UIF가 선 타이머는 아무도 다시 무장하지 않습니다. 구동이나 무장이 래치 또는 대기 중인 만료를 보면 대신 모든 출력을 끄고 래치를 세웁니다(트립 1회). 래치는 메인 루프의 `guard_report`만 지우며, 그 조건은 트립을 `ERR;cmd=GUARD`로 보냈고 네 핀이 모두 패드에서(IDR) low로 읽히는 것입니다. 그 전까지 모든 구동이 거부됩니다(호스트가 읽지 않으면 계속 거부). 5526714에서는 반복 `EMOUT`이 PRIMASK 구간에서 만료를 만나면 OPM이 이미 CEN을 지운 것을 보고 두 타이머를 다시 시작하며 대기 중인 UIF를 지워, 같은 출력이 500 ms 더 켜져 있었습니다.
- **인터럽트 우선순위 (`include/irq.h`).** 0 = 가드(TIM1 갱신, TIM6, TIM7)만, 1 = TIM2 캡처, 2 = EXTI, 5/6 = USB, 15 = SysTick. 다른 코드의 임계 구역(`port_irq_save`, `events.c`, `timebase.c`, 클로저)은 PRIMASK가 아니라 BASEPRI(우선순위 1 이상 차단)를 쓰므로 가드 인터럽트를 막지 않습니다. PRIMASK는 `guard.c` 안의 고정된 레지스터 접근 몇 개(30개 미만, 반복·외부 호출 없음)에만 쓰고, 그 최장 길이를 DWT 사이클 카운터로 재서 `STATUS`의 `guard_crit_cyc`로 보여 줍니다. 부팅 때 `guard_audit`가 NVIC를 훑어 가드 수준에 다른 인터럽트가 있으면 `ERR;cmd=GUARD;reason=prio`를 보냅니다. 5526714에서는 TIM2(IRQ 28)가 가드(54/55)와 같은 우선순위 0이라, 캡처가 계속 몰리면 테일 체이닝에서 번호가 낮은 TIM2가 매번 이겨 차단이 무한정 밀릴 수 있었습니다.
- `SOLRUN`의 `duration`은 최대 498 ms(500 − 2)입니다. 가드가 출력을 끄면 웹 페이지가 `ERR;cmd=GUARD`를 토스트로 표시합니다. 0.11.5부터는 측정 중의 가드 트립이 실행도 멈춥니다(`ERR;cmd=FAILSAFE;reason=guard`, `STOPPED`). 0.11.4까지는 트립이 보고되고 래치가 풀리면 다음 회차가 다시 구동했습니다.

**클로저 한계 (0.11.5, `src/ctl.c`, `include/ctl.h`).** 클로저를 닫는 모든 경로(`CLOSE`, `PULSE`, `CLICKRUN` 고정/RAND/AB/ABX)가 하나의 제한기를 거칩니다. 사람이 지키던 규칙(이전 4.4.7)이 펌웨어 강제로 바뀌었습니다.

| 프로필 | 1회 최대 닫힘 | 이동 듀티 | 용도 |
|---|---|---|---|
| `SWITCH`(부팅 기본) | 498 ms | 50 % | 기계식 스위치, 매트릭스(닫힘 = 실제 누름과 같은 전류: 풀업 수 µA–mA) |
| `HALL` | 20 ms(물리 ≤ 22 ms) | 10 % | 푸시풀(아날로그 홀 센서) 출력을 레일에 붙잡을 때. **4.4.7의 전류 조건을 먼저 확인**(시간 한계는 전류를 허용하지 않음) |
| `CLOSERLIM <max_ms> <duty_pct>` | 1–498 | 1–50 | 데이터시트가 더 짧게 정할 때. `SWITCH`보다 **느슨하게는 못 함** |

- **명령 한계와 물리 한계.** 명령 한계는 ctl.c가 요청하는 닫힘(`hold ≤ max_ms`)이고, 물리 한계는 핀이 실제로 닫혀 있을 수 있는 시간입니다. 닫을 때마다 핀을 올리기 **전에** 가드 펄스 차단(TIM6)을 `hold + 2 ms`로 걸어, 메인 루프가 늦거나 멈춰도 ISR이 그 시각에 엽니다. 그래서 물리 1회 최대는 `max_ms + 2 ms`(+ TIM6 10 µs 틱 올림과 ISR 진입, 펌웨어는 20 µs로 셈)이고, `HALL`이면 22 ms, `SWITCH`면 500 ms(최대 ON 가드와 같음)입니다. 가드가 연 닫힘은 트립이므로 `ERR;cmd=GUARD` 뒤 `ERR;cmd=FAILSAFE;reason=guard`와 `STOPPED`로 멈춥니다(수동 `CLOSE`/`PULSE`도: 해제 시각이 같이 지났거나 `OPEN`/`STOP`이 먼저 처리돼도 트립을 놓치지 않음).
- **1회 최대**: 넘는 명령은 거부합니다(`PULSE` → `reason=hold_ms;max_ms=`, `CLICKRUN` → `reason=hold`, STIM의 `hold_max` 포함). `CLOSE`는 `PULSE <max_ms>`와 같아 그 시각에 스스로 열립니다(무기한 닫힘 없음). 실행 중 회차의 유지 시간도 `max_ms`로 자릅니다.
- **이동 듀티**: 닫힘 크레딧(부호 있는 정수)이 경과 시간 × duty로 차고, 각 닫힘의 **실제 물리 닫힘 시간**(닫은 시각부터 연 시각 또는 가드 차단 시각 중 이른 쪽까지)만큼 빠집니다. 0에서 멈추지 않아, 늦게 열린 닫힘의 초과분도 빚으로 남아 다음 닫힘이 그만큼 늦어집니다. 닫힘은 크레딧이 그 닫힘의 **최악 물리 시간**(hold + 2 ms + 20 µs)을 덮을 때만 시작하고, 크레딧은 최대 1회분의 최악값까지만 쌓입니다. 그래서 어떤 구간 W에서도 물리적으로 닫힌 시간 ≤ (`max_ms` + 2 ms + 20 µs) + duty × W입니다(늦은 폴링 포함, `test_ctl closer`의 `duty_bound`가 모든 구간 쌍을 폴링 여유 없이 검사). 0.11.5 첫 판은 크레딧을 0에서 멈추고 명령 hold만 덮으면 받아, `HALL`에서 12 ms마다 `PULSE 1`을 받고 2 ms 뒤에 열면 100회가 모두 받아져 1200 ms에 200 ms(경계 140 ms) 닫혔습니다. 수동 명령은 크레딧이 모자라면 `ERR;cmd=CLOSE|PULSE;reason=duty;wait_ms=<n>`, `CLICKRUN`은 시작 때 고정 패턴의 hold/interval, RAND 범위의 평균((hold_min + hold_max)/(iv_min + iv_max)), AB/ABX는 둘 다를 검사해 넘으면 `reason=duty`, 실행 중에는 무작위 hold가 몰려 크레딧이 모자란 회차만 그만큼 늦춥니다(`STATE closer_waits`).
- **바꿀 수 없는 것**: `SWITCH`보다 긴 닫힘이나 높은 듀티를 여는 명령은 없습니다. 지연 측정에는 수–수십 ms면 충분하고(키보드는 스캔 몇 번), 500 ms 가드가 어차피 그 위를 막습니다. 이 한계는 **시간 한계일 뿐**이며 TMUX1101이나 R76에 흐르는 전류를 허용 범위로 만들지 않습니다(TMUX1101의 300 mA Ipeak는 주기 1 ms 이하·듀티 10 % 이하에서만 적용, 4.4.7).
- 프로필은 전원/리셋 때 `SWITCH`로 돌아갑니다. 홀 센서를 단 채 보드가 리셋되면(`STATE reset=`) `CLOSERLIM HALL`을 다시 보냅니다. 실행 중이나 닫혀 있는 동안에는 바꿀 수 없습니다(`reason=busy`). 실행 중에는 수동 `CLOSE`/`PULSE`/`OPEN`도 `busy`입니다(멈추려면 `STOP`).

**페일세이프 정지 (0.11.5, `src/ctl.c`, `src/main.c`).** 보드가 스스로 `STOP`과 같은 일(모든 출력 끔, 클로저 열기, 실행 종료, STIM 해제)을 하고 `ERR;cmd=FAILSAFE;reason=<이유>`와 `STOPPED`를 그 순서로 보냅니다(보낼 수 있을 때까지 재시도, 그동안 다른 줄 실행 안 함). 두 페이지 모두 예상하지 않은 `STOPPED`를 측정 종료로 처리합니다.

| 이유 | 조건 |
|---|---|
| `heartbeat` | 실행 중이거나 클로저가 닫혀 있는데 호스트에서 **아무 바이트도** `hb_ms`(기본 10 s, `HEARTBEAT 2000..60000`) 동안 오지 않음. `web/benchmark`는 `STATUS`를 2 s마다, 레거시 페이지는 1 s마다 보냄. 터미널로 직접 돌릴 때는 10 s 안에 무엇이든(빈 줄도) 보내야 함 |
| `usb` | CONTROL CDC가 configured 상태를 벗어남(케이블·허브 분리, 호스트 서스펜드, USB 리셋) |
| `port` | 호스트가 DTR을 내림(포트 닫힘). DTR을 한 번도 올리지 않는 호스트에는 영향 없음(1 → 0 변화만 봄). 하강 엣지는 USB 인터럽트(`usbd_cdc_if.c`)에서 래치하므로, 메인 루프 한 바퀴가 CDC 대기로 막힌 사이에 닫았다 다시 열어도 놓치지 않음 |
| `dut` | 실행 중에 configured였던 DUT가 사라짐(처음부터 DUT 없이 시작한 실행은 플래그 3으로 계속) |
| `guard` | 실행 중이거나 수동 닫힘 중 하드웨어 가드 트립(`ERR;cmd=GUARD` 뒤). 가드가 연 수동 닫힘은 그 뒤 해제 시각, `OPEN`, `STOP` 중 무엇이 먼저 처리되든 보고(닫힘이 끝날 때 트립 수를 비교). `EMOUT`만 켜 둔 채 500 ms 가드로 꺼지는 것은 정상이라 해당 없음 |

- `usb`/`port`는 큐에 남은 줄과 반쯤 받은 줄도 버립니다(호스트가 없으니 아무것도 실행되면 안 됨). 아무것도 동작하지 않을 때 연결이 끊기면 줄 없이 출력만 끕니다(예: `EMOUT`).
- **한 바퀴 안의 닫힘/다시 열림.** 메인 루프는 한 바퀴에 한 번 DTR과 USB 상태를 읽으므로(`ctl_link`), CDC 대기로 막힌 바퀴 안에서 DTR이 내려갔다 다시 올라가면 두 번 다 1로 읽힙니다. 그래서 DTR 하강(`SET_CONTROL_LINE_STATE`)과 CDC 해제(USB 리셋, 분리, 재구성)는 그 순간 USB 인터럽트에서 명령 큐에 래치합니다(`cmdq_port_closed`): 그때까지 받은 줄, 반쯤 받은 줄, 그 전의 `STOP`이 그 자리에서 잘립니다. 메인 루프는 다음 줄을 꺼내는 같은 임계 구역에서 그 래치를 먼저 소비해(`CMDQ_CLOSED`) 실행 중인 것을 멈추고(`ERR;cmd=FAILSAFE;reason=port|usb`, `STOPPED`) 그 뒤에야 다시 열린 세션의 줄을 실행합니다.
- **IWDG(독립 워치독, `include/iwdg.h`)**: LSI 32 kHz/32, 재장전 1000 → 952–1076 ms(LSI 29.76–33.6 kHz). 메인 루프 한 바퀴는 평소 µs, 최악도 CDC 대기 예산 20 ms + RNG seed 3 ms 정도라 10배 넘게 여유가 있습니다(정적 검사). 루프가 멈추거나 폴트 핸들러가 출력을 끈 뒤 멈추면 약 1 s 뒤 리셋되고 `STATE reset=iwdg`가 남습니다. 디버거로 코어를 멈추면 IWDG도 멈춥니다(DBGMCU).
- **부팅**: `Reset_Handler`(프레임워크 `startup_stm32h743xx.S`)는 SP를 잡은 뒤 `ExitRun0Mode`, `SystemInit`, `.data` 복사, `.bss` 초기화, 생성자, `main` 순으로 부릅니다. 링크에서 그 첫 호출을 감싸(`platformio.ini`의 `-Wl,--wrap=ExitRun0Mode`, `main.c`의 `__wrap_ExitRun0Mode`), 전원 설정·`SystemInit`·C 런타임 초기화 **전에** CTRL, SOL_IN, EM IN1/IN2, MARKER를 레지스터 쓰기만으로(`.data`/`.bss`/HAL 없이) low 출력으로 만듭니다. 전원이 준비되기 전(PWR_CSR1.ACTVOSRDY 전, Run* 모드)에는 RAM을 쓰면 안 되므로(RM0433 6.4.1) 이 래퍼는 빌드 종류와 상관없이 같은 naked 어셈블리입니다: push·스택·RAM 접근이 없고 r0–r2로 RCC/GPIO 레지스터만 읽고 쓰며, LR을 건드리지 않고 진짜 `ExitRun0Mode`로 `b`(꼬리 분기)합니다. 진짜 `ExitRun0Mode`(CMSIS, `platformio.ini`의 `-DUSE_PWR_LDO_SUPPLY`)가 LDO를 켜고 ACTVOSRDY를 기다린 뒤 같은 LR로 `Reset_Handler`에 돌아가고, 그다음에야 `SystemInit`과 `.data`/`.bss` 초기화가 RAM을 씁니다(release와 `pio debug` ELF 둘 다 디스어셈블로 확인: `Reset_Handler`의 첫 `bl`이 `__wrap_ExitRun0Mode`, 래퍼에 push/스택 접근 없음, `ExitRun0Mode`는 PWR_CR3.LDOEN 설정 → ACTVOSRDY 대기 → `bx lr`). `clock_config`의 `HAL_PWREx_ConfigSupply(PWR_LDO_SUPPLY)`는 같은 설정으로 잠긴 것을 보고 HAL_OK를 돌려줍니다. `gpio_init`이 다시 하고 `guard_init`이 PE9/11/13을 TIM1에 넘깁니다.
  - **리셋부터 그 시점까지는 하드웨어 풀다운에만 의존합니다.** NRST가 잡혀 있는 동안과 리셋 해제 후 수십 명령(64 MHz HSI, 수 µs) 동안 핀은 리셋 상태(아날로그, Hi-Z)라 MCU가 구동하지 않습니다: CTRL1(PE8) 100k 풀다운(TMUX1101 SEL / 포토MOS LED 꺼짐 = 클로저 열림), SOL_IN(PE13) 100k + 게이트 100k(솔레노이드 MOSFET 꺼짐), EM IN1/IN2(PE9/PE11) DRV8871 내부 풀다운(코스트), MARKER(PD8)는 J3 프로브 입력뿐(부하 없음). 이 풀다운을 빼거나 바꾸면 리셋 구간에 출력이 떠 있을 수 있습니다.
- **인자 파싱**: `SOLRUN`/`EMRUN`/`CLICKRUN`/`PULSE`/`CLOSERLIM`/`HEARTBEAT`의 숫자는 10진 숫자만(부호, 공백, 접미사, 0x, 11자리 이상 거부). 0.11.4의 `atol`은 `100abc`를 100으로 받았고 20자리 입력에서 정의되지 않은 동작이었습니다. `SOLRUN`도 네 번째 인자를 거부합니다. `EMOUT`은 토큰 하나(`FWD`/`REV`/`OFF`)만 받습니다(`EMOUT FWD x`는 0.11.5 첫 판에서 브리지를 켰음, 이제 `reason=args`이고 무장하지 않음). `test_ctl fuzz`가 부호, 2^32, 2^64, 20자리, 16진, 접미사를 섞은 2만 줄로 검사합니다(ASan/UBSan).
- 솔레노이드 쪽 한계(498 ms 명령, 500 ms 하드웨어 차단, 1 ms 최소 오프)는 그대로입니다.

호스트 테스트는 다섯 개입니다(CI `h743-host-test`, ASan/UBSan, `make -C firmware/h743/test`). DUT 호스트 캡처용 `test_usbh`, `test_hidparse`, `test_match`와 `test_ctl`의 `dut`, `drain` 그룹은 4.3.5에 정리했습니다.

`test/test_ctl.c`는 `ctl.c` + `cmdq.c`를 가드 모델과 함께 링크합니다(`port_guard_pulse`가 차단 시점을, 출력이 모두 꺼진 상태에서 켜지면 최대 ON 시점을 잡고, 그 시각에 모든 출력을 끔).

- `astra`: 리뷰 사례 `SOLRUN 10 9 1`, 첫 펄스 12 ms. 20 ms에 `DONE`이 나가지 않고, 21 ms에 꺼지고, 그 뒤 `DONE`, 120 ms에도 꺼져 있음. 첫 폴링 지연 0–30 ms 전부. 가드 모델 끔/켬 모두.
- `sweep`: 무작위 interval/duration/count, 폴링 간격 지터(50 µs–30 ms, 드물게 최대 700 ms 정지), 무작위 `STOP` 시점, 실행 중 재시작, `EMOUT`을 섞은 6000회와 펄스 간격만 보는 2000회. `DONE`/`STOPPED` 순간 출력 꺼짐, 매 폴링 뒤 켜진 펄스의 경과 시간 < duration(ctl.c 단독), 펄스 간 꺼짐 ≥ interval − duration, 가드 켬에서는 폴링과 상관없이 SOL/MARKER ≤ duration + 2 ms, 모든 출력 ≤ 500 ms, 끝난 뒤 100 ms 동안 꺼짐 유지.
- `guard`: 메인 루프가 멈춘 상태에서 펄스 차단, `EMOUT` 500 ms 차단, 펄스 차단이 무장되지 않아도 최대 ON 500 ms, 켜진 EM이 최대 ON을 다시 무장하지 않음, `duration` 상한.
- `closer`(0.11.5): `PULSE` 인자(0, 499, 5000, 부호, 접미사, 2^32, 20자리, 0x), `PULSE 498`/`CLOSE`가 498 ms에 열림, 다음 `CLOSE`가 `reason=duty;wait_ms≈498`로 거부되고 그만큼 기다리면 받아짐, `SWITCH`/`HALL` 각각 무작위 수동 닫힘 300회 × 40에서 1회 최대와 `duty_bound`(가짜 가드가 클로저도 차단하는 물리 닫힘 기록에서, 모든 닫힘 구간 쌍의 닫힌 시간 ≤ max + 2 ms + 20 µs + duty × 구간, 폴링 여유 없음), 리뷰 사례(`HALL`, 12 ms마다 `PULSE 1`, 해제를 1.5–2.9 ms 늦게 처리: 일부가 `reason=duty`로 거부되고 경계 유지), 1.9 ms마다만 폴링하는 `HALL`/`SWITCH` `CLICKRUN`의 경계, 최악값 승인(크레딧 약 20.2 ms에서 `PULSE 20` 거부, 알려 준 `wait_ms` 뒤 받아짐), `CLICKRUN` 한계(499 → hold, 51 % → duty, 정확히 50 %/10 %는 통과하고 경계 유지), STIM RAND의 hold_max/평균 듀티 거부, 한 회차 듀티가 높은 무작위 hold에서도 경계 유지, `CLOSERLIM` 인자/사용자 값/busy, 실행 중 수동 클로저 busy, 닫힘 중 STOP, 한 묶음 `PULSE … CLICKRUN … STOP`에서 아무것도 실행 안 됨, 래치 중 모든 구동 명령 `reason=guard`.
- `failsafe`(0.11.5): 하트비트(10 s 직전에는 계속, 직후 정지, `HEARTBEAT 3000`과 빈 줄 하나로 연장, 인자, 호스트가 살아 있으면 30 s 실행 끝까지, 유휴는 아무 일 없음), `usb`/`port` 끊김(큐의 줄과 반쯤 받은 줄은 버리고, 다시 연결되면 첫 줄은 실행), 유휴 끊김은 줄 없이 EM 끔, `STOPPED` 전송 실패 재시도에서도 ERR → STOPPED 순서, DUT 분리(처음부터 없으면 계속), 실행 중 가드 트립 → 정지 후 다시 구동 안 함, `EMOUT` 혼자 500 ms 가드는 페일세이프 아님. 수동 닫힘이 가드로 끝난 경우(`CLOSE`, `HALL` `PULSE 20`, 멈춘 뒤 해제·`OPEN`·`STOP`이 먼저 처리돼도) `FAILSAFE guard` + `STOPPED`가 한 번, 제때 끝난 닫힘은 아무 일 없음. `EMOUT` 뒤 잡음 토큰 거부. 한 바퀴 안의 포트 닫힘/다시 열림(레벨은 두 번 다 1): 실행이 `port`로 멈추고, 닫히기 전의 줄·반쯤 받은 줄은 실행되지 않으며 다시 열린 세션의 `STATUS`는 `STOPPED` 뒤에 답함. 명령 단계 안 인터럽트가 들어올 수 있는 모든 지점과 임계 구역에서도 같음, 유휴 중이면 줄 없이 EM 끔, USB 리셋은 `usb`, 닫기 전의 `STOP`은 페일세이프 `STOPPED` 하나로, 다시 연 뒤의 `STOP`은 따로 답함.
- `fuzz`(0.11.5): `CLOSE`/`OPEN`/`PULSE`/`CLICKRUN`/`SOLRUN`/`EMRUN`/`STIM`/`CLOSERLIM`/`HEARTBEAT`/`EMOUT`/`STOP` 줄에 적대적 숫자를 섞은 약 2만 줄 + `HALL` 세션 60개. 받아들인 `RUN`은 모두 한계 안, 닫힘 ≤ 활성 최대, `HALL` 듀티 경계, STOP 뒤 모두 꺼짐, ASan/UBSan 경고 없음.
- `iwdg`: 워치독 창(952–1076 ms)과 한 바퀴 예산(50 ms) 출력. 크기 조건은 `include/iwdg.h`의 정적 검사.
- 수정을 되돌리면 실패합니다(로컬 확인): 듀티 대기를 빼면 `closer`, `fuzz`에서, 하트비트를 빼면 `failsafe`에서, DUT 정지를 빼면 `failsafe`에서, `CLICKRUN` hold 상한을 빼면 `closer`에서 실패합니다. 크레딧을 0에서 멈추고 명령 hold로 승인하면(8279969) `closer`의 늦은 해제 사례에서, 닫힘 종료 때의 트립 기록을 빼면 `failsafe`와 `test_guard closer`에서, `EMOUT` 토큰 검사를 빼면 `failsafe`에서, 포트 닫힘 래치를 빼면 `failsafe`에서 실패합니다.
- 수정을 되돌리면 실패합니다: e36575b의 `ctl.c`는 `astra`, `sweep`(`DONE` 때 출력 켜짐)에서, 펄스 차단 무장을 뺀 `ctl.c`는 `sweep`, `guard`에서, 차단 시점을 늦출 수 있게 한 가드 모델(`-DFAKE_GUARD_EXTENDS`)은 `sweep`에서, 최대 ON을 뺀 모델(`-DFAKE_NO_MAXON`)은 `guard`에서 실패합니다.

`test/test_guard.c`는 **실제 `guard.c`** 를 `ctl.c`, `cmdq.c`와 함께 가짜 STM32H7 레지스터(`test/fake/stm32h7xx_hal.h`) 위에 그대로 링크합니다. 시뮬레이터가 TIM1/TIM6/TIM7을 200 MHz 커널 클럭과 프리스케일러로 돌리고(업카운트, CNT = ARR에서 갱신, OPM이면 CEN 해제, UIF), CCMR/CCER/BDTR/CNT/CCR로 TIM1 출력을, BSRR/ODR로 GPIO를, MODER/AFR로 핀이 어느 쪽인지(입력·아날로그면 풀다운 0)를 계산해 IDR에 넣습니다. 가드 인터럽트는 NVIC 규칙대로만 실행됩니다(PRIMASK 해제, BASEPRI보다 높은 우선순위, 실행 중인 캡처 인터럽트보다 높거나 테일 체이닝에서 이길 때). 우선순위는 `guard_init`이 실제로 설정한 값과 `IRQ_PRIO_CAPTURE`입니다. 또 코드 안에서도 시간이 흐릅니다: 지정한 k번째 훅(`__disable_irq`, `__DSB`, `__ISB`, `port_irq_save`)에서 다음 타이머 만료까지 건너뛰므로, 만료가 가드·명령 경로의 모든 지점(마스크된 곳 포함)에 떨어집니다. 모든 그룹에서 검사: 어떤 핀(그리고 EM 코일 = IN1 또는 IN2)도 500 ms를 넘지 않음, 대기 중인 UIF를 그 ISR 밖에서 지우지 않음, 래치가 선 동안 핀이 high가 아님.

- `hw`: 가드 ISR이 전혀 실행되지 않고 메인 루프도 멈춘 상태에서 TIM1만으로 IN1이 500 ms, SOL_IN이 152 ms(150 + 2)에 꺼짐.
- `masked`: 리뷰 사례. `EMOUT FWD` 뒤 500 ms 직전(0–100 µs 앞)에 `EMOUT FWD`를 다시 보내고, 그 명령 경로의 모든 훅에 만료를 넣음(첫 타이머만 / 1 ms 안의 모든 타이머), 76가지. 그 뒤 20 ms마다 `EMOUT FWD`를 계속 보냄. IN1은 500 ms에 꺼지고, 트립이 보고되고, 실제로 low 구간이 생김.
- `repeat`: 만료 전 반복 `EMOUT FWD`(100–499 ms)는 아무것도 늘리지 않음, 래치가 풀린 뒤에는 다시 구동됨, FWD → REV에서 코일 연속 ON ≤ 500 ms.
- `solrun`: 정상 실행 12회와 최대 폭 498 ms 2회에서 트립 없음, 폭 정확.
- `closer`(0.11.5): 클로저 핀(PE8)을 다른 핀과 같이 추적(공통 검사에 포함). `CLOSE` 뒤 메인 루프가 멈추면 500 ms에 열리고 트립이 래치·보고됨, `HALL`의 `PULSE 20`은 루프가 멈춰도 22 ms에 열림, 루프가 살아 있으면 정확히 20 ms이고 트립 없음, `CLICKRUN 100 40 10`은 10회 정확·트립 없음, 닫힘 중 300 ms 정지 → 가드가 열고 `ERR;cmd=FAILSAFE;reason=guard` + `STOPPED`, 다시 닫히지 않음. 멈췄던 수동 `CLOSE`/`PULSE 20`도 루프가 돌아오면(해제 시각이 함께 지났어도) `FAILSAFE guard` + `STOPPED`가 한 번.
- `load`: TIM2 캡처 인터럽트가 3초 동안 연달아 들어와도 MARKER가 500 ms에 꺼짐(ISR 지연 0), 가드 ISR이 없어도 IN1은 TIM1이 끔. 우선순위 표 검사, 가드 수준에 다른 IRQ를 넣으면 `reason=prio` 보고.
- `mask`: `port_irq_save` 구간을 80 ms 잡고 있어도 MARKER가 500 ms에 꺼짐.
- `latch`: 트립을 보고하기 전(CDC 실패)이나 패드가 high로 읽히는 동안에는 래치가 풀리지 않고 구동이 거부됨, 둘 다 해소되면 풀림.
- `fuzz`: `EMOUT`/`SOLRUN`/`STOP`/MARKER, 메인 루프 정지(최대 700 ms), 캡처 폭주, 긴 BASEPRI 구간, 무작위 훅의 만료를 섞은 300회. 위 공통 검사 + SOL_IN ≤ duration + 2 ms + 1틱.
- 되돌리면 실패합니다(로컬에서 확인): 5526714 전체(옛 `guard.c` + PRIMASK 임계 구역)는 `masked`(IN1 1000 ms), `load`(IN1 3100 ms), `mask`(MARKER 560 ms)에서; 옛 `guard.c`만은 `masked`(대기 UIF 지움)에서; `restart()`가 UIF를 지우고 대기 중 만료를 무시하게 하면 `masked`, `fuzz`에서; 래치를 빼면 `masked`, `latch`, `fuzz`에서; 합류할 때 TIM1을 다시 시작하고 TIM6/TIM7을 다시 무장하게 하면 `repeat`(코일 800 ms), `fuzz`에서; `-DIRQ_PRIO_CAPTURE=0`이면 `load`(MARKER 3000 ms)에서; `irq_mask_save`를 PRIMASK로 바꾸면 `mask`(MARKER 560 ms)에서 실패합니다.

#### 4.1.1 실보드에서 확인할 것 (벤치)

시뮬레이터는 레지스터 의미를 데이터시트대로 옮긴 것이라, 다음은 실제 보드에서 로직 분석기(PE9, PE11, PE13, PD8, SOL_SENSE)로 확인해야 합니다.

1. **리셋·부팅 중 핀 레벨.** 리셋부터 `gpio_init`까지 PE9/PE11/PE13/PD8은 아날로그(Hi-Z)이고 보드 풀다운(SOL_IN 100 kΩ, DRV8871 IN1/IN2 내부 풀다운)만으로 low여야 합니다. 전원 투입, NRST, SWD 리셋, 부트로더 진입에서 각각 글리치가 없는지, 그리고 `guard_init`에서 GPIO → TIM1 AF로 넘길 때 글리치가 없는지.
2. **TIM1 차단 시각.** `EMOUT FWD`만 보내고 아무것도 안 할 때 IN1 high 폭이 500 ms(−10 µs 이내)인지, `SOLRUN` 펄스를 켠 직후 디버거로 코어를 멈췄을 때 SOL_IN이 `duration + 2 ms`에 꺼지는지(DBGMCU에서 TIM1 정지 비트를 켜지 않아야 함).
3. **캡처 부하에서의 차단 지연.** SENSE1/MOTION에 신호 발생기로 고주파 에지(예: 각 500 kHz)를 넣은 채 `CLOSE`(MARKER) 500 ms 차단과 `EMOUT` 차단을 재서, MARKER 차단 지연(가드 ISR 진입 지연)이 수 µs 이내이고 TIM1 핀은 지연이 없는지.
4. **PRIMASK 구간 길이.** 위 부하와 `SOLRUN`/`EMOUT` 반복 중에 `STATUS`의 `guard_crit_cyc`가 400 MHz 기준 수 µs(예: 2000 사이클 = 5 µs) 이하인지.
5. **켜짐 지연.** SOL_IN 명령(`SOL;on=1` 시각)에서 핀 상승까지가 GPIO 때와 같은 수준(1 µs 미만)인지. 측정값은 SOL_SENSE 에지 기준이라 결과에는 영향이 없어야 합니다.
6. **래치 동작.** 500 ms를 넘긴 `EMOUT` 뒤 `ERR;cmd=GUARD;reason=max_on`이 오고, 그 전까지 다음 `EMOUT`이 핀을 올리지 않는지.

0.11.5 구동 안전(클로저 한계, 페일세이프). 로직 분석기에 PE8(CTRL)과 J7 A 노드(스코프 포트 J17 1-2 → J8)를 더합니다. DUT 없이 J7에 1 kΩ 풀업(3.3 V)만 달아 시작하고, 실제 마우스로 반복합니다.

7. **클로저 1회 최대.** `PULSE 498` → CTRL high 폭 498 ms(±0.1 ms), `PULSE 499` → `ERR;cmd=PULSE;reason=hold_ms;max_ms=498`이고 핀 변화 없음. `CLOSE` → 498 ms에 스스로 열리고 `ACT;on=0`. 디버거로 `CLOSE` 직후 코어를 멈춰도(IWDG는 DBGMCU로 정지) 클로저가 500 ms 안에 열리는지는 **보장되지 않습니다**(ISR 차단이라 코어가 멈추면 함께 멈춤): 대신 메인 루프만 막는 디버그 빌드나 `PULSE` 중 긴 `RPTLOG` 부하로, 펄스 차단(hold + 2 ms) 이후 CTRL이 low이고 `ERR;cmd=GUARD;reason=pulse`가 오는지 봅니다.
8. **듀티.** `CLOSE` 직후 다시 `CLOSE` → `ERR;cmd=CLOSE;reason=duty;wait_ms=≈498`, 그만큼 기다리면 받아짐. `CLICKRUN 100 50 100` 동안 CTRL의 평균 듀티가 50 % 이하, `CLICKRUN 100 51 1` → `reason=duty`. `CLOSERLIM HALL` 뒤 `CLICKRUN 200 20 100`이 20.0 ms 폭, 200 ms 주기로 끝나고 `STATE`가 `closer_lim=hall;closer_max_ms=20;closer_duty_pct=10`인지, 리셋 뒤 `closer_lim=switch`로 돌아오는지.
9. **홀 직결 실측(4.4.7).** 4.4.7의 전기적 방법 공통 조건 (L), (c)를 만족하고, 직결 조건 (a)–(b)를 만족하거나 I_lim으로 고른 외부 직렬 저항을 단 센서에서만. 먼저 J7에 센서 대신 1 kΩ을 레일에 달아 `PULSE 20` 폭이 20.0 ms이고 루프를 막아도 22 ms 안에 열리는지 봅니다. 그다음 센서 출력을 `HALL`로 끌 때 R76 양단 전압(= 전류 × 18 Ω)과 A 노드 계단을 스코프로 보고, 전류가 I_lim 이하(센서의 보장 부하, TMUX1101 연속 60 mA @ Tj 125 °C, R76 62.5 mW 중 가장 낮은 값)인지, 20 ms 닫힘 뒤 센서 출력이 원래 값으로 돌아오는지.
10. **하트비트.** 터미널에서 `CLICKCH b1 gnd act`, `CLICKRUN 1000 100 1000` 후 아무것도 보내지 않으면 10 s(±0.1 s) 뒤 `ERR;cmd=FAILSAFE;reason=heartbeat`, `STOPPED`, CTRL low. 5 s마다 빈 줄을 보내면 계속되는지. 웹 페이지로 3분 이상 실행해도 멈추지 않는지(`STATUS` 2 s 주기).
11. **USB/포트.** (0) 터미널에서 실행을 시작하고 DTR을 수 ms만 내렸다 올리는 스크립트(예: pyserial `dtr=False; dtr=True`)로 `reason=port`가 오는지(한 바퀴 안의 닫힘). 실행 중 (a) 웹 페이지 탭 닫기 또는 `연결 끊기` 없이 브라우저 종료 → `reason=port`(DTR 하강, Windows usbser와 Linux cdc-acm 모두), (b) CONTROL 케이블을 자가 전원 허브에서 뽑기 또는 PC 절전 → `reason=usb`, 둘 다 CTRL/SOL_IN이 수 ms 안에 low. 다시 연결하면 `ERR;cmd=FAILSAFE`와 `STOPPED`가 먼저 오고 페이지가 정상 연결되는지. DTR을 올리지 않는 터미널에서도 명령이 동작하는지.
12. **DUT 분리.** `SOLRUN 300 150 1000` 중 DUT를 뽑으면 `reason=dut`로 멈추고 솔레노이드가 더 구동하지 않는지. DUT 없이 시작한 실행은 계속(플래그 3)인지.
13. **IWDG와 폴트.** 정상 부하(16/24 kHz DUT + `RPTLOG ON` + 클릭 실행) 1시간 동안 `STATE reset`이 바뀌지 않고 리셋이 없는지. 디버거로 `HardFault_Handler`에 강제로 들어가게 했을 때(예: 잘못된 주소 읽기를 넣은 디버그 빌드) 모든 출력이 즉시 low, 약 1 s 뒤 리셋, `STATE reset=iwdg`인지. NRST 버튼 → `reset=pin`, 전원 투입 → `reset=por`.
14. **부팅 핀.** 전원 투입과 NRST에서 PE8/PE9/PE11/PE13/PD8이 리셋부터 `main` 첫 명령까지 low(풀다운)이고, 그 뒤 low 출력으로 바뀔 때 글리치가 없는지(1의 확장, PE8 포함).

USB VID/PID는 pid.codes VID(0x1209)에 임시 PID 0x0001/0x0002를 썼습니다. 배포 전에 정식 PID를 받아야 합니다.

### 4.2 웹 (`web/benchmark`)

**지금은 v0.9/v1.0 보드 전용 페이지 `web/benchmark`를 씁니다.** 사용법, 안전 제한(솔레노이드 구동·누름 유지 498 ms), 가상 보드, 테스트는 [루트 README의 웹 페이지 사용법](../README.md#웹-페이지-사용법-webbenchmark)을 보세요. 아래는 그 전에 기존 페이지에 붙였던 H743 어댑터 설명이며, 그 페이지는 동작을 바꾸지 않고 `web/benchmark-legacy`로 옮겼습니다.

(레거시) 기존 페이지에 H743 어댑터만 추가했습니다.
- VID 0x1209 / PID 0x0001 포트를 고르면 `h743` 프로토콜로 연결합니다. HS 포트는 부팅 때부터 DUT 호스트라 따로 보낼 모드 명령이 없습니다(`STATE`의 `dut=off`면 "DUT 호스트가 꺼져 있습니다 (보드를 다시 시작하세요).").
- 'BOARD-HOST CAPTURE · DUT' 패널이 DUT의 VID/PID, 속도(High/Full/Low), bInterval과 그에 따른 폴링 주기, 보드가 잰 리포트 간격(`DUTRATE`의 평균, 최소–최대), 인터페이스 목록, 리포트 손실 수를 보여 줍니다. 결과 제목 아래 연결 기기 줄에도 `DUT VID:PID · 속도 · bInterval`이 나옵니다. 기존 'USB POLLING' 패널은 bInterval로 정한 값과 `DUTRATE`로 잰 값을 씁니다.
- 측정 종류: 센서(`SOLRUN`), 클릭/키(`CLICKCH` + `CLICKRUN`). 클릭/키는 설정 한 줄에서 타깃(L/R/M/BACK/FWD = 버튼 1–5, 또는 키 usage, `0x2C`처럼 16진도 가능), 배선(GND 공통 / VCC 공통 / 매트릭스), 온셋(SENSE 노드 / 명령 시각)을 고르고, interval, duration(hold), count, DUT 폴링 방식(`DUTPOLL`)을 정합니다. 페이지는 `CLICKCH`를 보내고 보드의 `CLICKCH;` 응답을 기다린 뒤 `CLICKRUN`을 보냅니다. `ERR;cmd=CLICKCH`가 오면 실행하지 않습니다.
- '웹에서 측정 시작' 버튼이 고른 명령(센서 기본값 `SOLRUN 300 150 110`)을 보내고 다시 누르면 `STOP`을 보냅니다. 페이지는 펌웨어의 `STOPPED`를 받은 뒤에만 대기 상태로 돌아갑니다. 2초 안에 응답이 없으면 오류 상태("STOP 확인 없음")를 띄우고 중지 버튼을 그대로 두어 다시 보낼 수 있게 합니다.
- `RES` 줄을 샘플로 넣으므로 기존 통계, 차트, 표가 그대로 동작합니다. 클릭/키 실행의 `edge=press|release`는 기존 PRESS/RELEASE 패널로 나뉩니다. 플래그가 0이 아닌 행(4.3.4)은 지연값이 없으므로 평균, 표준편차, 중앙값, MAD, 유효 폴링레이트와 차트에서 빼고, 표에는 `FLAG n`으로 표시하며, CSV에는 플래그와 함께 남깁니다.
- DUT 패널의 `REPORT LOST · RESYNC` 칸이 `STATE`의 `dut_lost`(잃었을 수 있는 리포트, 플래그 4의 원인)와 `dut_resync`(요청 없이 온 DATA 패킷, DATA 없는 완료: 손실은 아니지만 계속 늘면 USB 경로 점검, 4.3.3)를 보여 줍니다.
- CSV 내보내기는 위 3.6의 형식과 파일 이름으로 씁니다(`b` = `board-host`). 센서 실행은 `m` = `mouse-move-latch` 파일 하나, 클릭/키 실행은 edge마다 파일 하나씩(`m` = `mouse-click-latch-press` / `-release`, `key-latch-press` / `-release`, 타깃이 버튼이면 click, 키면 key)이며 `duration`은 클로저를 잡고 있는 시간, `count`는 회수입니다. 본문 `index,latency,flag`의 index는 회차입니다. 유효 폴링레이트 식은 바꾸지 않았습니다(3.7의 주의 그대로).

PC 쪽 네이티브 코드는 없습니다. 선택적으로 웹 페이지가 `event.timeStamp`로 브라우저 이벤트 시각을 함께 기록해 참고값을 보여 줄 수는 있지만, 결과값은 항상 보드 타임스탬프입니다.

### 4.3 DUT 호스트 캡처 (`board-host`)

`src/usbh.c`(USB 호스트), `src/hidparse.c`(디스크립터), `src/match.c`(온셋-리포트 짝짓기), `src/ctl.c`(측정 실행). 부팅 때 `usb_init`이 USB3300을 리셋하고 HAL HCD로 호스트를 시작합니다(VBUS = PHY CPEN → TPS2051C). v0.9에서는 USB3300이 DUT USB-A에 직결되어 HS 코어는 호스트 전용입니다(v0.8의 `HSMODE`와 HS HID 장치 모드는 뺌).

#### 4.3.1 열거 범위

- 보드 USB-A에 **직접** 꽂힌 장치 하나. **허브는 범위 밖**입니다(장치 디스크립터의 클래스가 허브면 `DUT;state=error;reason=hub`). 허브 안의 장치, 허브를 내장한 키보드도 마찬가지입니다.
- 속도: High speed(480M, 8 kHz 마우스), Full speed(12M, 1 kHz 장치), Low speed(1.5M). 속도는 포트 리셋 뒤 코어가 판정합니다(USB3300이 HS chirp 처리).
- 절차(0.11.4 기본 `ENUM WIN`, Windows 10/11과 같은 순서, 출처와 확실도는 [`firmware/h743/ENUMERATION.md`](../firmware/h743/ENUMERATION.md)): 연결 디바운스 100 ms + 0–15 ms → 포트 리셋 50 ms(메인 루프를 막지 않는 상태 기계) → 장치 디스크립터 **64바이트** → LS/FS면 두 번째 포트 리셋 → `SET_ADDRESS 1`(회복 10 ms+) → 장치 디스크립터 18(VID/PID) → 구성 디스크립터 **255**(더 길면 wTotalLength로 다시) → MS OS 문자열 0xEE(처음 보는 VID/PID/rev, bcdUSB > 1.1) → 시리얼 → 언어 ID → BOS(bcdUSB > 2.00) → 제품 문자열 → 20–60 ms → `SET_CONFIGURATION` → HID 인터페이스마다 `SET_IDLE 0`, 리포트 디스크립터(wDescriptorLength + 0x40) 읽기와 해석, LED Output 리포트가 있는 키보드면 잠금 LED 리포트(인터럽트 OUT 또는 `SET_REPORT`). 요청 사이 1–3 ms. 문자열, BOS, 0xEE, `SET_IDLE`, LED는 STALL·오류·시간 초과를 허용하고 넘어갑니다. 필수 단계(장치, 주소, 구성, `SET_CONFIGURATION`) 실패는 포트 리셋부터 3번까지 다시 하고(64바이트 장치 읽기가 첫 8바이트 뒤 오류면 Windows처럼 그대로 진행, 64/255바이트 요청이 접두 없이 실패한 장치는 재시도에서 0.11.3 길이 8 → 18, 9 → wTotalLength), 그래도 안 되면 `DUT;state=error;step=…;reason=…`. 끝나면 `DUTENUM;mode=;reqs=;stalls=;fails=;resets=;enum_ms=` 줄. `ENUM MIN`은 0.11.3 순서(디바운스 200 ms → 장치 8바이트 → `SET_ADDRESS` → 장치 → 구성 9, 전체 → `SET_CONFIGURATION` → `SET_IDLE 0`, 부트 인터페이스면 `SET_PROTOCOL report`, 리포트 디스크립터, 간격 없음)입니다.
- **리포트 프로토콜**을 씁니다(PC와 같음. 8 kHz 등 고속 모드는 대부분 리포트 프로토콜에서만 동작. `WIN`은 PC처럼 `SET_PROTOCOL`을 보내지 않고 리셋 뒤 기본값인 리포트 프로토콜을 그대로 씁니다). 리포트 디스크립터에서 버튼, X/Y, 키를 찾지 못한 부트 인터페이스만 부트 프로토콜과 고정 레이아웃으로 바꿉니다. 장치가 `SET_PROTOCOL boot`를 거부(STALL, 오류, 시간 초과)하면 부트 레이아웃을 쓰지 않습니다. 해석한 리포트 디스크립터에 쓸 것이 있으면 리포트 프로토콜 그대로 그것을 쓰고, 없으면 그 인터페이스를 쓰지 않습니다(`DUTIF;…;proto=none;polled=0;…;err=set_protocol`, 웹 페이지 "사용 불가"). 쓸 수 있는 인터페이스가 하나도 없으면 `DUT;state=error;step=start;reason=no_usable_iface`입니다.
- 알트 세팅 0의 HID 인터페이스 중 인터럽트 IN 엔드포인트가 있는 것을 최대 4개까지, 그중 버튼/X/Y/키가 있는 것을 모두 동시에 폴링합니다(게이밍 마우스와 키보드는 인터페이스가 여러 개이고 키가 NKRO 인터페이스로 나오는 경우가 많음). 버튼과 키 상태는 인터페이스를 합쳐(OR) 판정합니다.
- 리포트 디스크립터 해석(`hidparse.c`): Input 항목만, 리포트 ID별 비트 위치. Button 페이지(버튼 1–32), Generic Desktop X/Y/휠(크기 1–32비트, 12비트 묶음 포함, 논리 최소값이 음수면 부호 있음. X/Y는 Relative 항목만 움직임으로 봅니다. 조이스틱, 태블릿, 디지타이저의 Absolute X/Y는 위치라서 움직임 판정에 쓰지 않습니다), Keyboard 페이지의 비트맵(수식키, NKRO)과 배열(6KRO, ErrorRollOver면 이전 상태 유지). 확장(4바이트) usage, Push/Pop, long item. Consumer와 벤더 페이지는 건너뜁니다. 리포트는 앞 64바이트까지 해석합니다.
- **HS high-bandwidth 인터럽트 IN**(wMaxPacketSize 비트 12..11 = mult 1, 2, 펌웨어 0.11.2): 서비스 주기(bInterval)마다 한 마이크로프레임 안에서 mult+1개 트랜잭션을 씁니다(4.3.2). mult 3(예약값), FS/LS의 mult 비트(예약), `-DUSBH_HB=0` 빌드에서는 한 트랜잭션만 쓰고 `DUTIF`에 `hb=unsupported`로 밝힙니다(조용히 덜 폴링하지 않음).
- 범위 밖: 허브, 등시 전송, 서스펜드/원격 깨우기, 열거 때의 잠금 LED 리포트 한 번(`WIN`) 말고는 Output 리포트.

#### 4.3.2 폴링

- **PC와 같은 주기**(기본, `DUTPOLL BINTERVAL`): HS는 2^(bInterval−1) × 125 µs(bInterval 1 = 8 kHz), FS/LS는 bInterval ms를 2의 거듭제곱으로 내린 값(최대 32 ms, EHCI/xHCI와 같음). `DUTPOLL FRAME`은 매 (마이크로)프레임 폴링합니다(PC보다 빠름, 비교용).
- 다음 IN 요청은 완료나 NAK 직후 **인터럽트 안에서** 냅니다(다음 프레임이 차례면 바로, 아니면 그 한 프레임 전 SOF 인터럽트에서). 메인 루프가 바빠도 폴링이 밀리지 않습니다. 재요청은 HAL 처리기가 끝난 뒤에 하고, 요청의 데이터 PID는 HAL이 요청마다 한 번 바꾸는 토글이 아니라 **코어가 마지막으로 받은 패킷의 PID**(GRXSTSP.DPID: DATA0 다음은 DATA1, DATA1 다음은 DATA0)로 정합니다. 한 요청에 패킷이 0–3개 와도 순서가 맞습니다.
- **High-bandwidth**(HS, mult > 0): 요청 하나 = 서비스 주기 하나 = 한 마이크로프레임 안의 트랜잭션 최대 mult+1개. 채널에 `HCCHAR.MC = mult+1`, `PKTCNT = mult+1`(XFRSIZ = (mult+1) × MPS)을 걸면 코어가 IN 토큰을 연달아 냅니다. MPS를 꽉 채운 패킷 뒤에 트랜잭션이 남았으면 `rx_drain`이 pop하자마자 채널을 다시 켭니다(HAL의 RXFLVL 처리와 같음). 짧은 패킷, NAK, 또는 mult+1개째에서 그 마이크로프레임은 끝납니다(EHCI/xHCI와 같음). **패킷 하나 = 리포트 하나**이고 각자 자기 pop 직후 TIM2로 찍혀 짝짓기, `POLLRATE`, `RPTLOG`에 따로 들어갑니다. 데이터 PID: USB 2.0 5.9.1에서 high-bandwidth **인터럽트** 엔드포인트는 트랜잭션마다 DATA0/DATA1 토글을 그대로 씁니다(DATA2/MDATA는 등시 방식). 코어가 받아들인 DATA2/MDATA 패킷은 리포트로 내고 `STATE`의 `dut_pid_odd`로 셉니다. RX FIFO는 시작할 때 3200바이트(0x320 워드)로 늘려(쓰지 않는 주기 TX FIFO 몫, 합계는 HAL이 쓰던 0x3E0 워드 그대로) 한 마이크로프레임의 1024바이트 × 3이 처리기가 늦어도 들어갑니다.
- **주의(지연 기준)**: high-bandwidth 장치의 트랜잭션은 125 µs 서비스마다 연달아(오래된 리포트부터) 나갑니다. 1024바이트 트랜잭션 하나가 버스에서 약 17.8 µs(토큰 + DATA 1032바이트 + ACK, 비트 스터핑 전)이고, 그 사이에 펌웨어의 채널 재활성화(GRXSTSP pop 시점, 가정 0.3–2 µs)가 들어갑니다. 자극은 다음 장치 틱, 다음 서비스, 버스트 안의 자리를 차례로 기다리므로 지연 폭은 U(0, 125 µs)보다 좁지만 U(0, 125/n µs)보다 훨씬 넓습니다. `sim/poll_error_budget.py` 모델에서 지연으로 구한 실 폴링레이트(3.7)는 평균 약 10.1–10.2 kHz(2 × 1024 B, "16 kHz") / 12.8–13.1 kHz(3 × 1024 B, "24 kHz")이고, 한 측정(N = 1010)은 9.8–10.6 / 12.5–13.5 kHz입니다(장치 틱과 호스트 마이크로프레임의 위상에 따른 차이는 0.5 % 미만). 이때 지연 분포는 균일하지 않아 1e6/(√12·σ)는 주기가 아니라 요약값일 뿐입니다. 재활성화 지연과 리포트 시각 지연 분포는 실측 전 가정값입니다. 리포트 간격 측정(`POLLRATE`)에는 짧은 간격(같은 마이크로프레임, 1024바이트면 약 18–20 µs)과 긴 간격이 번갈아 보이고 평균이 125/(mult+1) µs입니다.
- 장치는 보드의 프레임 시계와 상관없이 움직임/클릭을 만들므로, PC에서처럼 폴링 대기(0 ~ 주기)가 결과에 균일하게 섞입니다. 3.7의 유효 폴링레이트 식이 기대는 성질 그대로입니다.
- **설정 주기**는 `DUTIF`의 `binterval`, `period_us`(리포트 주기 = `svc_us` / `hb`, 소수 가능: 62.5, 41.666), `svc_us`(서비스 주기), `hb`(서비스 주기당 트랜잭션 1–3 또는 `unsupported`)로, **잰 리포트 간격**은 `DUTRATE`(1초마다 인터페이스별 리포트 수, 평균, 최소, 최대 µs, `period_us` = 서비스 주기(정수, 페이지가 읽던 그대로), 0.11.2부터 `hb`, `report_period_us`)로 보냅니다. `STATE`와 `DUTRATE`의 기존 필드는 형식을 바꾸지 않았고(페이지 테스트가 형식 문자열을 확인), 새 필드는 뒤에 붙였습니다. 마우스는 움직일 때만 리포트를 보내므로(멈춰 있으면 NAK) 잰 간격은 계속 움직이는 동안의 값입니다.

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

High-bandwidth의 둘째, 셋째 패킷도 위 표와 같습니다. 채널은 앞 패킷의 GRXSTSP pop 직후, FIFO를 읽기 **전에** 다시 켜므로 다음 IN 토큰이 그 FIFO 읽기(최대 1024바이트, 256워드, 약 6.4 µs 이하로 추정)를 기다리지 않고, 그 읽기는 다음 패킷이 버스에 실리는 시간(1024바이트 약 17.3 µs)보다 짧아 뒤 패킷의 시각을 밀지 않습니다(실측 확인 대상, 4.3.6의 9). XFRC 뒤 high-bandwidth 채널은 **halt를 요청하고 CHH를 받은 뒤에만** 다시 씁니다(RM0433: 코어는 high-bandwidth 주기 IN 채널을 XFRC에서 끄지 않음. 예: 첫 패킷이 짧아 PKTCNT가 남은 경우. CubeH7 HAL의 인터럽트 XFRC 경로는 halt 없이 URB_DONE만 알림). CHH가 늦으면 SOF가 와도 다시 걸지 않고, 요청 감시 시간(주기 + 8 마이크로프레임)이 지나면 halt를 다시 요청하고 손실 하나로 셉니다(살아 있는 채널은 절대 다시 프로그래밍하지 않음). 받아들여진 0바이트 패킷(ZLP)도 트랜잭션이므로 데이터 PID를 넘깁니다(리포트는 아님). 예전에는 ZLP를 먼저 걸러 PID가 그대로 남아, 다음 요청이 방금 쓴 PID를 요구해 장치의 다음 리포트가 중복으로 버려질 수 있었습니다(보통 장치도 해당).

`OTG_HS`는 호스트 모드에서 우선순위 3(`IRQ_PRIO_USBH`, `irq.h`)입니다. EXTI(2)보다 낮게 두어 긴 USB 처리기가 SOL_SENSE의 엣지 시각을 밀지 않게 했고, CDC(OTG_FS, 6)보다 높습니다. MOTION과 SENSE1은 TIM2 하드웨어 캡처라 인터럽트 지연과 상관없습니다.

#### 4.3.4 측정 모드와 결과

| 모드 | 명령 | 온셋(보드 타이머) | 리포트 조건 | 창(타임아웃) |
|---|---|---|---|---|
| 센서 | `SOLRUN <interval> <duration> <count>` | 구동 시작(3.4) 뒤 첫 MOTION 하강(TIM2_CH3 캡처) | X 또는 Y가 0이 아닌 첫 리포트 | 다음 구동까지 |
| 클릭 | `CLICKCH b<n> …` + `CLICKRUN <interval> <hold> <count>` | 클로저를 닫은(연) 명령 뒤 SENSE에서 **배선이 정한 방향**(닫힘 = `gnd`/`matrix`는 LOW, `vcc`는 HIGH)의 첫 엣지(TIM2_CH1 캡처). 반대 방향 글리치와 첫 엣지 뒤의 채터는 무시. `act`면 명령 시각. `matrix`의 뗌은 항상 명령 시각(4.4) | 누름: 그 리포트 뒤 상태에서 버튼 n이 눌림. 뗌: 놓임 | 누름: 클로저를 여는 시점까지(hold). 뗌: 다음 닫음까지 |
| 키 | `CLICKCH k<usage> …` (`k4` = A, `k0x2C` = Space) | 같음. 매트릭스 키보드는 `matrix` 배선(4.4) | 키 usage가 눌림 / 놓임(부트 6키 배열, NKRO 비트맵, 인터페이스 합침) | 같음 |

- 결과 줄. 센서: `RES;<i>,<latency_us>,<flag>;motion_us=;total_us=;drive=;drive_us=`(3.6과 같음). 클릭/키: `RES;<i>,<latency_us>,<flag>;edge=press|release;onset=sense|act;onset_us=<온셋 − 명령>;total_us=<리포트 − 명령>;target=b1|k4`(index = 회차). latency = 리포트 − 온셋.
- **플래그**: 0 = 리포트를 잡음, 1 = 창 안에 온셋 엣지 없음, 2 = 온셋 뒤 조건에 맞는 리포트 없이 창이 끝남(타임아웃), 3 = 창을 열 때 DUT가 열거되어 있지 않음(0이 아닌 다른 플래그를 덮음), 4 = 온셋과 짝 리포트 사이(짝이 없으면 창 끝까지)에 리포트를 잃었을 수 있음(링 넘침, 3회 전송 오류, babble, STALL, 응답 없는 요청, 담을 수 없어 버린 DATA 패킷), 5 = 온셋 직전에 이미 그 상태(누름 측정인데 이미 눌려 있음, 뗌 측정인데 이미 놓여 있음).
- 짝짓기는 시각으로만 합니다. 엣지 큐와 리포트 큐를 메인 루프가 시각 순서로 합쳐 꺼내고, 온셋보다 늦은 리포트가 온셋보다 먼저 처리되어도 `match.c`가 보관했다가 온셋이 오면 다시 봅니다.
- 타임아웃은 큐를 비운 뒤에만 판정합니다(`loop.c`). 메인 루프는 매 회 그 회의 시각(now)까지 찍힌 엣지와 리포트를 개수 제한 없이 모두 넘긴 다음 `ctl_poll(now)`로 창의 끝을 봅니다. 그래서 창 안에서 이미 잡힌 리포트가 큐에 남아 타임아웃(플래그 1, 2)으로 보고되는 일이 없습니다.

#### 4.3.5 호스트 테스트 (CI, 하드웨어 없이)

- `test_usbh`(`usbh.c` + `hidparse.c` 그대로, `fake/stm32h7xx_hal.h` 위의 OTG_HS 코어/HAL HCD/장치 시뮬레이터. HAL 처리 순서는 실제와 같게 SOF → 채널 인터럽트 → RXFLVL): `stamp` = 처리기의 k번째 타이머 읽기 직후에 패킷이 들어와도 리포트 시각 ≥ 패킷 시각, `order` = XFRC와 RXFLVL이 함께 서 있어도 리포트가 남음, `drop` = 한 요청에 온 두 번째 패킷은 따로 리포트(합쳐지지 않음, `resync`로 셈), 담을 수 없는 패킷은 손실로 세어지고 다음 리포트에 gap, `interleave` = 진입 시 비운 뒤 HAL 진입에서 DATA+XFRC가 들어와도 3바이트 리포트 두 개(합쳐지지 않음), `sweep` = 패킷 B를 처리기의 모든 시험 지점(진입 비움 후, HAL 진입, SOF 후, HCINT 읽은 뒤 콜백 전, 콜백 안 비움 후, HCINT 후, HAL 복귀 후, 파이프 재요청 직전, 다음 SOF 인터럽트들)에 넣어도 패킷마다 리포트 하나, 크기 정확, gap·손실 0(물리 모드: 장치는 걸린 요청에만 응답, resync 0 / 원시 모드: 상태와 상관없이 그 지점에 넣음; XFRC 동시/마커 pop 시; 앞선 패킷 A 있음/없음), `boot` = `SET_PROTOCOL boot` 수락(부트 레이아웃), 거부(인터페이스 사용 불가, `no_usable_iface`), 한 인터페이스만 거부(나머지는 리포트 프로토콜로 폴링), `hb` = high-bandwidth: 디스크립터 → `HCCHAR.MC`·`PKTCNT`·`DUTIF`(`period_us=62.5;svc_us=125;hb=2`, mult 2 → 41.666/`hb=3`, bInterval 4 → 500/1000, mult 3과 FS → 한 트랜잭션), 시뮬레이터 코어가 MPS를 채운 패킷 뒤 채널을 멈추고 처리기가 다시 켜야 다음 패킷을 받는 모델에서 2 × 1024 / 1024+짧은 패킷 / 짧은 패킷 하나 / 1024+NAK / NAK의 200 마이크로프레임과 3 × 1024의 100 마이크로프레임: 패킷마다 리포트 하나, 순서, 시각 증가, 요청마다 호스트 PID = 장치 PID, resync·손실 0, DATA2 패킷은 리포트 + `pid_odd`. `rate` = 8 kHz(bInterval 1), 16 kHz(2 × 1024), 24 kHz(3 × 1024)에서 메인 루프가 매 마이크로프레임 비울 때 4000개 연속 리포트(gap 0), 메인 루프가 20 ms 멈춰도(`cdc_write`의 최대 대기) 큐 160/320/480개로 손실 0, 링(1023개)을 넘기면 손실로 세고 다음 리포트에 gap. 채널 재활성화, PID 갱신, 트랜잭션 수 판정, MC 설정을 하나씩 되돌리면 `hb`가 실패하는 것을 확인했습니다. `stamp`/`order`/`drop`/`boot`는 해당 수정 전 `usbh.c`에서, `interleave`/`sweep`은 ea5da6c의 `usbh.c`에서 실패하는 것을 확인했습니다(6바이트로 합쳐진 리포트).
- `test_usbh enum`(0.11.4): 시뮬레이션 장치가 SETUP 패킷, 포트 리셋, 인터럽트 OUT을 순서대로 기록하고 기대 순서와 비교합니다. `WIN`의 FS/HS/LS 순서(두 번째 리셋 유무, 0xEE 생략 조건, BOS 머리 → 전체, 문자열 langid·길이, 리포트 디스크립터 + 0x40, `SET_PROTOCOL` 없음), SETUP 사이 ≥ 1 ms, 같은 장치 재연결 때 0xEE 생략, `MIN`이 0.11.3과 바이트 단위로 같음, 키보드 LED(`SET_REPORT` 값과 리포트 ID, 인터럽트 OUT 엔드포인트), 구성 > 255바이트, 선택 요청이 모두 STALL/BOS 전체만 STALL/0xEE 무응답(시간 초과)이어도 구성과 폴링, 유효한 MSFT100, 쓸 수 없는 디스크립터의 부트 마우스 → `SET_PROTOCOL boot`. 기존 그룹은 기본값 `WIN`으로 통과합니다. `test_hidparse`에 LED Output 리포트와 인터럽트 OUT 엔드포인트 해석 추가.
- `test_pollrate`에 high-bandwidth 간격(18.5 µs / 106.5 µs 번갈아) 4000개 캡처와 덤프 추가(평균 62.5 µs, 값 그대로).
- `test_usbh chh` = high-bandwidth XFRC(짧은 첫 패킷, 1024 × 2, 1024 + 짧은 패킷) 뒤 halt 요청, CHH를 SOF 4번 늦춰도 재요청 없음(시뮬레이터 코어는 살아 있는 채널에 요청을 걸면 실패), CHH 뒤 재요청과 PID, CHH가 아주 늦으면 halt 재요청 + 손실 1 + CHH 뒤 회복. `zlp` = 보통 8 kHz 엔드포인트의 ZLP(DATA0) → 다음 요청 DATA1 → 리포트, 리포트 → ZLP → DATA0; high-bandwidth 1024 + ZLP, ZLP 단독. `stall` = 위 대기 예산. `test_ctl state` = 모든 카운터가 32비트 최댓값이고 문자열이 가장 긴 `STATE` 줄(488자)이 `out()`을 지나 마지막 필드(`tx_refused`)까지 그대로 나감, 509자 줄도 잘리지 않음. 각각 수정 전 코드(halt 없음, ZLP를 PID 갱신 전에 거름, 예산 없음, `out()` 256바이트)에서 실패하는 것을 확인했습니다.
- `test_hidparse`(`hidparse.c` 그대로): HID 1.11 부록의 부트 마우스와 부트 키보드, 조이스틱과 상대/절대 포인터 혼합 장치(절대 X/Y는 움직임 아님), 리포트 ID와 16비트 X/Y·16버튼·휠·Consumer가 섞인 게이밍 마우스, 12비트 묶음 X/Y, NKRO 비트맵 키보드(실행 병합), 확장 usage·Push/Pop·long item, 잘린 항목·ID 0·짝 없는 Pop·거꾸로 된 범위·벤더 전용 디스크립터, 짧은 리포트, ErrorRollOver, 복합 장치 구성 디스크립터(OUT 엔드포인트, 알트 세팅, 벤더 인터페이스, wTotalLength, mult), bInterval → 주기(HS/FS/LS).
- `test_match`(`match.c` 그대로): 온셋-리포트 짝짓기, 온셋보다 이른 리포트, 큐 순서가 뒤바뀐 경우, 첫 온셋만 인정, 누름/뗌(상태형), 이미 그 상태(플래그 5)와 그 판정을 뒤집는 리포트, 리포트 손실(짝 전/후, 온셋 전/후, 손실 목록 넘침), 타임아웃(플래그 1, 2).
- `test_ctl`의 `dut` 그룹(`ctl.c` + `match.c`): `CLICKRUN` 2주기의 누름/뗌 `RES` 줄과 값, 온셋 없음, 이미 놓임, `act` 온셋의 키 실행과 뗌 타임아웃, 손실(플래그 4), DUT 없음(플래그 3), 큐 순서가 뒤바뀐 센서 짝짓기, 인자 검사, 누름 창 중 `STOP`. `drain` 그룹(`loop.c`): 창 끝 시점에 SENSE 엣지와 짝 리포트(앞에 리포트 0개 또는 150개)가 아직 큐에 있어도 타임아웃이 아니라 결과가 나옴(예전 순서에서는 플래그 1, 순서만 고치고 64개 제한을 두면 플래그 2).
- `test_ctl`의 `click` 그룹(`ctl.c` + `match.c` + `hidparse.c`, 리포트는 실제 디코더 `hid_apply`를 거침): 4.4.5.
- 짝짓기 검사를 빼거나(대기 리포트 재검사, 손실 시각 비교, 이미-그-상태 판정) 키 배열과 비트맵의 처리 순서를 바꾸면 해당 테스트가 실패하는 것을 로컬에서 확인했습니다.
- `pio run`(CI `h743`)이 `usbh.c`를 포함한 펌웨어 전체를 경고 없이 빌드합니다. `test_usbh`의 HAL은 실제 HAL의 처리 순서를 흉내 낸 것이고, 실제 코어의 타이밍, 8 kHz 지속 폴링, 타임스탬프 오차의 크기는 실보드에서만 확인됩니다(4.3.6의 3, 4).

#### 4.3.6 실보드에서 확인할 것 (DUT 호스트)

1. **호스트 기동**: 부팅 뒤 USB3300 CPEN → TPS2051C로 DUT VBUS가 켜지는지, 과전류 FLT(PE3). HS 장치의 chirp와 HS 판정(FSUSB42를 뺀 직결 경로에서 아이 마진), FS/LS 장치 판정, 뽑고 다시 꽂기.
2. **열거**: 8 kHz HS 마우스, 1 kHz FS 마우스, 무선 동글(복합), NKRO 키보드, 부트 전용 키보드, LS 장치에서 `DUT`/`DUTIF` 줄(VID/PID, 속도, bInterval, 프로토콜, xy/buttons/keys)이 맞는지. 허브를 꽂으면 `reason=hub`.
3. **폴링 주기**: 마우스를 계속 움직일 때 `DUTRATE` 평균이 HS bInterval 1에서 125 µs, FS 1 kHz에서 1000 µs 근처인지, `dut_lost`가 0으로 남는지(CDC가 바쁠 때 포함). USB 프로토콜 분석기(예: Total Phase Beagle USB 480)로 보드가 실제로 그 주기로 IN 토큰을 내는지.
4. **타임스탬프 오차**: 분석기의 DATA 패킷 시각과 보드 `RPT` 시각(`RPTLOG ON`)을 공통 기준(MARKER 펄스를 분석기 디지털 입력에)으로 맞춰 비교. 목표는 보통 1 µs 미만, 최악 수 µs, 항상 보드 시각 ≥ 패킷 끝(코드의 불변식은 `test_usbh stamp`가 보지만, 크기는 실측으로만 확정). DWT로 OTG_HS 처리기 실행 시간을 재서 4.3.3의 최악값을 확정.
5. **우선순위 영향**: 8 kHz 마우스를 움직이는 동안 솔레노이드를 구동해 SOL_SENSE(EXTI) 시각의 흔들림(`drive_us`)이 USB 부하 없을 때와 같은지.
6. **종단 비교**: 같은 유선 마우스의 클릭을 `CLICKCH b1` + `CLICKRUN`과 XLAT로 각각 재서 분포가 맞는지(폴링 대기만큼의 폭, 평균 차이). 센서 지그(PAW3950)로 `SOLRUN`을 돌려 과거 `rawinput` 결과보다 작거나 같은지(3.5).
7. **클로저와 SENSE 극성**: 4.4.6.
8. **DUT 전원**: 고전력 키보드에서 VBUS 500 mA 제한(8장 6번)과 열거 안정성.
9. **High-bandwidth(0.11.2)**: mult 1/2 엔드포인트를 가진 장치(없으면 개발 보드로 만든 HS HID 장치, 예: wMaxPacketSize 0x0C00, 1024바이트 리포트 2개/마이크로프레임)로 (a) 분석기에서 마이크로프레임마다 IN 토큰이 mult+1개 연달아 나가고 짧은 패킷/NAK 뒤에 멈추는지, PID 순서(DATA0/DATA1 토글)가 맞는지, (b) 슬레이브 모드에서 MPS 패킷 뒤 채널 재활성화가 같은 마이크로프레임 안에 일어나는지(아니면 `FRMOR`), (c) `DUTRATE` 평균이 62.5/41.7 µs, `dut_lost`·`dut_resync`·`dut_pid_odd` 0, (d) RX FIFO 크기 변경(`GRXFSIZ` 0x320, NPTX 0x80 @0x320, PTX 0x40 @0x3A0) 뒤 제어 전송과 FS/LS 장치가 그대로 되는지.
10. **처리량(4.3.7)**: 8 kHz 마우스와 high-bandwidth 장치로 `SOLRUN`/`CLICKRUN` 1010회와 `POLLRATE 4000`을 돌리는 동안 `STATUS`의 `usbh_isr_max_cyc`, `usbh_isr_mean_cyc`, `rpt_max_cyc`, `dut_q_max`, `dut_lost`, `rptlog_skipped`를 읽어 4.3.7의 추정과 비교.
11. **열거가 Windows와 같은지(0.11.4, `ENUM WIN`)**: 하드웨어 USB 분석기(Beagle USB 480 등)를 DUT 앞에 넣고, 같은 DUT(HS 8 kHz 마우스, FS 마우스, FS 키보드, LS 장치)를 (a) Windows 11 PC 루트 포트에 처음 꽂을 때(그 VID/PID의 `HKLM\SYSTEM\CurrentControlSet\Control\UsbFlags` 키를 지우거나 처음 쓰는 PC), (b) 보드에 꽂을 때를 캡처합니다. **Windows의 Wireshark/USBPcap은 허브 드라이버의 열거 트래픽을 보지 못하므로 쓸 수 없습니다.** SETUP 8바이트의 순서와 값(특히 리포트 디스크립터 wLength, 문자열 wLength, 키보드 LED의 값·경로·시점), 리셋 횟수와 길이, 연결→첫 리셋, 요청 사이 간격 분포, 허브 단계 끝→`SET_CONFIGURATION`, 첫 인터럽트 IN 시점을 비교하고, 다른 값은 `src/usbh.c`(`WIN_GAP_US_*`, `WIN_DRV_US_*` 등)와 [`ENUMERATION.md`](../firmware/h743/ENUMERATION.md) 표를 고칩니다. `DUTENUM`의 `stalls`/`fails`가 장치마다 설명되는지(보통 0xEE STALL 하나), `ENUM MIN`으로 바꿔 꽂아도 같은 장치가 열거되는지도 봅니다.

#### 4.3.7 처리량과 CPU 여유 (8 / 16 / 24 kHz)

CPU 400 MHz. 아래 사이클 수는 코드에서 낸 **추정**이고, 실측값은 `STATUS`의 `usbh_isr_max_cyc`·`usbh_isr_mean_cyc`(OTG_HS 처리기 한 번의 최대·평균, DWT), `rpt_max_cyc`(메인 루프가 리포트 하나를 해석·짝짓기·`POLLRATE`에 넣는 최대 사이클), `dut_q_max`(리포트 링 최고 수위)로 봅니다(4.3.6의 10).

| 항목 | 8 kHz (bInterval 1, 8–64 B) | 16 kHz (mult 1, 2 × 1024 B) | 24 kHz (mult 2, 3 × 1024 B) |
|---|---|---|---|
| OTG_HS 진입 / 마이크로프레임 | SOF 1 + RXFLVL 1 + XFRC 1 ≈ 3 | ≈ 4 | ≈ 5 |
| 처리기 사이클 / 마이크로프레임 (추정) | ≈ 3 × 600 = 1.8 k (FIFO 읽기 16 워드 포함) | ≈ 2.4 k + FIFO 512 워드 × 약 10 = 7.5 k | ≈ 3 k + 768 워드 × 10 = 10.7 k |
| 인터럽트 CPU 사용 | ≈ 3.6 % | ≈ 15 % | ≈ 21 % |
| 메인 루프 / 리포트 (`hid_apply` + 짝짓기 + `POLLRATE`, 추정 1–2 k 사이클) | ≈ 2–4 % | ≈ 4–8 % | ≈ 6–12 % |
| 여유 | > 90 % | > 75 % | > 65 % |
| 링 1023개가 버티는 메인 루프 정지 | 128 ms | 64 ms | 42 ms |

- 1024바이트 리포트는 FIFO에서 전부 읽어야 하므로(다음 패킷과 섞이지 않게) 비용 대부분이 FIFO 읽기입니다. 링에는 앞 64바이트만 넣습니다(`USBH_RPT_MAX`, `len`은 실제 길이).
- **링 크기**: 128 → **1024**(80 KB, AXI SRAM). 메인 루프가 멈추는 곳은 CDC가 바쁠 때 `cdc_write`가 줄을 기다리는 곳(`RES`, `PRD`, `DUTRATE`, `STATE`, `EV`/`ACT`/`SOL` 줄)이고, 128개는 16 kHz에서 8 ms라 그 사이 리포트를 잃을 수 있었습니다. 1024개면 24 kHz에서도 42 ms입니다(`test_usbh rate`).
- **한 바퀴의 대기 예산**(`src/txpace.c`): 예전에는 줄마다 최대 20 ms를 기다려, 한 바퀴에 여러 줄(인터페이스 셋의 `DUTRATE`, 이벤트, `RES`, `PRD`)을 쓰면 PC가 읽지 않을 때 100 ms 넘게 링을 비우지 못했습니다(24 kHz에서 링 3배). 이제 메인 루프 한 바퀴의 모든 줄이 **합쳐서 20 ms**까지만 기다리고, 예산을 다 쓴 뒤 CDC가 바쁘면 그 줄은 기다리지 않고 실패합니다(예전에 20 ms 시간 초과로 버려지던 것과 같은 처리. `STOPPED`과 `PRD`는 다음 바퀴에 다시 보냄, `STATE`의 `tx_refused`로 셈). `DUTRATE`는 CDC가 바쁘면 아예 쓰지 않고 다음 초에 누적값을 보냅니다. `test_usbh stall`: 24 kHz, 한 바퀴 7줄, PC가 읽지 않음/느림(줄당 4 ms) 50바퀴에서 큐 최대 480, 손실 0(예산 없이: 140 ms = 3360개).
- **RPTLOG**: 예전에는 리포트마다 `RPT` 줄을 기다려 보냈습니다. CDC(FS 벌크)는 줄을 초당 약 1000개 정도만 내보내므로 8 kHz에서 메인 루프가 막혀 링이 넘쳤습니다. 이제 CDC가 바쁘면 그 줄을 건너뛰고 `STATE`의 `rptlog_skipped`로 셉니다(디버그용, 측정값에는 영향 없음).
- **출력량**: `RES` 1010줄은 측정 주기(수백 ms)마다 한 줄이라 부담이 없습니다. `POLLRATE 4000`의 `PRD` 200줄(줄당 20값, 200바이트 이하)은 메인 루프 한 바퀴에 한 줄, 측정 중에는 보내지 않고, 줄마다 CDC를 기다리지만 링이 그 시간을 버팁니다. 4000개 캡처는 8 kHz에서 0.5 s, 16 kHz에서 0.25 s입니다.

### 4.4 클릭/키 직결 측정 (`CLICKCH`, `CLICKRUN`)

오너 방식 그대로입니다. 마우스 버튼이나 키보드 키 스위치의 **입력(신호) 단자와 GND 단자**에 리드를 연결하고, 보드가 클로저(TMUX1101 채널)로 그 스위치를 전기적으로 닫고, **스위치 노드에서 실제로 닫힌 순간**을 SENSE로 찍습니다. DUT는 보드의 DUT 포트(USB-A J6)에 꽂고, 보드가 USB 호스트로서 그 버튼/키가 바뀐 첫 HID 리포트를 같은 타이머로 찍습니다(4.3). PC는 한 대, 측정 UI는 `web/benchmark`뿐입니다.

#### 4.4.1 설정과 실행

- `CLICKCH <타깃> [배선] [온셋]`: 타깃(`b1`–`b32` = 버튼 번호, L = `b1`, R = `b2`, M = `b3`, BACK = `b4`, FWD = `b5` / `k4`–`k255` = 키 usage), 배선(`gnd` 기본, `vcc`, `matrix`), 온셋(`sense` 기본, `act`)을 저장합니다. `off`는 설정을 지웁니다. 응답 `CLICKCH;target=;wiring=;onset=`(끄면 `CLICKCH;target=off`). 실행 중에는 `ERR;cmd=CLICKCH;reason=busy`.
- `CLICKRUN <interval> <hold> <count>`: 클로저를 `count`번 닫습니다. `interval`은 한 회차(닫음)에서 다음 회차까지, `hold`는 닫고 있는 시간입니다. 각 회차가 누름 창(닫음 → 열기 직전)과 뗌 창(열기 → 다음 닫음)을 만듭니다. `CLICKCH`로 타깃을 정하지 않았으면 `ERR;cmd=CLICKRUN;reason=unconfigured`. 0.11.5부터 `hold` ≤ 클로저 1회 최대(`SWITCH` 498 ms, 넘으면 `reason=hold`), `hold/interval` ≤ 듀티(`SWITCH` 50 %, 넘으면 `reason=duty`, 4.1의 클로저 한계).
- `RUN;mode=click|key;actuator=closer;interval_ms=;duration_ms=;count=;target=b1;wiring=gnd;onset=sense;capture=board-host`, 회차마다 `RES;<index>,<latency_us>,<flag>;edge=press|release;onset=sense|act;onset_us=;total_us=;target=`, 끝에 `DONE;count=<회차>`.
- 0.10.0과 다른 점: 채널 인자(`CLICKCH <ch> …`, `CLICKRUN <ch[,ch..]> … [alt|seq]`), PR #3의 한 줄 형식(`CLICKRUN <ch> … b1`), `RES`/`RUN`의 `ch=`/`order=`를 뺐습니다(클로저가 하나).

#### 4.4.2 리드 연결 (단자 A, B)

클로저 단자 J7은 2핀입니다. 실크 `클릭·키 직결`, 각 나사 옆에 `A`/`B`.

| 경우 | A (SENSE 노드) | B | `JP6` B=GND | 배선 | 노드 |
|---|---|---|---|---|---|
| 공통 GND 스위치 (대부분의 마우스 버튼, 사이드 버튼, GND로 떨어지는 직결 키) | 스위치의 **입력(신호) 단자**(MCU 쪽, 풀업) | 스위치의 **GND 단자** | 열림. 보드와 GND가 이어지지 않은 DUT(배터리 무선 마우스)만 납으로 이음 | `gnd` | 닫히면 LOW |
| 공통 VCC 스위치 (드묾: 풀다운 입력, 스위치가 VCC로) | 입력 단자 | VCC 단자 | **열림** (이으면 DUT VCC 단락) | `vcc` | 닫히면 HIGH |
| 키보드 매트릭스 (어느 쪽도 GND가 아님) | **읽기 선**(풀업이 걸린 열/행, 키보드 MCU 입력) 쪽 스위치 단자 | **스캔 선**(차례로 LOW로 구동되는 행/열) 쪽 스위치 단자 | **열림** (이으면 스캔 선 단락) | `matrix` | 닫혀 있고 그 스캔 선이 구동되는 동안만 LOW |

- 점퍼: JP6, 단자 옆 실크 `B=GND`가 붙은 열린 솔더 점퍼입니다.
- 클로저는 A와 B만 잇는 양방향 아날로그 스위치라 (점퍼가 열려 있으면) 어느 쪽도 보드 GND에 묶지 않습니다. 그래서 행/열 쌍 사이에서도 동작합니다. 조건: A, B 전압이 0 V–VSW 안(VSW 점퍼를 DUT 로직 전압 3.3 V / 5 V에 맞춤), DUT GND와 보드 GND가 공통. 유선 DUT는 DUT 포트(또는 같은 PC)로 이미 공통입니다. 배터리 무선 DUT는 `gnd` 배선이면 `JP6`을 잇고, `vcc`/`matrix`이면 DUT GND를 `TP3`(GND 고리)나 `JP6`의 GND 쪽 패드에 따로 잇습니다. 기준이 없으면 A 노드 전압이 보드 기준으로 정해지지 않아(SENSE 분압 200 kΩ이 A를 보드 GND로 끌어당김) 열림/닫힘을 잘못 읽습니다.
- 리드는 **스위치의 두 단자에 바로** 답니다. 키마다 다이오드가 있는 키보드에서도 다이오드는 리드 바깥(스위치와 스캔 선 사이)에 그대로 남아 실제 키 누름과 같은 경로가 됩니다. 다이오드 방향은 상관없습니다(클로저가 양방향).
- 매트릭스에서 읽기 선과 스캔 선 구분: 클로저를 연 채(`OPEN`) `EV;src=sense`가 계속 나오면 A가 스캔 선에 붙은 것입니다(스캔 선은 키와 상관없이 매 스캔 LOW). A와 B를 바꿉니다. 바르게 붙이면 열려 있는 동안 EV가 없고, `CLOSE` 동안 스캔 주기마다 LOW 펄스가 나옵니다.
- 실제 스위치는 누르지 않습니다(리드가 스위치와 병렬). 측정 중에 같은 버튼/키, 매트릭스의 같은 읽기 선에 있는 다른 키를 누르지 마세요.

#### 4.4.3 온셋과 결과의 의미

| 배선 | 누름 온셋 | 뗌 온셋 | 누름 결과 | 뗌 결과 |
|---|---|---|---|---|
| `gnd`, `vcc` (`sense`) | 닫힌 쪽으로 가는 첫 SENSE 엣지 = 스위치 노드가 실제로 닫힌 순간 | 열린 쪽으로 가는 첫 SENSE 엣지 | 닫힘 → 첫 '눌림' 리포트: 장치 디바운스/처리 + 폴링 대기 | 열림 → 첫 '놓임' 리포트 |
| `matrix` (`sense`) | 닫힌 뒤 노드가 처음 LOW가 된 순간 = **키보드가 그 키를 볼 수 있는 첫 스캔** | **클로저 명령 시각**(노드에서 뗌이 보이지 않음) | 첫 스캔 → 리포트: 스캔 대기를 뺀 디바운스/처리 + 폴링 대기. `onset_us` = 스캔 대기(0 – 스캔 주기), `total_us` = 닫힘 → 리포트(실제 누름이 겪는 전체) | 열림 → 리포트: 스캔 대기 + 디바운스/처리 + 폴링 대기(누름의 `total_us`와 비교할 값) |
| 아무 배선 (`act`) | 클로저 명령 시각(턴온 수십 ns) | 명령 시각 | 닫힘 → 리포트 전체 | 열림 → 리포트 전체 |

- 채터/바운스: 창 안에서 반대 방향 엣지(글리치)는 온셋이 아니고, 첫 온셋 뒤의 엣지(바운스, 매트릭스의 다음 스캔 펄스)는 무시합니다. 클로저 자체는 바운스가 없습니다.
- 매트릭스와 스캔 레이트: 스캔 주기 T이면 누름의 `onset_us`가 0–T에 고르게 퍼지고, 그 최댓값이 대략 T입니다. 누름 `latency`(첫 스캔 기준)와 뗌 `latency`(명령 기준)는 기준점이 다르므로 매트릭스 키보드의 누름/뗌 비교는 누름 `total_us`와 뗌 `latency`로 합니다. 유효 폴링레이트 식(3.7)은 균일한 대기 하나를 가정하므로, 매트릭스의 뗌(스캔 대기 + 폴링 대기 두 개가 섞임)에서는 폴링레이트로 읽지 마세요.
- 한계: 매트릭스 노드의 LOW 수준은 스캔 선 LOW + 다이오드 순방향 전압(실리콘 0.6–0.7 V, 쇼트키 0.3 V)이라 SENSE 임계값(DUT 쪽 약 0.84 V, 2.3)에 가깝습니다. 실리콘 다이오드 키보드는 4.4.6의 3으로 확인하세요. 액티브 HIGH 스캔 매트릭스는 `vcc` + `act`로만 잴 수 있습니다. 홀/자석축(접점 없음)은 센서 출력 핀 직결로 잽니다(4.4.7).
- 플래그는 4.3.4 그대로입니다. `matrix` 누름에서 스캔이 hold 안에 오지 않으면(또는 A/B가 바뀌어 반대 방향만 보이면) 플래그 1입니다.

#### 4.4.4 웹

4.2 참고. 설정 한 줄(타깃, 키 usage, 배선, 온셋), edge별 CSV, `REPORT LOST · RESYNC`.

#### 4.4.5 호스트 테스트 (`test_ctl click`)

`ctl.c` + `match.c` + `hidparse.c`를 그대로 링크하고, 리포트는 실제 디스크립터 디코더(`hid_apply`)와 인터페이스 합침(`hid_state_merge`)을 거칩니다.
- 마우스 비트 마스크: 5버튼 마우스(리포트 디스크립터 해석)에서 L/R/M/FWD를 차례로 타깃으로 두고 각각 실행. 다른 버튼이 눌린 리포트는 짝이 아니고 타깃 비트만 판정.
- 키보드: 부트 인터페이스(6키 배열, 수식키, 배열 안 위치 무관, ErrorRollOver는 상태 유지 = 거짓 뗌 없음)와 NKRO 비트맵 인터페이스(리포트 ID 4)를 한 장치로 합쳐 같은 키를 어느 인터페이스에서 받아도 판정.
- 스위치 노드의 채터: 닫힘 전 반대 방향 글리치, 닫힘 뒤 바운스(누름/뗌 모두), 반대 방향 엣지만 있으면 플래그 1, `vcc` 배선의 반대 극성.
- 매트릭스: 첫 스캔 펄스가 온셋(`onset_us` = 스캔 대기), 다음 스캔 펄스 무시, 뗌은 `onset=act`.
- 리포트 손실: 누름 온셋 뒤 손실 → 플래그 4, 짝 리포트 자체의 gap → 4, 창 사이(이전 창) 손실은 영향 없음, 눌림 리포트를 잃고 다음 상태 리포트가 온 경우 4.
- 타임아웃(플래그 2, 누름과 뗌), 이미 눌린 상태(플래그 5), 인자 검사(`CLICKCH`, `CLICKRUN`), 설정 없이 `CLICKRUN`, 실행 중 `CLICKCH` 거부.
- 방향 검사를 빼거나 매트릭스 뗌을 `act`로 바꾸지 않으면 해당 테스트가 실패하는 것을 로컬에서 확인했습니다. `dut`, `drain` 그룹(PR #3)은 새 형식의 `RUN`/`RES` 줄로 그대로 통과합니다.
- CI: `h743-host-test`(`make -C firmware/h743/test`)와 `h743`(`pio run`, 경고 없음).

#### 4.4.6 실보드에서 확인할 것 (클릭/키)

1. **리드와 극성**: 유선 마우스 L 버튼(`gnd`)에서 `CLOSE` → `EV;src=sense;node=low`가 `ACT` 뒤 1 µs 안에, `OPEN` → `node=high`. `vcc` 장치가 있으면 반대. 리드를 단 채 열려 있는 동안 리포트가 나오지 않는지(클로저 누설로 인한 유령 클릭 없음, 긴 `interval`에서 플래그 5가 0).
2. **다른 버튼 간섭**: L 버튼을 닫는 동안 다른 버튼 비트가 리포트에 나오지 않는지(리드 누설, 공통 노드).
3. **매트릭스 수준**: 매트릭스 키보드(실리콘 다이오드, 쇼트키, 다이오드 없음)에서 `CLOSE` 동안 A 노드를 스코프 포트(J17 1-2, J8)로 보고 LOW 수준이 SENSE 임계값(DUT 쪽 약 0.84 V)보다 충분히 낮은지, `EV;src=sense` 펄스가 스캔 주기마다 빠짐없이 나오는지.
4. **매트릭스 온셋**: `onset_us` 분포가 0 – 스캔 주기에 고르게 퍼지는지(키보드의 알려진 스캔 레이트와 비교), `act` 실행의 누름 latency 분포 ≈ `sense` 실행의 `total_us` 분포인지.
5. **A/B 뒤바뀜 진단**: 일부러 바꿔 달았을 때 `OPEN` 상태에서 스캔 펄스가 보이는지(4.4.2의 진단이 맞는지).
6. **온셋 시각 정확도**: 스코프 포트(J17 1-2 → J8, 소스 → 프로브 지연 33–55 ns, 시뮬레이션)로 A 노드 엣지를, J3 MARKER(클로저 명령 미러)를 트리거로 함께 찍어, 보드의 `onset_us`가 실제 엣지와 맞는지. 스코프 포트를 연결해도 `onset_us` 분포가 바뀌지 않는지(버퍼가 노드를 부하하지 않음). 시뮬레이션(5.1절)으로는 누름 27 ns, 뗌 49 µs(100k × 100 nF DUT) 이내라, 실보드에서는 분포가 바뀌지 않는지만 봅니다.
7. **종단 비교**: 같은 유선 마우스 L 클릭을 `CLICKRUN`과 XLAT로 각각 재서 분포(폴링 대기만큼의 폭, 평균 차이)가 맞는지(4.3.6의 6). 무선 마우스는 `JP6`(B=GND)을 이어서(`gnd` 배선).
8. **웹**: 클릭/키 실행에서 edge별 CSV 이름과 본문, `REPORT LOST · RESYNC` 값이 `STATUS`와 같은지.

#### 4.4.7 홀/자석축 스위치 (센서 출력 직결)

홀(자석축) 키보드는 접점이 없습니다. 래피드 트리거 키보드 대부분은 키 아래 **선형(아날로그) 홀 센서**(SOT-23, 푸시풀 출력)의 전압을 키보드 MCU가 ADC로 읽어 작동점을 판정합니다. 직결 측정은 그 **센서 출력 핀**에 리드를 달고 클로저로 출력을 "끝까지 눌림" 쪽 레일에 붙잡습니다. 목적은 **키보드 보드와 펌웨어의 지연**(ADC 스캔, 필터, 작동점/래피드 트리거 판정, USB)이며, 스위치나 자석 이동은 재지 않습니다(그것은 7장 리니어 스테이지). 회로 변경은 없습니다(2핀 단자 J7, TMUX1101, 직렬 R76 18 Ω).

**전류: 센서가 제한해 준다고 가정하지 않습니다.** 푸시풀 출력을 레일로 붙잡으면 출력단이 R76 18 Ω(±5 %) + TMUX1101 Ron(5 V에서 1.8 typ/4.5 max Ω, 3.3 V에서 3.7/9.5 Ω)을 거쳐 레일에 단락됩니다. 센서가 제한하지 않으면 5 V에서 약 230–280 mA, 3.3 V에서 약 120–180 mA가 흐를 수 있고, 이 값은 경로의 어느 부품에도 맞지 않습니다.

- **TMUX1101**(SCDS410D): 연속 전류 IDC는 Tj 25 °C 150 mA, 85 °C 120 mA, 125 °C 60 mA(6.3)입니다. 피크 300 mA(Ipeak)는 **주기 1 ms 이하, 듀티 10 % 이하**(6.1 각주, 곧 펄스 100 µs 이하)에서만 적용됩니다. 20 ms 닫힘은 그 조건이 아니므로 연속 정격을 씁니다. 펌웨어 듀티를 더 줄여도 펄스 길이 조건은 바뀌지 않습니다(키보드가 인식하려면 ms 단위가 필요).
- **R76**: 0402(0402WGF180JTCE, 1/16 W = 62.5 mW)입니다. 250 mA면 1.1 W, 120 mA라도 0.26 W라 20 ms 펄스여도 정격 밖입니다. 연속 정격 안에 두려면 전류 ≤ 58 mA(√(62.5 mW / 18 Ω)).
- **센서 출력단**: 대부분의 홀 센서 데이터시트는 출력 단락을 시간 제한이 있는 절대 최대 정격으로만 다루거나 아예 정하지 않습니다. "보통 수–수십 mA에서 스스로 제한된다"는 일반론이나 source/sink 정격(그 값에서 제한된다는 보장이 아님)으로는 판단하지 않습니다.

펌웨어 **`HALL` 프로필**(0.11.5, 4.1의 클로저 한계)은 **명령 1회 ≤ 20 ms, 물리 1회 ≤ 22 ms**(닫을 때마다 TIM6 펄스 차단이 hold + 2 ms에 걸려, 메인 루프가 멈춰도 ISR이 엶), **이동 듀티 ≤ 10 %**(실제 닫힌 시간으로 계산, 늦게 열린 초과분도 빚으로 남음)를 강제합니다. 이것은 센서 출력단의 단락 시간을 줄이는 **시간 한계일 뿐**이고, 위의 전류를 허용 범위로 만들지 않습니다. 전류는 아래 전기적 방법의 조건(직결 또는 외부 직렬 저항), 아니면 기계식 방법으로 해결합니다. 그래서 `HALL` 값(20 ms/10 %)은 바꾸지 않았습니다: 더 줄여도 TMUX1101 연속 정격이나 R76 정격 문제는 그대로이고, 아래 조건을 만족한 경로는 연속 통전에서도 정격 안입니다. 데이터시트가 단락 시간을 더 짧게 정하면 `CLOSERLIM <max_ms> <duty_pct>`로 더 줄입니다(물리 1회 최대는 언제나 `max_ms` + 2 ms). **`SWITCH`(부팅 기본, 498 ms/50 %)로는 홀 센서를 구동하지 마세요.**

**전기적 방법의 공통 조건(직결이든 외부 저항이든, 리드를 달고 `PULSE`를 보내기 전에 모두 확인).** 둘 중 하나라도 확인할 수 없으면 전기적으로 잇지 말고 기계식 방법을 씁니다.

- (L) **보장된 안전 부하(해당 방향)**: 센서 데이터시트가 그 배선 방향의 출력 전류를 **시간 제한 없이** 보장합니다. `gnd` 배선(B = 센서 GND, 닫히면 출력이 GND로 끌림)은 **source** 전류, `vcc` 배선(B = 센서 VDD)은 **sink** 전류입니다. 쓰는 값은 권장 동작 조건의 최대 출력 전류(또는 연속 출력 전류), 그것이 없으면 지속 시간 제한이 없는 절대 최대 정격 출력 전류입니다. typ 값, "보통 스스로 제한된다"는 일반론, 부하 조정 시험 조건, 시간 제한이 붙은 단락 정격은 쓰지 않습니다. 이 값이 I_sens이고, 그 방향의 값이 데이터시트에 없으면 기계식입니다.
- (c) **두 노드가 VSW 안**: A(센서 OUT)와 B(같은 센서의 GND 또는 VDD 핀)가 언제나 0 V–VSW 안입니다. VSW 점퍼 ≥ 센서 VDD(3.3 V 센서에 VSW 5 V는 되고, 5 V 센서에 VSW 3.3 V는 안 됨). 키보드는 보드의 DUT 포트로 전원을 받으므로 보드가 꺼진 채(VSW 0 V) 키보드만 켜지는 일이 없게 합니다(넘으면 TMUX1101 내부 ESD 다이오드로 전류가 흐름). 외부 저항은 B 리드에 들어가므로 A 쪽 과전압은 막지 못합니다. 그래서 외부 저항을 써도 (c)는 그대로 필요합니다.

**허용 전류 I_lim.** 경로에서 가장 낮은 한계입니다.

I_lim = min(I_sens, I_TMUX, I_R76), I_TMUX = 60 mA(TMUX1101 IDC, Tj 125 °C), I_R76 = √(62.5 mW / 18.9 Ω) ≈ 57 mA(R76 +5 %에서 연속 정격)

**직결(외부 저항 없음).** (L), (c)에 더해 다음 둘을 모두 확인할 때만 씁니다.

- (a) **반복 단락 안전**: 센서 데이터시트가 출력이 레일(같은 센서의 GND 또는 VDD)에 단락되는 것을 **반복해도 안전하다고 보장**합니다(단락 보호/전류 제한이 명시되고, 지속 시간 제한이 없거나 22 ms 이상이며 듀티 10 %에서 허용).
- (b) **최대 단락 전류 ≤ I_lim**: 그 데이터시트의 **최대**(typ 아님) 출력 단락 전류가 사용 온도 전체에서 해당 방향으로 I_lim 이하입니다. I_lim은 I_TMUX와 I_R76 이하이므로 TMUX1101 전류는 Tj 125 °C 연속 정격 안이고, R76 소비는 연속 정격(62.5 mW) 안이라 펄스 정격을 따로 볼 필요가 없습니다. TMUX1101 자신의 소비(I² × Ron ≤ 4.5 Ω × 57 mA² ≈ 15 mW)는 Tj를 거의 올리지 않습니다.

**외부 직렬 저항((L), (c)는 확인했지만 (a)–(b)를 확인할 수 없을 때).** B 리드에, 곧 J7 B와 센서 GND(또는 VDD) 핀 사이에 R_ext를 넣습니다. A 쪽이 아니라 B 쪽인 이유: J7 A(SENSE가 보는 노드)가 센서 OUT 그 자체로 남아 `sense` 온셋이 키보드 ADC가 보는 노드에서 나옵니다(A 쪽에 넣으면 SENSE는 R_ext와 R76의 분압을 봄). B 핀은 I × R_ext만큼 레일에서 떨어지지만 0 V–VSW 안입니다.

- **값(최악 조건으로 계산)**: 센서 출력은 출력 저항 0 Ω인 이상적인 레일로, TMUX1101 Ron은 0 Ω, R76과 R_ext는 허용 오차의 하한으로 봅니다. V_max는 센서 VDD의 최대값(DUT 포트 VBUS면 5.25 V, 3.3 V 레귤레이터면 그 데이터시트 최대, 모르면 3.6 V)입니다.

  R_ext,nom ≥ (V_max / I_lim − 18 Ω × 0.95) / (1 − tol)

  정격 전력은 P = I_lim² × R_ext,nom × (1 + tol)의 2배 이상(연속)입니다. 고른 E 계열 값으로 I_max = V_max / (R_ext,nom × (1 − tol) + 17.1 Ω) ≤ I_lim을 다시 확인합니다.
- **계산 예**: 5 V 선형 홀 센서, `gnd` 배선, 데이터시트의 권장 동작 조건 source 전류 최대 10 mA(단락 보호 언급 없음, 따라서 (a) 불가). V_max = 5.25 V, I_lim = min(10, 60, 57) = 10 mA. R_ext,nom ≥ (5.25 V / 10 mA − 17.1 Ω) / 0.95 = (525 − 17.1) / 0.95 ≈ 535 Ω → **560 Ω ±5 %**. 확인: 5.25 / (560 × 0.95 + 17.1) = 5.25 / 549.1 ≈ 9.6 mA ≤ 10 mA. 전력: (10 mA)² × 588 Ω ≈ 59 mW → **0.125 W 이상, 0.25 W 권장**. 같은 센서가 sink만 10 mA를 보장하고 source 값이 없다면 `gnd` 배선에는 쓸 수 없습니다(기계식).
- **계단에 주는 영향**: 닫힌 노드가 레일이 아니라 V_closed ≈ V_out × R_path / (R_path + R_out) 근처가 됩니다(R_path = R_ext + 18 Ω + Ron, R_out = 센서 출력 저항 또는 전류 제한, `gnd` 배선 기준). 센서 출력이 강할수록 노드가 덜 움직입니다: 출력 저항이 20 Ω인 5 V 센서라면 노드가 4.2 V 근처에 머물러 키보드가 눌림으로 보지 않으므로 직결로 잴 수 없습니다(기계식). 시간축으로는 노드 RC가 R_path × C_node로 늘어납니다. 리드와 센서 핀(50–100 pF)뿐이면 560 Ω에서도 약 60 ns 이하로 무시할 수 있고, 키보드가 센서 출력에 필터 커패시터(예: 100 nF)를 달았다면 τ ≈ R_path × 100 nF(560 Ω이면 약 58 µs, R76만일 때 약 2 µs)가 됩니다. 키보드 스캔(수십 µs–ms)과 비슷하거나 짧을 수 있고 `act` 온셋은 그만큼 이르게 찍히므로, `sense`를 쓰거나(V_closed가 SENSE 임계값 약 0.84 V보다 충분히 낮을 때) 6의 스코프로 τ와 V_closed를 재서 결과와 함께 기록합니다.

**기계식 방법((L) 또는 (c)를 확인할 수 없을 때, 또는 직결도 외부 저항도 맞지 않을 때).** 센서 출력에 아무것도 잇지 않고 키를 실제로 누릅니다: 솔레노이드로 키캡을 누르는 지그(보드의 솔레노이드 출력, 키 리포트 짝짓기는 후속 작업)나 7장의 리니어 스테이지. 결과에 자석 이동 시간이 들어가는 대신 센서와 TMUX1101에 전기적 부담이 없습니다.

**절차**
1. **센서 확인.** 키보드 회로도나 실측으로 센서의 VDD/GND/OUT 핀을 찾고, 품번으로 데이터시트를 찾아 출력 형식(푸시풀/오픈 드레인)과 출력 단락 동작(보호 여부, 최대 단락 전류, 허용 시간)을 봅니다. (L)의 I_sens(배선 방향의 source/sink)와 (a)–(c)를 적어 두고 I_lim을 계산합니다. (L)이나 (c)를 확인할 수 없으면 기계식, (a)–(b)를 확인할 수 없으면 위 식으로 고른 외부 직렬 저항을 답니다. 오픈 드레인/풀업 디지털 홀 스위치는 풀업이 전류를 정하므로 일반 스위치와 같습니다(`SWITCH`도 됨).
2. **멀티미터로 극성 확인.** 키보드를 USB에 꽂은 채(보드 DUT 포트) 센서 VDD와 OUT을 GND 기준으로 잽니다: VDD, 쉴 때 OUT, 키를 끝까지 눌렀을 때 OUT. 자석 방향에 따라 눌렀을 때 OUT이 **내려가는** 배치와 **올라가는** 배치가 있습니다(같은 키보드 안에서는 보통 같음).
3. **VSW 점퍼**를 센서 VDD(3.3 V/5 V)에 맞춥니다(조건 (c)). **B는 VSW보다 높은 곳에 절대 잇지 않습니다**(TMUX1101의 A/B는 0 V–VSW 안이어야 함, 넘으면 내부 ESD 다이오드로 전류가 흐름). 외부 직렬 저항을 쓰면 B 리드 쪽에 넣습니다.
4. **리드 연결**(짧게, 10 cm 안팎, 꼬아서; `JP6` B=GND는 열어 둠, DUT USB로 GND 공통):

| 눌렀을 때 OUT | A | B | `CLICKCH` |
|---|---|---|---|
| 내려감 | 센서 OUT | **같은 센서의 GND 핀** | `k<usage> gnd sense`(쉴 때 OUT이 SENSE 임계값, DUT 쪽 약 0.84 V보다 충분히 높으면) 또는 `gnd act` |
| 올라감 | 센서 OUT | **같은 센서의 VDD 핀**(다른 레일이 아니라 그 센서의 전원 핀, ≤ VSW) | `k<usage> vcc act`(쉴 때 OUT이 이미 임계값 위라 `vcc sense`의 엣지가 없음) |

5. **한계 설정.** 측정 페이지(`web/benchmark`, 펌웨어 0.11.5 이상)에서 ‘클로저 모드’를 **홀 센서 출력**으로 고르면 페이지가 `CLOSERLIM HALL`을 보내고 `CLOSERLIM;profile=hall;max_ms=20;duty_pct=10` 응답과 보드 정보의 ‘클로저 한계’로 확인합니다. 측정을 시작할 때마다 페이지는 먼저 `STATUS`로 보드의 현재 한계를 새로 읽고, 보드가 리셋되어 `SWITCH`로 돌아갔거나 더 느슨하면 `CLICKRUN` 전에 다시 보내며, `CLICKRUN` 직전에 `STATUS`로 한계가 유지되는지 한 번 더 확인합니다. 보드에 이미 더 엄격한 한계(터미널의 `CLOSERLIM <max_ms> <duty_pct>`, 예: 10 ms/5 %)가 있으면 그대로 두고, 한 값만 더 엄격하면 두 조건을 모두 만족하는 사용자 값(예: 10 ms/30 % → `CLOSERLIM 10 10`)을 보냅니다. 페이지 없이 재는 경우에는 시리얼 터미널로 `CLOSERLIM HALL`을 보내고 같은 응답을 확인합니다(터미널을 닫고 페이지를 연결해도 프로필은 리셋 전까지 유지되며, 페이지 로그의 `STATE`에서 `closer_lim=hall`로 확인). 보드가 리셋되면(`STATE reset=`) 다시 보냅니다.
6. **계단 확인.** 스코프 포트(J17 1-2 → J8, 트리거 J3 MARKER)를 연결하고 먼저 `PULSE 1`, 그다음 `PULSE 20`을 보내 A 노드가 쉴 때 전압에서 B 레일 쪽으로 µs 안에 가고(외부 저항이면 V_closed와 τ를 기록) 펄스 뒤 원래 값으로 돌아오는지, 그리고 그동안 키 하나만 눌렸다 떼어지는지(다른 키가 같이 바뀌지 않는지) 봅니다. 전류는 R76 양단 전압 / 18 Ω으로 보고 **I_lim을 넘으면 즉시 멈추고**(`STOP`) 외부 저항(더 큰 값)이나 기계식으로 바꿉니다. 측정 중에는 J17을 빼 둡니다(tech-debt의 R74 메모).
7. **측정.** `CLICKRUN <interval> <hold> <count>`, hold ≤ 20, hold/interval ≤ 10 %(예: `CLICKRUN 200 20 1000`; 듀티는 실제 닫힌 시간과 최악값 hold + 2 ms로 계산하므로 정확히 10 %인 패턴은 회차가 조금씩 늦어질 수 있음, `STATE closer_waits`). 키보드 소프트웨어의 작동점/래피드 트리거 설정은 측정 중 고정하고 기록합니다. `CLOSE`도 20 ms 펄스가 되지만 일부러 쓸 이유는 없습니다.

**동작과 한계**
- **SENSE 온셋(`gnd sense`)**: 쉴 때 선형 센서의 OUT은 보통 VDD/2 근처(3.3 V에서 약 1.65 V)라 임계값보다 높고, 닫히면 0 V 가까이 떨어져 엣지가 생깁니다. 노드가 레일로 가는 시간은 리드와 센서 출력 커패시턴스로 정해지며 µs 미만입니다. 쉴 때 OUT이 0.84 V에 가깝거나 아래이면 `act`(클로저 명령 시각, TMUX 턴온 수십 ns)를 씁니다.
- **키보드 펌웨어가 순간적인 전 범위 점프를 센서 고장으로 볼 수 있습니다.** 일부 펌웨어는 보정 범위를 벗어난 값(레일에 붙은 값)이나 한 스캔 안의 큰 변화를 고장/분리로 보고 무시하거나 그 키를 끕니다. 6의 `PULSE 20`에서 리포트가 나오지 않으면 이 경우이고, 직결로는 잴 수 없습니다(7장).
- **센서 전원을 스캔하는 키보드**(행마다 센서 전원을 껐다 켬): 꺼진 동안 OUT이 0 V라 열린 상태에서도 SENSE에 스캔 펄스가 보입니다(`EV;src=sense`가 계속). `act`를 씁니다. 올라가는 배치에서 B를 **같은 센서의 VDD 핀**에 잇는 이유도 이것입니다: 전원이 꺼질 때 B도 함께 0 V라 꺼진 센서의 OUT에 전원을 밀어 넣지 않습니다(다른 상시 레일에 이으면 출력 핀 ESD 다이오드로 역전류).
- 결과는 "센서 출력이 레일로 간 순간 → 첫 리포트"입니다. 실제 키 누름에는 자석이 작동점까지 움직이는 시간과, 레일 점프가 아닌 완만한 변화에 대한 키보드의 ADC 필터/작동점 판정이 더 있으므로, 작동점 자체와 실제 누름 전체는 7장의 일입니다.

---

## 5. 회로도와 ERC

- 계층 구조: 루트 + 하위 시트 7개(Power, MCU, USB, Closers, EM driver, Solenoid driver, Reference device). 시트 사이는 글로벌 레이블, 전원은 파워 심볼과 PWR_FLAG로 연결했습니다. MCU의 미사용 핀은 모두 No-Connect입니다.
- **KiCad 9 표준 라이브러리만** 씁니다.
- 검증(KiCad 9.0.9, `kicad-cli sch erc --severity-all`): **오류 0, 경고 0, 제외 2**.
  - 제외 1: USB3300 `REG_EN`(양방향)이 +3V3(AMS1117 출력)에 연결됨. 내부 1.8 V 레귤레이터를 켜기 위한 의도된 연결이라 v0.9에서 사유와 함께 `erc_exclusions`에 넣었습니다.
  - 제외 2: USB3300 15번과 26번 핀(VDD1.8)은 데이터시트(DS00001783C)에 따라 하나의 디지털 1.8 V 레일(`PHY_VDD18`, 4.7 µF 2개)로 묶었습니다. 29번 핀(VDDA1.8)은 데이터시트대로 별도 넷 `PHY_VDDA18`(4.7 µF)로 둡니다. KiCad 심볼은 15번과 26번 핀을 둘 다 Power output으로 정의해 이 연결에 "Power output 대 Power output" 오류를 내므로, 이 핀 쌍 하나만 `itlubs-bench.kicad_pro`의 `erc_exclusions`에 사유와 함께 제외했습니다(생성기의 UUID가 결정적이라 다시 생성해도 유지됩니다). 다른 Power output 충돌은 그대로 오류로 잡힙니다.
- H743의 VCAP 두 핀은 심볼에서 Power output이라 같은 넷이면 ERC 오류가 나므로 VCAP1/VCAP2로 나누고 각각 2.2 µF를 달았습니다(칩 내부에서 연결됨).
- `different_unit_net` 규칙은 프로젝트에서 꺼 두었습니다(KiCad 9.0.9 `kicad-cli`가 PWR_FLAG가 있는 넷에서 이 검사 중 segfault). 다중 유닛 심볼이 없어 놓치는 검사는 없습니다.
- CI: `kicad-erc` 잡이 `--severity-error --exit-code-violations`로 실행합니다.
- `tools/gen_schematic.py`가 회로도를 만듭니다. v0.9에서 뺀 부품은 `with removed():` 안에 남겨 두어 나머지 부품의 참조 번호와 UUID가 바뀌지 않게 했고(ERC 제외와 PCB 대응 유지), 새 부품은 맨 끝에 붙입니다: 오실로스코프 포트 `scope_port()`, v1.0 기준 기기 `reference_device()`(Closers 시트에 J18과 R77, 새 시트 `refdev.kicad_sch`에 U27 이하). 그래서 v0.9 부품의 참조 번호와 UUID는 그대로입니다. GUI에서 편집을 시작하면 다시 생성하지 마세요.
- PCB 배치와 배선은 6장에 있습니다.

### 5.1 회로 시뮬레이션 (`hardware/sim`)

ngspice 42로 다섯 경로를 코너 스윕합니다(`python3 hardware/sim/run.py`, CI `sim` 잡). 전원 예산은 해석식 스크립트 `python3 hardware/sim/power_budget.py --check`(같은 잡, 결과 `sim/results/power_budget.md`)입니다. 결과 표와 그림, 모델 출처와 가정은 [`sim/README.md`](sim/README.md)에 있습니다. 요약:

| 경로 | 결과 |
|---|---|
| 클로저 → SENSE1 | 0.22–5.48 µs(DUT 1.8/3.3/5 V, 풀업 10–100k, 0–100 nF, 0–70 °C, 부품 코너, R76 18 Ω ±5 %). 고정 오프셋 0.67 µs, 남는 가변 오차 −0.45/+4.81 µs(한계 ±5 µs). TMUX1101 피크 272 mA(100 nF, 5.25 V DUT; 정격 300 mA). J17(스코프)을 A에 끼워도 누름 27 ns 이내 |
| MOTION → TIM2_CH3 | 핀 50 % → 출력 4–85 ns, 엣지 시작부터 10–244 ns(센서 하강 시간이 대부분) |
| 솔레노이드 | 빠른 감쇠 Vds 35 V 이하, 느린 감쇠 12.2 V. 명령 → 0.6 A: 0.35–3.6 ms(L 5–50 mH), 놓기(10 %까지) 느린 감쇠 1–11 ms, 빠른 감쇠 0.2–1.9 ms. SOL_SENSE는 명령 뒤 0.13–0.17 µs |
| 12 V | 솔레노이드 + EM 2.13 A 동시 기동에서 +12V 최저 10.3 V. 핫플러그 오버슈트 없음(11.8 V, 전해 ESR로 감쇠) |
| 스코프 버퍼 (OPA365) | 위상 여유 57–69°(generic), 67–84°(TI 모델), 1 m 동축 + 프로브에서 1.5 V 엣지 상승 55 ns(슬루 25 V/µs) |
| 전력 예산 (v1.0, `power_budget.py`) | 기준 기기 +3V3 +49/+77 mA(일반/최대). +3V3 최대 0.35 A, +5V 최대 0.86 A(F1 한계 1.12 A), AMS1117 Tj 최대 90 °C, 5.00 V 입력 여유 1.53 V. 4.40 V 입력 + 500 mA DUT 최악 조건 여유 0.93 V(v0.9 0.94 V, 2.5절) |

이 시뮬레이션으로 R25/R26을 100k → 330k, R74를 1M → 10M으로 바꿨습니다(값만, 풋프린트 동일, 2.3절과 2.8절). 또 TMUX1101 피크 전류 때문에 U9와 CH1_A 사이에 **R76 18 Ω(0402, C25084)**을 넣었습니다. 요구한 22 Ω은 누름 가변 오차가 +5.53 µs로 5 µs 한계를 넘어, 두 조건(피크 ≤ 300 mA, 가변 오차 < 5 µs)을 함께 지키는 가장 큰 값 18 Ω을 골랐습니다(`sim/README.md`의 비교 표). PCB는 `tools/rework_closer_r76.py`로 U9 주변만 고쳤습니다(6.6절).

### 데이터시트로 확정할 항목
- TMUX1101: VSW 5 V에서 SEL 입력 임계값(3.3 V 구동), Ron, 누설. **확인함**(SCDS410D): VIH 1.49 V(5 V), 1.35 V(3.3 V) → 3.3 V 구동 OK. Ron 1.8/4.5 Ω(5 V typ/max), 3.7/9.5 Ω(3.3 V). 누설 ≤ 0.3 nA(85 °C). 100 nF DUT 커패시터 방전 피크(직렬 저항 없이 약 2.6 A)가 Ipeak 300 mA를 넘던 문제는 R76 18 Ω으로 해결(272 mA, 5.25 V DUT, fast 코너).
- TLV3501: SHDN 극성(현재 GND = 동작으로 가정). **확인함**: TI 모델과 데이터시트 모두 SHDN < V+ − 1.7 V에서 동작.
- OPA365(U26, OPA354AIDBVR가 JLC 재고 0이라 교체, 6.8절 4): +5 V 단일 전원에서 입력 범위(0–5 V, 레일-투-레일)와 100 Ω 뒤 케이블 용량 부하에서의 안정성. **확인함**(SBOS365G): 입력 범위 (V−) − 0.1…(V+) + 0.1 V(제로 크로스오버), 출력 레일까지 10 mV, 2.2–5.5 V, 단위 이득 안정, 순수 용량 부하 약 1 nF까지 안정, SOT-23-5 핀 배치(1 OUT, 2 V−, 3 +IN, 4 −IN, 5 V+)가 OPA354 DBV와 같아 풋프린트와 배선은 그대로. **시뮬레이션함**: 솔레노이드 분압 최대 3.2 V(빠른 감쇠 포함). 위상 여유 57°(부하 없음)…66°(1 nF) generic, TI 모델 67°…84°, 프로브 쪽 오버슈트 2 % 이하. 대가로 엣지가 OPA354보다 느립니다(250 → 50 MHz, 150 → 25 V/µs: 1.5 V 엣지 상승 약 10 → 50 ns, 지연 약 8 → 35 ns). 디버그 포트라 측정값(SENSE/MOTION 캡처)에는 영향이 없습니다.
- DRV8871: ILIM 값(현재 30 kΩ → ITRIP 2.13 A). EM OUT 부하는 불명입니다. 시뮬레이션에서 EM 2 A와 솔레노이드를 함께 켜도 +12V 최저 10.3 V(UVLO 6.4 V).
- 솔레노이드: TSN0101B의 코일 저항과 인덕턴스(1.2 A 가정), SMAJ18A 클램프 전압, BUK9M15-60EX의 5 V Rds(on)과 LFPAK33 발열, 빠른 감쇠/느린 감쇠 중 기본값. **시뮬레이션함**(인덕턴스 5–50 mH 가정): 빠른 감쇠 Vds 최대 35 V(60 V의 58 %), TVS 펄스당 최대 25 mJ / 26 W, FET 평균 10 mW. 인덕턴스와 풀인 전류는 실측이 필요합니다.
- USB3300: VBUS 핀 처리(장치 모드에서는 VBUS 감지를 끔), 1.8 V 핀 커패시터 값과 배치.
- H743 VOS0(480 MHz) 사용 여부(현재 400 MHz).

---

## 6. PCB 레이아웃 (v1.0)

> **주문 전 상태.** 아래 파일은 제조사에 올리지 않았고 주문도 하지 않았습니다. 6.8의 확인 항목을 끝낸 뒤 주문하세요.

### 6.1 보드와 커넥터 배치

- **크기 84 × 94 mm**(v0.9 84 × 72 mm에서 기준 기기 자리로 **위 변을 22 mm 늘림**. v0.8은 100 × 100 mm), 1.6 mm, 4층, 모서리 M3 구멍 4개(위쪽 두 개는 새 위 변으로 옮김). 부품은 **윗면에만** 실장합니다(SMT 145개, 스루홀 17개, DNP 2개).
- **v1.0 기준 기기 구역**: 늘린 22 mm 띠(보드 좌표 y < 0)에 U27, Y3, J19(오른쪽 변, CONTROL J4 위), U28, J20과 JP7(왼쪽 위), D22, TP4와 수동 부품이 있습니다. v0.9 부품과 배선은 좌표가 그대로이고(`kicad_io.Y0 = -22`), 기존 구역에 새로 놓인 것은 J18(J7 위, U10 왼쪽), R77(CH1_A 탭), R86(H743 95번 핀 옆)뿐입니다. 판이 100 × 100 mm 안이라 JLC PCB 가격 구간은 같습니다. 판을 넓히지 않고 기존 구역에 넣을 자리는 없었습니다(LQFP-64 + USB-C + 헤더 두 개).
- v0.8에서 J5(HS HID USB-C), FSUSB42(U7), J11 `CONTACT`, J12 `PC IN`과 그 비교기, J15 `SOL12V`, `JP4`, 클로저 3채널(TMUX1101, 비교기, CPC1017N 자리, 단자, `B=GND` 점퍼)을 빼고 **전체를 다시 배치/배선**했습니다. ULPI와 DUT HS 쌍은 v0.8에서 검증한 기하를 그대로 옮겼습니다(`tools/ulpi_v08.json`, MCU 기준 상대 좌표, `route_pcb.py copy_ulpi`).
- 커넥터는 쓰임새별로 변을 나눴습니다.
  - **왼쪽 변(12 V 쪽)**: 12 V 잭 J1(위), 솔레노이드 출력 J16(가운데), EM 출력 J14(아래). 12 V 루프(F2/F3, D2/D3/D16–D19, C52, Q1, U24, C51)가 모두 왼쪽 1/3 안에 있습니다.
  - **오른쪽 변(USB)**: PC USB-C J4(위)와 DUT USB-A J6(가운데)를 나란히 둡니다.
  - **아래 변(측정 신호)**: 클릭·키 직결 J7과 `B=GND` JP6, 프로브 GND 고리 TP3, 오실로스코프 J8, 그 위의 소스 선택 헤더 J17, 그 오른쪽에 MOTION 나사 단자 J13, 오른쪽 아래 모서리에 MARKER 헤더 J3. 사용자가 측정 중에 만지는 선이 한 변에 모입니다.
  - 위 변: 리셋 SW1, SWD J2. VSW 점퍼 JP1은 MCU 오른쪽, 솔레노이드 감쇠 점퍼 JP5는 Q1 옆입니다.
- **커넥터 표와 실크**. 사용자가 배선하는 커넥터마다 **한글 용도 라벨**을 앞면에 넣었습니다(TrueType `Noto Sans CJK KR`, 0.85–1.2 mm, 0.9 mm 미만은 굵게. Gerber에서 외곽선으로 바뀌므로 제조사에는 글꼴이 필요 없음). 위치는 `tools/finish_pcb.py`가 패드, 부품 외곽(코트야드), 다른 실크를 피해 고르고(`KLABELS`, 고정 자리 `KPOS`), 핀 라벨(`A`/`B`, `SIG`/`GND` 등)은 핀 바로 옆에 둡니다. 패드 위나 부품 밑에 들어가는 실크는 없습니다(DRC `silk_overlap`은 D4 자기 외곽선과 참조 번호 하나뿐).

  | Ref | 커넥터 | 실크(한글 용도) | 핀 라벨 / 영문 | 면 |
  |---|---|---|---|---|
  | J1 | 12 V 배럴 잭 | 12V 전원 (솔레노이드·EM, 3A 이상) | | 앞 |
  | J16 | 5.08 mm 2핀 | 솔레노이드 출력 | (+12V, SW: 무극성 부하) | 앞 |
  | J14 | 5.08 mm 2핀 | 전자석(EM) 출력 | `EM OUT` | 앞 |
  | J7 | 5.08 mm 2핀 | 클릭·키 직결 | `B` `A` (나사 순서) | 앞 |
  | JP6 | 솔더 점퍼(열림) | | `B=GND` | 앞 |
  | J8 | 5.08 mm 2핀 | 오실로스코프 (SIG GND) | `SIG` `GND` (나사 순서) | 앞 |
  | J17 | 2×4 2.54 mm 헤더 | 스코프 선택 (점퍼 1개) | `A` `MOT` `SOL` `MRK` | 앞 |
  | TP3 | GND 고리(Keystone 5001) | 프로브 GND | `GND` | 앞 |
  | J13 | 5.08 mm 2핀 (KF128) | 센서 MOTION 직결 (단자 오른쪽, 세로) | `GND(3번)` `MOTION(9번)` (나사 순서) | 앞 |
  | J3 | 2.54 mm 2핀 헤더 | 마커 | `OUT` / `GND` (로직 분석기 / 스코프 트리거) | 앞 |
  | J4 | USB-C | PC 연결 (웹, 전원) | | 앞 |
  | J6 | USB-A | 측정 장비(DUT) | | 앞 |
  | JP5 | 2핀 헤더(점퍼 끼움) | | `SLOW` (느린 감쇠) | 앞 |
  | J19 | USB-C (v1.0) | 기준 기기 USB (DUT 포트로 루프) | | 앞 |
  | J18 | 2×3 2.54 mm 헤더 (v1.0) | 기준 기기 입력 선택 | 아래 `A` `B` `TRG`, 위 `IN` `GND`, 오른쪽 `IN` | 앞 |
  | J20 | 1×6 2.54 mm 헤더 (v1.0) | 기준 기기 디버그 (SWD·UART) | `3V3` `GND` `DIO` `CLK` `TX` `RX` | 앞 |
  | JP7 | 1×2 2.54 mm 헤더 (v1.0, 열림) | 기준 기기 BOOT0 | `B0` `3V3` | 앞 |
  | TP4 | 테스트 패드 (v1.0) | 기준 기기 마커 | | 앞 |

  J13도 같은 단자 블록이며 핀 1(MOTION_EXT)이 오른쪽 나사, 핀 2(GND)가 왼쪽 나사입니다. 핀 라벨의 번호는 센서 핀 번호입니다(PAW3395 배치: 9번 MOTION, 3번 GND). J8은 v0.8 `SENS` 단자와 같은 부품(KF128-5.08-2P)입니다. 단자 블록이 변 쪽을 보게 돌려 놓았으므로 회로도 핀 2(SCOPE_OUT)가 왼쪽 나사, 핀 1(GND)이 오른쪽 나사가 되어 실크 "(SIG GND)"가 나사 순서와 같습니다. 보드 이름(`itlubs-bench v1.0`)은 뒷면에 있습니다.
- **v0.8에서 옮긴 것과 이유**:
  - **MOTION(J13)과 MARKER(J3)**: 위 변 → 아래 변 오른쪽. 클릭·키, 스코프와 함께 측정 신호를 한 변에 모으고, 12 V 루프(왼쪽 변)에서 50 mm 이상 떨어뜨렸습니다.
  - **J13을 나사 단자로 바꾼 재배치**(오너 요청, 2.54 mm 헤더 → KF128-5.08-2P): J13은 아래 변 J8 오른쪽, H4 구멍 바로 왼쪽에 놓고(나사 x 68.8 / 73.9 mm), 자리를 내려고 J8을 1.6 mm 왼쪽으로 옮겼습니다(SCOPE_OUT ESD D21은 J8 핀 라벨 사이로). MOTION 비교기 U23과 그 수동 부품(R57 직렬 1k, R58/R59 임계값·히스테리시스, R4/R5/C6 VTHM 분압, C49, ESD D15, 스코프 탭 R71)은 J13 바로 위 두 줄(DUT USB-A 아래)로 모았습니다. MOTION_EXT는 단자 → D15 → R57 → U23과 R71 탭까지 합쳐 20 mm이고, 12 V 부품에서 50 mm 이상 떨어져 있습니다. 판 크기(84 × 72 mm)는 그대로입니다. MARKER J3은 2.54 mm 헤더로 남겼습니다(로직 분석기 / 스코프 트리거용). 한글 라벨 `센서 MOTION 직결`은 J13과 J3 사이에 세로로 넣었습니다.
  - **클로저 채널(J7, U9 TMUX1101, U11 TLV3501)**: 아래 변 가운데. 가장 가까운 12 V 부품(U24)까지 약 26 mm. A 노드(CH1_A)는 단자 → ESD → TMUX(R76 18 Ω 경유) → 분압 → 비교기와 스코프 탭(R70)까지 합쳐 33 mm, 비교기 출력 SENSE1은 MCU PA15까지 58 mm입니다(디지털 엣지, 약 0.4 ns).
  - **스코프 포트(J17, U26, J8)**: 새로 추가. 선택 헤더를 클로저와 MOTION 사이에 두어 소스 탭(220 Ω) 선이 짧고(CH1_A 16 mm, MOTION 17 mm, MARKER 20 mm), 버퍼 U26은 J8 바로 위입니다. 솔레노이드 드레인 탭만 Q1(왼쪽 변)에서 오므로 길지만(분압 뒤 53 mm), 1/11 분압 뒤의 저임피던스(0.9 kΩ) 신호이고 측정 경로가 아닙니다.
  - **DUT USB-A(J6)**: 오른쪽 변 가운데로, PHY(U8)에서 ESD(U5)를 거쳐 J6까지 쌍 길이 26 mm(FSUSB42를 뺀 만큼 짧아짐).
  - **SW1(리셋)**: J1 위쪽 → SWD 헤더 J2 옆.
  - **12 V 잭 J1**: 하나뿐인 12 V 입력. J15를 빼면서 솔레노이드 폴리퓨즈 F3가 잭 바로 아래로 왔습니다.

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
| USB_HS / USB_FS | 0.28 (쌍 간격 0.17) | 0.15 | DUT D± / CTL D± |
| ULPI | 0.2 | 0.15 | ULPI_D0–D7, CK, DIR, NXT, STP, RST |
| Closer | 0.3 | **0.3** | 클로저 A/B 노드, MOTION 입력 |

`itlubs-bench.kicad_dru`의 추가 규칙: USB 쌍과 바깥층 GND 채움 사이 0.5 mm, Closer와 HighCurrent 사이 **1.0 mm**, HighCurrent와 채움 사이 0.4 mm. 제조 규칙은 JLC 4층 기준(최소 선폭/간격 0.127 mm, 비아 드릴 0.3 mm만: 작은 비아 0.45/0.3 mm, 링 0.075 mm, JLC 표준 "0.3mm/(0.4/0.45mm)" 등급, 외곽까지 0.3 mm)입니다. 0.2 mm 드릴은 쓰지 않습니다(6.8절 3). HighCurrent 선은 `review_fixes.py`가 간격이 허락하는 만큼 1.0 mm까지 넓히고, 0.8 mm 밑으로 남은 것은 솔레노이드 게이트(SOL_GATE 0.3 mm, 전류 없음)뿐입니다.

### 6.4 중요 넷에서 지킨 것

- **USB HS D+/D− 90 Ω 차동 (DUT 쌍)**: L1 마이크로스트립(In1 GND 기준), 선폭 0.28 mm, 간격 0.17 mm. Hammerstad–Jensen + 결합 보정으로 약 90 Ω(솔더마스크 아래에서는 몇 Ω 낮음)입니다. 쌍은 스크립트로 직접 그립니다(`route_pcb.py preroute()`): PHY → USBLC6(U5) → DUT USB-A, CONTROL은 MCU → USBLC6 → USB-C. PHY 핀 순서 때문에 D+를 비아로 한 번 B.Cu로 내려 D− 아래를 건너게 했고(약 3 mm), 그 밑 In2에는 **GND 섬**(구간 양옆 1 mm, `review_fixes.py`)을 두어 쌍이 어디서나 GND를 기준으로 합니다. 쌍이 층을 바꾸는 비아마다 0.65 mm 안에 GND 복귀 비아가 있고, 이 비아가 In1 GND와 In2 GND 섬을 잇습니다. `tools/check_ulpi.py`가 USB_HS 넷의 B.Cu 구간이 +3V3 면 위를 지나지 않는지 CI에서 검사합니다(0.00 mm). 쌍 근처 바깥층 채움은 0.5 mm 떨어뜨렸습니다. KiCad는 `DP/DM` 이름을 차동쌍으로 인식하지 못해 차동쌍 DRC는 적용되지 않습니다(기하는 스크립트가 보장).
- **USB HS 90 Ω 차동 (기준 기기 쌍, v1.0)**: DUT 쌍과 같은 기하(L1, 0.28/0.17 mm, In1 GND 기준)입니다. U27 PB6/PB7 → USBLC6(U28) → USB-C J19, CONTROL 쌍과 같은 방식(`route_pcb.py`의 ESD 분기와 USB-C A6/B6/A7/B7 점퍼)을 `rework_refdev.py`가 복사합니다. 길이 D+ 17.5 mm, D− 19.1 mm(B.Cu 점퍼 1.0 mm씩, 비아 2개씩), 점퍼 아래 In2에는 GND 섬과 복귀 비아(`review_fixes.py`, DUT 쌍과 같음). `check_ulpi.py`가 이 쌍의 B.Cu 구간도 +3V3 면 위가 아닌지 검사합니다(0.00 mm). 쌍 넷은 넷 클래스 USB_HS(`/Reference device/REF_D?`)입니다.
- **ULPI**: PHY(U8)를 MCU 바로 아래에 두고, v0.8에서 검증한 ULPI 배선을 MCU 기준 상대 좌표로 그대로 옮겨 잠갔습니다(`tools/ulpi_v08.json`, Freerouting 전). 그래서 길이와 비아가 v0.8과 같습니다. MCU의 ULPI 핀이 패키지 세 변에 흩어져 있어(STP/DIR/NXT 왼쪽, D0–D6/CK 아래, D7 위) 길이가 7.7–36.6 mm로 벌어집니다.

  | 넷 | 길이 (mm) | CK 대비 (mm / ps) |
  |---|---|---|
  | ULPI_CK | 19.9 | 0 |
  | D0 / D1 / D2 / D3 | 21.0 / 7.7 / 7.7 / 9.4 | +1.1 / −12.2 / −12.2 / −10.5 → +6 / −74 / −74 / −64 |
  | D4 / D5 / D6 / D7 | 9.4 / 13.5 / 15.7 / 25.9 | −10.5 / −6.4 / −4.2 / +6.0 → −64 / −39 / −25 / +36 |
  | NXT / STP / DIR | 28.3 / 36.6 / 34.3 | +8.3 / +16.6 / +14.4 → +51 / +101 / +87 |

  사행(미앤더) 맞춤은 하지 않았습니다. 60 MHz(주기 16.7 ns)에서 전체 편차 28.9 mm ≈ 175 ps, CK 대비 최대 +16.6 mm ≈ +101 ps(약 6 ps/mm)로 주기의 1 % 안쪽이고, USB3300 출력 지연과 STM32H7 셋업/홀드 여유(ns 단위)에 비해 작습니다. 사행을 넣으면 MCU-PHY 사이의 좁은 공간에서 다른 신호와 결합이 늘어 득보다 실이 크다고 봤습니다. `tools/check_ulpi.py`가 CI에서 각 선 ≤ 40 mm, 전체 편차 ≤ 32 mm, CK 대비 ≤ ±18 mm를 검사합니다. KiCad 9.0.9는 `.kicad_dru`에 간격 규칙이 함께 있으면 `length`/`skew` 규칙을 적용하지 않아 스크립트로 검사합니다. ULPI_RST는 정적 신호라 제외했습니다. F.Cu 구간은 끊김 없는 In1 GND면을 기준으로 하고, 비아 두 개로 B.Cu를 지나는 구간(CK, D5–D7, NXT, STP, DIR)은 In2 +3V3면을 기준으로 합니다(두 면은 디커플링 커패시터로 묶여 있고, 60 MHz 단일 종단 신호에서는 문제 되지 않는 수준). 층을 바꾸는 비아 12개마다 GND 비아를 붙였습니다: 10개는 1.6 mm 안(대부분 0.7 mm), MCU 쪽 D7 비아는 LQFP 패드 열과 신호선 사이에 자리가 없어 2.45 mm(MCU 몸체 아래), PHY 쪽 STP 비아는 기존 GND 비아까지 2.2 mm입니다.
- **EM OUT (DRV8871, 최대 3.6 A)**: 라우터가 EM_OUT1(U24 6번)에 패드 안 작은 비아 하나를 두므로, `review_fixes.py`(1b)가 이것을 6번 핀에서 1.2 mm로 바깥쪽으로 빠져 0.6/0.3 mm 비아 3개(0.75 mm 간격)로 B.Cu에 내려가는 경로로 바꾸고, PGND(7번) → C50 GND 연결을 그 비아 열 바깥으로 옮깁니다. 핀 위치에서 계산하므로 배치가 바뀌어도 그대로 동작합니다.
- **패드 밖 비아**: SMD 패드에 걸친 비아는 모두 패드 밖으로 옮기고 짧은 선으로 이었습니다(도그본, `review_fixes.py`). 남은 것은 **USB3300(U8) 노출 패드의 GND 비아 4개**뿐이며, 패드가 QFN 핀으로 둘러싸여 패드 밖으로 뺄 곳이 없어 그대로 두고 **비아 메움+캡(via-in-pad) 공정으로 주문**합니다(6.8의 10번, `fab/FAB-NOTES.txt`). `tools/check_via_in_pad.py`가 CI에서 SMD 패드에 걸친 비아를 찾고, 허용 목록은 U8 33번 패드 하나입니다.
- **크리스털**: HSE 25 MHz(Y1)는 MCU OSC 핀에서 패드 중심 기준 4–6 mm, PHY 24 MHz(Y2)는 XI/XO 핀에서 5–7 mm, 기준 기기 24 MHz(Y3)는 U27 위쪽 OSC 핀 바로 옆입니다. 부하 커패시터는 크리스털 패드에 붙였고, 크리스털 아래는 In1 GND면입니다.
- **디커플링**: VDD 핀마다 100 nF를 그 핀 바로 옆에 두고(배치 스크립트의 `ANCHOR`), 핀 → 커패시터 → 비아(In2 +3V3) 순서로 짧게 연결했습니다. 커패시터 GND 패드는 가장 가까운 비아로 In1에 내립니다. VCAP 2.2 µF와 PHY 1.8 V 4.7 µF도 같은 방식입니다.
- **12 V 고전류 루프와 타이밍 경로의 거리**: 12 V 부품은 모두 왼쪽 1/3(x < 32 mm)에 있습니다. 가장 가까운 거리(부품 중심): 클로저 스위치 U9 ↔ U24 26 mm, SENSE 비교기 U11 ↔ C52 27 mm, 스코프 헤더 J17 ↔ C52 34 mm, 스코프 버퍼 U26 ↔ C52 41 mm, MOTION 비교기 U23 ↔ C52 51 mm, J13 ↔ C52 58 mm. Closer 넷과 HighCurrent 넷 사이는 DRC 규칙으로 1.0 mm 이상입니다.
- **MOTION/SENSE 입력**: 비교기(U11, U23)를 단자 바로 옆에 두어 입력선이 짧고(MOTION_EXT 20 mm, 스코프 탭 포함), 각 입력 옆에 단자의 GND 핀이 있어 복귀 경로가 같은 커넥터로 돌아갑니다. 비교기 출력은 TIM2 하드웨어 캡처 핀(PA15, PA2)으로 갑니다.
- **GND**: In1 전면 + F/B.Cu 남는 곳 GND 채움 + 4 mm 격자 스티칭 비아.

### 6.5 DRC

`kicad-cli pcb drc --severity-all --schematic-parity` (KiCad 9.0.9) 결과: **오류 0, 미연결 0, 회로도 불일치 0**. CI(`kicad-drc` 작업)가 같은 검사를 `--severity-error --exit-code-violations`로 돌려 오류가 하나라도 있으면 실패하고, `tools/check_ulpi.py`로 ULPI 길이와 USB HS 기준면을, `tools/check_via_in_pad.py`로 패드에 걸친 비아를 검사합니다. 보고서 전체는 `fab/drc.rpt`에 있습니다.

남은 경고 20개는 모두 실크 관련이며 아래 이유로 면제했습니다(v0.9는 17개, 기준 기기가 3개 더함).

| 경고 | 개수 | 이유 |
|---|---|---|
| `silk_edge_clearance` | 18 | 판 가장자리에 걸치는 커넥터(USB-C J4/J19, USB-A, 배럴 잭, 터미널 블록)의 외곽 실크가 판 밖으로 나감. 부품 모양 그대로이고, JLC는 판 밖 실크를 잘라냄 |
| `silk_overlap` | 2 | D4(LED)의 참조 번호가 자기 외곽선에 닿음, J20의 참조 번호가 자기 외곽선에 닿음 |

한글 라벨은 TrueType 글꼴이라 CI 러너처럼 `Noto Sans CJK KR`이 없는 환경에서는 KiCad가 대체 글꼴로 크기를 계산해 실크 경고 개수가 조금 다를 수 있습니다(경고라 CI 결과에는 영향 없음). `fab/` 파일은 글꼴이 설치된 환경에서 만들었습니다(`fonts-noto-cjk`). `finish_pcb.py`는 글꼴이 없으면 멈춥니다.

### 6.6 제조 파일 (`hardware/kicad/fab/`)

| 파일 | 내용 |
|---|---|
| `itlubs-bench-v1.0-gerbers.zip`, `gerbers/` | Gerber X2(4층, 마스크, 실크, 페이스트, 외곽) + Excellon 드릴(PTH/NPTH 분리) |
| `bom-jlcpcb.csv` | JLCPCB BOM (Comment, Designator, Footprint, LCSC Part #). SMT 부품만 |
| `cpl-jlcpcb.csv` | JLCPCB CPL (Designator, Mid X/Y, Layer, Rotation). 회전은 JLC 보정 포함 |
| `bom-full.csv` | 전체 부품(스루홀 수작업, 미실장 포함), MPN과 LCSC 번호 |
| `itlubs-bench-v1.0.pdf` | 층별 도면 |
| `render-top.png`, `render-bottom.png` | `kicad-cli pcb render` 3D 렌더 |
| `drc.rpt` | DRC 보고서 |
| `FAB-NOTES.txt` | 주문 옵션 메모 (비아 메움+캡, 스택업, 마감, 스루홀, 점퍼, 12 V 어댑터) |

다시 만드는 순서(`hardware/kicad`에서, KiCad 9.0, Freerouting 1.9.0 + Java 21):

```
python3 tools/gen_schematic.py    # 회로도 (뺀 부품은 removed()로 번호 유지)
python3 tools/build_pcb.py        # 회로도 넷리스트 → 부품 배치, 판 84 x 94 (Y0 = -22), 넷 클래스, 스택업
python3 tools/route_pcb.py --workdir /tmp/fr --freerouting ~/tools/freerouting-1.9.0.jar
                                  # USB 쌍/고전류/디커플링 스크립트 배선, ULPI는 ulpi_v08.json 복사
                                  # → Freerouting (배치 직후의 보드에서 한 번만: 두 번 돌리면 비아가 겹침)
python3 tools/repair_route.py     # Freerouting이 남긴 미연결을 A* 미로 배선으로 마무리
python3 tools/finish_pcb.py       # GND 채움, 스티칭 비아, 실크 라벨, 채움 계산
python3 tools/review_fixes.py     # 고전류 선폭, EM_OUT1 비아 열, 패드 밖 비아, In2 GND 섬 + 복귀 비아
python3 tools/check_ulpi.py && python3 tools/check_via_in_pad.py
python3 tools/make_fab.py         # fab/ 전체 (FAB-NOTES.txt는 손으로 씀)
```

J13 나사 단자 재배치는 위 전체 흐름을 다시 돌리지 않고 배선된 v0.9 보드에 국소로 적용했습니다(나머지 배선, ULPI, USB HS 쌍은 그대로). `build_pcb.py`의 `MOTION_GROUP`이 새 자리이므로 전체 재생성도 같은 배치를 씁니다.

```
python3 tools/gen_schematic.py    # J13 풋프린트 = KF128-5.08 단자
python3 tools/rework_motion.py    # J13 교체, MOTION_GROUP 배치, 오른쪽 아래 구역의 선/비아와 바깥 GND 채움 제거
python3 tools/repair_route.py     # 그 구역 다시 배선 (SMD 패드 위에는 비아를 두지 않음)
python3 tools/finish_pcb.py && python3 tools/review_fixes.py
python3 tools/check_ulpi.py && python3 tools/check_via_in_pad.py && python3 tools/make_fab.py
```

R76(TMUX1101 직렬 18 Ω) 추가도 같은 방식의 국소 수정입니다. 회로도 생성기가 새 넷 `/Closers/CL1_S`(U9.1–R76.1)와 R76을 맨 끝에 붙이고, 스크립트가 U9.1 주변의 CH1_A 스텁 4개와 비아 하나를 지운 뒤 비아를 0.13 mm 옮겨 다시 잇고, R76을 R70과 R28 사이(U9 위)에 놓고 배선합니다. R28 참조 번호는 R28 위로 옮겼습니다. ULPI, USB 쌍, 다른 배선은 그대로입니다. 스크립트는 R76이 없는 보드에 한 번만 적용합니다.

```
python3 tools/gen_schematic.py        # R76, 넷 CL1_S
python3 tools/rework_closer_r76.py    # U9 주변 국소 수정, 채움 다시 계산
python3 tools/check_ulpi.py && python3 tools/check_via_in_pad.py && python3 tools/make_fab.py
```

**v1.0 기준 기기**도 같은 방식의 국소 수정입니다. `rework_refdev.py`가 v0.9 배선 보드에 새 부품을 넣고(넷리스트는 `build_pcb.export_netlist`, U2.95 패드 넷 → REF_TRIG), 외곽선을 위로 22 mm 늘리고(H1/H2 이동, 바깥층 GND 채움 제거, In1/In2 면 확장), 기준 기기 부품을 놓고(`build_pcb.py`의 `REFDEV` 고정 자리 + 핀 기준 배치), 새 부품 밑의 v0.9 선/비아를 지운 뒤, 기준 기기 USB 쌍과 U27 팬아웃(REF_TX/REF_RX는 B.Cu로 J20까지)을 스크립트로 그립니다. 나머지는 `repair_route.py`가 배선합니다. ULPI, DUT 쌍, 다른 v0.9 배선은 그대로입니다. 스크립트는 U27이 없는 보드에 한 번만 적용합니다.

```
python3 tools/gen_schematic.py        # refdev.kicad_sch, J18/R77, PB8 = REF_TRIG
git show ea3cc63:hardware/kicad/itlubs-bench.kicad_pcb > itlubs-bench.kicad_pcb   # v0.9 배선 보드에서 시작
python3 tools/rework_refdev.py        # 판 +22 mm, 부품 추가/배치, USB 쌍, 팬아웃
python3 tools/repair_route.py         # 나머지 배선 (약 3분)
python3 tools/finish_pcb.py && python3 tools/review_fixes.py
python3 tools/rework_refdev_boot1.py  # 리뷰 반영: BOOT1(PB2) 10k 풀다운 R87 (0402)
python3 tools/check_ulpi.py && python3 tools/check_via_in_pad.py && python3 tools/make_fab.py
```

실크만 고칠 때는 `python3 tools/finish_pcb.py --silk-only`(채움과 스티칭은 그대로)를 쓰면 됩니다. `review_fixes.py`는 보드 파일 옆에 `.kicad_pro`가 있는 자리에서 돌리세요(없으면 채움이 기본 규칙으로 계산되어 DRC 간격 오류가 납니다). Freerouting은 매번 결과가 조금씩 다르지만, ULPI와 HS 쌍은 스크립트가 미리 그려 잠그므로 `check_ulpi.py` 결과는 같습니다.

### 6.7 JLCPCB 비용 (5장, 2026-12-17 JLC 견적 화면과 부품 API)

| 항목 | 금액(USD) |
|---|---|
| PCB 4층 84×72 mm, 5장, JLC04161H-7628 (기본) | 8.00 |
| 무연 HASL | +5.20 |
| 비아 Epoxy Filled & Capped (via-in-pad, U8 노출 패드 때문에 필요; Horizontal Electroless Copper Plating 포함) | +20.67 |
| 0.2 mm 비아 옵션(+17), 4-wire Kelvin 테스트(+17), Tg155(+3.5) | 0 (모든 비아를 0.3 mm 드릴로 바꿔 빠짐, 6.8절 3) |
| PCBA 셋업 + 스텐실 | 약 10–35 (추정) |
| 확장(Extended) 부품 로딩비 25종 × $3 | 75 |
| SMT 부품값 (LCSC 가격, 최소 수량 반영) | 약 155 (OPA354 기준) → OPA365로 바꾼 뒤 약 144 |
| SMT 조인트 약 460개 × 5장 | 약 4 (추정) |
| 스루홀 부품값 (단자 5, USB-A, 잭, 헤더, 220 µF, GND 고리; 직접 납땜 또는 JLC THT) | 약 25 (추정) |
| UPS DDP 배송 | 약 24.82 |
| **합계 (배송 포함)** | **약 315–340** (배송 제외 약 290–315) |

PCB는 0.2 mm 비아 옵션이 빠져 $71.37 → $33.87입니다(5장). SMT 부품값에서 STM32H743VIT6(C114409)은 개당 약 $11.5(5개 약 $58)로 가장 큰 몫입니다. OPA354AIDBVR(C36384, 1개 가격 $4.39, 재고 0) → OPA365AIDBVR(C96626, $2.08)로 5장에 약 $11.5 줄었고, 둘 다 확장 부품이라 로딩비 종류 수(25)는 같습니다. 남은 TLV3501은 MX3501T23(C5359092), TMUX1101은 TPTMUX1101(C47117642)로 바꾸면 조금 더 줄지만 데이터시트 확인이 필요합니다. 측정 경로(비교기, 클로저, ESD)는 비용 때문에 바꾸지 않았습니다. 셋업, 조인트, 스루홀 줄은 견적 화면 값이 아니라 추정입니다.

**v1.0 기준 기기 추가분** (2026-12-23 JLC 부품 API, LCSC 단가):

| 항목 | 장당 (USD) | 비고 |
|---|---|---|
| CH32V305RBT6 (C5187529, 확장 부품) | 2.98 | 새 확장 부품 종류는 이것 하나 → 로딩비 **+$3**(주문당 한 번) |
| USB-C TYPE-C-31-M-12 (C165948) | 0.19 | J4와 같은 부품 |
| USBLC6-2SC6 (C7519) | 0.16 | U3/U5와 같은 부품 |
| 24 MHz 크리스털 (C70590) | 0.09 | Y2와 같은 부품 |
| 저항 10개, 커패시터 12개, LED (기본 부품) | 약 0.3 | |
| 헤더 J18/J20/JP7 (스루홀, 직접 납땜) | 약 0.1 | |
| **합계** | **약 3.7** | |

- **2장**: 약 $3 + 2 × $3.7 ≈ **$10.5**, 5장: 약 $3 + 5 × $3.7 ≈ **$22** 늘어납니다. SMT 조인트는 장당 약 100개 늘지만(LQFP-64, USB-C, 수동 부품) 조인트 단가가 작아 위 합계에 비해 무시할 만합니다.
- PCB: 84 × 94 mm로 커져도 100 × 100 mm 안이라 JLC 4층 가격 구간(5장 $8 기본)은 같습니다. 견적 화면에서 한 번 더 확인하세요.

### 6.8 주문 전에 확인할 것

1. **임피던스** (주문 전 확인으로 남김): JLC 임피던스 계산기에서 JLC04161H-7628, L1 기준 차동 0.28/0.17 mm가 90 Ω ± 10 %인지 확인하고, 주문 시 해당 스택업을 지정하세요. 다르면 `route_pcb.py`의 `W_PAIR`, `GAP`만 바꾸고 다시 생성합니다.
2. **CPL 회전** (주문 전 확인으로 남김): JLC 주문 화면의 부품 배치 미리보기에서 모든 IC(특히 LQFP-100, LQFP-64(U27, KiCad −90° → CPL 180°), QFN-32, MSOP-10, SOT-23-5/6, HTSOP-8, LFPAK33)와 전해 커패시터, 다이오드 방향을 확인하세요.
3. **비아 드릴 0.3 mm** (해결함): 0.45/0.2 mm 비아 74개(USB-C A6/B6/A7/B7 점퍼, HS 쌍과 복귀 비아, 전원 가지)를 0.45/0.3 mm로 바꿨습니다. 위치와 패드 지름이 그대로라 HS 쌍 형상(90 Ω)과 복귀 비아 거리는 같고, `check_ulpi.py`, `check_via_in_pad.py`, DRC(오류 0, 미연결 0, 패리티 0)가 통과합니다. 링 0.075 mm에 맞춰 넷 클래스 규칙(최소 링 0.075 mm, 최소 구멍 0.3 mm)과 생성 스크립트(`route_pcb.py` `VIA_S`, `repair_route.py`, `review_fixes.py`, `build_pcb.py`)도 0.3 mm로 바꿔 다시 생성해도 0.2 mm가 생기지 않습니다. U8 노출 패드 비아(0.6/0.3)는 그대로입니다. 견적 화면에서 "Min via hole size/diameter"가 0.3mm/(0.4/0.45mm)이고 0.2 mm 비아, 4-wire Kelvin, Tg155 추가 비용이 붙지 않는지 확인하세요(Epoxy Filled & Capped는 지름 0.5 mm 이하 비아 조건으로 그대로 주문).
4. **재고** (2026-12-17 JLC 부품 API): OPA354AIDBVR(C36384)는 재고 0이라 **OPA365AIDBVR(C96626, TI, 11,563개)**로 바꿨습니다(5.1절). JLC가 대체로 보이는 C56396392 "OPA354AIDBVR-TP"(재고 약 2,900, $0.61)는 TECH PUBLIC(台舟电子) 제품이고, 자체 데이터시트상 5 V에서 입력 범위가 −0.2…+3.8 V(레일-투-레일 입력이 아님, 표지의 "Rail-to-Rail Input"과 모순), −3 dB 대역 100 MHz, Vos 최대 8 mV이며 그래프에 다른 부품(SGM8051)의 회로가 그대로 있어 쓰지 않았습니다. A 노드(5 V DUT에서 5 V)와 MOTION(최대 5 V)을 받아야 하기 때문입니다. 나머지: Q1 BUK9M15-60EX(C550010) **11개**로 매우 적음(5장에 5개 필요), TMUX1101(C1852057) 152, 배럴 잭(C22434582) 259, 150 µF(C970688) 210, 1812L300/24SLER(C1512049) 7,331, STM32H743VIT6(C114409) 397. 주문 직전에 다시 확인하고, 없으면 대체품을 고르세요.
5. **전해 커패시터**: 150 µF(C26)와 47 µF(C51)는 6.3×5.4 mm 부품을 6.3×7.7 mm 풋프린트에 올립니다(패드 호환). 220 µF/25 V(C52, 솔레노이드, 방사형 D8)는 LCSC 품번이 없어 직접 구해 납땜합니다. v0.8의 330 µF(C7)는 뺐습니다.
6. **크리스털 부하**: Y1(C21/C22 12 pF), Y2(C29/C30 18 pF), Y3(C64/C65 18 pF, 기준 기기)의 부하 커패시터를 실제 크리스털 CL과 기판 부유 용량에 맞춰 확인하세요.
7. **스루홀 부품**(단자 J7/J8/J13/J14/J16, USB-A J6, 잭 J1, 헤더 J2/J3/J17/JP1/JP5/J18/J20/JP7, 220 µF C52, GND 고리 TP3)은 BOM-JLC에 없습니다. 직접 납땜하거나 JLC THT 조립을 따로 고르세요. J17용 2.54 mm 점퍼(쇼트 핀) 1개, JP5용 1개, J18용 2개, JP7용 1개를 함께 준비합니다. **J18과 JP7은 점퍼 없이** 받습니다. 루프 케이블(USB-A 수 ↔ USB-C 수, 짧은 것, USB 2.0 HS 지원) 하나도 준비합니다.
8. **미실장**: CPC1017N(U10)과 220 Ω(R24)은 DNP입니다.
9. 3D 렌더와 PDF로 커넥터 방향(USB-C, USB-A, 단자 블록의 전선 방향)을 한 번 더 보세요.
10. **비아 메움+캡(via-in-pad)**: U8(USB3300) 노출 패드 안에 GND 비아 4개(0.6/0.3)가 있습니다. 주문 화면에서 비아 처리를 **Epoxy Filled & Capped**로 고르세요(JLC는 판 전체 비아에 적용, 4층은 추가 비용). 열린 비아로 주문하면 리플로 때 노출 패드 땜납이 비아로 빠져 U8 GND 접합이 약해질 수 있습니다. `fab/FAB-NOTES.txt`에 같은 내용이 있습니다.
11. **클로저 점퍼 JP6은 열린 채로 주문**: 맨 솔더 점퍼 패드라 BOM/CPL에 없습니다. 받은 뒤에도 열어 두고, B 리드 쪽에 GND가 없는 장치(무선 마우스 등, 4.4.2)에만 납땜으로 잇습니다. `vcc`/`matrix` 배선에서 이으면 장치 전원이나 키 매트릭스가 보드 GND에 단락됩니다.
12. **한글 실크**: Gerber 뷰어(또는 JLC 주문 화면의 미리보기)에서 F Silkscreen의 한글 라벨이 깨지지 않고 외곽선으로 들어갔는지 확인하세요.
13. **12 V 어댑터**: 솔레노이드와 EM을 함께 쓰면 **12 V 3 A 이상**(센터 +, J1 CUI PJ-063AH에 맞는 플러그) 어댑터 하나를 준비합니다(F2 3 A 폴리퓨즈).
14. **기준 기기 재고**: CH32V305RBT6(C5187529) 재고 496(2026-12-23)으로 많지 않습니다. 주문 직전에 다시 확인하고, 없으면 CH32V307VCT6(LQFP-100, 재고 8,145)은 풋프린트가 달라 판을 다시 배치해야 합니다. 기준 기기의 실보드 확인 항목은 2.9.5입니다.
15. **시뮬레이션이 남긴 판단**(5.1절, `sim/README.md`): (a) **해결함**: 5 V DUT의 100 nF 디바운스 커패시터를 닫을 때 TMUX1101 피크(약 2.6 A)는 R76 18 Ω으로 272 mA(정격 300 mA)가 되었습니다. 대가로 100 nF DUT에서 누름 지연이 약 3 µs 늘고 가변 오차가 +4.81 µs(한계 5 µs, 여유 0.19 µs)입니다. R76 값을 키우지 마세요. (b) 솔레노이드를 가드 한계(500 ms 켜짐 / 1 ms 꺼짐)로 연속 구동하면 F3 RMS 1.18 A로 40 °C 유지 전류 1.23 A에 가깝습니다. (c) 받은 뒤 `SOL SW`/SOL 전류 파형으로 TSN0101B의 인덕턴스(전류 상승 시정수 L/R)와 풀인 시각을 재서 `sim/run.py`의 가정(5–50 mH)을 바꿉니다.

---

## 7. 후속 단계 (메모)

- **Hall/자석축 키보드 작동점**: 센서 출력 직결(4.4.7, 통전 전 전류 조건 + 펌웨어 `HALL` 한계 20 ms(물리 22 ms)/10 %)은 출력이 레일(GND 또는 센서 VDD)로 간 순간부터 리포트까지의 전기적 지연만 잽니다. 작동점(몇 mm에서 눌림으로 보는지)은 리니어 스테이지로 키를 일정 속도로 누르고, 위치와 첫 리포트 시각을 같은 타이머로 찍어 작동점과 지연을 함께 구합니다.
- **클릭-투-포톤**: v0.9는 DUT만 재므로 범위 밖입니다(v0.8의 HS HID 출력과 PC IN 입력을 뺌). 필요해지면 별도 보드나 다음 판에서 다시 다룹니다.

## 8. 오너에게 확인할 사항

1. **현행 보드의 불명 부품**: HS PHY 품번, `MUX4511`처럼 보이는 칩의 정체와 용도, TI 모터 드라이버 품번, `SENS OUT` 단자의 실제 용도를 알려 주세요.
2. **재작업 내용**: 스루홀 저항 4개가 각각 무엇을 고친 것인지(값과 이유) 기억하시나요? 1.4절의 추정을 확정하거나 바로잡을 수 있습니다.
3. **제작자와 수량**: 이 보드는 누가 설계했고 몇 장이 있나요? v1.0 시제품을 몇 장, 어떤 예산(PCBA 포함 여부)으로 만들지도 정해 주세요.
4. **파일 이름 필드**: `pcStatus`(예: `FRESH`)와 `env`(예: `3f5.09`)는 무엇을 뜻하나요? `b` 필드를 캡처 방식으로 해석한 것이 맞나요?
5. **측정 프로그램 v0.2.43b**: 예시 CSV를 만든 페이지(산점도, 히스토그램, 박스, 레인클라우드, `MOTION 추가 falling` 열)가 저장소의 `web/benchmark`와 다른 버전으로 보입니다. 그 페이지를 저장소에 반영할 수 있나요?
6. **DUT 전원**: 500 mA를 넘는 장치(고전력 RGB 키보드 등)를 DUT 포트에 꽂나요? 그렇다면 DUT VBUS를 별도 5 V로 공급하는 옵션을 추가하겠습니다.
7. **EM OUT**: 원래 보드의 `EM OUT` H-브리지는 무엇을 구동했나요? 쓰지 않는다면 다음 판에서 DRV8871, J14, C51을 빼 보드와 비용을 더 줄일 수 있습니다.
