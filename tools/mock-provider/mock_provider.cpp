#include "mock_provider.hpp"

#include <boost/asio/as_tuple.hpp>
#include <boost/asio/co_spawn.hpp>
#include <boost/asio/detached.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/this_coro.hpp>
#include <boost/asio/use_awaitable.hpp>
#include <boost/asio/write.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/ssl.hpp>
#include <nlohmann/json.hpp>

#include <atomic>
#include <array>
#include <fstream>
#include <mutex>
#include <utility>

#include "../../src/gateway/role_name.hpp"
#include "prompt_airlock/core/token.hpp"

namespace pa_mock {

namespace asio = boost::asio;
namespace beast = boost::beast;
namespace http = beast::http;
using tcp = asio::ip::tcp;
using json = nlohmann::json;

struct MockProvider::State {
    State(asio::io_context& io, asio::ssl::context& tls_context, const tcp::endpoint& endpoint, MockOptions opts)
        : tls(tls_context), acceptor(io, endpoint), options(std::move(opts)) {}

    std::size_t record(const std::string& body) {
        std::scoped_lock lock(mutex);
        bodies.push_back(body);
        if (!options.record_file.empty()) {
            std::ofstream(options.record_file, std::ios::app | std::ios::binary) << body << '\n';
        }
        return bodies.size();
    }

