# DirectShow-Libretro Core for Retroarch Windows x64

**DirectShowLibretroCore · 0.5.1**

[한국어](#한국어) · [English](#english)

## 한국어

Windows x64용 Libretro 코어입니다. 외부 DirectShow 캡처 장치의 실시간 영상과 오디오를 RetroArch에 전달합니다. 콘텐츠 파일 없이 실행하거나 `.dscap`으로 소스별 프로필을 열 수 있습니다. 코어는 XRGB8888 영상과 16비트 스테레오 PCM을 출력합니다. 출력 해상도는 코어에서, 표시 화면비·CRT 셰이더·SDR→HDR은 RetroArch에서 설정할 수 있습니다.

### 실행 환경 및 설치

- Windows 11 x64, Windows x64용 RetroArch, DirectShow에 캡처 필터를 제공하는 x64 호환 장치 드라이버가 필요합니다. Windows의 DirectShow, COM 및 WIC를 사용합니다.
- RetroArch를 종료하고 `directshow_capture_libretro.dll`을 **Settings → Directory → Cores**에 지정된 폴더에, `directshow_capture_libretro.info`를 **Core Info** 폴더에 넣습니다. 일반적인 폴더명은 `cores`와 `info`입니다.
- 장치와 영상 소스를 연결합니다. **Main Menu → Load Core → DirectShow Capture**를 선택한 다음 **Start Core**로 실행합니다.

### 사용법

```mermaid
flowchart TD
    Main["Main Menu"] --> Load["Load Core → DirectShow Capture → Start Core"]
    Main --> Profile["Load Content → .dscap → DirectShow Capture"]
    Load --> Options["Quick Menu → Core Options"]
    Profile --> Options
    Options --> Video["Video Capture"]
    Options --> Processing["Video Processing"]
    Processing --> Scan["Input Scan Mode → Deinterlacing Method"]
    Processing --> Flicker["Anti-Flicker"]
    Options --> Scaling["Output Scaling"]
    Options --> Color["Software Color"]
    Options --> Crop["Crop"]
    Options --> Audio["Audio Capture"]
    Options --> Capture["Capture Control"]
```

| 코어 메뉴 / Core menu | 한국어 | English |
| --- | --- | --- |
| **Video Capture** | **Video Device → Video Input Source → Analog Video Standard → Video Capture Format** 순으로 고릅니다. 아날로그 규격은 장치가 제공할 때 표시됩니다. 포맷은 드라이버의 입력 협상값입니다. 240p와 480i 소스가 같은 포맷으로 표시될 수 있습니다. | Select **Video Device → Video Input Source → Analog Video Standard → Video Capture Format**. The analog standard appears on devices that expose the control. The format is the negotiated capture input. The driver may report the same format for 240p and 480i sources. |
| **Video Processing** | **Input Scan Mode**에서 프로그레시브는 **Progressive**, 480i는 **Interlaced**, 두 필드에 담긴 240p는 **Field Extraction**을 선택합니다. 장치의 메타데이터를 쓰려면 **Auto**를 선택합니다. 인터레이스에서는 디인터레이싱과 **Field Order**를 조정합니다. | In **Input Scan Mode**, use **Progressive** for progressive input, **Interlaced** for 480i, or **Field Extraction** for 240p carried in paired fields. **Auto** uses device metadata. Set the deinterlacing method and **Field Order** for interlaced input. |
| **Output Scaling** | 일반 경로에서 **Output Width / Height**와 **Scaling Filter**를 설정합니다. 기본값은 두 축 모두 **Native**입니다. | Set **Output Width / Height** and **Scaling Filter** for the independent scaler. Both axes default to **Native**. |
| **Software Color** | 지원 입력에서 크로마 위치, 블랙·화이트 레벨, 채도, 색상각을 조정합니다. | Adjust chroma position, black and white levels, saturation, and hue on supported inputs. |
| **Crop** | **Top / Left / Right / Bottom**에서 양수는 잘라내고 음수는 확장합니다. Field Extraction의 Top/Bottom은 추출 후 영상의 행을 기준으로 합니다. 자동 탐색은 **Auto Crop → Scan Once**, 전체 초기화는 **Reset Crop → Reset All to 0**입니다. | Positive **Top / Left / Right / Bottom** values trim edges and negative values extend them. In Field Extraction, Top/Bottom are measured in rows of the extracted image. Use **Auto Crop → Scan Once** to detect borders and **Reset Crop → Reset All to 0** to reset. |
| **Audio Capture** | **Audio Source**에서 **Disabled**, **Integrated**, **External**을 선택합니다. 장치에 따라 **Audio Input Source**와 **Audio Capture Format**도 고를 수 있습니다. | Choose **Disabled**, **Integrated**, or **External** under **Audio Source**. **Audio Input Source** and **Audio Capture Format** are available when exposed by the device. |
| **Capture Control** | 입력 FPS는 **Capture Frame Rate**, 출력 FPS는 **Output Frame Rate**에서 조정합니다. 캡처를 다시 열려면 **Reinitialize Capture** 값을 A↔B로 변경합니다. | Set incoming timing under **Capture Frame Rate** and presentation timing under **Output Frame Rate**. Toggle **Reinitialize Capture** between A and B to reopen capture. |

#### 세부 설정 / Settings reference

| 항목 / Setting | 한국어 | English |
| --- | --- | --- |
| **Deinterlacing Method / Field Order** | Bob, Weave, Motion Adaptive, OBS YADIF 2x를 지원합니다. 움직임이 앞뒤로 흔들리면 TFF와 BFF를 비교합니다. 장치가 이미 영상을 복원하거나 변환한 경우 원래의 필드 시간 정보가 사라졌을 수 있습니다. | Available methods are Bob, Weave, Motion Adaptive, and OBS YADIF 2x. Compare TFF and BFF if motion reverses between fields. Driver reconstruction or conversion can discard the original field timing. |
| **Anti-Flicker** | 네 가지 디인터레이서와 Field Extraction에서 **Default**, **Off**, **Adaptive Anti-Flicker**, **Edge Lock** 중 하나를 선택합니다. Default는 Bob과 Field Extraction에서 Adaptive를, 다른 방식에서 Off를 사용합니다. Adaptive는 정적 영역의 떨림을 줄이고, Edge Lock은 안정된 고대비 경계를 선명하게 유지하는 데 초점을 둡니다. 프로그레시브 입력은 이 처리를 건너뜁니다. | Select **Default**, **Off**, **Adaptive Anti-Flicker**, or **Edge Lock** with any deinterlacer or with Field Extraction. Default uses Adaptive for Bob and Field Extraction and Off for the other methods. Adaptive reduces flicker in stationary areas. Edge Lock targets stable, high-contrast edges. Progressive input bypasses this processing. |
| **Output Scaling / Crop Coordinates** | 480i를 같은 너비와 필드레이트의 240p로 출력하려면 **OBS YADIF 2x → Native** 너비 → **Half Height**를 선택합니다. **Input Pixels**는 복원·필드 추출 후, 축소 전에 크롭합니다. **Scaled Pixels**는 축소 결과에서 크롭합니다. 기존 결합 모드의 설정은 OBS YADIF 2x, Half Height, 기존 필터와 Scaled Pixels로 이전됩니다. 스케일러는 Half, 높이 200/240/288/480p, Custom을 지원합니다. Custom 범위는 너비 16~1920px(16px 간격), 높이 10~1080px(10px 간격)입니다. 두 축을 지정하면 **Fit to Output**에서 Stretch, Pad, Center Crop을 선택합니다. | For 480i to 240p at the field rate and original width, select **OBS YADIF 2x → Native** width → **Half Height**. **Input Pixels** crops after reconstruction or extraction and before scaling. **Scaled Pixels** crops the scaled result. Saved combined-mode settings migrate to OBS YADIF 2x, Half Height, the existing filter, and Scaled Pixels. The scaler offers Half, height presets of 200/240/288/480p, and Custom. Custom spans 16–1920 px in 16 px steps for width and 10–1080 px in 10 px steps for height. With both axes selected, **Fit to Output** offers Stretch, Pad, and Center Crop. |
| **Scaling Filter** | Nearest Even/Odd, Box Average, Bicubic, Lanczos2, Spline36을 지원합니다. Nearest 위상은 2:1 축소에서 Even/Odd로 나뉘며 필드가 바뀌어도 고정됩니다. Box는 면적 가중을 사용하고 고급 필터는 축소율에 맞게 커널을 넓힙니다. | Filters are Nearest Even/Odd, Box Average, Bicubic, Lanczos2, and Spline36. Nearest uses distinct, fixed phases at exactly 2:1 across both fields. Box is area-weighted and the advanced filters widen their kernels for downscaling. |
| **Display Aspect Ratio / YUV Matrix / Color Range** | 코어 화면비를 사용하려면 RetroArch에서 **Core Provided**를 선택합니다. Auto에서 CVBS 화면비가 맞지 않으면 코어의 **Display Aspect Ratio**를 4:3으로 설정합니다. **YUV Color Matrix**와 **Input Color Range**는 입력의 변환 기준입니다. CRT 셰이더와 물리적 표시 모드는 RetroArch와 드라이버에서 설정합니다. | Select RetroArch’s **Core Provided** aspect ratio to apply the core’s ratio. Set **Display Aspect Ratio** to 4:3 if Auto is incorrect for a CVBS source. **YUV Color Matrix** and **Input Color Range** describe the input conversion. RetroArch and the driver control CRT shaders and physical display modes. |
| **Crop / Auto Crop** | 각 변은 5px 단위 값에 **Fine**의 −2~+2px를 더해 −300~+300px까지 1px 단위로 설정합니다. 캡처 영역 밖은 검은색입니다. 위치만 옮기려면 마주 보는 두 변에 같은 크기의 반대 부호를 넣습니다. **Scan Once**는 최대 4초간 테두리를 탐색하며 수동 보정은 확정 영역 위에 적용합니다. **Save Result / Restore Saved Result**는 같은 프로필·장치·입력·포맷·크롭 전 영상 구성에서 결과를 재사용합니다. 저장본은 RetroArch **System**의 `directshow-crop-v1`에 두며 **Clear Result**와 **Reset All to 0**은 활성 감지 결과를 지웁니다. | Combine each 5 px step with **Fine** (−2 to +2 px) for 1 px adjustment over −300 to +300 px. Areas outside capture are black. Equal and opposite values on opposing edges shift the viewport without changing its extent. **Scan Once** searches for borders for up to four seconds. Manual crop applies to the locked viewport. **Save Result / Restore Saved Result** reuse a viewport for the matching profile, device, input, format, and pre-crop video configuration. Saved results live in `directshow-crop-v1` under RetroArch’s **System** directory. **Clear Result** and **Reset All to 0** clear the active detected result. |
| **Software Color** | YUY2/UYVY의 **Horizontal Chroma Offset**은 ±8px 범위에서 0.5px 단위이며 양수는 색을 오른쪽으로 옮깁니다. 블랙·화이트 레벨, 채도, 색상각은 YUY2/UYVY/NV12에서 RGB 변환 전에 조정합니다. | **Horizontal Chroma Offset** shifts YUY2/UYVY chroma by up to ±8 px in half-pixel steps. Positive shifts color right. Black and white levels, saturation, and hue are applied to YUY2/UYVY/NV12 before RGB conversion. |
| **Capture Frame Rate / Output Frame Rate** | 입력은 **Negotiated FPS**가 기본입니다. **Measured FPS**는 타임스탬프와 도착률이 약 20초 이상 일치하거나, PTS를 사용할 수 없을 때 도착률이 약 40초 이상 안정되면 세션당 한 번 적용합니다. **Manual Override**는 들어오는 샘플의 FPS를 지정합니다. 출력은 **Follow Processed Input**이 기본이며 이때 Balanced, Low Latency, Smooth 페이싱을 선택합니다. 별도 출력 FPS를 지정하면 프레임을 선택·반복하면서 **Frame Sync Buffer**를 Minimum 또는 One Output Period로 설정할 수 있습니다. | Input defaults to **Negotiated FPS**. **Measured FPS** applies once per capture session when timestamp and arrival rates agree after about 20 seconds, or when the arrival-only estimate remains stable for about 40 seconds if PTS is unusable. **Manual Override** sets the incoming sample rate. Output defaults to **Follow Processed Input**, with Balanced, Low Latency, or Smooth pacing. A separate output rate selects and repeats frames and enables **Frame Sync Buffer** with Minimum or One Output Period. |
| **Audio Buffer Target / A/V Sync Offset** | 목표는 20·30·50·100ms, 기본은 30ms입니다. 시작할 때 목표와 한 번의 PCM 콜백 분량이 필요합니다. 양수 오프셋은 오디오, 음수는 영상을 지연시킵니다. Integrated가 맞는 오디오를 찾지 못하면 **Audio Device**에서 캡처 장치의 별도 USB 오디오를 고릅니다. | Buffer targets are 20, 30, 50, and 100 ms, with 30 ms as the default. Startup needs the target plus one PCM callback’s worth of samples. Positive offset delays audio and negative offset delays video. If Integrated cannot identify the audio endpoint, select the capture device’s separate USB audio under **Audio Device**. |
| **Capture Diagnostics** | RetroArch의 **Logging Verbosity**와 **Log to File**을 함께 켭니다. 5초마다 구간별 평균·P50/P95/P99, 필드 간격, 드롭·반복, PCM 깊이를 기록합니다. `total`은 DirectShow 수신부터 RetroArch 영상 콜백 직전까지이며 `sync_drops`, `sync_repeats`, `sync_missed`는 각각 선택에서 빠진 프레임, 반복 슬롯, 호출 사이에 지나간 슬롯입니다. | Enable RetroArch’s **Logging Verbosity** and **Log to File** as well. The core logs per-stage mean and P50/P95/P99, field cadence, drops and repeats, and PCM depth every five seconds. `total` spans DirectShow sample arrival to immediately before the RetroArch video callback. `sync_drops`, `sync_repeats`, and `sync_missed` count superseded frames, repeated slots, and slots elapsed between frontend calls. |
| **Capture Options Page** | 장치·입력·포맷 목록이 한 페이지에 들어가지 않으면 페이지를 바꿉니다. | Change pages when device, input, or format lists exceed a single page. |
| **.dscap 프로필 / Profiles** | 소스마다 이름이 다른 UTF-8 `.dscap`을 만들고 첫 줄에 `DSCAP 1`을 씁니다. 파일을 연 뒤 **Manage Core Options → Save Game Options**, **Overrides → Save Game Overrides**, **Shaders → Save Preset → Save Game Preset**을 사용할 수 있습니다. 플레이리스트에는 파일 경로와 **DirectShow Capture**를 지정합니다. 기존 `.opt`를 새 환경에 가져오면 장치·포맷을 한 번 열고 선택값을 확인합니다. | Create a uniquely named UTF-8 `.dscap` file for each source and put `DSCAP 1` on the first line. Then use **Manage Core Options → Save Game Options**, **Overrides → Save Game Overrides**, or **Shaders → Save Preset → Save Game Preset**. Playlist entries use the file path and **DirectShow Capture**. When importing `.opt` files into a new setup, open the device and format once and verify the saved choices. |

캡처를 기다리는 동안 코어는 검은 영상과 활성 오디오의 무음을 출력합니다. 캡처 장치가 스스로 검정이나 정지 화면을 계속 보내면 실제 신호 단절을 판별하기 어려울 수 있습니다.

While waiting for capture, the core outputs black video and silence if audio is enabled. If the device keeps sending black or frozen frames, the core may be unable to distinguish signal loss.

문제를 보고할 때는 장치 모델, 소스 규격, 실제 협상 포맷, 코어 옵션과 관련 DirectShow 로그를 기록합니다. GitHub Issues에 첨부하기 전에 개인 경로와 장치 식별자를 확인합니다.

When reporting a problem, include the device model, source signal, negotiated format, core options, and relevant DirectShow log lines. Check for private paths and device identifiers before attaching logs to a GitHub issue.

### 소스 빌드

Visual Studio Build Tools 2022의 **Desktop development with C++**, **MSVC v142 x64/x86 빌드 도구 14.29.30133**, **Windows SDK 10.0.26100.0**이 필요합니다. 프로젝트는 C++17과 정적 CRT(`/MT`)를 사용합니다. 외부 패키지 설치 없이 포함된 Libretro 헤더로 빌드합니다.

x64 Native Tools Command Prompt에서 이 디렉터리로 이동해 실행합니다.

```bat
msbuild DirectShowCapture.vcxproj /p:Configuration=Release /p:Platform=x64
msbuild DirectShowCapture.vcxproj /p:Configuration=Release /p:Platform=x64 /p:ProcessingTest=true
build\processing-test.exe
```

첫 명령은 `build/cores/directshow_capture_libretro.dll`과 `build/info/directshow_capture_libretro.info`를 생성합니다. 뒤의 두 명령은 캡처 장치 없이 영상 처리, 크롭, 필드 우선 출력 및 PCM 회귀 검사를 수행합니다.

### 알려진 제한

- 장치가 광고하고 실제로 전달하는 DirectShow 포맷이 지원 범위를 결정합니다. YUY2, UYVY, NV12, RGB24, RGB32와 WIC 기반 MJPEG 경로가 있으며, 해당 장치와 해상도에서의 호환성은 별도 검증이 필요합니다. 다중화 A/V 스트림과 네이티브 HDR/10비트 캡처는 지원 범위 밖입니다.
- 주사 모드 자동 선택은 드라이버 메타데이터에 의존합니다. 드라이버가 이미 재구성한 프레임에서는 원래 필드를 완전히 복원할 수 없습니다. OBS YADIF 2x는 CPU 이식이며 OBS의 색 처리 및 출력과 픽셀 단위 일치를 보장하지 않습니다.
- 음수 크롭은 장치가 전달한 프레임 내부 픽셀만 드러낼 수 있으며, 그 밖은 검은색으로 채웁니다. 어두운 장면, 의도적인 레터박스, 움직이는 경계에서는 자동 크롭 실패 또는 오검출이 가능합니다.
- 60fps에서 명목상 프레임 간격은 16.67ms이며, 실제 표시 간격과 레이턴시는 처리·페이싱에 따라 달라집니다. 자동 크롭이 테두리를 탐색하는 동안에는 두 필드의 출력을 함께 검사합니다. 전체 입력→화면 지연에는 장치·드라이버·RetroArch·디스플레이도 관여합니다.
- 장치 핫플러그 자동 복구는 지원하지 않습니다. 유효 샘플이 멈추면 타임아웃으로 처리할 수 있지만 장치가 검은 화면이나 마지막 프레임을 계속 보내면 실제 신호 손실을 구분하지 못할 수 있습니다. 장치가 사라지면 다시 연결한 뒤 수동으로 재초기화합니다.

### 검증 범위

기록된 실기 검증은 Windows 11 x64 개발 PC 한 대, EZCAP 158의 CVBS 입력과 RetroArch Nightly에서 수행했습니다. 0.5.1은 Nightly 1.22.2 (`25c2945`), D3D11, DirectShow 640×480 @ 30 fps YUY2에서 영상 출력과 기존 옵션 이전을 확인했습니다. 실기 오디오는 비활성화했습니다. RetroArch Stable, 다른 OS·PC·장치·드라이버 조합 및 주관적 화질은 이 버전에서 미검증입니다. [검증 환경과 시험 기록](TESTING.md)

### 코어 내부 레이턴시

아래는 0.3.0 배포 문서에 수록한 대표 계측값입니다. 표의 `YADIF 2x + Downscale`은 계측 당시 메뉴명입니다. 단위는 ms입니다. 코어 전체 시간은 DirectShow 샘플 수신부터 RetroArch 영상 콜백 직전까지이며, 2배 출력 모드는 두 필드를 함께 집계합니다. 출력 대기에는 코어의 출력 예약과 RetroArch가 프레임을 가져가기까지의 시간이 포함됩니다. [계측 환경과 범위](TESTING.md)

| 처리 로직 | 입력 해상도 | 영상 처리 평균 | 출력 대기 평균 | 코어 전체 평균 |
| --- | --- | ---: | ---: | ---: |
| 강제 Progressive / Bypass | 720×480 | 2.23 | 4.28 | 6.60 |
| Bob | 720×480 | 3.10–4.87¹ | — | — |
| Weave | 720×480 | 2.64–3.01¹ | — | — |
| Motion Adaptive | 720×480 | 8.66 | 9.92 | 18.67 |
| OBS YADIF 2x | 720×480 | 7.42 | 9.13 | 16.66 |
| YADIF 2x + Downscale · Nearest Even | 720×480 | 3.89 | 8.32 | 12.31 |
| YADIF 2x + Downscale · Nearest Odd | 720×480 | 5.51 | 13.27 | 18.88 |
| YADIF 2x + Downscale · Box Average | 720×480 | 7.41 | 9.42 | 16.93 |
| YADIF 2x + Downscale · Bicubic | 720×480 | 7.89 | 14.74 | 22.73 |
| YADIF 2x + Downscale · Lanczos2 | 720×480 | 8.13 | 9.86 | 18.08 |
| YADIF 2x + Downscale · Spline36 | 720×480 | 7.85 | 15.81 | 23.76 |
| YADIF 2x + Downscale · Box Average + 안티 플리커 | 720×480 | 12.93 | 5.77 | 18.80 |
| Field Extraction · 안티 플리커 Off | 640×480 | 2.20 | 23.42 | 25.77 |
| Field Extraction · Adaptive | 640×480 | 3.95 | 22.88 | 26.92 |
| Field Extraction · Edge Lock | 640×480 | 4.49 | 19.66 | 24.24 |

¹ Bob과 Weave의 영상 처리 수치는 진단 스냅샷에서 관측한 범위입니다. 코어 전체 평균은 계측하지 않았습니다.

### 라이선스 및 AI 사용

프로젝트 자체 코드는 **GPL-3.0-or-later**입니다. 포함된 Libretro 헤더의 MIT 및 OBS YADIF 이식 부분의 ISC 고지는 각각 유지됩니다. [LICENSE](LICENSE) · [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) · [DISTRIBUTION.md](DISTRIBUTION.md)

OpenAI Codex는 소스 조사, 구현, 회귀 검사, 실기시험 자동화 및 문서 초안 작성에 사용했습니다. 프로젝트 의뢰자가 요구사항과 공개 후보를 검토하고 승인했습니다. 한국어·영어 문서는 동일한 기술 내용을 바탕으로 작성했으며 외부 번역 서비스를 사용하지 않았습니다. [AI_USAGE.md](AI_USAGE.md) · [CHANGELOG.md](CHANGELOG.md)

## English

A Windows x64 Libretro core that sends live video and audio from a DirectShow capture device to RetroArch. It can start without a content file or open a `.dscap` profile for a source. The core outputs XRGB8888 video and signed 16-bit stereo PCM. Set output resolution in the core and configure display aspect ratio, CRT shaders, and SDR-to-HDR presentation in RetroArch.

### Runtime requirements and installation

- Use Windows 11 x64, RetroArch for Windows x64, and an x64-compatible device driver that exposes a DirectShow capture filter. The core uses Windows DirectShow, COM, and WIC.
- Close RetroArch. Copy `directshow_capture_libretro.dll` to the directory configured under **Settings → Directory → Cores** and copy `directshow_capture_libretro.info` to the **Core Info** directory. The usual folder names are `cores` and `info`.
- Connect the capture device and video source. Choose **Main Menu → Load Core → DirectShow Capture**, then select **Start Core**.

### Usage

Open **Quick Menu → Core Options** after starting the core or loading a `.dscap` profile. The shared menu flowchart and settings tables above include English instructions for each option. [Menu flowchart and settings](#사용법)

### Build from source

Install Visual Studio Build Tools 2022 with **Desktop development with C++**, **MSVC v142 x64/x86 build tools 14.29.30133**, and **Windows SDK 10.0.26100.0**. This project uses C++17 and the static CRT (`/MT`). The included Libretro header is sufficient for building without external packages.

Open an x64 Native Tools Command Prompt, change to this directory, and run:

```bat
msbuild DirectShowCapture.vcxproj /p:Configuration=Release /p:Platform=x64
msbuild DirectShowCapture.vcxproj /p:Configuration=Release /p:Platform=x64 /p:ProcessingTest=true
build\processing-test.exe
```

The first command creates `build/cores/directshow_capture_libretro.dll` and `build/info/directshow_capture_libretro.info`. The other two run video processing, crop, early-field, and PCM regression checks without a capture device.

### Known limitations

- Supported formats depend on what the driver advertises and actually delivers. The core has YUY2, UYVY, NV12, RGB24, RGB32, and WIC-based MJPEG paths. Compatibility at other resolutions and on other devices requires testing. Multiplexed A/V streams and native HDR/10-bit capture are outside the supported scope.
- Automatic scan mode depends on driver metadata. Fields cannot be fully recovered once a driver has reconstructed them. OBS YADIF 2x is a CPU adaptation and does not guarantee pixel-identical results to OBS’s color and output pipeline.
- Negative cropping can expose pixels within the delivered capture frame. It fills areas beyond that frame with black. Auto crop can fail or misidentify borders in dark scenes, intentional letterboxing, or moving edges.
- At 60 fps, the nominal frame interval is 16.67 ms. Actual delivery intervals and latency depend on processing and pacing. The core examines both field outputs while auto crop is detecting borders. End-to-end latency also includes the capture device, driver, RetroArch, and display.
- Automatic capture-device hot-plug recovery is unavailable. The core can detect a sample timeout, but a device that keeps sending black frames or its last frame can conceal signal loss. Reconnect a missing device and reinitialize capture manually.

### Validation scope

Recorded hardware validation used one Windows 11 x64 development PC, the CVBS input of an EZCAP 158, and RetroArch Nightly. For 0.5.1, video output and migration of saved options were checked using Nightly 1.22.2 (`25c2945`), D3D11, and a DirectShow format of 640×480 at 30 fps YUY2. Audio was disabled during the hardware check. RetroArch Stable, other OS, PC, device and driver combinations, and subjective picture quality remain unverified for this version. [Validation environment and results](TESTING.md)

### In-core latency

The table preserves the representative measurements published in the 0.3.0 documentation. `YADIF 2x + Downscale` is the menu name used during those measurements. All times are in milliseconds. Total time runs from DirectShow sample arrival to immediately before the RetroArch video callback. Totals for double-rate modes include both fields. Output wait includes scheduled holding and the wait until RetroArch picks up the frame. [Measurement environment and scope](TESTING.md)

| Processing mode | Input resolution | Mean processing | Mean output wait | Mean total in core |
| --- | --- | ---: | ---: | ---: |
| Forced Progressive / Bypass | 720×480 | 2.23 | 4.28 | 6.60 |
| Bob | 720×480 | 3.10–4.87¹ | — | — |
| Weave | 720×480 | 2.64–3.01¹ | — | — |
| Motion Adaptive | 720×480 | 8.66 | 9.92 | 18.67 |
| OBS YADIF 2x | 720×480 | 7.42 | 9.13 | 16.66 |
| YADIF 2x + Downscale · Nearest Even | 720×480 | 3.89 | 8.32 | 12.31 |
| YADIF 2x + Downscale · Nearest Odd | 720×480 | 5.51 | 13.27 | 18.88 |
| YADIF 2x + Downscale · Box Average | 720×480 | 7.41 | 9.42 | 16.93 |
| YADIF 2x + Downscale · Bicubic | 720×480 | 7.89 | 14.74 | 22.73 |
| YADIF 2x + Downscale · Lanczos2 | 720×480 | 8.13 | 9.86 | 18.08 |
| YADIF 2x + Downscale · Spline36 | 720×480 | 7.85 | 15.81 | 23.76 |
| YADIF 2x + Downscale · Box Average + Anti-Flicker | 720×480 | 12.93 | 5.77 | 18.80 |
| Field Extraction · Anti-Flicker Off | 640×480 | 2.20 | 23.42 | 25.77 |
| Field Extraction · Adaptive | 640×480 | 3.95 | 22.88 | 26.92 |
| Field Extraction · Edge Lock | 640×480 | 4.49 | 19.66 | 24.24 |

¹ The Bob and Weave processing values are ranges observed in diagnostic snapshots. Mean total latency was unmeasured.

### License and AI use

Project-authored code is licensed under **GPL-3.0-or-later**. The included Libretro header retains its MIT notice, and the OBS YADIF adaptation retains its ISC notice. [LICENSE](LICENSE) · [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) · [DISTRIBUTION.md](DISTRIBUTION.md)

OpenAI Codex assisted with source research, implementation, regression tests, hardware test automation, and drafting. The project owner reviewed the requirements and approved the release candidate. Both language versions were written from the same technical context without an external translation service. [AI_USAGE.md](AI_USAGE.md) · [CHANGELOG.md](CHANGELOG.md)

## OBS Studio YADIF license notice

`	ext
Copyright (c) 2023 Ruwen Hahn <palana@stunned.de>
                   John R. Bradley <jrb@turrettech.com>
                   Lain Bailey <lain@obsproject.com>

Permission to use, copy, modify, and distribute this software for any
purpose with or without fee is hereby granted, provided that the above
copyright notice and this permission notice appear in all copies.

THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
``n
