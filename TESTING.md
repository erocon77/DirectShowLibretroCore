# 검증 환경 및 범위 / Validation environment and scope

## 0.5.1

- 한국어 — Release x64와 합성 회귀 검사에서 정적 경계 보정, 움직이는 픽셀 보존, TFF/BFF, 타임스탬프·출력 수 유지, Weave의 불연속 리셋과 단일 필드 페어링, 기존 240p 크롭 레코드 호환을 확인했습니다.
- 한국어 — 최종 ZIP의 DLL을 RetroArch Nightly 1.22.2 (`25c2945`), D3D11, EZCAP 158 CVBS의 640×480 @ 30 fps YUY2에서 실행했습니다. 두 Anti-Flicker 옵션 모두에서 Weave는 약 30 fps, Bob·Motion Adaptive·OBS YADIF 2x·Field Extraction은 약 60 fps를 유지했습니다. 기존 결합 설정을 불러와 OBS YADIF 2x, Half Height, Nearest Odd, Edge Lock과 축소 후 5px 크롭이 유지되어 640×235 @ 60 fps가 출력되는 것을 확인했습니다. 오디오는 껐으며 주관적 영상 품질과 다른 장치 및 RetroArch Stable은 검증 범위 밖입니다.
- English — The Release x64 build and synthetic suite checked stationary edge correction, preservation of moving pixels, both field orders, timestamps and output counts, Weave pairing with single-field samples and reset on discontinuities, and compatibility with saved 240p crop records.
- English — The packaged DLL was tested in RetroArch Nightly 1.22.2 (`25c2945`) with D3D11 and an EZCAP 158 CVBS capture at 640×480, 30 fps, YUY2. With either Anti-Flicker option, Weave delivered about 30 fps, and Bob, Motion Adaptive, OBS YADIF 2x, and Field Extraction delivered about 60 fps. Loading the former combined configuration preserved OBS YADIF 2x, Half Height, Nearest Odd, Edge Lock, and a 5 px crop after scaling, yielding 640×235 at 60 fps. Audio was disabled. Subjective picture quality, other devices, and RetroArch Stable were outside the validation scope.

## 0.5.0

- 한국어 — Release x64 및 합성 회귀 검사에서 640×400p70→640×200p70, 홀수 크기와 비정수 배율, 6개 필터의 단색 보존, 고정 Even/Odd 위상, 패딩·크롭, Field Extraction 필드 순서, 결합 YADIF 크기 보존을 확인했습니다.
- 한국어 — 120Hz 콜백을 모사하여 70·50·59.94→60fps를 각각 120초간 검사했습니다. 예상 반복·폐기 수, 프런트엔드 일시 정지 뒤 슬롯 건너뛰기, 타임스탬프 누락·리셋과 A/V 오프셋을 확인했습니다. TFF/BFF에서 실험적 Edge Lock이 움직이는 영역과 장면 불연속에서 기본 YADIF 픽셀을 보존하는지 검사했습니다. 색 보정은 합성 YUY2/UYVY/NV12 및 RGB 샘플로 검사했습니다.
- 한국어 — RetroArch Nightly 1.22.2 (`25c2945`), D3D11, EZCAP 158 CVBS의 640×480 @ 30 fps YUY2에서 640×200 프로그레시브 출력, 320×200 독립 축소와 색 보정, 30→60 및 60→50 FPS 전환, 60 FPS Field Extraction 복귀를 확인했습니다. 코어 레이턴시는 DirectShow 샘플 수신부터 RetroArch 콜백 직전까지입니다. 실제 주사율, 영상 화질, 오디오 재생과 A/V 동기, 다른 장치와 Stable은 확인 범위 밖입니다. [상세 구현 및 계측 보고서](DirectShowLibretroCore_Extension_Implementation_Report_ko.md)
- English — The Release x64 build and synthetic suite covered 640×400p70→640×200p70, odd extents and fractional ratios, constant-color preservation across all six filters, fixed Even/Odd phases, padding and cropping, field order in Field Extraction, and unchanged geometry in combined YADIF downscale.
- English — A simulated 120 Hz frontend exercised 70, 50, and 59.94 fps to 60 fps for 120 seconds each. Checks covered drop and repeat counts, skipping slots after a frontend pause, timestamp loss and resets, and the A/V offset. Experimental Edge Lock was checked for baseline YADIF pixels in moving areas and on discontinuities under both field orders. Color correction was checked on synthetic YUY2/UYVY/NV12 and RGB samples.
- English — On RetroArch Nightly 1.22.2 (`25c2945`), D3D11, and EZCAP 158 CVBS at 640×480 YUY2 and 30 fps, the core delivered 640×200 progressive output, 320×200 independent scaling with color correction, 30→60 and 60→50 frame sync, and returned to 60 fps Field Extraction. Core latency was measured from DirectShow sample receipt to immediately before the RetroArch callback. Physical refresh, subjective picture quality, live audio and A/V sync, other devices, and RetroArch Stable were outside this validation.

