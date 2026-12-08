# 채팅 앱의 중앙 모델 목록 관리

LibreChat의 선택형 승인 연결과 Open WebUI의 선택형 Pipe에 같은 모델 목록 파일을 연결할 수 있습니다. 채팅 사용자는 이 목록에서 모델을 선택합니다. 운영자는 목록과 각 모델의 제공자 연결을 관리합니다.

## 게이트웨이 준비

1. 제공자 카탈로그에서 사용할 모델을 확인하고 합성 요청으로 생성 권한과 리전을 점검합니다. 모델마다 같은 보호 정책을 적용한 게이트웨이 인스턴스를 별도 로컬 HTTPS 포트에 둡니다. 각 인스턴스의 `provider.model`은 실제 호출할 모델을 지정합니다.
2. 각 앱에 전용 출처 토큰을 발급하고 사용할 인스턴스에 그 출처를 등록합니다. 같은 앱이 여러 인스턴스를 쓸 때는 그 앱의 전용 토큰과 지정 CA를 해당 인스턴스들에서 인식하도록 구성합니다.
3. 구성 파일과 TLS·Vault·감사가 준비됐는지 `prompt-airlock check CONFIG.json`으로 확인합니다. 제공자 자격 갱신은 게이트웨이 밖에서 수행합니다. [자격 증명 관리](adr/0026-short-lived-provider-credential.md)

두 앱의 관리자가 파일 경로를 지정합니다. 채팅 사용자는 제공자 주소나 자격 증명을 입력하지 않습니다. 앱 서버에서 확인할 수 있는 HTTPS 루프백만 목록에 등록할 수 있습니다.

### 여러 모델 설정을 한 번에 준비하기

사용할 제공자마다 기존 게이트웨이 설정 파일을 하나 준비합니다. `templates.json`의 키는 `model-policy.json`에서 사용한 `provider` 이름, 값은 설정 파일 경로입니다. 경로는 `templates.json` 위치를 기준으로 해석합니다. `cloud-catalog.json`과 `local-catalog.json`은 각 계정에서 조회한 `{ "provider": "cloud", "models": ["configured-model"] }` 형식의 목록입니다.

```powershell
node examples/prepare-model-gateway.mjs --batch templates.json model-policy.json new-gateways cloud-catalog.json local-catalog.json
```

새 출력 폴더에서 `config-<id>.json`과 `routes.candidate.json`을 확인합니다. 기존 목록의 운영자 허용 및 제공자 조회 조건을 만족하는 항목만 생성합니다. 각 설정은 모델 행의 고유 포트와 같은 템플릿의 보호·인증 설정을 사용합니다. 게이트웨이는 로컬 루프백에 둡니다.

각 인스턴스에 전용 작업 위치를 지정하고 `prompt-airlock check`와 승인된 합성 응답 검증을 마친 뒤 실제 앱 목록을 게시합니다. 추가는 새 행과 미사용 포트를 지정하고, 교체는 행의 `providerModel`을 변경합니다. 제거는 `enabled`를 `false`로 지정해 목록을 먼저 다시 게시한 뒤 인스턴스를 중지합니다. 재설정 때마다 새 출력 폴더를 사용합니다.

### 중앙 파일에서 추론 강도 바꾸기

로컬 CLI에서 `result_format`이 `json_lines`인 연결의 설정은 운영자가 관리합니다. `model-policy.json`에서 해당 모델의 행에 `"reasoningEffort": "high"`를 추가하세요. 지원 값은 `low`, `medium`, `high`, `xhigh`, `max`, `ultra`입니다. 선택한 모델 카탈로그에 표시된 값만 사용하세요. 필드를 지우고 적용하면 모델 기본값을 사용합니다. HTTPS 연결과 `json` 실행 형식에는 이 필드를 사용하지 않습니다.

아래 명령은 `local-template.json`의 출처·TLS 등 기존 설정을 유지하면서 `office-local` 행의 `providerModel`과 `reasoningEffort`를 새 파일에 적용합니다. `local`은 같은 행에 지정한 `provider` 값입니다. Windows PowerShell에서도 같은 명령을 사용합니다.

```powershell
node examples/prepare-model-gateway.mjs local-template.json model-policy.json office-local local local-next.json
```

`local-next.json`은 아직 존재하지 않는 경로에 씁니다. `prompt-airlock check local-next.json`을 통과하면 대상 게이트웨이를 이 설정으로 다시 기동합니다. 대기 중인 승인은 먼저 완료하거나 취소하세요. 강도만 바꾼 경우 두 앱의 모델 목록을 다시 게시할 필요가 없습니다. 이전 설정으로 다시 기동하면 이전 강도로 돌아갑니다.

### 모델 바꾸기

게시된 모델끼리 전환하려면 앱의 모델 메뉴에서 고릅니다. 다른 제공자나 모델로 시작할 때는 새 대화에서 선택하세요. 중앙에서 새 모델을 추가하려면 카탈로그의 정확한 ID를 `providerModel`에 쓰고 새 별칭·로컬 포트로 게이트웨이를 준비한 뒤 목록을 게시합니다. `id`나 표시명만 바꾸면 실제 모델은 그대로입니다.

## 모델 목록과 갱신

[목록 예시](../examples/model-routes.example.json)를 복사해 운영자가 소유한 `models.json`으로 준비합니다.

| 필드 | 값 |
|---|---|
| `id` | 모델 선택 ID. 소문자 영숫자로 시작하고 소문자 영숫자, 점, 밑줄, 하이픈을 사용합니다. 최대 80자이며 목록에서 고유합니다. |
| `label` | 모델 표시명입니다. Open WebUI 메뉴에 표시됩니다. LibreChat의 기본 메뉴는 `id`를 표시합니다. |
| `origin` | 모델에 대응하는 로컬 게이트웨이 HTTPS 주소입니다. `https://127.0.0.1:PORT` 형식이며 주소도 목록에서 고유해야 합니다. |

