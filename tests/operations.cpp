#include "check.hpp"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <future>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

namespace {

    using proxyq::Endpoint;
    using proxyq::ProxyService;
    using proxyq::Request;
    using proxyq::SeriesStatus;
    using std::chrono::milliseconds;
    using std::chrono::seconds;

    struct Gate {
        std::promise<void> entered;
        std::promise<void> resume;
        std::shared_future<void> ready = resume.get_future().share();
        std::atomic<bool> noticed{false};

        void block(const Request& req) {
            entered.set_value();
            ready.wait_for(seconds(5));
            noticed.store(req.cancelled());
        }

        bool reached() {
            return entered.get_future().wait_for(seconds(3)) == std::future_status::ready;
        }
    };

    void cancel_a_start_b(bool targeted) {
        auto plan = fixture::plan();
        plan.mode = proxyq::CheckMode::CrossCheck;
        Gate gate;
        std::atomic<int> old_calls{0};
        ProxyService service([&](const Request& req) {
            if (req.id.profile_id == "A" && ++old_calls == 1) gate.block(req);
            return fixture::success(req);
        });
        plan.proxy.id = "A";
        auto first = service.check_async(plan);
        CHECK(gate.reached());
        if (targeted) CHECK(service.cancel(first.generation));
        else service.cancel();
        plan.proxy.id = "B";
        auto second = service.check_async(plan);
        const auto next = second.result.get();
        gate.resume.set_value();
        const auto old = first.result.get();
        CHECK(old.generation == first.generation && next.generation == second.generation);
        CHECK(old.status == SeriesStatus::Cancelled && gate.noticed && old_calls == 1);
        CHECK(old.target_results.empty() && old.provider_results.empty());
        CHECK(next.generation > old.generation && next.status == SeriesStatus::Completed);
        CHECK(next.target_results.at(0).success() && next.provider_results.size() == 2);
        CHECK(service.stats(Endpoint::Target, "site").successes == 1);
        CHECK(service.history().size() == 3 && !service.cancel(first.generation));
    }

    void replacement_and_lifetime() {
        auto plan = fixture::plan();
        plan.target.reset();
        auto gate = std::make_shared<Gate>();
        std::weak_ptr<Gate> old = gate;
        ProxyService service([gate](const Request& req) {
            gate->block(req);
            return fixture::success(req);
        });
        auto running = service.check_async(plan);
        CHECK(gate->reached());
        service.set_transport(fixture::success);
        const auto updated = service.check(plan);
        CHECK(updated.provider_results.at(0).success());
        gate->resume.set_value();
        gate.reset();
        const auto stale = running.result.get();
        CHECK(stale.status == SeriesStatus::Cancelled && stale.provider_results.empty());
        CHECK(old.expired() && service.history().size() == 1);

        Gate held;
        auto owner = std::make_unique<ProxyService>([&](const Request& req) {
            held.block(req);
            return fixture::success(req);
        });
        auto pending = owner->check_async(plan);
        CHECK(held.reached());
        owner.reset();
        held.resume.set_value();
        const auto late = pending.result.get();
        CHECK(held.noticed && late.status == SeriesStatus::Cancelled && late.provider_results.empty());
    }

    void bounded_stop() {
        Gate gate;
        auto plan = fixture::plan();
        ProxyService other(fixture::success);
        ProxyService service([&](const Request& req) {
            gate.block(req);
            return fixture::success(req);
        }, 1);
        auto running = service.check_async(plan);
        CHECK(gate.reached());
        auto busy = service.check_async(plan);
        CHECK(busy.result.wait_for(milliseconds(0)) == std::future_status::ready);
        const auto refusal = busy.result.get();
        CHECK(refusal.status == SeriesStatus::Busy);
        CHECK(service.check(plan).status == SeriesStatus::Busy);
        service.stop();
        service.stop();
        CHECK(!service.wait_idle(milliseconds(1)));
        auto stopped = service.check_async(plan);
        const auto after = stopped.result.get();
        CHECK(after.status == SeriesStatus::Stopped && after.target_results.empty());
        CHECK(other.check(plan).target_results.at(0).success());
        gate.resume.set_value();
        CHECK(service.wait_idle(seconds(3)));
        const auto cancelled = running.result.get();
        CHECK(cancelled.status == SeriesStatus::Cancelled && gate.noticed);
        CHECK(service.history().empty());
    }

    void reentrant_calls() {
        ProxyService service;
        service.set_transport([&](const Request& req) {
            if (req.id.endpoint == Endpoint::Provider) service.set_transport(fixture::success);
            return fixture::success(req);
        });
        auto plan = fixture::plan();
        const auto partial = service.check(plan);
        CHECK(partial.status == SeriesStatus::Cancelled && partial.provider_results.empty());
        CHECK(partial.target_results.at(0).success() && service.history().empty());
        plan.providers[0].parse = [&](std::string_view) {
            service.stop();
            return proxyq::ParsedIp{};
        };
        const auto stopped = service.check(plan);
        CHECK(stopped.status == SeriesStatus::Cancelled && stopped.provider_results.empty());
    }

    void out_of_order() {
        Gate gate;
        std::atomic<int> calls{0};
        ProxyService service([&](const Request& req) {
            const bool first = ++calls == 1;
            if (first) gate.block(req);
            auto reply = fixture::success(req);
            if (!first) reply.observation.ip.address = "192.0.2.2";
            return reply;
        });
        auto plan = fixture::plan();
        plan.target.reset();
        auto first = service.check_async(plan);
        CHECK(gate.reached());
        const auto current = service.check(plan);
        gate.resume.set_value();
        const auto old = first.result.get();
        CHECK(old.status == SeriesStatus::Completed);
        const auto cached = service.cached_ip(plan.proxy, "left", seconds(60));
        CHECK(cached && cached->id.generation == current.generation && cached->ip.address == "192.0.2.2");
        CHECK(!service.cached_ip(plan.proxy, "left", seconds(0)));
        ++plan.proxy.revision;
        CHECK(!service.cached_ip(plan.proxy, "left", seconds(60)));
        for (int i = 0; i < 270; ++i) service.check(plan);
        CHECK(service.history().size() == 256);
    }

    void concurrent_admission() {
        auto plan = fixture::plan();
        plan.target.reset();
        plan.providers.resize(1);
        plan.providers[0].min_interval = seconds(60);
        std::atomic<int> calls{0};
        ProxyService service([&](const Request& req) {
            ++calls;
            return fixture::success(req);
        }, 8);
        std::vector<std::future<proxyq::DiagnosticReport>> work;
        for (int i = 0; i < 8; ++i)
            work.push_back(std::async(std::launch::async, [&] { return service.check(plan); }));
        std::size_t skipped = 0;
        for (auto& pending : work) {
            const auto result = pending.get();
            skipped += result.paused.size();
        }
        CHECK(calls == 1 && skipped == 7);
    }

} // namespace

int main() {
    return fixture::run([] {
        cancel_a_start_b(false);
        cancel_a_start_b(true);
        replacement_and_lifetime();
        bounded_stop();
        reentrant_calls();
        out_of_order();
        concurrent_admission();
    });
}
