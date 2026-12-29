#pragma once

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace proxyq {

    enum class CheckMode { Single, Auto, CrossCheck };
    enum class IpRequirement { Address, AddressAndCountry };
    enum class IpStatus { Disabled, Insufficient, Complete, Conflict };
    enum class Disagreement { Address, Country };
    enum class TransportState { Unknown, Direct, Used };
    enum class Connection { Unknown, Fresh, Reused };
    enum class Endpoint { Target, Provider };
    enum class Method { Head, Get };
    enum class AddressFamily { Unknown, IPv4, IPv6 };
    enum class SeriesStatus { Completed, Disabled, InvalidPlan, Busy, Cancelled, Stopped };
    enum class FailureKind {
        None, Unavailable, Timeout, Dns, Tls, Cancelled, WrongRequest, UnverifiedRoute,
        ProxyAuthentication, Unauthorized, Forbidden, RateLimited, Redirect, MethodNotAllowed,
        HttpError, TooLarge, InvalidResponse, MissingData
    };

    /// \brief Reference to a profile owned by the host. Change revision when its route changes.
    struct ProxyConfig {
        std::string id;
        std::uint64_t revision = 1;
        bool enabled = true;
    };

    /// \brief Policy for one approved endpoint. A fallback GET consumes a separate attempt.
    struct TargetConfig {
        std::string id;
        std::string url;
        Method method = Method::Head;
        std::vector<long> expected_statuses{200};
        bool allow_get_after_405 = false;
        std::size_t max_body_bytes = 64 * 1024;
        std::chrono::milliseconds timeout{5000};
    };

    /// \brief Geography is valid only for this address in this observation.
    struct IpInfo {
        std::string address;
        std::string country;
        std::string city;
        std::string asn;
        AddressFamily family = AddressFamily::Unknown;
    };

    /// \brief A malformed document differs from a valid document missing requested data.
    struct ParsedIp {
        IpInfo info;
        FailureKind failure = FailureKind::None;
    };

    using Parser = std::function<ParsedIp(std::string_view)>;

    /// \brief Name the independent operator explicitly, including for different URLs of one service.
    struct ProviderConfig {
        std::string id;
        std::string url;
        std::string operator_id;
        Parser parse;
        std::chrono::milliseconds min_interval{0};
        std::chrono::milliseconds cooldown{1000};
        std::size_t max_body_bytes = 16 * 1024;
        std::chrono::milliseconds timeout{5000};
    };

    /// \brief An empty source list or a zero provider budget disables IP checks.
    struct CheckPlan {
        ProxyConfig proxy;
        std::optional<TargetConfig> target;
        std::vector<ProviderConfig> providers;
        CheckMode mode = CheckMode::Auto;
        IpRequirement required = IpRequirement::Address;
        std::string single_provider_id;
        std::size_t target_budget = 2;
        std::size_t provider_budget = 4;
    };

    /// \brief Immutable correlation fields copied from a single submitted request.
    struct RequestId {
        std::uint64_t generation = 0;
        std::size_t attempt = 0;
        std::string profile_id;
        std::uint64_t profile_revision = 0;
        Endpoint endpoint = Endpoint::Target;
        std::string endpoint_id;
        Method method = Method::Head;
        std::uint64_t request_id = 0;

        bool operator==(const RequestId& other) const {
            return request_id == other.request_id && generation == other.generation &&
                attempt == other.attempt &&
                profile_id == other.profile_id && profile_revision == other.profile_revision &&
                endpoint == other.endpoint && endpoint_id == other.endpoint_id && method == other.method;
        }
    };

    /// \brief The transport receives only one URL, with no headers or body from another request.
    struct Request {
        RequestId id;
        std::string url;
        std::size_t max_body_bytes;
        std::chrono::milliseconds timeout;
        std::shared_ptr<const std::atomic<bool>> cancellation;

        bool cancelled() const noexcept { return cancellation && cancellation->load(); }
    };

    /// \brief Durations are cumulative from request start. Zero and unavailable are different.
    struct Timings {
        std::optional<std::chrono::microseconds> connect;
        std::optional<std::chrono::microseconds> tls;
        std::optional<std::chrono::microseconds> ttfb;
        std::optional<std::chrono::microseconds> total;
    };

    /// \brief One attempt. No URLs, response bodies, headers or access data are retained.
    struct HttpObservation {
        RequestId id;
        TransportState transport = TransportState::Unknown;
        Connection connection = Connection::Unknown;
        FailureKind failure = FailureKind::None;
        long status_code = 0;
        Timings timings;
        std::optional<std::chrono::seconds> retry_after;
        IpInfo ip;
        std::chrono::system_clock::time_point observed_at{};

        bool success() const noexcept {
            return transport == TransportState::Used && failure == FailureKind::None &&
                status_code >= 200 && status_code < 300;
        }
    };

    /// \brief Transient response. An adapter may supply parsed IP data or a bounded parser input.
    struct Reply {
        HttpObservation observation;
        std::string body;

        explicit Reply(const Request& request) { observation.id = request.id; }
    };

    using Transport = std::function<Reply(const Request&)>;

    /// \brief Route evidence is independent of endpoint status or available geography.
    struct RouteSummary {
        std::size_t used = 0;
        std::size_t direct = 0;
        std::size_t unknown = 0;
        bool authentication_required = false;
    };

    /// \brief A paused endpoint consumes no attempt. The caller can display its remaining delay.
    struct Pause {
        Endpoint endpoint;
        std::string id;
        std::chrono::milliseconds remaining;
    };

    /// \brief One series with independent target and IP results in order of submission.
    struct DiagnosticReport {
        std::uint64_t generation = 0;
        SeriesStatus status = SeriesStatus::Completed;
        RouteSummary route;
        std::vector<HttpObservation> target_results;
        std::vector<HttpObservation> provider_results;
        std::vector<Pause> paused;
        IpStatus ip_status = IpStatus::Disabled;
        std::vector<Disagreement> discrepancies;
    };

    /// \brief Accumulated endpoint availability across profiles for the life of a service.
    struct EndpointStats {
        std::size_t attempts = 0;
        std::size_t successes = 0;
        std::size_t rate_limits = 0;
    };

} // namespace proxyq