    asio::ssl::context& tls;
    tcp::acceptor acceptor;
    MockOptions options;
    mutable std::mutex mutex;
    std::vector<std::string> bodies;
    std::atomic<std::size_t> accepted{0};
};

namespace {

constexpr auto use_tuple = asio::as_tuple(asio::use_awaitable);
using prompt_airlock::core::MessageRole;
using prompt_airlock::gateway::detail::role_name;

// 마지막 user 메시지의 텍스트(문자열 또는 text part 를 이은 것).
std::string last_user_text(const json& request) {
    std::string text;
    for (const auto& message : request.value("messages", json::array())) {
        if (message.value("role", "") != role_name(MessageRole::User)) {
            continue;
        }
        text.clear();
        const auto& content = message["content"];
        if (content.is_string()) {
            text = content.get<std::string>();
        } else if (content.is_array()) {
            for (const auto& part : content) {
                text += part.value("text", "");
            }
        }
    }
    return text;
}

http::response<http::string_body> reply(http::status status, std::string body) {
    http::response<http::string_body> res{status, 11};
    res.set(http::field::content_type, "application/json");
    res.keep_alive(false);
    res.body() = std::move(body);
    res.prepare_payload();
    return res;
}

asio::awaitable<void> session(std::shared_ptr<MockProvider::State> state, tcp::socket socket) {
    beast::ssl_stream<beast::tcp_stream> stream(std::move(socket), state->tls);
    beast::get_lowest_layer(stream).expires_after(std::chrono::seconds(30));
    if (auto [ec] = co_await stream.async_handshake(asio::ssl::stream_base::server, use_tuple); ec) {
        co_return;
    }
    beast::flat_buffer buffer;
    http::request<http::string_body> req;
    if (auto [ec, n] = co_await http::async_read(stream, buffer, req, use_tuple); ec) {
        co_return;
    }
    http::response<http::string_body> res;
    const auto& options = state->options;
    const bool credential_ok = options.api_key_header_name.empty()
        ? req[http::field::authorization] == "Bearer " + options.credential
        : req.count(options.api_key_header_name) == 1 && req[options.api_key_header_name] == options.credential &&
              req.count(http::field::authorization) == 0;
    const bool version_ok = options.version_header_name.empty() ||
        (req.count(options.version_header_name) == 1 && req[options.version_header_name] == options.version_header_value);
    const bool shape_ok = (!options.require_post || req.method() == http::verb::post) &&
        (options.expected_host.empty() || (req.count(http::field::host) == 1 && req[http::field::host] == options.expected_host)) &&
        (!options.require_json_content_type ||
         (req.count(http::field::content_type) == 1 && req[http::field::content_type] == "application/json")) &&
        (!options.require_connection_close || !req.keep_alive()) &&
        (options.expected_target.empty() || req.target() == options.expected_target);
    if (!credential_ok || !version_ok || !shape_ok) {
        res = reply(http::status::unauthorized, R"({"error":{"message":"bad key","type":"invalid_request_error"}})");
    } else if (state->record(req.body()) == 1 && options.first_retry_after) {
        res = reply(http::status::too_many_requests, R"({"error":{"message":"synthetic capacity limit"}})");
        res.set(http::field::retry_after, *options.first_retry_after);
    } else {
        res = reply(http::status::ok, options.response_body.empty() ? make_answer(req.body()) : options.response_body);
    }
    if (options.body_mode == BodyMode::NoBody) {
        res.result(http::status::no_content);
        res.body().clear();
        res.prepare_payload();
    }
    if (options.body_mode == BodyMode::Chunked) {
        res.erase(http::field::content_length);
        res.chunked(true);
    } else if (options.body_mode == BodyMode::CloseDelimited) {
        res.erase(http::field::content_length);
    } else if (options.body_mode == BodyMode::Truncated) {
        res.content_length(res.body().size() + 10);
    }
    if (options.body_mode == BodyMode::Truncated || options.body_mode == BodyMode::CloseDelimited) {
        // 불완전한 길이도 그대로 보내는 시험이므로 HTTP 직렬화기의 길이 보정을 거치지 않는다.
        const std::string wire = "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Type: application/json\r\n" +
            (options.body_mode == BodyMode::Truncated
                ? "Content-Length: " + std::to_string(res.body().size() + 10) + "\r\n" : "") + "\r\n" + res.body();
        (void)co_await asio::async_write(stream, asio::buffer(wire), use_tuple);
    } else if (options.body_delay.count() > 0) {
        http::response_serializer<http::string_body> serializer(res);
        (void)co_await http::async_write_header(stream, serializer, use_tuple);
        asio::steady_timer delay(co_await asio::this_coro::executor, options.body_delay);
        (void)co_await delay.async_wait(use_tuple);
        (void)co_await http::async_write(stream, serializer, use_tuple);
    } else {
        (void)co_await http::async_write(stream, res, use_tuple);
    }
    if (options.shutdown_delay.count() > 0) {
        if (options.body_mode != BodyMode::CloseDelimited && options.body_mode != BodyMode::Truncated) {
            // 본문이 끝난 클라이언트의 종료 요청을 받은 뒤 지연한다. 본문 소비 시간을 종료 지연에 섞지 않는다.
            std::array<char, 1> pending{};
            (void)co_await stream.async_read_some(asio::buffer(pending), use_tuple);
        }
        asio::steady_timer delay(co_await asio::this_coro::executor, options.shutdown_delay);
        (void)co_await delay.async_wait(use_tuple);
    }
    if (options.shutdown_mode == ShutdownMode::Notify) {
        (void)co_await stream.async_shutdown(use_tuple);
    }
}

asio::awaitable<void> accept_loop(std::shared_ptr<MockProvider::State> state) {
    for (;;) {
        auto [ec, socket] = co_await state->acceptor.async_accept(use_tuple);
        if (ec == asio::error::operation_aborted || !state->acceptor.is_open()) {
            co_return;
        }
        if (!ec) {
            ++state->accepted;
            asio::co_spawn(state->acceptor.get_executor(), session(state, std::move(socket)), asio::detached);
        }
    }
}

// 질문 속 첫 token(없으면 빈 값).
std::string first_token(const std::string& text) {
    const auto open = text.find(prompt_airlock::core::token_open);
    if (open == std::string::npos) {
        return {};
    }
    const auto close = text.find(prompt_airlock::core::token_close, open);
    return close == std::string::npos ? std::string() : text.substr(open, close + prompt_airlock::core::token_close.size() - open);
}

// 시연 답. 질문에 표시어가 있으면 게이트웨이가 막아야 하는 답을 일부러 만든다.
//   [링크] → 질문의 첫 token 을 링크 주소에 넣는다(ADR 0017 8: 응답 거절)
//   [변형] → 첫 token 의 마지막 글자를 바꿔 되풀이한다(복원하지 않고 응답 거절)
//   그 밖 → 질문을 그대로 인용한다(token 이 그대로 돌아와 게이트웨이가 복원)
std::string answer_text(const std::string& question) {
    const std::string token = first_token(question);
    if (!token.empty() && question.find("[링크]") != std::string::npos) {
        return "자료는 [여기](https://example.org/view?ref=" + token + ") 에 있습니다.";
    }
    if (!token.empty() && question.find("[변형]") != std::string::npos) {
        std::string changed = token;
        char& last = changed[changed.size() - prompt_airlock::core::token_close.size() - 1];
        last = last == 'A' ? 'B' : 'A';  // token 문자 집합 안에서 한 글자만 바꾼다
        return "확인했습니다. " + changed + " 님께 전달하겠습니다.";
    }
    return "받은 질문: " + question;
}

}  // namespace

std::string make_answer(const std::string& request_body) {
    const json request = json::parse(request_body, nullptr, /*allow_exceptions=*/false);
    const std::string question = request.is_object() ? last_user_text(request) : std::string();
    const json answer = {
        {"id", "mock-1"},
        {"object", "chat.completion"},
        {"model", request.is_object() ? request.value("model", "") : ""},
        {"choices", json::array({{{"index", 0},
                                  {"message", {{"role", role_name(MessageRole::Model)}, {"content", answer_text(question)}}},
                                  {"finish_reason", "stop"}}})},
        {"usage", {{"prompt_tokens", 0}, {"completion_tokens", 0}, {"total_tokens", 0}}},
    };
    return answer.dump();
}

MockProvider::MockProvider(asio::io_context& io, asio::ssl::context& tls, const tcp::endpoint& endpoint,
                           MockOptions options)
    : state_(std::make_shared<State>(io, tls, endpoint, std::move(options))) {}

void MockProvider::start() { asio::co_spawn(state_->acceptor.get_executor(), accept_loop(state_), asio::detached); }

void MockProvider::stop() {
    asio::post(state_->acceptor.get_executor(), [state = state_] {
        beast::error_code ignored;
        state->acceptor.close(ignored);
    });
}

tcp::endpoint MockProvider::local_endpoint() const { return state_->acceptor.local_endpoint(); }

std::size_t MockProvider::connections() const { return state_->accepted; }

std::vector<std::string> MockProvider::received() const {
    std::scoped_lock lock(state_->mutex);
    return state_->bodies;
}

}  // namespace pa_mock
