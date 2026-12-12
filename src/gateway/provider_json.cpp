#include "prompt_airlock/gateway/provider_json.hpp"

#include <algorithm>
#include <variant>

#include <nlohmann/json.hpp>

#include "role_name.hpp"

namespace prompt_airlock::gateway {
namespace {

using json = nlohmann::json;

constexpr std::string_view pseudonym_guidance =
    "When the answer calls for a pseudonym from the input, copy the entire pseudonym exactly, "
    "including the opening ⟦ and closing ⟧ characters and the original case. "
    "Do not rewrite or guess a pseudonym.";

bool supports_local_cli_params(const core::RequestParams& params) {
    return !params.temperature() && !params.top_p() && params.response_format() != core::ResponseFormat::JsonObject;
}

bool local_cli_role(core::MessageRole role) {
    return role == core::MessageRole::User || role == core::MessageRole::Model;
}

json text_messages(std::span<const core::ProviderMessage> input) {
    json messages = json::array();
    for (const auto& message : input) {
        json content;
        if (message.form == core::ContentForm::String && message.parts.size() == 1) {
            content = message.parts.front().view();
        } else {
            content = json::array();
            for (const auto& part : message.parts) {
                content.push_back({{"type", "text"}, {"text", part.view()}});
            }
        }
        messages.push_back({{"role", detail::role_name(message.role)}, {"content", std::move(content)}});
    }
    return messages;
}

}  // namespace

bool supports_local_cli_input(const core::PromptDocument& document, const core::RequestParams& params) {
    const auto segments = document.segments();
    if (!supports_local_cli_params(params) || segments.empty()) {
        return false;
    }
    const auto last = segments.back().source();
    const auto* last_message = std::get_if<core::MessageSource>(&last);
    return last_message && last_message->role == core::MessageRole::User &&
           std::ranges::all_of(segments, [](const core::Segment& segment) {
               const auto source = segment.source();
               const auto* message = std::get_if<core::MessageSource>(&source);
               return message && local_cli_role(message->role) && !segment.text().empty();
           });
}

std::string provider_request_body(const core::ProviderRequest& request, std::string_view model_alias,
                                  bool has_pseudonyms) {
    const auto& params = request.params();
    auto messages = text_messages(request.messages());
    if (has_pseudonyms) {
        messages.insert(messages.begin(), json{{"role", "system"}, {"content", pseudonym_guidance}});
    }
    json body = {{"model", model_alias},
                 {"messages", std::move(messages)},
                 {"max_tokens", params.max_output_tokens()},
                 {"n", 1},
                 {"stream", false}};
    if (params.temperature()) {
        body["temperature"] = *params.temperature();
    }
    if (params.top_p()) {
        body["top_p"] = *params.top_p();
    }
    if (!request.stop().empty()) {
        json stop = json::array();
        for (const auto& s : request.stop()) {
            stop.push_back(s.view());
        }
        body["stop"] = std::move(stop);
    }
    if (params.response_format()) {
        body["response_format"] = {
            {"type", *params.response_format() == core::ResponseFormat::JsonObject ? "json_object" : "text"}};
    }
    return body.dump();
}

std::expected<std::string, ProviderRequestError> provider_request_body(const core::ProviderRequest& request,
                                                                      std::string_view model_alias,
                                                                      ProviderProtocol protocol,
                                                                      bool has_pseudonyms) {
    if (protocol == ProviderProtocol::ChatCompletions) {
        return provider_request_body(request, model_alias, has_pseudonyms);
    }

    const auto& params = request.params();
    if (protocol == ProviderProtocol::LocalCliText) {
        const auto messages = request.messages();
        if (!supports_local_cli_params(params) || !request.stop().empty() || messages.empty() ||
            messages.back().role != core::MessageRole::User || !std::ranges::all_of(messages, [](const auto& message) {
                return local_cli_role(message.role) && !message.parts.empty() &&
                       std::ranges::none_of(message.parts, [](const auto& part) { return part.empty(); });
            })) {
            return std::unexpected(ProviderRequestError::Unsupported);
        }
        if (messages.size() == 1 && messages.front().parts.size() == 1) {
            return std::string(messages.front().parts.front().view());
        }
        return "Use this JSON conversation history as context and answer only its final user message. "
               "Preserve protected markers exactly.\n" + text_messages(messages).dump();
    }

    json messages = json::array();
    json system = json::array();
    bool dialogue_started = false;
    bool has_user_message = false;
    for (const auto& message : request.messages()) {
        if (message.role == core::MessageRole::System) {
            if (dialogue_started) return std::unexpected(ProviderRequestError::Unsupported);
            for (const auto& part : message.parts) {
                if (protocol == ProviderProtocol::GenerateContent) {
                    system.push_back({{"text", part.view()}});
                } else {
                    system.push_back({{"type", "text"}, {"text", part.view()}});
                }
            }
            continue;
        }
        if (message.role == core::MessageRole::Developer || message.parts.empty()) {
            return std::unexpected(ProviderRequestError::Unsupported);
        }
        dialogue_started = true;
        if (message.role == core::MessageRole::User) has_user_message = true;
        if (protocol == ProviderProtocol::GenerateContent) {
            json parts = json::array();
            for (const auto& part : message.parts) parts.push_back({{"text", part.view()}});
            const std::string_view role = message.role == core::MessageRole::User ? "user" : "model";
            messages.push_back({{"role", role}, {"parts", std::move(parts)}});
        } else {
            json content;
            if (message.form == core::ContentForm::String && message.parts.size() == 1) {
                content = message.parts.front().view();
            } else {
                content = json::array();
                for (const auto& part : message.parts) {
                    content.push_back({{"type", "text"}, {"text", part.view()}});
                }
            }
            messages.push_back({{"role", detail::role_name(message.role)}, {"content", std::move(content)}});
        }
    }
    if (messages.empty() || !has_user_message) return std::unexpected(ProviderRequestError::Unsupported);
    if (has_pseudonyms) {
        if (protocol == ProviderProtocol::GenerateContent) {
            system.push_back({{"text", pseudonym_guidance}});
        } else {
            system.push_back({{"type", "text"}, {"text", pseudonym_guidance}});
        }
    }

    json body;
    if (protocol == ProviderProtocol::GenerateContent) {
        body = {{"contents", std::move(messages)},
                {"generationConfig", {{"candidateCount", 1}, {"maxOutputTokens", params.max_output_tokens()}}}};
        if (!system.empty()) body["systemInstruction"] = {{"parts", std::move(system)}};
        auto& generation = body["generationConfig"];
        if (params.temperature()) generation["temperature"] = *params.temperature();
        if (params.top_p()) generation["topP"] = *params.top_p();
        if (params.response_format()) {
            generation["responseMimeType"] = *params.response_format() == core::ResponseFormat::JsonObject
                ? "application/json" : "text/plain";
        }
        if (!request.stop().empty()) {
            json stop = json::array();
            for (const auto& sequence : request.stop()) stop.push_back(sequence.view());
            generation["stopSequences"] = std::move(stop);
        }
        return body.dump();
    }

    if (params.temperature() || params.top_p() ||
        (params.response_format() && *params.response_format() == core::ResponseFormat::JsonObject)) {
        return std::unexpected(ProviderRequestError::Unsupported);
    }
    body = {{"model", model_alias}, {"max_tokens", params.max_output_tokens()}, {"messages", std::move(messages)}};
    if (!system.empty()) body["system"] = std::move(system);
    if (!request.stop().empty()) {
        json stop = json::array();
        for (const auto& sequence : request.stop()) stop.push_back(sequence.view());
        body["stop_sequences"] = std::move(stop);
    }
    return body.dump();
}

}  // namespace prompt_airlock::gateway
