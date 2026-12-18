# 라이선스와 배포 / Licensing and distribution

## 한국어

프로젝트 자체 코드는 **GNU General Public License v3.0 또는 그 이후 버전(GPL-3.0-or-later)**으로 제공됩니다. [LICENSE](LICENSE)에는 GPL v3 영문 전문을 수록했습니다. 포함된 Libretro 헤더와 OBS에서 이식한 부분의 권리와 고지는 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)를 따릅니다. 이 문서는 실무 요약이며 개별 라이선스 원문이 적용 조건을 정합니다.

### 소스 및 수정본

- 배포본에 GPL 전문, 해당 저작권·라이선스·무보증 고지 및 제3자 원문 고지를 보존합니다. 수정하여 배포할 때는 변경 사실과 날짜를 표시하고, 배포하는 GPL 적용 파생물에 GPL 조건을 유지합니다. 수령인의 복제·변경·재배포 권리에 추가 제한을 붙이지 않습니다. [GPL v3 §§4–5, 10](https://spdx.org/licenses/GPL-3.0-or-later.html)
- 이 저장소에는 빌드에 필요한 프로젝트 소스, 헤더, MSBuild 프로젝트, 코어 INFO 및 회귀 검사 소스가 포함됩니다. 운영체제와 SDK, RetroArch 프런트엔드, 캡처 장치 드라이버는 별도로 설치합니다.

### DLL을 GitHub Releases 등에 올릴 때

1. 같은 릴리스 페이지에서 DLL, INFO 및 GPL·MIT·ISC 고지를 배포합니다. 바이너리 패키지에는 `LICENSE`, `THIRD_PARTY_NOTICES.md`, `licenses/libretro-MIT.txt`, `licenses/OBS-YADIF-ISC.txt`를 함께 넣습니다.
2. DLL을 실제로 빌드한 소스를 정확한 태그 또는 커밋으로 고정합니다. 수정 사항과 빌드에 사용한 설정·스크립트가 있는 **대응 소스**를 같은 릴리스 페이지에서 추가 비용 없이 내려받을 수 있게 합니다. GitHub의 태그 소스 아카이브가 정확한 대응 소스를 모두 담고 있으면 해당 링크를 명시합니다. 아카이브에 빠진 빌드 자료가 있으면 완전한 별도 아카이브를 첨부합니다. 바이너리 안내문에 다운로드 위치를 분명히 적고 바이너리를 제공하는 동안 소스 다운로드도 유지합니다. [GPL v3 §6(d)](https://spdx.org/licenses/GPL-3.0-or-later.html)
3. 대응 소스에는 수정하기에 적합한 형태의 소스와 필요한 인터페이스 정의, 빌드·설치 제어 자료를 포함합니다. GPL v3에서 허용하는 시스템 라이브러리 등의 예외는 해당하는 경우에만 적용합니다. GPL의 **User Product**에 해당하는 거래로 객체 코드를 전달하는 경우에는 라이선스에 따라 수정 버전의 필요 설치 정보도 제공합니다. [GPL v3 §§1, 6](https://spdx.org/licenses/GPL-3.0-or-later.html)
4. Windows SDK, MSVC 런타임 및 RetroArch 자체를 별도로 번들할 경우 해당 제품의 재배포 조건도 적용됩니다. 현재 빌드는 MSVC 정적 CRT(`/MT`)를 사용합니다. Microsoft 구성 요소를 포함한 바이너리를 배포할 때는 빌드에 사용한 Visual Studio의 사용권 및 재배포 조건을 확인합니다. RetroArch 바이너리를 함께 배포하는 경우에는 그 바이너리의 GPL 조건과 대응 소스 제공도 별도로 처리합니다. [Microsoft Visual C++ 재배포](https://learn.microsoft.com/en-us/cpp/windows/redistributing-visual-cpp-files) · [RetroArch COPYING](https://github.com/libretro/RetroArch/blob/v1.22.2/COPYING)

## English

Project-authored code is available under the **GNU General Public License, version 3 or any later version (GPL-3.0-or-later)**. [LICENSE](LICENSE) contains the full English text of GPL v3. The included Libretro header and OBS adaptation retain their respective terms and notices in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md). This document is a practical summary. The license texts govern.

### Source and modified versions

- Preserve the GPL text, applicable copyright, license and warranty notices, and original third-party notices. When distributing a modified version, prominently identify the modifications and their dates. Keep the distributed GPL-covered derivative under GPL terms and impose no additional restrictions on recipients’ rights to copy, modify, and redistribute. [GPL v3 §§4–5, 10](https://spdx.org/licenses/GPL-3.0-or-later.html)
- This repository includes project source and headers, the MSBuild project, the core INFO file, and regression test source. The operating system and SDK, RetroArch frontend, and capture-device drivers are installed separately.

### Publishing the DLL through GitHub Releases or a similar service

1. Distribute the DLL, INFO, and GPL, MIT, and ISC notices on the same release page. Include `LICENSE`, `THIRD_PARTY_NOTICES.md`, `licenses/libretro-MIT.txt`, and `licenses/OBS-YADIF-ISC.txt` in the binary package.
2. Identify the exact tag or commit from which the DLL was built. Offer equivalent access to the **Corresponding Source** from the same release page at no extra charge. Include any changes and build settings or scripts actually used. Link the GitHub tag archive if it contains all of the exact Corresponding Source. Attach a complete separate source archive if the tag archive omits build inputs. State the source location next to the binaries and keep source access available for as long as the binaries are offered. [GPL v3 §6(d)](https://spdx.org/licenses/GPL-3.0-or-later.html)
3. Corresponding Source includes the preferred form for modification, required interface definitions, and build and installation controls. Apply GPL v3 exclusions such as System Libraries only where they apply. Provide Installation Information for modified versions where required by GPL v3 when conveying object code in or for a **User Product**. [GPL v3 §§1, 6](https://spdx.org/licenses/GPL-3.0-or-later.html)
4. Bundling Windows SDK files, MSVC runtime files, or RetroArch itself separately brings the terms of those products into scope. This build uses the static MSVC CRT (`/MT`). Check the license and redistribution terms for the Visual Studio installation used to build any binary containing Microsoft code. If a RetroArch binary is distributed alongside the core, comply separately with the GPL and Corresponding Source obligations for that binary. [Microsoft Visual C++ redistribution](https://learn.microsoft.com/en-us/cpp/windows/redistributing-visual-cpp-files) · [RetroArch COPYING](https://github.com/libretro/RetroArch/blob/v1.22.2/COPYING)
