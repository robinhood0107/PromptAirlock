# Prompt Airlock

한국어 업무 문서를 외부 언어모델에 보내기 전에 검사하는 게이트웨이입니다. 예를 들어 직원이 계약서의 납품 수량을 물으면, 계약에 필요한 값은 남기고 직원 이메일은 가명으로 바꿔 보냅니다. 외부 모델의 답을 검사한 뒤 같은 요청에서 쓴 가명만 원래 값으로 돌려줍니다. 기관 정책에 따라 확인을 요청하거나 전송을 차단합니다.

학생의 학습과 교육을 위해 시작한 프로젝트입니다.

[로컬 실행](#빠른-시작) | [배포 절차](#배포와-접근-통제) | [보고서와 발표 자료](#보고서와-발표-자료) | [검수 점수](#검수-점수와-범위)

[English](README.en.md)

## 보고서와 발표 자료

| 자료 | 열기 |
|---|---|
| 사전보고서 | [LaTeX 보고서 PDF](https://robinhood0107.github.io/prompt-airlock-webslide/preliminary-report.pdf), [요약](https://robinhood0107.github.io/prompt-airlock-webslide/preliminary-report.md) |
| 월별 진행보고 | [9월 진행과 10월 계획](https://robinhood0107.github.io/prompt-airlock-webslide/2026-10/) |
| 중간 보고 | [슬라이드](https://robinhood0107.github.io/prompt-airlock-webslide/middle-presentation/), [대본](https://robinhood0107.github.io/prompt-airlock-webslide/middle-presentation/script.md), [영상과 화면 ZIP](https://robinhood0107.github.io/prompt-airlock-webslide/middle-presentation/media/presentation-offline.zip) |
| 기말 보고 | [슬라이드](https://robinhood0107.github.io/prompt-airlock-webslide/final-presentation/), [대본](https://robinhood0107.github.io/prompt-airlock-webslide/final-presentation/script.md), [영상과 화면 ZIP](https://robinhood0107.github.io/prompt-airlock-webslide/final-presentation/media/office-briefing-offline.zip) |
| 합성 문서 시연 | [발표에서 보기](https://robinhood0107.github.io/prompt-airlock-webslide/final-presentation/#documents), [MP4](https://robinhood0107.github.io/prompt-airlock-webslide/final-presentation/media/office-briefing.mp4), [WebM](https://robinhood0107.github.io/prompt-airlock-webslide/final-presentation/media/office-briefing.webm), [Docker 시연 안내](https://robinhood0107.github.io/prompt-airlock-webslide/final-presentation/docker-demo.md) |

사전보고서는 정책 문서 2건, 연구·평가 논문 6건, 공식 구현 문서 2건을 비교했습니다. 조사에서 제안한 전송 정책 검사, 한국어 민감정보 탐지, 요청별 가명화와 응답 복원을 이 프로젝트에서 구현하고 검증했습니다. [발표 자료 목록](https://robinhood0107.github.io/prompt-airlock-webslide/)과 [산출물 저장소](https://github.com/robinhood0107/prompt-airlock-webslide)에서 그림, 영상과 재현 자료를 찾아볼 수 있습니다.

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

| 목적 | 시작할 곳 | 성공 확인 |
|---|---|---|
| LibreChat을 Docker로 열기 | [Docker 빠른 실행](#docker-빠른-실행) | 로그인 화면이 열리고 중앙 모델이 표시됩니다. |
| NAS의 Portainer에서 실행 | [Portainer 단일 스택](deploy/librechat/README.md#portainer-단일-스택) | `PA_DATA_ROOT` 아래에 모델과 데이터 폴더를 두고 Compose 파일 하나로 기동합니다. |
| Windows에서 소스 빌드 | [Windows](#windows) | CTest가 끝나고 실행 파일이 생깁니다. |
| Ubuntu 또는 WSL에서 소스 빌드 | [Ubuntu Linux 또는 WSL](#ubuntu-linux-또는-wsl) | CTest가 끝나고 실행 파일이 생깁니다. |
| API 키 없이 실제 보호 흐름 시험 | [로컬 모의 모델 연동](docs/local-mock-smoke.md) | 합성 연락처가 답변에서는 복원되고 모의 모델 수신에는 원문이 없습니다. |

### Docker 빠른 실행

1. 실행 환경과 설정 준비

   Linux amd64에 Docker와 Compose v2가 필요합니다. `.env`, Gateway 설정, 인증서와 출처 토큰을 준비합니다. 첫 계정을 만들 때만 `ALLOW_REGISTRATION=true`를 사용합니다. [설정 파일 만드는 법](deploy/librechat/README.md#로컬-시작)
2. 빌드하고 실행

   [Ubuntu 빌드](#ubuntu-linux-또는-wsl)가 끝나면 저장소 루트에서 아래 명령을 실행합니다. 승인된 이미지가 이미 있다면 [레지스트리에서 받아 실행하는 방법](deploy/librechat/README.md#고정-이미지로-실행)으로 넘어갑니다.

   ```bash
   build="$HOME/.cache/prompt-airlock/main/linux-gcc14"
   bash deploy/native/linux/package.sh "$build" "$PWD/deploy/gateway/dist"
   cd deploy/librechat
   docker compose -p librechat-local config --quiet
   docker compose -p librechat-local build gateway
   docker compose -p librechat-local pull api mongodb
   docker compose -p librechat-local up --pull never -d
   docker compose -p librechat-local ps
   ```

3. 첫 계정 만들기

   같은 호스트에서 `http://127.0.0.1:3080`을 열면 가입 화면을 볼 수 있습니다. 계정을 만든 다음 `.env`의 `ALLOW_REGISTRATION`을 `false`로 바꾸고 아래 명령으로 앱을 다시 시작합니다. 로그인한 뒤 중앙 모델에 합성 질문을 보냅니다.

   ```bash
   docker compose -p librechat-local up --no-deps --force-recreate --pull never -d api
   ```

| 다음 작업 | 방법 |
|---|---|
| 텍스트 PDF 켜기 | [고정 PDFium 패키지](tools/pdfium/README.md)로 빌드합니다. 패키징할 때 고지 폴더를 세 번째 인자로 전달합니다. |
| 상태 확인 | `docker compose -p librechat-local ps`를 실행합니다. |
| 종료 | `docker compose -p librechat-local down`을 실행합니다. 계정과 대화 볼륨은 보존합니다. |
| 개인 키 연결 추가 | [LibreChat 개인 키 설치 및 사용](docs/librechat-personal-accounts.md)을 따릅니다. |

## 배포와 접근 통제

1. 전용 Linux amd64 호스트나 VM에서 [Docker 빠른 실행](#docker-빠른-실행)으로 시작합니다.
2. Prompt Airlock은 `:latest`를 씁니다. LibreChat, MongoDB와 빌드 입력은 버전을 고정합니다. 내려받은 이미지의 digest 기록과 Docker Scout 검사는 [배포 전 확인](deploy/librechat/README.md#배포-전-확인)에 정리했습니다.
3. 계정 등록을 닫고 외부망에서 Gateway와 MongoDB에 직접 닿지 않는지 확인합니다. 원격 사용자는 승인된 내부 경로로 앱에 접속합니다. [호스트 배포 전 확인](deploy/librechat/README.md#배포-전-접근-통제)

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

1. 빌드 도구 준비

| 환경 | 필요한 도구 |
|---|---|
| Windows | Visual Studio 2022 또는 Build Tools의 `Desktop development with C++`, Windows SDK, LLVM clang-cl |
| Ubuntu / WSL | GCC 14, g++-14. Sanitizer와 퍼즈 시험에는 clang++-23 |
| 공통 | Git, CMake 3.28 이상, Ninja, Rust와 Cargo. Rust 버전은 [vault/rust-toolchain.toml](vault/rust-toolchain.toml) 기준 |

2. 저장소 내려받기

   같은 터미널에서 빌드까지 이어갑니다.

   ```bash
   git clone https://github.com/robinhood0107/PromptAirlock.git
   cd PromptAirlock
   ```

3. 빌드와 시험

   [Windows](#windows) 또는 [Ubuntu Linux 또는 WSL](#ubuntu-linux-또는-wsl) 명령을 실행합니다. vcpkg 버전 고정부터 빌드와 CTest까지 한 번에 진행합니다.

### Windows

Windows에서는 PowerShell을 사용합니다.

```powershell
$env:VCPKG_ROOT = Join-Path $HOME 'src\PromptAirlock\vcpkg'
if (-not (Test-Path (Join-Path $env:VCPKG_ROOT '.git'))) {
  New-Item -ItemType Directory -Force -Path (Split-Path $env:VCPKG_ROOT) | Out-Null
  git clone https://github.com/microsoft/vcpkg.git $env:VCPKG_ROOT
}
git -C $env:VCPKG_ROOT checkout 19780d9cdf84d0944cf9a318666703b89ab6629c
& (Join-Path $env:VCPKG_ROOT 'bootstrap-vcpkg.bat') -disableMetrics
git -C $env:VCPKG_ROOT rev-parse HEAD

tools\win-dev.cmd cmake --workflow --preset win-debug
```

CTest 실패가 0건이면 `build/win-debug/apps/prompt-airlock/prompt-airlock.exe`가 준비된 상태입니다.

### Ubuntu Linux 또는 WSL

Ubuntu 로그인 셸에서 실행합니다.

```bash
export VCPKG_ROOT="$HOME/dev/vcpkg"
if [ ! -d "$VCPKG_ROOT/.git" ]; then
  mkdir -p "$HOME/dev"
  git clone https://github.com/microsoft/vcpkg.git "$VCPKG_ROOT"
fi
git -C "$VCPKG_ROOT" checkout 19780d9cdf84d0944cf9a318666703b89ab6629c
"$VCPKG_ROOT/bootstrap-vcpkg.sh" -disableMetrics
git -C "$VCPKG_ROOT" rev-parse HEAD

tools/wsl-dev.sh cmake --workflow --preset linux-gcc14
```

CTest 실패가 0건이면 `$HOME/.cache/prompt-airlock/main/linux-gcc14/apps/prompt-airlock/prompt-airlock`이 준비된 상태입니다.

### 첫 요청

1. [모의 모델 튜토리얼](docs/local-mock-smoke.md)에서 사용하는 OS를 고릅니다.
2. 테스트 CA와 합성 설정을 만든 뒤 Gateway를 시작합니다.
3. 일반 요청과 차단 요청을 한 번씩 보냅니다. 안내에 적힌 응답과 모의 호출 수가 일치하면 준비가 끝납니다. [설치 안내](deploy/native/README.md)

## 로컬 콘솔과 채팅 앱

| 하려는 일 | 안내 |
|---|---|
| 첨부 질문과 전송 승인 | [LibreChat과 Open WebUI](docs/chat-app-guide.md) |
| 외부 모델 호출 없이 결과 확인 | [로컬 미리보기](docs/local-console.md#미리보기) |
| 파일 형식과 용량 확인 | [문서 입력](docs/file-input.md) |
| 별도 채팅 앱 연결 | [호환 앱 연결](docs/compatible-chat-apps.md) |
| 배포 후보 확인 | [검증 절차](docs/verification.md) |

## 사용자와 관리자 기능

LibreChat이 기본 채팅 화면입니다. 관리자가 제공한 중앙 모델은 사용자가 개인 API 키를 등록하지 않아도 쓸 수 있습니다.

1. 로그인하고 모델 메뉴에서 중앙 모델을 고릅니다. 개인 모델은 키 등록 후 목록에 표시됩니다. [개인 키 등록](docs/librechat-personal-accounts.md#사용자)
2. 질문을 쓰고 필요하면 문서를 첨부합니다.
3. 확인 창이 뜨면 보낼 내용을 살펴봅니다. 승인하면 전송하고, 내용을 바꾸거나 취소할 수도 있습니다.

| 사용자 기능 | 동작 |
|---|---|
| 보호 대화 | 질문과 보내는 대화 이력을 검사하고 민감한 값을 가명화합니다. 같은 요청에서 확인된 가명은 답변에서 복원합니다. |
| 문서 첨부 | 지원 파일을 별도로 읽고 글 전체를 검사합니다. 형식, 용량과 모드의 차이는 [문서 입력](docs/file-input.md)에서 확인합니다. |
| 미리보기 | 모델 호출 없이 가명화 결과와 판정을 확인합니다. [미리보기 절차](docs/local-console.md#미리보기) |
| 확인과 차단 | 승인해야 하는 요청은 대기하고, 허용되지 않는 등급이나 정보는 막습니다. 채팅 화면의 승인, 취소와 수정은 [승인 연동](docs/approval-integration.md)에 설명합니다. |
| 모델 선택 | 운영자 중앙 모델과 개인 키 모델을 별개로 제공합니다. 개인 키를 등록하거나 삭제하는 방법은 [사용자 안내](docs/librechat-personal-accounts.md#사용자)에 있습니다. |

| 관리자 기능 | 설정과 검증 |
|---|---|
| 계정과 역할 | LibreChat 로그인 및 등록, 계정 접근 종료와 키 폐기. [계정 관리](docs/librechat-personal-accounts.md#관리자) |
| 중앙 모델과 추론 강도 | 운영자 자격으로 모델을 준비해 검사한 목록을 게시합니다. 로컬 실행 모델의 추론 강도도 운영 설정으로 지정합니다. [모델 운영](docs/central-model-routing.md) |
| 출처와 보호 범위 | 등록 출처 토큰의 발급과 폐기, 등급 설정, 기관 보호어 및 기관 번호 판정을 관리합니다. [출처 관리](docs/local-console.md#출처-키-관리), [판정 설계](docs/adr/0027-institution-policy-pack.md) |
| 로컬 운영 명령 | `check`로 설정과 TLS 재료를 확인하고 `stats`로 요약합니다. `policy suggest`로 기관 보호어 후보를 확인합니다. [운영 콘솔](docs/local-console.md) |
| 다른 앱과 직접 API | HTTPS 기반 채팅, 미리보기, 승인 규격을 제공합니다. [앱 연결](docs/compatible-chat-apps.md), [API 연동](docs/approval-integration.md) |
| 감사와 보존 | 권한 있는 로컬 관리자 출처에서 통계와 제한된 전송 이력을 확인합니다. 앱의 원문 보관과 감사의 보관 범위는 각각 통제합니다. [감사와 운영](docs/adr/0021-audit-and-operations.md), [백업과 복구](deploy/librechat/README.md#저장-보존-백업과-복구) |
| 제공자 자격과 장애 | 정적 키와 만료 토큰의 교체, 제한된 재시도, 인증·할당량 오류를 관리합니다. [자격 운영](docs/provider-credential-operations.md) |
| 배포 선택 | 기본 LibreChat Compose, 텍스트 전용 Open WebUI 승인 연결, 네이티브 콘솔을 지원합니다. 이미지, 런타임 입력 및 데이터 볼륨을 분리합니다. [배포 안내](deploy/librechat/README.md), [설치 묶음](deploy/native/README.md) |

### 관리자가 중앙 모델을 추가하는 순서

1. 게이트웨이의 `provider.model`에 실제 모델 ID를 넣습니다. 키와 만료 토큰은 [보호된 자격 파일](docs/provider-credential-operations.md)에 둡니다.
2. 허용 정책을 설정한 뒤 `prompt-airlock check CONFIG.json`을 실행하고 합성 요청을 한 건 보냅니다.
3. [중앙 모델 목록](docs/central-model-routing.md#모델-목록과-갱신)에 모델 별칭과 게이트웨이 주소를 등록합니다. 로컬 실행 모델의 추론 강도는 [중앙 설정](docs/central-model-routing.md#중앙-파일에서-추론-강도-바꾸기)에서 바꿉니다.
4. 개인 키를 넣지 않은 일반 계정으로 로그인해 모델이 보이고 응답하는지 확인합니다.

## 라이선스

[AGPL-3.0-only](LICENSE)

기관 내 설치의 라이선스 정책은 [ADR 0024](docs/adr/0024-license-and-distribution.md)에 있습니다. 라이브러리와 모델의 고지는 [제3자 고지](THIRD_PARTY_NOTICES.md), 버전과 출처는 [의존성 목록](docs/dependencies.md)에서 확인할 수 있습니다.

Copyright (C) 2026 robinhood0107
