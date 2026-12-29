#include "check.hpp"

#include <chrono>
#include <vector>

int main() {
    return fixture::run([] {
        using std::chrono::milliseconds;
        using std::chrono::seconds;
        const auto now = std::chrono::system_clock::now();
        const proxyq::SampleGroup key{"site", proxyq::Method::Head, proxyq::Connection::Fresh};
        std::vector<proxyq::HttpObservation> history;
        proxyq::HttpObservation row;
        row.id.profile_id = "one";
        row.id.endpoint_id = key.target_id;
        row.connection = key.connection;
        row.observed_at = now - seconds(10);
        row.transport = proxyq::TransportState::Used;
        row.status_code = 200;
        history.push_back(row);
        const auto missing = proxyq::summarize(history, key, now, seconds(10));
        CHECK(missing.size() == 1 && missing[0].successes == 1 && !missing[0].median_ttfb);
        row.timings.ttfb = milliseconds(0);
        history.push_back(row);
        row.timings.ttfb = milliseconds(12);
        history.push_back(row);
        row.id.profile_id = "two";
        row.timings.ttfb = milliseconds(1);
        history.push_back(row);
        row.failure = proxyq::FailureKind::Timeout;
        history.push_back(row);
        row = history.front();
        row.id.endpoint_id = "api";
        history.push_back(row);
        row = history.front();
        row.id.method = proxyq::Method::Get;
        history.push_back(row);
        row = history.front();
        row.connection = proxyq::Connection::Reused;
        history.push_back(row);
        row = history.front();
        row.id.endpoint = proxyq::Endpoint::Provider;
        history.push_back(row);
        const auto ranked = proxyq::rank_targets(history, key, now, seconds(10));
        CHECK(ranked.size() == 2 && ranked[0].profile_id == "one" && ranked[0].attempts == 3);
        CHECK(ranked[0].measured == 2 && ranked[0].median_ttfb == milliseconds(6) && !ranked[0].p95_ttfb);
        CHECK(ranked[0].oldest_age == seconds(10));
        CHECK(ranked[1].availability() == 0.5 && ranked[1].median_ttfb == milliseconds(1));
        CHECK(proxyq::rank_targets(history, key, now + milliseconds(1), seconds(10)).empty());
        history.clear();
        row = {};
        row.id.endpoint_id = key.target_id;
        row.transport = proxyq::TransportState::Used;
        row.status_code = 200;
        row.observed_at = now;
        row.connection = proxyq::Connection::Fresh;
        for (int i = 20; i > 0; --i) {
            row.timings.ttfb = milliseconds(i);
            history.push_back(row);
        }
        const auto long_run = proxyq::summarize(history, key, now, seconds(30));
        CHECK(long_run.at(0).measured == 20 && long_run.at(0).p95_ttfb == milliseconds(19));
        row.connection = proxyq::Connection::Unknown;
        history.push_back(row);
        CHECK(proxyq::rank_targets(history, {key.target_id, key.method, row.connection}, now, seconds(30)).empty());
    });
}
