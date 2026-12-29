#include <proxyq/KurlykTransport.hpp>

#include "check.hpp"

#include <curl/curl.h>
#include <kurlyk.hpp>

#include <chrono>
#include <cstdint>
#include <future>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

    using proxyq::Endpoint;
    using proxyq::FailureKind;
    using proxyq::Method;
    using proxyq::SeriesStatus;
    using proxyq::TransportState;
    using std::chrono::milliseconds;
    using std::chrono::seconds;

    struct Host {
        bool manual;

        explicit Host(bool use_manual) : manual(use_manual) { kurlyk::init(!manual); }
        ~Host() { kurlyk::deinit(); }

        template<class T>
        T wait(std::future<T>& result) const {
            const auto deadline = std::chrono::steady_clock::now() + seconds(8);
            while (result.wait_for(milliseconds(1)) != std::future_status::ready) {
                if (std::chrono::steady_clock::now() >= deadline) throw std::runtime_error("host deadline");
                if (manual) kurlyk::process();
            }
            return result.get();
        }
    };

    void exercise(const Host& host, const std::string& base, std::uint16_t port,
                  const std::string& ca_file, bool excluded) {
        const proxyq::ProxyConfig profile{"fixture"};
        const auto secure = "https" + base.substr(4) + "/tls";
        std::vector<proxyq::LocalEndpoint> permitted;
        for (const std::string id : {"ok", "fallback", "redirect", "auth", "busy", "wait", "timeout", "queued"})
            permitted.push_back({Endpoint::Target, id, base + "/" + id, Method::Head});
        permitted.push_back({Endpoint::Target, "fallback", base + "/fallback", Method::Get});
        permitted.push_back({Endpoint::Target, "large", base + "/large", Method::Get});
        permitted.push_back({Endpoint::Target, "tls", secure, Method::Head});
        permitted.push_back({Endpoint::Provider, "source", base + "/ip", Method::Get});
        proxyq::ProxyService service(proxyq::KurlykTransport(profile, port, permitted, ca_file));
        const auto plan = [&](const std::string& id) {
            proxyq::CheckPlan value;
            value.proxy = profile;
            value.target = proxyq::TargetConfig{id, id == "tls" ? secure : base + "/" + id};
            return value;
        };
        const auto run = [&](const proxyq::CheckPlan& test) {
            auto job = service.check_async(test);
            return host.wait(job.result);
        };
        const auto ok = run(plan("ok"));
        const auto& sample = ok.target_results.at(0);
        CHECK(sample.status_code == 200 && sample.transport == TransportState::Unknown);
        CHECK(sample.failure == FailureKind::UnverifiedRoute && !sample.success());
        CHECK(sample.timings.total && sample.timings.ttfb && sample.connection == proxyq::Connection::Unknown);
        CHECK(ok.route.unknown == 1 && service.stats(Endpoint::Target, "ok").successes == 0);
        std::cout << "curl=" << curl_version() << " mode=" << (host.manual ? "manual" : "worker")
                  << " NO_PROXY=" << excluded << " HTTP=200 route=Unknown successes=0\n";
        if (excluded) return;

        auto changed = plan("ok");
        ++changed.proxy.revision;
        CHECK(run(changed).target_results.at(0).failure == FailureKind::Unavailable);
        changed = plan("ok");
        changed.target->method = Method::Get;
        CHECK(run(changed).target_results.at(0).failure == FailureKind::Unavailable);
        changed = plan("ok");
        changed.target->url += "/not-approved";
        CHECK(run(changed).target_results.at(0).failure == FailureKind::Unavailable);
        bool rejected = false;
        try {
            proxyq::KurlykTransport invalid(profile, port,
                {{Endpoint::Target, "bad", "https://not-local.invalid/health", Method::Head}});
        } catch (const std::invalid_argument&) {
            rejected = true;
        }
        CHECK(rejected);

        auto method = plan("fallback");
        method.target->allow_get_after_405 = true;
        const auto retry = run(method);
        CHECK(retry.target_results.size() == 2);
        CHECK(retry.target_results[0].failure == FailureKind::MethodNotAllowed);
        CHECK(retry.target_results[1].id.method == Method::Get && retry.target_results[1].status_code == 200);
        CHECK(retry.route.unknown == 2 && !retry.target_results[1].success());
        CHECK(run(plan("redirect")).target_results.at(0).failure == FailureKind::Redirect);
        const auto auth = run(plan("auth"));
        CHECK(auth.target_results.at(0).status_code == 407 && !auth.route.authentication_required);
        const auto busy = run(plan("busy"));
        CHECK(busy.target_results.at(0).failure == FailureKind::RateLimited);
        CHECK(busy.target_results.at(0).retry_after == seconds(120));
        const auto paused = run(plan("busy"));
        CHECK(paused.target_results.empty() && paused.paused.at(0).remaining > seconds(60));

        auto large = plan("large");
        large.target->method = Method::Get;
        large.target->max_body_bytes = 16;
        CHECK(run(large).target_results.at(0).failure == FailureKind::TooLarge);
        if (host.manual) {
            // Withhold process() until the local deadline expires. The queued request
            // must stay cancelled when processing resumes for the next operation.
            auto queued = plan("queued");
            queued.target->timeout = milliseconds(250);
            auto job = service.check_async(queued);
            CHECK(job.result.wait_for(seconds(4)) == std::future_status::ready);
            const auto expired = job.result.get();
            CHECK(expired.target_results.size() == 1);
            CHECK(expired.target_results.front().failure == FailureKind::Timeout);
        }

        // Give the server time to observe the request, then hold the socket open.
        // The fixture verifies exactly one request and a peer close on timeout.
        auto timeout = plan("timeout");
        timeout.target->timeout = milliseconds(1500);
        const auto timed_out = run(timeout);
        CHECK(timed_out.target_results.size() == 1);
        CHECK(timed_out.target_results.front().failure == FailureKind::Timeout);

        proxyq::CheckPlan ip;
        ip.proxy = profile;
        ip.providers.push_back({"source", base + "/ip", "local", {}});
        const auto info = run(ip);
        CHECK(info.target_results.empty() && info.ip_status == proxyq::IpStatus::Insufficient);
        CHECK(info.provider_results.at(0).transport == TransportState::Unknown);
        CHECK(!service.cached_ip(profile, "source", seconds(60)));

        const auto tls = run(plan("tls"));
        std::cout << "TLS HTTP=" << tls.target_results.at(0).status_code
                  << " failure=" << static_cast<int>(tls.target_results.at(0).failure) << '\n';
        CHECK(tls.target_results.at(0).status_code == 200 && tls.target_results.at(0).timings.tls);
        CHECK(tls.route.unknown == 1);

        // A separate direct client acts as a barrier. Its second request finishes
        // only after the proxy fixture observes cancellation of the held socket.
        kurlyk::HttpClient peer;
        peer.set_host(base);
        peer.set_direct_connection(true);
        peer.set_timeout(6);
        peer.set_retry_attempts(1, 0);
        auto held = service.check_async(plan("wait"));
        auto entered = peer.get("/entered", {}, {});
        const auto observed = host.wait(entered);
        CHECK(observed && observed->status_code == 200);
        auto pending = peer.get("/closed", {}, {});
        CHECK(service.cancel(held.generation));
        const auto cancelled = host.wait(held.result);
        CHECK(cancelled.status == SeriesStatus::Cancelled && cancelled.target_results.empty());
        service.stop();
        CHECK(service.wait_idle(seconds(1)));
        const auto independent = host.wait(pending);
        CHECK(independent && independent->status_code == 200 && independent->content == "closed");
        auto final = peer.get("/peer", {}, {});
        const auto after = host.wait(final);
        CHECK(after && after->status_code == 200 && after->content == "peer");
    }

} // namespace

int main(int argc, char** argv) {
    if (argc != 6) return 2;
    return fixture::run([&] {
        const Host host(std::string(argv[1]) == "manual");
        exercise(host, "http://127.0.0.1:" + std::string(argv[2]),
            static_cast<std::uint16_t>(std::stoi(argv[3])), argv[4], std::string(argv[5]) == "excluded");
    });
}
