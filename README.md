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

### Linux에서 Docker로 실행

Linux amd64에서 Docker Engine과 Compose 2.24.2 이상을 사용합니다. 아래 단일 YAML은 LibreChat, MongoDB와 Docker Hub의 Prompt Airlock `latest`를 실행합니다. [Compose YAML](https://raw.githubusercontent.com/robinhood0107/PromptAirlock/main/deploy/librechat/compose.portainer.yaml) | [환경변수 샘플](deploy/librechat/portainer.env.example)

1. 처음 설치할 때 Compose와 환경변수 샘플을 받습니다. 기존 설치는 사용 중인 디렉터리와 `.env`를 유지합니다.

   ```bash
   mkdir -p prompt-airlock
   cd prompt-airlock
   umask 077
   base=https://raw.githubusercontent.com/robinhood0107/PromptAirlock/main/deploy/librechat
   curl -fsSL "$base/compose.portainer.yaml" -o compose.yaml
   if [ ! -e .env ]; then curl -fsSL "$base/portainer.env.example" -o .env; fi
   chmod 600 .env
   ```

2. `.env`에 제공자 URL, 모델 ID, 인증값을 넣습니다. Vertex 서비스 계정 예시에서는 `PROJECT_ID`와 `MODEL_ID`를 바꾸고 `PA_VERTEX_JSON`을 채웁니다. CLI에서 입력할 때는 JSON을 한 줄로 만들고 전체를 작은따옴표로 감쌉니다. API 키를 쓰려면 URL, 모델, 규격을 제공자에 맞추고 `PA_PROVIDER_API_KEY`를 사용합니다. 새 설치의 첫 가입에만 `ALLOW_REGISTRATION=true`를 둡니다. [변수별 입력값과 자격 설정](deploy/librechat/portainer-nas.md#2-portainer에-스택을-등록합니다)

   `PA_DATA_ROOT`를 비우면 Docker 볼륨에 계정과 대화를 저장합니다. 웹 포트 기본값은 `3080`이고, `PA_WEB_BIND_IP`를 비우면 서버의 `127.0.0.1`에서만 접속할 수 있습니다. 외부 제공자를 연결할 때는 합성 질문으로 먼저 확인합니다.

3. 구성을 확인하고 실행합니다.

   ```bash
   docker compose config --quiet
   docker compose up -d
   docker compose ps
   ```

   기본 설정은 `http://127.0.0.1:3080`에서 열립니다. 첫 계정을 만든 뒤 `.env`에서 `ALLOW_REGISTRATION=false`로 바꾸고 `docker compose up -d`를 실행합니다.

### NAS에서 Portainer로 실행

기존 스택에서는 Editor에 같은 [Raw YAML](https://raw.githubusercontent.com/robinhood0107/PromptAirlock/main/deploy/librechat/compose.portainer.yaml)을 붙여넣고 이름, 저장 경로와 환경변수를 유지합니다. 새 스택은 `Add stack → Web editor`에서 등록합니다. [Portainer 설치 순서](deploy/librechat/portainer-nas.md)

### 게이트웨이 설정을 YAML로 관리

[게이트웨이 설정 예제](deploy/librechat/gateway.settings.example.yaml)를 `gateway.settings.yaml`로 복사합니다. `x-prompt-airlock.provider`에 제공자 URL, 모델 ID와 호출 규격을 적고, `internal_terms`와 `origins`에서 보호어와 출처 등급을 정합니다. 인증값은 예제의 `credential_file`이 가리키는 파일에 둡니다.

`deploy/librechat/`에서 `node render-gateway-config.mjs`로 설정을 만든 뒤, 아래 절차대로 기본 Compose에 운영 YAML을 함께 적용합니다. [운영 YAML 적용법](deploy/librechat/README.md#yaml로-게이트웨이-설정-관리) | [Docker 시연 안내](https://robinhood0107.github.io/prompt-airlock-webslide/final-presentation/docker-demo.md)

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
| 사전보고서 | [LaTeX 보고서 PDF](https://robinhood0107.github.io/prompt-airlock-webslide/preliminary-report.pdf) |
| 월별 진행보고 | [9월 진행과 10월 계획](https://robinhood0107.github.io/prompt-airlock-webslide/2026-10/) |
| 중간 보고 | [슬라이드](https://robinhood0107.github.io/prompt-airlock-webslide/middle-presentation/) |
| 기말 보고 | [슬라이드](https://robinhood0107.github.io/prompt-airlock-webslide/final-presentation/) |
| 합성 문서 시연 | [발표에서 보기](https://robinhood0107.github.io/prompt-airlock-webslide/final-presentation/#documents) |

## 라이선스

[AGPL-3.0-only](LICENSE)

기관 내 설치의 라이선스 정책은 [ADR 0024](docs/adr/0024-license-and-distribution.md)에 있습니다. 라이브러리와 모델의 고지는 [제3자 고지](THIRD_PARTY_NOTICES.md), 버전과 출처는 [의존성 목록](docs/dependencies.md)에서 확인할 수 있습니다.

Copyright (C) 2026 robinhood0107
