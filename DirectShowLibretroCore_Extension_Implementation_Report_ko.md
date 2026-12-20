# DirectShow Libretro Core 확장 구현 보고서

## 승인 범위와 구현

| 항목 | 구현 |
| --- | --- |
| F13 · 코어 내부 진단 | DirectShow 입력 진입부터 RetroArch 영상 콜백 직전까지 하나의 단조 시계로 계측합니다. 5초마다 구간별 표본 수·평균·P50·P95·P99와 새 출력 간격, 필드 위치별 지연, 같은 쌍 내부와 다음 쌍으로 넘어가는 간격을 로그에 남깁니다. |
| F01 · 프레젠테이션 페이싱 | **Capture Control → Presentation Pacing**에 Balanced, Low Latency, Smooth를 추가했습니다. 기본값은 0.3.0의 예약 규칙을 사용하는 Balanced입니다. |
| F03 · 확정 크롭의 첫 필드 | 수동 크롭과 확정된 자동 크롭에서 첫 번째 복원 프레임을 크롭한 직후 예약합니다. 같은 사각형을 둘째 필드에도 적용합니다. 자동 크롭 탐색 중에는 두 필드의 테두리를 비교합니다. |

먼저 F13으로 처리 시간과 예약 시간을 분리한 뒤 F01과 F03을 적용했습니다. F01은 캡처 포맷과 출력 FPS를 그대로 사용합니다. Low Latency는 첫 출력을 준비되는 시점에 예약하고, Smooth는 시작 시 출력 한 주기와 2ms의 선행 여유를 둡니다. 두 정책 모두 페이싱이 밀렸을 때 이미 전달을 시작한 쌍의 둘째 필드를 보존하고, 초과분은 아직 시작하지 않은 쌍 단위로 폐기합니다. 페이싱 변경 시 영상 예약과 위상을 재설정합니다. 오디오 설정과 PCM 목표·ASRC 계산에는 기존 규칙이 적용됩니다.

크롭 사각형은 필드 추출 또는 수직 다운스케일 이후의 픽셀 좌표를 사용합니다. 입력 geometry가 달라지면 잠긴 자동 크롭을 무효화합니다. 수동 부호, 검은 여백, 기존 화면비 규칙, Weave 및 단일 필드 입력 경로가 유지됩니다.

## 계측 정의

| 로그 필드 | 구간 |
| --- | --- |
| `sink`, `copy` | DirectShow 수신 이후 입력 큐 삽입까지의 부대 비용과 샘플 데이터 복사 시간 |
| `queue`, `dispatch` | 입력 큐에서 워커가 꺼낼 때까지와 이후 영상 처리 시작까지 |
| `process`, `publish` | 복원·크롭 처리와 예약 큐에 넣기까지. 두 번째 필드의 처리 값은 같은 샘플의 시작부터 계산합니다. |
| `hold`, `poll`, `handoff` | 예약 시각까지 실제 기다린 시간, 해당 시각 이후 꺼낼 때까지, 꺼낸 후 콜백 직전까지 |
| `total`, `due_error` | 수신부터 콜백 직전까지의 총합과 예약 시각 대비 콜백 차이. 음수 오차는 선행 전달을 뜻합니다. |
| `single`, `first`, `second` | 단일 영상, 필드 쌍의 첫째·둘째 각각의 총 지연 |
| `interval`, `within_pair`, `between_pairs` | 새 영상 간격 전체, 같은 입력 쌍 내부 간격, 인접 쌍 사이 간격 |
| `pcm_depth` | PCM을 꺼내기 직전의 버퍼 깊이. 프레임 변환은 스테레오 두 샘플을 한 프레임으로 계산합니다. |

진단의 `drop_input`, `drop_late`, `drop_capacity`, `drop_burst`는 각각 입력 큐, 출력 지각, 큐 포화, 예약 상한으로 폐기된 항목 수입니다. `flushed`는 상태 전환 시 비운 출력 항목을 별도로 셉니다. 입력 큐 카운트의 단위는 입력 샘플이고, 나머지 출력 카운트의 단위는 프레임입니다. 진단을 끄면 상세 타임스탬프 수집을 멈춥니다.

## 변경 파일

