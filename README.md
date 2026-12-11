# Prompt Airlock

한국어 업무 문서를 외부 언어모델에 보내기 전에 검사하는 게이트웨이입니다. 예를 들어 직원이 계약서의 납품 수량을 물으면, 계약에 필요한 값은 남기고 직원 이메일은 가명으로 바꿔 보냅니다. 외부 모델의 답을 검사한 뒤 같은 요청에서 쓴 가명만 원래 값으로 돌려줍니다. 기관 정책에 따라 확인을 요청하거나 전송을 차단합니다.

학생의 학습과 교육을 위해 시작한 프로젝트입니다.

[최종 발표](https://robinhood0107.github.io/prompt-airlock-webslide/final-presentation/) | [합성 문서 시연](https://robinhood0107.github.io/prompt-airlock-webslide/final-presentation/#documents) | [로컬 실행](#빠른-시작) | [검수 점수](#검수-점수와-범위)

## 사용 화면과 흐름

1. 직원이 채팅에 문서를 첨부하고 업무에 필요한 값을 묻습니다.
2. 게이트웨이가 등록된 출처와 등급을 확인하고 문서에서 읽은 글과 질문을 검사합니다. 미리보기에서는 외부 모델 호출 없이 전송 예정 내용을 확인할 수 있습니다.
3. 정책이 허용하는 요청의 민감한 값만 가명으로 바꿉니다. 사용자 확인이 필요한 경우 전송을 보류하며, 기관이 차단한 요청은 승인으로 보낼 수 없습니다.
4. 받은 응답을 다시 검사하고 해당 요청에서 발급한 정확한 가명만 복원해 채팅에 표시합니다.

![합성 계약서를 첨부한 LibreChat 검수 화면](https://robinhood0107.github.io/prompt-airlock-webslide/final-presentation/media/briefing-reply.png)

지원 첨부와 파일 제한은 [문서 파일 입력](docs/file-input.md), 승인 화면 및 앱별 연결 범위는 [두 채팅 앱의 사용 절차](docs/chat-app-guide.md)에 있습니다.

## 시스템 구조

```text
채팅 앱 또는 HTTPS 클라이언트
             ↓ 질문과 첨부
Prompt Airlock Gateway (C++23) ↔ 문서 추출 프로세스
             ↕                  ↔ Vault (Rust, 요청별 대응표)
          외부 모델
```

게이트웨이는 국내 번호 형식 규칙과 한국어 개체명 인식으로 보호 대상을 찾습니다. 첨부 해석기를 별도 프로세스로 실행하며, 가명과 원래 값의 짝은 로컬 IPC로만 접근하는 Vault에 둡니다. 승인된 외부 전송에는 검사를 통과한 본문과 허용 필드를 사용합니다. 응답을 검사한 뒤 내부에서 복원하고 로컬 감사 기록을 남깁니다. [코드 구조](docs/structure.md)와 [설계 결정](docs/adr/README.md)

| 영역 | 구성 |
|---|---|
| 게이트웨이 | C++23, Boost.Asio와 Beast, OpenSSL |
| 한국어 탐지 | 형식 스캐너, utf8proc, ONNX Runtime |
| 복원 | Rust Vault, Protobuf, Windows Named Pipe 또는 Linux Unix 소켓 |
| 문서 | 별도 추출 실행 파일, PDFium 활성 빌드의 텍스트 PDF |
| 운영 | Docker Compose, 로컬 콘솔, 선택형 LibreChat 또는 Open WebUI |

## 검수 점수와 범위

| 확인한 것 | 점수 | 시험 방법 |
|---|---:|---|
| 가명 복원 | 200/200 | 합성 업무 4종을 50건씩 구성해 미리 위치를 지정한 이메일과 전화번호의 복원 결과를 원래 값과 대조했습니다. |
| 전송 기록의 합성 이메일 원문 발견 | 0/26 | 실제 제공자 기록 14건, 모의 제공자 기록 12건의 본문을 검사했습니다. |
| 동시 사용 때 복원과 요청별 격리 | 100/100 | 모의 모델과 연결한 동시 세션 4개에서 각 답변이 해당 요청의 값만 복원했는지 확인했습니다. |
| 첨부 문서 질의 응답 | 6/6 | TXT, 텍스트 PDF, DOCX, XLSX, HWPX, HWP 5.0의 합성 샘플 답을 기준값과 비교했습니다. |

각 수치는 표에 적힌 합성 표본과 시험 조건에 해당합니다. [복원 시험](https://github.com/robinhood0107/PromptAirlock/issues/322), [전송 검수](https://github.com/robinhood0107/PromptAirlock/issues/338), [동시 요청](https://github.com/robinhood0107/PromptAirlock/issues/316), [첨부 질의](https://github.com/robinhood0107/PromptAirlock/issues/359)

## 빠른 시작

처음에는 [네이티브 빌드](#네이티브-빌드와-시험)를 한 뒤 [로컬 모의 모델 연동](docs/local-mock-smoke.md)을 실행합니다. 외부 키 없이 정상 가명 복원, 금지 등급 차단, 전송 본문의 합성 이메일 원문 유무를 확인할 수 있습니다.

LibreChat 화면까지 한 번에 실행하려면 Linux amd64 Docker 호스트에서 Gateway, LibreChat, MongoDB를 한 Compose 프로젝트로 올립니다. 먼저 [출처 자격, 인증서, 로컬 설정 준비](deploy/librechat/README.md#로컬-시작)를 완료합니다. 검증한 Linux 빌드를 설치 묶음으로 패키징하면 아래 명령으로 같은 저장소에서 실행할 수 있습니다.

```bash
# 저장소 루트에서 실행합니다.
build="$HOME/.cache/prompt-airlock/main/linux-gcc14"
bash deploy/native/linux/package.sh "$build" "$PWD/deploy/gateway/dist"
cd deploy/librechat
docker compose -p librechat-local config --quiet
docker compose -p librechat-local build gateway
docker compose -p librechat-local pull api mongodb
docker compose -p librechat-local up --pull never -d
docker compose -p librechat-local ps
```

같은 호스트에서 `http://127.0.0.1:3080`을 엽니다. 첫 계정을 등록한 뒤 등록을 닫는 절차, 볼륨과 종료 방법은 [Compose 안내](deploy/librechat/README.md)에 있습니다. 공개 저장소의 이미지를 바로 받으려면 승인된 Gateway 이미지의 digest가 필요합니다. [Docker Hub 이미지 사용 절차](deploy/librechat/README.md#고정-이미지로-실행)

텍스트 PDF를 받아야 하면 [PDFium 빌드와 묶음 안내](tools/pdfium/README.md)의 고정 패키지로 Gateway를 빌드합니다. 설치 묶음은 PDFium 고지와 manifest도 검사합니다. 빌드 캐시의 경로와 별도로 고지를 포함한 패키지를 넘길 때는 `package.sh`의 세 번째 인자로 그 패키지 폴더를 지정합니다. [설치 묶음 안내](deploy/native/README.md)

## 배포와 접근 통제

전용 Linux amd64 호스트 또는 VM에서 로컬 연결로 먼저 운영합니다. 앱, Gateway, MongoDB는 루프백 주소에 두고, 원격 사용이 필요하면 승인한 내부 접근 경로와 사용자 인증을 별도로 준비합니다. Docker 권한, 앱 계정, 운영 자격, 원문을 저장할 수 있는 볼륨과 감사 기록을 각각 통제합니다. [호스트 배포 전 확인](deploy/librechat/README.md#배포-전-접근-통제)

## 구성

| 경로 | 내용 |
|---|---|
| `src/`, `include/` | C++23 Gateway |
| `vault/` | 별도 프로세스의 Rust Secure Mapping Vault |
| `proto/` | Gateway와 Vault 사이 IPC 정의 |
| `tests/` | 단위, 통합, 속성, 퍼즈 시험 |
| `cmake/`, `tools/` | 빌드 설정과 개발 wrapper |
| `spikes/` | 사전 실험 코드, 제품 빌드에 포함하지 않음 |

## 네이티브 빌드와 시험

Docker 없이 C++23 Gateway와 Rust Vault를 빌드하고 시험할 수 있습니다. 새 PC에서는 저장소를 복제한 뒤 저장소 루트에서 아래 OS별 도구를 준비합니다.

```bash
git clone https://github.com/robinhood0107/PromptAirlock.git
cd PromptAirlock
```

### 새 Windows/Ubuntu 개발 환경

Windows에는 Visual Studio 2022 Community 또는 Build Tools의 Desktop development with C++ workload, Windows SDK, LLVM clang-cl이 필요합니다. Ubuntu/WSL에서는 GCC 14와 g++-14를 사용하며 sanitizer/fuzz preset에는 clang++-23도 필요합니다. 두 OS 모두 CMake 3.28 이상, Ninja, Git, Rust stable과 Cargo가 필요합니다. 도구는 각 공급자의 공식 설치 안내로 준비하고, 이 저장소의 빌드 wrapper에 시스템 PATH 변경은 필요하지 않습니다.

vcpkg manifest와 Cargo.lock이 의존성 판을 고정합니다. 아래 절차는 공식 vcpkg 저장소를 사용하고 이 저장소의 baseline `19780d9cdf84d0944cf9a318666703b89ab6629c`로 checkout합니다. bootstrap telemetry는 끄며 `VCPKG_ROOT`는 현재 터미널 세션에만 설정합니다.

빌드에 사용한 환경은 Visual Studio Community 2022 17.14, Ubuntu WSL의 GCC 14, Rust 1.99.0입니다. 두 환경에서 CMake, Ninja와 고정 vcpkg baseline을 사용했습니다. 새 호스트에서는 동일한 의존성과 설정으로 설치 및 합성 요청을 다시 확인합니다.

### Windows

새 사용자에게는 관리자 소유 기본 경로 대신 쓰기 가능한 사용자 디렉터리를 권합니다. 같은 PowerShell 창에서 vcpkg를 준비하고 configure/build/ctest를 실행합니다.

```powershell
$env:VCPKG_ROOT = Join-Path $HOME 'src\PromptAirlock\vcpkg'
if (-not (Test-Path (Join-Path $env:VCPKG_ROOT '.git'))) {
  New-Item -ItemType Directory -Force -Path (Split-Path $env:VCPKG_ROOT) | Out-Null
  git clone https://github.com/microsoft/vcpkg.git $env:VCPKG_ROOT
}
git -C $env:VCPKG_ROOT checkout 19780d9cdf84d0944cf9a318666703b89ab6629c
& (Join-Path $env:VCPKG_ROOT 'bootstrap-vcpkg.bat') -disableMetrics
git -C $env:VCPKG_ROOT rev-parse HEAD

tools\win-dev.cmd cmake --preset win-debug
tools\win-dev.cmd cmake --build --preset win-debug --parallel 4
tools\win-dev.cmd ctest --preset win-debug
```

전체 workflow를 쓸 때는 다음 명령 하나로 configure/build/ctest를 실행합니다.

```powershell
tools\win-dev.cmd cmake --workflow --preset win-debug
```

wrapper는 Visual Studio 2022 x64 환경을 현재 프로세스에만 설정하고 VCPKG_ROOT를 보존합니다. Visual Studio Open Folder UI는 preset을 표시하지만 이 문서의 검증은 CLI로 했으며 IDE 화면은 실행하지 않았습니다.

### Ubuntu Linux 또는 WSL

Ubuntu WSL login shell에서 vcpkg baseline과 C++ 도구를 준비한 뒤 같은 저장소 루트에서 build/test를 실행합니다. WSL vcpkg는 사용자 홈 아래의 checkout을 사용합니다.

```bash
export VCPKG_ROOT="$HOME/dev/vcpkg"
if [ ! -d "$VCPKG_ROOT/.git" ]; then
  mkdir -p "$HOME/dev"
  git clone https://github.com/microsoft/vcpkg.git "$VCPKG_ROOT"
fi
git -C "$VCPKG_ROOT" checkout 19780d9cdf84d0944cf9a318666703b89ab6629c
"$VCPKG_ROOT/bootstrap-vcpkg.sh" -disableMetrics
git -C "$VCPKG_ROOT" rev-parse HEAD

tools/wsl-dev.sh cmake --preset linux-gcc14
tools/wsl-dev.sh cmake --build --preset linux-gcc14 --parallel 4
tools/wsl-dev.sh ctest --preset linux-gcc14
```

전체 workflow는 다음과 같습니다.

```bash
tools/wsl-dev.sh cmake --workflow --preset linux-gcc14
```

linux-clang-asan-ubsan, linux-clang-tsan, linux-clang-fuzz도 지원합니다. fuzz preset의 기본 길이는 대상마다 60초입니다. CTest에는 Rust Vault의 cargo test --locked가 포함됩니다. WSL wrapper는 login shell에서 실행하고 VCPKG_ROOT는 그 세션에만 적용합니다.

### 실행 파일과 첫 mock 요청

Windows win-debug 실행 파일은 build/win-debug/apps/prompt-airlock/prompt-airlock.exe와 같은 폴더의 prompt-airlock-extract.exe, build/win-debug/tools/mock-provider/mock-provider.exe입니다. WSL linux-gcc14 build root는 $HOME/.cache/prompt-airlock/main/linux-gcc14이고 Gateway와 mock 실행 파일은 apps/prompt-airlock/ 및 tools/mock-provider/ 아래에 있습니다.

보호된 합성 config, test CA, `request-auth.curl` 생성, 엄격한 TLS 확인, 첫 O 요청과 C 차단 절차는 [로컬 모의 모델 연동 안내](docs/local-mock-smoke.md)에 있습니다. 네이티브 설치 묶음과 WSL 사용자 서비스는 [로컬 설치 안내](deploy/native/README.md)를 참고합니다.

## 로컬 콘솔과 채팅 앱

시작은 위의 [네이티브 빌드와 시험](#네이티브-빌드와-시험)과 [로컬 mock 연동 가이드](docs/local-mock-smoke.md)를 따릅니다. 설치 묶음은 [로컬 설치 안내](deploy/native/README.md)를 확인하세요.

LibreChat과 Open WebUI의 선택형 연결, 사용 시나리오와 오류 보고는 [두 채팅 앱 연결과 사용](docs/chat-app-guide.md)에 있습니다. 두 앱의 지원 파일과 승인 동작이 다르므로 사용 전 해당 안내를 확인하세요. 여러 모델의 운영자 설정은 [중앙 모델 목록](docs/central-model-routing.md)을 참고하세요. 기본 LibreChat 배포와 데이터 보존은 [LibreChat 배포 안내](deploy/librechat/README.md), 다른 앱 연결은 [호환 앱 연결 안내](docs/compatible-chat-apps.md)를 따릅니다.

배포 전에는 [검증 안내](docs/verification.md)를 확인하고, 운영자는 [로컬 콘솔](docs/local-console.md)에서 미리보기와 관리자 조회를 사용합니다. 문서 처리 제한은 [문서 파일 입력](docs/file-input.md)에 있습니다.

## 라이선스

[AGPL-3.0-only](LICENSE)

기관 내 설치의 라이선스 정책은 [ADR 0024](docs/adr/0024-license-and-distribution.md)에 있습니다. 라이브러리와 모델의 고지는 [제3자 고지](THIRD_PARTY_NOTICES.md), 버전과 출처는 [의존성 목록](docs/dependencies.md)에서 확인할 수 있습니다.

Copyright (C) 2026 robinhood0107
