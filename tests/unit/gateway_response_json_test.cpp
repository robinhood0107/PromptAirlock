#include "prompt_airlock/gateway/response_json.hpp"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <string>
#include <utility>

#include "../../src/gateway/role_name.hpp"

namespace {

namespace core = prompt_airlock::core;
namespace gw = prompt_airlock::gateway;
using json = nlohmann::json;

std::string model_role() { return std::string(gw::detail::role_name(core::MessageRole::Model)); }

json answer(json message_extra = json::object(), json choice_extra = json::object()) {
    json message = {{"role", model_role()}, {"content", "답입니다"}, {"refusal", nullptr}, {"annotations", json::array()}};
    message.update(message_extra);
    json choice = {{"index", 0}, {"message", message}, {"finish_reason", "stop"}, {"logprobs", nullptr}};
    choice.update(choice_extra);
    return {{"id", "provider-id"}, {"object", "chat.completion"}, {"created", 1}, {"model", "provider-model"},
            {"system_fingerprint", "fp"}, {"choices", json::array({choice})},
            {"usage", {{"prompt_tokens", 3}, {"completion_tokens", 4}, {"total_tokens", 7}, {"details", {{"x", 1}}}}}};
}

json generated_answer(json part = {{"text", "답입니다"}}, std::string finish = "STOP") {
    return {{"candidates", json::array({{{"content", {{"role", "model"}, {"parts", json::array({part})}}},
                                         {"finishReason", std::move(finish)}}})},
            {"usageMetadata", {{"promptTokenCount", 3}, {"candidatesTokenCount", 4}, {"totalTokenCount", 7}}}};
}

json messages_answer(json block = {{"type", "text"}, {"text", "답입니다"}}, std::string finish = "end_turn") {
    return {{"role", model_role()}, {"content", json::array({block})}, {"stop_reason", std::move(finish)},
            {"usage", {{"input_tokens", 3}, {"output_tokens", 4}}}};
}

TEST(GatewayResponseJson, ReadsOnlyAllowedFields) {
    const auto parsed = gw::parse_provider_answer(answer().dump());
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(parsed->content.view(), "답입니다");
    EXPECT_EQ(parsed->finish_reason, "stop");
    ASSERT_TRUE(parsed->usage.has_value());
    EXPECT_EQ(parsed->usage->total_tokens, 7);
}

TEST(GatewayResponseJson, PreservesChatTextWithToolsAudioAndLogprobs) {
    const json call = json::array({{{"id", "c"}, {"type", "function"}}});
    const auto parsed = gw::parse_provider_answer(answer({{"tool_calls", call}, {"audio", {{"data", "x"}}}},
        {{"finish_reason", "tool_calls"}, {"logprobs", {{"content", json::array()}}}}).dump());
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed->content.view(), "답입니다");
    EXPECT_EQ(parsed->finish_reason, "stop");
    EXPECT_FALSE(gw::parse_provider_answer(answer({{"content", nullptr}, {"tool_calls", call}}).dump()));

    const auto blocks = json::array({nullptr, {{"text", "첫 "}, {"type", "text"}},
                                     {{"text", {{"transcript", "음성에 딸린 설명"}}}, {"type", "audio"}},
                                     {{"type", "text"}, {"text", "답변"}}});
    const auto multipart = gw::parse_provider_answer(answer({{"content", blocks}}).dump());
    ASSERT_TRUE(multipart);
    EXPECT_EQ(multipart->content.view(), "첫 답변");
}

TEST(GatewayResponseJson, RejectsMalformedAnswers) {
    EXPECT_EQ(gw::parse_provider_answer("").error(), gw::AnswerError::Malformed);
    EXPECT_EQ(gw::parse_provider_answer("[]").error(), gw::AnswerError::Malformed);
    EXPECT_EQ(gw::parse_provider_answer(answer({{"content", nullptr}}).dump()).error(), gw::AnswerError::Malformed);
    EXPECT_EQ(gw::parse_provider_answer(answer({{"role", "user"}}).dump()).error(), gw::AnswerError::Malformed);
    std::string duplicate = answer().dump();
    duplicate.insert(1, R"("id":"again",)");
    EXPECT_EQ(gw::parse_provider_answer(duplicate).error(), gw::AnswerError::Malformed);
    std::string deep = answer().dump();
    deep.insert(deep.size() - 1, R"(,"extra":)" + std::string(20, '[') + std::string(20, ']'));
    EXPECT_EQ(gw::parse_provider_answer(deep).error(), gw::AnswerError::Malformed);
}