- `src/capture.hpp`, `src/capture.cpp`, `src/sink.hpp`, `src/sink.cpp` · 영상 수신 단계 타임스탬프
- `src/timing.hpp`, `src/session.hpp`, `src/session.cpp` · 예약 정책, 누락 분류, 세션 타이밍 및 PCM 깊이 관측
- `src/libretro.cpp` · 페이싱 옵션과 영상 콜백 직전 계측, 주기 로그
- `src/processing.cpp` · 확정 크롭의 첫 필드 조기 예약 경로
- `DirectShowCapture.vcxproj`, `tests/processing.cpp` · 프로젝트 헤더 등록 및 회귀 검사
- `README.md`, `CHANGELOG.md`, `TESTING.md` · 설정 및 검증 문서

## 검증 명령

```powershell
$output = Join-Path (Get-Location).Path 'build\extension-implementation'
msbuild DirectShowCapture.vcxproj /p:Configuration=Release /p:Platform=x64 "/p:BuildRoot=$output\"
msbuild DirectShowCapture.vcxproj /p:Configuration=Release /p:Platform=x64 /p:ProcessingTest=true "/p:BuildRoot=$output\"
.\build\extension-implementation\processing-test.exe
.\build\extension-implementation\validate.ps1 -RunName video-validation-final
```

Release x64와 합성 회귀 검사를 통과했습니다. Balanced 위상 보존, Low Latency/Smooth 시작·버스트·위상 복구, 시작한 쌍 보존, 통계 경계와 백분위수를 확인했습니다. 부호가 섞인 수동 크롭, 자동 크롭 검색·확정·재검색·규격 변경, TFF/BFF, YADIF 2x와 Downscale에서 조기 경로의 픽셀 및 PTS를 확인했습니다. PCM 쪽은 코드 검토와 빌드 및 기존 합성 PCM 변환 검사 범위입니다. 오디오 장치 실기, 가청 출력, A/V 동기와 underrun 실기 확인은 사용자 검증 범위입니다.

## RetroArch 실기

Windows x64 개발 PC, RetroArch Nightly 1.22.2 (`25c2945`), D3D11, EZCAP 158 CVBS, DirectShow 640×480 @ 30 fps YUY2에서 실행했습니다. 측정 시점의 실제 아날로그 소스 주사 방식은 별도로 확인하지 않았습니다. 수동 크롭은 Left −5px, Top +5px, 오디오·셰이더는 껐습니다. 각 설정에서 전체 5초 구간 두 개의 표본을 합쳐 평균을 냈으며, P95는 각 5초 구간의 범위입니다. 새 영상 수는 그 두 구간에서 집계한 표본 수입니다.

| 모드 · 페이싱 | 출력 | 새 영상 수 | 첫째 평균 | 둘째 평균 | 전체 평균 | 전체 P95 | 출력 간격 P95 |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 강제 프로그레시브 · Balanced | 645×475 @ 30 | 300 | — | — | 6.65 | 10.87–10.90 | 41.60–41.65 |
| 움직임 적응 · Low Latency | 645×475 @ 60 | 599 | 15.26 | 33.60 | 24.42 | 38.53–40.65 | 20.04–23.34 |
| YADIF 2x + Downscale · Low Latency | 645×235 @ 60 | 598 | 11.15 | 25.17 | 18.16 | 31.19–31.23 | 25.03–25.07 |
| Field Extraction · Balanced | 645×235 @ 60 | 600 | 13.01 | 29.81 | 21.41 | 35.73–35.74 | 17.07–17.22 |
| Field Extraction · Low Latency | 645×235 @ 60 | 599 | 8.09 | 21.78 | 14.93 | 27.78–27.91 | 24.95–25.03 |
| Field Extraction · Smooth | 645×235 @ 60 | 599 | 23.16 | 38.77 | 30.95 | 45.75–45.84 | 21.88–21.91 |

시간 단위는 ms입니다. 최종 실행의 드롭 카운터는 0이었습니다. 옵션 전환과 캡처 재협상 중 예약 항목 7개를 비웠으며 이 값은 별도로 집계했습니다. Field Extraction의 예약 대기 평균은 Balanced 18.69ms, Low Latency 11.08ms, Smooth 24.78ms였습니다. 같은 입력 쌍 내부와 다음 쌍까지의 평균 간격은 Balanced 16.80/16.53ms, Low Latency 13.70/19.63ms, Smooth 15.60/17.74ms였습니다. 이 환경에서 Balanced의 출력 간격 P95가 가장 낮았습니다.

