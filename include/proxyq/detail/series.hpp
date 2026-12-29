#pragma once

#include <proxyq/detail/evidence.hpp>
#include <proxyq/types.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace proxyq::detail {

    using Clock = std::chrono::steady_clock;
    using EndpointKey = std::pair<Endpoint, std::string>;

    struct EndpointState {
        EndpointStats stats;
        Clock::time_point next_start{};
    };

    /// \brief Shared by admitted work. No callback is invoked or destroyed under the state mutex.
    struct ServiceState {
        std::mutex mutex;
        std::condition_variable idle;
        std::shared_ptr<const Transport> transport;
        std::uint64_t generation = 0;
        bool stopped = false;
        std::size_t capacity;
        std::map<std::uint64_t, std::shared_ptr<std::atomic<bool>>> active;
        std::map<EndpointKey, EndpointState> endpoints;
        std::deque<HttpObservation> history;

        void cancel_all_locked() {
            for (auto& entry : active) entry.second->store(true);
        }
    };

    inline bool valid_plan(const CheckPlan& plan) {
        if (plan.proxy.id.empty() || !plan.proxy.revision) return false;
        const auto valid_endpoint = [](const auto& cfg) {
            return !cfg.id.empty() && !cfg.url.empty() && cfg.max_body_bytes > 0 &&
                cfg.timeout.count() > 0 && cfg.timeout <= std::chrono::minutes(1);
        };
        if (plan.target && plan.target_budget &&
            (!valid_endpoint(*plan.target) || plan.target->expected_statuses.empty())) return false;
        if (!plan.provider_budget) return true;
        if (plan.providers.size() > 32) return false;
        std::set<std::string> ids;
        for (const auto& provider : plan.providers) {
            if (!valid_endpoint(provider) || provider.operator_id.empty() ||
                !ids.insert(provider.id).second || provider.min_interval.count() < 0 ||
                provider.cooldown.count() < 0 || provider.min_interval > std::chrono::hours(24) ||
                provider.cooldown > std::chrono::hours(24)) return false;
        }
        return plan.mode != CheckMode::Single || plan.single_provider_id.empty() ||
            ids.count(plan.single_provider_id) != 0;
    }

    /// \brief A series owns its inputs and token before asynchronous dispatch.
    class Series final {
    public:
        Series(std::shared_ptr<ServiceState> state, CheckPlan plan)
            : m_state(std::move(state)), m_plan(std::move(plan)) {
            const bool valid = valid_plan(m_plan);
            std::lock_guard<std::mutex> guard(m_state->mutex);
            m_report.generation = ++m_state->generation;
            if (m_state->stopped) m_report.status = SeriesStatus::Stopped;
            else if (!m_plan.proxy.enabled) m_report.status = SeriesStatus::Disabled;
            else if (!valid) m_report.status = SeriesStatus::InvalidPlan;
            else if (m_state->active.size() >= m_state->capacity) m_report.status = SeriesStatus::Busy;
            else {
                m_transport = m_state->transport;
                m_state->active.emplace(m_report.generation, m_cancel);
                m_active = true;
            }
        }

        Series(const Series&) = delete;
        Series& operator=(const Series&) = delete;
        ~Series() { finish(); } // Also return a slot if worker launch fails.

        std::uint64_t generation() const noexcept { return m_report.generation; }
        bool admitted() const noexcept { return m_active; }

        DiagnosticReport run() {
            if (m_active) {
                if (m_plan.target && m_plan.target_budget) check_target(*m_plan.target);
                if (m_plan.provider_budget && !m_plan.providers.empty()) collect_ip();
                finish();
            }
            return std::move(m_report);
        }

    private:
        void finish() {
            if (!m_active) return;
            {
                std::lock_guard<std::mutex> guard(m_state->mutex);
                if (m_cancel->load()) m_report.status = SeriesStatus::Cancelled;
                m_state->active.erase(m_report.generation);
                m_active = false;
            }
            m_state->idle.notify_all();
        }

        bool done() const { return m_cancel->load() || m_report.route.authentication_required; }

        /// \brief Reserve a start under the same lock used by concurrent series.
        bool reserve(const EndpointKey& key, std::chrono::milliseconds interval) {
            std::lock_guard<std::mutex> guard(m_state->mutex);
            if (done()) return false;
            auto& endpoints = m_state->endpoints;
            if (endpoints.size() >= 128 && !endpoints.count(key)) {
                m_report.status = SeriesStatus::Busy;
                return false;
            }
            auto& endpoint = endpoints[key];
            const auto now = Clock::now();
            if (now < endpoint.next_start) {
                m_report.paused.push_back({key.first, key.second,
                    std::chrono::ceil<std::chrono::milliseconds>(endpoint.next_start - now)});
                return false;
            }
            endpoint.next_start = now + interval;
            ++endpoint.stats.attempts;
            return true;
        }

        void record(const EndpointKey& key, const HttpObservation& sample,
                    std::chrono::milliseconds cooldown) {
            auto& endpoint = m_state->endpoints.at(key);
            auto& stats = endpoint.stats;
            if (sample.success()) ++stats.successes;
            if (sample.status_code == 429) {
                ++stats.rate_limits;
                const auto wait = std::clamp(sample.retry_after.value_or(std::chrono::seconds(60)),
                    std::chrono::seconds(1), std::chrono::seconds(86400));
                if (cooldown < wait) cooldown = wait;
            }
            if (!sample.success()) {
                const auto until = Clock::now() + cooldown;
                if (until > endpoint.next_start) endpoint.next_start = until;
            }
            auto& history = m_state->history;
            history.push_back(sample);
            if (history.size() > 256) history.pop_front();
            auto& route = m_report.route;
            if (sample.transport == TransportState::Used) {
                ++route.used;
                if (sample.failure == FailureKind::ProxyAuthentication) route.authentication_required = true;
            } else if (sample.transport == TransportState::Direct) ++route.direct;
            else ++route.unknown;
        }

        bool attempt(const TargetConfig* target, const ProviderConfig* provider, Method method) {
            const EndpointKey key = target ? EndpointKey{Endpoint::Target, target->id}
                                           : EndpointKey{Endpoint::Provider, provider->id};
            if (!reserve(key, provider ? provider->min_interval : std::chrono::milliseconds(0))) return false;
            const auto& proxy = m_plan.proxy;
            // Local generation numbers can coincide in two services using the same transport.
            static std::atomic<std::uint64_t> next_id{1};
            Request request{{generation(), ++m_attempt, proxy.id, proxy.revision, key.first, key.second, method,
                             next_id.fetch_add(1, std::memory_order_relaxed)},
                target ? target->url : provider->url, target ? target->max_body_bytes : provider->max_body_bytes,
                target ? target->timeout : provider->timeout, m_cancel};
            Reply reply(request);
            if (done()) return false;
            try {
                if (*m_transport) reply = (*m_transport)(request);
                else reply.observation.failure = FailureKind::Unavailable;
            } catch (...) {
                reply.observation.failure = FailureKind::Unavailable;
            }
            if (done()) return false;
            auto sample = evaluate(request, std::move(reply), target, provider);
            // Cancellation and acceptance of a completed attempt have a single ordering point.
            std::lock_guard<std::mutex> guard(m_state->mutex);
            if (done()) return false;
            record(key, sample, provider ? provider->cooldown : std::chrono::milliseconds(0));
            auto& rows = target ? m_report.target_results : m_report.provider_results;
            rows.push_back(std::move(sample));
            return true;
        }

        void check_target(const TargetConfig& target) {
            if (!attempt(&target, nullptr, target.method)) return;
            if (target.method == Method::Head && target.allow_get_after_405 && m_plan.target_budget > 1 &&
                m_report.target_results.back().transport != TransportState::Direct &&
                m_report.target_results.back().failure == FailureKind::MethodNotAllowed)
                attempt(&target, nullptr, Method::Get);
        }

        void collect_ip() {
            m_report.ip_status = IpStatus::Insufficient;
            std::set<std::string> operators;
            std::set<std::string> urls;
            for (const auto& provider : m_plan.providers) {
                if (done() || m_report.provider_results.size() >= m_plan.provider_budget) break;
                if (m_plan.mode == CheckMode::Single && !m_plan.single_provider_id.empty() &&
                    provider.id != m_plan.single_provider_id) continue;
                if (m_plan.mode == CheckMode::CrossCheck &&
                    (operators.count(provider.operator_id) || urls.count(provider.url))) continue;
                if (attempt(nullptr, &provider, Method::Get)) {
                    const auto& sample = m_report.provider_results.back();
                    if (m_plan.mode == CheckMode::CrossCheck) {
                        operators.insert(provider.operator_id);
                        urls.insert(provider.url);
                    } else if (sufficient(sample, m_plan.required)) {
                        m_report.ip_status = IpStatus::Complete;
                        break;
                    }
                }
                if (m_plan.mode == CheckMode::Single) break;
            }
            if (m_plan.mode == CheckMode::CrossCheck) compare_ip(m_report, m_plan.required);
        }

        std::shared_ptr<ServiceState> m_state;
        CheckPlan m_plan;
        std::shared_ptr<const Transport> m_transport;
        std::shared_ptr<std::atomic<bool>> m_cancel = std::make_shared<std::atomic<bool>>(false);
        DiagnosticReport m_report;
        std::size_t m_attempt = 0;
        bool m_active = false;
    };

} // namespace proxyq::detail
