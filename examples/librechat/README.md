# LibreChat 선택형 전송 확인

이 예제는 LibreChat v0.8.9의 기존 채팅·편집 화면에 전송 확인을 연결합니다. 앱 기본 배포는 [공식 이미지의 로컬 배포](../../deploy/librechat/README.md)를 따릅니다. 선택형 이미지는 별도의 합성 검수 환경에 준비합니다.

## 고정 소스와 빌드

| 입력 | 기준 |
|---|---|
| LibreChat v0.8.9 | d4e85d2205c78413ee27d631d7e3b7313556f21d |
| 위 커밋의 공식 소스 tar.gz SHA-256 | 619e7c75b203df7e451e186ae9189faa289f3ba846afe4b11fd7a4a4abe1ee08 |
| 이 디렉터리의 approval.patch SHA-256 | ed6275fdd12062cf5e1b540bed9e7caaf349064fce1421b8750d60a1dc3d3d8b |
| 이 디렉터리의 Dockerfile.approval SHA-256 | db33317bef088108d7fd18d6712d157ce1d2fb2b4a128b4962b6b3805c74105d |

1. 저장소 루트에서 아래 명령을 실행합니다. 소스 압축 파일의 해시를 검증한 뒤 풀고, 외부 개발용 링크 `prep-stream-dev-restack`는 제외합니다.

   ```sh
   example_dir="$PWD/examples/librechat"
   source_dir="$(mktemp -d)"
   archive="$source_dir/librechat.tar.gz"
   curl -fL https://codeload.github.com/danny-avila/LibreChat/tar.gz/d4e85d2205c78413ee27d631d7e3b7313556f21d -o "$archive"
   printf '%s  %s\n' '619e7c75b203df7e451e186ae9189faa289f3ba846afe4b11fd7a4a4abe1ee08' "$archive" | sha256sum -c - &&
     tar --exclude='*/prep-stream-dev-restack' --strip-components=1 -xzf "$archive" -C "$source_dir"
   ```

2. 같은 셸에서 승인 패치를 적용합니다. 개인 키까지 쓰는 경우 이 단계 다음에는 [개인 키 이미지 빌드](../../docs/librechat-personal-accounts.md#로컬-compose-구성)로 이어갑니다.

   ```sh
   git -C "$source_dir" -c core.autocrlf=false apply --check --whitespace=error "$example_dir/approval.patch"
   git -C "$source_dir" -c core.autocrlf=false apply --whitespace=error "$example_dir/approval.patch"
   ```

3. 승인 화면만 쓸 경우 아래 명령으로 이미지까지 빌드합니다. 이미지에는 원본 MIT 고지를 포함합니다. [원본 고지](LICENSE.LibreChat)

   ```sh
   docker build --platform linux/amd64 --pull=false \
     --file "$example_dir/Dockerfile.approval" \
     --tag librechat-prompt-airlock-approval:0.8.9-local "$source_dir"
   ```

Dockerfile은 Node 24.22.3 Alpine 이미지와 uv 0.6.13을 SHA-256으로 고정합니다. Alpine 패키지 17개의 버전을 명시하고 소스의 npm 잠금 파일은 `npm ci`로 적용합니다. 기본 CDN에 고정 OpenSSL 패키지가 없을 때는 [Alpine 공식 미러 목록](https://mirrors.alpinelinux.org/)에 있는 Latigo 미러의 서명된 저장소를 사용합니다.

표준 Dockerfile로 다시 빌드한 개인 키용 Linux amd64 로컬 이미지의 digest는 `sha256:8d6cc5fbbe2447c11cec5ffd23f8d4604502487b180b20a60d1c905f0ff792cf`입니다. 검수에 사용한 이미지의 식별자입니다. 다른 호스트에서 다시 빌드했거나 레지스트리를 사용할 때는 해당 환경에서 확인한 digest를 기록합니다.

## 연결 설정

1. 기존 로컬 배포 안내를 바탕으로 전용 LibreChat 앱, Gateway, MongoDB 및 시험 자료의 저장소를 구성합니다. 앱의 Node 프로세스에서 게이트웨이 HTTPS `127.0.0.1`로 연결할 수 있어야 하며, 브라우저가 접근할 앱 주소도 로컬로 제한합니다.
2. 선택형 앱에는 빌드한 태그와 [librechat.approval.yaml](librechat.approval.yaml)을 사용합니다. `CONFIG_PATH`을 가리키는 설정 파일로 읽기 전용 연결하고 `DOMAIN_CLIENT`는 실제 브라우저의 로컬 출처에 맞춥니다. 선택형 검수에는 `ENDPOINTS=custom`을 사용하고 제목·검색·요약·기억·외부 모델과 도구를 끕니다.
3. 새 검수 합성 사용자 하나를 만들고 등록을 닫습니다. 해당 사용자와 앱 서버의 전용 Gateway 출처를 연결합니다. 앱 서버에 다음 환경 변수를 설정합니다. 자격 파일은 보호된 읽기 전용 경로에 둡니다.

   | 변수 | 설정 |
   |---|---|
   | `PROMPT_AIRLOCK_IN_APP_APPROVAL` | `1` |
   | `PROMPT_AIRLOCK_APPROVAL_USER_ID` | 이 배치에서 허용할 LibreChat 합성 사용자의 ID |
   | `PROMPT_AIRLOCK_GATEWAY_ORIGIN` | 실제 로컬 Gateway HTTPS 주소 |
   | `PROMPT_AIRLOCK_GATEWAY_CA_FILE` | 동일 로컬 Gateway 인증서의 발급 CA 파일 |
   | `PROMPT_AIRLOCK_SOURCE_TOKEN_FILE` | 전용 Gateway 출처 토큰 파일 |

   자격 파일의 값은 브라우저에 제공하지 않습니다. 게이트웨이의 CA와 IP 검증은 앱 서버에서 수행합니다. 같은 출처를 다른 사용자·앱·직접 채팅 요청과 공유하면 이 예제의 전송 확인 범위를 벗어납니다.

4. 초기 앱 기동의 5분 보호 대기를 채운 뒤 새 대화에서 **Prompt Airlock Approval**을 선택합니다. 기본 비스트리밍 설정을 사용합니다. 화면에 확인이 나타날 때까지 게이트웨이는 외부로 보내지 않습니다.

여러 모델을 노출하려면 [중앙 모델 목록 설정](../../docs/central-model-routing.md#librechat)을 따릅니다. 기존 단일 모델 설정도 사용할 수 있습니다.

## 확인 화면과 검수

- **취소**는 대기 요청을 끝냅니다. **수정**은 기존 요청을 취소하고 원래 메시지의 편집기를 엽니다. 수정한 내용은 제출할 때 다시 검사합니다.
- **확인 후 보내기**는 앱 서버가 원래 요청을 승인하고 같은 바이트로 한 번 보내는 동작입니다. 다른 세션·턴, 만료된 상태 또는 이미 사용한 확인은 처리하지 않습니다.
- **정책 차단**에는 승인 선택지가 없습니다. 기존 정상 대화에서 분기한 뒤 별개의 정상 요청을 보낼 수 있습니다.

로컬에서 한국어 PDF, TXT, DOCX, XLSX, HWPX, HWP 첨부와 승인, 수정, 취소, 차단을 확인했습니다. 대화 다시 열기와 분기도 시험했습니다. 일반 앱 API, Responses, 저장 Agent, 도구, 자동 요약과 기억, 복수 프로세스, 공유 출처는 별도 검증이 필요합니다. [공통 승인 규격](../../docs/approval-integration.md), [검수 기록 #338](https://github.com/robinhood0107/PromptAirlock/issues/338)