첫 실기 시험에서 Low Latency 첫 필드 예약의 상한이 출력 0.5주기였을 때 정상 입력에서도 약 55 fps로 떨어졌습니다. 상한을 한 주기로 조정한 뒤 약 60 fps를 재확인했습니다. Smooth의 여유는 입력·호출 지터와 위상에 따라 효과가 달라집니다.

### 확정 크롭 조기 출력 비교

동일한 DirectShow 입력 포맷, 수동 크롭, 프런트엔드 및 페이싱으로 비교했습니다. 비교용 DLL은 현재 코드에서 크롭 시 조기 출력 조건만 0.3.0의 일괄 처리로 돌린 빌드입니다. 두 빌드 모두 같은 진단 코드를 사용했습니다. 두 빌드를 순차 실행했으므로 프런트엔드 콜백 위상에 따른 편차가 포함됩니다.

| 모드 · 페이싱 | 첫째 평균 일괄 → 조기 | 전체 평균 일괄 → 조기 | 전체 P95 일괄 → 조기 |
| --- | ---: | ---: | ---: |
| 움직임 적응 · Low Latency | 22.24 → 15.26 | 30.62 → 24.42 | 45.06–45.08 → 38.53–40.65 |
| YADIF 2x + Downscale · Low Latency | 16.50 → 11.15 | 24.61 → 18.16 | 38.46–39.48 → 31.19–31.23 |
| Field Extraction · Balanced | 12.94 → 13.01 | 21.29 → 21.41 | 35.00–36.23 → 35.73–35.74 |

시간 단위는 ms입니다. 두 복원 모드의 첫째 필드 평균은 각각 6.98ms와 5.35ms 줄었습니다. Field Extraction의 전체 평균 차이는 0.12ms였습니다. 비교 실행과 최종 실행의 구간 CSV 및 원본 로그는 `build/extension-implementation/video-validation-batch/`와 `build/extension-implementation/video-validation-final/`에 있습니다.

RetroArch Stable, 실기 120/144 Hz 전환, 다른 장치 및 장시간 재생은 확인 범위 밖입니다. 실제 디스플레이 지연과 영상 품질, 진단 자체의 CPU 부하는 별도로 계측하지 않았습니다.

## 산출물

- `build/extension-implementation/cores/directshow_capture_libretro.dll`
- `build/extension-implementation/info/directshow_capture_libretro.info`

로컬 검증 후보의 코어 버전 표기는 0.3.0이며 변경 이력은 Unreleased에 기록했습니다. 공개 릴리스 버전은 배포 시 정합니다.

## 후속 구현 · F09 A/B

| 항목 | 구현 |
| --- | --- |
| F09 A · 가상 콘텐츠 | INFO와 libretro API에 `.dscap`을 등록했습니다. 독립 파일의 버전 식별자 `DSCAP 1`을 검증하며, 콘텐츠 없이 실행할 수 있습니다. RetroArch가 프로필별 옵션·오버라이드·셰이더 및 플레이리스트를 관리합니다. 초기 옵션 등록에는 이미 탐색한 선택지를 사용하며 실행 중 옵션에는 현재 캡처 그래프의 목록을 표시합니다. |
| F09 B · 확정 크롭 저장 및 복원 | **Auto Crop → Save Result / Restore Saved Result**를 지원합니다. 프로필 전체 경로 또는 콘텐츠 없는 범위, 실제 장치·입력·아날로그 규격·협상 포맷, 주사·필드 설정과 크롭 전 출력 크기로 저장값을 구분합니다. 변경은 명시적으로 실행하며 수동 보정은 복원 영역 위에 적용됩니다. |

프로필을 로드할 때 크기를 제한해 UTF-8 버전 식별자만 받습니다. 크롭 저장 파일은 프런트엔드의 System 경로 아래 `directshow-crop-v1`에 두고, 임시 파일 작성 후 교체합니다. 복원할 때 버전과 전체 키, 네 변의 수치와 실제 영역을 확인합니다. 누락·불일치·손상은 메시지로 표시하며 기존 영역은 유지합니다. 주사 또는 필드 구조가 바뀌면 해당 활성 영역은 지웁니다. 리셋과 Clear Result는 활성 영역에 적용되며 저장본은 명시적으로 다시 읽을 수 있습니다.

