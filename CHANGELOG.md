# 변경 이력 / Changelog

## 0.5.1 (2026-12-20)

- 한국어 — Bob, Weave, Motion Adaptive, OBS YADIF 2x와 Field Extraction에서 공통 **Anti-Flicker** 옵션으로 Adaptive Anti-Flicker와 Edge Lock을 선택할 수 있습니다.
- 한국어 — 결합 **YADIF 2x + Downscale** 항목을 정리했습니다. 기존 설정은 **OBS YADIF 2x**, 독립 스케일러의 **Half Height**, 기존 필터와 축소 후 크롭으로 이전됩니다.
- English — Adaptive Anti-Flicker and Edge Lock are available through the shared **Anti-Flicker** setting for Bob, Weave, Motion Adaptive, OBS YADIF 2x, and Field Extraction.
- English — Removed the combined **YADIF 2x + Downscale** menu entry. Existing configurations migrate to **OBS YADIF 2x**, independent **Half Height** scaling, the previous filter, and cropping after scaling.

## 0.5.0 (미출시 / Unreleased)

- 한국어 — 프로그레시브, 필드 익스트랙션 및 디인터레이싱 출력에 독립 다운스케일러를 추가했습니다. 축별 크기, 6개 필터, 가운데 패딩과 크롭을 지원합니다.
- 한국어 — 입력과 별개로 출력 FPS를 지정하고, 프레임을 반복하거나 건너뛰는 소프트웨어 프레임 싱크를 추가했습니다.
- 한국어 — **YADIF 2x + Downscale**에 기본 Off인 실험적 **240p Edge Lock**을 추가했습니다.
- 한국어 — YUY2/UYVY 수평 크로마 위치 조정과 YUY2/UYVY/NV12의 블랙·화이트 레벨, 채도, 색상각 조정을 추가했습니다.
- English — Added an independent downscaler for progressive, field extraction, and deinterlaced output with per-axis sizing, six filters, centered padding, and center crop.
- English — Added software frame sync with a separate output FPS and frame repeats or drops.
- English — Added experimental **240p Edge Lock** to **YADIF 2x + Downscale**, off by default.
- English — Added horizontal chroma alignment for YUY2/UYVY and black level, white level, saturation, and hue adjustments for YUY2/UYVY/NV12.

## 0.4.0 (미출시 / Unreleased)

- 한국어 — 이 버전의 변경 사항은 0.5.0에 포함됩니다.
- 한국어 — **Presentation Pacing**에 Balanced, Low Latency, Smooth를 추가했습니다. 기본값은 Balanced입니다.
- 한국어 — **Capture Diagnostics**에 영상 레이턴시 구간별 분포, 필드 위치별 총 지연, 누락 원인 카운터와 PCM 버퍼 깊이 분포를 추가했습니다.
- 한국어 — 수동 또는 확정된 자동 크롭에서 준비된 첫 필드를 먼저 예약합니다.
- 한국어 — `.dscap` 가상 콘텐츠로 소스별 RetroArch 옵션, 오버라이드, 셰이더 및 플레이리스트를 사용할 수 있습니다.
- 한국어 — 같은 캡처 구성에 대해 확정 자동 크롭을 명시적으로 저장하고 복원할 수 있습니다.
- 한국어 — **Audio Buffer Target**에서 20·30·50·100ms를 선택할 수 있습니다. 기본값은 30ms입니다.
- 한국어 — **Capture Frame Rate**에서 협상·실측·수동 타이밍을 선택할 수 있습니다. 진단에는 DirectShow 타임스탬프, 샘플 도착 및 새 영상 전달률이 표시됩니다.
- English — These changes are included in 0.5.0.
- English — Added Balanced, Low Latency, and Smooth presentation pacing. Balanced is the default.
- English — Extended Capture Diagnostics with latency distributions by stage, totals by field position, drop counts by cause, and PCM buffer depth statistics.
- English — The first ready field is now scheduled early when a manual or locked auto crop is active.
- English — Added virtual `.dscap` content for per-source RetroArch options, overrides, shaders, and playlists.
- English — Added explicit save and restore for a locked auto-crop viewport on the matching capture setup.
- English — Added 20, 30, 50, and 100 ms audio buffer targets. The default is 30 ms.
- English — Added negotiated, measured, and manual capture timing, with separate diagnostics for DirectShow timestamps, sample arrival, and delivery of new video frames.

## 0.3.0 (2026-12-20)

- 한국어 — **YADIF 2x + Downscale**을 추가했습니다. 480i를 필드레이트의 240p로 변환하며 수직 필터 여섯 가지와 별도의 안티 플리커 옵션을 제공합니다.
- 한국어 — Field Extraction에 **Edge Lock** 안티 플리커 방식을 추가했습니다. 한 줄 어긋난 정적 경계를 기준 필드에 맞춥니다.
- 한국어 — Field Extraction에서 같은 캡처 샘플의 두 필드가 몰려 나오던 출력 타이밍을 조정했습니다. 640×480 @ 30 YUY2 실측 결과를 기록했습니다. [TESTING.md](TESTING.md)
- English — Added **YADIF 2x + Downscale** for converting 480i to 240p at the field rate, with six vertical filters and a separate anti-flicker option.
- English — Added **Edge Lock** anti-flicker for Field Extraction. It aligns static edges displaced by one row to the preferred field.
- English — Adjusted Field Extraction timing to reduce bunching of the two fields from a capture sample. Measurements used 640×480 YUY2 at 30 fps. [TESTING.md](TESTING.md)

## 0.2.0 (2026-12-18)

- 한국어 — 최초 공개 릴리스.
- English — Initial release.
