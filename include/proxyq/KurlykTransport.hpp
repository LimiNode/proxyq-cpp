#pragma once

#include <proxyq/types.hpp>

#include <kurlyk.hpp>
#include <curl/curl.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <future>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace proxyq {

    /// \brief Explicit endpoint and method allowed by the local fixture owner.
    struct LocalEndpoint {
        Endpoint kind;
        std::string id;
        std::string url;
        Method method;
    };

    /// \brief Local-only adapter for Kurlyk 1.2.1. The host must drive Kurlyk independently.
    class KurlykTransport final {
    public:
        KurlykTransport(ProxyConfig profile, std::uint16_t proxy_port,
                        std::vector<LocalEndpoint> endpoints, std::string ca_file = {})
            : m_profile(std::move(profile)), m_port(proxy_port), m_endpoints(std::move(endpoints)),
              m_ca_file(std::move(ca_file)) {
            if (!m_port || m_profile.id.empty() || !m_profile.enabled || !m_profile.revision)
                throw std::invalid_argument("Expected an enabled loopback profile");
            for (const auto& endpoint : m_endpoints) {
                if (endpoint.id.empty() || !local_url(endpoint.url))
                    throw std::invalid_argument("Expected a loopback HTTP(S) fixture");
            }
        }

        /// \brief Issue one bounded request. Never fall back to a direct request.
        Reply operator()(const Request& request) const {
            Reply reply(request);
            if (!allowed(request)) {
                reply.observation.failure = FailureKind::Unavailable;
                return reply;
            }
            if (request.cancelled()) {
                reply.observation.failure = FailureKind::Cancelled;
                return reply;
            }
            using Clock = std::chrono::steady_clock;
            const auto deadline = Clock::now() + request.timeout;
            auto native = make_request(request);
            const auto id = native->request_id;
            auto completion = std::make_shared<std::promise<kurlyk::HttpResponsePtr>>();
            auto future = completion->get_future();
            const auto accepted = kurlyk::submit_http_request(std::move(native),
                [completion](kurlyk::HttpResponsePtr response) {
                    if (response && !response->ready) return;
                    completion->set_value(std::move(response));
                });
            if (!accepted) {
                reply.observation.failure = FailureKind::Unavailable;
                return reply;
            }

            // Only the promise crosses the native callback boundary. A late terminal
            // response cannot reach a destroyed service, report or cancellation token.
            while (true) {
                const auto now = Clock::now();
                if (request.cancelled() || now >= deadline) {
                    kurlyk::try_cancel_request_by_id(id);
                    reply.observation.failure = request.cancelled() ?
                        FailureKind::Cancelled : FailureKind::Timeout;
                    return reply;
                }
                const auto next = now + std::chrono::milliseconds(5);
                if (future.wait_until(next < deadline ? next : deadline) == std::future_status::ready) break;
            }
            auto response = future.get();
            if (!response) reply.observation.failure = FailureKind::Unavailable;
            else transfer(*response, reply);
            return reply;
        }

    private:
        static bool local_url(std::string_view url) {
            constexpr std::string_view http = "http://127.0.0.1:";
            constexpr std::string_view https = "https://127.0.0.1:";
            if (url.substr(0, http.size()) == http) url.remove_prefix(http.size());
            else if (url.substr(0, https.size()) == https) url.remove_prefix(https.size());
            else return false;
            const auto slash = url.find('/');
            if (slash == std::string_view::npos ||
                url.find_first_of(" \t\r\n\\#@") != std::string_view::npos ||
                url.find('\0') != std::string_view::npos) return false;
            unsigned port = 0;
            const auto parsed = std::from_chars(url.data(), url.data() + slash, port);
            return parsed.ec == std::errc{} && parsed.ptr == url.data() + slash && port > 0 && port <= 65535;
        }

        bool allowed(const Request& req) const {
            if (req.id.profile_id != m_profile.id || req.id.profile_revision != m_profile.revision ||
                !req.max_body_bytes || req.max_body_bytes > 1024 * 1024 ||
                req.timeout.count() <= 0 || req.timeout > std::chrono::minutes(1)) return false;
            return std::any_of(m_endpoints.begin(), m_endpoints.end(), [&](const LocalEndpoint& endpoint) {
                return req.id.endpoint == endpoint.kind && req.id.endpoint_id == endpoint.id &&
                    req.url == endpoint.url && req.id.method == endpoint.method;
            });
        }

        std::unique_ptr<kurlyk::HttpRequest> make_request(const Request& req) const {
            auto native = std::make_unique<kurlyk::HttpRequest>();
            native->request_id = kurlyk::generate_request_id();
            native->url = req.url;
            native->head_only = req.id.method == Method::Head;
            native->method = native->head_only ? "HEAD" : "GET";
            native->set_proxy("127.0.0.1", m_port, kurlyk::ProxyType::PROXY_HTTP);
            native->proxy_tunnel = req.url.compare(0, 8, "https://") == 0;
            native->follow_location = false;
            native->max_redirects = 0;
            native->retry_attempts = 0;
            native->ca_file = m_ca_file;
            native->timeout = static_cast<long>(std::chrono::ceil<std::chrono::seconds>(req.timeout).count());
            native->connect_timeout = native->timeout;
            native->max_response_body_bytes = req.max_body_bytes;
            native->max_receive_memory_bytes = req.max_body_bytes * 4 + 128 * 1024;
            return native;
        }

        static FailureKind native_failure(const std::error_code& error) {
            using kurlyk::utils::ClientError;
            using kurlyk::utils::make_error_code;
            if (!error || kurlyk::utils::is_http_error(error)) return FailureKind::None;
            if (error == make_error_code(ClientError::ResponseTooLarge) ||
                error == make_error_code(ClientError::ReceiveMemoryLimitExceeded)) return FailureKind::TooLarge;
            if (error == make_error_code(ClientError::CancelledByUser)) return FailureKind::Cancelled;
            if (error == make_error_code(CURLE_OPERATION_TIMEDOUT)) return FailureKind::Timeout;
            if (error == make_error_code(CURLE_COULDNT_RESOLVE_HOST) ||
                error == make_error_code(CURLE_COULDNT_RESOLVE_PROXY)) return FailureKind::Dns;
            if (error == make_error_code(CURLE_PEER_FAILED_VERIFICATION) ||
                error == make_error_code(CURLE_SSL_CACERT_BADFILE) ||
                error == make_error_code(CURLE_SSL_CONNECT_ERROR)) return FailureKind::Tls;
            return FailureKind::Unavailable;
        }

        static std::optional<std::chrono::microseconds> time_value(double seconds) {
            if (!std::isfinite(seconds) || seconds < 0 || seconds > 86400) return {};
            return std::chrono::microseconds(std::llround(seconds * 1000000));
        }

        static std::optional<std::chrono::seconds> retry_delay(const std::string& value) {
            unsigned delay = 0;
            const auto end = value.data() + value.size();
            const auto result = std::from_chars(value.data(), end, delay);
            if (result.ec == std::errc{} && result.ptr == end)
                return std::chrono::seconds(delay);
            const auto date = curl_getdate(value.c_str(), nullptr);
            if (date == static_cast<std::time_t>(-1)) return {};
            const double seconds = std::difftime(date, std::time(nullptr));
            return std::chrono::seconds(static_cast<long>(std::clamp(seconds, 1.0, 86400.0)));
        }

        static void transfer(kurlyk::HttpResponse& response, Reply& reply) {
            auto& out = reply.observation;
            // HTTP success and proxy configuration prove neither routing nor connection reuse.
            out.transport = TransportState::Unknown;
            out.failure = native_failure(response.error_code);
            out.timings.total = time_value(response.total_time);
            if (response.connect_time > 0) out.timings.connect = time_value(response.connect_time);
            if (response.appconnect_time > 0) out.timings.tls = time_value(response.appconnect_time);
            if (out.failure != FailureKind::None) return; // Kurlyk may synthesize 451/499 on transport errors.
            out.status_code = response.status_code;
            out.timings.ttfb = time_value(response.starttransfer_time);
            if (response.status_code == 429) {
                const auto header = response.headers.find("Retry-After");
                if (header != response.headers.end()) out.retry_after = retry_delay(header->second);
            }
            reply.body = std::move(response.content);
        }

        ProxyConfig m_profile;
        std::uint16_t m_port;
        std::vector<LocalEndpoint> m_endpoints;
        std::string m_ca_file;
    };

} // namespace proxyq
