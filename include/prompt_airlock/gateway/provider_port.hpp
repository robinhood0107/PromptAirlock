// provider 호출 경계. 게이트웨이가 정하고 provider 클라이언트가 구현한다(provider 는 요청 처리 단계를 몰라도 된다).
#pragma once

#include <boost/asio/awaitable.hpp>

#include <chrono>
#include <cstdint>
#include <expected>
#include <functional>
#include <optional>
#include <string>

namespace prompt_airlock::gateway {

enum class ProviderProtocol : std::uint8_t { ChatCompletions, GenerateContent, Messages, LocalCliText };
enum class ProviderCredentialMode : std::uint8_t { Bearer, ApiKeyHeader };
enum class CliOutputFormat : std::uint8_t { Json, JsonLines };

inline constexpr unsigned default_rate_limit_retries = 2;
inline constexpr unsigned max_rate_limit_retries = 5;

struct ProviderReply {
    unsigned status;
    std::string body;
    // 429의 대기 지시만 전달한다. 해석할 수 없는 지시는 무한대로 취급한다.
    std::optional<std::chrono::seconds> retry_after = std::nullopt;
};

enum class ProviderError : std::uint8_t { Unavailable, Timeout, BadResponse };

// provider 호출. 검증된 요청 본문만 받는다. 주소와 자격 증명은 구현(provider 클라이언트)이 가진다.
using ProviderCall =
    std::function<boost::asio::awaitable<std::expected<ProviderReply, ProviderError>>(std::string body,
                                                                                     std::uint32_t output_token_limit)>;

}  // namespace prompt_airlock::gateway
