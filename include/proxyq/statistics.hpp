#pragma once

#include <proxyq/types.hpp>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace proxyq {

    /// \brief Select a comparable set. Use distinct target IDs for different URLs or success policies.
    struct SampleGroup {
        std::string target_id;
        Method method;
        Connection connection;
    };

    /// \brief Availability uses every attempt. Percentiles use only successful, measured samples.
    struct TargetSummary {
        std::string profile_id;
        std::uint64_t profile_revision = 0;
        std::size_t attempts = 0;
        std::size_t successes = 0;
        std::size_t measured = 0;
        std::optional<std::chrono::microseconds> median_ttfb;
        std::optional<std::chrono::microseconds> p95_ttfb;
        std::chrono::system_clock::duration oldest_age{};

        double availability() const noexcept {
            return attempts ? static_cast<double>(successes) / static_cast<double>(attempts) : 0.0;
        }
    };

    /// \brief Summarize one time window without mixing profiles, methods or connection conditions.
    inline std::vector<TargetSummary> summarize(
        const std::vector<HttpObservation>& history, const SampleGroup& group,
        std::chrono::system_clock::time_point now, std::chrono::seconds window) {
        struct Bucket {
            TargetSummary summary;
            std::vector<std::chrono::microseconds> samples;
        };
        std::map<std::pair<std::string, std::uint64_t>, Bucket> buckets;
        for (const auto& item : history) {
            const auto& id = item.id;
            if (id.endpoint != Endpoint::Target || id.endpoint_id != group.target_id ||
                id.method != group.method || item.connection != group.connection ||
                item.observed_at > now || now - item.observed_at > window) continue;
            auto& bucket = buckets[{id.profile_id, id.profile_revision}];
            auto& row = bucket.summary;
            row.profile_id = id.profile_id;
            row.profile_revision = id.profile_revision;
            ++row.attempts;
            if (now - item.observed_at > row.oldest_age) row.oldest_age = now - item.observed_at;
            if (item.success()) {
                ++row.successes;
                if (item.timings.ttfb) bucket.samples.push_back(*item.timings.ttfb);
            }
        }
        std::vector<TargetSummary> rows;
        for (auto& entry : buckets) {
            auto& row = entry.second.summary;
            auto& values = entry.second.samples;
            std::sort(values.begin(), values.end());
            const auto n = row.measured = values.size();
            if (n) {
                const auto left = values[(n - 1) / 2];
                row.median_ttfb = left + (values[n / 2] - left) / 2;
                if (n >= 20) row.p95_ttfb = values[n - n / 20 - 1];
            }
            rows.push_back(row);
        }
        return rows;
    }

    /// \brief Rank confirmed candidates for one target only. Unknown reuse cannot support a comparison.
    inline std::vector<TargetSummary> rank_targets(
        const std::vector<HttpObservation>& history, const SampleGroup& group,
        std::chrono::system_clock::time_point now, std::chrono::seconds window) {
        if (group.connection == Connection::Unknown) return {};
        auto rows = summarize(history, group, now, window);
        rows.erase(std::remove_if(rows.begin(), rows.end(), [](const TargetSummary& row) {
            return row.successes == 0;
        }), rows.end());
        std::stable_sort(rows.begin(), rows.end(), [](const TargetSummary& a, const TargetSummary& b) {
            if (a.availability() != b.availability()) return a.availability() > b.availability();
            if (!a.median_ttfb || !b.median_ttfb) return a.median_ttfb && !b.median_ttfb;
            return *a.median_ttfb < *b.median_ttfb;
        });
        return rows;
    }

} // namespace proxyq
