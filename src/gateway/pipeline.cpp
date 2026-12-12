#include "prompt_airlock/gateway/pipeline.hpp"

#include "prompt_airlock/core/provider_boundary.hpp"
#include "prompt_airlock/core/residual.hpp"
#include "prompt_airlock/core/restore.hpp"
#include "prompt_airlock/core/sha256.hpp"
#include "prompt_airlock/gateway/provider_json.hpp"
#include "prompt_airlock/gateway/request_json.hpp"
#include "prompt_airlock/gateway/documents.hpp"
#include "prompt_airlock/gateway/response_json.hpp"

#include <boost/asio/as_tuple.hpp>
#include <boost/asio/associated_cancellation_slot.hpp>
#include <boost/asio/associated_executor.hpp>
#include <boost/asio/async_result.hpp>
#include <boost/asio/experimental/awaitable_operators.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/this_coro.hpp>
#include <boost/asio/use_awaitable.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <exception>
#include <span>
#include <string_view>
#include <type_traits>
#include <variant>
#include <vector>

namespace prompt_airlock::gateway {
namespace {

namespace asio = boost::asio;

// 동기 작업 f 를 작업 풀에서 돌리고, 결과는 기다리는 coroutine 의 실행기에서 받는다.
// 기다리는 동안 asio 취소(시간 상한, 연결 끊김)가 오면 stop 을 켠다. f 는 stop 을 보고 일찍 끝내되 결과는 늘 돌려준다.
// 취소 신호를 거는 일, 신호가 오는 일, 결과를 받는 일은 모두 그 coroutine 의 strand 에서 일어난다.
template <class F>
asio::awaitable<std::invoke_result_t<F&>> on_pool(const asio::any_io_executor& pool, std::stop_source& stop, F f) {
    using R = std::invoke_result_t<F&>;
    co_return co_await asio::async_initiate<const asio::use_awaitable_t<>, void(std::exception_ptr, R)>(
        [&pool, &stop](auto handler, F work) {
            if (auto slot = asio::get_associated_cancellation_slot(handler); slot.is_connected()) {
                slot.assign([&stop](asio::cancellation_type) { stop.request_stop(); });
            }
            asio::post(pool, [work = std::move(work), handler = std::move(handler)]() mutable {
                std::exception_ptr error;
                R result{};
                try {
                    result = work();
                } catch (...) {
                    error = std::current_exception();  // 작업 풀 스레드 밖으로 내보내지 않고 기다리는 쪽에 넘긴다
                }
                const auto home = asio::get_associated_executor(handler);
                asio::post(home, [handler = std::move(handler), error, result = std::move(result)]() mutable {
                    asio::get_associated_cancellation_slot(handler).clear();
                    std::move(handler)(error, std::move(result));
                });
            });
        },
        asio::use_awaitable, std::move(f));
}

// 이 coroutine 이 취소됐는지(연결 끊김 또는 시간 상한).
asio::awaitable<bool> cancelled() {
    co_return (co_await asio::this_coro::cancellation_state).cancelled() != asio::cancellation_type::none;
}

// 응답 능동 콘텐츠(ADR 0021): 기관 앱이 그대로 그리면 실행될 수 있는 표지. 대소문자를 가리지 않는다.
bool has_active_content(std::string_view text) {
    std::string lower(text);
    std::ranges::transform(lower, lower.begin(), [](char c) { return c >= 0x41 && c <= 0x5a ? static_cast<char>(c + 32) : c; });
    return lower.find("<script") != std::string::npos || lower.find("javascript:") != std::string::npos ||
           lower.find("vbscript:") != std::string::npos;
}

// 명시적인 기계 판독 코드만 구분한다. 모호한 400이나 제공자 메시지로 원인을 추측하지 않는다.
bool context_limit_error(unsigned status, std::string_view text) {
    if (status != 400 && status != 413) return false;
    try {
        auto body = nlohmann::json::parse(text, nullptr, false);
        if (body.is_array() && body.size() == 1) body = body.front();
        if (!body.is_object() || !body.contains("error") || !body["error"].is_object()) return false;
        const auto code = body["error"].find("code");
        if (code == body["error"].end() || !code->is_string()) return false;
        const auto& value = code->get_ref<const std::string&>();
        return value == "context_length_exceeded" || value == "context_window_exceeded" || value == "prompt_too_long";
    } catch (const nlohmann::json::exception&) {
        return false;
    }
}

std::optional<std::string> confirmation_token(std::string_view text) {
    bool valid = true;
    bool seen = false;
    const auto body = nlohmann::json::parse(text, [&](int depth, nlohmann::json::parse_event_t event,
                                                    nlohmann::json& value) {
        if (event == nlohmann::json::parse_event_t::key) {
            if (depth != 1 || seen || value != "token") valid = false;
            seen = true;
        }
        return true;
    }, false);
    if (!valid || !body.is_object() || body.size() != 1 || !body.contains("token") || !body["token"].is_string()) {
        return std::nullopt;
    }
    const auto& token = body["token"].get_ref<const std::string&>();
    if (!valid_confirmation_token(token)) return std::nullopt;
    return token;
}

}  // namespace

// 요청 하나의 감사용 정보. 원문 값은 담지 않는다(사유 코드, 종류 이름, 건수만).
struct Pipeline::Trace {
    std::string id = new_request_id();
    std::string reason;
    nlohmann::json blocked = nlohmann::json::array();
    nlohmann::json entities = nlohmann::json::object();
    nlohmann::json sentence;  // 경고 모드: 걸린 범주 이름과 사용자 확인 여부만
    nlohmann::json documents = nlohmann::json::array();
    bool approval_recorded = false;
    std::chrono::steady_clock::time_point deadline;
    std::optional<std::chrono::steady_clock::time_point> provider_started;
    std::optional<std::chrono::steady_clock::time_point> provider_finished;
    unsigned provider_attempts = 0;

