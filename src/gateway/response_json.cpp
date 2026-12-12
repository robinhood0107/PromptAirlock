#include "prompt_airlock/gateway/response_json.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <limits>
#include <numeric>
#include <random>
#include <set>
#include <utility>
#include <vector>

#include "prompt_airlock/gateway/request_json.hpp"
#include "role_name.hpp"

namespace prompt_airlock::gateway {
namespace {

using json = nlohmann::json;

constexpr std::array<std::string_view, 6> non_text_generate_part_keys = {
    "inlineData", "fileData", "functionCall", "functionResponse",
    "toolCall", "toolResponse",
};

enum class GeneratedCodePart { None, Code, Result };

GeneratedCodePart code_part_kind(std::string_view key) {
    if (key == "executableCode") return GeneratedCodePart::Code;
    if (key == "codeExecutionResult") return GeneratedCodePart::Result;
    return GeneratedCodePart::None;
}

// 위치를 따라가며 선택한 규격의 허용 응답 필드만 꺼내는 SAX 핸들러.
class AnswerSax {
public:
    explicit AnswerSax(ProviderProtocol protocol) : protocol_(protocol) {}

    std::optional<AnswerError> failure;
    std::vector<core::SensitiveText> fragments;
    std::optional<std::string> role;
    std::string finish_reason;
    Usage usage;
    bool has_usage = false;
    bool waiting_for_code_result = false;
    bool skipped_unsupported = false;

    bool null() {
        if (protocol_ == ProviderProtocol::ChatCompletions) {
            step();
            return true;
        }
        return value();
    }
    bool boolean(bool v) {
        if (is_generate_part_field("thought")) {
            generated_thought_ = v;
            return true;
        }
        return value();
    }
    bool number_integer(json::number_integer_t v) { return integer(v); }
    bool number_unsigned(json::number_unsigned_t v) {
        return integer(v > static_cast<json::number_unsigned_t>(std::numeric_limits<std::int64_t>::max()) ? -1 : static_cast<std::int64_t>(v));
    }
    bool number_float(json::number_float_t, const std::string&) { return value(); }
    bool binary(json::binary_t&) { return fail(AnswerError::Malformed); }

    bool string(std::string& v) {
        if (!value(true)) {
            return false;
        }
        if (protocol_ == ProviderProtocol::ChatCompletions && at({"choices", "0", "message", "content"})) {
            if (!v.empty()) fragments.emplace_back(std::move(v));
        } else if (protocol_ == ProviderProtocol::ChatCompletions && at({"choices", "0", "message", "role"})) {
            role = v;
        } else if (protocol_ == ProviderProtocol::ChatCompletions && at({"choices", "0", "finish_reason"})) {
            finish_reason = v;
        } else if (protocol_ == ProviderProtocol::GenerateContent && at({"candidates", "0", "content", "role"})) {
            role = v;
        } else if (in_part() && stack_.back().key == "text") {
            part_text_.emplace(std::move(v));
        } else if (in_part() && stack_.back().key == "type") {
            part_is_text_ = v == "text";
        } else if (protocol_ == ProviderProtocol::GenerateContent && at({"candidates", "0", "finishReason"})) {
            finish_reason = v;
        } else if (protocol_ == ProviderProtocol::Messages && at({"role"})) {
            role = v;
        } else if (protocol_ == ProviderProtocol::Messages && at({"stop_reason"})) {
            finish_reason = v;
        }
        return true;
    }

    bool start_object(std::size_t) { return open(false); }
    bool start_array(std::size_t) { return open(true); }
    bool end_object() { return close(); }
    bool end_array() { return close(); }

    bool key(std::string& name) {
        Level& top = stack_.back();
        if (!top.seen.insert(name).second) {
            return fail(AnswerError::Malformed);
        }
        top.key = name;
        if (protocol_ == ProviderProtocol::GenerateContent && in_part()) {
            if (std::ranges::find(non_text_generate_part_keys, name) != non_text_generate_part_keys.end()) {
                part_unsupported_ = true;
            }
            const auto kind = code_part_kind(name);
            if (kind != GeneratedCodePart::None) {
                if (generated_code_ != GeneratedCodePart::None) return fail(AnswerError::Forbidden);
                generated_code_ = kind;
            }
        }
        return true;
    }

