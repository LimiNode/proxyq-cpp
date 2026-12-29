#include "check.hpp"

#include <chrono>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

    using proxyq::CheckMode;
    using proxyq::Disagreement;
    using proxyq::Endpoint;
    using proxyq::FailureKind;
    using proxyq::IpStatus;
    using proxyq::Method;
    using proxyq::ProxyService;
    using proxyq::Request;
    using proxyq::SeriesStatus;
    using proxyq::TransportState;

    void separate_requests() {
        auto plan = fixture::plan();
        std::vector<proxyq::RequestId> calls;
        ProxyService service([&](const Request& req) {
            calls.push_back(req.id);
            return fixture::success(req);
        });
        plan.mode = CheckMode::CrossCheck;
        const auto both = service.check(plan);
        CHECK(calls.size() == 3 && both.route.used == 3);
        CHECK(calls[0].endpoint == Endpoint::Target && calls[0].method == Method::Head);
        CHECK(calls[1].endpoint == Endpoint::Provider && calls[1].method == Method::Get);
        CHECK(calls[0].attempt == 1 && calls[1].attempt == 2 && calls[2].attempt == 3);
        CHECK(both.target_results.size() == 1 && both.target_results[0].success());
        CHECK(both.provider_results.size() == 2 && both.ip_status == IpStatus::Complete);
        CHECK(!both.target_results[0].timings.ttfb);
        CHECK(service.stats(Endpoint::Target, "site").successes == 1);
        plan.proxy.enabled = false;
        CHECK(service.check(plan).status == SeriesStatus::Disabled && calls.size() == 3);
        plan.proxy.enabled = true;
        plan.provider_budget = 0;
        CHECK(service.check(plan).ip_status == IpStatus::Disabled && calls.size() == 4);
        plan.provider_budget = 2;
        plan.target.reset();
        const auto ip_only = service.check(plan);
        CHECK(ip_only.target_results.empty() && ip_only.provider_results.size() == 2);
        plan = fixture::plan();
        plan.providers.clear();
        const auto target = service.check(plan);
        CHECK(calls.size() == 7 && target.target_results.at(0).success());
        CHECK(target.provider_results.empty() && target.ip_status == IpStatus::Disabled);

        for (auto route : {TransportState::Direct, TransportState::Unknown}) {
            ProxyService unconfirmed([&](const Request& req) {
                auto reply = fixture::success(req);
                reply.observation.transport = route;
                return reply;
            });
            const auto report = unconfirmed.check(plan);
            CHECK(!report.target_results.at(0).success());
            CHECK(unconfirmed.stats(Endpoint::Target, "site").successes == 0);
        }
    }

    void reject_foreign_replies() {
        auto plan = fixture::plan();
        plan.mode = CheckMode::CrossCheck;
        for (int field = 0; field != 7; ++field) {
            ProxyService service([&](const Request& req) {
                auto reply = fixture::success(req);
                auto& id = reply.observation.id;
                if (id.endpoint == Endpoint::Target) {
                    switch (field) {
                    case 0: id.endpoint_id = "left"; break;
                    case 1: id.endpoint = Endpoint::Provider; break;
                    case 2: ++id.generation; break;
                    case 3: ++id.attempt; break;
                    case 4: id.profile_id = "other"; break;
                    case 5: ++id.profile_revision; break;
                    case 6: id.method = Method::Get; break;
                    }
                    reply.observation.timings.ttfb = std::chrono::milliseconds(17);
                }
                return reply;
            });
            const auto report = service.check(plan);
            CHECK(report.target_results.size() == 1 && report.provider_results.size() == 2);
            CHECK(report.target_results[0].failure == FailureKind::WrongRequest);
            CHECK(!report.target_results[0].timings.ttfb && report.route.used == 2);
            CHECK(service.stats(Endpoint::Target, "site").successes == 0);
        }
    }

    void different_services() {
        auto plan = fixture::plan();
        plan.providers.clear();
        ProxyService first(fixture::success);
        const auto original = first.check(plan).target_results.at(0);
        ProxyService second([&](const Request& req) {
            proxyq::Reply stale(req);
            stale.observation = original;
            return stale;
        });
        const auto sample = second.check(plan).target_results.at(0);
        CHECK(sample.id.generation == original.id.generation && sample.id.attempt == original.id.attempt);
        CHECK(sample.id.request_id != original.id.request_id && sample.failure == FailureKind::WrongRequest);
    }

    void collection_modes() {
        auto plan = fixture::plan();
        plan.target.reset();
        ProxyService service([](const Request& req) {
            auto reply = fixture::success(req);
            if (req.id.endpoint_id == "right") reply.observation.ip.country = "ne";
            return reply;
        });
        CHECK(service.check(plan).provider_results.size() == 1);
        plan.required = proxyq::IpRequirement::AddressAndCountry;
        const auto with_country = service.check(plan);
        CHECK(with_country.ip_status == IpStatus::Complete && with_country.provider_results.size() == 2);
        CHECK(with_country.provider_results.back().ip.country == "NE");
        plan.mode = CheckMode::Single;
        CHECK(service.check(plan).ip_status == IpStatus::Insufficient);
        plan.single_provider_id = "right";
        const auto single = service.check(plan);
        CHECK(single.provider_results.size() == 1 && single.provider_results[0].id.endpoint_id == "right");
        CHECK(single.ip_status == IpStatus::Complete);
        plan.single_provider_id = "not-registered";
        CHECK(service.check(plan).status == SeriesStatus::InvalidPlan);
        plan.mode = CheckMode::CrossCheck;
        CHECK(service.check(plan).ip_status == IpStatus::Insufficient);
        plan.required = proxyq::IpRequirement::Address;
        plan.provider_budget = 1;
        CHECK(service.check(plan).ip_status == IpStatus::Insufficient);
        plan.provider_budget = 2;
        plan.providers[1].operator_id = plan.providers[0].operator_id;
        const auto duplicate = service.check(plan);
        CHECK(duplicate.ip_status == IpStatus::Insufficient && duplicate.provider_results.size() == 1);
        plan.providers[1].operator_id = "other";
        plan.providers[1].url = plan.providers[0].url;
        CHECK(service.check(plan).ip_status == IpStatus::Insufficient);
    }

    void fallback() {
        const auto plan = fixture::plan();
        for (auto failure : {FailureKind::Timeout, FailureKind::Unavailable, FailureKind::InvalidResponse,
                             FailureKind::TooLarge, FailureKind::HttpError, FailureKind::MissingData,
                             FailureKind::RateLimited}) {
            ProxyService service([&](const Request& req) {
                auto reply = fixture::success(req);
                if (req.id.endpoint_id == "left") {
                    auto& sample = reply.observation;
                    if (failure == FailureKind::MissingData) sample.ip.address.clear();
                    else if (failure == FailureKind::InvalidResponse) sample.ip.address = "192.0.2.2, 192.0.2.1";
                    else if (failure == FailureKind::HttpError) sample.status_code = 503;
                    else if (failure == FailureKind::TooLarge) reply.body.resize(req.max_body_bytes + 1);
                    else if (failure == FailureKind::RateLimited) sample.status_code = 429;
                    else sample.failure = failure;
                }
                return reply;
            });
            const auto result = service.check(plan);
            CHECK(result.ip_status == IpStatus::Complete && result.provider_results.size() == 2);
            CHECK(result.provider_results[0].failure == failure);
            CHECK(result.provider_results[0].ip.address.empty());
            CHECK(result.target_results.at(0).success());
        }
        ProxyService unavailable([](const Request& req) {
            if (req.id.endpoint == Endpoint::Provider) throw std::runtime_error("private exception");
            return fixture::success(req);
        });
        const auto partial = unavailable.check(plan);
        CHECK(partial.target_results.at(0).success() && partial.ip_status == IpStatus::Insufficient);
        CHECK(partial.provider_results.size() == 2 && partial.provider_results[1].failure == FailureKind::Unavailable);
    }

    void normalization() {
        for (const auto& pair : std::vector<std::pair<std::string, std::string>>{
                {" 192.0.2.7 ", "192.0.2.7"}, {"0:0:0:0:0:0:0:0", "::"}, {"::1", "::1"},
                {"2001:DB8::", "2001:db8::"}, {"::ffff:192.0.2.1", "::ffff:c000:201"},
                {"1:0:0:2:0:0:3:4", "1::2:0:0:3:4"}, {"1:2:3:4:5:6:0:8", "1:2:3:4:5:6:0:8"}}) {
            proxyq::IpInfo info;
            info.address = pair.first;
            CHECK(proxyq::detail::normalize(info) == FailureKind::None && info.address == pair.second);
        }
        for (const auto& address : {"01.2.3.4", "127.1", "1.1.1.1:80", ":::", "::0:0:", "1::2::3",
                                    "::1:2:3:4:5:6:7:8", "1:2:3:4:5:6:7::1.2.3.4", "[::1]"}) {
            proxyq::IpInfo info;
            info.address = address;
            CHECK(proxyq::detail::normalize(info) == FailureKind::InvalidResponse);
        }
    }

    void cross_check() {
        auto plan = fixture::plan();
        plan.target.reset();
        plan.mode = CheckMode::CrossCheck;
        auto cross = [&](const std::string& address, TransportState transport, FailureKind failure) {
            ProxyService service([&](const Request& req) {
                auto reply = fixture::success(req);
                if (req.id.endpoint_id == "right") {
                    reply.observation.ip.address = address;
                    reply.observation.transport = transport;
                    reply.observation.failure = failure;
                }
                return reply;
            });
            return service.check(plan);
        };
        for (auto route : {TransportState::Direct, TransportState::Unknown, TransportState::Used}) {
            const auto result = cross("192.0.2.2", route,
                route == TransportState::Used ? FailureKind::InvalidResponse : FailureKind::None);
            CHECK(result.discrepancies.empty() && result.ip_status == IpStatus::Insufficient);
        }
        for (const auto& address : {"", "192.0.2.999", "198.51.100.1, 198.51.100.2", "::1%eth0"}) {
            const auto missing = cross(address, TransportState::Used, FailureKind::None);
            CHECK(missing.ip_status == IpStatus::Insufficient && missing.discrepancies.empty());
        }
        const auto conflict = cross("192.0.2.2", TransportState::Used, FailureKind::None);
        CHECK(conflict.ip_status == IpStatus::Conflict &&
            conflict.discrepancies == std::vector<Disagreement>{Disagreement::Address});
        const auto dual = cross("2001:db8::1", TransportState::Used, FailureKind::None);
        CHECK(dual.ip_status == IpStatus::Insufficient && dual.discrepancies.empty());
        CHECK(dual.provider_results[0].ip.family == proxyq::AddressFamily::IPv4);
        CHECK(dual.provider_results[1].ip.family == proxyq::AddressFamily::IPv6);
        ProxyService geo([](const Request& req) {
            auto reply = fixture::success(req);
            const bool first = req.id.endpoint_id == "left";
            reply.observation.ip.address = first ? " 2001:0DB8:0:0:0:0:0:1\n" : "2001:db8::1";
            reply.observation.ip.country = first ? "NL" : "de";
            return reply;
        });
        const auto disagreement = geo.check(plan);
        CHECK(disagreement.provider_results[0].ip.address == "2001:db8::1");
        CHECK(disagreement.discrepancies == std::vector<Disagreement>{Disagreement::Country});
    }

    void response_policy() {
        auto plan = fixture::plan();
        ProxyService auth([](const Request& req) {
            auto reply = fixture::success(req);
            reply.observation.status_code = 407;
            reply.observation.failure = FailureKind::HttpError;
            return reply;
        });
        const auto blocked = auth.check(plan);
        CHECK(blocked.route.authentication_required && blocked.provider_results.empty());
        plan.target_budget = 0;
        CHECK(auth.check(plan).provider_results.size() == 1);
        plan.target_budget = 2;
        ProxyService service([](const Request& req) {
            auto reply = fixture::success(req);
            if (req.id.method == Method::Head) reply.observation.status_code = 405;
            return reply;
        });
        CHECK(service.check(plan).target_results.size() == 1);
        plan.target->allow_get_after_405 = true;
        const auto retried = service.check(plan);
        CHECK(retried.target_results.size() == 2 && retried.target_results[1].success());
        CHECK(retried.target_results[0].failure == FailureKind::MethodNotAllowed);
        CHECK(retried.target_results[1].id.method == Method::Get && retried.provider_results.size() == 1);
        ProxyService direct([](const Request& req) {
            auto reply = fixture::success(req);
            reply.observation.transport = TransportState::Direct;
            reply.observation.status_code = 405;
            return reply;
        });
        CHECK(direct.check(plan).target_results.size() == 1);
        plan.target_budget = 1;
        CHECK(service.check(plan).target_results.size() == 1);
        for (auto item : {std::make_pair(401, FailureKind::Unauthorized), {403, FailureKind::Forbidden},
                          {302, FailureKind::Redirect}, {204, FailureKind::HttpError}}) {
            ProxyService host([&](const Request& req) {
                auto reply = fixture::success(req);
                if (req.id.endpoint == Endpoint::Target) reply.observation.status_code = item.first;
                return reply;
            });
            const auto result = host.check(plan);
            CHECK(result.target_results[0].failure == item.second && result.ip_status == IpStatus::Complete);
        }
    }

    void rate_policy() {
        auto plan = fixture::plan();
        ProxyService limited([](const Request& req) {
            auto reply = fixture::success(req);
            if (req.id.endpoint_id != "right") {
                reply.observation.status_code = 429;
                reply.observation.retry_after = std::chrono::seconds(120);
            }
            return reply;
        });
        const auto first = limited.check(plan);
        CHECK(first.target_results[0].failure == FailureKind::RateLimited && first.ip_status == IpStatus::Complete);
        const auto second = limited.check(plan);
        CHECK(second.paused.size() == 2 && second.paused[0].remaining > std::chrono::seconds(60));
        CHECK(second.target_results.empty() && second.provider_results.size() == 1);
        CHECK(limited.stats(Endpoint::Provider, "left").rate_limits == 1);
        CHECK(limited.stats(Endpoint::Provider, "right").successes == 2);
        CHECK(limited.stats(Endpoint::Target, "site").attempts == 1);
        ProxyService paced(fixture::success);
        plan.providers[0].min_interval = std::chrono::seconds(60);
        const auto original = paced.check(plan);
        CHECK(original.provider_results.at(0).id.endpoint_id == "left");
        const auto followup = paced.check(plan);
        CHECK(followup.paused.size() == 1 && followup.provider_results.at(0).id.endpoint_id == "right");
    }

} // namespace

int main() {
    return fixture::run([] {
        separate_requests();
        reject_foreign_replies();
        different_services();
        collection_modes();
        fallback();
        normalization();
        cross_check();
        response_policy();
        rate_policy();
    });
}
