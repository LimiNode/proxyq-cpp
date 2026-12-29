#include <proxyq/providers.hpp>

#include "check.hpp"

#include <chrono>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

    using proxyq::FailureKind;
    using proxyq::IpRequirement;
    using proxyq::IpStatus;
    using proxyq::ProxyService;
    using proxyq::Request;
    namespace sources = proxyq::providers;

    std::string read_fixture(const std::string& id) {
        std::ifstream input(std::string(PROXYQ_FIXTURES) + "/" + id + ".json", std::ios::binary);
        if (!input) throw std::runtime_error("missing fixture " + id);
        return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    }

    proxyq::Reply from_file(const Request& req) {
        auto reply = fixture::success(req);
        reply.observation.ip = {};
        reply.body = read_fixture(req.id.endpoint_id);
        return reply;
    }

    void source_contracts() {
        proxyq::CheckPlan plan;
        plan.proxy.id = "local";
        plan.mode = proxyq::CheckMode::CrossCheck;
        plan.providers = {sources::ipify(), sources::httpbin(), sources::country_is(), sources::myip()};
        ProxyService service(from_file);
        const auto report = service.check(plan);
        CHECK(report.ip_status == IpStatus::Complete && report.discrepancies.empty());
        CHECK(report.provider_results.size() == 4 && report.target_results.empty());
        CHECK(report.provider_results[0].ip.address == "2001:db8::1");
        CHECK(report.provider_results[0].ip.country.empty() && report.provider_results[1].ip.country.empty());
        CHECK(report.provider_results[1].ip.address == "192.0.2.1");
        CHECK(report.provider_results[2].ip.country == "NL" && report.provider_results[3].ip.country == "NL");
        for (const auto& provider : plan.providers) {
            CHECK(provider.min_interval.count() > 0 && provider.cooldown.count() > 0);
            CHECK(provider.url.find("https://") == 0);
            CHECK(service.stats(proxyq::Endpoint::Provider, provider.id).successes == 1);
        }
        plan.mode = proxyq::CheckMode::Auto;
        plan.required = IpRequirement::AddressAndCountry;
        ProxyService fresh(from_file);
        const auto auto_geo = fresh.check(plan);
        CHECK(auto_geo.provider_results.size() == 3 && auto_geo.ip_status == IpStatus::Complete);
        plan.provider_budget = 0;
        CHECK(fresh.check(plan).provider_results.empty());
    }

    void fallback_and_partial() {
        auto plan = fixture::plan();
        plan.target.reset();
        plan.required = IpRequirement::AddressAndCountry;
        plan.providers = {sources::httpbin(), sources::myip(), sources::country_is()};
        ProxyService service([](const Request& req) {
            auto reply = fixture::success(req);
            const auto& id = req.id.endpoint_id;
            reply.body = read_fixture(id == "myip" ? "myip-unknown" : id == "httpbin" ? "httpbin-list" : id);
            return reply;
        });
        const auto result = service.check(plan);
        CHECK(result.ip_status == IpStatus::Complete && result.provider_results.size() == 3);
        CHECK(result.provider_results[0].failure == FailureKind::InvalidResponse);
        CHECK(result.provider_results[1].ip.country.empty() && result.provider_results[1].ip.address == "198.51.100.1");
        CHECK(result.provider_results[2].ip.country == "NL");

        plan.providers = {sources::country_is(), sources::myip()};
        for (const std::string input : {"{", "[]", "{}", R"({"ip":false})", R"({"ip":"192.0.2.1","country":[]})",
                                       R"({"ip":"192.0.2.1"})", R"({"ip":"192.0.2.1\u0000.example"})"}) {
            ProxyService fallback([&](const Request& req) {
                auto reply = from_file(req);
                if (req.id.endpoint_id == "country.is") reply.body = input;
                return reply;
            });
            const auto report = fallback.check(plan);
            CHECK(report.ip_status == IpStatus::Complete && report.provider_results.size() == 2);
            CHECK(report.provider_results.back().id.endpoint_id == "myip");
        }
    }

    void custom() {
        auto plan = fixture::plan();
        plan.target.reset();
        plan.providers = {{"custom", "https://operator.invalid/exit", "operator",
            [](std::string_view body) {
                proxyq::ParsedIp parsed;
                parsed.info.address = std::string(body);
                parsed.info.city = "Example";
                parsed.info.asn = "AS64500";
                return parsed;
            }}};
        ProxyService service([](const Request& req) {
            auto reply = fixture::success(req);
            reply.body = " 203.0.113.1\n";
            return reply;
        });
        const auto report = service.check(plan);
        CHECK(report.ip_status == IpStatus::Complete);
        CHECK(report.provider_results.at(0).ip.address == "203.0.113.1");
        CHECK(report.provider_results[0].ip.asn == "AS64500");
        plan.providers[0].parse = [](std::string_view) -> proxyq::ParsedIp {
            throw std::runtime_error("parser failure");
        };
        CHECK(service.check(plan).provider_results.at(0).failure == FailureKind::InvalidResponse);
    }

} // namespace

int main() {
    return fixture::run([] {
        source_contracts();
        fallback_and_partial();
        custom();
    });
}
