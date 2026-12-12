// provider 로 보내는 요청 본문(ADR 0017). 검증된 요청, 고정 모델 별칭과 가명 보존 안내로 새로 만든다.
// 클라이언트가 보낸 model, 보관·상태 저장 플래그, 헤더는 들어갈 자리가 없다.
#pragma once

#include <expected>
#include <string>
#include <string_view>

#include "prompt_airlock/core/provider_boundary.hpp"
#include "prompt_airlock/gateway/provider_port.hpp"

namespace prompt_airlock::gateway {

[[nodiscard]] std::string provider_request_body(const core::ProviderRequest& request, std::string_view model_alias,
                                                bool has_pseudonyms = false);
[[nodiscard]] bool supports_local_cli_input(const core::PromptDocument& document, const core::RequestParams& params);

enum class ProviderRequestError { Unsupported };
[[nodiscard]] std::expected<std::string, ProviderRequestError> provider_request_body(
    const core::ProviderRequest& request, std::string_view model_alias, ProviderProtocol protocol,
    bool has_pseudonyms = false);

}  // namespace prompt_airlock::gateway
