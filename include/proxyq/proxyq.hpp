#pragma once
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace proxyq {

enum class CheckMode { Single, Auto, CrossCheck };
enum class TransportState { Used, Direct, Unknown };
enum class FailureKind { None, Timeout, Unavailable, HttpError, InvalidResponse, MissingData, Cancelled };

enum class AddressFamily { Unknown, IPv4, IPv6 };

struct ProxyConfig {
    std::string id;
    std::string server;
    std::string authentication;
    bool enabled = true;
};

struct TargetConfig {
    std::string id;
    std::string url;
    std::string method = "HEAD";
    std::vector<long> expected_statuses{200};
    bool allow_get_after_405 = false;
    std::size_t max_body_bytes = 64 * 1024;
};

struct ProviderConfig {
    std::string id;
    std::string url;
    std::chrono::milliseconds cooldown{0};
    std::size_t max_body_bytes = 16 * 1024;
};

struct HttpObservation {
    std::string source_id;
    std::string target_id;
    TransportState transport = TransportState::Unknown;
    FailureKind failure = FailureKind::None;
    long status_code = 0;
    std::string external_ip;
    AddressFamily family = AddressFamily::Unknown;
    std::string country;
    std::string city;
    std::string asn;
    std::chrono::milliseconds connect_latency{0};
    std::chrono::milliseconds ttfb{0};
    std::chrono::milliseconds total_latency{0};
    std::chrono::system_clock::time_point observed_at{};
    std::size_t attempt = 0;

    bool transport_ok() const { return transport == TransportState::Used && failure == FailureKind::None; }
    bool target_ok(const TargetConfig& target) const {
        return transport_ok() && std::find(target.expected_statuses.begin(), target.expected_statuses.end(), status_code) != target.expected_statuses.end();
    }
};

struct ProviderResult {
    ProviderConfig provider;
    std::optional<HttpObservation> observation;
    FailureKind failure = FailureKind::None;
};

struct TargetSummary {
    std::string target_id;
    std::size_t attempts = 0;
    std::size_t successes = 0;
    std::vector<std::chrono::milliseconds> ttfb_samples;
    std::optional<std::chrono::milliseconds> median_ttfb() const {
        if (ttfb_samples.empty()) return std::nullopt;
        auto values = ttfb_samples;
        std::sort(values.begin(), values.end());
        return values[(values.size() - 1) / 2];
    }
};

struct DiagnosticReport {
    std::uint64_t generation = 0;
    std::vector<ProviderResult> provider_results;
    std::map<std::string, TargetSummary> targets;
    std::vector<std::string> discrepancies;
    bool cancelled = false;
};

struct Request {
    ProxyConfig proxy;
    std::optional<TargetConfig> target;
    ProviderConfig provider;
    std::uint64_t generation = 0;
};

using Transport = std::function<HttpObservation(const Request&)>;

class ProxyService {
public:
    explicit ProxyService(Transport transport = {}) : transport_(std::move(transport)) {}
    ProxyService(const ProxyService&) = delete;
    ProxyService& operator=(const ProxyService&) = delete;

    void set_transport(Transport transport) {
        std::lock_guard<std::mutex> lock(mutex_);
        transport_ = std::move(transport);
    }

    std::uint64_t begin_series() {
        std::lock_guard<std::mutex> lock(mutex_);
        ++generation_;
        cancelled_.store(false);
        return generation_;
    }

    void cancel() noexcept { cancelled_.store(true); }
    bool cancelled() const noexcept { return cancelled_.load(); }

    DiagnosticReport check(const ProxyConfig& proxy, const TargetConfig& target,
                           const std::vector<ProviderConfig>& providers,
                           CheckMode mode = CheckMode::Auto,
                           std::size_t max_attempts = 1) {
        const auto generation = begin_series();
        DiagnosticReport report;
        report.generation = generation;
        if (!proxy.enabled || providers.empty() || max_attempts == 0) return report;

        std::vector<ProviderConfig> selected = providers;
        if (mode == CheckMode::Single) selected.resize(1);
        const auto now = std::chrono::system_clock::now();
        std::size_t attempts = 0;
        for (const auto& provider : selected) {
            if (cancelled_.load() || attempts >= max_attempts) break;
            ProviderResult result;
            result.provider = provider;
            Request request{proxy, target, provider, generation};
            try {
                if (!transport_) {
                    result.failure = FailureKind::Unavailable;
                } else {
                    auto observation = transport_(request);
                    observation.source_id = provider.id;
                    observation.target_id = target.id;
                    if (observation.observed_at.time_since_epoch().count() == 0) observation.observed_at = now;
                    result.failure = observation.failure;
                    result.observation = observation;
                    auto& summary = report.targets[target.id];
                    summary.target_id = target.id;
                    ++summary.attempts;
                    if (observation.target_ok(target)) {
                        ++summary.successes;
                        summary.ttfb_samples.push_back(observation.ttfb);
                    }
                }
            } catch (...) {
                result.failure = FailureKind::Unavailable;
            }
            report.provider_results.push_back(result);
            ++attempts;
            if (mode == CheckMode::Auto && result.observation && result.observation->target_ok(target)) break;
        }
        report.cancelled = cancelled_.load();
        if (mode == CheckMode::CrossCheck) build_discrepancies(report);
        return report;
    }

    std::future<DiagnosticReport> check_async(ProxyConfig proxy, TargetConfig target,
        std::vector<ProviderConfig> providers, CheckMode mode = CheckMode::Auto, std::size_t max_attempts = 1) {
        return std::async(std::launch::async, [this, proxy = std::move(proxy), target = std::move(target), providers = std::move(providers), mode, max_attempts]() {
            return check(proxy, target, providers, mode, max_attempts);
        });
    }

private:
    static void build_discrepancies(DiagnosticReport& report) {
        std::optional<std::string> ip;
        for (const auto& item : report.provider_results) {
            if (!item.observation || item.observation->external_ip.empty()) continue;
            if (!ip) ip = item.observation->external_ip;
            else if (*ip != item.observation->external_ip) report.discrepancies.push_back("providers reported different external IP addresses");
        }
    }
    mutable std::mutex mutex_;
    Transport transport_;
    std::uint64_t generation_ = 0;
    std::atomic<bool> cancelled_{false};
};

} // namespace proxyq
