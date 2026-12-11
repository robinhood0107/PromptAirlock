# LibreChat 개인 키와 계정 관리

중앙 모델은 운영자가 준비하며 개인 키를 등록한 적 없는 계정에서도 사용할 수 있습니다. 개인 연결은 LibreChat의 별도 항목에서 로그인 계정이 등록한 제공자 자격을 사용합니다. 개인 연결의 실패는 해당 연결에서 처리합니다.

## 사용자

1. 로그인합니다. 중앙 모델은 모델 메뉴의 `Prompt Airlock Approval`에 있습니다.
2. 개인 모델을 쓸 때는 Personal 항목 옆의 `Set API Key`에서 키를 저장합니다. 새로고침하면 같은 항목에 운영자가 허용한 모델만 표시됩니다.
3. 합성 질문으로 응답을 확인합니다. 키를 바꾸거나 지우는 메뉴는 설정 → API 키입니다. 이전 키로 대기하던 요청은 취소됩니다.

| 개인 연결 항목 | 목록과 자격 |
|---|---|
| Personal Chat | Chat Completions 규격의 API 키와 모델 목록 |
| Personal Content | Generate Content 규격의 API 키와 생성 가능 모델 목록 |
| Personal Messages | Messages 규격의 API 키와 모델 목록 |
| Personal Cloud | 운영자가 허용한 모델 후보. 실제 생성 권한은 연결한 계정과 프로젝트에서 확인 |

앱을 재기동했다면 승인 표지의 유효 시간이 지나도록 5분 기다린 뒤 새 대화를 시작합니다.

## 관리자

