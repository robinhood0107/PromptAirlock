# 배포 전 검증

이 안내는 개발 환경에서 실행할 시험과 결과 해석 기준을 모았습니다. 빌드 도구와 설정은 [README](../README.md), 네이티브 설치와 재시작은 [로컬 설치 묶음](../deploy/native/README.md)을 따릅니다. 문서와 대화 입력은 합성 자료로 준비합니다.

## 기본 회귀

저장소 루트에서 현재 후보를 빌드하고 시험합니다. 전체 프리셋과 변경 종류별 실행 명령은 [빌드·테스트 명령](adr/0010-build-and-test-commands.md)에 있습니다.

Windows PowerShell

```powershell
tools\win-dev.cmd cmake --workflow --preset win-debug
tools\win-dev.cmd ctest --preset win-debug -N -R GatewayServer
tools\win-dev.cmd ctest --preset win-debug -R GatewayServer
```

Linux 또는 WSL 로그인 셸

```bash
tools/wsl-dev.sh cmake --workflow --preset linux-gcc14
tools/wsl-dev.sh cmake --workflow --preset linux-clang-asan-ubsan
tools/wsl-dev.sh ctest --preset linux-gcc14 -N -R CoreRestore
tools/wsl-dev.sh ctest --preset linux-gcc14 -R CoreRestore
```

선택 실행 전 `ctest -N`에서 시험 개수를 확인합니다. 선택된 시험이 0개면 해당 실행은 미검증입니다. 결과에는 후보 커밋, 프리셋, 통과·건너뜀·실패·미실행 수를 기록합니다.

## 보호 경계와 시험

| 보호 경계 | 재현할 기존 시험 | 확인할 결과 |
| --- | --- | --- |
| 출처 인증과 로컬 접근 | [서버 시험](../tests/unit/gateway_server_test.cpp)의 `RejectsUnauthenticatedAndLocksAfterFailures` | 출처가 확인되지 않은 요청과 인증 제한을 분리합니다. |
| 승인과 미리보기 | [처리 흐름 시험](../tests/unit/gateway_pipeline_test.cpp)의 `ApprovalIsOneUseAndCannotBeSpentByAnotherBodyOriginOrPreview` | 같은 출처·본문의 재전송만 한 번 허용하고 미리보기는 승인 상태를 소비하지 않습니다. |
| 응답 가명 복원 | [복원 시험](../tests/unit/core_restore_test.cpp)의 `RestoresExactTokensOnce`, `TokenFromAnotherScopeRejectsWholeResponse` | 정확한 요청 범위의 가명만 복원하며 다른 범위의 가명은 거절합니다. |
| 감사 기록 | [감사 시험](../tests/unit/audit_log_test.cpp)의 `DetectsEditDeleteAndTruncation`, `StatsCountsOnlyFinalRequestsAndLeavesFilesUnchanged` | 보존 기록 무결성과 최종 요청 수를 함께 확인합니다. |
| 연구 방식 분리 | [전략 시험](../tests/unit/core_strategy_test.cpp)과 [컴파일 경계](../tests/compile_fail/no_protection_without_key.cpp) | 제품 정책은 고유 가명을 사용하고 연구 대조군은 로컬 측정 대상으로 제한됩니다. |

합성 통합 시험은 [모의 제공자 빠른 시작](local-mock-smoke.md), [미리보기와 승인 안내](local-console.md)를 참고합니다. 허용 요청은 모의 수신 수, 가명 표지, 정확 복원을 함께 확인합니다. 미리보기·확인 대기·차단은 모의 제공자 수신 0을 확인합니다. PDF를 쓰는 묶음은 [PDFium 설정](../tools/pdfium/README.md)과 설치 매니페스트를 대조한 후 실제 PDF 미리보기까지 확인합니다.

## 최근 검증과 남은 범위

- [확대 커버리지 기록](https://github.com/robinhood0107/PromptAirlock/issues/325)에서 계측한 10개 시험 묶음은 104/104가 통과했습니다. 제품 파일 76개의 라인 6,105/8,337(73.23%), 분기 3,810/6,616(57.59%)입니다. 이 수치의 분모는 선택한 6개 시험 실행 파일의 계측 제품 코드입니다.
- [로컬 매핑 프로세스 확인](https://github.com/robinhood0107/PromptAirlock/issues/326)에서 Windows 동일 사용자 파이프 권한과 WSL의 `0700` 디렉터리·`0600` 소켓 권한을 확인했습니다. 두 실행에서 부모 연결 종료 뒤 전용 연결 지점이 정리됐습니다.
- [기존 스레드 검사 실패](https://github.com/robinhood0107/PromptAirlock/issues/248)는 고정 추론 런타임의 보존 기록과 함께 추적합니다. [변이 시험](https://github.com/robinhood0107/PromptAirlock/issues/321), 전체 제품 커버리지와 MC/DC, 독립 Linux 장비, 다른 운영체제 사용자, 운영체제가 강제하는 외부 연결 제한은 이 기록의 미검증 범위입니다.

운영 담당자는 기관의 출처·등급 정책, 백업·복구 절차, 사용할 OS와 문서 형식을 지정합니다. 실제 배포에서 같은 항목을 확인하고 검증 범위와 결과를 기록합니다.