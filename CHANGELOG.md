# 변경 이력 / Changelog

## 0.3.0 (2026-12-20)

### 한국어

- **YADIF 2x + Downscale**을 추가했습니다. 480i를 필드레이트의 240p로 변환하며 수직 필터 여섯 가지와 별도의 안티 플리커 옵션을 제공합니다.
- Field Extraction에 **Edge Lock** 안티 플리커 방식을 추가했습니다. 한 줄 어긋난 정적 경계를 기준 필드에 맞춥니다.
- Field Extraction에서 같은 캡처 샘플의 두 필드가 몰려 나오던 출력 타이밍을 조정했습니다. 640×480 @ 30 YUY2 실측 결과는 [TESTING.md](TESTING.md)에 있습니다.

### English

- Added **YADIF 2x + Downscale** for converting 480i to 240p at the field rate, with six vertical filters and a separate anti-flicker option.
- Added **Edge Lock** anti-flicker for Field Extraction. It aligns static edges displaced by one row to the preferred field.
- Adjusted Field Extraction timing to reduce bunching of the two fields from a capture sample. See [TESTING.md](TESTING.md) for the measurements at 640×480 @ 30 YUY2.

## 0.2.0

- 한국어 — 최초 공개 릴리스.
- English — Initial release.
