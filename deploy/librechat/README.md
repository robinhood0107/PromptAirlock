# LibreChat 로컬 배포

이 선택 경로는 고정 digest의 공식 LibreChat v0.8.9 prerelease 이미지, MongoDB 8.0.20 이미지와 Gateway 런타임 이미지를 사용합니다. Compose는 `gateway`, `api`, `mongodb`를 시작하며 Meilisearch, RAG API와 검색·공유 서비스는 실행하지 않습니다. Gateway 이미지를 만들기 전에 현재 OS의 검증된 빌드 결과를 `deploy/gateway/dist/`로 패키징합니다.

Compose의 API 이미지 digest는 승인된 공식 이미지 인덱스 digest이며, MongoDB 이미지도 8.0.20 인덱스 digest로 고정했습니다. LibreChat의 upstream `librechat.yaml` schema version은 이 이미지의 `CONFIG_VERSION`인 `1.3.19`와 맞췄습니다. 이미지 참조는 [compose.yaml](compose.yaml) 한 곳에서 확인하세요. LibreChat 이미지를 수정·복제·재배포하지 않습니다. MongoDB 이미지도 저장소 배포물에 포함하지 않으며 운영자가 공식 이미지를 직접 가져옵니다.

## 로컬 시작

1. 기존 Docker Desktop Linux engine과 Compose v2를 준비합니다. 이 구성은 host network를 사용하므로 Gateway와 LibreChat이 loopback을 공유할 수 있어야 합니다. 외부 주소나 공개 포트를 설정하지 않습니다.
2. Gateway 운영자는 기존 출처 등록 절차로 `librechat` 출처를 등록하고 `o-only` 정책을 적용합니다. 출처 token은 기존 자격 증명 경로로 한 번만 전달합니다. 별도 관리자 권한이나 새 등급 설정을 만들지 않습니다.
3. Windows PowerShell에서는 `deploy/native/windows/Install-PromptAirlock.ps1`로, WSL 로그인 셸에서는 `deploy/native/linux/package.sh`로 검증된 빌드 결과를 패키징합니다. WSL Compose 이미지가 필요하면 Linux 패키지 위치를 `deploy/gateway/dist/`로 지정합니다. Windows SCM 서비스는 이 후보에서 지원하지 않으며 `Start-PromptAirlock.ps1`을 콘솔 프로세스로 실행합니다. WSL user service는 패키지의 `prompt-airlock.service`를 사용합니다.
4. `PA_GATEWAY_RUNTIME_DIR`이 가리키는 경로에 Gateway `config.json`, `certs/`, `secrets/`를 준비합니다. 기본은 `deploy/librechat/gateway-runtime/`입니다. Gateway 컨테이너 시작 스크립트는 빈 runtime volume에만 처음 한 번 복사하고 설정 파일·키 모드를 제한한 뒤 준비 상태 marker를 기록합니다. 이미 준비된 runtime volume이나 복원된 volume은 검사만 하며 staging의 오래된 설정·키로 덮지 않습니다. 초기 복사가 실패하면 준비 marker를 쓰지 않습니다. 입력 폴더는 Windows ACL 또는 Linux 파일 권한으로 보호합니다. mock 시험에는 합성 인증서와 자격만 사용합니다. 실제 운영 설정은 기관이 승인한 provider·인증서로 운영자가 별도 구성합니다. `certs/ca.pem`은 Gateway 연결 검증에 쓰고 LibreChat Node 런타임에만 읽기 전용으로 마운트합니다. OS trust store 변경이나 인증서 검증 완화는 하지 않습니다.
5. `.env.example`을 `.env`로 복사하고 모든 자리표시자를 새 난수로 바꿉니다. `JWT_SECRET`과 `JWT_REFRESH_SECRET`은 각각 독립적인 32바이트 이상 난수로 만듭니다. `CREDS_KEY`는 32바이트(64 hex 문자), `CREDS_IV`는 16바이트(32 hex 문자)로 만듭니다. `openssl rand -hex 32`와 `openssl rand -hex 16` 출력이 이 형식에 맞습니다. MongoDB root와 LibreChat용 계정에도 서로 다른 URL-safe 난수 암호를 사용합니다. `PROMPT_AIRLOCK_TOKEN`에는 승인된 Gateway 출처 token을 둡니다. PowerShell에서는 `icacls .env /inheritance:r /grant:r "$($env:USERNAME):(F)" "SYSTEM:(F)"`를 적용하고, Linux 셸에서는 `umask 077; chmod 600 .env`를 적용합니다. 이 파일과 인증서 파일은 `.gitignore` 대상입니다.
6. 최초 관리자 계정 생성 때만 `.env`의 `ALLOW_REGISTRATION=true`로 바꿉니다. 기본 설정은 등록을 닫습니다.
7. `deploy/librechat/`에서 Gateway를 빌드하고 고정 digest 이미지를 가져와 설정을 확인한 뒤 실행합니다.

```bash
docker compose --project-name librechat-local build gateway
docker compose --project-name librechat-local pull api mongodb
docker compose --project-name librechat-local config --quiet
docker compose --project-name librechat-local up --pull never -d
```

