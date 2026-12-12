# Prompt Airlock

질문과 업무 문서를 외부 모델에 보내기 전에 검사하는 게이트웨이입니다. 예를 들어 납품 수량을 물으면 계약 정보는 남기고 이메일은 가명으로 바꿉니다. 답변을 받을 때는 같은 요청에서 발급한 가명만 복원합니다.

한국어 업무 문서의 전송 보호를 주제로 시작한 학생 프로젝트입니다.

[English](README.en.md) | [Docker로 실행](#빠른-시작) | [발표 자료](#보고서와-발표-자료)

## 기능 시연

![합성 계약서를 첨부한 LibreChat 검수 화면](https://robinhood0107.github.io/prompt-airlock-webslide/final-presentation/media/briefing-reply.png)

합성 계약서를 첨부해 계약 번호와 납품 수량을 묻는 화면입니다. 외부 모델을 호출하기 전 미리보기에서 전송 예정 내용을 볼 수 있습니다. 기관 정책에 따라 승인 요청을 띄우거나 전송을 차단합니다.

## 한눈에 보는 기능

| 기능 | 할 수 있는 일 |
|---|---|
| 질문과 첨부 | LibreChat에서 보낼 질문과 대화 이력을 검사합니다. TXT, 텍스트 PDF, DOCX, XLSX, HWPX, HWP 5.0을 읽습니다. |
| 미리보기와 승인 | 외부 호출 전에 가명화 결과를 확인합니다. 승인 요청은 전송을 보류하며 차단 판정은 승인으로 해제할 수 없습니다. |
| 답변 복원 | 답변을 다시 검사하고 요청에 속한 가명만 원래 값으로 바꿉니다. |
| 모델과 계정 | 운영자가 제공하는 중앙 모델을 기본으로 씁니다. 개인 키 기능을 켠 배포에서는 사용자가 자기 모델을 별도로 등록합니다. |
| 관리자 | 중앙 모델과 추론 강도, 출처 키, 허용 등급과 보호어를 관리합니다. 로컬 콘솔에서 설정 검사, 요약 통계와 감사 기록을 확인합니다. |

[채팅 앱과 첨부 사용법](docs/chat-app-guide.md) | [계정과 키 설정](docs/librechat-personal-accounts.md) | [로컬 운영 콘솔](docs/local-console.md)

## 빠른 시작

### NAS에서 Portainer로 실행

Docker Standalone과 Compose 2.24.2 이상이 필요합니다.

1. 기존 스택의 Editor에서 아래 Raw 파일을 열어 YAML 전체를 붙여넣습니다. 처음 설치하면 `Add stack → Web editor`를 사용합니다. [Compose Raw 파일](https://raw.githubusercontent.com/robinhood0107/PromptAirlock/main/deploy/librechat/compose.portainer.yaml)
2. 기존 스택은 이름과 저장 경로, 모델 자격을 유지합니다. 처음 설치하면 제공자 주소와 모델, API 키 또는 Vertex 서비스 계정 JSON을 입력합니다. [환경변수와 첫 계정 설정](deploy/librechat/portainer-nas.md)
3. 스택을 배포합니다. Gateway가 `healthy`로 바뀌면 LibreChat에 로그인해 합성 질문을 한 건 보냅니다. 다음 배포에서도 Gateway는 Docker Hub의 `latest`를 다시 받습니다.

### Docker 빠른 실행

1. 설정을 준비합니다

   Linux amd64 서버에 Docker Engine과 Compose v2가 필요합니다. `.env`, Gateway 설정, 인증서와 출처 토큰을 준비합니다. 첫 계정을 만들 때만 `ALLOW_REGISTRATION=true`를 사용합니다. [설정 파일 만드는 법](deploy/librechat/README.md#로컬-시작)
2. 빌드하고 실행합니다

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

3. 첫 계정을 만듭니다

   서버에서 `http://127.0.0.1:3080`을 엽니다. 다른 PC에서는 `ssh -N -L 3080:127.0.0.1:3080 사용자@서버주소`를 실행한 뒤 같은 주소를 엽니다. 계정을 만든 다음 `.env`의 `ALLOW_REGISTRATION`을 `false`로 바꾸고 아래 명령으로 앱을 다시 시작합니다. 로그인한 뒤 중앙 모델에 합성 질문을 보냅니다.

   ```bash
   docker compose -p librechat-local up --no-deps --force-recreate --pull never -d api
   ```


종료는 `docker compose -p librechat-local down`으로 합니다. 텍스트 PDF를 지원하려면 [PDFium 패키지](tools/pdfium/README.md)를 빌드에 연결합니다.

## 시스템 구조

```text
채팅 앱 또는 HTTPS 클라이언트
             ↓ 질문과 첨부
Prompt Airlock Gateway (C++23) ↔ 문서 추출 프로세스
             ↕                  ↔ Vault (Rust, 요청별 대응표)
          외부 모델
```

C++23 Gateway가 국내 번호 형식 규칙과 한국어 개체명 인식으로 보호 대상을 찾습니다. 파일은 별도 프로세스에서 읽고, 가명과 원래 값의 짝은 Rust Vault에 요청 단위로 보관합니다. 외부 모델에서 받은 답변은 검사와 복원을 거쳐 채팅으로 돌아갑니다. [구현 구조](docs/structure.md)

## 검수 점수와 범위

| 확인한 것 | 점수 | 시험 방법 |
|---|---:|---|
| 가명 복원 | 200/200 | 합성 업무 4종을 50건씩 구성해 미리 위치를 지정한 이메일과 전화번호의 복원 결과를 원래 값과 대조했습니다. |
| 전송 기록의 합성 이메일 원문 발견 | 0/26 | 실제 제공자 기록 14건, 모의 제공자 기록 12건의 본문을 검사했습니다. |
| 동시 사용 때 복원과 요청별 격리 | 100/100 | 모의 모델과 연결한 동시 세션 4개에서 각 답변이 해당 요청의 값만 복원했는지 확인했습니다. |
| 첨부 문서 질의 응답 | 6/6 | TXT, 텍스트 PDF, DOCX, XLSX, HWPX, HWP 5.0의 합성 샘플 답을 기준값과 비교했습니다. |

합성 자료로 실행한 시험입니다. [복원 시험](https://github.com/robinhood0107/PromptAirlock/issues/322), [전송 검수](https://github.com/robinhood0107/PromptAirlock/issues/338), [동시 요청](https://github.com/robinhood0107/PromptAirlock/issues/316), [첨부 질의](https://github.com/robinhood0107/PromptAirlock/issues/359)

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

## 배포와 접근 통제

일반 Linux 서버에서 운영할 때는 첫 계정을 만든 뒤 가입을 닫고, Gateway와 MongoDB에 외부에서 접속할 수 없는지 확인합니다. 운영 모델과 추론 강도는 중앙 설정에서 관리합니다.

[Linux 배포와 복구](deploy/librechat/README.md) | [중앙 모델 운영](docs/central-model-routing.md) | [다른 앱과 HTTPS API 연결](docs/compatible-chat-apps.md)

## 보고서와 발표 자료

| 자료 | 열기 |
|---|---|
| 사전보고서 | [LaTeX 보고서 PDF](https://robinhood0107.github.io/prompt-airlock-webslide/preliminary-report.pdf), [요약](https://robinhood0107.github.io/prompt-airlock-webslide/preliminary-report.md) |
| 월별 진행보고 | [9월 진행과 10월 계획](https://robinhood0107.github.io/prompt-airlock-webslide/2026-10/) |
| 중간 보고 | [슬라이드](https://robinhood0107.github.io/prompt-airlock-webslide/middle-presentation/), [대본](https://robinhood0107.github.io/prompt-airlock-webslide/middle-presentation/script.md), [영상과 화면 ZIP](https://robinhood0107.github.io/prompt-airlock-webslide/middle-presentation/media/presentation-offline.zip) |
| 기말 보고 | [슬라이드](https://robinhood0107.github.io/prompt-airlock-webslide/final-presentation/), [대본](https://robinhood0107.github.io/prompt-airlock-webslide/final-presentation/script.md), [영상과 화면 ZIP](https://robinhood0107.github.io/prompt-airlock-webslide/final-presentation/media/office-briefing-offline.zip) |
| 합성 문서 시연 | [발표에서 보기](https://robinhood0107.github.io/prompt-airlock-webslide/final-presentation/#documents), [MP4](https://robinhood0107.github.io/prompt-airlock-webslide/final-presentation/media/office-briefing.mp4), [WebM](https://robinhood0107.github.io/prompt-airlock-webslide/final-presentation/media/office-briefing.webm), [Docker 시연 안내](https://robinhood0107.github.io/prompt-airlock-webslide/final-presentation/docker-demo.md) |

사전보고서는 정책 문서 2건, 연구·평가 논문 6건, 공식 구현 문서 2건을 비교했습니다. 발표에 사용한 그림과 재현 자료는 [산출물 저장소](https://github.com/robinhood0107/prompt-airlock-webslide)에 있습니다.

## 라이선스

[AGPL-3.0-only](LICENSE)

기관 내 설치의 라이선스 정책은 [ADR 0024](docs/adr/0024-license-and-distribution.md)에 있습니다. 라이브러리와 모델의 고지는 [제3자 고지](THIRD_PARTY_NOTICES.md), 버전과 출처는 [의존성 목록](docs/dependencies.md)에서 확인할 수 있습니다.

Copyright (C) 2026 robinhood0107
