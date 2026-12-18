# 검증 환경 및 범위 / Validation environment and scope

## 한국어

### 검증 환경

| 항목 | 관측된 구성 |
| --- | --- |
| 호스트 | 개발 PC 한 대, Windows 11 x64, OS 빌드 26300 |
| CPU와 GPU | AMD Ryzen 5 5500GT, D3D11에서 선택된 NVIDIA GeForce RTX 5050 |
| 프런트엔드 | RetroArch Windows x64 포터블 Nightly 2026-12-17, 표시 버전 1.22.2, 커밋 `25c2945`, D3D11, 개발 환경의 WASAPI 경로 |
| 영상 장치·입력 | EZCAP 158 (`ezcap Video`, USB VID 32ED / PID 158A), CVBS. 개발 실기 시험에서 240p와 480i 소스를 사용했고, 최종 확인과 지연 계측의 협상 포맷은 DirectShow 720×480 @ 30 fps YUY2 |
| 도구 | Visual Studio Build Tools 2022, MSVC v142 14.29.30133, Windows SDK 10.0.26100.0, Release x64 |

### 확인한 항목

- 공개 소스와 같은 동작을 갖는 비계측 Release DLL을 Nightly에서 로드하고 콘텐츠 없이 실행했습니다. 필드 익스트랙션 720×240, 움직임 적응 및 OBS YADIF 2x 720×480을 각각 60 fps로 확인했습니다. 세 모드의 짧은 확인 구간에서 누락 카운터는 0이었습니다.
- 합성 회귀 검사에서 영상·PCM 처리, ±300px 크롭 범위, 자동 크롭 및 초기화, TFF/BFF와 YADIF 경계, 첫째 필드 우선 출력의 픽셀 일치와 크롭 사용 시의 일반 처리 경로를 확인했습니다.
- 같은 개발 구성의 앞선 0.2.0 시험에서 EZCAP USB 오디오의 44.1 kHz 16비트 스테레오 PCM 입력과 메뉴 복귀 후 PCM 제출을 확인했습니다. 해당 음원의 가청 복귀, 장시간 A/V 오차, 최종 Release DLL의 오디오 메뉴 복귀 회귀는 확인하지 못했습니다.

### 지연 계측

첫째 필드 우선 출력 방식의 별도 계측 빌드에서 모드당 60초를 수집했습니다. 크롭과 오디오를 끄고 필드 떨림 감소는 켰습니다. DirectShow 샘플이 코어에 들어온 시각부터 코어가 RetroArch 영상 콜백을 호출하기 직전까지입니다. 캡처 장치·드라이버 및 렌더링·디스플레이 구간은 계측 범위 밖입니다.

| 모드 | 새 출력 | 첫째 필드 평균 | 첫째 필드 P95 | 두 필드 전체 평균 |
| --- | ---: | ---: | ---: | ---: |
| 필드 익스트랙션 | 3,602 | 8.87 ms | 17.24 ms | 15.66 ms |
| 움직임 적응 | 3,604 | 12.16 ms | 18.62 ms | 18.67 ms |
| OBS YADIF 2x | 3,602 | 13.33 ms | 23.05 ms | 20.48 ms |

이 구간에서 필드 누락 및 순서 역전은 0건이었고, 연속 영상 콜백 간격의 P95는 약 25 ms였습니다. 수치는 해당 구성에서 한 차례 측정한 결과이며, 비계측 Release DLL의 지연은 별도로 계측하지 않았습니다.

### 미검증 범위

위 개발 PC와 장치, 드라이버, 프런트엔드 조합 외에는 검증하지 못했습니다. 이 공개 빌드의 RetroArch Stable 인수시험, 다른 DirectShow 장치와 HDMI 입력, HD 이상의 캡처, 다른 렌더러 및 물리 출력 주사율, HDR 출력과 장시간 동기화는 확인 기록이 없습니다. 240p·480i는 소스에서 선택한 모드이고, 720×480 YUY2는 드라이버가 협상한 전송 포맷입니다. 두 항목을 별도로 기록합니다.

## English

### Validation environment

| Item | Observed configuration |
| --- | --- |
| Host | One development PC, Windows 11 x64, OS build 26300 |
| CPU and GPU | AMD Ryzen 5 5500GT and NVIDIA GeForce RTX 5050 selected by D3D11 |
| Frontend | RetroArch Windows x64 portable Nightly 2026-12-17, reported version 1.22.2, commit `25c2945`, D3D11, with WASAPI on the development setup |
| Video device and input | EZCAP 158 (`ezcap Video`, USB VID 32ED / PID 158A), CVBS. Development hardware tests used 240p and 480i sources. The negotiated format for final checks and latency measurements was DirectShow 720×480 at 30 fps YUY2 |
| Toolchain | Visual Studio Build Tools 2022, MSVC v142 14.29.30133, Windows SDK 10.0.26100.0, Release x64 |

### What was checked

- The uninstrumented Release DLL with the same behavior as the published source loaded and started without content in Nightly. Field Extraction produced 720×240 and Motion Adaptive and OBS YADIF 2x produced 720×480, each at 60 fps. The drop counter was zero during the short checks of these modes.
- Synthetic regression checks covered video and PCM processing, crop offsets up to ±300 pixels, automatic crop and reset, TFF/BFF and YADIF boundaries, output pixel equivalence when publishing the first field early, and the batch path when cropping.
- Earlier 0.2.0 testing on the same development setup confirmed EZCAP USB audio input at 44.1 kHz, 16-bit stereo, and PCM submission after returning from the menu. Audible recovery with that source, long-run A/V drift, and menu-resume audio regression in the final Release DLL were unverified.

### Latency measurements

An instrumented early-field build was measured for 60 seconds per mode. Crop and audio were off and Field Flicker Reduction was on. Timing started at DirectShow sample arrival in the core and ended immediately before the core called RetroArch’s video callback. Capture hardware, driver, rendering, and display latency were outside the measurement.

| Mode | New outputs | First-field mean | First-field P95 | Mean across both fields |
| --- | ---: | ---: | ---: | ---: |
| Field Extraction | 3,602 | 8.87 ms | 17.24 ms | 15.66 ms |
| Motion Adaptive | 3,604 | 12.16 ms | 18.62 ms | 18.67 ms |
| OBS YADIF 2x | 3,602 | 13.33 ms | 23.05 ms | 20.48 ms |

The measured intervals contained zero missing or out-of-order fields. The P95 interval between consecutive video callbacks was about 25 ms. These figures represent one run on the listed setup. Latency was not measured separately on the uninstrumented Release DLL.

### Unverified configurations

No configurations outside the development PC, device, driver, and frontend combination above were validated. There are no recorded acceptance tests on RetroArch Stable for this release build, other DirectShow devices or HDMI input, HD or higher capture, other renderers or physical refresh rates, HDR output, or long-duration synchronization. The 240p and 480i labels describe source settings. The 720×480 YUY2 label describes the driver’s negotiated transport format.