브라우저는 `http://127.0.0.1:3080`으로 접속합니다. Gateway는 `127.0.0.1:18743`, MongoDB는 `127.0.0.1:27017`, API는 `127.0.0.1:3080`에만 listen합니다. Compose는 host port mapping을 만들지 않습니다. 합성 계정을 만든 직후 `.env`의 `ALLOW_REGISTRATION=false`로 바꾸고 `docker compose --project-name librechat-local up --no-deps --force-recreate --pull never -d api`로 API만 다시 생성합니다. Gateway HTTPS endpoint는 웹 브라우저의 앱 URL과 scheme·port가 다른, 등록된 로컬 Gateway 주소입니다. `ENDPOINTS=custom`으로 Gateway 호환 endpoint만 노출하고 RUM·Scarf telemetry를 끕니다. LibreChat은 provider 주소를 갖지 않으며 Gateway 설정이 승인된 provider 연결을 소유합니다.

`librechat.yaml`은 upstream schema version `1.3.19`를 사용합니다. custom endpoint의 공식 `dropParams`로 `stream`, `user`, `frequency_penalty`, `presence_penalty`를 제거해 Gateway 허용 필드만 보내고, `addParams.maxRetries: 0`으로 앱 내부 재시도를 끕니다. v0.8.9의 Agents 화면이 쓰는 스트리밍은 `modelSpecs`의 기본 프리셋에서 끕니다. 기존 대화나 별도 프리셋에서 요청이 거절되면 `Parameters` → `Disable Streaming`을 확인하세요. custom endpoint의 파일 전달은 직접 provider 경로를 선택하므로 업로드가 RAG 서비스로 가지 않고 Gateway에서 다시 검사됩니다. 기본 모델 이름은 Gateway가 고정 provider 별칭으로 교체합니다. healthcheck는 MongoDB의 인증 없는 읽기 전용 `ping`만 실행하며 root 암호를 인자에 넣지 않습니다.

이 배포는 `ENDPOINTS=custom`으로 `Prompt Airlock` 연결 하나만 노출합니다. `fileConfig.endpoints.custom.supportedMimeTypes`는 v0.8.9 기본 목록에 브라우저에서 확인한 `application/x-hwp`, `application/haansofthwp`, `application/haansofthwpx`만 더합니다. `defaultLLMDeliveryPath.fallback: provider`로 파일 부분을 기존 Gateway 추출 경로에 전달합니다. 다른 custom endpoint를 더하면 HWP와 HWPX 허용 범위를 다시 나눠야 합니다.

차단·확인 요청의 LibreChat API HTTP 상태와 Gateway 판정은 구분해서 봅니다. 앱의 HTTP 200은 보호된 provider 왕복 성공을 뜻하지 않습니다. 승인 후 원래 출처와 같은 본문을 한 번 다시 보내며, Gateway는 보호 단계를 다시 거칩니다. 승인, 차단, 미리보기, 설정과 상태 점검은 외부 provider를 직접 호출하지 않습니다.

## YAML로 게이트웨이 설정 관리

컨테이너·네트워크·볼륨은 `compose.yaml`, 화면과 첨부 정책은 `librechat.yaml`, 게이트웨이의 모델·HTTPS 주소·출처 등급·보호어·출력 상한·재시도는 [운영 설정 예제](gateway.settings.example.yaml)의 `x-prompt-airlock`에서 관리합니다. 이 블록에는 기존 `config.json` 스키마의 같은 키를 YAML로 적습니다. 설정에 없는 기능은 제품의 기본 동작을 따릅니다.

`gateway.settings.example.yaml`을 `gateway.settings.yaml`로 복사합니다. `.env`의 `PA_ORIGIN_TOKEN_SHA256`에는 기존 출처 토큰의 64자리 SHA-256을 큰따옴표로 감싸 넣습니다. 인증서 파일명과 게이트웨이 운영 경로는 `x-prompt-airlock`과 실제 파일 배치를 맞춥니다. 샘플은 유효한 발급자가 없는 예시 주소이므로, 사용 전 승인된 주소와 모델 별칭을 지정하세요.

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

[compose.image.yaml](compose.image.yaml)은 로컬 빌드를 끄고 승인한 Gateway 이미지를 SHA-256 digest로 지정합니다. Docker Hub 또는 기관 전용 레지스트리 경로를 쓸 수 있습니다.

