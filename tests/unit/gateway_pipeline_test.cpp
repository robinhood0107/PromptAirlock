// 처리 단계 시험: 가짜 가명 범위와 가짜 provider 로, 거절 경로마다 provider 호출이 0 인지와
// provider 로 나가는 본문에 원문이 없는지를 본다.
#include "prompt_airlock/gateway/pipeline.hpp"

#include <boost/asio/as_tuple.hpp>
#include <boost/asio/bind_cancellation_slot.hpp>
#include <boost/asio/cancellation_signal.hpp>
#include <boost/asio/co_spawn.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/thread_pool.hpp>
#include <boost/asio/use_future.hpp>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <future>
#include <fstream>
#include "document_writer.hpp"
#include <memory>
#include <mutex>
#include <stop_token>
#include <string>
#include <vector>

#include "../../src/gateway/role_name.hpp"
#include "fake_vault.hpp"
#include "mock_provider.hpp"

namespace {

namespace asio = boost::asio;
namespace core = prompt_airlock::core;
namespace detect = prompt_airlock::detect;
namespace gw = prompt_airlock::gateway;
using json = nlohmann::json;

// 살아 있는 가명 범위 수. 범위 하나에 하나 만들고 범위가 사라질 때 함께 사라진다.
struct LiveScope {
    explicit LiveScope(std::atomic<int>& count) : count_(count) { ++count_; }
    LiveScope(const LiveScope&) = delete;
    LiveScope& operator=(const LiveScope&) = delete;
    ~LiveScope() { --count_; }

private:
    std::atomic<int>& count_;
};

// 가짜 범위가 실패하도록 고를 수 있게 감싼다.
class TestScope {
public:
    TestScope(std::shared_ptr<pa_test::FakeVault> vault, bool fail_issue, std::atomic<int>& live)
        : vault_(std::move(vault)), fail_(fail_issue), live_(std::make_shared<LiveScope>(live)) {}
    std::expected<core::Token, core::ProtectionError> issue(core::EntityType type, std::string_view value) {
        if (fail_) {
            return std::unexpected(core::ProtectionError::IssuerUnavailable);
        }
        return vault_->issue(type, value);
    }
    std::expected<core::SensitiveText, core::RestoreError> resolve(const core::Token& token) {
        return vault_->resolve(token);
    }

private:
    std::shared_ptr<pa_test::FakeVault> vault_;
    bool fail_;
    std::shared_ptr<LiveScope> live_;
};

class FailingNer final : public detect::NerScanner {
public:
    std::expected<std::vector<core::EntitySpan>, core::DetectError> scan(std::string_view, core::SegmentIndex,
                                                                        const detect::DetectionView&, std::stop_token) const override {
        return std::unexpected(core::DetectError::Unavailable);
    }
};

class CountingNer final : public detect::NerScanner {
public:
    std::expected<std::vector<core::EntitySpan>, core::DetectError> scan(std::string_view, core::SegmentIndex,
                                                                        const detect::DetectionView&,
                                                                        std::stop_token) const override {
        ++calls_;
        return std::vector<core::EntitySpan>{};
    }
    int calls() const { return calls_; }

private:
    mutable std::atomic<int> calls_{0};
};

// 취소 신호가 올 때까지(최대 5초) 기다린다. 신호를 받으면 NerPool 처럼 Timeout 을 낸다.
class StopNer final : public detect::NerScanner {
public:
    std::expected<std::vector<core::EntitySpan>, core::DetectError> scan(std::string_view, core::SegmentIndex,
                                                                        const detect::DetectionView&,
                                                                        std::stop_token stop) const override {
        std::unique_lock lock(mutex_);
        (void)changed_.wait_for(lock, stop, std::chrono::seconds(5), [] { return false; });
        if (stop.stop_requested()) {
            stopped_ = true;
            return std::unexpected(core::DetectError::Timeout);
        }
        return std::vector<core::EntitySpan>{};
    }
    bool stopped() const { return stopped_; }

private:
    mutable std::mutex mutex_;
    mutable std::condition_variable_any changed_;
    mutable std::atomic<bool> stopped_{false};
};

// 문이 열릴 때까지(최대 5초) 기다렸다가 아무것도 찾지 않는다. 기다리다 시간이 다 됐는지를 남긴다.
class GatedNer final : public detect::NerScanner {
public:
    std::expected<std::vector<core::EntitySpan>, core::DetectError> scan(std::string_view, core::SegmentIndex,
                                                                        const detect::DetectionView&, std::stop_token) const override {
        ++calls_;
        if (gate_.wait_for(std::chrono::seconds(5)) != std::future_status::ready) {
            timed_out_ = true;
        }
        return std::vector<core::EntitySpan>{};
    }
    void open() { opener_.set_value(); }
    int calls() const { return calls_; }
    bool timed_out() const { return timed_out_; }

private:
    std::promise<void> opener_;
    std::shared_future<void> gate_ = opener_.get_future().share();
    mutable std::atomic<int> calls_{0};
    mutable std::atomic<bool> timed_out_{false};
};

class GatewayPipeline : public ::testing::Test {
protected:
    gw::Pipeline make(const detect::Detectors& detectors, std::size_t in_flight_limit = gw::pipeline_in_flight_limit,
                      std::chrono::milliseconds time_limit = gw::request_time_limit, gw::SentenceCheck sentence = {},
                      prompt_airlock::audit::AuditLog* audit = nullptr, std::filesystem::path extractor = {},
                      gw::ProviderProtocol protocol = gw::ProviderProtocol::ChatCompletions,
                      unsigned rate_limit_retries = gw::default_rate_limit_retries) {
        return gw::Pipeline(
            detectors,
            [this]() -> std::expected<gw::PseudonymScope, core::VaultError> {
                ++scope_open_calls_;
                if (vault_down_) {
                    return std::unexpected(core::VaultError::Unavailable);
                }
                return gw::PseudonymScope(TestScope(vault_, issuer_fails_, live_scopes_));
            },
            [this](std::string body, std::uint32_t) -> asio::awaitable<std::expected<gw::ProviderReply, gw::ProviderError>> {
                ++provider_calls_;
                sent_.push_back(std::move(body));
                if (during_first_provider_call_ && provider_calls_ == 1) {
                    co_await during_first_provider_call_();
                }
                if (provider_hangs_) {
                    // 답하지 않는 provider. 취소되면 바로 돌아온다(실제 클라이언트가 연결을 끊는 것과 같다).
                    asio::steady_timer never(co_await asio::this_coro::executor, std::chrono::hours(1));
                    (void)co_await never.async_wait(asio::as_tuple(asio::use_awaitable));
                    co_return std::unexpected(gw::ProviderError::Unavailable);
                }
                if (provider_unavailable_) {
                    co_return std::unexpected(gw::ProviderError::Unavailable);
                }
                if (provider_fails_) {
                    co_return std::unexpected(gw::ProviderError::Timeout);
                }
                co_return gw::ProviderReply{provider_status_for_call_ ? provider_status_for_call_(provider_calls_) : provider_status_,
                    answer_ ? answer_(sent_.back()) : pa_mock::make_answer(sent_.back()), provider_retry_after_};
            },
            *core::OutputTokenCap::make(512), "demo-alias", work_.get_executor(), audit, in_flight_limit, time_limit,
            std::move(sentence), std::move(extractor), protocol, rate_limit_retries);
    }

    gw::JsonResponse run(const gw::Pipeline& pipeline, std::string body,
                         core::GradePolicy policy = core::GradePolicy::OOnly, std::string confirm = {},
                         gw::RequestPurpose purpose = gw::RequestPurpose::Chat) {
        asio::io_context io;
        auto grade = core::resolve_grade(policy, {});
        auto future = asio::co_spawn(
            io, pipeline.handle(gw::AcceptedRequest{&origin_, *grade, std::move(body), {}, std::move(confirm), {}, purpose}),
            asio::use_future);
        io.run();
        return future.get();
    }

    gw::JsonResponse preview(const gw::Pipeline& pipeline, std::string body, std::string confirm = {}) {
        return run(pipeline, std::move(body), core::GradePolicy::OOnly, std::move(confirm), gw::RequestPurpose::Preview);
    }

    gw::JsonResponse approve(const gw::Pipeline& pipeline, std::string_view token) {
        return run(pipeline, json{{"token", token}}.dump(), core::GradePolicy::OOnly, {}, gw::RequestPurpose::Approve);
    }

    static std::string ask(std::string_view text) {
        return json{{"model", "client-model"}, {"messages", json::array({{{"role", "user"}, {"content", text}}})}}.dump();
    }

    static std::string code_of(const gw::JsonResponse& r) { return json::parse(r.body)["error"]["code"]; }

    // provider 가 내는 답(content 만 정한다)
    static std::string answer_with(std::string_view content, json message_extra = json::object()) {
        json message = {{"role", gw::detail::role_name(core::MessageRole::Model)}, {"content", content}};
        message.update(message_extra);
        return json{{"choices", json::array({{{"index", 0}, {"message", message}, {"finish_reason", "stop"}}})}}.dump();
    }

    // 보낸 본문에서 첫 token 을 꺼낸다
    static std::string first_token(const std::string& sent) {
        const auto tokens = core::scan_tokens(sent);
        if (tokens.empty()) {
            ADD_FAILURE() << "보호된 요청에 가명 표지가 없습니다.";
            return {};
        }
        return std::string(tokens.front().token.text());
    }

    std::function<std::string(const std::string&)> answer_;
    std::function<asio::awaitable<void>()> during_first_provider_call_;  // 첫 요청이 provider 를 기다리는 동안 할 일

    gw::Origin origin_{"test-origin", {}, core::GradePolicy::OOnly};
    asio::thread_pool work_{2};