RetroArch의 게임별 설정에는 고유한 기본 파일명을 사용하는 편이 좋습니다. 코어의 크롭 저장은 전체 경로를 사용하므로 파일 이동이나 이름 변경 후에는 새 경로에서 다시 저장합니다. 장치 열거 캐시가 없는 상태로 이미 작성된 `.opt`를 가져오면 아직 열거하지 않은 동적 장치·포맷 값이 기본값이 될 수 있습니다. 입력을 한 번 열고 선택값을 확인해 프로필을 저장하면 이후에 재사용할 수 있습니다.

변경 파일은 `src/profile.hpp`, `src/profile.cpp`, `src/capture.hpp`, `src/capture.cpp`, `src/libretro.cpp`, `src/processing.hpp`, `src/processing.cpp`, `src/session.hpp`, `src/session.cpp`, `DirectShowCapture.vcxproj`, `directshow_capture_libretro.info`, `tests/processing.cpp` 및 README·CHANGELOG·TESTING입니다.

### F09 검증 명령

```powershell
$output = Join-Path (Get-Location).Path 'build\extension-f09'
msbuild DirectShowCapture.vcxproj /p:Configuration=Release /p:Platform=x64 "/p:BuildRoot=$output\"
msbuild DirectShowCapture.vcxproj /p:Configuration=Release /p:Platform=x64 /p:ProcessingTest=true "/p:BuildRoot=$output\"
.\build\extension-f09\processing-test.exe
.\build\extension-f09\validate-profiles.ps1
.\build\extension-f09\validate-crop-final.ps1
```

Release x64와 회귀 검사를 통과했습니다. 합성 검사는 UTF-8 BOM·CRLF·대문자 확장자, 잘못된 버전과 비정상 본문, 저장·교체·복원, 장치 입력·협상 FPS·주사 구조·geometry 불일치, 손상된 저장값이 활성 영역을 바꾸지 않는지, 수동 보정 순서를 포함합니다.

RetroArch Nightly 1.22.2 (`25c2945`), D3D11, EZCAP 158 CVBS 실기에서 PS1·PS2 테스트 프로필 두 개를 읽고 각각 Field Extraction과 Progressive 옵션이 적용되는 것을 확인했습니다. 플레이리스트 두 항목의 탐색, `.dscap` 자동 코어 선택, PS1 전용 셰이더 컴파일, PS2 전용 오버라이드 로드, 버전 2 프로필 거절 및 콘텐츠 없는 실행도 확인했습니다. RetroArch Stable과 다른 장치 조합은 이번 시험 범위 밖입니다.

실기 소스에서는 탐색 제한 시간에 안정적인 테두리가 검출되지 않았습니다. 실제 검출 결과 저장은 합성 회귀로 확인했고, 실기 저장·복원 경로는 유효한 테스트 저장값으로 검증했습니다. DirectShow 720×576 @ 25 fps YUY2를 Field Extraction으로 처리한 상태에서 복원 시 출력이 720×288에서 702×274로 바뀌었습니다. Left −5px 수동 보정 적용 후 707×274였고, 결과 저장·Clear·복원 및 다른 프로필을 열었다 돌아온 뒤에도 복원 시 같은 크기가 나왔습니다. PS2 프로필에서 복원을 요구했을 때는 일치하는 저장값이 없다는 메시지가 표시됐습니다. 오디오는 두 실행에서 비활성화했습니다. 원본 로그는 `build/extension-f09/profile-live/capture.log`와 `build/extension-f09/profile-live-final/capture.log`에 있습니다.

### F09 산출물

- `build/extension-f09/cores/directshow_capture_libretro.dll`
- `build/extension-f09/info/directshow_capture_libretro.info`

## P1 완료 · 0.4.0 · F04/F02

| 항목 | 구현 결과 |
| --- | --- |
| F04 · PCM 버퍼 목표 | 20·30·50·100ms, 기본 30ms입니다. 양의 A/V 오프셋을 더한 목표를 시작 조건, 메뉴 복귀, ASRC 깊이 오차에 공통 적용합니다. 저장 상한은 기존 120ms와 목표에 두 콜백 분량을 더한 값 중 큰 쪽으로 보호합니다. 목표를 낮추면 다음 PCM 호출에서 최신 위치 근처로 줄이고 다시 정렬합니다. |
| F02 A · 실측률 관측 | DirectShow 협상 FPS, 100ns PTS 기반 입력률, 단조 시계 기반 도착률, 명목 출력률 및 콜백에 실제 전달한 새 영상의 FPS를 로그에 구분합니다. 진단에 누락·비증가 PTS, 수신 공백, 도착 버스트, discontinuity를 기록합니다. |
| F02 B · 수동 타이밍 | 입력 샘플 FPS를 선택합니다. 짝지은 필드에서 현재 메서드의 배율을 적용합니다. 관측값과 수동값의 차이에 대해 경고합니다. |
| F02 C · 실측 타이밍 반영 | 캡처를 시작할 때 협상값을 적용하고, 신뢰도 조건을 만족한 실측률을 한 번 확정합니다. 재초기화하거나 타이밍 정책을 바꿀 때 다시 평가합니다. 프런트엔드의 변경 거부 시 협상값으로 복귀합니다. |