TEST(GatewayResponseJson, ClientResponseIsRebuilt) {
    const json body = json::parse(gw::client_response_body("chatcmpl-pa-1", 42, "demo-alias", "복원된 답", "length",
                                                           gw::Usage{1, 2, 3}));
    EXPECT_EQ(body["id"], "chatcmpl-pa-1");
    EXPECT_EQ(body["model"], "demo-alias");
    EXPECT_EQ(body["choices"][0]["message"]["content"], "복원된 답");
    EXPECT_EQ(body["choices"][0]["message"]["role"].get<std::string>(), model_role());
    EXPECT_EQ(body["choices"][0]["finish_reason"], "length");
    EXPECT_EQ(body["usage"]["total_tokens"], 3);
    EXPECT_FALSE(body.contains("system_fingerprint"));
}

TEST(GatewayResponseJson, OddFinishReasonBecomesStop) {
    const auto parsed = gw::parse_provider_answer(answer(json::object(), {{"finish_reason", "<script>"}}).dump());
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(parsed->finish_reason, "stop");
}

TEST(GatewayResponseJson, ReadsGeneratedContentAndMapsItsFinishStatus) {
    const auto parsed = gw::parse_provider_answer(generated_answer().dump(), gw::ProviderProtocol::GenerateContent);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(parsed->content.view(), "답입니다");
    EXPECT_EQ(parsed->finish_reason, "stop");
    ASSERT_TRUE(parsed->usage.has_value());
    EXPECT_EQ(parsed->usage->total_tokens, 7);

    const auto limited = gw::parse_provider_answer(generated_answer({{"text", "답입니다"}}, "MAX_TOKENS").dump(),
                                                    gw::ProviderProtocol::GenerateContent);
    ASSERT_TRUE(limited.has_value());
    EXPECT_EQ(limited->finish_reason, "length");
}

TEST(GatewayResponseJson, IgnoresGeneratedThoughtSignatureOnTextOnlyAnswer) {
    const auto parsed = gw::parse_provider_answer(
        generated_answer({{"text", "답입니다"}, {"thoughtSignature", "c3ludGhldGlj"}}).dump(),
        gw::ProviderProtocol::GenerateContent);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(parsed->content.view(), "답입니다");
    EXPECT_EQ(parsed->finish_reason, "stop");

    const auto non_string = generated_answer({{"text", "답입니다"}, {"thoughtSignature", json::object()}});
    const auto without_signature = gw::parse_provider_answer(non_string.dump(), gw::ProviderProtocol::GenerateContent);
    ASSERT_TRUE(without_signature);
    EXPECT_EQ(without_signature->content.view(), "답입니다");
    const auto tool = generated_answer({{"functionCall", {{"name", "tool"}}}, {"thoughtSignature", "c3ludGhldGlj"}});
    EXPECT_EQ(gw::parse_provider_answer(tool.dump(), gw::ProviderProtocol::GenerateContent).error(),
              gw::AnswerError::Forbidden);
}

TEST(GatewayResponseJson, IgnoresAdditionalMetadataOnGeneratedTextOnlyAnswer) {
    const json reply = generated_answer({
        {"text", "답입니다"}, {"thought", false},
        {"futureMetadata", {{"text", "버리는 부가 정보"}, {"detail", json::array({1, true, nullptr})}}},
    });
    const auto parsed = gw::parse_provider_answer(reply.dump(), gw::ProviderProtocol::GenerateContent);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(parsed->content.view(), "답입니다");
}

TEST(GatewayResponseJson, UsesFinalTextAndDiscardsGeneratedThoughtSummaries) {
    auto reply = generated_answer({{"thought", true}, {"text", "검사할 자료를 찾는 중"}});
    auto& parts = reply["candidates"][0]["content"]["parts"];
    EXPECT_FALSE(gw::parse_provider_answer(reply.dump(), gw::ProviderProtocol::GenerateContent));
    parts.push_back({{"thoughtSignature", "signature-only"}});
    parts.push_back({{"text", "최종 답변"}, {"thought", false}, {"thoughtSignature", "signature"}});
    const auto parsed = gw::parse_provider_answer(reply.dump(), gw::ProviderProtocol::GenerateContent);
    ASSERT_TRUE(parsed) << static_cast<int>(parsed.error());
    EXPECT_EQ(parsed->content.view(), "최종 답변");

    parts.push_back({{"functionCall", {{"name", "tool"}}}});
    parts.push_back({{"inlineData", {{"mimeType", "audio/wav"}, {"data", "aUdhdmU="}}}});
    parts.push_back({{"text", " 이어서 출력합니다."}});
    const auto mixed = gw::parse_provider_answer(reply.dump(), gw::ProviderProtocol::GenerateContent);
    ASSERT_TRUE(mixed);
    EXPECT_EQ(mixed->content.view(), "최종 답변 이어서 출력합니다.");
}

