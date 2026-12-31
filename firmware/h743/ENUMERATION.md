# DUT 열거: Windows 10/11과 같은 순서 (`ENUM`, 펌웨어 0.11.4)

## 왜

보드는 DUT(마우스·키보드)의 USB 호스트입니다. 0.11.3까지의 열거는 임베디드 호스트의 최소 순서였습니다. 첫 장치 디스크립터를 8바이트로 읽고, 두 번째 리셋이 없고, 문자열·BOS·MS OS 디스크립터를 읽지 않았습니다. 또 부트 인터페이스에 `SET_PROTOCOL(report)`를 보냈고 요청을 µs 간격으로 붙여 보냈습니다. 장치 펌웨어는 이 차이로 "PC가 아닌 호스트(벤치마크 장비)"를 알아채고 동작을 바꿀 수 있습니다(PR #19 분석). 0.11.4부터는 기본 열거가 Windows PC의 순서와 시간 간격을 따릅니다. 예전 순서는 `ENUM MIN`으로 고를 수 있습니다(디버그, 비교용).

폴링(bInterval, `DUTPOLL`), high-bandwidth, 타임스탬프, `POLLRATE`는 바뀌지 않습니다. 열거가 끝난 뒤의 동작은 0.11.3과 같습니다.

## 명령과 출력

```
ENUM                    현재 설정 출력 → ENUM;mode=win;leds=0
ENUM WIN [<leds>]       Windows 순서(기본). leds 0..7 = 키보드에 보낼 잠금 LED 바이트(bit0 Num, bit1 Caps, bit2 Scroll)
ENUM MIN                0.11.3의 최소 순서
                        잘못된 인자 → ERR;cmd=ENUM;reason=args
```

- 다음 연결(꽂기)부터 적용됩니다. 모드와 LED 바이트는 연결을 감지한 순간 함께 고정되므로, 디바운스나 열거 중에 보낸 `ENUM`은 지금 열거 중인 장치의 요청 순서도 LED 값도 바꾸지 않습니다. 이미 열거된 DUT는 다시 꽂아야 합니다(보드가 버스 리셋으로 다시 열거하는 것 자체가 PC와 다른 행동이라 하지 않습니다).
- `ENUM`을 보내면 "본 적 있는 VID/PID/bcdDevice" 기억도 지웁니다(아래 0xEE).
- 열거가 끝나면 `DUT;state=configured;…`(형식 그대로)와 `DUTIF` 줄 뒤에 한 줄이 더 나옵니다.

```
DUTENUM;mode=<win|min>;reqs=<제어 전송 수>;stalls=<STALL 수>;fails=<시간 초과/오류 수>;resets=<포트 리셋 수>;enum_ms=<연결→구성 ms>
```

  `stalls`는 선택 요청(문자열, BOS, 0xEE, SET_IDLE, LED)이 STALL된 수입니다. 정상 장치도 대부분 0xEE에서 STALL합니다. 페이지는 이 줄을 아직 해석하지 않습니다(알 수 없는 줄은 무시).

## 순서 (WIN, 기본)

| # | 요청 / 동작 | 값 | 근거 | 확실도 |
|---|---|---|---|---|
| 1 | 연결 디바운스 | 100 ms + 0–15 ms | [1] "at least 100ms", [2] Windows 8부터 지연은 규격 + "0-15 milliseconds" | 문서 |
| 2 | 포트 리셋 | 50 ms(TDRSTR, 루트 포트), 회복 10 ms + 0–15 ms | USB 2.0 7.1.7.5, [1] "at least 10ms" | 길이는 xHCI가 정함: 분석기로 확인 |
| 3 | `GET_DESCRIPTOR(Device)` 주소 0 | wLength **64**, EP0 MPS 8(LS)/64(FS, HS) | [1] "transfer size of 64 bytes", [5] Win10 22H2 "wLength=64", [6] Linux hub.c "This is what Windows does" | 문서 + 버스 캡처 |
| 4 | 두 번째 포트 리셋 | **LS/FS만**. HS는 없음(재시도 때는 HS도) | [1] Second Port Reset, [2] Windows 8: HS 장치는 한 번만, 재시도 때 두 번 | 문서 |
| 5 | `SET_ADDRESS 1`, 회복 | 10 ms + 0–15 ms | [1] "wait for at least 10ms" | 문서 |
| 6 | `GET_DESCRIPTOR(Device)` | 18 | [1] full descriptor, [5] "followed by proper length" | 문서 + 캡처 |
| 7 | `GET_DESCRIPTOR(Configuration)` | **255**, wTotalLength > 255면 그 길이로 한 번 더 | [1] "will specify a length of 255 bytes", [5] Win11 버스 분석기(Alan Stern), Win10 QEMU | 문서 + 버스 캡처 |
| 8 | 문자열 0xEE(MS OS 1.0), langid 0 | wLength 0x12 | [3] 요청 형식 wLength 0x12; bcdUSB 1.0/1.1이면 생략[1]; 같은 VID/PID/rev는 처음 한 번만(레지스트리 `UsbFlags\…\osvc`)[1][3][4] | 문서 |
| 9 | 문자열 iSerialNumber, langid 0x0409 | 0xFF | [1] 순서·langid 0x409 | 순서 문서, 길이 미확인 |
| 10 | 문자열 0(언어 ID) | 0xFF | [1] | 순서 문서, 길이 미확인 |
| 11 | BOS(bcdUSB > 0x0200): 머리 5바이트, 그다음 wTotalLength | 5, total | [2] "immediately after the Language ID query", 머리 다음 전체 | 순서 문서, 5는 BOS 머리 크기 |
| 12 | 문자열 iProduct, langid 0x0409 | 0xFF | [1] | 순서 문서, 길이 미확인 |
| 13 | (허브 드라이버 끝 → PnP가 HID 클래스 드라이버를 올림) | 20–60 ms | 공개 수치 없음 | 자리값: 분석기로 맞출 것 |
| 14 | `SET_CONFIGURATION` | bConfigurationValue | (usbccgp/hidusb) | 순서는 일반 지식 |
| 15 | HID 인터페이스마다 `SET_IDLE(0)`(STALL 허용) | | [8] 7.2.4, [9] Linux가 Windows를 따라 SET_IDLE을 먼저 보냄 | 일반 |
| 16 | `GET_DESCRIPTOR(Report)` | **wDescriptorLength + 0x40** | 작업 지시(USBPcap 관찰로 널리 알려진 값). 1차 출처는 찾지 못함 | **미확인: 분석기로 확인** |
| 17 | `SET_PROTOCOL` | **보내지 않음** | [8] 7.2.6: 장치는 리셋 뒤 리포트 프로토콜. Windows hidclass는 보내지 않음 | 일반 |
| 18 | 키보드(Num/Caps/Scroll Lock 비트가 있는 Output 리포트의 인터페이스): 잠금 LED Output 리포트 | 인터럽트 OUT 엔드포인트가 있으면 그쪽(NAK면 그 엔드포인트의 bInterval 주기로 다시, 첫 전송부터 300 ms까지), 없으면 `SET_REPORT(Output, id)` | [8] 부트 키보드는 호스트의 Set_Report(Output) 없이 LED를 바꾸지 않음. kbdclass가 장치 도착 때 LED 상태를 보냄(PC에 꽂으면 NumLock LED가 바로 맞춰지는 이유) | 동작은 일반 지식, 값·시점 미확인 |

**LED 리포트의 비트.** 리포트 디스크립터에서 LED 페이지(0x08) usage 1(Num), 2(Caps), 3(Scroll)이 1비트 Variable 필드로 있는 첫 Output 리포트(리포트 ID 단위)를 고르고, 그 세 비트의 위치를 기억합니다. 보내는 리포트는 그 위치에만 `leds`의 비트 0..2를 놓고 나머지(벤더 필드, Compose/Kana 같은 다른 표시등, 상수 패딩)는 모두 0입니다. 따라서 잠금 비트 앞에 벤더 바이트가 있는 복합 장치도 잠금 비트가 제자리에 갑니다. 다음 경우에는 LED 리포트를 보내지 않습니다. 잠금 usage가 Array이거나 1비트보다 넓은 경우, 리포트 ID가 섞인 경우, 리포트 디스크립터가 광고한 길이(wDescriptorLength)보다 짧게 온 경우(항목 경계에서 끝나도, 빠진 끝에 같은 ID의 Output 필드가 더 있을 수 있음), 그리고 리포트 디스크립터 해석이 실패한 경우(잘린 항목, Report Size × Report Count가 리포트 최대 길이를 넘음. 곱하기 전에 검사하므로 32비트 넘침으로 짧은 길이가 나오지 않음)입니다. 짧게 오거나 해석이 실패해도 그때까지 읽은 입력 레이아웃으로 폴링은 합니다(0.11.3과 같음).

**인터럽트 OUT 완료.** 첫 전송 뒤에는 메인 루프가 지날 때마다 완료를 확인합니다. 바로 ACK한 장치는 기다리지 않고 다음 인터페이스로 넘어갑니다(0.11.4 초안은 성공해도 300 ms를 다 기다렸음). NAK는 마지막 시도에서 엔드포인트 서비스 주기(bInterval, `hid_poll_period_us`) 뒤에 다시 보냅니다. 첫 전송부터 300 ms가 지나면 포기하고(`fails`에 셈) 다음으로 넘어갑니다.

모든 제어 요청 사이에 1–3 ms(µs 단위로 무작위)를 둡니다. PC는 요청을 µs 간격으로 붙여 보내지 않습니다. 정확한 간격은 공개된 값이 없어 자리값이고, 분석기 캡처로 맞춥니다. 무작위 값은 연결 시각으로 시드를 섞은 xorshift32에서 나옵니다.

**STALL·실패 허용.** 8–12번(문자열, MS OS, BOS), 15번(SET_IDLE), 18번(LED)은 STALL, 오류, 시간 초과 어느 것이든 다음 단계로 넘어갑니다(`DUTENUM`의 `stalls`/`fails`에 셉니다).

**시간 제한(단계별).** 제어 전송의 시간 제한은 전송 전체가 아니라 단계마다 따로입니다. 필수 요청과 선택 요청이 같습니다.

| 단계 | 제한 | 비고 |
|---|---|---|
| SETUP | 300 ms | 오류 3번까지 그 단계를 다시 |
| DATA (IN/OUT) | 1000 ms | NAK하는 IN은 HAL이 계속 다시 냄. 오류 3번까지 다시. 실패해도 받은 바이트 수는 남음(아래 3번) |
| STATUS | 300 ms | OUT 상태 단계의 NAK는 같은 제한 안에서 다시 |
| 인터럽트 OUT LED | 첫 전송부터 300 ms | NAK는 bInterval 주기로 다시 |

따라서 계속 NAK하는 선택 문자열 요청 하나는 최대 약 1.3 s(SETUP + DATA 1000 ms)를 씁니다. 0xEE 무응답 테스트가 이 경로입니다.

**8바이트 접두와 호환 재시도.** 3번(장치 64바이트)이 실패해도 그때까지 받은 첫 8바이트가 장치 디스크립터로 맞으면(bLength 18, 형식 1, bMaxPacketSize0이 LS 8 / HS 64 / FS 8·16·32·64) Windows처럼 성공으로 보고 두 번째 리셋으로 갑니다[1]("errors after the first 8 bytes"). 7번(구성 255바이트)이 실패해도 9바이트 머리가 맞으면 wTotalLength로 다시 읽습니다. 접두조차 없이 실패하면(예: 64/255바이트 요청을 STALL하는 장치) 그 연결의 남은 재시도는 같은 요청을 되풀이하지 않고 0.11.3의 길이(장치 8 → 18, 구성 9 → wTotalLength)로 읽습니다. 이 전환은 연결마다 한 번이고 재시도 횟수(3번)를 늘리지 않습니다. 나머지 순서(두 번째 리셋, 문자열, BOS, 간격)는 WIN 그대로입니다. 16번(리포트 디스크립터, wDescriptorLength + 0x40)이 실패하면 인터페이스마다 한 번 광고한 길이 그대로(MIN과 같은 wLength) 다시 읽고, 그래도 실패할 때만 부트 프로토콜로 가거나 인터페이스를 건너뜁니다. BOS 머리가 오고 전체가 STALL해도 넘어갑니다(Windows 8은 이때 열거를 실패시키지만[2], 측정 장비가 장치를 버릴 이유는 없음). 3, 5, 6, 7, 14번이 실패하면 0.11.3처럼 포트 리셋부터 3번까지 다시 하고(재시도는 리셋 두 번 + 100 ms 대기[1][2]), 그래도 안 되면 `DUT;state=error;step=<dev64|addr|dev18|cfg255|cfg|setcfg>;reason=…`입니다.

**부트 프로토콜.** 리포트 디스크립터에서 버튼, X/Y, 키를 찾지 못한 부트 인터페이스만 0.11.3처럼 `SET_PROTOCOL(boot)`로 바꿉니다. 이건 Windows가 하지 않는 동작이지만, 그런 장치는 다른 방법으로 잴 수 없습니다.

## 순서 (MIN, `ENUM MIN`)

0.11.3과 바이트 단위로 같습니다(`test_usbh enum`이 확인). 디바운스 200 ms → 리셋 50 ms, 회복 20 ms → 장치 8바이트 → `SET_ADDRESS 1`(회복 5 ms) → 장치 18 → 구성 9 → 구성 전체 → `SET_CONFIGURATION` → 인터페이스마다 `SET_IDLE 0`, 부트 인터페이스면 `SET_PROTOCOL(report)`, 리포트 디스크립터(wDescriptorLength) → (필요하면 `SET_PROTOCOL(boot)`). 요청은 간격 없이 바로 이어 보냅니다. 문자열, BOS, LED는 없습니다.

## 아직 Windows와 다른 점 (알고 남긴 것)

- **MS OS 디스크립터가 유효할 때**: Windows는 0xEE가 "MSFT100"이면 벤더 요청으로 확장 구성 디스크립터와 Container ID를 읽습니다[1]. 이 펌웨어는 읽지 않습니다(마우스·키보드는 대부분 0xEE에서 STALL).
- **Device qualifier**: [1]에 따르면 Windows는 "USB 1.1 허브에 연결된 FS 장치이고 bcdUSB ≥ 0x0200"일 때만 묻습니다. 보드의 포트는 HS 루트 포트라 Windows도 묻지 않을 상황이므로 보내지 않습니다. xHCI 시대의 Windows 10/11이 다르게 한다면 분석기 캡처로 확인 뒤 추가합니다.
- **iManufacturer**: [1]의 순서에 없어서 읽지 않습니다. 0.11.9의 DUT 정보(`DUTINFO`, `devinfo.h`)도 그래서 제조사 문자열이 없고, 이미 읽은 디스크립터의 복사본만 보냅니다(요청을 늘리지 않음, `test_usbh devinfo`).
- **0xEE 기억**: Windows는 레지스트리에 영구히 기억합니다. 보드는 부팅 뒤 RAM에만(최대 8개) 기억하고 `ENUM`이 지웁니다. 처음 보는 PC에 꽂은 것과 같습니다.
- **잠금 LED 값**: PC의 실제 NumLock 상태를 알 수 없어 `ENUM WIN <leds>`로 정합니다(기본 0 = 모두 꺼짐). Num/Caps/Scroll 비트만 정하고 나머지 비트는 0입니다.
- **전원 관리**: Windows의 selective suspend, `SET_FEATURE(DEVICE_REMOTE_WAKEUP)`는 하지 않습니다(측정 중 서스펜드는 측정을 망침).
- **시간 값**: 13번(드라이버 적재), 요청 간격, 리셋 길이는 공개된 수치가 없거나 컨트롤러가 정합니다. 위 값은 자리값입니다.
- **허브**: Windows PC에서는 DUT 앞에 루트 허브(xHCI)나 외부 허브가 있을 수 있습니다. 보드는 직결만 지원합니다([hardware/README.md 4.3.1](../../hardware/README.md#431-열거-범위)).

## 실보드에서 확인할 것 (분석기 비교)

**Windows의 Wireshark/USBPcap으로는 비교할 수 없습니다.** 허브 드라이버의 열거 트래픽(위 1–12번)은 Windows의 필터 드라이버에 보이지 않습니다[5]("Windows Wireshark only sees that class driver traffic and nothing from core USB subsystem"). 하드웨어 USB 분석기(예: Total Phase Beagle USB 480, Ellisys, LeCroy)를 DUT와 호스트 사이에 넣어야 합니다.

1. 같은 DUT(8 kHz HS 마우스, 1 kHz FS 마우스, FS 키보드, LS 장치 하나씩)를 Windows 11 PC(xHCI, 루트 포트 직결)에 처음 꽂을 때와 보드(`ENUM WIN`)에 꽂을 때를 분석기로 캡처합니다. 장치를 처음 보는 Windows에서 0xEE를 보려면 `HKLM\SYSTEM\CurrentControlSet\Control\UsbFlags`에서 그 VID/PID/rev 키를 지우거나 처음 쓰는 PC를 씁니다.
2. SETUP 패킷 순서와 8바이트 값(bmRequestType, bRequest, wValue, wIndex, wLength)을 표로 비교합니다. 특히 16번(리포트 디스크립터 wLength), 9–12번 문자열 wLength, 18번 LED(값, 경로, 시점), 리셋 횟수.
3. 시간을 비교합니다. 연결→첫 리셋, 리셋 길이(SE0), 리셋→첫 SETUP, 요청 사이 간격의 분포, 허브 단계 끝→`SET_CONFIGURATION`, 인터페이스 사이 간격. 차이가 크면 `src/usbh.c`의 `WIN_GAP_US_*`, `WIN_DRV_US_*`와 디바운스/회복 값을 고칩니다.
4. SOF와 첫 폴링을 비교합니다. Windows는 `SET_CONFIGURATION` 뒤 첫 인터럽트 IN을 언제 내는지, 보드는 언제 내는지.
5. 결과(값과 캡처 파일 이름)를 이 문서의 표에 "캡처 확인"으로 적고, 다른 값은 고칩니다.

## 호스트 테스트 (`make -C firmware/h743/test`, `./test_usbh enum`)

시뮬레이션 장치가 모든 SETUP 패킷, 포트 리셋, 인터럽트 OUT을 순서대로 기록하고, 기대 순서와 문자열로 비교합니다.

- WIN, FS 부트 마우스(bcdUSB 2.10, iProduct, iSerial, EP0 8바이트): 위 표의 전체 순서, 두 번째 리셋, EP0 MPS가 첫 읽기 값으로 바뀜, SETUP 사이 ≥ 1 ms, 첫 SETUP ≥ 150 ms, `SET_PROTOCOL` 없음, `DUTENUM` 값.
- 같은 VID/PID/bcdDevice를 다시 꽂으면 0xEE를 묻지 않음.
- WIN, HS(bcdUSB 2.00, 문자열 없음): 리셋 한 번, BOS 없음. LS bcdUSB 1.10: 0xEE 없음, 리셋 두 번.
- MIN: 0.11.3과 같은 순서(바이트 단위), 간격 없음.
- 키보드: `SET_REPORT(Output)` 값과 리포트 ID(ID 없는 부트 키보드, ID 2의 LED 리포트), 인터럽트 OUT 엔드포인트가 있으면 그쪽으로. MIN은 LED를 보내지 않음.
- 인터럽트 OUT LED: 바로 ACK하면 OUT → RUN ≤ 1 ms(0.11.4 초안은 300.1 ms), NAK 한 번 뒤 1 ms(FS bInterval 1) 뒤에 다시 보내고 ACK, 계속 NAK면 약 300번 다시 보내고 300 ms에 포기한 뒤 구성됨.
- 벤더 바이트가 잠금 비트 앞에 있는 복합 키보드(ID 2, Kana와 패딩 뒤따름): 페이로드 `02 00 07`. 끝 항목이 잘린 리포트 디스크립터, 그리고 항목 경계에서 짧게 끝난 전송(위 키보드의 60바이트 중 49바이트, 잠금 Output 항목 바로 뒤): LED 리포트 없음(SET_REPORT, 인터럽트 OUT 둘 다), 키는 폴링.
- 디바운스 중 `ENUM WIN 4`: 열거 중인 키보드에는 연결 때의 LED 값이 감.
- 장치 64바이트 읽기가 8바이트 뒤 오류: 재시도 없이 두 번째 리셋, EP0 MPS는 접두 값. 64/255바이트를 STALL하는 장치: 재시도에서 8 → 18, 9 → wTotalLength로 구성됨(64와 255는 한 번씩만).
- 50바이트 리포트 디스크립터보다 긴 요청을 STALL하는 비부트 마우스: MIN은 0x32 한 번, WIN은 0x72 다음 0x32 한 번으로 둘 다 구성됨.
- 구성 디스크립터 > 255바이트: 255 다음 wTotalLength.
- STALL 허용: 선택 요청이 모두 STALL해도(인터럽트 OUT LED 포함) 구성되고 모든 인터페이스를 폴링함. BOS 전체만 STALL. 0xEE 무응답(DATA 단계 1000 ms 시간 초과). 유효한 MSFT100 응답(벤더 요청 없음). 쓸 수 없는 리포트 디스크립터의 부트 마우스는 WIN에서도 `SET_PROTOCOL(boot)`로 넘어감.
- 기존 그룹(타임스탬프, high-bandwidth, 처리량 등)은 기본값 WIN으로 그대로 통과합니다.

`test_hidparse`는 LED Output 리포트(ID 없음, ID 2, 4바이트 usage로 지정한 LED 페이지), 잠금 비트 위치(벤더 바이트 뒤, 패딩 뒤 Caps만, 다른 ID의 잠금 usage 무시), 지원하지 않는 배치(Array, 2비트, 다른 표시등만), 잘린 끝 항목, Report Size × Count 32비트 넘침, 인터럽트 OUT 엔드포인트 해석을 봅니다.

## 출처

1. Microsoft USB Blog, "How does USB stack enumerate a device?" (Windows 7 hub 드라이버, 2009, 2018 갱신). https://techcommunity.microsoft.com/blog/microsoftusbblog/how-does-usb-stack-enumerate-a-device/270685
2. Microsoft USB Blog, "USB 2.1, 2.0, 1.1 device enumeration changes in Windows 8" (Martin Borve). https://techcommunity.microsoft.com/blog/microsoftusbblog/usb-2-1-2-0-1-1-device-enumeration-changes-in-windows-8/270775
3. Microsoft Learn, "Microsoft OS Descriptors for USB Devices". https://learn.microsoft.com/en-us/windows-hardware/drivers/usbcon/microsoft-defined-usb-descriptors
4. Microsoft Learn, "USB device-specific registry settings" (`osvc`). https://learn.microsoft.com/en-us/windows-hardware/drivers/usbcon/usb-device-specific-registry-settings
5. linux-usb 메일링 리스트, "USB: Request for guidance investigating configuration descriptor enumeration failure" (2026-05-29 – 06-18; Alan Stern: Windows 11 버스 분석기에서 첫 구성 요청 255바이트; Michal Pecio: Windows 10 22H2 QEMU 버스 캡처에서 장치 64 → 정식 길이, 구성 255, Windows Wireshark는 열거를 보지 못함). https://ratatoskr.run/linux-usb/2026/05/17063238/t
6. Linux `drivers/usb/core/hub.c`, `hub_port_init()` 주석: "we will start by issuing a 64-byte GET_DESCRIPTOR request. This is what Windows does". https://github.com/torvalds/linux/blob/master/drivers/usb/core/hub.c
7. USB 2.0 Specification, 7.1.7.3(연결 디바운스 100 ms), 7.1.7.5(리셋 TDRSTR 50 ms, 회복 TRSTRCY 10 ms), 9.2.6.3(SET_ADDRESS 2 ms), 9.6.1–9.6.2(장치, BOS/qualifier 디스크립터). https://www.usb.org/document-library/usb-20-specification
8. USB HID 1.11, 7.2.4 Set_Idle, 7.2.6 Set_Protocol("all devices default to report protocol"), 부록 B.1 부트 키보드 LED. https://www.usb.org/sites/default/files/hid1_11.pdf
9. Linux 커밋 "Make hid-core issue a SET_IDLE request before GET_REPORT, like Windows". https://nv-tegra.nvidia.com/r/plugins/gitiles/linux-2.6/+/854561b019285acf6e98ca9288fef0d034476fec%5E%21/drivers/usb
