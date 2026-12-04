// 고정 오류 응답(ADR 0020). Chat Completions 호환 error 객체에 사유 코드 이름과 차단 종류만 담는다.
// 위치, 원문, provider 오류 본문은 담을 자리가 없다.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "prompt_airlock/core/reason.hpp"

namespace prompt_airlock::gateway {

// 처리 단계에 들어가기 전, HTTP 입구에서 끝나는 거절.
enum class EntryError : std::uint8_t {
    Unauthorized,          // 401: 출처 인증 실패
    TooManyFailures,       // 429: 인증 실패가 이어져 잠김
    NotFound,              // 404: 다른 경로
    MethodNotAllowed,      // 405: POST 가 아님
    BodyTooLarge,          // 413: 본문 상한 초과
    UnsupportedMediaType,  // 415: application/json 이 아님
    BadRequest,            // 400: HTTP 형식 오류
    LocalOnly,             // 403: 로컬 콘솔 입구가 아님
    ConfirmationInvalid,   // 409: 확인 표지가 없거나 만료·재사용·출처 불일치
    Unavailable,           // 503: 처리 단계를 아직 쓸 수 없음
    Overloaded,            // 503: 처리 중 요청이 상한에 닿음
    ProviderFailed,        // 502: 분류되지 않은 provider 오류 응답
    Timeout,               // 504: 요청 전체 시간 상한을 넘김
    Cancelled,             // 499: 처리 중 클라이언트가 연결을 끊음(받을 사람이 없어 감사 기록용)
    DocumentInvalid,
    DocumentUnsupported,
    DocumentEncrypted,
    DocumentNoText,
    ContextLimit,
    ProviderInputUnsupported, // 400: 제공자 규격에 맞지 않는 입력
    ProviderAuthentication,  // 502: provider 자격 증명·권한 거절
    ProviderRateLimited,     // 502: provider 사용 한도
    ProviderTimeout,         // 502: provider 응답 시간 초과
    ProviderUnavailable,     // 502: provider 접속 불가
};

enum class ResponseMedia : std::uint8_t { Json, Html, JavaScript, Css, Svg };

struct JsonResponse {
    unsigned status;
    std::string body;
    ResponseMedia media = ResponseMedia::Json;
};

[[nodiscard]] JsonResponse error_response(EntryError error);
[[nodiscard]] JsonResponse error_response(const core::UserRejection& rejection);
// 경고 모드 확인 요청(409, ADR 0023). 판별기가 본 범주 이름과 확인 표지만 담는다. 문장·위치·점수는 담지 않는다.
[[nodiscard]] JsonResponse confirm_response(std::string_view token, const std::vector<std::string>& categories);

}  // namespace prompt_airlock::gateway
