# itlubs-xlat-benchmark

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

- PC는 USB-C `PC 연결 (웹, 전원)` 포트에 꽂고, 크롬 계열 브라우저에서 [`web/benchmark`](web/benchmark) 페이지를 열어 Web Serial로 보드를 조작합니다. 보드 전원도 이 포트에서 받습니다.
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

**디버그.** 오실로스코프 단자에 신호 하나(스위치 노드, MOTION, 솔레노이드, MARKER)를 내보낼 수 있고, `J17` 헤더에 점퍼 하나를 끼워 고릅니다. **실제 측정 때는 J17 점퍼를 빼 둡니다.** 스코프 트리거는 `MARKER` 헤더(보드 명령을 따라가는 펄스)를 씁니다.

**결과.** 웹 페이지가 샘플을 받아 통계(평균, 중앙값, 표준편차 등), 차트, 표를 보여 주고 CSV로 저장합니다. itlubs.com 벤치마크 DB 저장(`/api/admin/benchmarks`)은 사이트 API에 이 보드용 필드가 아직 없어 **지금은 막혀 있고 CSV로만 저장**합니다([아래](#h743-results-and-the-site-db)).

**정확도(시뮬레이션).** 스위치 닫힘(누름) 감지 지연은 0.22–5.48 µs입니다. 시뮬레이션 기준값 0.67 µs를 빼고 보면 −0.45 / +4.81 µs 폭이고, 최악은 기기 쪽 100 nF 디바운스 커패시터가 있을 때입니다. 0.67 µs는 시뮬레이션 수치라 펌웨어가 빼지 않으며(결과는 시각 차이 그대로), 실보드에서 보정한 뒤에만 뺄 수 있습니다. MOTION 입력 지연 폭은 0.25 µs 이내입니다. 실보드 확인은 아직 하지 않았습니다.

더 읽을 곳: 보드 설계 [hardware/README.md](hardware/README.md) · 회로 시뮬레이션 [hardware/sim/README.md](hardware/sim/README.md) · 펌웨어 [firmware/h743](firmware/h743) · 웹 페이지 [web/benchmark](web/benchmark)

## Contents

```
web/benchmark/index.html    measurement UI (Web Serial, XLAT + TAB Rabbit protocols, stats, chart, save)
web/benchmark/test/         node --test: pure H743 page logic (pairing, onset basis, CLICKCH commit), DB Save guard
web/database/index.html     results database page (admin edit + public list)
bridge/                     RabbitBridge: .NET 9 WinForms tray app, local HTTP on 127.0.0.1:53941
firmware/patches/           patches against teamfinalmouse/xlat v1.4.0 (GPL-3.0)
firmware/jlink/             J-Link Commander scripts (backup / flash / verify)
firmware/h743/              itlubs-bench v0.9 board firmware skeleton (STM32H743, PlatformIO)
hardware/                   itlubs-bench v0.9 board: design notes (Korean) and KiCad 9 schematic
```

## Legacy: XLAT tester + TAB Rabbit

> 기존 방식입니다. v0.9 보드 이전의 측정 경로이며, 과거 결과와 비교하거나 보드가 없을 때를 위해 남겨 둡니다.

Before the board, measurements used two external testers:

- **Mouse click latency** — an [XLAT](https://github.com/teamfinalmouse/xlat) tester (patched firmware) driven from the browser over Web Serial.
- **Keyboard key latency** — a TAB Rabbit solenoid tester that physically presses the key; a small Windows bridge (`RabbitBridge`) drives it and times the OS key event, including Hall-effect / magnetic-switch keyboards.

Both paths collect press/release latency samples in one web UI, compute statistics and save results to the site's benchmark database.

> 한국어 요약: itlubs.com 리뷰용 **마우스·키보드 입력 지연 측정 도구**입니다. 마우스는 XLAT 측정기(Web Serial), 키보드는 전자석(솔레노이드)으로 키를 직접 누르는 TAB Rabbit을 Windows 브리지로 제어해(자석축/홀 키보드 포함) 누름/뗌 지연을 수집·통계 처리하고 사이트 DB에 저장합니다. 측정 웹은 XLAT 펌웨어를 수정해 웹에서 트리거를 걸 수 있게 했고, 그 패치를 함께 공개합니다.

```mermaid
flowchart LR
  M[Mouse under test] --> X[XLAT tester<br/>patched firmware]
  X -- USB CDC / Web Serial --> W[web/benchmark<br/>browser]
  M2[Keyboard under test] --> R[TAB Rabbit]
  R -- serial 921600 --> B[RabbitBridge.exe<br/>127.0.0.1:53941]
  B -- local HTTP --> W
  W -- POST /api/admin/benchmarks --> S[(itlubs.com<br/>benchmark DB)]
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

The pages are copies of what runs on itlubs.com. They call the site's own APIs (`/api/admin/benchmarks`, `/api/benchmarks`) and expect an authenticated admin session for saving; the server side lives in the site repository and is not included. Opened standalone they still work as a measurement UI over Web Serial (Chromium-based browsers).

### H743 results and the site DB

**DB 저장** is disabled for results from the itlubs-bench H743 board (H743 결과는 아직 사이트 DB 저장을 지원하지 않음, CSV로 저장). The site API (`POST /api/admin/benchmarks`, owned by the itlubs-web repository) has fields for XLAT / TAB Rabbit results only; posted as-is, H743 rows would lose their target, edge and onset basis and a timeout (flag) would land as an unmarked zero. The page disables the button and `saveBenchmark` refuses H743 samples as well. Use **CSV 저장** for H743 runs until the API supports them.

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

- `firmware/` — GPL-3.0-only (derivative of XLAT, see `firmware/COPYING`). XLAT © Finalmouse / contributors.
- Everything else (`web/`, `bridge/`) — MIT, see `LICENSE`.
