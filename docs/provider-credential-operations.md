# 제공자 자격의 교체와 만료 감시

채팅 앱과 직접 API 클라이언트는 게이트웨이의 출처 인증을 사용합니다. 외부 제공자의 자격은 운영자가 게이트웨이의 `provider.credential_file`에 넣습니다. 열린 게이트웨이는 각 요청 직전에 해당 파일을 다시 읽습니다. 승인과 같은 본문 재전송 규칙은 API에도 적용됩니다. [게이트웨이의 자격 경계](adr/0026-short-lived-provider-credential.md) · [승인 규격](approval-integration.md)

## 고정 API 키

공급자에서 새 키를 발급한 뒤 운영자의 비밀 관리 도구로 같은 게이트웨이 계정에서 `prompt-airlock protect-credential - <credential_file>`의 표준 입력에 전달합니다. 그다음 직접 API의 합성 요청으로 확인합니다. 확인한 뒤 예전 키를 폐기합니다. 키가 거절되면 게이트웨이는 `provider_auth_error`를 돌려줍니다. 같은 생성 요청의 자동 재전송은 사용하지 않습니다.

## 만료되는 OAuth 토큰

Google Cloud에서 운영하면 서비스에 최소 권한의 서비스 계정을 연결하고 공식 인증 라이브러리의 ADC를 사용합니다. 클라우드 외부에서도 Workload Identity Federation을 구성할 수 있습니다. 자격이 필요한 경우 자신의 환경에 맞는 공식 방식으로 준비합니다. 키를 게이트웨이 설정이나 앱에 전달할 필요는 없습니다. [Google Cloud의 ADC 설명](https://docs.cloud.google.com/docs/authentication/application-default-credentials) · [외부 작업의 인증](https://docs.cloud.google.com/iam/docs/authenticate-with-auth-libraries)

[갱신 도구](../examples/rotate-provider-credential.mjs)는 Node에서 실행합니다. 경로를 외부 설정에 두므로 Windows와 Linux에서 같은 도구를 사용합니다. 발급 명령의 표준 출력은 아래 JSON 계약을 따릅니다. `expiresAt`은 발급자가 제공하는 만료 시각의 Unix 밀리초입니다. 발급 명령을 대화형으로 실행해 토큰을 화면에 띄우지 않습니다.

```json
{"accessToken":"<issued-token>","expiresAt":1800000000000}
```

예를 들어 운영 환경의 공식 Google 인증 라이브러리를 쓰는 발급 스크립트는 아래와 같습니다. 실제 자격에 대해 SDK가 제공하는 만료값을 사용하며, 만료값을 확인할 수 없으면 실패하도록 둡니다. [외부 작업용 공식 인증 클라이언트의 만료 처리](https://github.com/googleapis/google-auth-library-nodejs/blob/main/src/auth/baseexternalclient.ts)

```js
import { GoogleAuth } from 'google-auth-library';

const auth = new GoogleAuth({ scopes: ['https://www.googleapis.com/auth/cloud-platform'] });
const client = await auth.getClient();
const { token: accessToken } = await client.getAccessToken();
const expiresAt = client.credentials.expiry_date;
if (!accessToken || !Number.isSafeInteger(expiresAt)) process.exit(1);
process.stdout.write(JSON.stringify({ accessToken, expiresAt }));
```

`rotation.json`의 세 경로를 해당 PC에 있는 절대 경로로 바꿉니다. `credential`은 게이트웨이의 `provider.credential_file`과 같아야 합니다. 설정과 자격 저장 폴더는 운영 계정이 관리하고, Windows에서는 같은 계정에 NTFS 접근 권한을 줍니다. 아래는 Linux 경로 예시입니다. Windows에서는 실행 파일에 `.exe`가 붙는 실제 경로와 Windows의 발급 스크립트 경로를 사용합니다.

```json
{
  "gateway": "/opt/prompt-airlock/bin/prompt-airlock",
  "credential": "/var/lib/prompt-airlock/provider.bin",
  "issuer": {
    "executable": "/usr/bin/node",
    "args": ["/opt/prompt-airlock/ops/token-issuer.mjs"]
  }
}
```

```sh
node examples/rotate-provider-credential.mjs refresh rotation.json
node examples/rotate-provider-credential.mjs status rotation.json
```

- `refresh`는 안전 여유를 둔 만료 전에 토큰을 갱신합니다. 안전 여유는 발급 수명의 4분의 1과 5분 중 짧은 값입니다. 상태가 충분히 신선하면 발급 명령을 실행하지 않습니다.
- `status`는 `healthy`, `due`, `expired`, `unknown`을 출력합니다. 신선한 상태만 종료 0이고, 갱신·만료·파일 불일치에는 종료 2를 반환합니다. 발급·보호 저장이 실패하면 종료 1로 알립니다. 보호 저장 뒤 상태 기록만 실패하면 다음 검사에서 불일치를 감지하고 갱신을 다시 시도합니다.
- Windows 작업 스케줄러에서 게이트웨이와 같은 계정으로 `refresh`를 실행합니다. 시작과 주기 반복을 설정하고 누락된 시작은 가능한 즉시 실행합니다. 중복 인스턴스는 시작하지 않도록 하고 실패에 대한 재시도 간격과 횟수를 지정합니다. [Windows 작업 재시작 설정](https://learn.microsoft.com/en-us/windows/win32/taskschd/taskschedulerschema-restartonfailure-settingstype-element)
- Linux에서는 같은 계정의 systemd oneshot 서비스에서 `refresh`를 실행하고 시작 시와 정기 간격에 해당 서비스를 실행하는 타이머를 둡니다. 기본 1시간 토큰의 설정을 시작할 때는 1분 점검 간격을 사용할 수 있습니다. 공급자가 더 짧은 수명을 발급한다면 점검 간격을 안전 여유보다 짧게 둡니다. 스케줄러의 실행 실패와 반환 코드를 운영 감시에 연결합니다. [systemd 타이머 설정](https://www.freedesktop.org/software/systemd/man/latest/systemd.timer.html)
- 자격 파일마다 한 작업만 교체하도록 설정합니다. `status`가 계속 비정상이거나 제공자가 새 자격도 거절하면 운영자가 발급 권한과 모델 호출 권한을 확인합니다. 자격 갱신 작업은 승인 본문을 읽거나 생성 요청을 실행하지 않습니다.

## 제공자 요청 한도

일반 HTTPS 요청에서 제공자가 HTTP 429를 반환하면 게이트웨이가 같은 모델과 검증된 동일 본문으로 다시 시도합니다. 게이트웨이 JSON의 `provider` 객체에 `"rate_limit_retries": 5`를 추가하고 다시 시작하면 최초 요청 뒤 최대 5회 더 시도합니다. 기본은 2회이고 0으로 끌 수 있습니다. 대기는 1·2·4·8·16초에 요청별 최대 0.5초를 더합니다. `Retry-After`가 5초 이하의 초 단위 값이면 그 시간보다 일찍 보내지 않습니다. 다음 시도가 원래 기한을 넘거나 대기 지시의 값이 길거나 해석할 수 없으면 `provider_rate_limited`로 마칩니다. 승인한 요청은 모델 전송 1회를 유지하고 연결 결과가 불명확한 요청은 재시도하지 않습니다.

로컬 감사에서 `provider_retry`의 `attempt`, `delay_ms`로 재시도를 보고 `request`의 `provider_attempts`로 해당 요청의 제공자 호출 시도 횟수를 확인합니다. 한도가 계속되면 운영자가 제공자 콘솔의 모델·프로젝트별 한도와 서비스 용량을 확인합니다. [요청·응답 경계](adr/0017-request-response-boundary.md)

## 직접 API 확인

아래 합성 요청을 승인한 테스트 출처의 `Authorization: Bearer`로 게이트웨이의 `POST /v1/chat/completions`에 보냅니다. 업스트림 제공자 키는 이 요청에 넣지 않습니다. `Content-Type`은 `application/json`이고, 출처가 등급 선언을 요구하면 공개 등급 헤더를 함께 보냅니다.

```json
{"model":"configured-model","messages":[{"role":"user","content":"합성 시설 점검 안내를 한 문장으로 작성해 줘."}],"stream":false}
```

교체 전 인증 거절, 기존 게이트웨이 실행 중의 자격 교체, 교체 후 새 요청의 성공을 구분해 기록합니다. 보호되지 않은 자격과 승인 대기에서는 외부 처리가 발생하지 않는지 봅니다. 직접 HTTPS 회귀 시험에도 같은 게이트웨이 프로세스를 유지한 채 위의 교체와 복원 동작을 넣었습니다.