| 업무 | 방법 |
|---|---|
| 계정 만들기 | 아래 명령으로 보호된 호스트에서 계정을 한 명씩 추가합니다. 웹 등록은 `ALLOW_REGISTRATION=false`로 유지합니다. |
| 사용자 승인과 퇴사 | 사람별 로컬 계정을 사용합니다. 관리와 일반 채팅 권한을 분리합니다. 퇴사 시 앱 접근을 해제하고 세션을 무효화하며 개인 키를 삭제합니다. 제공자에서 키를 폐기하고 원문 보관 방침에 따라 대화와 파일을 정리합니다. |
| 중앙 모델 | [중앙 모델 목록과 추론 설정](central-model-routing.md)에서 고정 Gateway 경로, 별칭, 공개할 모델을 관리합니다. 키 발급, 폐기 및 갱신은 [출처 키 관리](local-console.md#출처-키-관리)와 [제공자 자격 운영](provider-credential-operations.md)을 따릅니다. |
| 개인 연결 허용 | 서버 운영자가 보호된 프로필 파일에 HTTPS 주소, 전송 규격, 후보 모델을 등록합니다. 사용자의 입력은 키로 제한합니다. 제공자 주소나 연결 자격을 채팅 본문에 넣지 않습니다. |
| 보존과 복구 | LibreChat DB에는 계정, 암호화된 사용자 키, 대화가 있고 앱 업로드에는 첨부 원본이 남을 수 있습니다. DB와 키 암호화 설정을 접근이 분리된 위치에서 보호하고, 암호화 백업에서 복구를 실제로 확인합니다. |

```bash
docker compose exec api npm run create-user -- staff@example.test "Staff Member" staff
docker compose exec api npm run reset-password
```

첫 명령은 계정 추가, 둘째는 기존 계정의 암호 초기화입니다. 명령 실행 전 운영 프로젝트 이름과 Compose 파일을 맞춥니다. 공용 출처 토큰 및 제공자 키는 운영 입력 폴더에서 관리합니다.

## 로컬 Compose 구성

기본 [LibreChat Compose](../deploy/librechat/README.md)의 MongoDB와 중앙 Gateway를 유지합니다. [개인 키 구성을 추가하는 Compose](../deploy/librechat/compose.personal.yaml)는 개인 Gateway를 하나 추가합니다. 개발과 합성 검수에서 사용한 단일 설치의 로컬 계정을 기준으로 합니다. 테넌트 분리, SSO 계정의 수명 관리와 여러 앱 프로세스의 운영 검증은 별도입니다.

1. LibreChat v0.8.9 소스를 준비하고 `approval.patch`를 적용합니다. 그다음 아래 명령으로 개인 키용 이미지를 만듭니다. [소스 준비와 승인 패치](../examples/librechat/README.md)

```bash
git -C "$source_dir" -c core.autocrlf=false apply --check --whitespace=error "$example_dir/personal.patch"
git -C "$source_dir" -c core.autocrlf=false apply --whitespace=error "$example_dir/personal.patch"
cp "$example_dir/personal-provider.cjs" "$source_dir/api/server/services/Endpoints/agents/"
docker build --platform linux/amd64 --pull=false -f "$example_dir/Dockerfile.approval" \
  -t librechat-prompt-airlock:v0.8.9-alpine3.25.0-build "$source_dir"
docker build --platform linux/amd64 --pull=false -f "$example_dir/Dockerfile.personal-runtime" \
  --build-arg PA_LIBRECHAT_BUILD_IMAGE=librechat-prompt-airlock:v0.8.9-alpine3.25.0-build \
  -t librechat-prompt-airlock:v0.8.9-alpine3.25.0 "$example_dir"
```

소스, Node, uv, npm 잠금 파일과 Alpine 패키지 고정값은 [빌드 입력](../examples/librechat/README.md#고정-소스와-빌드)에 있습니다.

2. `.env`와 보호된 입력 폴더를 채웁니다.

   | 항목 | 설정 |
   |---|---|
   | `PA_PERSONAL_LIBRECHAT_IMAGE` | 기본값은 `librechat-prompt-airlock:v0.8.9-alpine3.25.0`입니다. 운영에는 승인된 레지스트리 이미지의 `저장소@sha256:…`를 사용합니다. |
   | Gateway 이미지 | 로컬은 `prompt-airlock-gateway:latest`입니다. Docker Hub 이미지를 쓰는 경우 [이미지 덮어쓰기](../deploy/librechat/README.md#고정-이미지로-실행)를 적용하고 `PA_GATEWAY_IMAGE_REPO=pjjpjj111/prompt-airlock`을 지정합니다. 모델 폴더는 두 Gateway에 읽기 전용으로 마운트합니다. |
   | `PA_PERSONAL_APP_INPUT` | [프로필](../examples/librechat/personal-profiles.example.json)을 `profiles.json`으로 복사합니다. `gateway.token`, `broker.token`, `broker.key`, `broker.pem`은 UID 1000이 읽을 수 있게 보호합니다. 인증서에는 `127.0.0.1` SAN이 필요합니다. |
   | `PA_PERSONAL_GATEWAY_INPUT` | [설정 예제](../examples/librechat/personal-gateway.example.json)를 채웁니다. `broker.token` 값은 제공자 자격 파일에 보호 저장하고 `gateway.token`의 SHA-256은 두 Gateway에 등록합니다. |
   | `PROMPT_AIRLOCK_TOKEN` | 값은 `unused`입니다. 앱은 마운트한 `gateway.token`을 읽습니다. |

3. 아래 명령으로 시작합니다. 합성 계정 두 개에서 개인 키 없이 중앙 모델이 보이고, 개인 목록에는 각 계정의 모델만 표시되면 설정이 맞습니다.

```bash
cd deploy/librechat
docker compose -p librechat-local -f compose.yaml -f compose.personal.yaml config --quiet
docker compose -p librechat-local -f compose.yaml -f compose.personal.yaml up --no-build --pull never -d
docker compose -p librechat-local -f compose.yaml -f compose.personal.yaml ps
```

Docker Hub 이미지로 개인 키 연결까지 운영할 때는 기본 Gateway와 개인 Gateway 모두 같은 모델 폴더가 필요합니다. `compose.image.yaml`을 포함하고, 적용하는 Compose 파일 중 마지막에 아래와 같은 개인 Gateway 전용 덧씌우기를 둡니다.

```yaml
services:
  gateway-personal:
    volumes:
      - type: bind
        source: ${PA_GATEWAY_MODEL_DIR:?set the approved model directory}
        target: /opt/prompt-airlock/share/models
        read_only: true
        bind:
          create_host_path: false
```

중앙 모델을 여러 개 제공하려면 [중앙 모델 목록](central-model-routing.md#모델-목록과-갱신)을 만든 뒤 앱에 부모 폴더를 읽기 전용으로 연결합니다. `PROMPT_AIRLOCK_MODEL_ROUTES_FILE`을 그 컨테이너의 `models.json` 경로로 지정합니다. 중앙 모델 변경과 개인 키 등록은 각자 따로 적용됩니다.

개인 연결의 제공자 주소나 허용 모델을 바꿀 때는 대기 중인 승인을 마친 뒤 `profiles.json`을 갱신하고 앱을 다시 시작합니다.

게이트웨이와 내부 처리기는 루프백에 둡니다. 원격 운영의 경우 실제 호스트에서 포트 차단, 로그인 세션과 승인 출처, 해당 주소의 TLS, 파일 권한 및 복구를 확인해야 합니다. [배포 전 접근 통제](../deploy/librechat/README.md#배포-전-접근-통제)

## 보호 경계

- LibreChat 서버는 로그인 계정 기준으로 키를 암호화 저장합니다. 제품의 개인 Gateway는 앱이 발급한 짧은 일회용 참조만 받아 들입니다. 사용자가 입력한 호스트나 모델 주소를 사용하지 않습니다.
- 모델 목록은 대화나 첨부를 포함하지 않습니다. 실제 모델 전송 전에는 기존 정책 검사, 승인, 문서 추출, 가명화와 잔여 검사를 적용합니다. 내부 HTTPS 처리기는 확인된 글만 받고 계정의 키가 같은 버전인지 다시 확인해 고정 제공자로 보냅니다.
- 중앙 모델의 자격과 정책은 기존 운영 설정을 따릅니다. 사용자가 개인 키를 바꾸거나 삭제해도 중앙 모델을 사용할 수 있습니다. 실패한 개인 전송의 비용이 중앙 자격으로 넘어가지 않습니다.
- 키, 일회용 참조, 계정의 첨부나 미검사 원문은 빌드 입력, 이미지, CI 로그 또는 배포 자산에 넣지 않습니다. 제공자의 실제 인증, 가격, 쿼터와 모델별 접근은 운영 키로 합성 자료만 사용해 확인합니다.
