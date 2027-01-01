# XLAT 개선 펌웨어 `xlat-itlubs-auto` (2027-01-02)

> **실물 미검증.** 이 펌웨어는 빌드(CI `firmware-xlat-auto`)와 호스트 단위 테스트(CI `xlat-auto-host-test`)까지만 확인했습니다. 실제 XLAT 보드에 올려 마우스로 잰 적은 없습니다. 처음 쓸 때는 아래 [셀프테스트](#6-셀프테스트)부터 하고, 기존 펌웨어(itlubs-1.1.3)로 같은 마우스를 잰 값과 비교해 주세요.

자체 측정 보드(itlubs-bench v0.9, STM32H743)가 나오기 전까지 지금 있는 XLAT(STM32F746G-DISCO 기반)을 더 정확하고 덜 번거롭게 쓰기 위한 변형입니다. 부품은 **옵토커플러 1개 + 저항 1개**(또는 0개: 기존 XLAT 직결 배선 그대로)면 됩니다.

- 소스: `firmware/patches/xlat-itlubs-auto.patch`(XLAT v1.4.0에 적용, itlubs-1.1.3의 변경을 모두 포함) + `firmware/xlat-auto/src/`(새 파일 4개)
- 빌드: `firmware/xlat-auto/build.sh` → `out/xlat-itlubs-auto.{bin,hex}`. CI가 같은 스크립트로 빌드해 **artifact `xlat-itlubs-auto-firmware`**(bin, hex, SHA256SUMS, 14일 보관)로 올립니다. 바이너리는 저장소에 넣지 않습니다.
- 테스트: `make -C firmware/xlat-auto/test`(ASan+UBSan), 페이지 쪽 `node --test web/benchmark-legacy/test/`
- 페이지: **바꾸지 않았습니다.** 출력이 기존 XLAT 형식 그대로라 `web/benchmark-legacy`(XLAT 연결 페이지)가 그대로 읽습니다. 새 필드는 줄 뒤에 붙어 페이지는 무시합니다(테스트로 확인: 펌웨어 골든 출력 → 페이지의 `parseXlatLine`).

## 1. 지금 XLAT이 어떻게 재는가 (조사)

대상: `xlat-v1.4.0-web-trigger.patch`, `itlubs-1.1.3.patch`(둘 다 XLAT v1.4.0 기반), 원본 XLAT v1.4.0.

| 항목 | 현재 동작 | 위치 |
|---|---|---|
| 트리거 입력 | 마우스 스위치 신호선을 D12(PB14)에 연결, **EXTI 인터럽트** 안에서 TIM2 카운터를 읽음. 한 번 잡으면 holdoff(20–1000 ms) 동안 EXTI를 끔(디바운스). both-edge 모드는 레벨별 holdoff | `xlat.c` `HAL_GPIO_EXTI_Callback` |
| 자동 트리거 | D11(PB15) **오픈드레인**으로 스위치 신호선을 직접 GND로 끌어내림(공통 GND 필요, 절연 없음). 웹 트리거는 VCP 명령 `START` → 명령 태스크가 **RTOS 1 ms 틱**으로 150 ms 주기(30 ms 누름) + `rand()%10` ms. 누르기 직전에 0–4095회 NOP 루프(수십 µs)로 "무작위" 지연 | `main.c` `web_trigger_run`, `xlat.c` `xlat_auto_trigger_action` |
| 타이머 | TIM2 32비트, `Prescaler = 100`. TIM2 클럭은 APB1×2 = **100 MHz**이고 분주는 PSC+1이라 **100/101 MHz = 0.990 MHz** | `hardware_config.c` `MX_TIM2_Init` |
| 리포트 도착 시각 | USB 호스트 **스레드**가 `USBH_HID_Process`를 시작할 때 TIM2를 읽음(전송 완료 인터럽트 → 메시지 → 스레드 깨어남 뒤) | `usbh_hid.c` |
| 버튼 찾기 | HID 리포트 디스크립터에서 첫 Button 항목의 비트 위치. **바이트 경계가 아니면 "지원 안 함"**, 그 바이트의 비트 0만 봄(`& 1U`), Report ID를 쓰는 기기는 **ID 1 리포트만** 봄 | `xlat.c` `check_offsets`, `xlat_usb_hid_event` |
| 페이지로 | USART1(ST-Link VCP) 1 Mbaud, 에지마다 `press;count;latency_us;avg;stdev;polling_hz;polling_avg_us;polling_cfg_hz;polling_n` 한 줄, `STATUS` → `STATE;...` | `xlat.c` `xlat_print_measurement` |

### 1.1 오차 원인

1. **타이머 배율 −0.99 %.** PSC=100이면 1 틱 = 1.01 µs인데 1 µs로 셉니다. 실제 1000 µs가 **990 µs**로 찍힙니다. 원본 XLAT부터 있던 문제이고 itlubs-1.1.x, web-trigger 패치도 그대로입니다(**지금까지 XLAT으로 잰 값은 약 1 % 작게 나왔습니다**).
2. **해상도 1 µs**, 그리고 기준 시각이 **ISR에서 읽은 값**이라 인터럽트 진입 지연과 같은 우선순위(5) 인터럽트·FreeRTOS 임계 구역 대기가 지터로 들어갑니다(보통 1 µs 안팎, 드물게 수 µs).
3. **리포트 시각이 스레드 시각.** 전송 완료 인터럽트부터 스레드가 돌 때까지(ISR 처리, 컨텍스트 스위치, 큐에 쌓인 다른 메시지)가 지연에 더해집니다. 스레드 우선순위가 High라 보통 수 µs지만 한쪽으로만 치우치는 오차입니다.
4. **SOF 위상 고정.** XLAT은 USB 호스트라 SOF(1 ms 프레임, HS는 125 µs)를 스스로 냅니다. 웹 트리거는 RTOS 1 ms 틱에 맞춰 정수 ms 간격으로 누르므로 누르는 순간이 프레임 안의 거의 같은 자리에 옵니다. NOP 루프 지연(수십 µs)은 1 ms 프레임에 비해 너무 작습니다. HS 포트의 ULPI PHY가 자기 크리스털로 프레임을 세기 때문에 두 클럭의 ppm 차이만큼 위상이 **천천히** 흐를 뿐입니다. 호스트 테스트 시뮬레이션(30 ppm 차이, 100회)에서 1 ms 프레임의 약 45 %만 훑고, 분포의 σ가 이상값(1000/√12 = 289 µs)의 45 %(130 µs)에 그쳤습니다. **측정값 분포가 실제보다 좁게 나오고**, 페이지가 평균+σ로 계산하는 "환산 POLLING"(1e6/(평균+σ))이 부풀려집니다. 반복 패턴이 일정해 벤치마크를 알아채는 기기에도 취약합니다.
5. **사람이 누르거나, 직결 배선.** 손으로 누르면 1010회가 번거롭고, D11 직결 자동 트리거는 마우스 회로와 GND를 공유하고 스위치 신호선을 MCU 핀이 직접 잡아당깁니다.
6. **디바운스.** holdoff 동안 EXTI를 꺼 두므로 holdoff보다 짧은 누름은 뗌을 놓칩니다(both-edge 모드에서 레벨별로 바꾼 것이 web-trigger 패치). 기계식 바운스가 기준 에지를 늦추지는 않습니다(첫 에지를 잡음).
7. **버튼 비트 파싱.** 버튼이 바이트 중간 비트에 있거나(비트필드 리포트), Report ID가 1이 아닌 리포트에 있으면 측정이 안 되거나(`found=false`) 다른 비트를 봅니다.

### 1.2 라이선스

- XLAT: `COPYING` = GNU GPL v3, 소스 머리말은 "version 3 of the License, or (at your option) any later version"(GPL-3.0-or-later). 우리 `firmware/`는 GPL-3.0-only로 배포하며 GPL-3.0-or-later 코드를 GPL-3.0으로 받아 쓰는 것은 허용됩니다(기존 패치들과 같은 조건, `firmware/README.md`).
- 패치가 건드리는 `src/usb/usbh_conf.c`, `src/stm32f7xx_it.c`는 XLAT 저장소 안의 ST CubeMX 생성 파일(ST 고지 유지)이고, 패치에는 그 주변 몇 줄만 문맥으로 들어갑니다. `usbh_core.c`, `usbh_hid.c`는 ST 코드를 Finalmouse가 GPL로 고친 파일입니다. `firmware/THIRD_PARTY.md`에 적었습니다.
- 새 파일 `firmware/xlat-auto/src/xa_*.c/h`는 직접 쓴 코드입니다(GPL-3.0-only). 다른 곳에서 복사한 코드는 없습니다. xorshift32는 공개된 알고리즘(Marsaglia 2003)을 직접 구현했습니다.

## 2. 무엇을 바꿨나

| # | 바꾼 것 | 왜 |
|---|---|---|
| 1 | **TIM5(32비트)를 100 MHz 그대로(PSC=0) 돌려 10 ns 시간축**으로 씁니다. 트리거 출력, 감지 입력, 리포트 도착, SOF가 모두 이 한 카운터 값입니다 | 해상도 100배, 배율 오차 0 |
| 2 | **트리거 출력 = TIM5_CH4 출력 비교(D5)**. 펌웨어가 "CCR4 = 이 틱에 올려라"를 미리 써 두면 하드웨어가 그 틱에 핀을 바꿉니다. 출력 에지 시각은 CCR4 값 그 자체 | RTOS 틱·UART 출력·태스크 지연이 측정에 못 들어옴 |
| 3 | **감지 입력 = TIM5_CH1 입력 캡처(A0), 양쪽 에지.** 스위치 신호선의 전압 변화가 일어난 틱을 하드웨어가 래치합니다(디지털 필터 8샘플 = 80 ns 글리치 제거, 고정 지연은 셀프테스트로 확인). 기준점은 "출력 에지 뒤 window(기본 2 ms) 안의 첫 캡처" | ISR 지연 없음. 옵토커플러의 켜짐 지연(수 µs–수십 µs)도 빠짐: 기준이 실제 스위치 선이기 때문 |
| 4 | 리포트 시각을 **OTG_HS 인터럽트의 전송 완료 콜백**에서 찍습니다(`HAL_HCD_HC_NotifyURBChange_Callback`, 전송마다 한 번만). 기존 TIM2 µs 값도 같은 자리에서 찍어 수동 측정 경로도 좋아집니다 | 스레드 깨어남 지연 제거 |
| 5 | **시행 간격 = 기본값 + U[0, jitter)**, 10 ns 단위 균일 난수(xorshift32, 무편향 거절 샘플링). 누름 유지(hold)와 뗀 뒤 간격(gap)에 따로 넣습니다. 기본 hold 40 ms, gap 60 ms, jitter 20 ms(125 Hz 폴링 주기 8 ms의 2.5배). 에지마다 SOF 위상을 출력하고, 끝에 8칸 히스토그램의 카이제곱(7자유도, p=0.001 한계 24.32)으로 균일한지 판정 | 위상 고정 제거, 패턴 감지 방해 |
| 6 | **자동 반복**: `START` 한 번에 N회(기본 1010) 누르고 떼며 누름·뗌 지연을 둘 다 잽니다. 시작 전 버튼이 눌려 있으면 기다렸다가 1 s 넘으면 중단, 응답 없는 에지는 `miss`, 10번 연속이면 중단 | 사람 손 불필요 |
| 7 | 기존 D11 오픈드레인 트리거는 CC4 인터럽트에서 **따라 움직입니다**(`drive_d11=1`, 기본). 예전 직결 배선도 그대로 자동 측정됩니다. 이때도 기준은 A0/D12 감지선 | 기존 배선 호환 |
| 8 | 기준 선택 순서: **A0 캡처 → D12 EXTI 시각 → 출력 에지 + 옵토 보정값(셀프테스트 OPTO로 측정) → 출력 에지**. 줄마다 `ref=`로 어느 것을 썼는지 남깁니다 | 감지선이 없을 때도 동작, 근거가 줄에 남음 |
| 9 | 버튼 비트를 **정확한 비트 위치**에서 읽고(바이트 경계 아니어도 됨), Report ID는 **버튼 항목이 있는 리포트의 ID**로 거릅니다 | 비트필드·다중 리포트 마우스 |
| 10 | TIM2 분주를 99로 고쳐 기존 µs 경로(수동 측정, 디바운스, 폴링 통계)도 정확히 1 MHz | 배율 오차 −0.99 % 제거 |
| 11 | **셀프테스트**: D5→A0 점퍼로 출력 비교→입력 캡처 지연을 재고(해상도·고정 지연), 옵토를 거친 루프백으로 옵토 지연을 재 보정값으로 저장 | 측정기 자체 확인 |
| 12 | DUT 시리얼: 읽어서 제품명·제조사 문자열과 비교만 하고(H743 펌웨어 0.11.11과 같은 규칙: 제어 문자 제거·공백 정리·대소문자 무시, 같거나 4자 이상 시리얼을 포함하면 그 문자열을 `N/A`로) 바로 지웁니다. 로그(RTT)에도 시리얼 값을 쓰지 않고, 제품명·제조사는 이 확인이 끝난 뒤에만 `STATE`에 나갑니다. DUT에 벤더 명령은 보내지 않습니다(열거는 원본 XLAT 그대로) | 개인 식별 정보 |

D5는 원본 XLAT에서 리포트마다 토글하던 디버그 출력이었는데 이 변형에서는 트리거 출력이라 토글을 없앴습니다.

## 3. 오차 예산

자동 모드, A0 감지선 연결, 유선 마우스(FS 1000 Hz) 기준. "기존"은 itlubs-1.1.3 / web-trigger.

| 항목 | 기존 | xlat-itlubs-auto | 근거 |
|---|---|---|---|
| 시간 배율 | **−0.99 %** (1 ms → 990 µs, 항상 작게) | 크리스털 오차만(보드 HSE, 보통 ±50 ppm 이하 → 1 ms에 ±0.05 µs) | TIM2 PSC=100 → /101. TIM5 PSC=0 |
| 해상도(양자화) | 1.01 µs | 0.01 µs | |
| 기준 에지 시각 | EXTI ISR 진입 지연 + 같은 우선순위 대기: +0.2–1 µs 전형, 드물게 수 µs | 입력 캡처: 필터·동기화 고정 +약 0.1 µs(셀프테스트 `rise_avg_us`로 확인), 지터 ±0.01 µs | 하드웨어 래치 |
| 기준 없이 출력 에지만 쓸 때 | (해당 없음: D11 직결은 EXTI 기준) | 옵토 켜짐 지연이 그대로 들어감(PC817 수 µs–수십 µs, 조건에 따라 다름) → `SELFTEST OPTO`로 재서 빼면 남는 것은 옵토 지연의 변동(≈1 µs 수준 예상, 미검증) | `ref=oc` / `ref=occal` |
| 리포트 도착 시각 | 스레드 시각: +수 µs(ISR + 컨텍스트 스위치 + 큐), 한쪽으로 치우침 | 전송 완료 ISR 진입 지연: +1 µs 안쪽 전형, FreeRTOS 임계 구역과 겹치면 +수 µs | `NotifyURBChange` 콜백 |
| 트리거 시점 ↔ SOF 위상 | 거의 고정(정수 ms 스케줄 + <0.1 ms 난수). 분포가 좁아짐 | U[0, 20 ms) 10 ns 단위. 시뮬레이션: 1010회 카이제곱 3.9(한계 24.3), 대기시간 σ 285 µs(이상 289 µs) | `test_phase` |
| 사람 손의 변동 | 수동이면 손가락마다 다른 접점 바운스 | 옵토 = 전자식 접점, 바운스 거의 없음 | |

남는 오차 중 가장 큰 것은 **마우스 자신과 USB 폴링**(측정하려는 대상)이고, 측정기 쪽은 1 µs 안팎입니다. 기존 대비 가장 큰 개선은 **−1 % 배율 오차 제거**와 **위상 고정 제거**(분포 폭·σ가 실제대로 나옴)입니다.

## 4. 배선

```
 XLAT (STM32F746G-DISCO, Arduino 헤더)            마우스(케이스 열고 클릭 스위치)
                                                    ┌─────────────────────────┐
  D5 ──[ 330 Ω ]──┐                                 │   클릭 스위치             │
                  │  PC817 (옵토커플러)              │   신호 쪽 ── MCU 입력     │
                  └─► 1 애노드       4 컬렉터 ───────┼──●(신호 쪽, 평소 3.3 V)   │
  GND ──────────────► 2 캐소드       3 이미터 ───────┼──●(COM, 0 V = 마우스 GND) │
                                                    │                         │
  A0 ─────────────────────────────── 감지선 ────────┼──●(신호 쪽)             │
  GND ────────────────────────────── GND ──────────┼──●(마우스 GND)           │
                                                    └─────────────────────────┘
  (선택) D12 ── 헤더에서 A0와 점퍼: 기존 XLAT 클릭 선을 D12에 그대로 두고 A0와 이으면 둘 다 감지
```

부품:

| 부품 | 값 | 비고 |
|---|---|---|
| 옵토커플러 | PC817(또는 같은 핀배열의 트랜지스터 출력 옵토) | SSR/PhotoMOS(AQY 계열 등)는 켜짐이 ms 단위라 쓰지 마세요 |
| 저항 | 330 Ω (1/8 W 이상) | LED 전류 ≈ (3.3 − 1.2) / 330 ≈ 6 mA. STM32 핀 허용 범위 안 |

순서:

1. 마우스에 USB(또는 무선 수신기)를 XLAT의 USB OTG(HS) 포트에 꽂고 전원을 켠 상태에서, 클릭 스위치 두 핀(3핀 스위치면 COM과 NO) 각각을 마우스 GND 기준으로 전압을 잽니다. **떼었을 때 3.3 V(또는 1.8 V)가 나오는 쪽이 신호 쪽, 0 V가 COM**입니다.
2. 옵토 4번(컬렉터) → 신호 쪽, 3번(이미터) → COM. 거꾸로 달면 눌리지 않습니다.
3. 감지선: A0 → 신호 쪽. GND → 마우스 GND. 유선 마우스는 USB로 이미 GND가 이어져 있지만 감지 기준을 위해 한 줄 더 잇는 것을 권합니다. 무선 마우스는 반드시 잇습니다(배터리 −).
4. 이미 원본 XLAT식 클릭 선(빨강=신호, 검정=GND)을 D12에 달아 둔 경우: 그대로 두고 **헤더에서 D12–A0를 점퍼 한 줄**로 이으면 됩니다.
5. 기존 D11 직결 자동 트리거를 쓰던 경우: 옵토 없이도 동작합니다(D11이 CC4 인터럽트에서 따라 움직임, 약 1 µs 늦지만 기준은 A0/D12 감지선이라 상관없음). 절연이 필요하면 옵토로 바꾸세요.

감지선을 못 다는 경우: `CFG sense_a0=0`(떠 있는 A0가 잡음을 캡처하지 않도록), 그리고 `SELFTEST OPTO`로 옵토 지연을 보정하면 `ref=occal`로 잽니다. 정확도는 옵토 지연의 변동만큼 떨어집니다.

## 5. 플래시

XLAT을 처음 고칠 때는 지금 펌웨어를 먼저 백업하세요(J-Link: `firmware/jlink/jlink-dump.jlink`, ST-Link: 아래 CLI의 `-u`).

1. **빌드 산출물 받기**: GitHub Actions의 이 저장소 CI 실행 → artifact `xlat-itlubs-auto-firmware`(zip: `.bin`, `.hex`, `SHA256SUMS`). 직접 빌드: `firmware/xlat-auto/build.sh`(gcc-arm-none-eabi, newlib, cmake, make, git).
2. **드래그앤드롭**: 보드의 ST-LINK USB(CN14, mini-USB)를 PC에 꽂으면 `DIS_F746NG` 드라이브가 보입니다. `xlat-itlubs-auto.bin`을 그 드라이브에 복사하면 0x08000000에 씌워지고 보드가 다시 시작합니다.
3. **STM32CubeProgrammer CLI**: `STM32_Programmer_CLI -c port=SWD -u 0x08000000 0x100000 backup.bin`(백업, 플래시 1 MB 전체) → `STM32_Programmer_CLI -c port=SWD -w xlat-itlubs-auto.hex -v -rst`.
   또는 stlink-tools: `st-flash --reset write xlat-itlubs-auto.bin 0x08000000`.
4. LCD 왼쪽 위에 `itlubs 1.2.0`이 보이면 됩니다. 되돌리려면 같은 방법으로 백업이나 itlubs-1.1.3 빌드를 올립니다.

## 6. 사용법

1. 배선하고 플래시한 뒤, 마우스를 XLAT USB 포트에 꽂습니다. LCD에 마우스 이름이 뜨는지 봅니다.
2. Chrome/Edge에서 기존 XLAT 측정 페이지(`web/benchmark-legacy`, 사이트의 관리자 측정 페이지와 같은 것)를 열고 **XLAT 연결**(1 Mbaud, 기존과 같음).
3. **TRIGGER**(= `START`, 1010회) 또는 **NEON 테스트 시작**(라운드 × 횟수; 라운드마다 `START` 후 필요한 쌍이 모이면 `STOP`)을 누릅니다. 손은 대지 않습니다.
4. 누름/뗌 통계와 분포가 기존처럼 나옵니다. CSV로 저장합니다. 에지별 정밀값(`lat_us`, 0.01 µs), SOF 위상(`phase_us`), 기준(`ref`)과 끝의 `SUMMARY`는 페이지가 표시하지 않으니 필요하면 시리얼 터미널 로그에서 봅니다.

처음 한 번, 그리고 배선을 바꿀 때마다 셀프테스트를 권합니다.

### 6.1 셀프테스트

시리얼 터미널(PuTTY, Tera Term, `python -m serial.tools.miniterm <포트> 1000000` 등, 1 Mbaud 8N1)에서 명령을 칩니다. 페이지와 동시에 열 수는 없습니다. 펌웨어는 수신 버퍼 없이 1 ms마다 한 바이트씩 읽으므로 손으로 치는 것은 괜찮지만 붙여넣기처럼 바이트가 몰리면 글자가 빠질 수 있습니다(페이지는 바이트 사이 3 ms를 둠, 기존 XLAT 패치와 같은 제약).

1. **직결 루프백**: 마우스 감지선을 A0에서 빼고, 헤더에서 **D5–A0 점퍼 한 줄**. `SELFTEST`(기본 에지 방향마다 200회, `SELFTEST 50`처럼 횟수 지정).
   - 에지마다 `SELF;i=;edge=rise|fall;delay_us=`, 끝에 `SELFTEST;path=direct;n=;lost=;rise_avg_us=;…;res_ns=10;result=PASS|FAIL`.
   - 기대값: `lost=0`, 지연 0.03–0.15 µs 근처(입력 동기화 + 80 ns 필터), 최댓값 1 µs 이하면 PASS. 이 값이 입력 캡처 경로의 고정 지연과 해상도입니다.
   - D12도 같이 점퍼하면 `exti_*`로 EXTI 경로(기존 XLAT 방식)의 지연을 함께 봅니다(디바운스 설정 때문에 일부 에지만 잡힐 수 있음).
2. **옵토 루프백**(감지선을 못 달 때 보정용): 옵토 입력은 그대로(D5–330 Ω–옵토 LED–GND), 옵토 출력을 마우스 대신 **4번 → A0, 3번 → GND**. `SELFTEST OPTO`. A0 내부 풀업을 켜고 잽니다. PASS면 `CAL;press_us=;release_us=`로 보정값을 저장합니다(전원을 끄면 사라짐, `CAL CLEAR`로 지움).

### 6.2 명령과 출력 (VCP, 1 Mbaud)

| 명령 | 동작 |
|---|---|
| `START` / `RUN <n>` / `STOP` | 자동 측정 시작(설정 횟수 / n회) / 중지(요약을 내고 출력은 뗀 상태로) |
| `CFG k=v …` | 설정. `trials`(1–100000, 1010), `hold_us`(5000–1000000, 40000), `gap_us`(5000–1000000, 60000), `jitter_us`(0–1000000, 20000), `timeout_us`(5000–2000000, 200000), `window_us`(1–20000, 2000), `drive_d11`(0/1, 1), `sense_a0`(0/1, 1), `sense_d12`(0/1, 1). 잘못된 값이 하나라도 있으면 아무것도 바꾸지 않고 `ERR;cfg;at=` |
| `CFG` / `AUTO` | 현재 설정과 상태 |
| `SELFTEST [n]` / `SELFTEST OPTO [n]` / `CAL CLEAR` | 6.1 |
| 기존 명령 | `STATUS`, `CLEAR`, `REBOOT`, `EDGE …`, `DEBOUNCE …`, `TRIGGER_LEVEL …`, `MODE …` 그대로. `STATE` 줄 끝에 `;fw=itlubs-auto-1.2.0;auto=idle|running|selftest;<설정>;out=D5;sense=A0;cal_press_us=;cal_release_us=;frame_us=` |

출력(예, 골든 파일 `firmware/xlat-auto/test/golden-lines.txt`):

```
AUTO;state=running;trials=1010
press;1;1235;1235;0;998;1002;1000;128;trial=1;lat_us=1234.56;phase_us=432.10;ref=cap
release;1;988;988;0;998;1002;1000;128;trial=1;lat_us=987.65;phase_us=na;ref=occal
miss;trial=2;edge=release;reason=timeout
SUMMARY;trials=2;press_n=2;press_avg_us=1017.50;press_sd_us=217.06;press_min_us=800.44;press_max_us=1234.56;release_n=1;…;miss=1;ref_cap=1;ref_exti=1;ref_occal=1;ref_oc=0;frame_us=1000.00;phase_n=2;phase_chi2=6.00;phase_ok=na;warn=none
DONE;auto;reason=complete|stopped|button_stuck|no_reports
```

- 앞 9칸은 기존 XLAT 형식 그대로(정수 µs, 반올림): 에지, 그 에지 표본 수, 지연, 평균, 표준편차(모집단), 폴링 실측 Hz, 평균 간격 µs, 선언 Hz, 표본 수.
- `phase_us`: 기준 에지가 USB (마이크로)프레임 안 어디였는지. `frame_us`: SOF 1024개로 잰 프레임 길이(FS 1000, HS 125).
- `phase_ok`: 1 = 균일(카이제곱 ≤ 24.32), 0 = 치우침, na = 표본 64개 미만. `warn`: `jitter_below_poll_interval`(jitter가 실측 폴링 간격보다 작음), `ref_oc_includes_opto_delay`(감지선도 보정도 없이 잰 에지가 있음).
- `miss` 이유: `timeout`(리포트 없음), `early`(출력 전에 버튼이 바뀜: 손, 채터링), `stuck`(시작 때 눌려 있음).

## 7. 한계

- **실물 미검증**(맨 위). 특히 옵토 지연 수치, OTG_HS 인터럽트 지연은 추정입니다.
- 클릭 스위치에 전기적으로 접근할 수 있어야 합니다. **광축(옵티컬) 스위치**는 접점이 없어 이 방식으로 누를 수 없습니다.
- 3핀 스위치의 NO와 NC를 **둘 다 읽는** 마우스(SR 래치식 디바운스 등)는 옵토가 COM–NO만 닫고 NC는 그대로라, 기계적으로 없는 상태(NO·NC 동시 닫힘)가 됩니다. 인식이 안 되거나 다르게 반응할 수 있습니다.
- A0/D12 입력 문턱은 3.3 V 로직 기준입니다. 1.8 V로 동작하는 마우스 MCU의 신호선은 문턱에 걸릴 수 있습니다(원본 XLAT D12도 같음).
- A0는 풀업·풀다운 없이 씁니다(마우스 신호선을 건드리지 않기 위해). **감지선을 안 달았으면 `sense_a0=0`**으로 꺼야 떠 있는 핀의 잡음을 기준으로 잡지 않습니다.
- D12 EXTI는 기존 holdoff가 그대로라 누름 직후의 뗌 에지를 놓칠 수 있습니다(대체 기준일 뿐, A0가 우선).
- 리포트 시각은 여전히 인터럽트 진입 시점입니다(하드웨어 캡처가 아님). 임계 구역과 겹치면 수 µs 늦을 수 있습니다.
- 옵토 보정값은 RAM에만 있어 재시작하면 사라집니다.
- 난수 시드는 `START` 순간의 TIM5/TIM2 카운터입니다. 암호용은 아니지만 측정 대상 기기가 예측할 방법은 없습니다. 보드의 하드웨어 RNG는 쓰지 않았습니다(이 클럭 설정에서 RNG 클럭이 50 MHz로 규격 48 MHz를 넘음).
- 페이지(`web/benchmark-legacy`)는 바꾸지 않아 새 필드를 표시하지 않고, 사이트 DB 저장 때 펌웨어 이름을 `itlubs 1.1.3`으로 적습니다. 이 펌웨어로 잰 값을 DB에 올릴 때는 메모에 `xlat-itlubs-auto 1.2.0`을 남겨 주세요. 표시·라벨이 필요하면 페이지를 따로 고칩니다.
- 한 번에 다루는 간격은 21 s 미만이어야 합니다(32비트 10 ns 카운터의 부호 있는 차이). 설정 범위가 그 안으로 묶여 있습니다.