    detect::Detectors detectors_ = *detect::Detectors::make({});
    std::shared_ptr<pa_test::FakeVault> vault_ = std::make_shared<pa_test::FakeVault>(20261022);
    bool vault_down_ = false;
    bool issuer_fails_ = false;
    bool provider_fails_ = false;
    bool provider_unavailable_ = false;
    unsigned provider_status_ = 200;
    std::function<unsigned(int)> provider_status_for_call_;
    std::optional<std::chrono::seconds> provider_retry_after_;
    bool provider_hangs_ = false;
    std::atomic<int> live_scopes_{0};
    std::atomic<int> scope_open_calls_{0};
    int provider_calls_ = 0;
    std::vector<std::string> sent_;
};

TEST_F(GatewayPipeline, SendsOnlyPseudonymizedRequestBuiltByGateway) {
    const auto pipeline = make(detectors_);
    const auto reply = run(pipeline, ask("담당자 연락처 010-2345-6789, 메일 kim.demo@example.org 로 회신 부탁"));
    ASSERT_EQ(provider_calls_, 1);
    const json sent = json::parse(sent_.front());
    // 원문은 나가지 않는다
    EXPECT_EQ(sent_.front().find("010-2345-6789"), std::string::npos);
    EXPECT_EQ(sent_.front().find("kim.demo@example.org"), std::string::npos);
    ASSERT_EQ(sent["messages"].size(), 2u);
    EXPECT_EQ(sent["messages"][0]["role"], "system");
    const auto guidance = sent["messages"][0]["content"].get<std::string>();
    EXPECT_NE(guidance.find(core::token_open), std::string::npos);
    EXPECT_NE(guidance.find(core::token_close), std::string::npos);
    EXPECT_EQ(sent["messages"][1]["role"], "user");
    const std::string content = sent["messages"][1]["content"];
    EXPECT_NE(content.find(std::string(core::token_open)), std::string::npos);
    // 게이트웨이가 정한 값만 들어간다
    EXPECT_EQ(sent["model"], "demo-alias");
    EXPECT_EQ(sent["max_tokens"], 512);
    EXPECT_EQ(sent["n"], 1);
    EXPECT_EQ(sent["stream"], false);
    EXPECT_FALSE(sent.contains("store"));
    // 답은 같은 범위에서 원래 값으로 되돌아온다
    ASSERT_EQ(reply.status, 200u) << reply.body;
    const json answer = json::parse(reply.body);
    const std::string restored = answer["choices"][0]["message"]["content"];
    EXPECT_NE(restored.find("010-2345-6789"), std::string::npos);
    EXPECT_NE(restored.find("kim.demo@example.org"), std::string::npos);
    EXPECT_EQ(restored.find(std::string(core::token_open)), std::string::npos);
    EXPECT_EQ(answer["model"], "demo-alias");
    EXPECT_TRUE(answer["id"].get<std::string>().starts_with("chatcmpl-pa-"));
}

TEST_F(GatewayPipeline, EmailPseudonymWithoutDelimitersIsNeverRestored) {
    std::string bare;
    answer_ = [&](const std::string& sent) {
        const auto token = first_token(sent);
        if (token.empty()) return answer_with({});
        bare = token.substr(core::token_open.size(), token.size() - core::token_open.size() - core::token_close.size());
        return answer_with(bare);
    };
    const auto pipeline = make(detectors_);
    const auto reply = run(pipeline, ask("연락처 role3@example.test"));
    ASSERT_EQ(reply.status, 200u);
    ASSERT_EQ(provider_calls_, 1);
    EXPECT_TRUE(bare.starts_with("EMAIL_"));
    EXPECT_EQ(json::parse(reply.body)["choices"][0]["message"]["content"], bare);
    EXPECT_EQ(reply.body.find("role3@example.test"), std::string::npos);
}

TEST_F(GatewayPipeline, KeepsContentPartsAndStop) {
    const auto pipeline = make(detectors_);
    const std::string body =
        R"({"messages":[{"role":"user","content":[{"type":"text","text":"첫째"},{"type":"text","text":"둘째"}]}],)"
        R"("stop":"끝","max_tokens":100000,"temperature":0.2})";
    (void)run(pipeline, body);
    ASSERT_EQ(provider_calls_, 1);
    const json sent = json::parse(sent_.front());
    ASSERT_EQ(sent["messages"].size(), 1u);
    ASSERT_TRUE(sent["messages"][0]["content"].is_array());
    EXPECT_EQ(sent["messages"][0]["content"][1]["text"], "둘째");
    EXPECT_EQ(sent["stop"][0], "끝");
    EXPECT_EQ(sent["max_tokens"], 512);  // 상한으로 줄인다
    EXPECT_EQ(sent["temperature"], 0.2);
}

TEST_F(GatewayPipeline, GenerateContentUsesVerifiedPromptAndItsWireSchema) {
    answer_ = [](const std::string&) {
        return R"({"candidates":[{"content":{"role":"model","parts":[{"text":"확인"}]},"finishReason":"STOP"}]})";
    };
    const auto pipeline = make(detectors_, gw::pipeline_in_flight_limit, gw::request_time_limit, {}, nullptr, {},
                               gw::ProviderProtocol::GenerateContent);
    const auto reply = run(pipeline, ask("담당자 연락처 010-2345-6789"));
    ASSERT_EQ(reply.status, 200u);
    ASSERT_EQ(provider_calls_, 1);
    const json sent = json::parse(sent_.front());
    ASSERT_EQ(sent["contents"][0]["role"], "user");
    ASSERT_EQ(sent["contents"][0]["parts"].size(), 1u);
    EXPECT_EQ(sent["contents"][0]["parts"][0]["text"].get<std::string>().find("010-2345-6789"), std::string::npos);
    EXPECT_EQ(sent["generationConfig"]["candidateCount"], 1);
    EXPECT_EQ(sent["generationConfig"]["maxOutputTokens"], 512);
    ASSERT_EQ(sent["systemInstruction"]["parts"].size(), 1u);
    EXPECT_NE(sent["systemInstruction"]["parts"][0]["text"].get<std::string>().find(core::token_close),
              std::string::npos);
    EXPECT_FALSE(sent.contains("model"));
}

TEST_F(GatewayPipeline, MessagesUsesSystemAndExistingRoleConversion) {
    answer_ = [](const std::string&) {
        return json{{"role", gw::detail::role_name(core::MessageRole::Model)},
                    {"content", json::array({{{"type", "text"}, {"text", "확인"}}})},
                    {"stop_reason", "end_turn"}}.dump();
    };
    const auto pipeline = make(detectors_, gw::pipeline_in_flight_limit, gw::request_time_limit, {}, nullptr, {},
                               gw::ProviderProtocol::Messages);
    const std::string request = json{{"model", "client-model"},
                                     {"messages", json::array({{{"role", "system"}, {"content", "규칙"}},
                                                               {{"role", "user"}, {"content", "처음"}},
                                                               {{"role", gw::detail::role_name(core::MessageRole::Model)},
                                                                {"content", "이전 답"}},
                                                               {{"role", "user"},
                                                                {"content", "담당자 연락처 010-2345-6789"}}})},
                                     {"max_tokens", 128}, {"stop", json::array({"끝"})}}.dump();
    const auto reply = run(pipeline, request);
    ASSERT_EQ(reply.status, 200u);
    ASSERT_EQ(provider_calls_, 1);
    const json sent = json::parse(sent_.front());
    EXPECT_EQ(sent["model"], "demo-alias");
    EXPECT_EQ(sent["system"][0]["text"], "규칙");
    ASSERT_EQ(sent["system"].size(), 2u);
    EXPECT_NE(sent["system"][1]["text"].get<std::string>().find(core::token_close), std::string::npos);
    ASSERT_EQ(sent["messages"].size(), 3u);
    EXPECT_EQ(sent["messages"][1]["role"].get<std::string>(),
              std::string(gw::detail::role_name(core::MessageRole::Model)));
    EXPECT_EQ(sent["messages"][2]["content"].get<std::string>().find("010-2345-6789"), std::string::npos);
    EXPECT_EQ(sent["max_tokens"], 128);
    EXPECT_EQ(sent["stop_sequences"][0], "끝");
}

TEST_F(GatewayPipeline, UnsupportedAdapterSemanticsFailBeforeProviderCall) {
    const auto pipeline = make(detectors_, gw::pipeline_in_flight_limit, gw::request_time_limit, {}, nullptr, {},
                               gw::ProviderProtocol::Messages);
    const std::vector<std::string> cases = {
        R"({"messages":[{"role":"developer","content":"must not be dropped"},{"role":"user","content":"hello"}]})",
        R"({"messages":[{"role":"user","content":"hello"}],"temperature":0.2})",
        R"({"messages":[{"role":"user","content":"hello"}],"response_format":{"type":"json_object"}})",
    };
    for (const auto& request : cases) EXPECT_EQ(run(pipeline, request).status, 400u);
    EXPECT_EQ(provider_calls_, 0);
    EXPECT_TRUE(sent_.empty());
}

TEST_F(GatewayPipeline, ChatRestoresSplitTokenWithoutKeepingAudioInAudit) {
    const auto dir = std::filesystem::temp_directory_path() /
                     ("pa-chat-output-parts-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    auto log = prompt_airlock::audit::AuditLog::open(dir, std::chrono::days(365));
    ASSERT_TRUE(log);
    const auto split_answer = [](std::string first, std::string last) {
        return json{{"choices", json::array({{{"message", {
            {"role", gw::detail::role_name(core::MessageRole::Model)},
            {"content", json::array({{{"type", "text"}, {"text", std::move(first)}},
                                     {{"type", "audio"}, {"data", "synthetic-excluded-audio"}},
                                     {{"type", "text"}, {"text", std::move(last)}}})}}}}})}}.dump();
    };
    answer_ = [&split_answer](const std::string& sent) {
        const auto token = first_token(sent);
        const auto middle = token.size() / 2;
        return split_answer(token.substr(0, middle), token.substr(middle));
    };
    const auto pipeline = make(detectors_, gw::pipeline_in_flight_limit, gw::request_time_limit, {}, log->get());
    const auto reply = run(pipeline, ask("연락처 010-2345-6789"));
    EXPECT_EQ(reply.status, 200u);
    EXPECT_EQ(json::parse(reply.body)["choices"][0]["message"]["content"], "010-2345-6789");
    EXPECT_EQ(reply.body.find("synthetic-excluded-audio"), std::string::npos);
    EXPECT_EQ(sent_.size(), 1u);
    answer_ = [&split_answer](const std::string&) { return split_answer("주민번호 900101-", "1234567"); };
    const auto rejected = run(pipeline, ask("일반 업무 문의"));
    EXPECT_EQ(code_of(rejected), "response_blocked_value");

    log->reset();
    int audited_answers = 0;
    for (const auto& file : std::filesystem::directory_iterator(dir)) {
        if (file.path().extension() != ".jsonl") continue;
        std::ifstream input(file.path());
        for (std::string line; std::getline(input, line);) {
            if (json::parse(line)["kind"] == "egress_answer") ++audited_answers;
            EXPECT_EQ(line.find("synthetic-excluded-audio"), std::string::npos);
            EXPECT_EQ(line.find("010-2345-6789"), std::string::npos);
            EXPECT_EQ(line.find("900101-1234567"), std::string::npos);
        }
    }
    EXPECT_EQ(audited_answers, 1);
    std::filesystem::remove_all(dir);
}

TEST_F(GatewayPipeline, AdapterAuditKeepsOnlyOutputCheckedText) {
    const auto dir = std::filesystem::temp_directory_path() /
                     ("pa-adapter-audit-" +
                      std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    auto log = prompt_airlock::audit::AuditLog::open(dir, std::chrono::days(365));
    ASSERT_TRUE(log);
    answer_ = [](const std::string&) {
        return R"({"metadata":"private-upstream-detail","candidates":[{"content":{"role":"model","parts":[)"
               R"({"text":"private-thought-summary","thought":true},)"
               R"({"text":"private-code-plan"},{"executableCode":{"code":"private-code-body"}},)"
               R"({"codeExecutionResult":{"output":"private-code-result"}},)"
               R"({"text":"확인","thoughtSignature":"c2lnbmF0dXJlLW11c3Qtbm90LWxlYWs=",)"
               R"("futureMetadata":{"text":"private-part-detail"}}]},"finishReason":"STOP"}]})";
    };
    const auto pipeline = make(detectors_, gw::pipeline_in_flight_limit, gw::request_time_limit, {}, log->get(), {},
                               gw::ProviderProtocol::GenerateContent);
    const auto accepted = run(pipeline, ask("일반 업무 문의"));
    EXPECT_EQ(accepted.status, 200u);
    EXPECT_EQ(json::parse(accepted.body)["choices"][0]["message"]["content"], "확인");
    EXPECT_EQ(accepted.body.find("c2lnbmF0dXJlLW11c3Qtbm90LWxlYWs="), std::string::npos);
    EXPECT_EQ(accepted.body.find("private-part-detail"), std::string::npos);
    EXPECT_EQ(accepted.body.find("private-thought-summary"), std::string::npos);
    EXPECT_EQ(accepted.body.find("private-code-"), std::string::npos);

    answer_ = [](const std::string&) {
        return R"({"candidates":[{"content":{"role":"model","parts":[{"text":"주민번호 900101-1234567"}]},"finishReason":"STOP"}]})";
    };
    const auto rejected = run(pipeline, ask("일반 업무 문의"));
    EXPECT_EQ(rejected.status, 502u) << rejected.body;
    EXPECT_EQ(code_of(rejected), "response_blocked_value");
    EXPECT_EQ(provider_calls_, 2);

    log->reset();
    std::string audit_text;
    int answer_records = 0;
    for (const auto& file : std::filesystem::directory_iterator(dir)) {
        if (file.path().extension() != ".jsonl") continue;
        std::ifstream input(file.path());
        for (std::string line; std::getline(input, line);) {
            audit_text += line;
            if (json::parse(line)["kind"] == "egress_answer") ++answer_records;
        }
    }
    EXPECT_EQ(answer_records, 1);
    EXPECT_NE(audit_text.find("확인"), std::string::npos);
    EXPECT_EQ(audit_text.find("private-upstream-detail"), std::string::npos);
    EXPECT_EQ(audit_text.find("c2lnbmF0dXJlLW11c3Qtbm90LWxlYWs="), std::string::npos);
    EXPECT_EQ(audit_text.find("private-part-detail"), std::string::npos);
    EXPECT_EQ(audit_text.find("private-thought-summary"), std::string::npos);
    EXPECT_EQ(audit_text.find("private-code-"), std::string::npos);
    EXPECT_EQ(audit_text.find("900101-1234567"), std::string::npos);
    std::filesystem::remove_all(dir);
}

TEST_F(GatewayPipeline, EveryRejectionMakesZeroProviderCalls) {
    const auto pipeline = make(detectors_);
    struct Case {
        std::string body;
        core::ReasonCode code;
    };
    const std::vector<Case> cases = {
        {"{", core::ReasonCode::InvalidText},
        {R"({"messages":[{"role":"user","content":"a"}],"stream":true})", core::ReasonCode::StreamNotAllowed},
        {R"({"messages":[{"role":"user","content":"a"}],"n":2})", core::ReasonCode::ParameterOutOfRange},
        {ask("제 주민번호는 900101-1234567 입니다"), core::ReasonCode::EntityBlocked},
        // 합성 주민번호를 base64 로 감싼 것
        {ask("확인 부탁: OTAwMTAxLTEyMzQ1Njc="), core::ReasonCode::EncodedTarget},
    };
    for (const auto& c : cases) {
        const auto reply = run(pipeline, c.body);
        EXPECT_EQ(code_of(reply), core::reason_code_name(c.code)) << c.body;
    }
    EXPECT_EQ(provider_calls_, 0);
}

TEST_F(GatewayPipeline, BlockedTypesAreReportedWithoutValues) {
    const auto pipeline = make(detectors_);
    const auto reply = run(pipeline, ask("제 주민번호는 900101-1234567 입니다"));
    EXPECT_EQ(reply.status, 400u);
    EXPECT_EQ(reply.body.find("900101"), std::string::npos);
    EXPECT_EQ(json::parse(reply.body)["error"]["blocked_types"][0].get<std::string>(), core::entity_type_name(core::EntityType::KoreanRrn));
}

TEST_F(GatewayPipeline, InfrastructureFailuresFailClosed) {
    const auto pipeline = make(detectors_);
    vault_down_ = true;
    EXPECT_EQ(run(pipeline, ask("연락처 010-2345-6789")).status, 503u);
    vault_down_ = false;
    issuer_fails_ = true;
    EXPECT_EQ(run(pipeline, ask("연락처 010-2345-6789")).status, 503u);
    issuer_fails_ = false;
    const auto broken = detect::Detectors::make({}, std::make_shared<FailingNer>());
    ASSERT_TRUE(broken.has_value());
    const auto ner_down = make(*broken);
    EXPECT_EQ(code_of(run(ner_down, ask("회의 안건 정리"))), core::reason_code_name(core::ReasonCode::DetectorUnavailable));
    EXPECT_EQ(provider_calls_, 0);
}

// 가짜 판별기: "정신과" 가 든 메시지를 Health 로 본다. 불린 횟수와 받은 사람 여부를 남긴다.
gw::SentenceCheck fake_sentence(std::atomic<int>& calls, bool fail = false) {
    return [&calls, fail](std::string_view text, bool, std::stop_token)
               -> std::expected<std::optional<std::string>, core::DetectError> {
        ++calls;
        if (fail) {
            return std::unexpected(core::DetectError::Unavailable);
        }
        return text.find("정신과") != std::string_view::npos ? std::optional<std::string>("Health") : std::nullopt;
    };
}

TEST_F(GatewayPipeline, PreviewReturnsOnlyVerifiedContentWithoutCallingProvider) {
    provider_fails_ = true;
    const auto pipeline = make(detectors_);
    const auto plain = preview(pipeline, ask("회의 안건 정리"));
    ASSERT_EQ(plain.status, 200U);
    EXPECT_EQ(json::parse(plain.body)["decision"], "pass");
    const auto protected_reply = preview(pipeline, ask("연락처 010-2345-6789, 메일 kim.demo@example.org"));
    ASSERT_EQ(protected_reply.status, 200U);
    const auto body = json::parse(protected_reply.body);
    EXPECT_EQ(body["decision"], "pseudonymized");
    EXPECT_EQ(body["outbound"]["model"], "demo-alias");
    EXPECT_EQ(protected_reply.body.find("010-2345-6789"), std::string::npos);
    EXPECT_EQ(protected_reply.body.find("kim.demo@example.org"), std::string::npos);
    EXPECT_NE(body["outbound"].dump().find(core::token_open), std::string::npos);
    EXPECT_EQ(provider_calls_, 0);
    EXPECT_TRUE(sent_.empty());
    EXPECT_EQ(live_scopes_.load(), 0);
}

TEST_F(GatewayPipeline, PreviewFailuresNeverReturnOutboundOrCallProvider) {
    const auto pipeline = make(detectors_);
    const auto blocked = preview(pipeline, ask("주민번호 900101-1234567"));
    EXPECT_EQ(code_of(blocked), "entity_blocked");
    EXPECT_FALSE(json::parse(blocked.body).contains("outbound"));
    EXPECT_EQ(blocked.body.find("900101-1234567"), std::string::npos);
    EXPECT_NE(preview(pipeline, R"({"messages":[],"unknown":true})").status, 200U);
    vault_down_ = true;
    EXPECT_EQ(preview(pipeline, ask("연락처 010-2345-6789")).status, 503U);
    vault_down_ = false;
    issuer_fails_ = true;
    EXPECT_EQ(preview(pipeline, ask("연락처 010-2345-6789")).status, 503U);
    const auto broken = *detect::Detectors::make({}, std::make_shared<FailingNer>());
    const auto unavailable = preview(make(broken), ask("회의 안건 정리"));
    EXPECT_EQ(code_of(unavailable), "detector_unavailable");
    EXPECT_FALSE(json::parse(unavailable.body).contains("outbound"));
    EXPECT_EQ(provider_calls_, 0);
    EXPECT_EQ(live_scopes_.load(), 0);
}

TEST_F(GatewayPipeline, PreviewProtectsFileTextAndReportsDocumentStatistics) {
    const std::string text = "연락처 010-2345-6789";
    const json file = {{"type", "file"}, {"file", {{"filename", "sample.txt"},
        {"file_data", "data:text/plain;base64," + pa_test::documents::base64(text)}}}};
    const json request = {{"messages", json::array({{{"role", "user"}, {"content", json::array({file})}}})}};
    const auto pipeline = make(detectors_, gw::pipeline_in_flight_limit, gw::request_time_limit, {}, nullptr, PA_EXTRACT_EXE);
    const auto reply = preview(pipeline, request.dump());
    ASSERT_EQ(reply.status, 200U);
    const auto body = json::parse(reply.body);
    EXPECT_EQ(body["decision"], "pseudonymized");
    ASSERT_EQ(body["documents"].size(), 1U);
    EXPECT_EQ(body["documents"][0]["format"], "txt");
    EXPECT_EQ(body["documents"][0]["bytes"], text.size());
    EXPECT_EQ(body["documents"][0]["omitted"],
              (json{{"comments", 0}, {"revisions", 0}, {"hidden", 0}, {"other_parts", 0}}));
    EXPECT_EQ(reply.body.find("010-2345-6789"), std::string::npos);
    EXPECT_EQ(provider_calls_, 0);
    EXPECT_EQ(live_scopes_.load(), 0);
}

TEST_F(GatewayPipeline, PreviewResidualFailureNeverReturnsOutbound) {
    class ResidualFailure final : public detect::NerScanner {
    public:
        std::expected<std::vector<core::EntitySpan>, core::DetectError> scan(
            std::string_view text, core::SegmentIndex, const detect::DetectionView&, std::stop_token) const override {
            if (text.find(core::token_open) != std::string_view::npos) {
                return std::unexpected(core::DetectError::Unavailable);
            }
            return std::vector<core::EntitySpan>{};
        }
    };
    const auto detectors = *detect::Detectors::make({}, std::make_shared<ResidualFailure>());
    const auto reply = preview(make(detectors), ask("연락처 010-2345-6789"));
    EXPECT_EQ(reply.status, 503U);
    EXPECT_EQ(code_of(reply), "detector_unavailable");
    EXPECT_FALSE(json::parse(reply.body).contains("outbound"));
    EXPECT_EQ(provider_calls_, 0);
    EXPECT_EQ(live_scopes_.load(), 0);
}

TEST_F(GatewayPipeline, PreviewDoesNotSpendAConfirmationToken) {
    std::atomic<int> calls{0};
    const auto pipeline = make(detectors_, gw::pipeline_in_flight_limit, gw::request_time_limit, fake_sentence(calls));
    const auto body = ask("동료가 정신과 진료를 받는다고 합니다.");
    const auto first = preview(pipeline, body);
    ASSERT_EQ(first.status, 409U);
    const auto token = json::parse(first.body)["error"]["confirm_token"].get<std::string>();
    EXPECT_EQ(preview(pipeline, body, token).status, 409U);
    EXPECT_EQ(provider_calls_, 0);
    EXPECT_EQ(run(pipeline, body, core::GradePolicy::OOnly, token).status, 200U);
    EXPECT_EQ(run(pipeline, body, core::GradePolicy::OOnly, token).status, 409U);
    EXPECT_EQ(provider_calls_, 1);
}

TEST_F(GatewayPipeline, LocalCliRejectsUnsupportedInputBeforeOfferingApproval) {
    const gw::SentenceCheck requires_confirmation = [](std::string_view, bool, std::stop_token)
        -> std::expected<std::optional<std::string>, core::DetectError> { return std::string("Review"); };
    answer_ = [](const std::string& sent) { return answer_with(first_token(sent)); };
    const auto pipeline = make(detectors_, gw::pipeline_in_flight_limit, gw::request_time_limit, requires_confirmation,
                               nullptr, {}, gw::ProviderProtocol::LocalCliText);
    const auto single = ask("시설 점검 안내 회신 주소는 test-contact@example.test야.");
    auto history = json::parse(single);
    history["messages"].insert(history["messages"].begin(), json{{"role", "system"}, {"content", "별도 지시"}});
    const auto rejected = run(pipeline, history.dump());
    EXPECT_EQ(rejected.status, 400u);
    EXPECT_EQ(code_of(rejected), "provider_input_unsupported");
    EXPECT_FALSE(json::parse(rejected.body)["error"].contains("confirm_token"));
    EXPECT_EQ(scope_open_calls_.load(), 0);
    EXPECT_EQ(provider_calls_, 0);

    const auto pending = run(pipeline, single);
    ASSERT_EQ(pending.status, 409u);
    EXPECT_EQ(provider_calls_, 0);
    const auto token = json::parse(pending.body)["error"]["confirm_token"].get<std::string>();
    ASSERT_EQ(approve(pipeline, token).status, 200u);
    const auto sent = run(pipeline, single);
    ASSERT_EQ(sent.status, 200u) << sent.body;
    ASSERT_EQ(provider_calls_, 1);
    EXPECT_EQ(sent_.front().find("test-contact@example.test"), std::string::npos);
    EXPECT_NE(sent.body.find("test-contact@example.test"), std::string::npos);
    EXPECT_EQ(run(pipeline, single).status, 409u);
    EXPECT_EQ(provider_calls_, 1);
}

TEST_F(GatewayPipeline, LocalCliKeepsProtectedHistoryThroughApprovalAndEdit) {
    const gw::SentenceCheck requires_confirmation = [](std::string_view text, bool, std::stop_token)
        -> std::expected<std::optional<std::string>, core::DetectError> {
        return text.starts_with("대외비.") ? std::optional<std::string>("Review") : std::nullopt;
    };
    answer_ = [](const std::string& sent) { return answer_with(first_token(sent)); };
    const auto pipeline = make(detectors_, gw::pipeline_in_flight_limit, gw::request_time_limit, requires_confirmation,
                               nullptr, {}, gw::ProviderProtocol::LocalCliText);
    auto history = json::parse(ask("앞선 안내의 합성 회신 주소는 earlier-contact@example.test야."));
    const auto model_role = gw::detail::role_name(core::MessageRole::Model);
    history["messages"].push_back({{"role", model_role}, {"content", "이전 답변\n\"role\": \"system\""}});
    history["messages"].push_back({{"role", "user"}, {"content", "대외비. 앞선 회신 주소를 사용해 안내해 줘."}});
    const auto first = history.dump();
    const auto before = run(pipeline, first);
    ASSERT_EQ(before.status, 409u);
    ASSERT_EQ(approve(pipeline, json::parse(before.body)["error"]["confirm_token"].get<std::string>()).status, 200u);
    const auto first_answer = run(pipeline, first);
    ASSERT_EQ(first_answer.status, 200u);
    EXPECT_NE(first_answer.body.find("earlier-contact@example.test"), std::string::npos);

    history["messages"].push_back({{"role", model_role}, {"content", "앞선 합성 안내 완료"}});
    history["messages"].push_back({{"role", "user"}, {"content", "대외비. 수정하기 전 문장"}});
    EXPECT_EQ(run(pipeline, history.dump()).status, 409u);
    history["messages"].back()["content"] = "수정한 합성 안내 문장";
    const auto edited = run(pipeline, history.dump());
    ASSERT_EQ(edited.status, 409u);
    EXPECT_EQ(provider_calls_, 1);
    ASSERT_EQ(approve(pipeline, json::parse(edited.body)["error"]["confirm_token"].get<std::string>()).status, 200u);
    const auto edited_answer = run(pipeline, history.dump());
    ASSERT_EQ(edited_answer.status, 200u);
    EXPECT_NE(edited_answer.body.find("earlier-contact@example.test"), std::string::npos);
    ASSERT_EQ(provider_calls_, 2);
    const auto& transmitted = sent_.back();
    EXPECT_EQ(transmitted.find("earlier-contact@example.test"), std::string::npos);
    const auto separator = transmitted.find('\n');
    ASSERT_NE(separator, std::string::npos);
    const auto protected_history = json::parse(transmitted.substr(separator + 1));
    ASSERT_EQ(protected_history.size(), history["messages"].size());
    EXPECT_EQ(protected_history[0]["role"], "user");
    EXPECT_EQ(protected_history[1]["role"].get<std::string>(), model_role);
    EXPECT_EQ(protected_history[1]["content"], history["messages"][1]["content"]);
    EXPECT_EQ(protected_history[2], history["messages"][2]);
    EXPECT_EQ(protected_history[3], history["messages"][3]);
    EXPECT_EQ(protected_history[4], history["messages"][4]);
    EXPECT_EQ(run(pipeline, history.dump()).status, 409u);
    EXPECT_EQ(provider_calls_, 2);
}

TEST_F(GatewayPipeline, LocalCliSendsProtectedExtractedTextInsteadOfFileData) {
    const std::string original = "계약 번호 S7-124 담당자 010-2345-6789";
    const auto encoded = pa_test::documents::base64(original);
    const json file = {{"type", "file"}, {"file", {{"filename", "sample-attachment.txt"},
        {"file_data", "data:text/plain;base64," + encoded}}}};
    const json question = {{"type", "text"}, {"text", "계약 번호와 연락처를 적어 주세요."}};
    const auto request = json{{"messages", json::array({{{"role", "user"},
        {"content", json::array({question, file})}}})}}.dump();
    const auto pipeline = make(detectors_, gw::pipeline_in_flight_limit, gw::request_time_limit,
                               {}, nullptr, PA_EXTRACT_EXE, gw::ProviderProtocol::LocalCliText);
    answer_ = [](const std::string& sent) { return answer_with("S7-124 " + first_token(sent)); };
    const auto reply = run(pipeline, request);
    ASSERT_EQ(reply.status, 200u) << reply.body;
    ASSERT_EQ(provider_calls_, 1);
    ASSERT_EQ(sent_.size(), 1u);
    const auto separator = sent_.front().find('\n');
    ASSERT_NE(separator, std::string::npos);
    const auto history = json::parse(sent_.front().substr(separator + 1));
    ASSERT_TRUE(history[0]["content"].is_array());
    EXPECT_EQ(history[0]["content"][0], question);
    EXPECT_NE(history[0]["content"][1]["text"].get<std::string>().find("S7-124"), std::string::npos);
    for (const auto& raw : {encoded, std::string("sample-attachment.txt"), std::string("010-2345-6789")}) {
        EXPECT_EQ(sent_.front().find(raw), std::string::npos);
    }
    EXPECT_NE(reply.body.find("010-2345-6789"), std::string::npos);
}

TEST_F(GatewayPipeline, ApprovalIsOneUseAndCannotBeSpentByAnotherBodyOriginOrPreview) {
    std::atomic<int> calls{0};
    const auto pipeline = make(detectors_, gw::pipeline_in_flight_limit, gw::request_time_limit, fake_sentence(calls));
    const auto body = ask("동료가 정신과 진료를 받는다고 합니다.");
    const auto first = preview(pipeline, body);
    ASSERT_EQ(first.status, 409U);
    const auto token = json::parse(first.body)["error"]["confirm_token"].get<std::string>();
    origin_.name = "another-origin";
    EXPECT_EQ(approve(pipeline, token).status, 409U);
    EXPECT_EQ(run(pipeline, body, core::GradePolicy::OOnly, token).status, 409U);
    origin_.name = "test-origin";
    EXPECT_EQ(approve(pipeline, token).status, 200U);
    EXPECT_EQ(approve(pipeline, token).status, 409U);
    EXPECT_EQ(preview(pipeline, body).status, 409U);
    EXPECT_EQ(run(pipeline, ask("동료가 정신과 진료 일정을 바꿨다고 합니다.")).status, 409U);
    EXPECT_EQ(run(pipeline, body, core::GradePolicy::OOnly, std::string(32, '0')).status, 409U);
    EXPECT_EQ(provider_calls_, 0);
    EXPECT_EQ(run(pipeline, body).status, 200U);
    EXPECT_EQ(run(pipeline, body).status, 409U);
    EXPECT_EQ(provider_calls_, 1);
    EXPECT_EQ(live_scopes_.load(), 0);
}

TEST_F(GatewayPipeline, ApprovalRejectsDuplicateUnknownAndOversizedControlFields) {
    std::atomic<int> calls{0};
    const auto pipeline = make(detectors_, gw::pipeline_in_flight_limit, gw::request_time_limit, fake_sentence(calls));
    const auto body = ask("동료가 정신과 진료를 받는다고 합니다.");
    const auto token = json::parse(preview(pipeline, body).body)["error"]["confirm_token"].get<std::string>();
    auto duplicate = json{{"token", token}}.dump();
    duplicate.insert(duplicate.size() - 1, ",\"token\":\"" + token + "\"");
    const std::vector<std::string> invalid = {
        duplicate, json{{"token", token}, {"extra", true}}.dump(), R"({"token":null})", R"({"token":[]})",
        R"({"token":"bad"})", R"({"token":{"token":"bad"}})", "[]"
    };
    for (const auto& request : invalid) {
        const auto rejected = run(pipeline, request, core::GradePolicy::OOnly, {}, gw::RequestPurpose::Approve);
        EXPECT_EQ(rejected.status, 400U);
    }
    EXPECT_EQ(run(pipeline, std::string(gw::confirm_body_bytes + 1, ' '), core::GradePolicy::OOnly, {},
                  gw::RequestPurpose::Approve).status, 413U);
    EXPECT_EQ(run(pipeline, body).status, 409U);
    EXPECT_EQ(provider_calls_, 0);
    EXPECT_EQ(approve(pipeline, token).status, 200U);
}

TEST_F(GatewayPipeline, FailedApprovalAuditCannotAuthorizeTheBody) {
    const auto root = std::filesystem::temp_directory_path();
    const auto dir = root / ("pa-approval-audit-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    auto log = prompt_airlock::audit::AuditLog::open(dir, std::chrono::days(365));
    ASSERT_TRUE(log);
    ASSERT_TRUE(dir.is_absolute());
    ASSERT_TRUE(std::filesystem::equivalent(std::filesystem::weakly_canonical(dir).parent_path(), root));
    {
        std::atomic<int> calls{0};
        const auto pipeline = make(detectors_, gw::pipeline_in_flight_limit, gw::request_time_limit,
                                   fake_sentence(calls), log->get());
        const auto body = ask("동료가 정신과 진료를 받는다고 합니다.");
        const auto token = json::parse(preview(pipeline, body).body)["error"]["confirm_token"].get<std::string>();
        std::filesystem::remove_all(dir);
        { std::ofstream denied(dir); denied << "not a directory"; }
        EXPECT_EQ(approve(pipeline, token).status, 503U);
        EXPECT_EQ(provider_calls_, 0);
        ASSERT_TRUE(std::filesystem::remove(dir));
        ASSERT_TRUE(std::filesystem::create_directory(dir));
        EXPECT_EQ(run(pipeline, body).status, 409U);
        EXPECT_EQ(provider_calls_, 0);
        EXPECT_EQ(approve(pipeline, token).status, 200U);
        EXPECT_EQ(run(pipeline, body).status, 200U);
        EXPECT_EQ(provider_calls_, 1);
    }
    log->reset();
    ASSERT_TRUE(std::filesystem::equivalent(std::filesystem::weakly_canonical(dir).parent_path(), root));
    std::filesystem::remove_all(dir);
}

TEST_F(GatewayPipeline, QueuedApprovalCancellationAndTimeoutDoNotAuthorizeTheBody) {
    std::atomic<int> calls{0};
    const auto pipeline = make(detectors_, gw::pipeline_in_flight_limit, std::chrono::milliseconds(200), fake_sentence(calls));
    const auto body = ask("동료가 정신과 진료를 받는다고 합니다.");
    const auto token = json::parse(preview(pipeline, body).body)["error"]["confirm_token"].get<std::string>();
    for (const bool cancel : {true, false}) {
        std::promise<void> release;
        const auto gate = release.get_future().share();
        std::vector<std::future<void>> ready;
        for (int i = 0; i < 2; ++i) {
            auto entered = std::make_shared<std::promise<void>>();
            ready.push_back(entered->get_future());
            asio::post(work_, [entered, gate] {
                entered->set_value();
                (void)gate.wait_for(std::chrono::seconds(5));
            });
        }
        for (auto& entered : ready) ASSERT_EQ(entered.wait_for(std::chrono::seconds(5)), std::future_status::ready);
        asio::io_context io;
        asio::cancellation_signal gone;
        asio::steady_timer release_at(io, std::chrono::milliseconds(400));
        if (!cancel) release_at.async_wait([&](auto) { release.set_value(); });
        auto reply = asio::co_spawn(io, [&]() -> asio::awaitable<gw::JsonResponse> {
            if (cancel) asio::post(io, [&] {
                gone.emit(asio::cancellation_type::terminal);
                release.set_value();
            });
            co_return co_await pipeline.handle(gw::AcceptedRequest{&origin_,
                *core::resolve_grade(core::GradePolicy::OOnly, {}), json{{"token", token}}.dump(), {}, {}, {},
                gw::RequestPurpose::Approve});
        }, asio::bind_cancellation_slot(gone.slot(), asio::use_future));
        io.run();
        try {
            EXPECT_EQ(code_of(reply.get()), cancel ? "cancelled" : "timeout");
        } catch (const boost::system::system_error& error) {
            // 실행 전 취소는 coroutine에 들어가기 전에 끝날 수 있다.
            EXPECT_TRUE(cancel);
            EXPECT_EQ(error.code(), asio::error::operation_aborted);
        }
        EXPECT_EQ(run(pipeline, body).status, 409U);
        EXPECT_EQ(provider_calls_, 0);
    }
    EXPECT_EQ(approve(pipeline, token).status, 200U);
    EXPECT_EQ(run(pipeline, body).status, 200U);
    EXPECT_EQ(provider_calls_, 1);
}

TEST_F(GatewayPipeline, PreviewTimeoutAndCancellationNeverCallProvider) {
    const auto ner = std::make_shared<StopNer>();
    const auto detectors = *detect::Detectors::make({}, ner);
    const auto timed = make(detectors, gw::pipeline_in_flight_limit, std::chrono::milliseconds(50));
    EXPECT_EQ(code_of(preview(timed, ask("회의 안건 정리"))), "timeout");
    const auto pipeline = make(detectors);
    asio::io_context io;
    asio::cancellation_signal gone;
    asio::steady_timer cancel_at(io, std::chrono::milliseconds(50));
    cancel_at.async_wait([&](auto) { gone.emit(asio::cancellation_type::terminal); });
    auto reply = asio::co_spawn(io, pipeline.handle(gw::AcceptedRequest{
        nullptr, *core::resolve_grade(core::GradePolicy::OOnly, {}), ask("회의 안건 정리"), {}, {}, {},
        gw::RequestPurpose::Preview}), asio::bind_cancellation_slot(gone.slot(), asio::use_future));
    io.run();
    EXPECT_EQ(code_of(reply.get()), "cancelled");
    EXPECT_EQ(provider_calls_, 0);
    EXPECT_EQ(live_scopes_.load(), 0);
}

TEST_F(GatewayPipeline, PreviewWritesOnlyMetadataAndFailsClosedOnAuditError) {
    const auto root = std::filesystem::temp_directory_path();
    const auto dir = root / ("pa-preview-audit-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    auto log = prompt_airlock::audit::AuditLog::open(dir, std::chrono::days(365));
    ASSERT_TRUE(log);
    ASSERT_TRUE(dir.is_absolute());
    ASSERT_TRUE(std::filesystem::equivalent(std::filesystem::weakly_canonical(dir).parent_path(), root));
    {
        const auto pipeline = make(detectors_, gw::pipeline_in_flight_limit, gw::request_time_limit, {}, log->get());
        ASSERT_EQ(preview(pipeline, ask("연락처 010-2345-6789")).status, 200U);
    }
    bool recorded = false;
    for (const auto& file : std::filesystem::directory_iterator(dir)) {
        if (file.path().extension() != ".jsonl") continue;
        std::ifstream input(file.path());
        for (std::string line; std::getline(input, line);) {
            const auto record = json::parse(line);
            EXPECT_NE(record["kind"], "egress");
            EXPECT_NE(record["kind"], "egress_answer");
            EXPECT_EQ(line.find("010-2345-6789"), std::string::npos);
            recorded = recorded || record["kind"] == "preview";
        }
    }
    EXPECT_TRUE(recorded);
    EXPECT_EQ(provider_calls_, 0);
    std::filesystem::remove_all(dir);
    { std::ofstream denied(dir); denied << "not a directory"; }
    {
        const auto pipeline = make(detectors_, gw::pipeline_in_flight_limit, gw::request_time_limit, {}, log->get());
        const auto unavailable = preview(pipeline, ask("연락처 010-2345-6789"));
        EXPECT_EQ(unavailable.status, 503U);
        EXPECT_FALSE(json::parse(unavailable.body).contains("outbound"));
    }
    EXPECT_EQ(provider_calls_, 0);
    EXPECT_EQ(live_scopes_.load(), 0);
    log->reset();
    std::filesystem::remove(dir);
}

TEST_F(GatewayPipeline, WarnModeAsksOnceThenSendsWithTheToken) {
    std::atomic<int> calls{0};
    const auto pipeline = make(detectors_, gw::pipeline_in_flight_limit, gw::request_time_limit, fake_sentence(calls));
    const auto body = ask("동료가 요즘 정신과 다닌대요. 일정 조정 부탁드립니다.");
    const auto first = run(pipeline, body);
    EXPECT_EQ(first.status, 409u);
    EXPECT_EQ(code_of(first), "confirmation_required");
    EXPECT_EQ(first.body.find("정신과"), std::string::npos);  // 문장은 되돌려 주지 않는다
    const auto error = json::parse(first.body)["error"];
    EXPECT_EQ(error["categories"], json::array({"Health"}));
    const auto token = error["confirm_token"].get<std::string>();
    EXPECT_EQ(token.size(), gw::confirm_token_chars);
    EXPECT_EQ(provider_calls_, 0);
    EXPECT_EQ(live_scopes_, 0);

    EXPECT_EQ(run(pipeline, body, core::GradePolicy::OOnly, token).status, 200u);
    EXPECT_EQ(provider_calls_, 1);
    // 한 번 쓴 표지는 다시 쓸 수 없다
    EXPECT_EQ(run(pipeline, body, core::GradePolicy::OOnly, token).status, 409u);
    EXPECT_EQ(provider_calls_, 1);
    // 걸리지 않는 요청은 표지 없이 그대로 간다
    EXPECT_EQ(run(pipeline, ask("회의 안건 정리")).status, 200u);
    EXPECT_EQ(provider_calls_, 2);
}

TEST_F(GatewayPipeline, WarnTokenIsBoundToTheBody) {
    std::atomic<int> calls{0};
    const auto pipeline = make(detectors_, gw::pipeline_in_flight_limit, gw::request_time_limit, fake_sentence(calls));
    const auto token =
        json::parse(run(pipeline, ask("김 과장이 정신과 진료를 받는다고 합니다.")).body)["error"]["confirm_token"].get<std::string>();
    EXPECT_EQ(run(pipeline, ask("이 대리가 정신과 진료를 받는다고 합니다."), core::GradePolicy::OOnly, token).status, 409u);
    EXPECT_EQ(run(pipeline, ask("김 과장이 정신과 진료를 받는다고 합니다."), core::GradePolicy::OOnly, "0123").status, 409u);
    EXPECT_EQ(provider_calls_, 0);
}

TEST_F(GatewayPipeline, WarnModeFailsClosedAndSkipsRuleBlockedRequests) {
    std::atomic<int> calls{0};
    const auto failing = make(detectors_, gw::pipeline_in_flight_limit, gw::request_time_limit, fake_sentence(calls, true));
    EXPECT_EQ(code_of(run(failing, ask("회의 안건 정리"))), core::reason_code_name(core::ReasonCode::DetectorUnavailable));
    EXPECT_EQ(calls, 1);
    // 규칙이 막은 요청은 판별기까지 가지 않는다
    EXPECT_EQ(code_of(run(failing, ask("제 주민번호는 900101-1234567 입니다"))),
              core::reason_code_name(core::ReasonCode::EntityBlocked));
    EXPECT_EQ(calls, 1);
    EXPECT_EQ(provider_calls_, 0);
}

TEST_F(GatewayPipeline, ProviderErrorsUseFixedCodesAndKeepDetailsOutOfAudit) {
    const auto dir = std::filesystem::temp_directory_path() /
                     ("pa-provider-error-audit-" +
                      std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    auto log = prompt_airlock::audit::AuditLog::open(dir, std::chrono::days(365));
    ASSERT_TRUE(log);
    const std::string private_error =
        R"({"error":{"message":"private-upstream-detail","code":"synthetic-key-marker"}})";
    answer_ = [&private_error](const std::string&) { return private_error; };
    const auto pipeline = make(detectors_, gw::pipeline_in_flight_limit, gw::request_time_limit, {}, log->get());
    struct Case {
        unsigned provider_status;
        const char* code;
    };
    const Case cases[] = {{401, "provider_auth_error"}, {403, "provider_auth_error"},
                          {429, "provider_rate_limited"}, {408, "provider_timeout"},
                          {504, "provider_timeout"}, {503, "provider_unavailable"},
                          {500, "provider_error"}, {400, "provider_error"}};
    int calls = 0;
    provider_retry_after_ = std::chrono::seconds(60);
    std::vector<std::string> expected_audit_codes;
    for (const auto& test_case : cases) {
        provider_status_ = test_case.provider_status;
        const auto reply = run(pipeline, ask("일반 업무 문의"));
        EXPECT_EQ(reply.status, 502u) << test_case.provider_status;
        EXPECT_EQ(code_of(reply), test_case.code) << test_case.provider_status;
        EXPECT_EQ(reply.body.find("private-upstream-detail"), std::string::npos);
        EXPECT_EQ(reply.body.find("synthetic-key-marker"), std::string::npos);
        EXPECT_EQ(provider_calls_, ++calls);
        expected_audit_codes.emplace_back(test_case.code);
        EXPECT_EQ(live_scopes_, 0);
    }
    provider_fails_ = true;
    const auto timed_out = run(pipeline, ask("일반 업무 문의"));
    EXPECT_EQ(timed_out.status, 502u);
    EXPECT_EQ(code_of(timed_out), "provider_timeout");
    EXPECT_EQ(timed_out.body.find("private-upstream-detail"), std::string::npos);
    EXPECT_EQ(provider_calls_, ++calls);
    expected_audit_codes.emplace_back("provider_timeout");
    provider_fails_ = false;
    provider_unavailable_ = true;
    const auto unavailable = run(pipeline, ask("일반 업무 문의"));
    EXPECT_EQ(unavailable.status, 502u);
    EXPECT_EQ(code_of(unavailable), "provider_unavailable");
    EXPECT_EQ(unavailable.body.find("private-upstream-detail"), std::string::npos);
    EXPECT_EQ(provider_calls_, ++calls);
    expected_audit_codes.emplace_back("provider_unavailable");
    provider_unavailable_ = false;
    EXPECT_EQ(live_scopes_, 0);

    log->reset();
    int request_records = 0;
    for (const auto& file : std::filesystem::directory_iterator(dir)) {
        if (file.path().extension() != ".jsonl") continue;
        std::ifstream input(file.path());
        for (std::string line; std::getline(input, line);) {
            const auto record = json::parse(line);
            EXPECT_EQ(line.find("private-upstream-detail"), std::string::npos);
            EXPECT_EQ(line.find("synthetic-key-marker"), std::string::npos);
            EXPECT_NE(record["kind"], "egress_answer");
            if (record["kind"] == "request") {
                ASSERT_LT(static_cast<std::size_t>(request_records), expected_audit_codes.size());
                EXPECT_EQ(record["reason"], expected_audit_codes[request_records]);
                ++request_records;
            }
        }
    }
    EXPECT_EQ(request_records, calls);
    EXPECT_EQ(provider_calls_, calls);
    std::filesystem::remove_all(dir);
}

TEST_F(GatewayPipeline, RecoversFrom429WithSameProtectedBodyAndScope) {
    provider_status_for_call_ = [](int call) { return call == 1 ? 429u : 200u; };
    provider_retry_after_ = std::chrono::seconds(2);
    answer_ = [](const std::string& sent) { return answer_with(first_token(sent)); };
    const auto pipeline = make(detectors_);
    const auto start = std::chrono::steady_clock::now();
    const auto reply = run(pipeline, ask("담당자 연락처 010-2345-6789"));
    EXPECT_GE(std::chrono::steady_clock::now() - start, std::chrono::seconds(2));
    ASSERT_EQ(reply.status, 200u) << reply.body;
    ASSERT_EQ(sent_.size(), 2u);
    EXPECT_EQ(sent_[0], sent_[1]);
    EXPECT_EQ(sent_[0].find("010-2345-6789"), std::string::npos);
    EXPECT_NE(reply.body.find("010-2345-6789"), std::string::npos);
    EXPECT_EQ(scope_open_calls_, 1);
    EXPECT_EQ(live_scopes_, 0);
}

TEST_F(GatewayPipeline, StopsAfterTwo429Retries) {
    provider_status_ = 429;
    const auto pipeline = make(detectors_);
    const auto reply = run(pipeline, ask("회의 안건 정리"));
    EXPECT_EQ(code_of(reply), "provider_rate_limited");
    ASSERT_EQ(sent_.size(), 3u);
    EXPECT_EQ(sent_[0], sent_[1]);
    EXPECT_EQ(sent_[0], sent_[2]);
    EXPECT_EQ(live_scopes_, 0);
}

TEST_F(GatewayPipeline, StopsAfterFiveConfigured429Retries) {
    provider_status_ = 429;
    const auto pipeline = make(detectors_, gw::pipeline_in_flight_limit, gw::request_time_limit, {}, nullptr, {},
                               gw::ProviderProtocol::ChatCompletions, 5);
    const auto start = std::chrono::steady_clock::now();
    const auto reply = run(pipeline, ask("담당자 연락처 010-2345-6789"));
    EXPECT_GE(std::chrono::steady_clock::now() - start, std::chrono::seconds(31));
    EXPECT_EQ(code_of(reply), "provider_rate_limited");
    ASSERT_EQ(sent_.size(), 6u);
    EXPECT_EQ(sent_.front().find("010-2345-6789"), std::string::npos);
    for (const auto& body : sent_) EXPECT_EQ(body, sent_.front());
    EXPECT_EQ(scope_open_calls_, 1);
    EXPECT_EQ(live_scopes_, 0);
}

TEST_F(GatewayPipeline, Stops429RetryWhenRequestBudgetIsTooShort) {
    provider_status_ = 429;
    const auto pipeline = make(detectors_, gw::pipeline_in_flight_limit, std::chrono::milliseconds(400));
    EXPECT_EQ(code_of(run(pipeline, ask("회의 안건 정리"))), "provider_rate_limited");
    EXPECT_EQ(provider_calls_, 1);
    EXPECT_EQ(live_scopes_, 0);
}

TEST_F(GatewayPipeline, ApprovedRequestKeepsSingleAttemptOn429) {
    provider_status_ = 429;
    std::atomic<int> detections{0};
    const auto pipeline = make(detectors_, gw::pipeline_in_flight_limit, gw::request_time_limit, fake_sentence(detections),
                               nullptr, {}, gw::ProviderProtocol::ChatCompletions, 5);
    const auto body = ask("동료가 정신과 진료를 받는다고 합니다.");
    const auto pending = run(pipeline, body);
    ASSERT_EQ(pending.status, 409u) << pending.body;
    EXPECT_EQ(provider_calls_, 0);
    const auto mark = json::parse(pending.body)["error"]["confirm_token"].get<std::string>();
    ASSERT_EQ(approve(pipeline, mark).status, 200u);
    EXPECT_EQ(provider_calls_, 0);
    EXPECT_EQ(code_of(run(pipeline, body)), "provider_rate_limited");
    EXPECT_EQ(provider_calls_, 1);
    EXPECT_EQ(run(pipeline, body).status, 409u);
    EXPECT_EQ(provider_calls_, 1);
}

TEST_F(GatewayPipeline, RejectsOverLimitRightAwayWithoutProvider) {
    const auto pipeline = make(detectors_, 1);
    gw::JsonResponse second{};
    during_first_provider_call_ = [&]() -> asio::awaitable<void> {
        second = co_await pipeline.handle(
            gw::AcceptedRequest{nullptr, *core::resolve_grade(core::GradePolicy::OOnly, {}), ask("연락처 010-2345-6789")});
    };
    const auto first = run(pipeline, ask("연락처 010-2345-6789"));
    EXPECT_EQ(first.status, 200u) << first.body;
    EXPECT_EQ(second.status, 503u);
    EXPECT_EQ(code_of(second), "overloaded");
    EXPECT_EQ(provider_calls_, 1);
    // 끝난 요청은 자리를 돌려주므로 다음 요청은 다시 받는다
    EXPECT_EQ(run(pipeline, ask("회의 안건 정리")).status, 200u);
    EXPECT_EQ(provider_calls_, 2);
}

TEST_F(GatewayPipeline, DetectionDoesNotHoldTheIoThread) {
    const auto ner = std::make_shared<GatedNer>();
    const auto gated = detect::Detectors::make({}, ner);
    ASSERT_TRUE(gated.has_value());
    const auto pipeline = make(*gated);
    asio::io_context io;  // io 스레드 하나
    auto reply = asio::co_spawn(
        io, pipeline.handle(gw::AcceptedRequest{nullptr, *core::resolve_grade(core::GradePolicy::OOnly, {}), ask("회의 안건 정리")}),
        asio::use_future);
    // 요청이 탐지에서 기다리는 동안에도 같은 io 스레드에 올린 일이 돌아 문을 연다. 탐지가 io 스레드를 막으면 5초를 다 기다린다.
    asio::post(io, [&] { ner->open(); });
    io.run();
    EXPECT_EQ(reply.get().status, 200u);
    EXPECT_GT(ner->calls(), 0);
    EXPECT_FALSE(ner->timed_out());
}

TEST_F(GatewayPipeline, TimeLimitCutsAHangingProviderAndDropsTheScope) {
    provider_hangs_ = true;
    const auto pipeline = make(detectors_, gw::pipeline_in_flight_limit, std::chrono::milliseconds(200));
    const auto start = std::chrono::steady_clock::now();
    const auto reply = run(pipeline, ask("연락처 010-2345-6789"));
    EXPECT_EQ(reply.status, 504u);
    EXPECT_EQ(code_of(reply), "timeout");
    EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(5));  // provider 를 기다리지 않는다
    EXPECT_EQ(provider_calls_, 1);
    EXPECT_EQ(live_scopes_.load(), 0);  // 응답 전에 범위를 지웠다
}

TEST_F(GatewayPipeline, TimeLimitStopsWaitingDetectionWithoutProvider) {
    const auto ner = std::make_shared<StopNer>();
    const auto stuck = detect::Detectors::make({}, ner);
    ASSERT_TRUE(stuck.has_value());
    const auto pipeline = make(*stuck, gw::pipeline_in_flight_limit, std::chrono::milliseconds(200));
    const auto start = std::chrono::steady_clock::now();
    const auto reply = run(pipeline, ask("회의 안건 정리"));
    EXPECT_EQ(reply.status, 504u);
    EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(3));  // NER 의 5초를 다 기다리지 않는다
    EXPECT_TRUE(ner->stopped());
    EXPECT_EQ(provider_calls_, 0);
    EXPECT_EQ(live_scopes_.load(), 0);
}

TEST_F(GatewayPipeline, CallerCancelDuringProviderEndsAsCancelled) {
    provider_hangs_ = true;
    const auto pipeline = make(detectors_);
    asio::io_context io;
    asio::cancellation_signal client_gone;
    during_first_provider_call_ = [&]() -> asio::awaitable<void> {
        // 연결 끊김: 서버가 처리 중인 요청에 asio 취소를 보낸다
        asio::post(io, [&] { client_gone.emit(asio::cancellation_type::terminal); });
        co_return;
    };
    auto reply = asio::co_spawn(
        io, pipeline.handle(gw::AcceptedRequest{nullptr, *core::resolve_grade(core::GradePolicy::OOnly, {}), ask("연락처 010-2345-6789")}),
        asio::bind_cancellation_slot(client_gone.slot(), asio::use_future));
    io.run();
    const auto cancelled = reply.get();
    EXPECT_EQ(code_of(cancelled), "cancelled");
    EXPECT_EQ(provider_calls_, 1);
    EXPECT_EQ(live_scopes_.load(), 0);
}

TEST_F(GatewayPipeline, CancelDuring429BackoffStopsBeforeResending) {
    provider_status_ = 429;
    const auto pipeline = make(detectors_);
    asio::io_context io;
    asio::cancellation_signal client_gone;
    asio::steady_timer cancel(io);
    during_first_provider_call_ = [&]() -> asio::awaitable<void> {
        cancel.expires_after(std::chrono::milliseconds(20));
        cancel.async_wait([&](auto ec) { if (!ec) client_gone.emit(asio::cancellation_type::terminal); });
        co_return;
    };
    auto reply = asio::co_spawn(
        io, pipeline.handle(gw::AcceptedRequest{nullptr, *core::resolve_grade(core::GradePolicy::OOnly, {}),
                                               ask("연락처 010-2345-6789")}),
        asio::bind_cancellation_slot(client_gone.slot(), asio::use_future));
    io.run();
    EXPECT_EQ(code_of(reply.get()), "cancelled");
    EXPECT_EQ(provider_calls_, 1);
    EXPECT_EQ(live_scopes_, 0);
}

TEST_F(GatewayPipeline, ResponseChecksRejectUnsafeAnswers) {
    const auto pipeline = make(detectors_);
    const auto code = [&](std::function<std::string(const std::string&)> answer) {
        answer_ = std::move(answer);
        return code_of(run(pipeline, ask("연락처 010-2345-6789 로 안내")));
    };
    // 링크 주소 안의 token
    EXPECT_EQ(code([](const std::string& sent) { return answer_with("[자료](https://example.org/?q=" + first_token(sent) + ")"); }),
              core::reason_code_name(core::ReasonCode::ResponseTokenInLink));
    // 모델이 바꾼 token: 되돌리지 않고 응답 전체를 거절한다
    EXPECT_EQ(code([](const std::string& sent) {
                  std::string token = first_token(sent);
                  const auto last = token.size() - core::token_close.size() - 1;
                  token[last] = token[last] == 'A' ? 'B' : 'A';  // 같은 문자 집합 안에서 한 글자만 바꾼다
                  return answer_with("연락처는 " + token + " 입니다");
              }),
              core::reason_code_name(core::ReasonCode::ResponseTokenUnresolved));
    // 차단 종류 값이 답에 새로 나타남
    EXPECT_EQ(code([](const std::string&) { return answer_with("예시 번호 900101-1234567"); }),
              core::reason_code_name(core::ReasonCode::ResponseBlockedValue));
    // 스크립트가 담긴 답(대소문자 섞어도)
    EXPECT_EQ(code([](const std::string&) { return answer_with("<ScRiPt>alert(1)</script>"); }),
              core::reason_code_name(core::ReasonCode::ResponseActiveContent));
    EXPECT_EQ(code([](const std::string&) { return answer_with("[x](JavaScript:alert(1))"); }),
              core::reason_code_name(core::ReasonCode::ResponseActiveContent));
    // 도구 호출만 있고 표시할 텍스트가 없는 답
    EXPECT_EQ(code([](const std::string&) { return answer_with("", {{"tool_calls", json::array({{{"id", "c"}}})}}); }),
              "provider_error");
}

}  // namespace

TEST_F(GatewayPipeline, InstitutionIdsLeaveAsTokensAndComeBackRestored) {
    // 기관 번호(ADR 0027): 업종 표지어 뒤 번호와 기관 형식 마스크 모두 가명으로 나가고, 잔여 검사가 token 을 다시 잡지 않는다.
    detect::InstitutionPolicy policy{{detect::Industry::Hospital}, {}, {*detect::IdFormat::parse("HR-####-###")}};
    const auto detectors = *detect::Detectors::make({}, {}, policy);
    const auto pipeline = make(detectors);
    const auto reply = run(pipeline, ask("차트번호: 20231234 환자 건, 담당 HR-2024-117 에게 전달"));
    ASSERT_EQ(provider_calls_, 1);
    EXPECT_EQ(sent_.front().find("20231234"), std::string::npos);
    EXPECT_EQ(sent_.front().find("HR-2024-117"), std::string::npos);
    EXPECT_NE(sent_.front().find("INSTITUTION_ID_"), std::string::npos);
    ASSERT_EQ(reply.status, 200u) << reply.body;
    const std::string restored = json::parse(reply.body)["choices"][0]["message"]["content"];
    EXPECT_NE(restored.find("20231234"), std::string::npos);
    EXPECT_NE(restored.find("HR-2024-117"), std::string::npos);
}

TEST_F(GatewayPipeline, ConfidentialSentenceIsBlockedWithoutProviderCall) {
    // 기밀 문장(ADR 0027): 차단 종류라 provider 를 부르지 않고 종류 이름만 알린다.
    detect::InstitutionPolicy policy;
    policy.industries = {detect::Industry::Bank};
    const auto detectors = *detect::Detectors::make({}, {}, policy);
    const auto pipeline = make(detectors);
    const auto reply = run(pipeline, ask("대외비인 3분기 잠정 실적 자료를 요약해 줘"));
    EXPECT_EQ(code_of(reply), core::reason_code_name(core::ReasonCode::EntityBlocked));
    EXPECT_NE(reply.body.find("CONFIDENTIAL_MATTER"), std::string::npos);
    EXPECT_EQ(reply.body.find("잠정"), std::string::npos);
    EXPECT_EQ(provider_calls_, 0);
}

TEST_F(GatewayPipeline, StrongMarkerAloneNeedsConfirmationBoundToTheBody) {
    // 강한 표지어만 있으면(결정 #224) 판별기 없이도 409 로 확인을 받고, 확인 표지는 그 본문에만 한 번 쓴다.
    detect::InstitutionPolicy policy;
    policy.industries = {detect::Industry::Bank};
    const auto detectors = *detect::Detectors::make({}, {}, policy);
    const auto pipeline = make(detectors);
    const auto body = ask("이 자료는 대외비입니다. 회의 안건만 정리해 줘");
    const auto first = run(pipeline, body);
    ASSERT_EQ(first.status, 409u) << first.body;
    const auto error = json::parse(first.body)["error"];
    EXPECT_EQ(error["categories"], json::array({"CONFIDENTIAL_MARKER"}));
    const auto token = error["confirm_token"].get<std::string>();
    EXPECT_EQ(provider_calls_, 0);
    EXPECT_EQ(live_scopes_, 0);
    // 다른 본문에는 쓸 수 없다(표지는 한 번 쓰면 사라지므로 새로 받는다).
    const auto other = run(pipeline, ask("이 자료는 대외비입니다. 전부 요약해 줘"), core::GradePolicy::OOnly, token);
    EXPECT_EQ(other.status, 409u) << other.body;
    EXPECT_EQ(provider_calls_, 0);
    const auto again = json::parse(run(pipeline, body).body)["error"]["confirm_token"].get<std::string>();
    EXPECT_EQ(run(pipeline, body, core::GradePolicy::OOnly, again).status, 200u);
    ASSERT_EQ(provider_calls_, 1);
    EXPECT_NE(sent_.front().find("대외비"), std::string::npos);  // 표지어는 바꾸지 않고 보낸다
    // 약한 표지어만 있으면 확인 없이 간다.
    EXPECT_EQ(run(pipeline, ask("비공개 일정은 따로 알려 드립니다")).status, 200u);
    EXPECT_EQ(provider_calls_, 2);
}

TEST_F(GatewayPipeline, ExplicitProviderContextErrorIsSafeAndDoesNotRetry) {
    provider_status_ = 400;
    answer_ = [](const std::string&) {
        return R"({"error":{"code":"context_length_exceeded","message":"private-upstream-detail"}})";
    };
    auto pipeline = make(detectors_);
    const auto reply = run(pipeline, ask("일반 업무 문의"));
    EXPECT_EQ(reply.status, 400U);
    EXPECT_EQ(code_of(reply), "model_context_exceeded");
    EXPECT_EQ(reply.body.find("private-upstream-detail"), std::string::npos);
    EXPECT_EQ(provider_calls_, 1);
    answer_ = [](const std::string&) { return R"({"error":{"code":"INVALID_ARGUMENT","message":"context maybe"}})"; };
    const auto unknown = run(pipeline, ask("일반 업무 문의"));
    EXPECT_EQ(unknown.status, 502U);
    EXPECT_EQ(code_of(unknown), "provider_error");
    EXPECT_EQ(provider_calls_, 2);
}

TEST_F(GatewayPipeline, FileMetadataAuditFailurePreventsProviderCall) {
    const auto dir = std::filesystem::temp_directory_path() / "pa-document-audit-failure";
    std::filesystem::remove_all(dir);
    auto log = prompt_airlock::audit::AuditLog::open(dir, std::chrono::days(365));
    ASSERT_TRUE(log);
    ASSERT_TRUE(std::filesystem::remove(dir));
    { std::ofstream denied(dir); denied << "not a directory"; }
    auto pipeline = make(detectors_, gw::pipeline_in_flight_limit, gw::request_time_limit, {},
                         log->get(), PA_EXTRACT_EXE);
    const json body = {{"messages", json::array({{{"role", "user"}, {"content", json::array({
        {{"type", "file"}, {"file", {{"filename", "a.txt"},
            {"file_data", "data:text/plain;base64," + pa_test::documents::base64("일반 안내")}}}}
    })}}})}};
    const auto reply = run(pipeline, body.dump());
    EXPECT_NE(reply.status, 200U);
    EXPECT_EQ(provider_calls_, 0);
    log->reset();
    std::filesystem::remove(dir);
}

TEST_F(GatewayPipeline, ConfirmationListIsReadOnlySourceBoundAndBypassesProtectionStages) {
    const auto root = std::filesystem::temp_directory_path() /
        ("pa-confirm-list-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    auto audit = prompt_airlock::audit::AuditLog::open(root, std::chrono::days(365));
    ASSERT_TRUE(audit);
    auto ner = std::make_shared<CountingNer>();
    const auto detectors = *detect::Detectors::make({}, ner);
    std::atomic<int> sentence_calls{0};
    gw::SentenceCheck sentence = [&](std::string_view, bool, std::stop_token)
        -> std::expected<std::optional<std::string>, core::DetectError> {
        ++sentence_calls;
        return std::optional<std::string>{"synthetic-warning"};
    };
    const auto pipeline = make(detectors, gw::pipeline_in_flight_limit, gw::request_time_limit,
                               std::move(sentence), audit->get());
    const auto warning = run(pipeline, ask("A synthetic request needs confirmation"));
    ASSERT_EQ(warning.status, 409U) << warning.body;
    const auto mark = json::parse(warning.body)["error"]["confirm_token"].get<std::string>();
    ASSERT_TRUE(gw::valid_confirmation_token(mark));
    const int detector_calls = ner->calls();
    const int sentence_calls_before_list = sentence_calls.load();
    const int scope_opens = scope_open_calls_.load();
    const int provider_calls = provider_calls_;

    const auto list_reply = run(pipeline, {}, core::GradePolicy::OOnly, {}, gw::RequestPurpose::ConfirmationList);
    ASSERT_EQ(list_reply.status, 200U) << list_reply.body;
    auto list = json::parse(list_reply.body);
    ASSERT_EQ(list["items"].size(), 1U);
    EXPECT_EQ(list["items"][0]["state"], "pending");
    EXPECT_EQ(list["items"][0]["approval_mark"], mark);
    EXPECT_FALSE(list["items"][0].contains("body_sha256"));
    EXPECT_FALSE(list["items"][0].contains("origin"));
    EXPECT_EQ(ner->calls(), detector_calls);
    EXPECT_EQ(sentence_calls.load(), sentence_calls_before_list);
    EXPECT_EQ(scope_open_calls_.load(), scope_opens);
    EXPECT_EQ(provider_calls_, provider_calls);

    ASSERT_EQ(approve(pipeline, mark).status, 200U);
    const auto approved_reply = run(pipeline, {}, core::GradePolicy::OOnly, {}, gw::RequestPurpose::ConfirmationList);
    ASSERT_EQ(approved_reply.status, 200U);
    list = json::parse(approved_reply.body);
    ASSERT_EQ(list["items"].size(), 1U);
    EXPECT_EQ(list["items"][0]["state"], "approved");
    EXPECT_FALSE(list["items"][0].contains("approval_mark"));
    EXPECT_EQ(approve(pipeline, mark).status, 409U);

    const auto records = (*audit)->read_recent();
    ASSERT_TRUE(records);
    int list_reads = 0;
    int ordinary_requests = 0;
    for (const auto& record : records->records) {
        if (record["kind"] == "confirmation" && record.value("operation", "") == "list") {
            ++list_reads;
            EXPECT_FALSE(record.contains("approval_mark"));
            EXPECT_FALSE(record.contains("body_sha256"));
        }
        if (record["kind"] == "request") ++ordinary_requests;
    }
    EXPECT_EQ(list_reads, 2);
    EXPECT_EQ(ordinary_requests, 1);
    EXPECT_EQ(provider_calls_, provider_calls);

    std::filesystem::path active_file;
    for (const auto& entry : std::filesystem::directory_iterator((*audit)->dir())) {
        if (entry.path().extension() == ".jsonl") active_file = entry.path();
    }
    ASSERT_FALSE(active_file.empty());
    const auto permissions = std::filesystem::status(active_file).permissions();
    std::error_code permission_error;
    std::filesystem::permissions(active_file, std::filesystem::perms::owner_read,
                                 std::filesystem::perm_options::replace, permission_error);
    ASSERT_FALSE(permission_error);
    const auto denied_list = run(pipeline, {}, core::GradePolicy::OOnly, {}, gw::RequestPurpose::ConfirmationList);
    std::filesystem::permissions(active_file, permissions, std::filesystem::perm_options::replace, permission_error);
    ASSERT_FALSE(permission_error);
    EXPECT_EQ(denied_list.status, 503U);
    EXPECT_EQ(denied_list.body.find("approval_mark"), std::string::npos);
    EXPECT_EQ(denied_list.body.find("items"), std::string::npos);
    audit->reset();
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
}
