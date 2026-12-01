# Open WebUI 채팅 전송 확인

이 예제는 [Open WebUI v0.13.5](https://github.com/open-webui/open-webui/tree/926f826eaef6179c092a936eede6c7363e425975)의 공식 Pipe Function을 사용합니다. 기준 이미지는 `ghcr.io/open-webui/open-webui:v0.13.5@sha256:e0dc5a8bf5c71cadf339d1e7b9408b357da75fb2854f82cad57a1609fadf2a22`입니다. 선택형 플러그인은 앱의 기존 Python 실행 환경과 확인 대화상자를 사용합니다. [공통 승인 규격](../../docs/approval-integration.md)도 적용됩니다.

## 준비와 활성화

1. 전용 단일 앱 프로세스에서 한 사용자와 게이트웨이 출처를 1:1로 묶습니다. 서버가 실제 `127.0.0.1`에서 게이트웨이 HTTPS로 접근할 수 있어야 합니다. 출처는 `o-only`로 등록합니다. 앱 전송 이외의 클라이언트에 같은 출처를 부여하지 않습니다. 관리자만 플러그인을 설치하고 승인에 사용하는 계정과 대화 작성 권한을 제한합니다.
2. 앱 프로세스에 아래 설정을 줍니다. 비밀값은 접근 제한한 서버 파일에 둡니다.

   | 변수 | 값 |
   |---|---|
   | `PROMPT_AIRLOCK_PIPE_ORIGIN` | `https://127.0.0.1:<Gateway 포트>` |
   | `PROMPT_AIRLOCK_PIPE_CA_FILE` | IP SAN이 맞는 게이트웨이 인증서를 발급한 CA 파일 |
   | `PROMPT_AIRLOCK_PIPE_TOKEN_FILE` | 전용 게이트웨이 출처의 Bearer 값이 든 파일 |
   | `PROMPT_AIRLOCK_PIPE_USER_FILE` | 승인할 Open WebUI 사용자 ID 하나가 든 파일 |

3. **Admin Panel → Functions**에서 `prompt_airlock`이라는 함수 ID로 [Pipe 소스](prompt_airlock_pipe.py)를 붙여넣고 활성화합니다. 설치한 함수에 `requirements` 또는 외부 모델 주소를 추가할 필요가 없습니다. 이 함수가 외부 제공자 모델 목록을 가져오는 일도 없습니다. [공식 Pipe](https://docs.openwebui.com/features/extensibility/plugin/functions/pipe/) · [공식 Events](https://docs.openwebui.com/features/extensibility/plugin/development/events/)
4. **Workspace → Models**에서 함수 모델의 내장 모델을 재정의합니다. 모델 ID는 `prompt_airlock`, Base Model은 비워 두고, `meta.capabilities.builtin_tools=false`, `meta.capabilities.file_context=false`를 지정합니다. 공식 관리 API의 `POST /api/v1/models/create`에서 첫 모델 재정의를 만들 수도 있습니다. 예제는 첨부 및 도구가 들어온 요청을 보내기 전에 거절합니다. [고정 버전 모델 재정의](https://github.com/open-webui/open-webui/blob/926f826eaef6179c092a936eede6c7363e425975/backend/open_webui/utils/models.py#L210-L245) · [내장 도구 설정](https://github.com/open-webui/open-webui/blob/926f826eaef6179c092a936eede6c7363e425975/backend/open_webui/utils/middleware.py#L2140-L2149)
5. 검수 배치에서 다른 모델 연결, 도구, 검색, 실행, 지식 검색과 외부 작업을 끕니다. 서버 환경 변수를 계속 적용할 새 설치에서는 `ENABLE_PERSISTENT_CONFIG=false`를 사용할 수 있습니다. `ENABLE_OPENAI_API=false`, `ENABLE_OLLAMA_API=false`, `ENABLE_TITLE_GENERATION=false`, `ENABLE_TAGS_GENERATION=false`, `ENABLE_FOLLOW_UP_GENERATION=false`, `ENABLE_AUTOCOMPLETE_GENERATION=false`, `ENABLE_SEARCH_QUERY_GENERATION=false`, `ENABLE_RETRIEVAL_QUERY_GENERATION=false`, `ENABLE_CONTEXT_COMPACTION=false`, `ENABLE_MEMORY_SYSTEM_CONTEXT=false`, `ENABLE_MEMORY_BACKGROUND_REVIEW=false`를 적용합니다. 관리 화면의 실제 Tasks 설정과 로그인 사용자의 모델 목록을 확인합니다. 로컬 합성 검수에서는 외부 파일·모델 자동 업데이트를 끄고 `OFFLINE_MODE=true`와 `BYPASS_EMBEDDING_AND_RETRIEVAL=true`를 사용합니다.

## 사용할 화면

여러 모델을 노출하려면 [중앙 모델 목록 설정](../../docs/central-model-routing.md#open-webui)을 따릅니다. 중앙 경로를 지정하지 않은 설치는 단일 Pipe 모델을 사용합니다.

일반 저장 대화에서 `Prompt Airlock 확인` 모델을 선택합니다. 게이트웨이가 확인 필요로 판정하면 앱의 기본 **전송 확인** 대화상자가 열립니다. **Confirm**을 누르면 앱 서버가 승인 API를 호출한 뒤, 성공한 경우에 한해 같은 요청을 한 번 보냅니다. **Cancel**, Escape, 대화상자 바깥 닫기는 그 요청을 폐기합니다. 내용을 바꾸려면 확인을 취소하고 기존 사용자 메시지의 **Edit → Send**에서 새 입력을 제출합니다. 정책 차단 화면에는 승인 버튼이 없습니다. [고정 버전 확인 대화상자](https://github.com/open-webui/open-webui/blob/926f826eaef6179c092a936eede6c7363e425975/src/lib/components/chat/Chat.svelte#L6281-L6302)

이 예제는 텍스트 대화(직렬화한 본문 64 KiB 이하)만 전송합니다. 고정판에서 합성 TXT와 PDF는 앱 첨부 목록에 표시됐고, 각각의 제출은 Pipe의 텍스트 전용 안내로 끝났습니다. 두 요청 모두 게이트웨이의 PDF 추출이나 모델 전달 단계에 들어가지 않았습니다. 전용 출처를 사용하는 한 앱 프로세스에서 동시 요청 한 건만 처리합니다. 사용자 세션 또는 대화 권한이 끊긴 경우, 승인 기한이 지나거나 결과를 알 수 없는 경우에는 자동으로 다시 보내지 않습니다. 승인 자체는 기존 게이트웨이의 보호 API를 사용하고 출처 자격은 서버에 남습니다.

게이트웨이의 로컬 HTTPS 승인을 브라우저가 직접 호출하지 않습니다. 앱 서버만 지정 CA를 사용하므로 브라우저 신뢰 저장소 변경이 필요하지 않습니다.

## 합성 계약 시험

```sh
python3 -B -m unittest discover -s examples/open-webui -v
```

시험은 합성 응답으로 409 및 호환 200을 대조합니다. 각 앱 배치는 활성화 뒤 실제 웹 화면의 대기·취소·수정·승인·차단 및 게이트웨이 감사와 모의 제공자 증가를 확인합니다.