TEST(GatewayResponseJson, ReadsFinalTextAfterProviderManagedCodeExecution) {
    auto reply = generated_answer({{"text", "계산 계획"}});
    auto& parts = reply["candidates"][0]["content"]["parts"];
    parts.push_back({{"executableCode", {{"language", "PYTHON"}, {"code", "print(12 + 5)"}}}});
    EXPECT_FALSE(gw::parse_provider_answer(reply.dump(), gw::ProviderProtocol::GenerateContent));
    parts.push_back({{"codeExecutionResult", {{"outcome", "OUTCOME_OK"}, {"output", "17"}}}});
    EXPECT_FALSE(gw::parse_provider_answer(reply.dump(), gw::ProviderProtocol::GenerateContent));
    parts.push_back({{"text", "합계 17개"}});
    const auto parsed = gw::parse_provider_answer(reply.dump(), gw::ProviderProtocol::GenerateContent);
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed->content.view(), "합계 17개");

    parts[1]["executableCode"] = "not an object";
    const auto malformed = gw::parse_provider_answer(reply.dump(), gw::ProviderProtocol::GenerateContent);
    ASSERT_FALSE(malformed);
    EXPECT_EQ(malformed.error(), gw::AnswerError::Forbidden);
}

TEST(GatewayResponseJson, RejectsNonTextPayloadMixedIntoGeneratedTextPart) {
    for (const auto* key : {"inlineData", "fileData", "functionCall", "functionResponse",
                            "executableCode", "codeExecutionResult", "toolCall", "toolResponse"}) {
        const auto reply = generated_answer({{"text", "답입니다"}, {key, json::object()}});
        const auto parsed = gw::parse_provider_answer(reply.dump(), gw::ProviderProtocol::GenerateContent);
        ASSERT_FALSE(parsed.has_value()) << key;
        EXPECT_EQ(parsed.error(), gw::AnswerError::Forbidden) << key;
    }
    for (const auto& thought : {json("false"), json(nullptr)}) {
        const auto reply = generated_answer({{"text", "추론 요약"}, {"thought", thought}});
        const auto parsed = gw::parse_provider_answer(reply.dump(), gw::ProviderProtocol::GenerateContent);
        ASSERT_FALSE(parsed.has_value());
        EXPECT_EQ(parsed.error(), gw::AnswerError::Forbidden);
    }
}

TEST(GatewayResponseJson, ReadsMessagesAndMapsItsFinishStatus) {
    const auto parsed = gw::parse_provider_answer(messages_answer().dump(), gw::ProviderProtocol::Messages);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(parsed->content.view(), "답입니다");
    EXPECT_EQ(parsed->finish_reason, "stop");
    ASSERT_TRUE(parsed->usage.has_value());
    EXPECT_EQ(parsed->usage->total_tokens, 7);

    const auto limited = gw::parse_provider_answer(messages_answer({{"type", "text"}, {"text", "답입니다"}},
                                                                  "max_tokens").dump(),
                                                    gw::ProviderProtocol::Messages);
    ASSERT_TRUE(limited.has_value());
    EXPECT_EQ(limited->finish_reason, "length");
}

