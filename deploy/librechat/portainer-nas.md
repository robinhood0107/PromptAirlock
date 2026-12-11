# NAS에서 Portainer로 LibreChat 실행

Linux amd64 NAS의 Portainer에서 Docker Standalone 환경을 사용합니다. Compose 2.23.1 이상이 필요합니다. [일반 Linux 서버 설치](README.md)

## 1. NAS에 폴더와 자격 파일을 둡니다

아래는 `/volume1/docker/prompt-airlock`을 데이터 경로로 사용하는 예입니다. 실제 NAS 경로에 맞춰 `root`와 `PA_DATA_ROOT`를 같은 값으로 지정합니다. 새 설치에서 NAS 터미널로 실행합니다.

```sh
root=/volume1/docker/prompt-airlock
sudo mkdir -p "$root/gateway-input/secrets" "$root/models" "$root/app-trust" \
  "$root/gateway-runtime" "$root/gateway-audit" "$root/mongo" "$root/uploads"
sudo chown 1000:1000 "$root/gateway-input" "$root/gateway-input/secrets" \
  "$root/models" "$root/app-trust" "$root/gateway-runtime" "$root/gateway-audit" "$root/uploads"
sudo chmod 700 "$root/gateway-input/secrets"
```

```text
PA_DATA_ROOT/
├── gateway-input/secrets/
│   └── provider.bin
├── models/
├── app-trust/
├── gateway-runtime/
├── gateway-audit/
├── mongo/
└── uploads/
```

- 공개 CA를 사용하는 제공자는 `gateway-input/secrets/provider.bin`만 준비합니다. `prompt-airlock protect-credential`에 API 키나 발급된 액세스 토큰을 표준 입력으로 전달해 이 파일을 만들고, 권한은 `0600`으로 둡니다. 서비스 계정 JSON은 별도 토큰 발급 환경에 둡니다. [자격 파일 준비와 토큰 갱신](../../docs/provider-credential-operations.md)
- `PA_FETCH_MODELS=true`이면 시작할 때 고정 커밋에서 모델, 토크나이저, 설정을 받아 SHA-256을 확인하고 `models/ner/`에 저장합니다. 오프라인이면 검증된 설치 묶음의 `share/models/` 내용을 `models/`에 넣고 `PA_FETCH_MODELS=false`로 둡니다.
- 첫 실행에 Gateway 설정, 내부 TLS 인증서와 공개 CA를 생성합니다. 사설 CA를 쓰는 외부 제공자는 `gateway-input/certs/provider-ca.pem`을 추가합니다. 자체 Gateway 인증서를 쓰는 경우 같은 폴더에 `server.pem`, `server.key`, `ca.pem`을 두고 SAN에 `IP:127.0.0.1`을 포함합니다.

## 2. Portainer에 스택을 등록합니다

1. `Stacks → Add stack → Web editor`에서 [단일 Compose 파일](compose.portainer.yaml) 전체를 붙여넣습니다.
2. `Environment variables`에 [변수 예제](portainer.env.example)를 채웁니다. 이미 운영 중인 스택의 비밀값은 기존 값을 사용합니다.

   ```dotenv
   PA_DATA_ROOT=/volume1/docker/prompt-airlock
   PA_FETCH_MODELS=true
   PA_WEB_PORT=38080
   ```

   | 변수 | 입력값 |
   |---|---|
   | `PA_WEB_PORT` | NAS에서 LibreChat이 듣는 포트입니다. 생략하면 `3080`입니다. |
   | `PA_WEB_URL` | HTTPS 프록시를 쓰면 브라우저에서 접속할 주소를 넣습니다. 예를 들어 `https://chat.example.com`입니다. SSH 터널로 접속하면 비워 둡니다. |
   | `PA_LIBRECHAT_REPO` | [기본 Compose](compose.yaml)의 `api.image`에서 버전과 digest 앞의 저장소 이름만 넣습니다. 단일 스택이 버전과 digest를 붙입니다. |
   | `PA_PROVIDER_URL`, `PA_PROVIDER_MODEL` | 제공자의 HTTPS API 전체 주소와 해당 모델 ID를 넣습니다. |
   | `PA_PROVIDER_PROTOCOL`, `PA_PROVIDER_CREDENTIAL_MODE` | Chat Completions 호환 API는 `chat_completions`, `bearer`를 씁니다. Generate Content API는 `generate_content`와 제공자가 요구하는 `bearer` 또는 `api_key_header`를 씁니다. |
   | `PROMPT_AIRLOCK_TOKEN`, `PA_ORIGIN_TOKEN_SHA256` | `docker run --rm --network none pjjpjj111/prompt-airlock:latest issue-token librechat` 한 번으로 받은 토큰과 SHA-256을 넣습니다. |
   | `CREDS_IV` | `openssl rand -hex 16`으로 만듭니다. |
   | `CREDS_KEY`, `JWT_SECRET`, `JWT_REFRESH_SECRET`, `MONGO_ROOT_PASSWORD`, `MONGO_APP_PASSWORD` | 각각 `openssl rand -hex 32`를 따로 실행해 만듭니다. |
   | `ALLOW_REGISTRATION` | 새 DB에서 첫 계정을 만드는 동안 `true`로 둡니다. |

3. `Deploy the stack`을 누릅니다. `gateway-config`와 `gateway-models`는 `Exited (0)`, Gateway와 MongoDB는 `healthy`, LibreChat `api`는 `running`이면 정상입니다. 기존 스택에서 값을 바꿀 때는 `Update the stack`을 사용합니다. [Portainer 스택 등록](https://docs.portainer.io/user/docker/stacks/add)

## 3. 접속하고 첫 계정을 만듭니다

| 접속 방법 | 설정 |
|---|---|
| NAS의 HTTPS 프록시 | 위 예시의 프록시 대상은 `http://127.0.0.1:38080`입니다. `PA_WEB_URL`에 지정한 HTTPS 주소를 브라우저에서 엽니다. |
| 다른 PC에서 SSH 터널 | `ssh -N -L 38080:127.0.0.1:38080 사용자@NAS주소`를 실행하고 그 창을 켜 둔 채 브라우저에서 `http://127.0.0.1:38080`을 엽니다. |

LibreChat, Gateway와 MongoDB는 NAS의 루프백에 바인딩됩니다. 새 DB에서는 가입 화면에서 정한 첫 이메일과 암호가 관리자 계정이 됩니다. 가입한 뒤 `ALLOW_REGISTRATION=false`로 바꾸고 스택을 갱신합니다. 이후 계정은 LibreChat 컨테이너에서 `npm run create-user`로 추가하고 `npm run reset-password`로 암호를 재설정합니다.

첫 실행이 끝나면 실행 중인 Gateway는 NAS의 `gateway-runtime/secrets/provider.bin`을 읽습니다. 토큰 갱신은 이 파일에 적용합니다. MongoDB 비밀번호를 바꿀 때는 DB 내부 자격과 Portainer 환경변수를 함께 갱신합니다. [운영 자격 교체](../../docs/provider-credential-operations.md)