    bool parse_error(std::size_t, const std::string&, const nlohmann::detail::exception&) {
        return fail(AnswerError::Malformed);
    }

private:
    struct Level {
        bool array;
        std::string key;
        long index = -1;
        std::set<std::string, std::less<>> seen;
    };

    bool fail(AnswerError error) {
        if (!failure) {
            failure = error;
        }
        return false;
    }

    // 배열 안에서는 값마다 순번을 하나 올린다.
    void step() {
        if (!stack_.empty() && stack_.back().array) {
            ++stack_.back().index;
        }
    }

    [[nodiscard]] bool at(std::initializer_list<std::string_view> path) const {
        if (path.size() != stack_.size()) {
            return false;
        }
        auto it = path.begin();
        for (const Level& level : stack_) {
            const std::string part = level.array ? std::to_string(level.index) : level.key;
            if (part != *it++) {
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] bool parent_at(std::initializer_list<std::string_view> path) const {
        if (path.size() + 1 != stack_.size()) return false;
        auto it = path.begin();
        for (std::size_t i = 0; i + 1 < stack_.size(); ++i) {
            const Level& level = stack_[i];
            const std::string part = level.array ? std::to_string(level.index) : level.key;
            if (part != *it++) return false;
        }
        return true;
    }

    [[nodiscard]] bool in_array(std::initializer_list<std::string_view> path) const {
        return !stack_.empty() && stack_.back().array && parent_at(path);
    }

    [[nodiscard]] bool in_part() const {
        if (stack_.size() < 2 || stack_.back().array || !stack_[stack_.size() - 2].array) {
            return false;
        }
        const auto index = std::to_string(stack_[stack_.size() - 2].index);
        switch (protocol_) {
            case ProviderProtocol::GenerateContent:
                return parent_at({"candidates", "0", "content", "parts", index});
            case ProviderProtocol::Messages:
                return parent_at({"content", index});
            case ProviderProtocol::ChatCompletions:
                return parent_at({"choices", "0", "message", "content", index});
            default:
                return false;
        }
    }

    [[nodiscard]] bool is_generate_part_field(std::string_view key) const {
        return protocol_ == ProviderProtocol::GenerateContent && in_part() && stack_.back().key == key;
    }

    [[nodiscard]] bool is_usage_value() const {
        return (protocol_ == ProviderProtocol::ChatCompletions &&
                (at({"usage", "prompt_tokens"}) || at({"usage", "completion_tokens"}) ||
                 at({"usage", "total_tokens"}))) ||
               (protocol_ == ProviderProtocol::GenerateContent &&
                (at({"usageMetadata", "promptTokenCount"}) || at({"usageMetadata", "candidatesTokenCount"}) ||
                 at({"usageMetadata", "totalTokenCount"}))) ||
               (protocol_ == ProviderProtocol::Messages &&
                (at({"usage", "input_tokens"}) || at({"usage", "output_tokens"}) ||
                 at({"usage", "total_tokens"})));
    }

    bool accept_value(bool string_value = false) {
        step();
        if (is_generate_part_field("thought") || (!string_value && in_part() && stack_.back().key == "text")) {
            part_unsupported_ = true;
        }
        return true;
    }

    bool value(bool string_value = false) {
        const bool candidate = protocol_ == ProviderProtocol::GenerateContent && in_array({"candidates"});
        const bool part = in_parts_array();
        if (!accept_value(string_value)) return false;
        if (protocol_ == ProviderProtocol::GenerateContent && in_part() &&
            code_part_kind(stack_.back().key) != GeneratedCodePart::None) {
            return fail(AnswerError::Forbidden);
        }
        return candidate || part ? fail(AnswerError::Forbidden) : true;
    }

    [[nodiscard]] bool in_parts_array() const {
        return (protocol_ == ProviderProtocol::GenerateContent && in_array({"candidates", "0", "content", "parts"})) ||
               (protocol_ == ProviderProtocol::Messages && in_array({"content"})) ||
               (protocol_ == ProviderProtocol::ChatCompletions && in_array({"choices", "0", "message", "content"}));
    }

    bool integer(std::int64_t v) {
        if (!value()) {
            return false;
        }
        if (protocol_ != ProviderProtocol::ChatCompletions && is_usage_value() && v < 0) {
            return fail(AnswerError::Malformed);
        }
        if (protocol_ == ProviderProtocol::ChatCompletions && at({"usage", "prompt_tokens"})) {
            usage.prompt_tokens = v;
            has_usage = true;
        } else if (protocol_ == ProviderProtocol::ChatCompletions && at({"usage", "completion_tokens"})) {
            usage.completion_tokens = v;
            has_usage = true;
        } else if (protocol_ == ProviderProtocol::ChatCompletions && at({"usage", "total_tokens"})) {
            usage.total_tokens = v;
            has_usage = true;
        } else if (protocol_ == ProviderProtocol::GenerateContent && at({"usageMetadata", "promptTokenCount"})) {
            usage.prompt_tokens = v;
            has_usage = true;
        } else if (protocol_ == ProviderProtocol::GenerateContent &&
                   at({"usageMetadata", "candidatesTokenCount"})) {
            usage.completion_tokens = v;
            has_usage = true;
        } else if (protocol_ == ProviderProtocol::GenerateContent && at({"usageMetadata", "totalTokenCount"})) {
            usage.total_tokens = v;
            has_usage = true;
        } else if (protocol_ == ProviderProtocol::Messages && at({"usage", "input_tokens"})) {
            usage.prompt_tokens = v;
            has_usage = true;
        } else if (protocol_ == ProviderProtocol::Messages && at({"usage", "output_tokens"})) {
            usage.completion_tokens = v;
            has_usage = true;
        } else if (protocol_ == ProviderProtocol::Messages && at({"usage", "total_tokens"})) {
            usage.total_tokens = v;
            has_usage = true;
        }
        return true;
    }

    bool open(bool array) {
        const bool candidate = protocol_ == ProviderProtocol::GenerateContent && in_array({"candidates"});
        const bool part = in_parts_array();
        if (!stack_.empty() && !accept_value()) return false;
        if (array && protocol_ == ProviderProtocol::GenerateContent && in_part() &&
            code_part_kind(stack_.back().key) != GeneratedCodePart::None) {
            return fail(AnswerError::Forbidden);
        }
        if ((candidate || part) && array) return fail(AnswerError::Forbidden);
        if (stack_.empty() && array) {
            return fail(AnswerError::Malformed);
        }
        if (stack_.size() >= max_json_depth) {
            return fail(AnswerError::Malformed);
        }
        stack_.push_back({array, {}, -1, {}});
        return true;
    }

    bool close() {
        if (in_part()) {
            // 최종 답변의 텍스트 조각만 모으고 실행 중간 결과에는 응답이나 감사로 나가는 경로를 주지 않는다.
            if (generated_code_ != GeneratedCodePart::None) {
                const bool code = generated_code_ == GeneratedCodePart::Code;
                if (part_text_ || generated_thought_ || part_unsupported_ || waiting_for_code_result == code) {
                    return fail(AnswerError::Forbidden);
                }
                // 제공자가 이미 처리한 실행 과정과 그 전에 쓴 설명은 최종 답변에 포함하지 않는다.
                waiting_for_code_result = code;
                fragments.clear();
            } else if (!part_unsupported_ && !generated_thought_ && !waiting_for_code_result && part_text_ &&
                       !part_text_->empty() && (protocol_ == ProviderProtocol::GenerateContent || part_is_text_)) {
                fragments.push_back(std::move(*part_text_));
            } else {
                skipped_unsupported = true;
            }
            part_text_.reset();
            part_is_text_ = false;
            part_unsupported_ = false;
            generated_thought_ = false;
            generated_code_ = GeneratedCodePart::None;
        }
        stack_.pop_back();
        return true;
    }

    std::vector<Level> stack_;
    ProviderProtocol protocol_;
    std::optional<core::SensitiveText> part_text_;
    bool part_is_text_ = false;
    bool part_unsupported_ = false;
    bool generated_thought_ = false;
    GeneratedCodePart generated_code_ = GeneratedCodePart::None;
};

// 규격 고유 종료 상태는 클라이언트가 이미 받는 호환 코드로만 바꾼다.
std::optional<std::string> clean_finish_reason(ProviderProtocol protocol, std::string_view reason) {
    if (protocol == ProviderProtocol::ChatCompletions) {
        if (reason == "tool_calls" || reason == "function_call") return "stop";
        const bool ok = !reason.empty() && reason.size() <= 32 &&
                        std::ranges::all_of(reason, [](char c) { return (c >= 'a' && c <= 'z') || c == '_'; });
        return ok ? std::optional<std::string>(reason) : std::optional<std::string>("stop");
    }
    if (reason.empty()) return "stop";
    if (protocol == ProviderProtocol::GenerateContent) {
        if (reason == "STOP") return "stop";
        if (reason == "MAX_TOKENS") return "length";
    } else {
        if (reason == "end_turn" || reason == "stop_sequence" || reason == "tool_use" || reason == "pause_turn" ||
            reason == "refusal") return "stop";
        if (reason == "max_tokens") return "length";
    }
    return std::nullopt;
}

}  // namespace

// provider가 정한 ID 대신 게이트웨이가 요청마다 새 ID를 만든다.
std::string new_request_id() {
    std::random_device device;
    std::string id = "chatcmpl-pa-";
    constexpr std::string_view hex = "0123456789abcdef";
    for (int i = 0; i < 24; ++i) id.push_back(hex[device() % 16]);
    return id;
}

std::expected<ProviderAnswer, AnswerError> parse_provider_answer(std::string_view body, ProviderProtocol protocol) {
    AnswerSax sax(protocol);
    bool ok = false;
    try {
        ok = json::sax_parse(body, &sax, json::input_format_t::json, /*strict=*/true);
    } catch (const std::exception&) {
        ok = false;
    }
    if (!ok || sax.failure) {
        return std::unexpected(sax.failure.value_or(AnswerError::Malformed));
    }
    const std::string_view expected_role = protocol == ProviderProtocol::GenerateContent
        ? std::string_view("model") : detail::role_name(core::MessageRole::Model);
    if (!sax.role || *sax.role != expected_role || sax.waiting_for_code_result) {
        return std::unexpected(AnswerError::Malformed);
    }
    if (sax.fragments.empty()) {
        return std::unexpected(sax.skipped_unsupported ? AnswerError::Forbidden : AnswerError::Malformed);
    }
    auto finish_reason = clean_finish_reason(protocol, sax.finish_reason);
    if (!finish_reason) return std::unexpected(AnswerError::Forbidden);
    if (protocol == ProviderProtocol::Messages && sax.has_usage && sax.usage.total_tokens == 0) {
        if (sax.usage.prompt_tokens > std::numeric_limits<std::int64_t>::max() - sax.usage.completion_tokens) {
            return std::unexpected(AnswerError::Malformed);
        }
        sax.usage.total_tokens = sax.usage.prompt_tokens + sax.usage.completion_tokens;
    }
    // 조각 사이에 구분자를 끼우지 않고 연결한 다음 전체 결과를 한 번 검사한다.
    std::string joined;
    if (sax.fragments.size() > 1) {
        joined.reserve(std::accumulate(sax.fragments.begin(), sax.fragments.end(), std::size_t{0},
                                      [](std::size_t sum, const auto& text) { return sum + text.size(); }));
        for (const auto& text : sax.fragments) joined.append(text.view());
    }
    ProviderAnswer answer{sax.fragments.size() == 1 ? std::move(sax.fragments.front())
                                                   : core::SensitiveText(std::move(joined)),
                          std::move(*finish_reason), std::nullopt};
    if (sax.has_usage) {
        answer.usage = sax.usage;
    }
    return answer;
}

std::string client_response_body(std::string_view id, std::int64_t created, std::string_view model_alias,
                                 std::string_view content, std::string_view finish_reason,
                                 const std::optional<Usage>& usage) {
    json message = {{"role", detail::role_name(core::MessageRole::Model)}, {"content", content}};
    json body = {{"id", id},
                 {"object", "chat.completion"},
                 {"created", created},
                 {"model", model_alias},
                 {"choices", json::array({{{"index", 0}, {"message", std::move(message)}, {"finish_reason", finish_reason}}})}};
    if (usage) {
        body["usage"] = {{"prompt_tokens", usage->prompt_tokens},
                         {"completion_tokens", usage->completion_tokens},
                         {"total_tokens", usage->total_tokens}};
    }
    return body.dump();
}

}  // namespace prompt_airlock::gateway