1. [로컬 시작](#로컬-시작)의 인증서, 출처 자격과 런타임 입력을 준비합니다. YAML로 운영 설정을 관리할 경우 [설정 관리](#yaml로-게이트웨이-설정-관리)의 렌더링까지 실행합니다.
2. `.env`에 `PA_GATEWAY_IMAGE_REPO`와 `PA_GATEWAY_IMAGE_SHA256`을 추가합니다. 저장소 값에는 태그를 붙이지 않고, digest 값은 `sha256:` 뒤의 64자리만 넣습니다. 비공개 레지스트리는 호스트에서 읽기 자격으로 로그인합니다.
3. `deploy/librechat/`에서 다음 명령을 실행합니다. 수동 `config.json`을 사용하는 경우입니다.

```bash
docker compose -p librechat-local -f compose.yaml -f compose.image.yaml config --quiet
docker compose -p librechat-local -f compose.yaml -f compose.image.yaml pull
docker compose -p librechat-local -f compose.yaml -f compose.image.yaml up --no-build --pull never -d
docker compose -p librechat-local -f compose.yaml -f compose.image.yaml ps
```

YAML 운영 설정을 쓸 때는 각 명령에 `-f gateway.settings.yaml`을 두 Compose 파일 뒤에 추가합니다. 종료와 재시작에도 최초 기동 때 선택한 같은 파일과 프로젝트 이름을 사용합니다. 브라우저에서 `http://127.0.0.1:3080`을 열고 Gateway와 DB가 healthy인지 확인합니다. 정상 복원과 정책 차단을 합성 요청으로 확인한 뒤 기관 자료를 연결합니다.

Docker Hub에 올릴 때는 배포 가능한 모델과 의존성의 범위, 소스 및 고지, 이미지의 비밀값 제외 여부를 확정합니다. 승인한 후보를 버전 태그로 게시하고 빈 호스트에서 다시 내려받아 digest와 실제 기동을 확인합니다. [모델 권리 확인 기록](https://github.com/robinhood0107/PromptAirlock/issues/102), [Docker Hub 게시 절차](https://docs.docker.com/docker-hub/repos/manage/hub-images/push/)

아래는 게시 권한이 있는 운영자가 승인된 후보를 올리는 명령입니다. 변수는 해당 후보의 로컬 이미지, Docker Hub 저장소와 버전으로 먼저 설정합니다.

```bash
docker tag "$APPROVED_LOCAL_IMAGE" "$DOCKER_HUB_REPO:$APPROVED_VERSION"
docker push "$DOCKER_HUB_REPO:$APPROVED_VERSION"
docker buildx imagetools inspect "$DOCKER_HUB_REPO:$APPROVED_VERSION"
```

운영자는 확인한 manifest digest를 사용해서 위의 Compose 실행을 재현합니다. 태그 이름만으로는 승인한 이미지의 바이트를 고정할 수 없습니다.

## 배포 전 접근 통제

전용 Linux amd64 호스트 또는 VM에서 시작합니다. NAS는 동일한 host network와 권한 설정을 지원하고 기존 서비스와 포트가 겹치지 않을 때 사용합니다. 호스트 방화벽은 인바운드 기본 차단으로 운영하고, 세 서비스가 모두 루프백에만 바인딩됐는지 기동 뒤 확인합니다.

YAML 렌더러는 host network의 Gateway에 `127.0.0.1` 이외 주소를 지정하면 설정 파일을 쓰기 전에 거절합니다. 수동 `config.json`을 사용한다면 기동 전에 같은 주소인지 운영자가 확인합니다.

```bash
ss -ltn '( sport = :3080 or sport = :18743 or sport = :27017 )'
```

관리자는 승인한 VPN이나 SSH 터널로 로컬 앱에 접근합니다. 원격 브라우저 접속이 필요하면 승인된 사설 접근망의 인증 프록시에서 HTTPS로 앱만 연결합니다. Gateway, MongoDB, 승인 API와 감사 조회는 루프백에 두고, 외부망에서 접근이 거절되는지 호스트 밖에서 확인합니다. Compose의 host network 서비스에는 별도 포트 매핑이 없으므로 주소 바인딩과 호스트 방화벽을 함께 적용합니다. [Docker 방화벽 안내](https://docs.docker.com/engine/network/packet-filtering-firewalls/)

| 경계 | 배포 기준 |
|---|---|
| 호스트 | 전용 운영 계정과 제한된 Docker 권한을 사용합니다. [Docker 권한 설명](https://docs.docker.com/engine/install/linux-postinstall/) |
| Gateway 컨테이너 | UID 1000과 읽기 전용 초기 입력을 사용합니다. Compose에서 Linux capability를 제거하고 권한 상승을 막습니다. 입력 폴더는 그 UID가 읽을 수 있게 권한을 맞춥니다. |
| 앱과 DB | 첫 계정 생성 뒤 공개 등록을 닫고 앱 전용 DB 계정을 사용합니다. 채팅과 첨부 볼륨은 원문을 담을 수 있어 저장소를 암호화합니다. |
| 자격과 통신 | `.env`와 비밀 파일 접근을 제한합니다. Gateway용 CA와 호스트 이름을 검증하고 승인한 제공자 주소로만 나가도록 호스트에서 통제합니다. |
| 백업과 복구 | 런타임 자격, 감사, 채팅, 첨부를 암호화된 백업에 보관합니다. 새 볼륨에서 복구한 뒤 이전 버전 복귀도 확인합니다. |

호스트 방화벽, 외부망 접근 차단, 저장 암호화와 복구는 배포 대상의 실측을 기준으로 인수합니다.
