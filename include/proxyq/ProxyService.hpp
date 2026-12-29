#pragma once

#include <proxyq/detail/series.hpp>
#include <proxyq/types.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace proxyq {

    /// \brief Generation is available immediately, before the worker makes its first call.
    struct Operation {
        std::uint64_t generation;
        std::future<DiagnosticReport> result;
    };

    /// \brief Bounded diagnostics for approved endpoints. The application owns the network runtime.
    class ProxyService final {
    public:
        explicit ProxyService(Transport transport = {}, std::size_t max_parallel = 2)
            : m_state(std::make_shared<detail::ServiceState>()) {
            if (!max_parallel || max_parallel > 16)
                throw std::invalid_argument("ProxyService capacity must be between 1 and 16");
            m_state->capacity = max_parallel;
            m_state->transport = std::make_shared<const Transport>(std::move(transport));
        }

        ProxyService(const ProxyService&) = delete;
        ProxyService& operator=(const ProxyService&) = delete;
        ~ProxyService() { stop(); }

        /// \brief Invalidate active work. Its callable stays alive until it returns.
        void set_transport(Transport transport) {
            auto next = std::make_shared<const Transport>(std::move(transport));
            std::lock_guard<std::mutex> guard(m_state->mutex);
            m_state->cancel_all_locked();
            m_state->transport.swap(next);
            m_state->history.clear();
        }

        DiagnosticReport check(CheckPlan plan) {
            return detail::Series(m_state, std::move(plan)).run();
        }

        /// \brief No pending queue. A rejected operation has an immediately ready future.
        Operation check_async(CheckPlan plan) {
            auto series = std::make_unique<detail::Series>(m_state, std::move(plan));
            const auto generation = series->generation();
            if (!series->admitted()) {
                std::promise<DiagnosticReport> ready;
                ready.set_value(series->run());
                return {generation, ready.get_future()};
            }
            return {generation, std::async(std::launch::async, [work = std::move(series)]() mutable {
                auto owned = std::move(work);
                return owned->run();
            })};
        }

        /// \brief Cancel only this generation. Accepted earlier observations remain in its report.
        bool cancel(std::uint64_t generation) {
            std::lock_guard<std::mutex> guard(m_state->mutex);
            const auto it = m_state->active.find(generation);
            if (it == m_state->active.end()) return false;
            it->second->store(true);
            return true;
        }

        /// \brief Cancel the current set of operations. Subsequent series receive fresh tokens.
        void cancel() {
            std::lock_guard<std::mutex> guard(m_state->mutex);
            m_state->cancel_all_locked();
        }

        /// \brief Terminal and nonblocking. Safe to call from an adapter or parser.
        void stop() {
            std::lock_guard<std::mutex> guard(m_state->mutex);
            m_state->stopped = true;
            m_state->cancel_all_locked();
        }

        /// \brief Wait externally for callbacks to return. Native cancellation can remain asynchronous.
        bool wait_idle(std::chrono::milliseconds timeout) const {
            std::unique_lock<std::mutex> lock(m_state->mutex);
            return m_state->idle.wait_for(lock, timeout, [&] { return m_state->active.empty(); });
        }

        EndpointStats stats(Endpoint endpoint, const std::string& id) const {
            std::lock_guard<std::mutex> guard(m_state->mutex);
            const auto it = m_state->endpoints.find({endpoint, id});
            return it == m_state->endpoints.end() ? EndpointStats{} : it->second.stats;
        }

        std::vector<HttpObservation> history() const {
            std::lock_guard<std::mutex> guard(m_state->mutex);
            return {m_state->history.begin(), m_state->history.end()};
        }

        /// \brief Read explicit, expiring evidence without creating a synthetic network attempt.
        std::optional<HttpObservation> cached_ip(const ProxyConfig& profile, const std::string& provider_id,
                                                std::chrono::seconds max_age) const {
            if (!profile.enabled || max_age.count() <= 0) return {};
            std::lock_guard<std::mutex> guard(m_state->mutex);
            const auto now = std::chrono::system_clock::now();
            const HttpObservation* latest = nullptr;
            for (const auto& row : m_state->history) {
                if (row.id.endpoint != Endpoint::Provider || row.id.endpoint_id != provider_id ||
                    row.id.profile_id != profile.id || row.id.profile_revision != profile.revision ||
                    !row.success() || row.observed_at > now || now - row.observed_at > max_age) continue;
                if (!latest || latest->id.generation < row.id.generation) latest = &row;
            }
            if (latest) return *latest;
            return {};
        }

    private:
        std::shared_ptr<detail::ServiceState> m_state;
    };

} // namespace proxyq