## 0.4.0 (Unreleased / 미출시)

- 한국어 — Release x64 빌드 및 합성 회귀 검사에서 Balanced 위상, Low Latency와 Smooth의 시작·버스트 동작, 시작한 필드 쌍의 보존, 진단 통계, 수동·확정 자동 크롭의 조기 출력과 픽셀·PTS 일치를 확인했습니다.
- 한국어 — 개발 PC의 RetroArch Nightly 1.22.2 (`25c2945`), D3D11, EZCAP 158 CVBS, DirectShow 640×480 @ 30 fps YUY2에서 영상 실기를 수행했습니다. 수동 크롭을 적용한 Field Extraction은 세 정책 모두 약 60 fps였고 최종 실행의 드롭 카운터는 0이었습니다. 코어 내부 평균 레이턴시는 Balanced 21.41 ms, Low Latency 14.93 ms, Smooth 30.95 ms였습니다.
- 한국어 — 오디오는 비활성화했습니다. PCM 버퍼 관측은 코드·빌드와 합성 PCM 변환 검사 범위입니다. 실제 아날로그 소스 주사 방식과 물리 디스플레이 지연, 영상 품질, 오디오 실기, 다른 장치 또는 프런트엔드에서의 동작은 검증 범위 밖입니다. [구현 보고서](DirectShowLibretroCore_Extension_Implementation_Report_ko.md)
- English — The Release x64 build and synthetic regression tests covered Balanced phase behavior, Low Latency and Smooth startup and bursts, preservation of field pairs already in progress, diagnostic statistics, and early manual or locked auto-crop output with matching pixels and PTS.
- English — Video was tested on the development PC with RetroArch Nightly 1.22.2 (`25c2945`), D3D11, EZCAP 158 CVBS, and a negotiated DirectShow format of 640×480 at 30 fps YUY2. With manual crop, Field Extraction delivered about 60 fps under all three policies, with a final-run drop counter of zero. Mean in-core latency was 21.41 ms for Balanced, 14.93 ms for Low Latency, and 30.95 ms for Smooth.
- English — Audio was disabled. PCM buffer checks were limited to code inspection, compilation, and synthetic PCM conversion. Native analog scan mode, display latency, picture quality, live audio, and other devices or frontends were outside the validation scope.

### F09

- 한국어 — 같은 개발 PC의 Nightly에서 두 `.dscap` 프로필의 개별 코어 옵션, 오버라이드·셰이더의 자동 적용, 플레이리스트 조회와 확장자 기반 코어 선택을 확인했습니다. 잘못된 버전은 거절됐고 콘텐츠 없는 실행은 성공했습니다.
- 한국어 — 실기 소스에서 안정적인 테두리를 찾지 못한 경우 Save가 거절됐습니다. 유효한 테스트 저장값을 사용해 명시적 복원·저장과 다른 프로필의 격리를 확인했습니다. 실제 검출과 저장값 경계 검사는 합성 회귀에 포함했습니다. 실기 오디오는 껐습니다.
- English — On the same Nightly setup, two `.dscap` profiles loaded distinct core options, game-specific overrides and a shader preset. The playlist entries were listed and the core was detected by extension. An unsupported file version was rejected, and the core also started without content.
- English — The live source did not yield stable borders, so Save rejected the empty result. A valid test record was used to verify explicit restore, save, and isolation between profiles in RetroArch. Crop detection and saved bounds were covered by synthetic tests. Audio was disabled during the live checks.

### F04 / F02