TEST(GatewayResponseJson, ProjectsTheFirstCandidateAndRejectsUnusableAnswers) {
    EXPECT_FALSE(gw::parse_provider_answer(answer().dump(), gw::ProviderProtocol::GenerateContent));
    EXPECT_FALSE(gw::parse_provider_answer(answer().dump(), gw::ProviderProtocol::Messages));
    EXPECT_FALSE(gw::parse_provider_answer(generated_answer().dump(), gw::ProviderProtocol::Messages));

    auto candidate_reply = generated_answer();
    candidate_reply["candidates"].push_back(generated_answer({{"text", "별도 후보"}})["candidates"][0]);
    const auto selected = gw::parse_provider_answer(candidate_reply.dump(), gw::ProviderProtocol::GenerateContent);
    ASSERT_TRUE(selected);
    EXPECT_EQ(selected->content.view(), "답입니다");
    EXPECT_EQ(gw::parse_provider_answer(generated_answer({{"functionCall", {{"name", "tool"}}}}).dump(),
                                        gw::ProviderProtocol::GenerateContent).error(), gw::AnswerError::Forbidden);
    EXPECT_EQ(gw::parse_provider_answer(generated_answer(nullptr).dump(), gw::ProviderProtocol::GenerateContent).error(),
              gw::AnswerError::Forbidden);

    auto messages = messages_answer();
    messages["content"].push_back({{"type", "thinking"}, {"text", "추론 본문"}});
    messages["content"].push_back({{"text", " 그다음 답입니다"}, {"type", "text"}});
    messages["content"].push_back({{"type", "tool_use"}, {"id", "x"}});
    messages["stop_reason"] = "tool_use";
    const auto mixed = gw::parse_provider_answer(messages.dump(), gw::ProviderProtocol::Messages);
    ASSERT_TRUE(mixed);
    EXPECT_EQ(mixed->content.view(), "답입니다 그다음 답입니다");
    EXPECT_EQ(mixed->finish_reason, "stop");
    EXPECT_EQ(gw::parse_provider_answer(messages_answer({{"type", "tool_use"}, {"id", "x"}}).dump(),
                                        gw::ProviderProtocol::Messages).error(), gw::AnswerError::Forbidden);
    EXPECT_EQ(gw::parse_provider_answer(messages_answer({{"type", nullptr}, {"text", "답입니다"}}).dump(),
                                        gw::ProviderProtocol::Messages).error(), gw::AnswerError::Forbidden);
    EXPECT_EQ(gw::parse_provider_answer(messages_answer(nullptr).dump(), gw::ProviderProtocol::Messages).error(),
              gw::AnswerError::Forbidden);
    EXPECT_EQ(gw::parse_provider_answer(
                  messages_answer({{"type", "text"}, {"text", "답입니다"}}, "unknown_status").dump(),
                  gw::ProviderProtocol::Messages).error(), gw::AnswerError::Forbidden);
}

TEST(GatewayResponseJson, NewFormatsKeepDuplicateKeyAndDepthGuards) {
    const std::string duplicate_generated =
        R"({"candidates":[{"content":{"role":"model","parts":[{"text":"a","text":"b"}]}}]})";
    EXPECT_EQ(gw::parse_provider_answer(duplicate_generated, gw::ProviderProtocol::GenerateContent).error(),
              gw::AnswerError::Malformed);
    const std::string duplicate_metadata =
        R"({"candidates":[{"content":{"role":"model","parts":[{"text":"a","extra":{"x":1,"x":2}}]}}]})";
    EXPECT_EQ(gw::parse_provider_answer(duplicate_metadata, gw::ProviderProtocol::GenerateContent).error(),
              gw::AnswerError::Malformed);
    const std::string deep_metadata =
        R"({"candidates":[{"content":{"role":"model","parts":[{"text":"a","extra":)" +
        std::string(20, '[') + "0" + std::string(20, ']') + "}]}}]}";
    EXPECT_EQ(gw::parse_provider_answer(deep_metadata, gw::ProviderProtocol::GenerateContent).error(),
              gw::AnswerError::Malformed);
    const std::string duplicate_messages =
        R"({"role":")" + model_role() + R"(","content":[{"type":"text","text":"a","text":"b"}]})";
    EXPECT_EQ(gw::parse_provider_answer(duplicate_messages, gw::ProviderProtocol::Messages).error(),
              gw::AnswerError::Malformed);

    std::string deep = generated_answer().dump();
    deep.insert(deep.size() - 1, R"(,"extra":)" + std::string(20, '[') + std::string(20, ']'));
    EXPECT_EQ(gw::parse_provider_answer(deep, gw::ProviderProtocol::GenerateContent).error(), gw::AnswerError::Malformed);
    deep = messages_answer().dump();
    deep.insert(deep.size() - 1, R"(,"extra":)" + std::string(20, '[') + std::string(20, ']'));
    EXPECT_EQ(gw::parse_provider_answer(deep, gw::ProviderProtocol::Messages).error(), gw::AnswerError::Malformed);
}

}  // namespace
