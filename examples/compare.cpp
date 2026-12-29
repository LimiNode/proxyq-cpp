#include <proxyq/proxyq.hpp>

#include <chrono>
#include <iostream>
#include <string>

// Synthetic observations only. An application supplies its approved endpoint registry.
int main() {
    proxyq::ProxyService service([](const proxyq::Request& request) {
        proxyq::Reply reply(request);
        auto& sample = reply.observation;
        sample.transport = proxyq::TransportState::Used;
        sample.connection = proxyq::Connection::Fresh;
        sample.status_code = 200;
        const bool site = request.id.endpoint_id == "site";
        sample.timings.ttfb = std::chrono::milliseconds((request.id.profile_id == "A") == site ? 92 : 104);
        return reply;
    });

    for (const std::string id : {"site", "api"}) {
        proxyq::CheckPlan plan;
        plan.target = proxyq::TargetConfig{id, "https://" + id + ".invalid/health"};
        for (int i = 0; i < 5; ++i) {
            for (const std::string profile : {"A", "B"}) {
                plan.proxy.id = profile;
                const auto report = service.check(plan);
                if (report.target_results.size() != 1) return 1;
            }
        }
        const auto rows = proxyq::rank_targets(service.history(),
            {id, proxyq::Method::Head, proxyq::Connection::Fresh},
            std::chrono::system_clock::now(), std::chrono::minutes(1));
        if (rows.size() != 2 || rows.front().profile_id != (id == "site" ? "A" : "B")) return 1;
        for (const auto& row : rows) {
            std::cout << id << " via " << row.profile_id << " " << row.successes << '/' << row.attempts;
            if (row.median_ttfb) std::cout << " median TTFB " << row.median_ttfb->count() / 1000 << " ms";
            std::cout << '\n';
        }
    }
    return 0;
}
