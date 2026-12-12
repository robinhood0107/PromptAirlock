# NAS에서 Portainer로 LibreChat 실행

Linux amd64 NAS의 Portainer에서 Docker Standalone 환경을 사용합니다. 두 번째 접속 주소가 선택 사항인 이 파일은 Compose 2.24.2 이상에서 사용합니다. 구형 Compose로 한 주소만 열려면 `ports` 목록에서 `PA_WEB_BIND_IP_2`가 들어간 줄을 뺍니다. [일반 Linux 서버 설치](README.md)

배포 이미지는 `mongo:8.0.40`, `librechat/librechat:v0.8.9`, `pjjpjj111/prompt-airlock:latest` 세 종류입니다. 스크립트와 기본 설정은 Prompt Airlock 이미지가 제공합니다. 처음 설치하거나 이전 배포에서 올릴 때는 Portainer에서 최신 Gateway 이미지를 다시 받습니다.

스택을 배포할 때 `gateway`와 `gateway-volumes`가 `latest`를 다시 받습니다. 기존 스택은 이름과 데이터 경로를 유지한 채 `Update the stack`을 실행합니다. 이전 정식판으로 복구할 때는 Editor에서 두 서비스의 이미지 태그를 모두 같은 이전 버전으로 바꿉니다. [이미지 버전 규칙](README.md#이미지-버전-규칙)

x86-64 NAS에서 AVX가 없다면 `PA_MONGO_IMAGE=mongo:4.4.30`을 지정하고 새 스택 이름과 빈 저장 위치를 사용합니다. 4.4의 첫 실행에서 기존 MongoDB 데이터가 감지되면 기동을 중단합니다. MongoDB 4.4는 지원이 끝났으므로 접근을 제한한 호환 환경에 사용합니다. [MongoDB 지원 일정](https://www.mongodb.com/legal/support-policy/legacy)

## 1. 저장 위치를 정합니다

`PA_DATA_ROOT`를 비워 두면 Docker가 현재 스택 이름으로 저장 볼륨을 자동 생성합니다. 계정·대화·첨부·탐지 모델·Gateway 설정과 감사 로그는 볼륨을 삭제하기 전까지 보존됩니다. 같은 스택 이름을 사용하면 컨테이너를 다시 만들어도 기존 볼륨을 연결합니다. `PA_FETCH_MODELS=true`로 첫 실행에 탐지 모델을 준비합니다.

NAS의 특정 폴더에 저장하려면 `PA_DATA_ROOT`에 절대 경로를 넣습니다. 아래는 `/volume1/docker/prompt-airlock`을 사용하는 예입니다. 새 경로를 준비할 때 NAS 터미널에서 실행합니다.

```sh
root=/volume1/docker/prompt-airlock
sudo mkdir -p "$root/gateway-input" "$root/models" "$root/app-trust" \
  "$root/gateway-runtime" "$root/gateway-audit" "$root/mongo" "$root/uploads"
sudo chown 1000:1000 "$root/gateway-input" \
  "$root/models" "$root/app-trust" "$root/gateway-runtime" "$root/gateway-audit" "$root/uploads"
```

```text
PA_DATA_ROOT/
├── gateway-input/
├── models/
├── app-trust/
├── gateway-runtime/
├── gateway-audit/
├── mongo/
└── uploads/
```

- 공개 CA를 사용하는 제공자는 폴더를 비워 둡니다. 2단계 환경변수를 넣으면 전용 컨테이너가 자격 전용 메모리 볼륨에 `provider.bin`을 권한 `0600`으로 만듭니다. Docker 호스트의 `local` 볼륨 드라이버가 `tmpfs`를 지원해야 합니다.
- SSH 없이 백업을 설치하려면 File Station에서 `PA_DATA_ROOT` 아래의 `models/`에 검증된 `prompt-airlock-ner.tar.gz`를 업로드합니다. 본 스택에 `PA_FETCH_MODELS=false`를 넣고 갱신하면 `gateway-models`가 압축 파일과 모델의 SHA-256을 검증한 뒤 `models/ner/`에 설치합니다.
- `PA_FETCH_MODELS=true`를 쓰면 원본 고정 커밋에서 모델을 내려받습니다. 같은 압축 파일을 제공하는 HTTPS 주소가 있다면 `PA_MODEL_BACKUP_URL`을 지정해 원본 실패 때 사용합니다. `PA_FETCH_MODELS=false`이면 원본을 건너뛰고 이 주소를 사용합니다. 검증된 모델이 이미 설치되어 있으면 재사용합니다.
- 브리지 배포의 Gateway 인증서는 `gateway-input/certs/bridge/`에서 별도로 준비합니다. 자체 인증서를 쓰려면 이 폴더에 `server.pem`, `server.key`, `ca.pem`을 두고 서버 인증서의 SAN에 `DNS:gateway`를 포함합니다. 사설 CA를 쓰는 외부 제공자의 CA는 `gateway-input/certs/provider-ca.pem`에 둡니다.

처음부터 시작하려면 기존 스택을 중지하고 새 이름의 스택과 빈 저장 위치를 선택합니다. 기존 데이터를 이 구성으로 이관할 때는 첫 배포에 원래 앱·DB 자격을 함께 지정합니다. 앱 자격은 `app-trust/settings.json`, DB 초기화 자격은 `db_auth` 볼륨에 저장되므로 접근을 제한하고 암호화 백업에 포함합니다. 기존 스택을 업데이트할 때는 현재의 `PA_DATA_ROOT` 값과 스택 이름을 유지합니다. 저장 방식을 바꾸면 새 저장 위치에 연결되므로, 기존 계정과 대화를 이어 쓰려면 먼저 데이터를 옮깁니다. Docker 볼륨을 사용하는 스택을 내릴 때는 볼륨 삭제 옵션을 선택하지 않습니다.

## 2. Portainer에 스택을 등록합니다

1. `Stacks → Add stack → Web editor`에서 아래 링크를 열고 YAML 전체를 붙여넣습니다. 기존 스택은 같은 이름과 저장 경로로 Editor를 갱신합니다. [Portainer Compose Raw 파일](https://raw.githubusercontent.com/robinhood0107/PromptAirlock/main/deploy/librechat/compose.portainer.yaml)
2. Vertex로 새 스택을 올리는 경우 샘플의 프로젝트 ID와 모델 ID를 바꾸고 서비스 계정 JSON을 채웁니다. 기존 스택은 쓰던 환경변수를 유지합니다. 앱 암호화 키, DB 암호, 세션 비밀과 Gateway 출처 토큰은 첫 기동 때 만들고 볼륨에 저장합니다. [환경변수 샘플](portainer.env.example)

   ```dotenv
   PA_DATA_ROOT=
   PA_WEB_PORT=43280
   PA_WEB_URL=
   PA_FETCH_MODELS=true
   ALLOW_REGISTRATION=true
   PA_PROVIDER_URL=https://aiplatform.googleapis.com/v1/projects/PROJECT_ID/locations/global/publishers/google/models/MODEL_ID:generateContent
   PA_PROVIDER_MODEL=MODEL_ID
   PA_PROVIDER_PROTOCOL=generate_content
   PA_PROVIDER_CREDENTIAL_MODE=bearer
   PA_MONGO_IMAGE=
   PA_VERTEX_JSON=
   PA_MODEL_BACKUP_URL=
   PA_DNS_SERVER=
   PA_WEB_BIND_IP=192.168.1.50
   PA_WEB_BIND_IP_2=
   ```

   | 변수 | 입력값 |
   |---|---|
   | `PA_DATA_ROOT` | 비우면 Docker 관리 볼륨을 씁니다. NAS 폴더를 쓴다면 현재 스택의 절대 경로를 유지합니다. |
   | `PA_WEB_PORT` | LibreChat 접속 포트입니다. 생략하면 `3080`입니다. 위 예시는 `43280`을 사용합니다. |
   | `PA_WEB_URL` | 기존 HTTPS 프록시가 있으면 브라우저에 표시되는 접속 주소를 넣습니다. 비우면 첫 번째 바인딩 IP와 포트로 주소를 만듭니다. |
   | `PA_FETCH_MODELS` | `true`면 탐지 모델을 검증된 원본에서 받습니다. 로컬 백업이나 백업 URL만 사용하려면 `false`로 둡니다. |
   | `ALLOW_REGISTRATION` | 첫 계정을 만들 때만 `true`로 두고 가입 뒤 `false`로 되돌립니다. |
   | `PA_PROVIDER_URL` | 제공자의 HTTPS 호출 주소 전체입니다. 위 예시의 `PROJECT_ID`와 `MODEL_ID`를 실제 값으로 교체합니다. |
   | `PA_PROVIDER_MODEL` | URL에 넣은 것과 같은 모델 ID입니다. |
   | `PA_PROVIDER_PROTOCOL` | Vertex의 `:generateContent`는 `generate_content`, Chat Completions 호환 URL은 `chat_completions`입니다. |
   | `PA_PROVIDER_CREDENTIAL_MODE` | Vertex 서비스 계정은 `bearer`입니다. API 키는 제공자가 쓰는 `bearer` 또는 `api_key_header`로 맞춥니다. |
   | `PA_MONGO_IMAGE` | 비우면 `mongo:8.0.40`입니다. AVX가 없는 NAS의 새 스택은 빈 DB 저장 위치에서 `mongo:4.4.30`을 사용합니다. |
   | `PA_VERTEX_JSON` | 서비스 계정 JSON 파일 전체를 Portainer의 값 한 칸에 붙여 넣습니다. 다른 자격 입력은 비워 둡니다. |
   | `PA_MODEL_BACKUP_URL` | 검증된 모델 압축 파일을 받을 HTTPS 주소입니다. 백업 URL이 없으면 비워 둡니다. |
   | `PA_DNS_SERVER` | NAS가 접근할 수 있는 DNS 서버 IP입니다. 비우면 Docker의 기존 DNS 설정을 사용합니다. |
   | `PA_WEB_BIND_IP` | LibreChat 포트를 열 NAS의 실제 IPv4 주소입니다. 비우면 `127.0.0.1`에 엽니다. |
   | `PA_WEB_BIND_IP_2` | 같은 포트를 열 NAS의 두 번째 IPv4 주소입니다. 한 곳에서만 접속하면 비워 둡니다. 두 개를 지정할 때는 NAS에 설정된 개별 주소를 사용합니다. |

3. 제공자 자격 입력 방식 한 가지만 선택합니다. 나머지 입력값은 비워 둡니다.

   | 방식 | 넣을 환경변수 |
   |---|---|
   | 고정 API 키 | `PA_PROVIDER_API_KEY`에 키 원문을 넣습니다. 제공자에 맞는 `PA_PROVIDER_CREDENTIAL_MODE`를 지정합니다. |
   | Vertex JSON 전체 | 서비스 계정 파일 내용을 `PA_VERTEX_JSON` 값 한 칸에 그대로 붙여 넣습니다. 여러 줄과 키의 줄바꿈은 자동으로 처리합니다. `PA_PROVIDER_CREDENTIAL_MODE=bearer`를 사용합니다. |
   | Vertex 항목별 | JSON에서 `client_email`을 `PA_VERTEX_CLIENT_EMAIL`에, `private_key`를 `PA_VERTEX_PRIVATE_KEY`에 넣습니다. 키 안의 줄바꿈은 `\n`으로 입력해도 됩니다. `PA_PROVIDER_CREDENTIAL_MODE=bearer`를 사용합니다. |

   Vertex의 프로젝트, 리전, 모델은 호출 주소인 `PA_PROVIDER_URL`에 지정합니다. `generateContent` API는 `PA_PROVIDER_PROTOCOL=generate_content`를 사용합니다. 재발급 주소는 전용 컨테이너가 고정값을 사용하며, 응답의 유효기간을 보고 만료 전에 `provider.bin`을 교체합니다. Gateway는 다음 요청부터 새 값을 읽습니다. [서비스 계정 토큰 발급](https://developers.google.com/identity/protocols/oauth2/service-account)

   Portainer와 Docker 호스트 관리자는 입력한 자격을 열람할 수 있습니다. 스택 환경변수와 백업 접근을 관리자로 제한합니다. 설정 확인은 값이 출력되는 `docker compose config` 대신 `docker compose config --quiet`를 사용합니다.

4. `Deploy the stack`을 누릅니다. `gateway-volumes`, `gateway-tls`, `gateway-config`, `gateway-models`는 `Exited (0)`, `gateway-credential`, Gateway와 MongoDB는 `healthy`, LibreChat `api`는 `running`이면 정상입니다. 제공자 모델이나 자격을 바꿀 때는 환경변수를 수정하고 `Update the stack`을 실행합니다. [Portainer 스택 등록](https://docs.portainer.io/user/docker/stacks/add)

LibreChat은 DB와 내부 TLS 인증서 준비가 끝나면 시작합니다. 모델 준비 중에도 로그인 화면을 열 수 있고, 채팅 전송에는 정상 Gateway가 필요합니다. Gateway는 기동할 때 전체 준비 검사를 하고 이후에는 프로세스와 수신 포트를 확인합니다.

MongoDB는 시작 시 복구에 60초의 유예를 두고 로컬 `ping`을 검사합니다. 검사 한 번의 제한은 기본 30초이며 Portainer의 `PA_MONGO_HEALTH_TIMEOUT`으로 조정합니다. 실패 기록만 보려면 NAS에서 `docker inspect --format '{{json .State.Health}}' 스택이름-mongodb-1`을 실행합니다. 전체 Inspect 출력에는 DB 비밀번호가 들어 있습니다.

MongoDB는 기동 전에 `mongo` 폴더의 소유자 권한을 맞추고 실제 DB 계정으로 접근을 확인합니다. `mongodb: cannot access /data/db`가 나오면 NAS에서 `mongo` 폴더의 마운트와 쓰기 권한을 확인합니다. 같은 스택을 갱신할 때는 기존 `PA_DATA_ROOT`와 DB 폴더를 그대로 사용합니다.

`gateway-volumes`는 NAS에 연결한 앱 폴더의 소유자에게 쓰기와 탐색 권한을 부여합니다. 이 단계에서 권한 오류가 나거나 `gateway-tls`가 여전히 `gateway-input` 또는 `app-trust`에 쓸 수 없다고 표시하면 Portainer의 해당 컨테이너 로그를 확인합니다. NAS 공유 폴더의 ACL이 쓰기를 막는다면 표시된 폴더에서 앱 UID 1000의 권한을 확인합니다.

기존 루프백 스택을 갱신하면 브리지용 인증서를 별도로 자동 생성합니다. 기존 인증서와 데이터는 원래 위치에 남습니다. 브리지용 인증서 파일이 이미 있다면 세 파일을 함께 검증합니다.

초기화 컨테이너의 `Exited (0)`은 정상 완료 기록입니다. 그대로 두어도 되고, 화면에서 정리하려면 스택이 정상 기동한 뒤 `gateway-volumes`, `gateway-tls`, `gateway-config`, `gateway-models` 컨테이너를 삭제합니다. 볼륨은 보존합니다. 다음 스택 배포 때 Compose가 필요한 초기화 컨테이너를 다시 만듭니다.

## 3. 접속하고 첫 계정을 만듭니다

1. 같은 내부망에서 `http://NAS내부IP:43280`을 엽니다. 직접 HTTP로 접속하는 동안 브라우저와 NAS 사이의 로그인 정보는 암호화되지 않으므로 신뢰하는 내부망으로 접근을 제한합니다. 기존 HTTPS 프록시를 사용하는 경우 프록시 대상을 NAS 내부 IP와 `PA_WEB_PORT`로 지정합니다.
2. 새 DB에서는 가입 화면에서 정한 첫 이메일과 암호가 관리자 계정이 됩니다. 가입한 뒤 `ALLOW_REGISTRATION=false`로 바꾸고 스택을 갱신합니다. 이후 계정은 LibreChat 컨테이너에서 `npm run create-user`로 추가하고 `npm run reset-password`로 암호를 재설정합니다.

스택의 모든 서비스는 `<스택이름>_default` 브리지 하나에 연결됩니다. Portainer의 `Networks`에서 실제 서브넷을 확인합니다. NAS에는 LibreChat의 웹 포트만 공개합니다. 방화벽에서 웹 포트로 들어오는 연결은 허용할 내부망 대역으로 제한합니다. 외부 모델을 쓴다면 브리지 대역의 DNS 및 HTTPS 아웃바운드 규칙을 적용합니다. NAS 외부에서 보게 되는 발신 IP는 Docker의 NAT를 거쳐 NAS IP일 수 있습니다.

Vertex 토큰 발급이 실패하면 `gateway-credential` 로그에서 실패 항목을 확인합니다. 전용 컨테이너는 기존 파일을 보존하고 다시 시도합니다.

| 로그 | 확인할 곳 |
|---|---|
| `ENOTFOUND`, `EAI_AGAIN` | Portainer 환경변수에 NAS가 접근할 수 있는 DNS 서버의 IP를 `PA_DNS_SERVER`로 넣고 스택을 갱신합니다. |
| `timeout`, `ECONNREFUSED`, `ENETUNREACH` | NAS에서 `oauth2.googleapis.com`으로 나가는 HTTPS 443 연결을 확인합니다. |
| `CERT_` 또는 `UNABLE_TO_` 오류 | NAS 시각과 컨테이너가 받은 TLS 인증서 체인을 확인합니다. |
| `invalid_grant`, `invalid_client`, `unauthorized_client` | NAS 시간 동기화와 서비스 계정·키 상태를 확인합니다. 시각 차이가 감지되면 초 단위로 표시합니다. |
| `Provider credential storage is not writable` | Docker가 `provider_credential` 볼륨을 앱 UID 1000이 쓸 수 있는 tmpfs로 연결했는지 확인합니다. |

`PA_DNS_SERVER`를 하나 지정하면 토큰 발급기, Gateway와 모델 설치기에서 같은 DNS를 사용합니다. 비워 두면 기존 Docker DNS 설정을 따릅니다. 가정 NAS에서 공개 DNS를 사용할 수 있다면 `PA_DNS_SERVER=1.1.1.1`로 시험할 수 있습니다. 별도 DNS 정책이 있는 네트워크에서는 라우터나 관리자가 지정한 DNS의 IP를 사용합니다.

MongoDB 비밀번호를 바꿀 때는 DB 내부 자격과 Portainer 환경변수를 함께 갱신합니다.