PTS 검증은 약 5초의 연속 구간 네 개와 도착률과의 일치를 사용합니다. 사용할 수 있는 PTS 구간이 없을 때는 도착률의 연속 관측을 약 40초 이상 요구합니다. 실측 오차가 작은 경우 협상된 명목값을 그대로 사용해 A/V 재설정을 줄입니다. FPS 변경은 샘플 해석과 기존 출력 스케줄에 반영합니다. 목표 주사율 변환은 P2 범위입니다. F04의 10ms 예시는 실제 underrun 검증을 거친 뒤 검토할 수 있어 이번 0.4.0의 지원값은 20·30·50·100ms입니다.

Release x64와 합성 회귀 검사를 통과했습니다. 기존 F13·F01·F03·F09와 함께 F04 PCM 수치 및 F02의 합성 59.94/60 구분, 무효화, 도착률 대체를 검사했습니다. 또한 640×480 @ 30 YUY2에서 수동 25fps 프로그레시브 변경, 수동 35fps 입력의 Field Extraction 명목 70fps, 수동값 불일치 경고, 실측 확정을 확인했습니다. 안정화 후 로그의 협상·PTS는 30.00003fps였고 도착률은 약 30fps였습니다. 수동 35fps에서 관측된 협상 입력은 약 30fps였습니다.

패키징한 최종 DLL에서 명목 25·70·60fps 전환과 PTS 확정을 재확인했습니다. 최종 실행에서 출력 지각 카운터는 2회였고 입력 큐 드롭은 0회였습니다. 최초·최종 실행 로그는 `build/release-v0.4.0/rate-validation/capture.log` 및 `build/release-v0.4.0/rate-validation-final/capture.log`에 있습니다.

이번 실기에서는 오디오를 껐습니다. 실제 재생, underrun, 메뉴 복귀 및 A/V 동기는 사용자 검증 범위입니다. 네이티브 70fps 소스, 물리 70Hz 주사율과 RetroArch Stable은 확인 범위 밖입니다.

- DLL · `build/release-v0.4.0/cores/directshow_capture_libretro.dll`
- INFO · `build/release-v0.4.0/info/directshow_capture_libretro.info`
- 설치 ZIP · `build/release-v0.4.0/DirectShowLibretroCore-0.4.0-windows-x64.zip`

## P2 완료 · 0.5.0

P2의 F08, F10, F06, F07을 구현했습니다. 0.4.0은 변경 이력에 미출시로 남겼으며 P1 변경은 0.5.0에 포함됩니다.

