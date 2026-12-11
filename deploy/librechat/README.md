# LibreChat 로컬 배포

이 선택 경로는 고정 digest의 공식 LibreChat v0.8.9 prerelease 이미지, MongoDB 8.0.40 이미지와 Gateway 런타임 이미지를 사용합니다. Compose는 `gateway`, `api`, `mongodb`를 시작하며 Meilisearch, RAG API와 검색·공유 서비스는 실행하지 않습니다. Gateway 이미지를 만들기 전에 현재 OS의 검증된 빌드 결과를 `deploy/gateway/dist/`로 패키징합니다.

기본 Compose는 공식 LibreChat과 MongoDB 이미지의 인덱스 digest를 고정합니다. LibreChat 설정 스키마는 이미지의 `CONFIG_VERSION`과 같은 `1.3.19`입니다. 운영자가 공식 레지스트리에서 두 이미지를 직접 받습니다. [이미지 참조](compose.yaml)

## Portainer 단일 스택

Linux amd64의 Docker Standalone 환경에서 [compose.portainer.yaml](compose.portainer.yaml) 하나를 사용합니다. Compose 2.23.1 이상의 인라인 설정 기능이 필요합니다. MongoDB 초기화, LibreChat 설정, Gateway JSON은 파일 안에 들어 있습니다. [Portainer 스택 추가 안내](https://docs.portainer.io/user/docker/stacks/add)

### 1. NAS 볼륨 준비

`PA_DATA_ROOT`를 NAS의 Docker 호스트 절대 경로로 지정합니다. 아래 폴더를 만들고 `provider.bin`을 준비합니다. 초기화 컨테이너가 Gateway 설정, 루프백 TLS 인증서와 공개 CA 묶음을 첫 실행에 채웁니다.

```sh
root=/srv/prompt-airlock
mkdir -p "$root/models" "$root/app-trust" "$root/gateway-input/secrets" \
  "$root/gateway-runtime" "$root/gateway-audit" "$root/mongo" "$root/uploads"
```

```text
PA_DATA_ROOT/
  models/
  app-trust/
  gateway-input/secrets/
    provider.bin
  gateway-runtime/
  gateway-audit/
  mongo/
  uploads/
```

- 승인된 모델을 원본 배포처에서 받으려면 `PA_FETCH_MODELS=true`를 지정합니다. 초기화 컨테이너가 고정 커밋에서 모델, 토크나이저, 설정을 받아 SHA-256을 확인한 뒤 `models/ner/`에 저장합니다. 오프라인 또는 기존 묶음을 사용하는 환경은 승인된 설치 묶음의 `share/models/` 내용을 `models/`에 넣습니다. 배포 Gateway 이미지에는 모델 파일이 포함되지 않습니다.
- `provider.bin`은 외부 제공자 API 키 또는 액세스 토큰을 `prompt-airlock protect-credential`로 저장한 파일입니다. [제공자 자격 관리](../../docs/provider-credential-operations.md)
- Vertex 서비스 계정 JSON은 별도 토큰 발급 환경에 둡니다. 이 스택에는 발급된 액세스 토큰을 `provider.bin`으로 넣고 유효기간에 맞춰 갱신합니다. [토큰 갱신 절차](../../docs/provider-credential-operations.md)
- 지정한 인증서를 쓰는 환경은 `gateway-input/certs/`에 `server.pem`, `server.key`, `ca.pem`을 함께 둡니다. SAN에는 `IP:127.0.0.1`이 필요합니다. 사설 CA로 서명된 외부 제공자에는 같은 폴더에 `provider-ca.pem`을 둡니다. 초기화 과정은 기존 인증서 세트를 보존하고 LibreChat에 공개 CA만 전달합니다.
- 새 스택의 `app-trust/`, `gateway-runtime/`, `gateway-audit/`, `mongo/`, `uploads/`는 빈 폴더로 준비합니다. UID 1000이 `gateway-input/`, `app-trust/`, `gateway-runtime/`, `gateway-audit/`, `uploads/`에 쓸 수 있어야 합니다. 자동 다운로드를 쓰면 `models/`도 UID 1000이 쓸 수 있게 준비합니다. MongoDB 데이터 폴더는 공식 이미지가 초기화합니다. 게이트웨이 키와 자격 파일의 권한은 `0600`으로 제한합니다.

### 2. 환경변수와 스택 등록

Portainer에서 Docker 호스트를 선택하고 Stacks → Add stack → Web editor를 엽니다. [단일 Compose](compose.portainer.yaml)의 전체 내용을 붙여넣습니다. Environment variables에는 [변수 예제](portainer.env.example)를 채워 등록합니다.

| 변수 | 입력값 |
|---|---|
| `PA_DATA_ROOT` | 1단계에서 만든 NAS 호스트 디렉터리의 절대 경로 |
| `PA_WEB_PORT` | NAS에서 LibreChat이 듣는 포트. 기본값은 `3080`. 예를 들어 `38080`을 넣으면 프록시의 대상은 `http://127.0.0.1:38080`입니다. |
| `PA_WEB_URL` | HTTPS 프록시를 쓰면 브라우저에서 접속할 주소를 넣습니다. 예를 들어 `https://chat.example.com`입니다. 비워 두면 `http://127.0.0.1:<PA_WEB_PORT>`를 사용합니다. |
| `PA_LIBRECHAT_REPO` | [기본 Compose](compose.yaml)의 `api.image` 값에서 버전과 digest 앞의 저장소 부분. 단일 스택이 v0.8.9와 digest를 붙입니다. |
| `PA_FETCH_MODELS` | 승인된 원본 모델을 자동으로 받으려면 `true` |
| `PA_PROVIDER_URL`, `PA_PROVIDER_MODEL` | 승인된 제공자의 HTTPS API 주소 전체와 해당 모델 ID |
| `PA_PROVIDER_PROTOCOL`, `PA_PROVIDER_CREDENTIAL_MODE` | Chat Completions 호환 연결은 `chat_completions`, `bearer`. Generate Content 연결은 `generate_content`와 키 방식에 맞는 `bearer` 또는 `api_key_header` |
| `PROMPT_AIRLOCK_TOKEN`, `PA_ORIGIN_TOKEN_SHA256` | `docker run --rm --network none pjjpjj111/prompt-airlock:latest issue-token librechat`에서 같은 실행으로 받은 토큰 원문과 SHA-256 |
| `CREDS_IV` | `openssl rand -hex 16`으로 만든 32자리 값 |
| `CREDS_KEY`, `JWT_SECRET`, `JWT_REFRESH_SECRET`, `MONGO_ROOT_PASSWORD`, `MONGO_APP_PASSWORD` | 각각 별도로 `openssl rand -hex 32`를 실행해 만든 64자리 값 |
| `ALLOW_REGISTRATION` | 새 DB에서 첫 계정을 만드는 동안만 `true`. 계정 생성 후 `false` |

Deploy the stack을 실행하고 Gateway와 MongoDB 상태를 확인합니다.

### 3. 로그인과 운영

`PA_WEB_PORT=38080`을 예로 들면 NAS에서 `http://127.0.0.1:38080`을 엽니다. 다른 PC에서 SSH 터널을 쓰려면 `ssh -N -L 38080:127.0.0.1:38080 사용자@NAS주소`를 실행하고 같은 주소를 브라우저에서 엽니다. NAS의 HTTPS 프록시를 쓰려면 `PA_WEB_URL`에 도메인 주소를 넣고 프록시의 연결 대상을 `http://127.0.0.1:38080`으로 지정합니다. 기존 스택의 포트를 바꿀 때는 Portainer에서 환경변수를 수정한 뒤 `Update the stack`을 실행합니다. LibreChat은 루프백에 바인딩됩니다.

새 DB에서 첫 계정의 이메일과 비밀번호를 가입 화면에서 정합니다. 그 계정이 관리자입니다. Portainer에서 `ALLOW_REGISTRATION=false`로 바꾸고 Update the stack을 실행합니다. 이후 일반 계정은 LibreChat 컨테이너 콘솔에서 `npm run create-user -- presenter@example.test "Presenter" presenter`로 추가할 수 있습니다. 기존 암호는 `npm run reset-password`로 재설정합니다.

초기 기동 뒤 제공자 비밀값만 바꿀 때는 실행 중인 Gateway의 `/var/lib/prompt-airlock/secrets/provider.bin`을 [자격 교체 절차](../../docs/provider-credential-operations.md)에 따라 갱신합니다. 호스트 입력 폴더는 최초 런타임 초기화에 쓰입니다. MongoDB 암호를 초기화 이후 변경할 때는 DB 내부 자격과 Portainer 변수를 함께 갱신합니다.

## 로컬 시작

1. 실행 환경

   Linux amd64에서 Docker Engine과 Compose v2를 사용합니다. Docker Desktop이라면 Linux 엔진과 host network가 필요합니다. 소스로 빌드한 Gateway는 `deploy/gateway/dist/`에 패키징합니다. [Ubuntu·WSL 빌드](../../README.md#ubuntu-linux-또는-wsl), [설치 묶음](../native/README.md)
2. 설정 파일

   아래 두 위치를 채웁니다. `ALLOW_REGISTRATION=true`는 첫 계정을 만들 때만 사용합니다.

   | 위치 | 넣을 값 |
   |---|---|
   | `deploy/librechat/.env` | `.env.example`을 복사합니다. `CREDS_IV`는 `openssl rand -hex 16`으로 만듭니다. 나머지 암호, `CREDS_KEY`, JWT 비밀은 각각 `openssl rand -hex 32`를 실행해 서로 다른 값을 넣습니다. `PROMPT_AIRLOCK_TOKEN`에는 Gateway에서 발급한 `o-only` 출처 토큰을 넣습니다. |
   | `deploy/librechat/gateway-runtime/` | `config.json`, `certs/`, `secrets/`를 둡니다. LibreChat은 `certs/ca.pem`으로 Gateway를 검증합니다. 다른 폴더를 쓸 때는 `PA_GATEWAY_RUNTIME_DIR`을 설정합니다. [YAML 예제](#yaml로-게이트웨이-설정-관리) |

   Linux에서는 `chmod 600 .env`를 적용합니다. Windows에서는 파일 ACL을 본인과 SYSTEM으로 제한합니다. Gateway는 처음 시작할 때만 입력을 빈 런타임 볼륨으로 복사합니다.
3. 컨테이너 기동

   `deploy/librechat/`에서 아래 명령을 실행합니다. `http://127.0.0.1:3080`에서 계정을 만든 뒤 `ALLOW_REGISTRATION=false`로 되돌리고 API를 다시 시작합니다.

```bash
docker compose --project-name librechat-local build gateway
docker compose --project-name librechat-local pull api mongodb
docker compose --project-name librechat-local config --quiet
docker compose --project-name librechat-local up --pull never -d
docker compose --project-name librechat-local ps
```

브라우저는 `http://127.0.0.1:3080`으로 접속합니다. Gateway는 `127.0.0.1:18743`, MongoDB는 `127.0.0.1:27017`, API는 `127.0.0.1:3080`에만 listen합니다. Compose는 host port mapping을 만들지 않습니다. 합성 계정을 만든 직후 `.env`의 `ALLOW_REGISTRATION=false`로 바꾸고 `docker compose --project-name librechat-local up --no-deps --force-recreate --pull never -d api`로 API만 다시 생성합니다. Gateway HTTPS endpoint는 웹 브라우저의 앱 URL과 scheme·port가 다른, 등록된 로컬 Gateway 주소입니다. `ENDPOINTS=custom`으로 Gateway 호환 endpoint만 노출하고 RUM·Scarf telemetry를 끕니다. LibreChat은 provider 주소를 갖지 않으며 Gateway 설정이 승인된 provider 연결을 소유합니다.

기본 프리셋은 스트리밍과 앱 내부 재시도를 끕니다. 별도 프리셋에서 요청이 거절될 때는 `Parameters` → `Disable Streaming` 설정부터 확인합니다. 첨부 파일은 Gateway에서 검사합니다. 기본 모델 이름은 Gateway에 설정한 별칭으로 바뀝니다. MongoDB 상태 확인은 읽기 전용 `ping`을 사용합니다.

이 배포는 `ENDPOINTS=custom`으로 `Prompt Airlock` 연결 하나만 노출합니다. `fileConfig.endpoints.custom.supportedMimeTypes`는 v0.8.9 기본 목록에 브라우저에서 확인한 `application/x-hwp`, `application/haansofthwp`, `application/haansofthwpx`만 더합니다. `defaultLLMDeliveryPath.fallback: provider`로 파일 부분을 기존 Gateway 추출 경로에 전달합니다. 다른 custom endpoint를 더하면 HWP와 HWPX 허용 범위를 다시 나눠야 합니다.

차단·확인 요청의 LibreChat API HTTP 상태와 Gateway 판정은 구분해서 봅니다. 앱의 HTTP 200은 보호된 provider 왕복 성공을 뜻하지 않습니다. 승인 후 원래 출처와 같은 본문을 한 번 다시 보내며, Gateway는 보호 단계를 다시 거칩니다. 승인, 차단, 미리보기, 설정과 상태 점검은 외부 provider를 직접 호출하지 않습니다.

## YAML로 게이트웨이 설정 관리

컨테이너·네트워크·볼륨은 `compose.yaml`, 화면과 첨부 정책은 `librechat.yaml`, 게이트웨이의 모델·HTTPS 주소·출처 등급·보호어·출력 상한·재시도는 [운영 설정 예제](gateway.settings.example.yaml)의 `x-prompt-airlock`에서 관리합니다. 이 블록에는 기존 `config.json` 스키마의 같은 키를 YAML로 적습니다. 설정에 없는 기능은 제품의 기본 동작을 따릅니다.

`gateway.settings.example.yaml`을 `gateway.settings.yaml`로 복사합니다. `.env`의 `PA_ORIGIN_TOKEN_SHA256`에는 출처 토큰의 64자리 SHA-256을 큰따옴표로 감싸 넣습니다. `x-prompt-airlock`의 인증서 경로를 실제 파일 배치와 맞추고, 예시 주소와 모델 별칭을 승인된 값으로 바꿉니다.

- 대부분의 HTTPS 연결에서 `credential_mode: bearer`를 씁니다. 보호된 `secrets/provider.bin`에 제공자 API 키 또는 발급된 단기 액세스 토큰을 저장합니다. 서비스 계정 파일을 쓰는 발급자는 운영자가 별도로 실행하고, 토큰 파일의 갱신은 [제공자 자격 운영 절차](../../docs/provider-credential-operations.md)를 따릅니다. `generate_content` 규격에서 헤더 키를 쓰는 연결은 `credential_mode: api_key_header`와 `protocol: generate_content`를 함께 지정합니다.
- YAML에는 파일 경로와 운영 설정을 둡니다. 키 원문, 서비스 계정 파일, 실데이터 설정, 생성된 JSON과 `.env`는 보호된 운영 저장소에서 관리합니다. 샘플의 `.env`는 값을 채워야 하며 인증서와 비밀 입력 폴더는 첫 기동 전에 준비합니다.
- PDF 추출용 이미지는 PDFium 활성 Linux 패키지를 사용합니다. 여러 고정 모델을 동시에 제공하려면 [중앙 모델 연결 안내](../../docs/central-model-routing.md)대로 모델에 맞는 게이트웨이를 각각 연결합니다.

`deploy/librechat/`에서 렌더러를 실행하면 Compose가 읽은 YAML로 보호된 runtime 입력 폴더의 `config.json`을 작성합니다. Compose 구성 확인에는 `config --quiet`를 사용합니다.

```bash
node render-gateway-config.mjs
docker compose -f compose.yaml -f gateway.settings.yaml --project-name librechat-local config --quiet
docker compose -f compose.yaml -f gateway.settings.yaml --project-name librechat-local build gateway
docker compose -f compose.yaml -f gateway.settings.yaml --project-name librechat-local pull api mongodb
docker compose -f compose.yaml -f gateway.settings.yaml --project-name librechat-local up --pull never -d
```

설치 뒤 `gateway.settings.yaml`을 수정했으면 `node render-gateway-config.mjs`를 다시 실행하고, 같은 두 Compose 파일로 `up --no-deps --force-recreate --pull never -d gateway`를 호출합니다. 게이트웨이가 기존 런타임 볼륨의 인증서와 자격을 사용해 새 설정을 검증합니다. 성공하면 그 설정으로 시작하고, 실패하면 직전 런타임 설정 파일을 보존한 채 기동을 실패 처리합니다. 전 상태로 복귀하려면 직전 YAML을 복원해서 다시 렌더링하고 게이트웨이를 올립니다. 포트를 조정하면 `librechat.yaml`의 `baseURL`도 맞춘 뒤 `api`를 다시 시작합니다.

실행 중 API 키나 액세스 토큰만 교체할 때는 발급 작업의 표준 출력을 같은 프로젝트의 `docker compose exec -T gateway /opt/prompt-airlock/bin/prompt-airlock protect-credential - /var/lib/prompt-airlock/secrets/provider.bin`에 연결합니다. 다른 `provider.credential_file`을 지정했다면 컨테이너의 해당 경로를 씁니다. 게이트웨이는 다음 요청 전에 파일을 다시 읽습니다.

## 저장, 보존, 백업과 복구

MongoDB의 `mongodb_data` volume에는 계정, 대화와 업로드 메타데이터가 저장됩니다. `librechat_uploads` volume에는 앱이 보관하는 첨부 파일이 남을 수 있습니다. Gateway 설정·인증서·자격은 `gateway_runtime`, 감사 이력은 `gateway_audit` volume에 저장됩니다. LibreChat의 원문 대화 저장은 Gateway의 가명화 저장과 다릅니다.

Compose는 LibreChat 대화나 첨부에 자동 만료 기간을 설정하지 않습니다. 기관 운영자가 보존 기간, 계정 접근, 삭제 절차를 정하고 만료된 대화와 업로드를 같은 운영 절차로 정리해야 합니다. 두 volume과 비밀 설정을 기관이 지정한 저장소 수준 암호화로 보호하고, 백업에는 접근 통제와 별도 암호화를 적용합니다. 이 Compose는 OS 암호화, Mongo TLS, 계정 정책을 바꾸지 않습니다.

백업은 maintenance host의 공식 MongoDB Database Tools로 `LibreChat` DB를 archive 형식으로 저장합니다. Mongo 접속 URI를 쉘 인자, URL, 로그에 넣지 말고 접근이 제한된 config 파일을 사용합니다. 첨부 보존이 필요하면 `librechat_uploads`도 같은 백업 시각에 읽기 전용으로 별도 보관합니다. 백업 파일은 저장소 밖에 두고 암호화된 저장 위치로 옮깁니다.

복구 시험은 운영 volume을 재사용하지 않고 새 빈 Mongo volume과 새 빈 upload volume에 수행합니다. MongoDB 재시작 전후의 collection 수를 확인하고, 복구 뒤 계정·대화·첨부 수가 저장 전 집계와 일치하는지 확인합니다. 실제 본문을 출력하지 않습니다. 기존 시험에서는 MongoDB 8.0.20의 재시작, 66개 문서의 archive 백업과 별도 빈 volume 복구가 통과했습니다. 새로운 OS VM의 첫 설치는 검증 범위가 아닙니다.

## 닫기와 지원 범위

```bash
docker compose --project-name librechat-local down
```

`-v`를 더하면 이 프로젝트의 DB와 업로드 volume이 지워집니다. 보존할 데이터가 있는 운영 환경에서 사용하지 않습니다. Compose는 외부 제공자, 공개 demo, RAG, 원격 관리, system-wide TLS 또는 network 설정을 추가하지 않습니다.

검증된 범위는 기존 Windows Docker Desktop Linux engine과 같은 호스트의 Ubuntu WSL Gateway를 잇는 로컬 synthetic run입니다. 새 Windows·Ubuntu VM의 설치, 기관 네트워크, storage encryption 설정과 별도 호스트 접근 정책은 확인하지 않았습니다.

## 고정 이미지로 실행

[compose.image.yaml](compose.image.yaml)은 Docker Hub의 `pjjpjj111/prompt-airlock:latest`를 받습니다. 이 Gateway 이미지의 탐지 모델은 호스트 폴더에서 읽기 전용으로 연결합니다. LibreChat과 MongoDB는 [compose.yaml](compose.yaml)에 적힌 버전과 digest를 그대로 받습니다.

현재 Gateway는 제품 버전 `0.1.0`, 플랫폼 `linux/amd64`입니다. 게시 digest는 `sha256:36a1121873490157c8d3f8bb12022c8b1a8371ef67587aaa43de2d5d9eca5d02`입니다.

1. 호스트에서 [로컬 시작](#로컬-시작)의 `.env`, 출처 토큰, 인증서와 Gateway 설정을 준비합니다. 첫 계정을 만드는 동안만 `ALLOW_REGISTRATION=true`로 설정합니다. `PA_GATEWAY_MODEL_DIR`에는 검증된 Linux 설치 묶음의 `share/models` 폴더 절대 경로를 적습니다. 이 폴더 안의 `ner/`에 `model.onnx`, `config.json`, `tokenizer.json`이 있어야 합니다.
2. `deploy/librechat/`에서 Compose 설정을 확인하고 이미지를 받습니다. 기동 전에 `latest`의 digest를 확인하고 이전 이미지를 복구용으로 보관합니다.

```bash
compose=(docker compose -p librechat-local -f compose.yaml -f compose.image.yaml)
"${compose[@]}" config --quiet
"${compose[@]}" pull
docker image inspect pjjpjj111/prompt-airlock:latest --format '{{json .RepoDigests}}'
```

다른 레지스트리를 쓸 때는 `PA_GATEWAY_IMAGE_REPO`에 저장소 이름을 태그 없이 적고 마지막 명령의 저장소도 맞춥니다. YAML 설정을 쓴다면 먼저 `node render-gateway-config.mjs`를 실행하고 `compose` 배열 끝에 `-f gateway.settings.yaml`을 추가합니다.

3. 검수한 digest와 일치하면 기동합니다. 같은 호스트의 `http://127.0.0.1:3080`에서 가입과 로그인이 가능합니다. 신규 DB의 첫 가입 계정이 관리자가 됩니다. 이메일과 암호는 가입 화면에서 정하고, 이후 로그인에서도 같은 값을 씁니다.

```bash
"${compose[@]}" up --no-build --pull never -d
"${compose[@]}" ps
```

4. 첫 계정이 만들어지면 `.env`에서 `ALLOW_REGISTRATION=false`로 되돌립니다. 이후 사용자는 관리자가 CLI로 추가합니다. 암호는 명령줄 인자 대신 프롬프트에 입력합니다. MongoDB 암호, 출처 토큰, 제공자 키는 앱 로그인 암호와 별도로 관리합니다.

```bash
"${compose[@]}" up --no-deps --force-recreate --pull never -d api
"${compose[@]}" exec api npm run create-user -- presenter@example.test "Presenter" presenter
# 필요한 경우 기존 사용자 암호를 재설정합니다.
"${compose[@]}" exec api npm run reset-password
```

재시작과 종료에도 같은 Compose 파일, 프로젝트 이름을 씁니다. 계정과 대화 볼륨을 보관하려면 `"${compose[@]}" down`으로 종료합니다.

## 이미지 버전 규칙

| 대상 | 규칙 |
|---|---|
| Prompt Airlock Gateway | Docker Hub에서는 `:latest`를 사용합니다. 배포 기록에 [CMake 제품 버전](../../CMakeLists.txt), 소스 커밋 SHA, 이미지 digest를 남깁니다. |
| 제품 버전 | `MAJOR.MINOR.PATCH`를 사용합니다. 호환성이 깨지는 변경은 MAJOR, 호환 기능 추가는 MINOR, 버그와 보안 수정은 PATCH를 올립니다. CMake, Vault, 패키지 버전 일치를 CI에서 확인합니다. |
| 외부 이미지 | LibreChat, MongoDB, Node, Debian, uv는 버전과 SHA-256 digest를 고정합니다. Alpine 같은 OS 기반은 빌드할 때 공식 최신 안정판을 확인합니다. 공식 앱이 내장한 OS는 그 앱 이미지의 digest로 고정합니다. |
| 변경과 복구 | 외부 이미지나 패키지 업데이트는 고정값, 검사 결과, 재기동 결과를 함께 검토합니다. 이전 배포에는 `저장소@sha256:…`를 사용해 같은 이미지를 되찾습니다. |

Gateway 공개 후보는 `docker build --target model-mount -f deploy/gateway/Dockerfile .`로 만듭니다. 배포 기록의 digest를 GitHub Actions의 `Build` 수동 실행에 입력하면 공개 `:latest`를 익명으로 pull하고 digest, 기본 UID, 모델 파일이 없는 레이어를 검사합니다. 이 검증은 Docker Hub 쓰기 자격 증명을 사용하지 않습니다.

## 배포 전 확인

1. 이미지 목록 확인

   소스로 만든 Gateway는 `prompt-airlock-gateway:latest`입니다. LibreChat과 MongoDB의 참조는 `docker compose config --images`에서 확인할 수 있습니다. [개인 키 구성](../../docs/librechat-personal-accounts.md#로컬-compose-구성)
2. 취약점 검사

   Docker Desktop에서 Docker 계정에 로그인하거나 터미널에서 `docker login`을 실행합니다. 아래 예시는 Gateway를 검사합니다. LibreChat과 MongoDB도 이미지 참조와 SARIF 파일명을 바꿔 검사합니다. 개인 키 구성을 쓰는 경우 수정 LibreChat 이미지도 검사합니다.

   ```bash
   docker scout quickview "local://prompt-airlock-gateway:latest"
   docker scout cves --format sarif --output gateway-cves.sarif "local://prompt-airlock-gateway:latest"
   ```

   이미지별 digest와 검사 결과를 함께 보관합니다. 높음 또는 심각 등급이 나오면 실제 적용 범위와 수정 가능 버전을 확인합니다. [Docker Scout 이미지 검사](https://docs.docker.com/scout/explore/analysis/)
3. 운영 확인

   합성 요청으로 정상 복원과 정책 차단을 확인합니다. 기관 접근 통제와 암호화 백업을 적용한 뒤 새 볼륨에 복구합니다. 외부 모델 인증과 권한은 승인된 운영 계정과 합성 자료로 시험합니다. [접근 통제](#배포-전-접근-통제), [백업과 복구](#저장-보존-백업과-복구)

공개 레지스트리에 올리려면 모델 재배포 권리, 의존성 고지, 이미지에 비밀값이 없는지 확인합니다. 레지스트리 쓰기 권한이 있는 운영자가 승인된 후보에 `:latest`를 붙여 올립니다. 새 호스트에서 다시 받아 digest와 기동 결과를 대조하면 게시 검수가 끝납니다. [모델 재배포 권리](https://github.com/robinhood0107/PromptAirlock/issues/102), [Docker Hub 게시 절차](https://docs.docker.com/docker-hub/repos/manage/hub-images/push/)

## 배포 전 접근 통제

전용 Linux amd64 호스트 또는 VM에서 시작합니다. NAS는 동일한 host network와 권한 설정을 지원하고 기존 서비스와 포트가 겹치지 않을 때 사용합니다. 호스트 방화벽은 인바운드 기본 차단으로 운영하고, 세 서비스가 모두 루프백에만 바인딩됐는지 기동 뒤 확인합니다.

YAML 렌더러는 host network의 Gateway에 `127.0.0.1` 이외 주소를 지정하면 설정 파일을 쓰기 전에 거절합니다. 수동 `config.json`을 사용한다면 기동 전에 같은 주소인지 운영자가 확인합니다.

```bash
ss -ltn '( sport = :3080 or sport = :18743 or sport = :27017 )'
```

Portainer에서 `PA_WEB_PORT`를 바꿨다면 위 명령의 `3080`을 설정한 포트로 바꿉니다.

관리자는 승인한 VPN이나 SSH 터널로 로컬 앱에 접근합니다. 원격 브라우저 접속이 필요하면 승인된 사설 접근망의 인증 프록시에서 HTTPS로 앱만 연결합니다. Gateway, MongoDB, 승인 API와 감사 조회는 루프백에 두고, 외부망에서 접근이 거절되는지 호스트 밖에서 확인합니다. Compose의 host network 서비스에는 별도 포트 매핑이 없으므로 주소 바인딩과 호스트 방화벽을 함께 적용합니다. [Docker 방화벽 안내](https://docs.docker.com/engine/network/packet-filtering-firewalls/)

| 경계 | 배포 기준 |
|---|---|
| 호스트 | 전용 운영 계정과 제한된 Docker 권한을 사용합니다. [Docker 권한 설명](https://docs.docker.com/engine/install/linux-postinstall/) |
| Gateway 컨테이너 | UID 1000과 읽기 전용 초기 입력을 사용합니다. Compose에서 Linux capability를 제거하고 권한 상승을 막습니다. 입력 폴더는 그 UID가 읽을 수 있게 권한을 맞춥니다. |
| 앱과 DB | 첫 계정 생성 뒤 공개 등록을 닫고 앱 전용 DB 계정을 사용합니다. 채팅과 첨부 볼륨은 원문을 담을 수 있어 저장소를 암호화합니다. |
| 자격과 통신 | `.env`와 비밀 파일 접근을 제한합니다. Gateway용 CA와 호스트 이름을 검증하고 승인한 제공자 주소로만 나가도록 호스트에서 통제합니다. |
| 백업과 복구 | 런타임 자격, 감사, 채팅, 첨부를 암호화된 백업에 보관합니다. 새 볼륨에서 복구한 뒤 이전 버전 복귀도 확인합니다. |

호스트 방화벽, 외부망 접근 차단, 저장 암호화와 복구는 배포 대상의 실측을 기준으로 인수합니다.