운영자가 제공자 목록을 새로 불러올 때는 제공자 카탈로그와 준비된 인스턴스, 운영자의 사용 허용 목록에 모두 들어 있는 모델만 게시합니다. 카탈로그 조회 성공만으로 실제 생성 권한이 확정되지는 않습니다. 잘못된 주소, 중복 ID, 누락된 파일은 사용할 수 있는 모델로 처리하지 않습니다.

제공자별 조회 결과를 `{"provider":"cloud","models":["sample/model"]}` 형식으로 저장합니다. 운영자 정책은 아래 항목들의 배열입니다. `providerModel`은 제공자가 반환한 ID이고 `id`는 앱의 메뉴에 나타나는 별칭입니다.

```json
[
  {
    "provider": "cloud",
    "providerModel": "sample/model",
    "id": "cloud-chat",
    "label": "관리형 모델",
    "origin": "https://127.0.0.1:18744",
    "enabled": true
  }
]
```

각 조회 결과를 갱신한 뒤 아래 명령으로 두 앱의 공통 목록을 게시합니다. 조회되지 않은 모델이나 `enabled: false`인 모델은 게시에서 제외됩니다.

```sh
node examples/publish-model-routes.mjs models.json model-policy.json cli-catalog.json cloud-catalog.json
```

앱에는 파일의 **부모 디렉터리**를 읽기 전용으로 연결합니다. 임시 파일에 새 내용을 쓴 뒤 같은 디렉터리에서 원자적으로 교체하면 모델 목록을 다시 조회할 때 반영됩니다. 필요하면 브라우저를 새로고침합니다. 모델을 비활성화하려면 목록에서 빼고, 동일 주소의 제공자·모델을 바꿀 때는 기존 배치를 정리한 후 새 주소로 등록합니다.

## LibreChat

1. [선택형 승인 연결](../examples/librechat/README.md)의 고정 이미지와 준비 절차를 사용합니다.
2. `PROMPT_AIRLOCK_MODEL_ROUTES_FILE=/run/pa-models/models.json`을 앱 서버 환경에 추가합니다. 기존 전용 사용자 ID, 서버 출처 토큰 파일, CA를 지정합니다.
3. `librechat.yaml`에서 기존 단일 모델을 강제하는 `modelSpecs` 섹션을 제거합니다. `Prompt Airlock Approval` 이름과 나머지 custom endpoint 제한을 유지합니다.
4. 일반 저장 대화에서 모델 선택기 → Prompt Airlock Approval을 열고 표시된 모델 ID를 선택합니다.

## Open WebUI

1. [선택형 Pipe](../examples/open-webui/README.md)를 최신 예제 소스로 설치합니다. `PROMPT_AIRLOCK_MODEL_ROUTES_FILE=/run/pa-models/models.json`과 기존 전용 사용자 파일, 출처 토큰, CA를 지정합니다.
2. 처음 노출하는 모델은 관리자 모델 설정에서 파일, 기본 도구, 메모리, 검색, 코드 실행을 끕니다. 이 Pipe는 텍스트 대화만 처리합니다. 제목·태그 등 자동 작업은 기존 설정대로 비활성화합니다.
3. 새 일반 저장 대화의 모델 선택기에서 원하는 표시명을 고릅니다.

기존 단일 모델 연결은 두 앱 모두 중앙 목록 환경 변수를 제거하고 원래 출처 주소를 지정해 사용합니다.

## 승인과 검수

- 합성 문장으로 모델마다 정상 응답과 가명 연락처 복원을 확인합니다. 앱 선택 모델과 해당 게이트웨이의 제공자 기록을 대조합니다.
- 승인 대기, 취소, 정책 차단에서는 제공자 호출이 증가하지 않아야 합니다. 승인 후에는 처음 선택한 모델에 같은 요청이 한 번 전달돼야 합니다.
- 승인 대기 중 운영자가 모델을 제거하거나 주소를 바꾸면 해당 턴의 승인·재전송은 중단됩니다. 다른 모델을 사용하려면 새 대화에서 다시 선택합니다.
- 로컬 CLI 연결은 같은 채팅의 사용자·모델 이력과 첨부에서 추출한 텍스트를 사용합니다. 새 요청마다 이력과 첨부를 다시 검사하고 보호된 텍스트만 전달합니다. 이전 응답까지 포함된 확인·편집은 새 요청의 판정에 따릅니다.

## 운영 중 오류 구분

| 신호 | 확인과 대응 |
|---|---|
| `provider_auth_error` | 사용 중인 자격과 해당 프로젝트의 호출 권한을 확인합니다. 단기 토큰은 유효기간 전에 갱신합니다. 발급 성공과 토큰 형식을 확인한 뒤에만 보호 파일을 교체합니다. 실패하면 기존 파일을 보존하고 만료 전에 다시 시도합니다. [자격 증명 관리](adr/0026-short-lived-provider-credential.md) |
| `provider_rate_limited` | 선택 모델의 리전·할당량·가용 용량을 확인합니다. 다른 모델을 선택해 새 요청을 보낼 수 있습니다. |
| 승인 처리 결과 불명확 | 원래 승인 표지가 만료될 때까지 해당 게이트웨이의 새 전송을 보류합니다. 사용자가 다른 모델을 선택해 별도 요청을 시작할 수 있습니다. |

승인한 요청을 자동 재전송하거나 다른 모델에 전달하지 않습니다. 명시적인 제공자 인증·한도 오류는 승인 표지를 소모한 뒤 받은 응답이므로 같은 모델도 이후 새 요청을 받을 수 있습니다.