| 항목 | 구현 결과 |
| --- | --- |
| F08 · 독립 다운스케일러 | 수직 프리셋, 축별 Half 및 Custom, 중앙 패딩과 중앙 크롭을 제공합니다. 가로·세로 샘플링 계수는 기하와 필터가 바뀔 때 준비합니다. 두 축이 모두 축소될 때만 별도 가로 패스 버퍼를 사용합니다. 정확히 2:1인 단독 수직 축소의 Bicubic·Lanczos2·Spline36에는 결합 YADIF 경로의 행 필터를 재사용합니다. 기존 결합 모드는 자체 높이 축소와 출력 기준 크롭을 사용하며 독립 축소는 그 외 경로에서 크롭 뒤에 적용합니다. |
| F10 · 소프트웨어 프레임 싱크 | 독립적인 목표 출력 슬롯에서 사용할 수 있는 최신 완성 프레임을 선택합니다. 증가하는 DirectShow PTS는 단조 시계에 정렬하고 무효·누락된 경우 도착 시각으로 돌아갑니다. 초과 지연이 누적되지 않도록 대기 큐를 제한하고 오래된 슬롯은 건너뜁니다. 기본 설정은 기존 처리 FPS이며 목표를 지정하면 기존 페이싱 대신 새 슬롯이 출력 시계를 담당합니다. 새 슬롯에 따라 PCM 분량을 계산하며, 빠른 프런트엔드의 중복 호출은 PCM을 추가로 소비하지 않습니다. 건너뛴 슬롯이 있으면 한 번에 최대 두 슬롯 분량을 소비합니다. 프런트엔드가 설정을 거부하면 처리된 입력 FPS로 복귀합니다. |
| F06 · 실험적 240p Edge Lock | 결합 YADIF 경로의 복원 행에서 같은 패리티의 과거 픽셀과 반대 필드의 실제 픽셀이 모두 안정적으로 일치하는 고대비 경계를 제한적으로 보정합니다. 원본 필드 이력을 재사용하며 다음 캡처 샘플이나 추가 출력 이력을 기다리지 않습니다. 기본값은 Off이며 Enable 시 기존 Adaptive와 중첩하지 않습니다. |
| F07 · 크로마 및 영상 레벨 | YUY2/UYVY에서 가로 크로마를 0.5px 단위로 보간해 이동합니다. YUY2/UYVY/NV12의 레벨, 채도 및 색상각은 YUV에서 조정한 뒤 RGB로 변환합니다. 4:2:0과 인터레이스 수직 크로마 위치 보정은 장치의 chroma siting과 패리티를 확인할 수 있는 별도 실기 범위로 두었습니다. 기본값은 기존 변환과 같습니다. |

변경한 구현 파일은 `src/processing.hpp`, `src/processing.cpp`, `src/timing.hpp`, `src/session.hpp`, `src/session.cpp`, `src/libretro.cpp`입니다. 합성 검사는 `tests/processing.cpp`에 추가했습니다. 변경 이력, 사용 설명서, 테스트 기록과 코어 INFO를 갱신했습니다.

### 빌드 및 검증

```powershell
$output = Join-Path (Get-Location).Path 'build\release-v0.5.0'
msbuild DirectShowCapture.vcxproj /p:Configuration=Release /p:Platform=x64 "/p:BuildRoot=$output\"
msbuild DirectShowCapture.vcxproj /p:Configuration=Release /p:Platform=x64 /p:ProcessingTest=true "/p:BuildRoot=$output\"
.\build\release-v0.5.0\processing-test.exe
.\build\release-v0.5.0\validate-p2.ps1 -Seconds 13 -RunName live-final
```

Release x64와 합성 회귀 검사에 통과했습니다. 합성 타임라인은 120Hz 호출에서 70·50·59.94→60fps를 각 120초간 모사했습니다. 프레임 반복·폐기가 예상 수와 최대 1장 차이로 일치했고, 출력 슬롯과 지연된 프런트엔드 복귀를 확인했습니다. 고정 Nearest 위상은 두 필드 순서에서 정적 에지의 기준 픽셀을 유지했습니다. Box와 고급 필터를 포함한 모든 조합에서 해당 합성 패턴의 움직이는 부분과 불연속 직후 픽셀이 기존 YADIF 결과와 같았습니다.

### 실기 및 코어 내부 레이턴시

개발 PC 한 대에서 RetroArch Nightly 1.22.2 (`25c2945`), D3D11, EZCAP 158 CVBS, 640×480 @ 30fps YUY2를 사용했습니다. 측정은 DirectShow 샘플 수신부터 RetroArch 영상 콜백 직전까지입니다. 옵션 전환에 걸친 창을 제외한 5초 단위 로그 통계입니다. 범위는 독립된 창별 값의 최소~최대이며 전체 원시 샘플의 병합 통계는 아닙니다.

