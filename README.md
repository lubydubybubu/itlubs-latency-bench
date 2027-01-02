# itlubs-latency-bench

Input-latency measurement tool used for the gear reviews on [itlubs.com](https://itlubs.com), for **mice and keyboards**. The planned main path is the **itlubs-bench v0.9 measurement board** (STM32H743, designed, not yet built or validated) driven from a web page; the older XLAT / TAB Rabbit path is kept below as [legacy](#legacy-xlat-tester--tab-rabbit).

## 작동 방식 (v0.9 측정 보드)

> **아직 설계 단계입니다.** 회로도, PCB, 펌웨어, 웹 페이지는 만들어져 있고 시뮬레이션과 자동 검사까지 했지만, 보드는 아직 제작하지 않았고 실물 검증도 하지 않았습니다.

**무엇을 재나.** 마우스·키보드 **기기 자체의 지연**만 잽니다(XLAT과 같은 방식). 마우스 클릭(왼쪽 등 버튼 하나)이나 키보드 키 하나, 그리고 마우스 센서의 움직임 감지가 대상입니다. 기기가 보내는 USB 리포트를 **보드가 직접 받기 때문에** PC와 Windows의 지연은 결과에 들어가지 않습니다. PC는 한 대면 됩니다.

**연결.**

```mermaid
flowchart LR
  PC["PC 한 대<br/>웹 페이지 (Web Serial)"] -- "USB-C: PC 연결 (웹, 전원)" --> B["itlubs-bench 보드<br/>타이머 하나로 모든 시각 기록"]
  DUT["측정할 마우스·키보드"] -- "USB-A: 측정 장비(DUT)<br/>보드가 USB 호스트" --> B
  SW["버튼/키 스위치 양단"] -- "나사 단자: 클릭·키 직결" --> B
  SEN["마우스 센서 MOTION / GND<br/>(PAW3950·PAW3395: 9번 / 3번)"] -- "나사 단자: 센서 MOTION 직결" --> B
  AD["12 V 3 A 이상 어댑터"] -- "DC 잭" --> B
  B -- "솔레노이드 구동" --> SOL["솔레노이드 → 센서 아래 판"]
```

- PC는 USB-C `PC 연결 (웹, 전원)` 포트에 꽂고, 크롬 계열 브라우저에서 [`web/benchmark`](web/benchmark) 페이지를 열어 Web Serial로 보드를 조작합니다([아래 사용법](#웹-페이지-사용법-webbenchmark)). 보드 전원도 이 포트에서 받습니다.
- 측정할 마우스·키보드(또는 무선 동글)는 USB-A `측정 장비(DUT)` 포트에 꽂습니다. 이때 보드가 PC 대신 USB 호스트가 됩니다. 허브는 쓰지 않습니다.
- 12 V 3 A 이상 어댑터는 DC 잭에 꽂습니다. 센서 측정용 솔레노이드(와 EM 출력)에만 쓰입니다.

**클릭·키 지연.**

1. 스위치의 두 단자에 리드를 납땜하거나 집게로 물려 `클릭·키 직결` 나사 단자에 잇습니다. 대부분의 마우스 버튼(공통 GND형)은 **A = 입력 단자, B = GND 단자**입니다. 키보드 매트릭스는 A = 읽기 선 쪽, B = 스캔 선 쪽이고, 드문 VCC형은 B = VCC 단자입니다([hardware/README.md 4.4.2](hardware/README.md#442-리드-연결-단자-a-b)).
2. 보드가 전자 스위치로 그 스위치를 **손 대신 닫고 엽니다**(실제 버튼은 누르지 않음).
3. 보드는 USB 호스트로서 버튼/키 상태가 바뀐 **첫 HID 리포트**가 들어온 순간을 찍습니다.
4. **지연 = 첫 HID 리포트 시각 − 고른 시작 시각.** 시작 시각은 기본(`sense`)이 스위치 노드에서 실제로 본 엣지로, 누름은 닫히는 엣지, 뗌은 열리는 엣지입니다. `act`를 고르면 보드의 닫음/엶 명령 시각을 씁니다. 매트릭스의 뗌은 노드에서 보이지 않아 항상 명령 시각입니다. 두 시각은 같은 타이머 하나(200 MHz)로 찍고, 그 차이를 µs로 반올림해 그대로 보고합니다. 누름과 뗌을 따로 잽니다.

- **`B=GND` 솔더 점퍼(JP6)**: 측정 기기 GND와 보드 GND가 공통이어야 합니다. 유선 기기는 USB로 이미 공통이라 **열어 둡니다**. 배터리 무선 마우스이고 B가 확실히 GND일 때만 납으로 잇습니다. **VCC형과 매트릭스 배선에서는 항상 열어 둡니다**(이으면 기기 전원이나 스캔 선이 단락됨). 무선 기기를 VCC형/매트릭스로 잴 때는 기기 GND를 `TP3`(프로브 GND 고리)나 점퍼의 GND 쪽 패드에 따로 잇습니다.
- **홀/자석축 키보드**는 접점이 없으므로 홀 센서의 출력 핀에 납땜합니다. 출력 형식을 먼저 확인해야 하니 [hardware/README.md 4.4.7](hardware/README.md#447-홀자석축-스위치-sot-23-출력-직결)을 꼭 읽으세요.

**센서(움직임) 지연.**

1. 마우스 PCB를 지그에 고정하고, 12 V 솔레노이드가 센서 아래 판을 밀어 움직이게 합니다.
2. 센서의 MOTION 핀과 GND 핀을 `센서 MOTION 직결` 나사 단자에 잇습니다. 지그의 PAW3950(PAW3395와 핀 배치 같음)은 **MOTION = 9번, GND = 3번**입니다. 다른 센서는 데이터시트 핀 배치로 먼저 확인하세요([hardware/README.md 3장](hardware/README.md#3-센서움직임-지연-모드)). 센서가 움직임을 감지하면 MOTION이 떨어집니다.
3. **지연 = 첫 움직임 리포트 시각 − MOTION 엣지 시각**(마우스 MCU 처리 + 폴링 대기 + USB). 참고로 솔레노이드 구동 시작 → MOTION 시간(기계 + 센서 감지)과 전체 시간도 함께 기록합니다.

**자극 타이밍(펌웨어 0.11.3).** `STIM`을 보내지 않으면 지금까지처럼 고정 간격·고정 유지 시간입니다(측정 페이지는 0.11.3 보드에 기본으로 `STIM RAND`를 보냅니다). 하지만 일부 기기는 이런 반복 패턴을 벤치마크로 알아채고 더 빠른 모드로 바꾼다는 보고가 있고, 간격이 정수 ms이면 자극이 DUT의 USB 폴링과 위상이 맞물려 지연이 한 폴링 주기에 고르게 퍼지지 않습니다(그러면 아래 실 폴링레이트 `1e6 / (√12 · σ)`가 틀림). 그래서 실행 명령 앞에 `STIM`을 보내 그 실행 한 번의 타이밍을 바꿀 수 있습니다.

- `STIM RAND <간격 최소> <간격 최대> <유지 최소> <유지 최대> [seed]`: 주기마다 간격과 유지 시간을 범위에서 새로 뽑고(µs 단위), 0–999 µs 위상 오프셋을 더해 자극이 USB 프레임(1 ms)에 맞물리지 않게 합니다. 범위는 안전 한계(명령 유지 ≤ 498 ms, 물리 상한은 하드웨어 차단 500 ms; 간격 최소 > 유지 최대, 간격 ≤ 60 s) 안으로 잘라 넣습니다. `SOLRUN`도 `CLICKRUN`처럼 간격 60000 ms 이하만 받습니다.
- `STIM AB <블록> …`: 같은 세션에서 블록 두 개를 한 쌍으로 A(실행 명령의 고정 간격·유지 + 위상 오프셋) 하나와 B(무작위) 하나를 쌍마다 무작위 순서로 돌립니다. 쌍마다 A − B(평균, log 표준편차) 차이를 내고, 독립인 쌍들에 대한 부호 뒤집기 무작위화 검정(쌍 32개까지 정확한 p, 그 위는 몬테카를로 200,000회)으로 **패턴 감지 의심**을 판정합니다(계열·검정 수로 Bonferroni 보정, 실행 전체 오판 ≤ 0.001, 쌍 12개 이상, 16개 이상 권장). `ABX`는 A가 정확한 기존 패턴(위상 0)인 참고용입니다.
- seed는 보드의 하드웨어 RNG에서 받고 `RUN`/`DONE` 줄에 찍습니다. 모든 `RES` 줄에 그 주기의 계획(`iv_us`, `hold_us`, `phase_us`, A/B `blk`)과 실제 구동 간격(`dt_us`)이 붙어, 같은 seed로 같은 일정을 다시 돌리고 결과를 감사할 수 있습니다.
- 절차, 판정 통계, 출력 형식: [firmware/h743/STIMULUS.md](firmware/h743/STIMULUS.md). 측정 페이지의 사용법은 아래 웹 페이지 3단계의 "자극 타이밍"과 8 "치팅 검사"를 보세요.

**DUT 열거(펌웨어 0.11.4).** 보드는 DUT의 USB 호스트입니다. 마우스·키보드가 "PC가 아닌 호스트"를 알아채고 동작을 바꾸지 못하도록, 기본 열거는 Windows 10/11 PC와 같은 요청 순서와 간격을 따릅니다. 첫 장치 디스크립터는 64바이트로 읽고, LS/FS 장치에는 두 번째 리셋을 합니다. 구성 디스크립터는 255바이트로 읽고, MS OS(0xEE)·시리얼·언어·BOS·제품 문자열을 읽습니다. `SET_PROTOCOL`은 보내지 않고, 키보드에는 잠금 LED 리포트를 보내며, 요청 사이에 ms 간격을 둡니다. 장치가 선택 요청을 STALL해도 그대로 진행합니다. 예전(0.11.3) 최소 순서는 `ENUM MIN`으로 고를 수 있습니다(디버그용, 다음 연결부터 적용). 열거가 끝나면 `DUTENUM` 줄에 요청 수, STALL 수, 리셋 수, 걸린 시간이 나옵니다. 출처, 순서표, 아직 확인하지 않은 값, 분석기 비교 절차: [firmware/h743/ENUMERATION.md](firmware/h743/ENUMERATION.md). 실제 Windows 캡처와의 비교는 아직 하지 않았습니다(보드 도착 후 [hardware/README.md 4.3.6](hardware/README.md#436-실보드에서-확인할-것-dut-호스트)의 11).

**디버그.** 오실로스코프 단자에 신호 하나(스위치 노드, MOTION, 솔레노이드, MARKER)를 내보낼 수 있고, `J17` 헤더에 점퍼 하나를 끼워 고릅니다. **실제 측정 때는 J17 점퍼를 빼 둡니다.** 스코프 트리거는 `MARKER` 헤더(보드 명령을 따라가는 펄스)를 씁니다.

**결과.** 웹 페이지가 결과 줄(`RES`)을 받아 통계(개수, 최소, 평균, 중앙값, p95, p99, 최대, 표준편차), 히스토그램, 샘플 표를 보여 주고 CSV·JSON으로 저장합니다. itlubs.com 벤치마크 DB 저장(사이트 관리자 API)은 사이트 API에 이 보드용 필드가 아직 없어 **지금은 연결하지 않았고 CSV·JSON으로만 저장**합니다([아래](#h743-results-and-the-site-db)).

**정확도(시뮬레이션).** 스위치 닫힘(누름) 감지 지연은 0.22–5.48 µs입니다. 시뮬레이션 기준값 0.67 µs를 빼고 보면 −0.45 / +4.81 µs 폭이고, 최악은 기기 쪽 100 nF 디바운스 커패시터가 있을 때입니다. 0.67 µs는 시뮬레이션 수치라 펌웨어가 빼지 않으며(결과는 시각 차이 그대로), 실보드에서 보정한 뒤에만 뺄 수 있습니다. MOTION 입력 지연 폭은 0.25 µs 이내입니다. 실보드 확인은 아직 하지 않았습니다.

**지원 폴링레이트.** 보드는 PC처럼 bInterval대로 폴링합니다: FS/LS 1 kHz 이하, HS 최대 8 kHz(bInterval 1, 125 µs), 그리고 HS **high-bandwidth** 엔드포인트(wMaxPacketSize의 mult 1, 2: 마이크로프레임당 2–3 트랜잭션, 리포트 16/24 kHz, 펌웨어 0.11.2)까지입니다. 리포트 하나하나가 따로 찍혀 지연 측정과 리포트 간격 측정에 들어갑니다(`DUTIF`의 `period_us`는 62.5처럼 리포트 주기, `hb`는 트랜잭션 수, 지원 못 하는 경우 `hb=unsupported`). 실 폴링레이트(아래 6)에서 보드 측정 오차가 주는 치우침은 8 kHz에서 0.4 % 이하, 리포트 간격 62.5 µs(16 kHz)에서 1.6 % 이하입니다(클릭·키 최악 조건; 센서는 0.01 % 이하, [hardware/README.md 3.7](hardware/README.md#37-통계-식-오너의-측정-페이지와-같은-값), `hardware/sim/poll_error_budget.py`). 다만 high-bandwidth 장치의 리포트는 125 µs마다 몰려 나가므로 지연 기준의 실 폴링레이트는 16/24 kHz가 아니라, 모델에서 평균 약 10 kHz(2 × 1024 B) / 13 kHz(3 × 1024 B)이고 한 측정(N = 1010)은 9.8–10.6 / 12.5–13.5 kHz입니다. 장치 틱 위상에 따른 차이는 0.5 % 미만이고, 흔들림은 표본 수에서 옵니다(펌웨어 재활성화 지연은 실측 전 가정값). 리포트 수가 늘어도 지연은 그만큼 줄지 않는다는 뜻입니다.

### 웹 페이지 사용법 (`web/benchmark`)

v0.9 보드 전용 페이지입니다(펌웨어 `firmware/h743` 0.11.x). 빌드 없이 `web/benchmark/index.html`을 Chrome·Edge 데스크톱에서 엽니다. Web Serial은 `https://` 또는 `http://localhost`에서 동작하므로, 파일로 열어 포트 선택이 안 되면 `web/`에서 `python3 -m http.server 8000`을 띄우고 `http://localhost:8000/benchmark/`로 엽니다.

화면 맨 위에는 연결·펌웨어·DUT·안전 가드 상태 칩과 **1 연결 → 2 DUT 확인 → 3 모드·횟수 → 4 측정 → 5 결과·내보내기** 단계 표시가 늘 보이고, 지금 할 단계가 강조됩니다(단계를 누르면 그 칸으로 이동). 측정 시작·**정지 (STOP)**·진행률(횟수, 경과 시간, 남은 시간)은 화면 아래에 붙은 막대에 있어 페이지 어디서나 누를 수 있고, 측정 중에는 **Esc**도 정지입니다. 꺼진 버튼은 옆 글이나 툴팁으로 이유를 알려 주고, 시리얼·펌웨어 오류는 다음에 할 일과 함께 보여 줍니다. 모드와 설정값(간격·유지·횟수 등)은 이 브라우저에 기억되며 **기본값으로**를 누르면 처음 값(횟수 1010회)으로 돌아갑니다.

1. **보드 연결**을 누르고 `itlubs-bench v0.9 CONTROL`(VID 1209 / PID 0001) 포트를 고릅니다. 페이지가 `STATUS`를 보내 펌웨어 버전, 타이머, 안전 가드, DUT(J6) 상태(VID:PID, 속도, bInterval, 실측 리포트 간격, 손실 수)를 보여 줍니다. **0.11.x가 아닌 펌웨어나 응답이 없는 포트는 연결만 하고 측정은 막습니다.**
2. **측정 기기 이름**을 적습니다(결과 파일에 기록). **기기 정보**(펌웨어 0.11.9 이상)는 보드가 DUT 디스크립터에서 자동으로 채웁니다: 제품명(iProduct 문자열), VID:PID, 펌웨어 버전 추정(bcdDevice), 선언 폴링(bInterval), USB 속도. 보드는 열거 때 이미 읽은 것만 보내고 기기에 요청을 더 하지 않으며(제조사 문자열은 Windows처럼 읽지 않아 직접 입력), 고친 칸은 같은 기기인 동안 그대로 둡니다. CSV 메타데이터 `dut_manufacturer`…`dut_interfaces`(값과 출처 auto/user), JSON `dutInfo`(+ 디스크립터 원문)에 들어갑니다. 시리얼 번호는 보드가 보내지 않고(0.11.10, 있음/없음만) 페이지도 값을 화면·로그·내보내기 어디에도 남기지 않습니다([docs/device-auto-info.md](docs/device-auto-info.md)). **기기 설정**(선택)에는 폴링·DPI·모션 싱크·LOD·디바운스·모드·무선 모드·펌웨어 버전을 적습니다. **표준 설정 형식으로 채우기**는 [docs/review-standard-settings.md](docs/review-standard-settings.md)(리뷰 표준 설정, 2026-12-31 오너 승인: 폴링레이트·연결은 가능한 값마다 따로 실행하고 가장 높은 폴링레이트·최상 연결이 대표값, DPI 1600 고정)의 순서로 빈 칸을 채울 뿐이고 아무것도 강제하지 않습니다. 실행마다 `폴링 <이번 값> Hz(최대 <기기 최고> Hz)`와 `연결`을 그 실행의 값으로 적습니다. **무선 기기** 체크(2.4 GHz 동글·블루투스)는 기기 설정 글에 `무선`·`2.4G`·`동글`·`블루투스` 등이 있으면 미리 켜지고(`유선`이면 꺼짐), 직접 바꾸면 그 값을 따릅니다. 무선 기기는 **실 폴링레이트를 광고·선언 폴링레이트와 비교하지 않습니다**: 위상 고정 경고·`eff_poll_bound_hz`·선언값 참고 줄이 없고 내보내기에 `wireless,yes`가 들어갑니다.
3. 모드를 고릅니다.
   - **클릭·키 지연**: 대상(버튼 1–5 또는 키 usage), 배선(GND 공통 / VCC 공통 / 매트릭스), 온셋(`sense` 스위치 노드 엣지 / `act` 명령 시각), 간격, 누름 유지, 횟수. 페이지는 `CLICKCH`를 보내 보드의 확인 줄을 받은 뒤에만 `CLICKRUN`을 보냅니다. JP6 경고와 클로저 감지 오프셋(0.67 µs, 시뮬레이션 값, **빼지 않음**, 실보드 보정 필요)이 이 모드에 표시됩니다.
   - **센서(움직임) 지연**: 간격, 솔레노이드 구동 시간, 횟수로 `SOLRUN`을 보냅니다. **센서 지연의 리뷰 대표값은 종단 지연**(J21 슬라이드 시작 → 첫 HID 움직임 리포트, 2026-12-31 오너 결정, [docs/review-standard-settings.md](docs/review-standard-settings.md) 결정 4)이고, MOTION 기준 지연(MOTION → 첫 HID 움직임 리포트)은 **분해용 보조값**입니다. 종단 지연이 있으면 그 카드가 맨 앞에 ‘대표값’으로 나오고, 같은 행에서 **센서 쪽**(슬라이드 시작 → MOTION)과 **MCU·USB 쪽**(MOTION → 리포트) 분해를 함께 보여 주며, MOTION 기준 카드는 ‘센서 감지 이후 지연 · 보조: MCU·USB 쪽’으로 표시합니다. J21 값이 없으면(J21 미연결, 보드 v1.0, 펌웨어 0.11.8 미만, 모든 행이 불확실) MOTION 기준 카드를 ‘센서 감지 이후 지연 · 대표값 대신 표시’로 맨 앞에 두고 종단 지연이 아니라는 설명을 붙입니다. 참고값(솔레노이드 구동 → MOTION)도 따로 보여 줍니다. DUT가 없어도 MOTION 시각은 기록됩니다(지연은 플래그 3). **보드 v1.1 + 펌웨어 0.11.8**에서 지그의 홈 스톱 접점을 J21(슬라이드 시작)에 물리면 **종단 지연**(판이 실제로 움직이기 시작한 순간 → HID 리포트, 모션 싱크 대기·센서 깨어남 포함) 카드가 MOTION 기준 카드 옆에 나오고, 두 값의 **차이**(`wake` = MOTION − 슬라이드 시작)를 함께 보여 줍니다. 차이가 음수인 행이 있으면 접점·센서를 확인하라는 경고가 붙습니다. 차이는 두 지연이 모두 유효한 행(플래그 0)에서만 계산합니다. 접점 신호가 불확실한 행(`slide=ambiguous`: 명령 전 홈 미확인, 출발 전 들썩임, 놓친 엣지·오버캡처)은 종단 값 없이 MOTION 기준만 씁니다(`slide_ambiguous_rows`). 내보내기: CSV 열 `slide, slide_us, e2e_us, wake_us`, 메타데이터 `headline_kind`(`end_to_end` / `motion_after_detect`), `headline_series`(`e2e` / `latency`), `headline_label`, `headline_note`, `eff_poll_primary_series`(센서는 언제나 `latency`), `eff_poll_primary_source`, 종단일 때 `e2e_spread_note`, `breakdown_rows`, `breakdown_sensor_side_mean/median_us`, `breakdown_mcu_usb_side_mean/median_us`, 그리고 `e2e_definition, slide_rows, e2e_count/mean/std/median, e2e_minus_latency_mean/std, slide_delay_mean/std, wake_negative_rows`, JSON `headline`(근거와 회로: `hardware/README.md` 3.8, 지그: `hardware/sensor-jig/README.md` 1.3).
   - **측정 방식**(두 모드 공통): **휴지 후 입력**(기본, 결과의 대표값) / **연속 사용**. 연속 사용을 고르면 입력 사이 쉬는 시간이 모두 50 ms 미만이 되게(분석된 펌웨어의 가장 짧은 무활동 문턱, [docs/firmware-behavior-notes.md](docs/firmware-behavior-notes.md) F5) 클릭 간격 45 ms·누름 20 ms, 센서 간격 40 ms·구동 5 ms, 무작위 ±10 %를 채우고(휴지 후 입력으로 돌아가면 이전 값을 되돌림), 50 ms 이상 쉬는 설정은 시작 전에 거부합니다(한도 검사는 그대로). 계획만 믿지 않고 **행마다 실제 쉬는 시간**(펌웨어 0.11.8의 `gap_us`: 명령 타임스탬프로 잰 이전 꺼짐 → 이번 켬, 뗌은 실제 누름 시간; 늦은 폴링·듀티 대기 포함)을 확인해, 50 ms 이상이었거나 측정값이 없는 행은 통계와 치팅 검사에서 빼고 결과 위 `연속 사용 확인` 줄과 내보내기(`gap_us`, `gap_check` 열, `continuous_qualified`, `continuous_gap_over_rows`, `continuous_gap_unverified_rows`, `continuous_gap_max_us`, `continuous_rows_used`)에 표시합니다. 횟수는 그대로 1010회입니다. 결과 카드·메타 줄에 `연속 사용`이 붙고, 처음 10회는 예열로 통계(A/B 묶음과 판정 포함, 블록 번호는 그대로)에서 빼며(원시 행은 모두 내보냄), 파일 이름에 `_continuous`, 메타데이터에 `measure_mode, measure_warmup_rows, measure_rule`이 들어가 대표값과 섞이지 않습니다. 예열의 단위는 행이 아니라 **회(주기)**입니다: `measure_warmup_rows`는 이름과 달리 행 번호(index) ≤ 10인 주기 수이고, 클릭 한 번은 누름·뗌 두 행이라 클릭 예열 10회 = 원시 20행, 센서는 주기당 한 행이라 10회 = 10행입니다(`measure_warmup_unit`에 단위, `measure_warmup_raw_rows`에 이 세션에서 실제로 뺀 원시 행 수). `gap_us`는 펌웨어 0.11.8부터 오므로, 그보다 옛 펌웨어에서는 연속 사용을 고르면 바로 한국어 경고(‘연속 사용 측정에는 펌웨어 0.11.8 이상이 필요합니다’)가 뜨고 시작을 거부합니다(아무 명령도 보내지 않음, 휴지 후 입력은 그대로 가능).
   - 센서 모드에서는 **측정 중 리포트 간격도 기록**(기본 켜짐, 펌웨어 0.11.1 이상)이 `SOLRUN` 앞에 `POLLRATE 4000`을 보냅니다. 솔레노이드가 센서를 움직이는 동안 나온 리포트 간격을 보조값으로 계산합니다(아래 7).
   - **자극 타이밍**(두 모드 공통, 펌웨어 0.11.3 이상): **무작위(기본)** / 고정 / **치팅 검사(A/B)**. 무작위 범위는 그 모드의 간격·유지(구동) 시간 ± %(기본 40 %)로 정하고, 펌웨어의 안전 한계(유지 ≤ 498 ms, 간격 최소 > 유지 최대, 간격 ≤ 60 s)를 넘지 않게 페이지가 미리 맞춥니다. 페이지는 `CLICKRUN`/`SOLRUN` 바로 앞에 `STIM …`을 보내고 보드의 `STIM;mode=` 답을 받은 뒤에만 실행을 보냅니다(고정도 `STIM FIXED`를 보내 이전 설정이 남지 않게 함). 보드가 범위를 잘랐으면(`clamped=1`) 잘린 값을 경고로 보여 주고, seed(직접 넣거나 보드 하드웨어 RNG)와 범위는 결과 줄과 CSV/JSON에 남습니다(같은 seed를 넣으면 같은 일정이 재현됨). 0.11.0–0.11.2 보드는 그대로 쓰지만 자극은 고정으로만 돌고, 그 이유와 "실 폴링레이트가 높게 나올 수 있음"을 설정 칸에 보여 줍니다. 무작위가 기본인 이유: 반복 패턴을 알아채는 기기를 피하고, 정수 ms 간격이 USB 폴링과 위상 고정되어 실 폴링레이트가 틀리는 것을 막습니다. 자극 사이 쉬는 시간이 1초 이상이 되거나(무선 마우스 펌웨어의 저활동 타이머) 클릭의 가장 짧은 누름이 20 ms 미만이면(디바운스) 설정 칸 아래에 주의 문구가 나옵니다(막지는 않음, [docs/firmware-behavior-notes.md](docs/firmware-behavior-notes.md) F4·F5).
4. **측정 시작** → 진행률, 통계, 히스토그램(평균·중앙값 표시, 축 단위 µs·횟수), 샘플 표(펼치기)가 실시간으로 갱신됩니다. 결과 카드는 평균·표준편차·실 폴링레이트를 먼저 보여 주고, 최소·중앙값·p95·p99·최대는 "상세 통계"를 펼쳐서 봅니다. **중지**는 `STOP`을 보내고 보드의 `STOPPED`를 받은 뒤에만 대기 상태로 돌아갑니다(2초 안에 없으면 오류로 표시). 중지 버튼은 보드에 연결되어 있는 동안 **항상** 켜져 있습니다(쉬고 있는 보드에 `STOP`을 보내도 문제없음). 중지하면 아직 보내지 않은 설정·실행 명령은 보내지 않고, 연결 해제도 언제나 먼저 `STOP`을 보냅니다. 실행 응답(`RUN`)이 오지 않거나, 다시 연결했는데 보드가 측정 중이면 페이지가 스스로 `STOP`을 보냅니다. `DONE`·`STOPPED`·응답 시간 초과 뒤에는 페이지가 `STATUS`를 새로 보내고 그 답이 `run=0`일 때만 측정 시작을 다시 켭니다. 보드 줄에는 실행 번호가 없어서 `DONE`은 `count=`가 지금 실행과 같을 때만 그 실행의 끝으로 봅니다.
5. **CSV 저장 / JSON 저장**: 원시 샘플 전부(플래그 행 포함, 플래그 행의 지연 칸은 비움)와 메타데이터(기기 이름, 기기 설정(`device_settings`: 3단계의 선택 칸, 폴링·DPI·모드·모션 싱크·디바운스·LOD 등), 펌웨어, 모드, 설정, DUT, 시작·끝 시각, 가상 보드 여부, 실 폴링레이트, 리포트 간격)를 씁니다. CSV는 `# key,value` 메타데이터 줄 뒤에 표가 옵니다. 실 폴링레이트 줄(계열마다, 클릭·키는 `press_`·`release_`, 센서는 `latency_`): `<계열>_count`, `_mean_us`, `_std_us`, `_t_eff_us`, `_eff_poll_hz`, `_eff_poll_range_hz`, 계산이 안 되면 `_eff_poll_note`, 계산법은 `eff_poll_method`. JSON에는 `stats.<계열>.effPolling`으로 들어갑니다. 리포트 간격 줄: `poll_measured_hz`(1e6 / 평균 간격), `poll_interval_mean_us`, `poll_interval_std_us`, `poll_hz_spread`(±Hz), `poll_hz_range`, `poll_interval_median_us`, `poll_interval_min_us`·`max_us`, `poll_off_nominal_pct`, `poll_intervals_used`, `poll_idle_gaps_excluded`, `poll_source`(`sensor-run` / `standalone`), `poll_declared_hz`(디스크립터 값, 참고용), 값이 없으면 `poll_note`에 이유. JSON에는 `polling`(분석 결과 전체와 원시 간격 `intervalsUs`)이 들어갑니다.
6. **실 폴링레이트**(결과 카드마다: 클릭·키의 누름·뗌, 센서는 MOTION → 리포트 카드): 결과의 대표 폴링레이트입니다. 지연 측정값 자체에서 계산합니다. 센서 실행은 J21 유무와 관계없이 **MOTION 기준 지연(MOTION → 리포트)의 σ**에서 계산합니다(‘실 폴링레이트 (MOTION 기준)’, `latency_eff_poll_*`, `eff_poll_primary_series=latency`, 위상 고정 경고도 그대로). 오너 결정(대표값 = 종단 지연)은 지연 대표값에 대한 것이고, 실 폴링레이트는 리포트 주기를 추정하는 값이라 출처를 따로 둡니다. 종단 지연의 σ는 센서 프레임·깨어남 흔들림이 섞여 낮게 나오므로 폴링레이트로 표시하지 않고, 종단 지연 카드에 ‘종단 지연 산포 (표준편차, 폴링레이트 아님)’로만 보여 줍니다(`e2e_std_us`, `e2e_spread_note`). 기기가 고정 주기 T로 리포트하고 자극이 그 주기와 무관하게 들어오면 지연 = 고정 부분 + U(0, T)이고, 표준편차 σ = T/√12입니다. 그래서 **T_eff = √12 · σ**, **실 폴링레이트 = 1e6 / T_eff (Hz)** 를 평균·표준편차와 함께 보여 줍니다. 범위 기준 값 `1e6 · 0.98 / (p99 − p1)`(U(0, T)의 p1–p99 폭은 0.98 T)은 작은 교차 확인 값입니다. 플래그 없는 행만 쓰며, 유효 표본이 30개보다 적으면 "표본 부족"으로 표시합니다. 지연 표준편차로 추정한 값이며, 스위치 디바운스·센서 프레임 등 다른 흔들림이 섞이면 실제보다 낮게 나옵니다. 반대로 시작 엣지가 기기의 리포트 일정에 맞물리면(고정 간격 자극, 또는 기기가 MOTION을 리포트에 맞춰 내는 모션 싱크·프레임 싱크) 흔들림이 작아져 **높게** 나옵니다. 보드는 호스트 폴링레이트(선언값, `DUTPOLL FRAME`이면 매 (마이크로)프레임)보다 자주 폴링하지 않으므로, 실 폴링레이트가 그 `max(1.3, 1 + 4/√n)`배를 넘으면 카드에 **위상 고정 의심** 경고를 띄우고 내보내기에 `eff_poll_bound_hz`와 `<계열>_eff_poll_warn`을 씁니다(값은 그대로 남기되 폴링레이트로 쓰지 말 것; 근거는 [docs/firmware-behavior-notes.md](docs/firmware-behavior-notes.md) F1). 가상 보드의 지연 흔들림은 설정한 DUT 폴링(bInterval 또는 매 (마이크로)프레임)의 U(0, 주기)를 따르므로 1/4/8 kHz 기기에서 그 근처 값이 나옵니다.
7. **리포트 간격 측정**(보조값, 2. DUT 확인 카드, 펌웨어 0.11.1 이상): 결과의 실 폴링레이트와 별개로, 리포트 사이 간격을 직접 잽니다. 누르고 마우스를 몇 초 동안 계속 움직입니다. 보드가 DUT 리포트 4000개의 간격을 보드 타이머(TIM2, 5 ns)로 재서 보내면(`POLLRATE` → `PRD` 줄), 페이지가 결과 아래 "리포트 간격 측정 (참고)" 칸에 **1e6 / 평균 리포트 간격(µs)** 을 보여 주고, 간격의 **표준편차**와 그것으로 낸 **폭**(±Hz, `1e6/(평균 ± 표준편차)` 범위)을 함께 씁니다. 중앙값 간격, 최소·최대 간격, 기준을 벗어난 간격의 비율(> 1.5× 중앙값)은 세부값입니다. 마우스를 멈춘 구간(장치가 NAK만 하고 리포트가 없음)은 `max(8 × 중앙값, 2 ms)`보다 긴 간격으로 보고 계산에서 뺍니다. 엔드포인트 디스크립터의 선언값(bInterval + 속도: FS 1000/bInterval, HS 8000/2^(bInterval−1))은 작은 참고 줄로만 보입니다. 8초 안에 4000개가 안 차면 `POLLRATE OFF`로 모인 만큼 받습니다. 측정 중에도 중지(STOP)는 켜져 있고, `STOP`은 보드의 캡처를 버립니다. 각 결과는 그 결과를 만든 측정에 묶입니다: 센서 측정은 자기 캡처를, 다른 측정 세션은 시작할 때(또는 끝난 뒤 처음 한 번) 같은 연결·같은 DUT에서 잰 단독 측정값을 내보내며, 나중의 측정이 이미 저장된 값을 바꾸지 않습니다. 화면에는 가장 최근 측정이 출처·시각과 함께 보입니다. 연결·해제, 펌웨어나 DUT가 바뀌면 이전 측정값은 화면과 새 측정에서 지웁니다. **0.11.0 보드도 그대로 쓰지만** 이 기능이 없어서 "실측 폴링레이트 없음(0.11.1 이상 필요)"으로 표시하고 내보냅니다.
8. **치팅 검사**(A/B, 자극 타이밍에서 선택): A = 기존 고정 패턴(간격·유지 + 0–999 µs 위상), B = 무작위. 블록(기본 200주기) 두 개가 A·B 한 쌍이고, 결과 위에 "치팅 검사 (A/B 비교)" 카드가 **패턴 감지 의심** / A/B 차이 있음(패턴 감지 아님) / **차이 없음** / **표본 부족**을 보여 줍니다. 계열마다 쌍 수, A/B 평균·σ, Δ평균 ± 쌍 간 σ, A/B 실 폴링레이트, 네 단측 p와 판정 규칙(쌍 부호 뒤집기 검정, p ≤ 0.001/m, 완전한 쌍 12개 이상, DUT 폴링 1 kHz 미만은 판정 안 함; `lib/abtest.js`, [STIMULUS.md](firmware/h743/STIMULUS.md))을 씁니다. 판정 규칙 줄과 계열 표에 계열마다 p 계산 방식(정확 / 몬테카를로)과 쌍 수를 씁니다. 설정 칸이 예정된 쌍 수를 보여 주고 "권장 횟수로 맞추기"가 횟수를 블록 × 32(16쌍)로 맞춥니다. 블록 앞 워밍업 min(20, 블록/10)주기를 빼고 블록당 20행이 남아야 하므로 블록 22 미만이면 경고하고 권장 버튼을 끕니다(항상 표본 부족). A/B 실행의 실 폴링레이트는 B(무작위) 블록만으로 계산하고, 결과 카드의 평균·표준편차는 "(A+B 전체)"로 표시한 A+B 합산값입니다(CSV `<계열>_mean_us`·`_std_us`·`_count`와 JSON `stats.<계열>`도 같은 합산값). 내보내기: CSV 열 `stim, blk, iv_us, hold_us, phase_us, dt_us`, 메타데이터 `stim_mode, stim_seed, stim_seed_src, stim_block, stim_iv_min_ms … stim_clamped`, `ab_verdict`와 계열마다 `<계열>_ab_n_a, _n_b, _mean_a_us, _mean_b_us, _sd_a_us, _sd_b_us, _pairs, _p_method, _p_faster, _p_slower, _p_narrower, _p_wider, _verdict`(검정에 쓴 행: 워밍업 뺀 완전한 쌍), 실 폴링레이트 행(B)의 `<계열>_eff_poll_count, _eff_poll_mean_us, _eff_poll_std_us`, 블록 종류별 전체 유효 행 `<계열>_a_count, _a_mean_us, _a_std_us, _a_t_eff_us, _a_eff_poll_hz, _a_eff_poll_range_hz`와 같은 `_b_*`; JSON `stim`, `ab`(`methods` 포함), `stats.<계열>.ab`, `stats.<계열>.blockA`·`blockB`.
9. **모션 플롯 탭**(보조 측정, 3. 모드·횟수 카드의 세 번째 탭, 펌웨어 0.11.7 이상): 기록 시간(1–20초)을 고르고 **기록 시작**을 누른 뒤 마우스를 움직입니다. 보드가 `MCAP <ms>`로 움직이는 인터페이스의 DUT HID 리포트마다 **보드 타이머 시각**(USB 호스트가 IN 전송에서 찍은 TIM2 시각, 5 ns는 틱 단위일 뿐 측정 정확도가 아님. 부하에서의 실제 시각 정확도는 실보드 검증 전)과 해독한 dx·dy·버튼·휠을 기록하면서 압축한 `MCD` 줄(LEB128/지그재그 바이트를 base64로, 줄당 최대 528바이트, `firmware/h743/include/mcap.h`)로 바로 보냅니다. 브라우저 이벤트나 PC·OS 지연은 들어가지 않습니다. 보드는 CDC가 받아 줄 때만 줄을 보내고(리포트 큐를 막지 않음), 약 1초 분량(16384개)의 버퍼가 넘치면 버린 리포트 수를 `drop=`으로, USB 호스트가 손실 플래그를 붙인 저장 샘플 수를 `lost=`로 알리며(잃은 USB 리포트의 정확한 수가 아님), 페이지는 PC가 받지 못한 부분을 **링크 구멍**으로 셉니다: 줄마다 붙는 순번 `s=`와 샘플 번호 `i=`가 건너뛰면 구멍 하나(연달아 잃은 줄은 한 구멍에 그 줄 수·리포트 수를 모두 셈), 끝 줄 `MCAP;state=done`의 `n=`(샘플)·`lines=`(보낸 줄) 보다 덜 받았으면 끝부분 잘림도 구멍으로 셉니다. 무엇이든 잃었으면 경고를 띄우고, 끝이 잘렸는데 0으로 보이는 일은 없습니다. 숫자를 숨기지 않고 타일로 보여 주고, 그런 간격은 통계에서 뺍니다. 화면: 리포트 간격 – 시간, 간격 히스토그램(대부분이 모인 범위 확대, 범위 밖 개수 표시), dx·dy – 시간, 누적 경로, 그리고 평균·중앙값 간격, 리포트율(1e6 / 평균 간격), 지터(σ, p99 = |간격 − 기준 주기|의 99번째 백분위), 건너뜀(기준 주기의 k배, k ≥ 2) · 중복(기준의 25 % 미만) 간격, 움직임 0 리포트, 멈춤 구간 제외 수. 기준 주기는 **보드가 기록한 인터페이스**의 선언 리포트 주기와 고대역 수(`MCAP;state=capture`·`done`의 `if=`, `period_ns=`, `hb=`; 키보드와 마우스가 함께 있는 복합 기기에서 STATE가 보여 주는 첫 인터페이스가 아님, CSV에도 저장)이고 모르면 중앙값이며, 고대역 기기는 건너뜀·중복을 분류하지 않습니다. **CSV 저장 / CSV 불러오기**(열 `index,t_us,dt_us,dx,dy,buttons,wheel,flags`, 메타데이터는 `# meta {JSON}` 한 줄을 따옴표로 감싼 한 칸: 기기 이름에 쉼표·`=`가 있어도 칸이 나뉘거나 수식이 되지 않고 그대로 돌아옴. 불러오기는 32 MB, 40만 행(빈 줄 포함 줄 수 제한), 줄 길이, 값 범위(첫 시각 0, 시각은 줄지 않고 25초 이내, dx·dy int16, 버튼·플래그 0–255, 휠 int8)를 넘으면 이유와 함께 거부). 기록 중에는 지연 측정·`POLLRATE`를 보드가 거부하고(`busy`), 반대로 측정 중에는 `MCAP`을 거부합니다. 중지(STOP)는 기록을 버립니다. 이 탭은 보조이며 폴링의 대표값은 여전히 결과의 **실 폴링레이트**(6)입니다. 비슷한 목적의 공개 도구(MousePlotter 등)의 코드·스타일·자산은 쓰지 않고 새로 작성했습니다.

**고대역 DUT**(펌웨어 0.11.2): 2. DUT 확인 카드가 소수 주기(`62.5 µs`), 고대역 트랜잭션 수와 서비스 간격, mult를 반영한 선언 폴링레이트(8000 × hb / 2^(bInterval−1)), 호스트 진단(`dut_q_max`, ISR 사이클, `rptlog_skipped`, `dut_pid_odd`)을 보여 줍니다. `hb=unsupported`면 경고합니다. 고대역 장치의 리포트 간격 측정은 평균으로 내고(마이크로프레임 안 ~18 µs와 나머지가 섞여 중앙값은 기준이 아님), 기준 벗어남은 서비스 간격 기준으로 셉니다. 지연 기반 실 폴링레이트는 125 µs 서비스(약 8 kHz)가 상한이라는 안내가 붙습니다. 가상 보드는 "가상 DUT"로 1/4/8 kHz와 16/24 kHz 고대역 기기, "벤치마크 감지 기기 흉내"(같은 정수 ms 간격·유지가 8번 이어지면 빨라짐)를 고를 수 있습니다. 테스트용 `BENCH_MOCK_OPTIONS.motionSync`는 MOTION이 리포트에 맞물린 기기(모션 싱크)를 흉내 내 위상 고정 경고를 확인합니다.

**안전.** 펌웨어 가드는 솔레노이드·EM·MARKER 출력을 한 번에 500 ms까지만 켭니다(하드웨어 차단, 물리적 상한). 페이지는 솔레노이드 구동과 누름 유지(클로저를 따라가는 MARKER도 가드 대상)를 **498 ms**(500 − 여유 2 ms)까지만 받고, 솔레노이드는 아래 솔레노이드 한계(1회 100 ms, 듀티 20 %)로 더 짧게 막습니다. 498 ms는 *명령* 유지 시간이고, 메인 루프가 늦으면 핀은 그보다 조금 더 켜질 수 있지만 500 ms에서 하드웨어가 끊습니다(이때는 가드 트립)(자세히: `firmware/h743/STIMULUS.md`). 페이지는 보내기 직전에 모든 명령을 한 번 더 검사합니다. `EMOUT`, `CLOSE`, `PULSE` 같은 수동 명령은 보내지 않습니다. 보드가 `ERR;cmd=GUARD`를 보내면 경고를 띄우고 측정을 멈추며, `STATUS`의 `guard_latched`가 풀릴 때까지 새 측정을 막습니다. 펌웨어 0.11.5부터 클로저도 가드 대상이고, 클로저 경로 전체(`CLOSE`, `PULSE`, `CLICKRUN`)에 1회 최대 닫힘(기본 498 ms, 홀 센서 직결용 `CLOSERLIM HALL`은 명령 20 ms, 가드 차단으로 물리 22 ms)과 실제 닫힌 시간 기준 이동 듀티(기본 50 %, `HALL` 10 %)를 펌웨어가 강제합니다. 이 한계는 시간 한계일 뿐이라, 홀 센서 직결 전에는 `hardware/README.md` 4.4.7의 전류 조건(센서 최대 단락 전류 ≤ 55 mA 등)을 확인하거나 외부 직렬 저항을 답니다. 호스트가 10초 동안 아무것도 보내지 않거나(페이지는 2초마다 `STATUS`), USB 연결·포트가 닫히거나, 측정 중 DUT가 빠지거나, 측정 중 가드가 트립하면 보드가 스스로 멈추고 `ERR;cmd=FAILSAFE;reason=…`와 `STOPPED`를 보냅니다. 독립 워치독(약 1초)이 멈춘 펌웨어를 리셋합니다(`hardware/README.md` 4.1). 펌웨어 0.11.6부터 솔레노이드(`SOLRUN`)에도 1회 최대 구동 **100 ms**와 이동 듀티 **20 %**(TSN0101B 코일 발열과 폴리퓨즈 F3 보호, `SOLLIM`으로 더 엄격하게만)를, `EMOUT`에는 이동 듀티 20 %를 펌웨어가 강제합니다. 넘는 `SOLRUN`은 `ERR;cmd=SOLRUN;reason=hold|duty`로 거부됩니다(`hardware/README.md` 4.1 '솔레노이드 한계', 값은 `hardware/sensor-jig/README.md` 6.4 발열 시험으로 확정 예정).

**페이지의 클로저 한계와 안전 정지 (펌웨어 0.11.5).** 페이지는 보드와 같은 한계(`click_limits`: 1회 최대, 누름 유지 ÷ 간격 듀티, 무작위면 범위 평균과 유지 최대, A/B는 둘 다)를 먼저 검사해, 넘는 설정은 보내지 않고 이유와 가능한 설정(예: `간격을 102 ms 이상으로`)을 설정 칸 아래와 시작할 때 보여 줍니다. 0.11.5 이전 0.11.x 보드에도 같은 498 ms · 50 %를 적용합니다. 센서 모드도 같은 방식으로 보드가 `STATE`에 알려 준 솔레노이드 한계(0.11.6, 기본 100 ms · 20 %, 터미널의 `SOLLIM`으로 더 엄격해질 수 있음)를 먼저 검사해 넘는 설정은 보내지 않고 이유와 가능한 설정(예: `솔레노이드 구동을 60 ms 이하로 줄이기`)을 보여 주며, 0.11.5 이하 보드에도 기본 한계를 페이지가 지킵니다. 센서 기본값은 `SOLRUN 300 50 110`입니다. 클릭·키 모드의 **클로저 모드**(일반 스위치 / 홀 센서 출력)는 `CLOSERLIM`을 보내고, 보드 정보에 현재 한계·하트비트·안전 정지 횟수·리셋 원인(`STATE`)을 보여 줍니다. 보드에는 고른 모드와 보드의 현재 한계 중 각 값의 더 엄격한 쪽을 겁니다: 이미 더 엄격하면 그대로 두고, 한 값만 더 엄격하면 둘을 모두 만족하는 사용자 값(`CLOSERLIM <max_ms> <duty_pct>`)을 보냅니다. 측정을 시작할 때마다 새 `STATUS`로 보드 한계를 다시 읽어(리셋으로 `SWITCH`로 돌아갔으면 다시 보냄) 계획을 다시 검사하고, `CLICKRUN` 직전에 한 번 더 확인합니다. 한계를 바꾸는 중에는 시작과 모드 변경을 막습니다. 홀 센서 직결 요약(전류 정격, B = GND/VDD 고르기, 그 밖에는 기계식)은 그 아래에 있고 전체 절차는 `hardware/README.md` 4.4.7입니다. `ERR;cmd=FAILSAFE;reason=heartbeat|usb|port|dut|guard`는 이유와 다음 할 일을 한국어로 띄우고, 멈춘 데까지의 결과를 저장할 수 있습니다(`failsafe` 내보내기 필드). 다시 연결했을 때 이전 연결의 `port`/`usb` 정지가 먼저 오면 정보로만 보여 줍니다. 하트비트용 `STATUS`는 보드가 알려 준 `hb_ms`의 1/3마다(최대 2초, `HEARTBEAT 2000`이면 약 0.67초) 모든 상태에서 나갑니다. 숨긴 탭에서는 브라우저가 페이지 타이머를 늦추므로(Chrome: 몇 분 뒤 1분에 한 번) 워커(`lib/heartbeat-worker.js`)가 박자를 유지합니다. 파일(`file://`)로 연 페이지나 CSP가 워커를 막는 사이트에서는 워커를 쓸 수 없어 측정 중 탭이 숨겨지면 경고합니다(사이트라면 탭을 화면에 두라고 안내). 사이트에 올릴 때는 `lib/heartbeat-worker.js`를 그 URL로 제공하고, `lib/heartbeat.js`를 페이지 스크립트로 허용하고, CSP에 `worker-src 'self'`(또는 워커의 정확한 URL)를 넣으세요. 그래도 멈추면 보드가 10초 안에 안전하게 멈춥니다. 백그라운드에서 오래 잴 때는 `http://localhost`로 여세요.

**가상 보드.** `가상 보드 (하드웨어 없이 시험)`를 켜고 연결하면 펌웨어와 같은 줄 형식과 인자 검사로 응답하는 가상 보드(`web/benchmark/lib/mock-board.js`)에 붙습니다. 값은 만든 숫자이며 결과 파일에 `virtual_board,yes`로 표시됩니다. 같은 가상 보드를 단위 테스트와 브라우저 E2E 테스트(Playwright)가 씁니다.

| 클릭·키 모드: 누름·뗌의 실 폴링레이트 + 단독 리포트 간격 측정 (가상 보드) | 센서 모드: 실 폴링레이트 + 측정 중 리포트 간격 (가상 보드) |
|---|---|
| ![click](web/benchmark/screenshots/click-mode.png) | ![sensor](web/benchmark/screenshots/sensor-mode.png) |

![측정 중: 아래 막대의 정지 버튼, 경과·남은 시간 (가상 보드)](web/benchmark/screenshots/running.png)

![실 폴링레이트 (센서 지연, 가상 보드, 1 kHz)](web/benchmark/screenshots/eff-polling.png)

![리포트 간격 측정 (참고, 가상 보드, 1 kHz)](web/benchmark/screenshots/polling-rate.png)

![자극 타이밍 설정: 치팅 검사 (가상 보드)](web/benchmark/screenshots/stimulus.png)

![치팅 검사 결과: 벤치마크 감지 가상 기기 → 패턴 감지 의심 (가상 보드, 실측 아님)](web/benchmark/screenshots/ab-suspect.png)

![클로저 모드: 홀 센서 출력, 한계 검사와 직결 요약 (가상 보드)](web/benchmark/screenshots/closer-mode.png)

![보드 정보: 클로저 한계, 하트비트, 리셋 원인 (가상 보드, 워치독 리셋 흉내)](web/benchmark/screenshots/closer-board-info.png)

테스트: `node --test web/benchmark/test/`(프로토콜 파싱, 실행 계획·전송 검사, 통계, 실 폴링레이트(1/4/8 kHz 균일 흔들림, 가상 보드 지연이 DUT 폴링을 따름, 호스트 폴링레이트를 넘는 위상 고정 경고와 그 문턱이 균일 기기를 잘못 잡지 않음), 자극 주의 문구(쉬는 시간 1초 이상, 누름 20 ms 미만), 리포트 간격 계산, CSV/JSON, DB 어댑터, 가상 보드의 1000/4000/8000 Hz 리포트 흐름, `test/stim.test.mjs`: STIM 파싱·계획·전송 검사, 가상 보드 STIM 추첨이 펌웨어와 비트 단위로 같음, 고대역 필드·선언값, A/B 판정과 내보내기 필드, `test/safety.test.mjs`: 0.11.5 `STATE` 꼬리·`CLOSERLIM`·`FAILSAFE` 파싱, 듀티·1회 최대·RAND/AB 검사와 제안값, 하트비트 워커 대체, 가상 보드의 클로저 한계·페일세이프, 페이지 검사와 가상 보드 `click_limits`가 1500개 조합에서 같은 판정) · `cd web && npm ci && npx playwright install chromium && npx playwright test`(두 모드 연결 → 측정 → 결과 → 내보내기, 두 모드의 실 폴링레이트와 표본 부족, 모션 싱크 가상 기기의 위상 고정 경고와 기기 설정 내보내기, 리포트 간격 단독·센서 측정, 0.11.0 보드, 자극 타이밍(무작위 기본, STIM 순서·seed·clamped, 0.11.2 보드는 고정), 치팅 검사(벤치마크 감지 가상 기기는 패턴 감지 의심, 보통 기기는 차이 없음, 쌍 부족은 표본 부족), 고대역·4/8 kHz 가상 DUT, 단계 표시·상태 칩, 아래 막대의 정지·Esc, 설정 기억, 탭 키보드 이동, 친절한 시리얼·펌웨어 오류, 0.11.5 클로저 한계(듀티 거부와 제안, 홀 센서 모드, 리셋 뒤 다시 보냄, 터미널에서 건 한계 유지, 0.11.4 보드), 페일세이프(하트비트, 포트, DUT, 가드), 정상 사용에서 하트비트 유지, 숨긴 탭(파일: 경고, http: 워커가 STATUS 유지)). 페이지 흐름 도우미(`lib/ui.js`: 단계, 진행률·남은 시간, 오류 문구, 설정 저장 형식)는 `test/ui.test.mjs`가 봅니다. 둘 다 CI에서 돕니다.

이전 페이지(XLAT / TAB Rabbit / RabbitBridge, 더 이상 쓰지 않음)는 동작을 바꾸지 않고 [`web/benchmark-legacy`](web/benchmark-legacy)로 옮겼습니다.

더 읽을 곳: 보드 설계 [hardware/README.md](hardware/README.md) · 회로 시뮬레이션 [hardware/sim/README.md](hardware/sim/README.md) · 펌웨어 [firmware/h743](firmware/h743), 기준 기기 [firmware/refdev](firmware/refdev) · 웹 페이지 [web/benchmark](web/benchmark)

자석축 스위치 벤치(스트로크, 자성, 키압 곡선 측정)는 별도 저장소 [lubydubybubu/itlubs-switch-bench](https://github.com/lubydubybubu/itlubs-switch-bench)로 옮겼습니다.

## Contents

```
web/benchmark/              v0.9 board measurement page (Web Serial, FW 0.11.x): index.html, app.js, lib/ (protocol, stats,
                            export, page-flow helpers, heartbeat clock, disabled DB adapter, virtual board), test/ (node --test), e2e/ (Playwright)
web/benchmark-legacy/       previous page (XLAT + TAB Rabbit + H743 adapter), moved unchanged, with its node tests
web/package.json            test tooling only (Playwright); the pages need no build
web/database/index.html     results database page (admin edit + public list)
bridge/                     RabbitBridge: .NET 9 WinForms tray app, local HTTP on 127.0.0.1:53941
firmware/patches/           patches against teamfinalmouse/xlat v1.4.0 (GPL-3.0)
firmware/jlink/             J-Link Commander scripts (backup / flash / verify)
firmware/h743/              itlubs-bench v0.9 board firmware skeleton (STM32H743, PlatformIO)
firmware/refdev/            v1.0 board reference HID device (CH32V305, USB HS, known latency): Makefile, host tests,
                            own CH32V305 register header / start-up / linker script (chip/)
hardware/                   itlubs-bench v0.9 board: design notes (Korean) and KiCad 9 schematic
```

## Legacy: XLAT tester + TAB Rabbit

> 기존 방식입니다. v0.9 보드 이전의 측정 경로이며, 과거 결과와 비교하거나 보드가 없을 때를 위해 남겨 둡니다. 이 경로의 웹 페이지는 동작을 바꾸지 않고 [`web/benchmark-legacy`](web/benchmark-legacy)로 옮겼습니다(`web/benchmark`는 이제 v0.9 보드 전용 페이지).

Before the board, measurements used two external testers:

- **Mouse click latency** — an [XLAT](https://github.com/teamfinalmouse/xlat) tester (patched firmware) driven from the browser over Web Serial.
- **Keyboard key latency** — a TAB Rabbit solenoid tester that physically presses the key; a small Windows bridge (`RabbitBridge`) drives it and times the OS key event, including Hall-effect / magnetic-switch keyboards.

Both paths collect press/release latency samples in one web UI, compute statistics and save results to the site's benchmark database.

> 한국어 요약: itlubs.com 리뷰용 **마우스·키보드 입력 지연 측정 도구**입니다. 마우스는 XLAT 측정기(Web Serial), 키보드는 전자석(솔레노이드)으로 키를 직접 누르는 TAB Rabbit을 Windows 브리지로 제어해(자석축/홀 키보드 포함) 누름/뗌 지연을 수집·통계 처리하고 사이트 DB에 저장합니다. 측정 웹은 XLAT 펌웨어를 수정해 웹에서 트리거를 걸 수 있게 했고, 그 패치를 함께 공개합니다.

```mermaid
flowchart LR
  M[Mouse under test] --> X[XLAT tester<br/>patched firmware]
  X -- USB CDC / Web Serial --> W[web/benchmark-legacy<br/>browser]
  M2[Keyboard under test] --> R[TAB Rabbit]
  R -- serial 921600 --> B[RabbitBridge.exe<br/>127.0.0.1:53941]
  B -- local HTTP --> W
  W -- site admin API --> S[(itlubs.com<br/>benchmark DB)]
  S --> D[web/database]
```

### Measurement design (legacy)

- **XLAT path:** the patched firmware accepts `START`/`STOP` and settings over its virtual COM port, so the web page can run unattended repeat tests ("NEON tester": rounds × clicks × interval) instead of manual triggering. Samples are timed by XLAT's 1 MHz hardware timer.
- **Polling rate is never back-computed from click latency.** The configured rate comes from the USB endpoint `bInterval`; a measured rate is shown only when enough consecutive HID reports exist.
- **TAB Rabbit path:** the bridge opens the serial port at 921600 8N1, measures the CDC round-trip delay first and subtracts it, detects the key via a low-level keyboard hook, then measures press and release edges separately.
- **Quality flags:** each run stores the method, firmware version and quality reasons (e.g. too few samples) alongside min/avg/median/p95/stdev, so weak runs are visible instead of silently published.

### XLAT firmware patches (GPL-3.0, legacy)

Base: `teamfinalmouse/xlat` tag **v1.4.0**.

- `xlat-v1.4.0-web-trigger.patch` — first version: serial command control for web-triggered tests.
- `itlubs-1.1.0` … `itlubs-1.1.3.patch` — cumulative "itlubs" builds (each applies alone on v1.4.0): selectable input trigger edge (falling / rising / both), version branding, larger FreeRTOS heap, USB host tweaks (1.1.3).
- `xlat-itlubs-auto.patch` + `firmware/xlat-auto/src/` — **itlubs 1.3.0, automatic trigger** (includes 1.1.3): the board presses the mouse itself with no extra parts — D5 (TIM5 output compare) open-drain straight onto the switch signal line, Hi-Z when released and on boot/reset/faults, never push-pull (an optocoupler LED is wired low side), stops within 3 s when the host goes silent; hand presses are timed from the A0 capture too; `PROBE` checks the line read-only; optional D6 NC hold for SPDT switches with a lifted NC leg N times (default 1010), times everything on one 10 ns timer (sense line by input capture on A0, USB reports in the transfer-complete interrupt), randomizes the interval so the USB frame phase is uniform, has a loopback self test, and fixes XLAT's −0.99 % timer scale (TIM2 prescaler). Same line format, so `web/benchmark-legacy` reads it unchanged. Build with `firmware/xlat-auto/build.sh`; CI uploads the `.bin`/`.hex` as an artifact. Not yet tested on hardware — wiring, flashing, self test and error budget: [`docs/xlat-improved.md`](docs/xlat-improved.md).

```sh
git clone --branch v1.4.0 https://github.com/teamfinalmouse/xlat.git && cd xlat
git apply ../firmware/patches/itlubs-1.1.3.patch
mkdir build && cd build
cmake .. -DCMAKE_TOOLCHAIN_FILE=arm-none-eabi.cmake -DCMAKE_BUILD_TYPE=Release && make -j
```

Both `itlubs-1.1.3` and `xlat-v1.4.0-web-trigger` were verified to apply and build with `gcc-arm-none-eabi` (Ubuntu 24.04); CI repeats this on every push. **Prebuilt firmware binaries are intentionally not included** — build from source. Flashing is at your own risk; take a backup first (`firmware/jlink/jlink-dump.jlink`).

### Keyboard bridge (TAB Rabbit, legacy)

The vendor's own TAB Rabbit / KeyRabbit desktop app is closed-source and is **not** included or redistributed here; this repo contains only my bridge and web UI that talk to the device.


```sh
cd bridge && dotnet publish -c Release   # Windows, .NET 9 SDK
```
The bridge listens only on `127.0.0.1:53941` (`/health`, `/status`, `/start`, `/stop`). Requests from any page other than itlubs.com (or a local `http://localhost` / `http://127.0.0.1` copy of `web/`) are refused, and `/start` / `/stop` accept only POST with such an Origin. The prebuilt `RabbitBridge.exe` served to the site admin is not part of this repo.

## Web pages

`web/benchmark` is the v0.9 board page (above); it makes no site API call. `web/benchmark-legacy` and `web/database` are copies of what runs on itlubs.com. They call the site's own APIs (an admin save endpoint and a public list endpoint) and expect an authenticated admin session for saving; the server side lives in the site repository and is not included. Opened standalone they still work as a measurement UI over Web Serial (Chromium-based browsers).

### H743 results and the site DB

Site DB upload is **not connected** for results from the itlubs-bench H743 board (H743 결과는 아직 사이트 DB 저장을 지원하지 않음, CSV·JSON으로 저장). The site's admin save API (owned by the site's own repository) has fields for XLAT / TAB Rabbit results only; posted as-is, H743 rows would lose their target, edge and onset basis and a timeout (flag) would land as an unmarked zero. In `web/benchmark` the upload lives in one isolated adapter, `lib/upload.js`: `enabled = false`, `upload()` always rejects, and the file contains no network call (a unit test checks this); `buildPayload()` sketches the fields below. The **사이트 DB 저장** button stays disabled. The legacy page (`web/benchmark-legacy`) keeps its own guard (button disabled, `saveBenchmark` refuses H743 samples). Use **CSV / JSON 저장** for H743 runs until the API supports them.

Proposal for the site team — fields an H743 result would need (nothing here is implemented on the site side):

| Level | Field | Example / meaning |
|---|---|---|
| run | `measurementDevice` | `"itlubs-bench H743"` |
| run | `boardFirmware` | firmware version from `STATE;fw=itlubs-bench-<ver>` |
| run | `capture` | `"board-host"` (the board is the DUT's USB host) |
| run | `dut.vid`, `dut.pid` | DUT USB VID/PID as enumerated by the board |
| run | `dut.speed` | `"low"` / `"full"` / `"high"` (as in `DUT;speed=`) |
| run | `dut.bInterval`, `dut.periodUs` | endpoint bInterval and the resulting poll period |
| run | `mode`, `intervalMs`, `durationMs`, `count` | run plan (click / key / sensor) |
| run | `click` | closer config (one closer since board v0.9): `target` (`b<n>` / `k<usage>`), `wiring`, `onset` |
| sample | `target` | button/key; `(index, edge)` is the sample key |
| sample | `edge` | `press` / `release` |
| sample | `index` | cycle index |
| sample | `latencyUs`, `onsetUs`, `totalUs` | as in the CSV |
| sample | `onset`, `basis` | onset source and onset basis; stats must not mix bases |
| sample | `flag` | non-zero = timeout / lost report etc.; flagged samples must be stored as such, never as 0 µs |

## Role

Built by LUBY for the itlubs.com gear reviews: measurement method and requirements come from hands-on gear testing, and results were validated on real devices. Implementation was done with AI coding assistance.

## License

| Part | Path | License |
|---|---|---|
| Own software (web pages, bridge, bridge tests, hardware helper scripts, CI) | `web/`, `bridge/`, `bridge-tests/`, `hardware/**/*.py`, `hardware/**/*.sh`, `.github/` | MIT (`LICENSE`, `web/LICENSE`, `bridge/LICENSE`, `bridge-tests/LICENSE`) |
| Firmware (XLAT patches, H743 firmware, CH32V305 reference device) | `firmware/` | GPL-3.0-only (`firmware/COPYING`); XLAT © Finalmouse / contributors, see `firmware/README.md`; third-party notices (ST HAL template, BSD-3-Clause) in `firmware/THIRD_PARTY.md` |
| Hardware designs (KiCad, fabrication outputs, CAD, SPICE netlists/models) | `hardware/` except the scripts | CERN-OHL-P-2.0 (`hardware/LICENSE`) |
| Documentation | `docs/` and every `*.md` outside `firmware/` | CC BY 4.0 (`docs/LICENSE`) |

Copyright © 2026-2027 lubydubybubu unless a file or folder names another holder. `firmware/refdev/` contains no WCH code: its register header, start-up code and linker script are this project's own (`firmware/refdev/chip/README.md`).