    JsonResponse reject(const core::Rejection& rejection) {
        const auto user = rejection.for_user();
        reason = core::reason_code_name(user.code);
        user.blocked_types.for_each([&](core::EntityType type) { blocked.push_back(core::entity_type_name(type)); });
        return error_response(user);
    }
    JsonResponse fail(EntryError error) {
        auto response = error_response(error);
        reason = nlohmann::json::parse(response.body)["error"]["code"].get<std::string>();
        return response;
    }
    void count(std::span<const core::EntitySpan> found) {
        for (const auto& entity : found) {
            auto& n = entities[std::string(core::entity_type_name(entity.type()))];
            n = n.is_number() ? n.get<int>() + 1 : 1;
        }
    }
};

Pipeline::Pipeline(const detect::Detectors& detectors, ScopeOpener open_scope, ProviderCall provider,
                   core::OutputTokenCap output_cap, std::string model_alias, asio::any_io_executor work,
                   audit::AuditLog* audit, std::size_t in_flight_limit, std::chrono::milliseconds time_limit,
                   SentenceCheck sentence, std::filesystem::path extractor, ProviderProtocol protocol,
                   unsigned rate_limit_retries, bool personal_broker)
    : detectors_(detectors),
      open_scope_(std::move(open_scope)),
      provider_(std::move(provider)),
      output_cap_(output_cap),
      model_alias_(std::move(model_alias)),
      work_(std::move(work)),
      audit_(audit),
      in_flight_limit_(in_flight_limit),
      time_limit_(time_limit),
      sentence_(std::move(sentence)), extractor_(std::move(extractor)), protocol_(protocol),
      rate_limit_retries_(std::min(rate_limit_retries, max_rate_limit_retries)), personal_broker_(personal_broker) {}

asio::awaitable<JsonResponse> Pipeline::handle(AcceptedRequest request) const {
    const auto start = std::chrono::steady_clock::now();
    Trace trace;
    trace.deadline = start + time_limit_;
    const std::string origin = request.origin != nullptr ? request.origin->name : std::string();
    const std::string client = request.client;
    const bool preview = request.purpose == RequestPurpose::Preview;
    const bool approval = request.purpose == RequestPurpose::Approve;
    struct Slot {
        std::atomic<std::size_t>& count;
        ~Slot() { --count; }
    } slot{in_flight_};
    JsonResponse reply;
    if (in_flight_.fetch_add(1) >= in_flight_limit_) {
        reply = trace.fail(EntryError::Overloaded);  // 기다리게 하지 않는다. 탐지·Vault·provider 모두 0
    } else {
        using namespace asio::experimental::awaitable_operators;
        co_await asio::this_coro::throw_if_cancelled(false);  // 취소돼도 예외로 빠지지 않고 아래에서 사유를 정한다
        asio::steady_timer deadline(co_await asio::this_coro::executor, time_limit_);
        // 먼저 끝난 쪽이 다른 쪽을 취소하고, 둘 다 끝날 때까지 기다린다(가명 범위 정리 포함).
        auto outcome =
            co_await (run(std::move(request), trace) || deadline.async_wait(asio::as_tuple(asio::use_awaitable)));
        if (co_await cancelled()) {
            reply = trace.fail(EntryError::Cancelled);
        } else if (outcome.index() == 1) {
            reply = trace.fail(EntryError::Timeout);
        } else {
            reply = std::move(std::get<0>(outcome));
        }
    }
    if (audit_ != nullptr && !trace.approval_recorded) {
        const auto finished = std::chrono::steady_clock::now();
        const auto ms = std::chrono::duration<double, std::milli>(finished - start).count();
        nlohmann::json fields = {{"request_id", trace.id}, {"origin", origin},       {"client", client},
                                 {"grade", "O"},           {"status", reply.status}, {"entities", trace.entities},
                                 {"ms", ms},               {"result", reply.status == 200 ? "pass" : "reject"}};
        if (!trace.reason.empty()) {
            fields["reason"] = trace.reason;
            fields["blocked_types"] = trace.blocked;
        }
        if (!trace.documents.empty()) fields["documents"] = trace.documents;
        if (!trace.sentence.is_null()) {
            fields["sentence_warn"] = trace.sentence;
        }
        if (trace.provider_started && trace.provider_finished) {
            fields["provider_attempts"] = trace.provider_attempts;
            fields["before_provider_ms"] = std::chrono::duration<double, std::milli>(*trace.provider_started - start).count();
            fields["provider_ms"] = std::chrono::duration<double, std::milli>(*trace.provider_finished - *trace.provider_started).count();
            // 응답 검사·복원·범위 삭제까지다. 이 request 행의 쓰기와 HTTP 반환은 호출자의 왕복에 포함된다.
            fields["after_provider_ms"] = std::chrono::duration<double, std::milli>(finished - *trace.provider_finished).count();
        }
        if (!audit_->append(approval ? "confirmation" : preview ? "preview" : "request",
                             reply.status == 200 ? "info" : "warn", std::move(fields))) {
            co_return error_response(EntryError::Unavailable);  // 기록하지 못한 요청은 내보내지 않는다
        }
    }
    co_return reply;
}

// 동기 단계는 작업 풀에서, provider 호출만 io 실행기에서 한다. 가명 범위를 닫는 Vault 호출도 작업 풀에서 한다.
// 취소되면(handle 의 시간 상한 또는 부른 쪽) 하던 단계를 멈추고 다음 단계로 가지 않는다. 범위는 어느 경로든 지운다.
asio::awaitable<JsonResponse> Pipeline::run(AcceptedRequest request, Trace& trace) const {
    co_await asio::this_coro::throw_if_cancelled(false);  // 예외로 빠지면 범위를 io 스레드에서 지우게 된다
    std::stop_source stop;
    const auto purpose = request.purpose;
    if (purpose == RequestPurpose::Approve) {
        co_return co_await on_pool(work_, stop, [&] { return approve(std::move(request), trace, stop.get_token()); });
    }
    if (purpose == RequestPurpose::ConfirmationList) {
        co_return co_await on_pool(work_, stop, [&] {
            return list_confirmations(std::move(request), trace, stop.get_token());
        });
    }
    auto outbound = co_await on_pool(work_, stop, [&] { return prepare(std::move(request), trace, stop.get_token()); });
    if (!outbound) {
        co_return std::move(outbound.error());
    }
    if (purpose == RequestPurpose::Preview) {
        co_return co_await on_pool(work_, stop, [&] {
            auto response = stop.stop_requested()
                ? trace.fail(EntryError::Cancelled)
                : JsonResponse{200, nlohmann::json{{"id", trace.id},
                    {"decision", outbound->pseudonymized ? "pseudonymized" : "pass"},
                    {"outbound", protocol_ == ProviderProtocol::LocalCliText
                         ? nlohmann::json(outbound->body) : nlohmann::json::parse(outbound->body)},
                    {"entities", trace.entities},
                    {"documents", trace.documents}}.dump()};
            outbound->scope.reset();
            return response;
        });
    }
    std::expected<ProviderReply, ProviderError> reply = std::unexpected(ProviderError::Unavailable);
    bool stopped = co_await cancelled();
    if (!stopped) {
        using namespace std::chrono_literals;
        const bool may_retry = rate_limit_retries_ > 0 && protocol_ != ProviderProtocol::LocalCliText &&
                               trace.sentence.is_null();
        trace.provider_started = std::chrono::steady_clock::now();
        auto body = may_retry ? outbound->body : std::move(outbound->body);
        ++trace.provider_attempts;
        reply = co_await provider_(std::move(body), outbound->output_token_limit);
        const auto jitter = std::chrono::milliseconds(std::hash<std::string_view>{}(trace.id) % 501);
        for (unsigned retry = 0; retry < rate_limit_retries_; ++retry) {
            if (!may_retry || !reply || reply->status != 429 || co_await cancelled()) break;
            const auto requested = reply->retry_after.value_or(0s);
            if (requested > 5s) break;
            const auto backoff = std::chrono::seconds{1u << retry};
            const auto delay = std::max(backoff, requested) + jitter;
            if (std::chrono::steady_clock::now() + delay >= trace.deadline) break;
            asio::steady_timer wait(co_await asio::this_coro::executor, delay);
            const auto [error] = co_await wait.async_wait(asio::as_tuple(asio::use_awaitable));
            if (error || co_await cancelled() || std::chrono::steady_clock::now() >= trace.deadline) break;
            // 원래 전송 본문은 감사에 이미 남겼으므로 재시도에는 요청 ID와 횟수만 기록한다.
            if (audit_ != nullptr && !audit_->append("provider_retry", "info",
                    {{"request_id", trace.id}, {"attempt", trace.provider_attempts + 1}, {"delay_ms", delay.count()}})) {
                break;
            }
            if (std::chrono::steady_clock::now() >= trace.deadline) break;
            ++trace.provider_attempts;
            reply = co_await provider_(outbound->body, outbound->output_token_limit);
        }
        trace.provider_finished = std::chrono::steady_clock::now();
        stopped = co_await cancelled();
    }
    co_return co_await on_pool(work_, stop, [&] {
        auto response = stopped ? trace.fail(EntryError::Cancelled) : finish(reply, *outbound->scope, trace, stop.get_token());
        outbound->scope.reset();
        return response;
    });
}

JsonResponse Pipeline::approve(AcceptedRequest request, Trace& trace, std::stop_token stop) const {
    core::SensitiveText body(std::move(request.body));
    if (body.size() > confirm_body_bytes) return trace.fail(EntryError::BodyTooLarge);
    const auto token = confirmation_token(body.view());
    if (!token) return trace.fail(EntryError::BadRequest);
    const std::string_view origin = request.origin != nullptr ? request.origin->name : std::string_view{};
    JsonResponse response{200, R"({"approved":true})"};
    std::optional<EntryError> failure;
    const auto stopped = [&] {
        if (stop.stop_requested()) {
            failure = EntryError::Cancelled;
            return true;
        }
        if (std::chrono::steady_clock::now() >= trace.deadline) {
            failure = EntryError::Timeout;
            return true;
        }
        return false;
    };
    const bool approved = confirms_.approve(*token, origin, [&](std::string_view hash) {
        if (stopped()) return false;
        if (audit_ != nullptr && !audit_->append("confirmation", "info", {{"request_id", trace.id},
            {"origin", origin}, {"client", request.client}, {"body_sha256", hash}, {"result", "checked"}})) {
            failure = EntryError::Unavailable;
            return false;
        }
        return !stopped();
    });
    if (failure) return trace.fail(*failure);
    if (!approved) return trace.fail(EntryError::ConfirmationInvalid);
    // 승인 전 기록이 끝났으므로 상태 변경 뒤에 새 감사 실패를 만들지 않는다.
    trace.approval_recorded = audit_ != nullptr;
    return response;
}

JsonResponse Pipeline::list_confirmations(AcceptedRequest request, Trace& trace, std::stop_token stop) const {
    if (audit_ == nullptr || request.origin == nullptr) return trace.fail(EntryError::Unavailable);
    if (stop.stop_requested() || std::chrono::steady_clock::now() >= trace.deadline) {
        return trace.fail(stop.stop_requested() ? EntryError::Cancelled : EntryError::Timeout);
    }
    const auto list = confirms_.list_for_origin(request.origin->name);
    if (stop.stop_requested() || std::chrono::steady_clock::now() >= trace.deadline) {
        return trace.fail(stop.stop_requested() ? EntryError::Cancelled : EntryError::Timeout);
    }

    nlohmann::json items = nlohmann::json::array();
    for (const auto& item : list.items) {
        if (item.expires_in_seconds == 0 ||
            (!item.approved && !valid_confirmation_token(item.approval_mark)) ||
            (item.approved && !item.approval_mark.empty())) {
            return trace.fail(EntryError::Unavailable);
        }
        nlohmann::json entry = { {"state", item.approved ? "approved" : "pending"},
                                 {"expires_in_seconds", item.expires_in_seconds} };
        if (!item.approved) entry["approval_mark"] = item.approval_mark;
        items.push_back(std::move(entry));
    }
    if (!audit_->append("confirmation", "info", {{"request_id", trace.id}, {"origin", request.origin->name},
            {"operation", "list"}, {"result", "read"}, {"items", items.size()}, {"truncated", list.truncated}})) {
        return trace.fail(EntryError::Unavailable);
    }
    trace.approval_recorded = true;
    return JsonResponse{200, nlohmann::json{{"status", "available"}, {"truncated", list.truncated},
                                            {"items", std::move(items)}}.dump()};
}

// JSON 읽기부터 전송 준비까지. 미리보기는 외부 전송 이력을 쓰지 않는다.
std::expected<Pipeline::Outbound, JsonResponse> Pipeline::prepare(AcceptedRequest request, Trace& trace,
                                                                std::stop_token stop) const {
    // 확인 표지는 받은 본문 바이트 그대로에 묶는다. 판별기가 꺼져도 규칙 확인(강한 표지어)이 쓰므로 늘 계산한다.
    const std::string body_sha256 = core::sha256_hex(std::as_bytes(std::span(request.body)));
    core::SensitiveText owned_body(std::move(request.body));
    auto parsed = parse_request(owned_body.view());
    if (!parsed) {
        return std::unexpected(trace.reject(parsed.error()));
    }
    const bool broker_chat = personal_broker_ && request.purpose == RequestPurpose::Chat;
    if (broker_chat && parsed->broker_route.empty()) {
        return std::unexpected(trace.fail(EntryError::BadRequest));
    }
    if (parsed->files.empty() && owned_body.size() > core::max_prompt_bytes) {
        return std::unexpected(trace.fail(EntryError::BodyTooLarge));
    }
    auto params = core::RequestParams::create(parsed->params, output_cap_);
    if (!params) {
        return std::unexpected(trace.reject(params.error()));
    }
    std::vector<FileStatistics> statistics;
    const auto executable = !parsed->files.empty() && extractor_.empty() ? extract::default_executable() : extractor_;
    auto resolved = resolve_documents(*parsed, executable,
                                      statistics, stop);
    for (std::size_t i = 0; i < statistics.size(); ++i) {
        const auto& stat = statistics[i];
        trace.documents.push_back({{"index", i}, {"bytes", stat.bytes}, {"sha256", stat.sha256},
                                   {"format", stat.format ? nlohmann::json(extract::format_name(*stat.format))
                                                          : nlohmann::json(nullptr)},
                                   {"pages", stat.pages ? nlohmann::json(*stat.pages) : nlohmann::json(nullptr)},
                                   {"characters", stat.characters},
                                   {"omitted", {{"comments", stat.omitted.comments}, {"revisions", stat.omitted.revisions},
                                                {"hidden", stat.omitted.hidden}, {"other_parts", stat.omitted.other_parts}}}});
    }
    if (audit_ != nullptr && !trace.documents.empty() &&
        !audit_->append("documents", resolved ? "info" : "warn",
                        {{"request_id", trace.id}, {"ok", resolved.has_value()}, {"documents", trace.documents}})) {
        return std::unexpected(trace.fail(EntryError::Unavailable));
    }
    if (!resolved) {
        auto failed = std::visit([&](auto error) -> JsonResponse {
            using E = decltype(error);
            if constexpr (std::is_same_v<E, core::InputError>) {
                return trace.reject(core::Rejection::from_error(error));
            } else if constexpr (std::is_same_v<E, extract::RunError>) {
                if (error == extract::RunError::Timeout) return trace.fail(EntryError::Timeout);
                if (error == extract::RunError::Cancelled) return trace.fail(EntryError::Cancelled);
                if (error == extract::RunError::OutputTooLarge) return trace.fail(EntryError::BodyTooLarge);
                return trace.fail(EntryError::Unavailable);
            } else {
                switch (error) {
                    case extract::ExtractError::TooLarge:
                    case extract::ExtractError::Bomb: return trace.fail(EntryError::BodyTooLarge);
                    case extract::ExtractError::UnknownFormat:
                    case extract::ExtractError::LegacyFormat:
                    case extract::ExtractError::Unsupported: return trace.fail(EntryError::DocumentUnsupported);
                    case extract::ExtractError::Encrypted: return trace.fail(EntryError::DocumentEncrypted);
                    case extract::ExtractError::NoText: return trace.fail(EntryError::DocumentNoText);
                    case extract::ExtractError::Damaged: return trace.fail(EntryError::DocumentInvalid);
                }
                return trace.fail(EntryError::Unavailable);
            }
        }, resolved.error());
        return std::unexpected(std::move(failed));
    }
    auto raw = core::RawPrompt::create(std::move(resolved->document), *params, request.grade);

    const auto detected = detectors_.detect(raw.document(), stop);
    if (!detected) {
        return std::unexpected(trace.reject(core::Rejection::from_error(detected.error())));
    }
    trace.count(detected->entities);
    auto checked = core::check_policy(std::move(raw), detected->entities, core::Policy::standard(output_cap_));
    if (!checked) {
        return std::unexpected(trace.reject(checked.error()));
    }
    if (protocol_ == ProviderProtocol::LocalCliText && !supports_local_cli_input(checked->document(), checked->params())) {
        return std::unexpected(trace.fail(EntryError::ProviderInputUnsupported));
    }
    if (auto stopped = confirm_sentences(*checked, detected->entities, request.confirm, body_sha256,
                                         request.origin != nullptr ? request.origin->name : std::string_view{},
                                         request.purpose, trace, stop)) {
        return std::unexpected(std::move(*stopped));
    }
    auto scope = open_scope_();
    if (!scope) {
        return std::unexpected(trace.reject(core::Rejection::from_error(scope.error())));
    }
    auto verified = protect_and_verify(std::move(*checked), *scope, stop);
    if (!verified) {
        return std::unexpected(trace.reject(verified.error()));
    }
    const bool pseudonymized = verified->has_replacements();
    const auto provider_request = core::make_provider_request(*verified);
    if (!provider_request) {
        return std::unexpected(trace.reject(provider_request.error()));
    }
    if (stop.stop_requested()) {
        return std::unexpected(trace.fail(EntryError::Cancelled));  // 보내지 않을 본문은 외부 전송 이력에 남기지 않는다
    }
    auto body = provider_request_body(*provider_request, broker_chat ? parsed->broker_route : model_alias_,
                                      protocol_, pseudonymized);
    if (!body) return std::unexpected(trace.fail(EntryError::BadRequest));
    Outbound outbound{std::move(*scope), std::move(*body), pseudonymized,
                      provider_request->params().max_output_tokens()};
    // 외부 전송 이력: 실제로 보내는 가명 상태 본문(ADR 0021). 남기지 못하면 보내지 않는다.
    if (request.purpose == RequestPurpose::Chat && audit_ != nullptr) {
        auto sent = protocol_ == ProviderProtocol::LocalCliText
            ? nlohmann::json(outbound.body) : nlohmann::json::parse(outbound.body);
        if (broker_chat) sent["model"] = model_alias_;  // 일회용 개인 연결 참조는 감사에 남기지 않는다.
        if (!audit_->append("egress", "info", {{"request_id", trace.id}, {"sent", std::move(sent)}})) {
            return std::unexpected(trace.fail(EntryError::Unavailable));
        }
    }
    return outbound;
}

// 경고 모드(ADR 0023): 규칙이 막지 않은 요청의 메시지만 판별한다. 판별하지 못하면 거절한다.
// 규칙의 확인 종류(강한 기밀 표지어, 결정 #224)도 같은 표지로 확인한다. 판별기가 꺼져 있어도 규칙 확인은 한다.
// 걸렸는데 확인 표지가 없으면 409 응답을 돌려주고, 통과하면 nullopt.
std::optional<JsonResponse> Pipeline::confirm_sentences(const core::PolicyCheckedPrompt& checked,
                                                        std::span<const core::EntitySpan> entities,
                                                        const std::string& confirm, const std::string& body_sha256,
                                                        std::string_view origin, RequestPurpose purpose,
                                                        Trace& trace, std::stop_token stop) const {
    std::vector<std::string> categories;
    for (const auto& e : checked.entities()) {
        if (e.action == core::Action::Confirm) {
            const std::string name(core::entity_type_name(e.label_type));
            if (std::ranges::find(categories, name) == categories.end()) categories.push_back(name);
        }
    }
    const auto segments = checked.document().segments();
    for (std::uint32_t i = 0; sentence_ && i < segments.size(); ++i) {
        if (!std::holds_alternative<core::MessageSource>(segments[i].source())) {
            continue;
        }
        const bool named_person = std::ranges::any_of(entities, [&](const core::EntitySpan& e) {
            return e.segment().value() == i && e.type() == core::EntityType::Person;
        });
        const auto hit = sentence_(segments[i].text(), named_person, stop);
        if (!hit) {
            return trace.reject(core::Rejection::from_error(hit.error()));
        }
        if (*hit && std::ranges::find(categories, **hit) == categories.end()) {
            categories.push_back(**hit);
        }
    }
    if (categories.empty()) {
        return std::nullopt;
    }
    const bool confirmed = purpose == RequestPurpose::Chat &&
        (confirm.empty() ? confirms_.redeem_approved(body_sha256, origin)
                         : confirms_.redeem(confirm, body_sha256, origin));
    trace.sentence = {{"categories", categories}, {"confirmed", confirmed}};
    if (confirmed) {
        return std::nullopt;
    }
    const auto token = confirms_.issue(body_sha256, origin);
    if (!token) {
        return trace.fail(EntryError::Overloaded);
    }
    trace.reason = "confirmation_required";
    return confirm_response(*token, categories);
}

// 가명화한 뒤 같은 탐지기로 다시 훑어(잔여 검사) 남은 값이 없을 때만 검증된 요청이 된다.
std::expected<core::VerifiedPrompt, core::Rejection> Pipeline::protect_and_verify(core::PolicyCheckedPrompt checked,
                                                                                  PseudonymScope& scope,
                                                                                  std::stop_token stop) const {
    auto protected_prompt = core::protect(std::move(checked), scope);
    if (!protected_prompt) {
        return std::unexpected(protected_prompt.error());
    }
    auto residual = detectors_.detect(core::residual_scan_document(*protected_prompt), stop);
    if (!residual) return std::unexpected(core::Rejection::from_error(residual.error()));
    const core::ResidualReport first{std::move(residual->entities), std::move(residual->encoded)};
    auto verified = core::verify_residual(std::move(*protected_prompt), first);
    if (verified || verified.error().code() != core::ReasonCode::ResidualFound || stop.stop_requested()) {
        return verified;
    }
    auto repaired = core::protect_residual_ner(*protected_prompt, std::move(verified).error(), first.encoded,
        [&scope](core::EntityType type, std::string_view text) { return scope.issue(type, text); });
    if (!repaired) return std::unexpected(std::move(repaired).error());

    auto rechecked = detectors_.detect(core::residual_scan_document(*repaired), stop);
    if (!rechecked) return std::unexpected(core::Rejection::from_error(rechecked.error()));
    return core::verify_residual(std::move(*repaired),
                                 core::ResidualReport{std::move(rechecked->entities), std::move(rechecked->encoded)});
}

// provider 답 검사부터 복원한 응답까지.
JsonResponse Pipeline::finish(const std::expected<ProviderReply, ProviderError>& reply, PseudonymScope& scope,
                              Trace& trace, std::stop_token stop) const {
    if (!reply) {
        switch (reply.error()) {
            case ProviderError::Unavailable: return trace.fail(EntryError::ProviderUnavailable);
            case ProviderError::Timeout: return trace.fail(EntryError::ProviderTimeout);
            case ProviderError::BadResponse: return trace.fail(EntryError::ProviderFailed);
        }
        return trace.fail(EntryError::ProviderFailed);
    }
    if (reply->status != 200) {
        if (context_limit_error(reply->status, reply->body)) return trace.fail(EntryError::ContextLimit);
        if (reply->status == 401 || reply->status == 403) return trace.fail(EntryError::ProviderAuthentication);
        if (reply->status == 429) return trace.fail(EntryError::ProviderRateLimited);
        if (reply->status == 408 || reply->status == 504) return trace.fail(EntryError::ProviderTimeout);
        if (reply->status == 503) return trace.fail(EntryError::ProviderUnavailable);
        return trace.fail(EntryError::ProviderFailed);  // provider 오류 본문은 넘기지 않는다
    }
    const auto response_protocol = protocol_ == ProviderProtocol::LocalCliText
        ? ProviderProtocol::ChatCompletions : protocol_;
    auto answer = parse_provider_answer(reply->body, response_protocol);
    if (!answer) {
        return trace.fail(EntryError::ProviderFailed);
    }
    // 응답 검사(ADR 0017 7~9): 다시 탐지 → 차단 값·링크 속 token 이면 거절 → 같은 범위의 token 만 복원
    if (has_active_content(answer->content.view())) {
        return trace.reject(core::Rejection::of(core::ReasonCode::ResponseActiveContent));
    }
    std::string restored;
    if (!answer->content.empty()) {
        const auto found = detectors_.detect_segment(answer->content.view(), core::SegmentIndex{0}, stop);
        if (!found) {
            return trace.reject(core::Rejection::from_error(found.error()));
        }
        auto checked = core::check_response(std::move(answer->content), *found);
        if (!checked) {
            return trace.reject(checked.error());
        }
        const auto plan = core::plan_restore(*checked);
        if (!plan) {
            return trace.reject(plan.error());
        }
        if (audit_ != nullptr) {
            nlohmann::json event = {{"request_id", trace.id}, {"answer", checked->text()},
                                    {"finish_reason", answer->finish_reason}};
            if (answer->usage) {
                event["usage"] = {{"prompt_tokens", answer->usage->prompt_tokens},
                                  {"completion_tokens", answer->usage->completion_tokens},
                                  {"total_tokens", answer->usage->total_tokens}};
            }
            if (!audit_->append("egress_answer", "info", std::move(event))) {
                return trace.fail(EntryError::Unavailable);
            }
        }
        auto text = core::apply_restore(std::move(*checked), *plan, scope);
        if (!text) {
            return trace.reject(text.error());
        }
        restored = std::string(text->view());
    }
    const auto created = std::chrono::duration_cast<std::chrono::seconds>(
                             std::chrono::system_clock::now().time_since_epoch())
                             .count();
    auto response = client_response_body(trace.id, created, model_alias_, restored, answer->finish_reason, answer->usage);
    if (!trace.documents.empty()) {
        auto body = nlohmann::json::parse(response);
        body["prompt_airlock"] = {{"documents", trace.documents}};
        response = body.dump();
    }
    return JsonResponse{200, std::move(response)};
}

}  // namespace prompt_airlock::gateway