| 설정 | 출력 | 평균 처리 ms | 평균 전체 ms | 전체 P95 ms | 새 영상 FPS |
| --- | --- | ---: | ---: | ---: | ---: |
| 0.4.0 강제 프로그레시브 | 640×480 @ 30 | 1.91 | 7.03 | 11.92 | 30.04 |
| 0.5.0 강제 프로그레시브 | 640×480 @ 30 | 2.00 | 6.40 | 9.95 | 30.05 |
| 0.5.0 프로그레시브 + Spline36 | 640×200 @ 30 | 3.36 | 7.96 | 12.28 | 29.95 |
| 0.4.0 YADIF 2x + Downscale | 640×240 @ 60 | 6.60 | 16.51 | 29.48 | 60.12 |
| 0.5.0 YADIF 2x + Downscale | 640×240 @ 60 | 6.50–6.55 | 13.86–14.05 | 21.40–21.68 | 59.99–60.00 |
| 0.5.0 YADIF 2x + Downscale + Edge Lock | 640×240 @ 60 | 7.35–7.50 | 17.96–18.97 | 31.01–32.41 | 60.00 |
| 프로그레시브 + 축소·색 보정 + 30→60 싱크, 한 주기 | 320×200 @ 60 | 4.55–4.62 | 18.23–18.78 | 25.85–25.93 | 29.97–30.03 |
| 같은 조합, Minimum | 320×200 @ 60 | 4.55–4.60 | 13.52–13.57 | 21.09–21.70 | 30.00 |
| Field Extraction + 축소·색 보정 + 60→50 싱크, 한 주기 | 320×200 @ 50 | 5.24 | 42.26 | 60.90 | 50.00 |
| 같은 Field Extraction 조합, 입력 FPS로 복귀 | 320×200 @ 60 | 4.96–4.98 | 21.25–22.36 | 36.15–36.40 | 59.91–60.00 |

기본 YADIF 처리 비용은 0.4.0과 비슷했습니다. Edge Lock은 결합 YADIF의 처리 평균에 약 0.8~1.0ms를 더했습니다. 전체 레이턴시 변화에는 시각별 예약 대기와 프런트엔드 위상 편차도 포함됩니다. 30→60에서는 안정 창당 약 149~150개의 슬롯이 이전 프레임을 반복했습니다. 60→50의 안정 창에서는 5초에 50개 프레임을 건너뛰고 250개를 표시 콜백에 전달했습니다. 본 계측의 입력 큐 드롭은 0회였으며 프런트엔드 호출 지연에 따른 슬롯 누락은 1회였습니다.

측정 로그는 `build/p2-verification/live-v040/capture.log`와 `build/release-v0.5.0/live-final/capture.log`에 있습니다. 실기에서 오디오를 비활성화했으므로 PCM 제출 정책은 코드와 합성 검사로 확인했고 가청 품질과 장시간 A/V 동기는 사용자 검증 범위입니다. 실제 입력 70fps와 CRT 출력 주사율, 캡처 장치 내부 및 물리 디스플레이 레이턴시, 다른 장치, RetroArch Stable 및 주관적 영상 품질은 확인 범위 밖입니다.

최종 패키지의 DLL을 다시 로드해 640×200 @ 60fps 동기화와 640×240 @ 60fps 결합 YADIF·Edge Lock 전환을 확인했습니다. 최종 재검증에서 입력 큐 드롭은 0회였으며 출력 지각 드롭은 1회였습니다. 로그는 `build/release-v0.5.0/packaged-smoke/capture.log`에 있습니다.

- DLL · `build/cores/directshow_capture_libretro.dll`
- INFO · `build/info/directshow_capture_libretro.info`
- 설치 ZIP · `build/release-v0.5.0/DirectShowLibretroCore-0.5.0-windows-x64.zip`

## 0.5.1 · 공통 Anti-Flicker 및 독립 축소

Bob, Weave, Motion Adaptive, OBS YADIF 2x 및 Field Extraction은 공통 Anti-Flicker 옵션을 사용합니다. Adaptive와 Edge Lock은 각 경로에서 확보한 필드로 정적 영역을 보정합니다. Weave는 기존처럼 필드 한 쌍당 한 장을 내보내고, 그 외 디인터레이서와 Field Extraction은 필드당 한 장을 유지합니다.

480i에서 240p를 구성할 때는 OBS YADIF 2x, Native 너비, Half Height를 선택합니다. 0.5.0의 결합 YADIF 설정은 위 조합과 기존 축소 필터, Scaled Pixels 크롭으로 이전합니다. 기존 자동 크롭 기록의 검색 키도 유지합니다. Scaled Pixels에서는 너비를 유지하는 2:1 수직 축소에 복원 행을 직접 사용할 수 있습니다.

합성 회귀로 정적 에지와 움직이는 픽셀, 불연속 리셋, 양쪽 필드 순서, 출력 수와 타임스탬프를 확인했습니다. 개발 PC 실기는 RetroArch Nightly 1.22.2, D3D11, EZCAP 158 CVBS의 DirectShow 640×480 @ 30fps YUY2에서 진행했습니다. 오디오는 비활성화했고 주관적 영상 품질 평가는 수행하지 않았습니다.
