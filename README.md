# DirectShow-Libretro Core for Retroarch Windows x64

**DirectShowLibretroCore · 0.2.0**

[한국어](#한국어) · [English](#english)

## 한국어

Windows x64용 Libretro 코어입니다. 외부 DirectShow 캡처 장치의 실시간 영상과 오디오를 RetroArch에 전달합니다. 콘텐츠 파일 없이 실행하며, 코어는 XRGB8888 영상과 16비트 스테레오 PCM을 출력합니다. 화면비에 따른 스케일링, CRT 셰이더 및 SDR→HDR 표시는 RetroArch에서 설정합니다.

### 실행 환경 및 설치

- Windows 11 x64, Windows x64용 RetroArch, DirectShow에 캡처 필터를 제공하는 x64 호환 장치 드라이버가 필요합니다. Windows의 DirectShow, COM 및 WIC를 사용합니다.
- RetroArch를 종료하고 `directshow_capture_libretro.dll`을 **Settings → Directory → Cores**에 지정된 폴더에, `directshow_capture_libretro.info`를 **Core Info** 폴더에 넣습니다. 일반적인 폴더명은 `cores`와 `info`입니다.
- 장치와 영상 소스를 연결합니다. **Main Menu → Load Core → DirectShow Capture**를 선택한 다음 **Start Core**로 실행합니다.

### 사용법

1. **Quick Menu → Core Options**에서 **Video Device**, **Video Input Source**, **Analog Video Standard**, **Video Capture Format** 순으로 설정합니다. 입력 소스 및 아날로그 규격 항목은 드라이버가 해당 제어를 제공할 때 나타납니다. 240p와 480i 소스가 동일한 DirectShow 포맷으로 표시될 수 있습니다.
2. 주사 메타데이터가 올바르면 **Auto**를 사용합니다. 필요하면 **Progressive**로 강제하거나, 480i에는 **Interlaced**와 **Bob**, **Weave**, **Motion Adaptive**, **OBS YADIF 2x** 중 하나를 선택합니다. 240p가 두 필드를 담은 샘플로 들어오는 경우 **Field Extraction**을 사용해 보세요. 움직임이 앞뒤로 흔들리면 **Field Order**에서 TFF/BFF를 비교합니다. 정지 글자의 줄 떨림이나 잔상은 **Field Flicker Reduction**을 켜고 끄며 비교할 수 있습니다.
3. RetroArch의 화면비를 **Core Provided**로 두고 **Display Aspect Ratio**를 조정합니다. CVBS의 자동 판정이 맞지 않으면 **4:3**을 지정합니다. 색상이 맞지 않으면 코어의 색 매트릭스와 범위 옵션을 확인합니다.
4. **Audio Source**에서 **Disabled**, **Integrated** 또는 **External**을 선택합니다. 별도 USB 오디오 엔드포인트는 **Audio Device**에서 선택할 수 있습니다. **A/V Sync Offset**은 양수가 오디오를 늦추고 음수가 영상을 늦춥니다.
5. **Crop**에서 Top/Left/Right/Bottom을 각각 −300~+300px로 조정합니다. 기본 값은 5px 단위이며 **Fine**을 더해 1px 단위로 맞춥니다. 양수는 잘라내고 음수는 출력 영역을 늘립니다. **Auto Crop → Scan Once**는 최대 약 4초 동안 안정된 테두리를 외곽에서 찾는 일회성 동작입니다. **Clear Result**는 자동 결과를 지우고 **Reset Crop → Reset All to 0**은 자동 결과와 수동·Fine 값을 모두 초기화합니다. Field Extraction의 Top/Bottom은 추출된 영상의 행 단위입니다.
6. 장치 상태가 바뀌었거나 옵션 목록이 오래됐으면 **Reinitialize Capture**를 전환합니다. 진단 시 **Capture Diagnostics**와 RetroArch의 파일 로그를 켜고, 장치 모델, 소스 규격, 실제 협상된 포맷, 코어 옵션, 관련 DirectShow 로그를 함께 기록합니다. 경로·장치 식별자 등 개인정보가 들어 있는지 확인한 뒤 GitHub Issues에 첨부합니다.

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
- 60fps로 출력하더라도 모든 프레임의 지연이나 출력 간격이 16.67ms로 고정되지는 않습니다. 크롭이 적용됐거나 자동 크롭이 진행 중이면 두 필드를 함께 처리합니다. 전체 입력→화면 지연에는 장치·드라이버·RetroArch·디스플레이가 추가로 관여합니다.
- 장치 핫플러그 자동 복구는 지원하지 않습니다. 유효 샘플이 멈추면 타임아웃으로 처리할 수 있지만 장치가 검은 화면이나 마지막 프레임을 계속 보내면 실제 신호 손실을 구분하지 못할 수 있습니다. 장치가 사라지면 다시 연결한 뒤 수동으로 재초기화합니다.

### 검증 범위

기록된 실기 검증은 Windows 11 x64 개발 PC 한 대, EZCAP 158 CVBS 장치와 RetroArch Nightly에서 수행했습니다. 표준 Stable API를 대상으로 작성했으며 이 공개 빌드의 Stable 인수시험은 기록에 없습니다. 이 환경 밖의 OS, PC, 캡처 장치 및 드라이버 조합은 검증하지 못했습니다. 정확한 환경, 시험 범위 및 제한은 [TESTING.md](TESTING.md)를 참조하세요.

### 라이선스 및 AI 사용

프로젝트 자체 코드는 **GPL-3.0-or-later**입니다. 포함된 Libretro 헤더의 MIT 및 OBS YADIF 이식 부분의 ISC 고지는 각각 유지됩니다. [LICENSE](LICENSE) · [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) · [DISTRIBUTION.md](DISTRIBUTION.md)

OpenAI Codex는 소스 조사, 구현, 회귀 검사, 실기시험 자동화 및 문서 초안 작성에 사용했습니다. 프로젝트 의뢰자가 요구사항과 공개 후보를 검토하고 승인했습니다. 한국어·영어 문서는 동일한 기술 내용을 바탕으로 작성했으며 외부 번역 서비스를 사용하지 않았습니다. [AI_USAGE.md](AI_USAGE.md) · [CHANGELOG.md](CHANGELOG.md)

## English

A Windows x64 Libretro core that sends live video and audio from a DirectShow capture device to RetroArch. It starts without a content file and outputs XRGB8888 video and signed 16-bit stereo PCM. RetroArch handles aspect-ratio scaling, CRT shaders, and SDR-to-HDR presentation.

### Runtime requirements and installation

- Use Windows 11 x64, RetroArch for Windows x64, and an x64-compatible device driver that exposes a DirectShow capture filter. The core uses Windows DirectShow, COM, and WIC.
- Close RetroArch. Copy `directshow_capture_libretro.dll` to the directory configured under **Settings → Directory → Cores** and copy `directshow_capture_libretro.info` to the **Core Info** directory. The usual folder names are `cores` and `info`.
- Connect the capture device and video source. Choose **Main Menu → Load Core → DirectShow Capture**, then select **Start Core**.

### Usage

1. In **Quick Menu → Core Options**, set **Video Device**, **Video Input Source**, **Analog Video Standard**, and **Video Capture Format** in that order. Input and analog-standard controls appear when the driver exposes them. A driver may report the same DirectShow format for 240p and 480i sources.
2. Use **Auto** when the scan metadata is reliable. Force **Progressive** when necessary, or choose **Interlaced** and **Bob**, **Weave**, **Motion Adaptive**, or **OBS YADIF 2x** for 480i. Try **Field Extraction** when 240p arrives in paired-field samples. If motion jumps back and forth, compare TFF and BFF under **Field Order**. Toggle **Field Flicker Reduction** to compare line flicker or trailing detail in static text.
3. Set RetroArch’s aspect ratio to **Core Provided** and adjust **Display Aspect Ratio**. Select **4:3** if automatic detection gives the wrong ratio for CVBS. Check the core’s color matrix and range options if colors look wrong.
4. Set **Audio Source** to **Disabled**, **Integrated**, or **External**. Choose a separate USB audio endpoint under **Audio Device**. Positive **A/V Sync Offset** values delay audio. Negative values delay video.
5. In **Crop**, set each of Top/Left/Right/Bottom from −300 to +300 pixels. The main values use 5-pixel steps. Use **Fine** for single-pixel adjustment. Positive values trim an edge and negative values expand the output area. **Auto Crop → Scan Once** searches the edges for a stable border for up to about four seconds. **Clear Result** clears the detected result. **Reset Crop → Reset All to 0** also resets the manual and Fine values. Top/Bottom operate in extracted output rows in Field Extraction.
6. Toggle **Reinitialize Capture** after a device change or if the option list is stale. For troubleshooting, enable **Capture Diagnostics** and RetroArch file logging. Record the device model, source signal, negotiated capture format, settings, and relevant DirectShow log lines. Check any logs for private paths and device identifiers before attaching them to a GitHub issue.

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
- A 60 fps output does not imply 16.67 ms of latency or fixed 16.67 ms delivery intervals for every frame. The core processes the fields together while auto crop is running or a crop is applied. End-to-end latency also includes the capture device, driver, RetroArch, and display.
- Automatic capture-device hot-plug recovery is unavailable. The core can detect a sample timeout, but a device that keeps sending black frames or its last frame can conceal signal loss. Reconnect a missing device and reinitialize capture manually.

### Validation scope

Recorded hardware validation used one Windows 11 x64 development PC, one EZCAP 158 CVBS capture device, and RetroArch Nightly. The core targets the standard Stable API. The records do not include Stable acceptance testing for this release build. Other operating systems, PCs, capture devices, and driver combinations were not validated. See [TESTING.md](TESTING.md) for the exact setup, coverage, and limits.

### License and AI use

Project-authored code is licensed under **GPL-3.0-or-later**. The included Libretro header retains its MIT notice, and the OBS YADIF adaptation retains its ISC notice. [LICENSE](LICENSE) · [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) · [DISTRIBUTION.md](DISTRIBUTION.md)

OpenAI Codex assisted with source research, implementation, regression tests, hardware test automation, and drafting. The project owner reviewed the requirements and approved the release candidate. Both language versions were written from the same technical context without an external translation service. [AI_USAGE.md](AI_USAGE.md) · [CHANGELOG.md](CHANGELOG.md)
