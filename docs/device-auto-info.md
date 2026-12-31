# 측정 중 DUT 정보 자동 수집 (조사, 2027-01-01)

오너 제안: 측정하는 마우스·키보드의 이름·데이터·소프트웨어(펌웨어) 정보를 측정하면서 자동으로 모으자. 참고로 받은 것: [OpenMouse](https://github.com/OpenMouse-Project/openmouse).

**결론 먼저.**

1. **OpenMouse는 쓰지 않습니다(코드·데이터 모두).** 기기 DB가 아니라 브라우저(WebHID) 설정 도구이고 라이선스가 AGPL-3.0입니다. 웹(MIT)에는 넣을 수 없고, 펌웨어(GPL-3.0-only)에는 법적으로는 결합할 수 있지만 WebHID 코드라 보드에서 쓸 수 없습니다. 이 문서는 링크와 개념만 적습니다.
2. **1단계(이 PR, 펌웨어 0.11.9)**: 보드가 **열거 때 이미 읽은 표준 디스크립터만** 페이지로 보냅니다(`DUTINFO`). 기기에 보내는 요청은 하나도 늘지 않습니다. 페이지가 제품명(iProduct), VID:PID, bcdDevice(펌웨어 버전 추정), 선언 폴링, USB 속도를 채우고 사용자가 고칠 수 있습니다. 제조사 문자열은 Windows처럼 읽지 않아 직접 입력합니다.
3. **벤더 설정(DPI, LOD, 디바운스, 모션 싱크 등) 읽기는 하지 않습니다.** "읽기"도 USB에서는 벤더 명령을 **보내는** 일이라 기기가 알아챌 수 있고(치팅 방지 원칙과 충돌), 프로토콜이 기기마다 다르며 공개 문서가 거의 없습니다. 지금은 기기 설정 칸에 사람이 적고, 나중에 한다면 아래 5절의 조건(측정 전 1회, 옵트인, 공개 프로토콜, 허용 목록)으로만 합니다.

## 1. OpenMouse가 무엇인가

| 항목 | 내용 (2027-01-01, `main`) |
|---|---|
| 정체 | 게이밍 마우스·키보드용 **브라우저 설정 도구**(control panel). WebHID로 기기에 붙어 DPI, 폴링레이트, 센서 설정, 버튼 매핑, 프로필, 조명을 읽고 바꿉니다. 데스크톱 앱(GPUI)과 백그라운드 서비스(OpenMouse-Bridge, 게임별 프로필 전환)도 있습니다. |
| 구성 | `openmouse`(UI, TypeScript/Preact), `mouse-protocol`(`@openmouse/protocol`: 브랜드별 패킷 형식·명령 상수·체크섬·인코더/디코더·기기 카탈로그·WebHID 드라이버), `keyboard-protocol`, `Desktop`, `OpenMouse-Bridge` |
| 범위 | Razer, Logitech, SteelSeries, Pulsar, Lamzu/CompX, VAXEE, Finalmouse, Endgame Gear, Glorious, Ninjutso, WLMouse 등 50개 넘는 브랜드의 **역공학한 벤더 HID 프로토콜**. README가 스스로 "프로토콜을 구현했다는 것이 그 브랜드의 모든 마우스가 된다는 뜻은 아니다", 카탈로그의 `verified`만 실기 검증이라고 적습니다. |
| 기기 DB인가 | 아닙니다. VID/PID → 드라이버 선택용 카탈로그가 프로토콜 코드 안에 있을 뿐, 독립된 공개 기기 DB가 아닙니다. 캡처 파일(`mouse-protocol/captures/`)은 기기별 USB 트래픽 기록입니다. |
| 라이선스 | `openmouse`, `mouse-protocol`, `keyboard-protocol`, `Desktop`: **AGPL-3.0**(`openmouse/package.json`: `AGPL-3.0-or-later`). `OpenMouse-Bridge`: GitHub에 라이선스 표시 없음(= 모든 권리 보유로 취급). |
| 쓰기 원칙 | `mouse-protocol/CONTRIBUTING.md`: 쓰기 명령은 가능하면 읽기 전용 탐색부터, 모르는 바이트 보존, 쓴 뒤 다시 읽어 확인, 펌웨어·보정 데이터를 바꿀 수 있는 추측성 명령 금지. 즉 그들도 **설정 변경이 기본 동작**이고 위험을 인정합니다. |

### 1.1 우리 라이선스와의 관계

- **웹(`web/`, MIT)**: AGPL 코드를 복사하거나 번들하면 결합물 전체를 AGPL로 배포해야 합니다(네트워크로 제공하면 소스 제공 의무까지). MIT로 둘 수 없으므로 **코드·카탈로그·캡처 데이터 모두 가져오지 않습니다.**
- **펌웨어(`firmware/`, GPL-3.0-only)**: GPL-3.0 13절과 AGPL-3.0 13절은 서로 결합을 허용합니다(결합물에서 AGPL 부분은 AGPL 조건 유지). 법적으로는 가능하지만, OpenMouse 코드는 브라우저 WebHID용 TypeScript라 STM32 USB 호스트 펌웨어에 그대로 쓸 수 없고, 쓰려면 다시 짜야 합니다. 다시 짤 때 그들 코드를 옮겨 적으면 여전히 파생물이 되므로 **참고하지 않습니다.**
- **사실 정보**(예: "어떤 브랜드는 벤더 정의 HID 컬렉션으로 설정한다")는 저작권 대상이 아니라 이 문서처럼 개념으로 적는 것은 문제가 없습니다. 패킷 표·카탈로그·캡처를 옮기는 것은 하지 않습니다.
- 참고로 다른 오픈소스 구현의 라이선스: libratbag(MIT, Logitech HID++ 1.0/2.0, SteelSeries, Roccat, SinoWealth 등 리눅스 드라이버), Solaar(GPL-2.0, Logitech HID++), OpenRazer(GPL-2.0 계열, Razer 커널 드라이버). 2단계를 한다면 libratbag(MIT)이 우리 웹과 라이선스가 맞는 유일한 참고 구현입니다(저작권 표시 유지 조건).

### 1.2 우리에게 쓸 수 있는 것과 없는 것

| | 쓸 수 있음 | 쓸 수 없음 |
|---|---|---|
| OpenMouse | 리뷰어가 **PC에서** 기기 설정을 확인·맞추는 별도 도구로 쓰기(우리 페이지와 무관, 측정 전에 PC에 꽂아 설정을 보고 기기 설정 칸에 적은 뒤 보드로 옮김). 개념: "벤더 설정은 벤더 정의 HID 컬렉션의 피처/출력 리포트로 오간다", "같은 브랜드도 기종마다 다르다". | 코드, 기기 카탈로그(VID/PID → 모델명), 패킷 정의, 캡처 데이터(AGPL). 보드에서 WebHID 드라이버 실행(보드는 USB 호스트이고 PC는 DUT를 보지 못함). |

## 2. 보드가 USB 호스트로 이미 볼 수 있는 정보

보드는 DUT의 USB 호스트입니다(`firmware/h743/ENUMERATION.md`). 기본 열거(`ENUM WIN`)는 Windows 10/11의 순서를 따르며 아래 요청을 이미 보냅니다: 장치 디스크립터(64 → 18바이트), 구성 디스크립터(255 → 전체), MS OS 0xEE, **iSerialNumber**, 언어 ID, BOS(bcdUSB > 2.00), **iProduct**, `SET_CONFIGURATION`, 인터페이스마다 `SET_IDLE`, **HID 리포트 디스크립터**, 키보드 LED 리포트.

| 정보 | 어디서 | 1단계 수집 | 비고 |
|---|---|---|---|
| VID / PID | 장치 디스크립터 | 예 | 이미 `DUT;state=configured`에 있었음 |
| 제품 문자열 | iProduct 문자열 디스크립터(langid 0x0409) | 예 | Windows도 읽음. UTF-16LE 그대로 보내고 페이지가 디코드 |
| 시리얼 문자열 | iSerialNumber | **있음/없음만** (0.11.10) | 개체 식별 정보라 보드가 값을 보내지 않음(`serial=present\|none`, 보드도 값은 저장하지 않고 길이와 해시만 둠). 0.11.9가 보낸 16진 값은 페이지가 파싱 단계에서 버려 화면·로그·CSV·JSON 어디에도 남지 않음. 제품 문자열이 시리얼과 같으면(같은 인덱스 또는 같은 글자) 제품명도 버림 |
| 제조사 문자열 | iManufacturer | **아니오** | Windows 허브 드라이버가 읽지 않는 요청([ENUMERATION.md](../firmware/h743/ENUMERATION.md) "아직 Windows와 다른 점"). 읽으면 PC와 다른 호스트라는 신호가 생김. 인덱스 유무만 보냄. 사람이 입력 |
| bcdDevice | 장치 디스크립터 | 예 | 제조사가 정하는 "릴리스 번호". 펌웨어 버전을 반영하는 기기가 많지만 규칙은 없음(BCD가 아닌 값도 흔함): **추정**으로 표시, 원값(4자리 16진수)과 BCD 해석을 함께 |
| bcdUSB, 클래스, EP0 크기, bMaxPower, bmAttributes | 장치·구성 디스크립터 | 예(원문 + DUTDESC) | |
| 인터페이스·엔드포인트·bInterval | 구성 디스크립터 | 예 | 선언 폴링 = FS/LS `1000/bInterval` Hz(2의 거듭제곱으로 내림), HS `8000/2^(bInterval−1)` × 고대역 배수. 이미 `DUTIF`에 있었고 페이지가 선언 폴링 칸에 채움 |
| HID 리포트 디스크립터 원문 | `GET_DESCRIPTOR(Report)` | 예(원문, 인터페이스당 최대 1024바이트) | 페이지가 요약: 응용 컬렉션(mouse/keyboard/consumer…), 버튼 수, X/Y 비트수, 휠, 키, 리포트 ID 수, **벤더 정의 컬렉션(Usage Page 0xFF00–0xFFFF) 유무** |
| USB 속도 | 포트 상태(HPRT) | 예 | Low / Full / High |
| 무선 동글 여부 | 없음(표준 필드 아님) | 추정만 | 제품 문자열의 Receiver / Dongle / Wireless / 2.4G / LIGHTSPEED / HYPERSPEED 등. 맞으면 ‘무선 기기’ 체크를 켬(사용자가 이미 만졌으면 그대로). VID:PID 표가 없어 문자열이 없는 동글은 모름 |

**VID:PID → 제품명/제조사 표는 넣지 않았습니다.** 찾아본 공개 목록: linux-usb.org `usb.ids`는 파일에 라이선스 표시가 없고(2026-12-25판 머리말 확인), USB-IF의 VID 목록은 공개 라이선스가 아닙니다. OpenMouse 카탈로그는 AGPL입니다. 라이선스가 분명한 자료가 없으므로 **디스크립터 문자열만** 씁니다.

### 2.1 1단계 구현 (이 PR)

- **펌웨어 0.11.9** (`src/devinfo.c`, `include/devinfo.h`, `src/usbh.c`):
  - `usbh.c`가 열거 중 받은 장치·구성·리포트 디스크립터와 제품/시리얼 문자열, 언어 ID를 `struct usbh_desc`에 **복사만** 합니다. 요청 순서는 바이트 단위로 그대로입니다(`test_usbh devinfo`가 0.11.8과 같은 SETUP 순서와 iManufacturer 요청이 없음을 확인).
  - DUT가 구성되면 한 번, 그리고 `DUTINFO` 명령으로 다시 보냅니다. 한 메인 루프에 한 줄, **CDC가 비어 있고 측정(런), POLLRATE, MCAP이 없을 때만** 보냅니다. 측정이 시작되면 남은 줄은 끝날 때까지 기다립니다. 측정 중 `DUTINFO`는 `ERR;cmd=DUTINFO;reason=busy`.
  - 줄 형식: `DUTDESC;vid=;pid=;bcd_usb=;bcd_dev=;…;speed=;…;product=<UTF-16LE hex>;serial=<present|none>`(0.11.10; 0.11.9는 시리얼 16진 값), `DUTRAW;kind=dev|cfg|rdesc;…;off=;hex=`(128바이트씩), `DUTINFO;state=done;lines=<n>`(빠진 줄 확인용).
  - 상한(0.11.10, 페이지와 같음): 줄 1024자, 문자열 126바이트, `bInterfaceNumber` 0–31, 인터페이스 8개, 디스크립터당 1024바이트, 세트 10240바이트·128줄. 펌웨어는 이 안에서만 보내고(`devinfo.h`의 정적 검사), 페이지(`lib/devinfo.js` `LIMITS`)는 저장 전에 검사해 넘는 줄은 버리고 ‘불완전(상한 초과)’으로 표시합니다. 조립한 바이트 수가 `len=`과 다르거나 리포트 디스크립터가 항목(긴 항목 0xFE 포함) 중간에서 끝나면 ‘불완전(길이 불일치)’.
  - 검사 순서(PR #44 리뷰): `DUTDESC`/`DUTRAW`/`DUTINFO` 줄은 **받은 원문 길이**를 어떤 가림·파싱보다 먼저 봅니다(`BenchProtocol.parseLine`). 1024자를 넘으면 줄을 통째로 버리고 ‘상한 초과’. **같은 키가 두 번 나오면 첫 값도 끝 값도 쓰지 않고 줄 전체를 거부**하며(키는 소문자 이름만), ‘불완전(형식 오류)’로 표시합니다. 값은 쓰기 전에 엄격히 검사합니다: `len`·`off`·`total`·`adv`·`if`·`lines`는 숫자만(앞자리 0·부호·공백·지수·16진 거부), `len` ≤ 1024(장치 디스크립터는 정확히 18), `off` < 1024, `if` 0–31, `total`·`adv` ≤ 65535. `DUTDESC` 값은 필드별 규칙(16진 4자리, 0–255/0–65535 십진, 속도 이름)에 맞지 않으면 버립니다. 잘못된 `len`은 ‘길이 불일치’, 그 밖의 값은 ‘형식 오류’.
  - **DUT 문자열 규칙(0.11.11, itlubs-web #76)**: 제품명과 시리얼을 하나의 규칙으로 비교합니다. UTF-16 디코드 → 제어 문자·NUL(U+0000–001F, U+007F–009F) 제거 → 앞뒤 공백 제거 → 안쪽 연속 공백을 하나로 → ASCII 대소문자 무시. 같거나, 시리얼이 4자 이상이고 제품명이 그것을 포함하면 제품명을 보내지 않습니다(`product=none`, 정규화 뒤 빈 시리얼은 아무것도 가리지 않음). 펌웨어는 열거 중 시리얼을 버리기 전에 판정하고(`src/strnorm.c`, 시리얼은 문자열 요청이 끝나면 지우는 임시 버퍼에만), 페이지는 같은 규칙(`lib/devinfo.js` `productIsSerial`)을 0.11.9 입력에 적용하며 제품 표시·내보내기 값은 정규화 결과만 씁니다. 두 쪽이 같은 표 `firmware/h743/test/vectors/dut-strings.tsv`(웹 쪽 `test/vectors/`에 같은 사본, 다르면 테스트 실패)로 검사합니다.
  - `DUTINFO;state=done` 뒤의 `DUTRAW`는 다음 `DUTDESC`까지 무시합니다(원문·완전성 불변).
  - 페이지 로그에는 `DUTDESC`/`DUTRAW`/`DUTINFO` 원문을 쓰지 않고 `(기기 정보 수신: n줄)` 요약만 씁니다. 다른 줄의 `serial=` 값도 가립니다.
- **웹** (`lib/devinfo.js`, `app.js`, `index.html`): ‘기기 정보’ 칸(제조사, 제품명, VID:PID, 펌웨어 bcdDevice, 선언 폴링, USB 속도)을 자동으로 채우고(배경색), 사용자가 고친 칸은 같은 기기(VID:PID)인 동안 덮어쓰지 않습니다. 페이지가 DUT가 이미 꽂힌 보드에 연결하면 `DUTINFO`를 보내 받습니다. CSV 메타데이터 `dut_manufacturer … dut_interfaces`(값과 출처 auto/user), JSON `dutInfo`(+ 디스크립터 원문). 측정 기기 이름(필수)은 자동으로 채우지 않습니다.
- 사이트 DB 쓰기는 꺼져 있어 `buildPayload`는 바꾸지 않았고, 넣을 필드는 `tech-debt-tracker.md`에 적었습니다.

## 3. 벤더 설정(DPI, LOD, 디바운스, 모션 싱크 등)을 읽을 수 있나

**기술적으로는 일부 기기에서 가능, 1단계에서는 하지 않음.**

- 이런 설정은 표준 HID에 없습니다. 기기마다 **벤더 정의 컬렉션**(리포트 디스크립터의 Usage Page 0xFF00–0xFFFF, 1단계 요약에 표시됨)을 통해 피처 리포트(`SET_REPORT`/`GET_REPORT(Feature)`), 출력 리포트, 또는 별도 인터럽트 엔드포인트로 오갑니다.
- **"읽기"도 명령을 보내는 일입니다.** 대부분 프로토콜은 "이 값을 달라"는 명령 패킷을 `SET_REPORT`나 출력 리포트로 **보낸 뒤** 응답을 `GET_REPORT`나 입력 리포트로 받습니다(예: Logitech HID++는 짧은/긴 HID++ 리포트를 보내고 응답을 받음, Razer는 90바이트 피처 리포트 명령 후 같은 피처를 읽음). 순수한 `GET_REPORT`만으로 설정이 나오는 기기는 드뭅니다.
- **위험.** 잘못된 명령 바이트(기종 차이, 펌웨어 버전 차이)는 설정을 바꾸거나 프로필을 저장하거나 최악에는 부트로더/보정 모드로 들어갈 수 있습니다. OpenMouse의 기여 지침도 같은 위험을 적습니다. 무선 동글은 명령을 마우스로 중계하며 페어링 상태에 따라 응답이 다릅니다.
- **대상 범위.** 공개 문서가 있는 곳은 사실상 Logitech HID++ 2.0(일부 기능 명세가 공개되어 Solaar·libratbag이 구현)뿐이고, 나머지는 역공학입니다. 브랜드 × 기종 × 펌웨어 × 연결(유선/동글)마다 확인해야 합니다.

| 방법 | 가능성 | 위험 | 대상 |
|---|---|---|---|
| 표준 디스크립터만(1단계) | 모든 USB HID | 없음(새 요청 없음) | 전부 |
| 표준 `GET_REPORT(Feature)`만, 명령 없이 | 낮음(값 의미를 모름) | 낮음, 그래도 PC가 보내지 않는 요청 | 일부 |
| 공개 프로토콜의 읽기 명령(HID++ 2.0 등) | 해당 브랜드 일부 | 중간(명령 전송, 기기가 알아챌 수 있음) | Logitech 위주 |
| 역공학 프로토콜(OpenMouse 등) | 넓음 | 높음 + 라이선스 문제 | 브랜드별 |

## 4. 치팅 방지 관점: 기기가 벤치마크를 알아챌 신호

`ENUMERATION.md`의 목표는 "장치가 이 호스트를 PC와 구별할 수 없게"입니다(PR #19 분석: 열거 차이로 벤치마크 장비를 알아채고 동작을 바꿀 수 있음).

- **1단계는 새 신호를 만들지 않습니다.** 보드가 기기에 보내는 것은 0.11.8과 바이트 단위로 같습니다. 정보는 이미 받은 응답의 복사본이고, 페이지로 가는 줄은 PC 쪽 CDC(OTG_FS)라 DUT 버스(OTG_HS)에 보이지 않습니다. 줄을 보내는 시점도 측정 밖이라 측정 중 메인 루프 부하도 늘지 않습니다.
- **iManufacturer를 읽지 않는 이유**도 같습니다. 문자열 하나지만 Windows 허브 드라이버의 순서에 없는 요청이라, 펌웨어가 요청 순서를 보면 "PC가 아님"을 알 수 있습니다.
- **벤더 설정 읽기는 새 신호입니다.** PC에서도 벤더 앱(G HUB, Synapse 등)이 같은 명령을 보내므로 그 자체가 이상하지는 않지만, (a) 앱이 없는 PC와 다르고, (b) 보드가 매 측정 직전에 보내면 "측정 직전 명령"이라는 규칙성이 생기고, (c) 명령에 대한 응답 자체가 기기 상태(예: 설정 모드 진입)를 바꿀 수 있습니다.

## 5. 2단계를 한다면 (제안, 오너 결정 필요)

1. **옵트인**: 기본은 끔. 켜면 결과에 "벤더 설정 읽기 사용"을 기록.
2. **측정 전 1회, 측정과 분리**: 읽은 뒤 DUT를 재열거(뽑았다 꽂기 안내)하고 나서 측정. 측정 중에는 절대 보내지 않음(1단계와 같은 규칙).
3. **허용 목록**: VID:PID × 펌웨어(bcdDevice) × 읽기 명령의 정확한 바이트를 목록으로 두고, 목록에 없는 기기에는 보내지 않음. 쓰기 명령은 코드에 존재하지 않게.
4. **공개 프로토콜만**: Logitech HID++ 2.0의 공개 기능(장치 이름·펌웨어 버전·DPI·리포트 레이트 읽기)부터. 참고 구현은 라이선스가 맞는 libratbag(MIT)만.
5. **대안(지금 권장)**: 리뷰어가 측정 전 PC에서 벤더 앱이나 OpenMouse로 설정을 확인하고 ‘기기 설정’ 칸에 표준 형식(docs/review-standard-settings.md)으로 적기. 보드가 읽은 bcdDevice·선언 폴링과 함께 남으므로 펌웨어/폴링 불일치는 결과에서 보입니다.

## 출처

- OpenMouse: https://github.com/OpenMouse-Project/openmouse (README, AGENTS.md, package.json `license`), https://github.com/OpenMouse-Project/mouse-protocol (README, CONTRIBUTING.md), GitHub 라이선스 표시(2027-01-01 조회)
- AGPL-3.0 13절 / GPL-3.0 13절(결합 허용): https://www.gnu.org/licenses/agpl-3.0.html, https://www.gnu.org/licenses/gpl-3.0.html
- libratbag(MIT, COPYING): https://github.com/libratbag/libratbag · Solaar(GPL-2.0): https://github.com/pwr-Solaar/Solaar · OpenRazer: https://github.com/openrazer/openrazer
- usb.ids 머리말(라이선스 표시 없음, 2026-12-25판): http://www.linux-usb.org/usb.ids
- USB 2.0 9.6.1(장치 디스크립터 bcdDevice), 9.6.3(구성), 9.6.6(엔드포인트 bInterval); HID 1.11 6.2.2(리포트 디스크립터 항목), 7.2.1–7.2.2(GET/SET_REPORT)
- 열거 순서와 Windows 근거: [firmware/h743/ENUMERATION.md](../firmware/h743/ENUMERATION.md)