- 한국어 — PCM 목표·시작 기준·저장 상한을 44.1/48kHz, 30/50/60Hz 콜백 및 양수·음수 오프셋으로 합성 검사했습니다. 아날로그·USB·외부 오디오의 실시간 재생, 메뉴 복귀, underrun 및 A/V 동기는 실기 검증 범위 밖입니다.
- 한국어 — 합성 영상 타이밍에서 25·29.97·30·50·59.94·60·70fps, 100ns 타임스탬프 정밀도, 누락·역행·반복 PTS, 불연속, 도착 버스트, 도착률 대체 및 수동값 불일치를 확인했습니다.
- 한국어 — EZCAP 158의 DirectShow 640×480 @ 30fps YUY2 영상에서 프로그레시브 30→25fps, Field Extraction의 수동 입력 35fps→명목 출력 70fps, 실측 모드의 타임스탬프 확정과 명목 출력 60fps 복귀를 RetroArch Nightly에서 확인했습니다. 물리 70Hz 출력이나 70fps 캡처 소스를 실측하지 않았습니다.
- English — Synthetic PCM tests covered target depth, startup, and capacity at 44.1 and 48 kHz, with 30, 50, and 60 Hz callbacks and positive and negative sync offsets. Live audio playback, menu resume, underruns, and A/V synchronization were outside the hardware validation scope.
- English — Synthetic capture timing covered 25, 29.97, 30, 50, 59.94, 60, and 70 fps, 100 ns timestamps, missing, backward, or repeated timestamps, discontinuities, arrival bursts, arrival-rate fallback, and manual mismatch detection.
- English — With EZCAP 158 negotiating 640×480 YUY2 at 30 fps, RetroArch Nightly accepted a progressive timing change from 30 to 25 fps and a manual 35 fps input setting for nominal 70 fps field extraction. Measured mode confirmed the timestamp rate and returned to nominal 60 fps. Physical 70 Hz presentation and a native 70 fps capture source were untested.

## 0.3.0

### 한국어

- 아래 0.2.0 기록과 같은 개발 PC, EZCAP 158 CVBS 장치, RetroArch Nightly 및 D3D11을 사용했습니다. Field Extraction 출력 간격은 실제 240p 소스와 DirectShow 640×480 @ 30 fps YUY2로 확인했습니다. 측정 중 오디오와 셰이더는 껐습니다.
- 계측 빌드에서 Off, Adaptive, Edge Lock을 각각 12초 측정했습니다. 모두 640×240에서 720장을 전달했고 누락된 필드는 0개였습니다. 두 필드 사이와 다음 쌍까지의 간격 중앙값은 세 설정 모두 약 16.7ms였습니다. 캡처 샘플 수신부터 RetroArch 영상 콜백 직전까지 평균은 각각 25.8ms, 26.9ms, 24.2ms였습니다. Edge Lock의 출력 간격 P95는 두 구간에서 각각 26.6ms와 24.9ms였습니다.
- Release x64 소스 패키지를 빌드하고 영상·PCM 합성 회귀 검사를 실행했습니다. 이 버전의 하드웨어 확인 범위는 위 구성으로 한정됩니다. 모니터 표시 지연과 영상 품질 및 오디오 회귀는 이번 계측 범위 밖입니다.

### English

- Testing used the same development PC, EZCAP 158 CVBS device, RetroArch Nightly, and D3D11 as the 0.2.0 record below. Field Extraction cadence was measured with a native 240p source and a negotiated DirectShow format of 640×480 at 30 fps YUY2. Audio and shaders were disabled during the measurements.
- The instrumented build ran for 12 seconds each with Off, Adaptive, and Edge Lock. Each run delivered 720 frames at 640×240 with zero missing fields. The median interval both within a pair and between pairs was about 16.7 ms in all three modes. The mean time from capture sample arrival to immediately before the RetroArch video callback was 25.8 ms, 26.9 ms, and 24.2 ms, respectively. Edge Lock recorded P95 intervals of 26.6 ms within a pair and 24.9 ms between pairs.
- The Release x64 source package was built and the synthetic video and PCM regression suite was run. Hardware validation for this release is limited to the configuration above. Display latency, picture quality, and audio regression were outside the scope of this measurement.

## 0.2.0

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
