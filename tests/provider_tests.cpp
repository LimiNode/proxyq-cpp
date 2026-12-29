#include <proxyq/providers.hpp>

#include "check.hpp"

#include <chrono>
#include <cstddef>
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

    /// \brief Require one complete response even if the body contains a raw zero.
    void response_length() {
        for (const auto& source : {sources::ipify(), sources::httpbin(), sources::country_is(), sources::myip()}) {
            const auto body = read_fixture(source.id);
            CHECK(source.parse(body + " \t\r\n").failure == FailureKind::None);
            for (const auto& damaged : {body + '\0', body + '\0' + body}) {
                const auto parsed = source.parse(damaged);
                CHECK(parsed.failure == FailureKind::InvalidResponse);
                CHECK(parsed.info.address.empty() && parsed.info.country.empty());
            }
        }
        const auto escaped = sources::ipify().parse(R"({"ip":"192.0.2.1","meta":"\u0000"})");
        CHECK(escaped.failure == FailureKind::None && escaped.info.address == "192.0.2.1");
    }

    void check_rejected_attempt(const ProxyService& service, const proxyq::ProxyConfig& profile,
                                const proxyq::HttpObservation& first) {
        CHECK(first.id.endpoint_id == "country.is");
        CHECK(first.failure == FailureKind::InvalidResponse && !first.success());
        CHECK(first.ip.address.empty() && first.ip.country.empty());
        CHECK(!service.cached_ip(profile, first.id.endpoint_id, std::chrono::seconds(60)));
        const auto stats = service.stats(proxyq::Endpoint::Provider, first.id.endpoint_id);
        CHECK(stats.attempts == 1 && stats.successes == 0);
    }

    void cross_check_with_reserve() {
        auto plan = fixture::plan();
        plan.target.reset();
        plan.mode = proxyq::CheckMode::CrossCheck;
        plan.required = IpRequirement::AddressAndCountry;
        auto reserve = sources::myip();
        reserve.id = reserve.operator_id = "reserve";
        reserve.url = "https://reserve.invalid/exit";
        plan.providers = {sources::country_is(), sources::myip(), reserve};
        for (const std::size_t budget : {1u, 2u, 3u}) {
            plan.provider_budget = budget;
            ProxyService service([](const Request& req) {
                auto reply = fixture::success(req);
                reply.observation.ip = {};
                if (req.id.endpoint_id == "country.is") {
                    reply.body = read_fixture("country.is") + '\0' + R"({"ip":"192.0.2.2","country":"DE"})";
                } else {
                    reply.body = read_fixture("myip");
                }
                return reply;
            });
            const auto report = service.check(plan);
            CHECK(report.provider_results.size() == budget && report.discrepancies.empty());
            check_rejected_attempt(service, plan.proxy, report.provider_results.front());
            CHECK(report.ip_status == (budget == 3 ? IpStatus::Complete : IpStatus::Insufficient));
            CHECK(service.stats(proxyq::Endpoint::Provider, "reserve").attempts == (budget == 3 ? 1u : 0u));
            for (std::size_t i = 1; i < budget; ++i) {
                const auto& valid = report.provider_results[i];
                CHECK(valid.success() && valid.ip.address == "192.0.2.1" && valid.ip.country == "NL");
                CHECK(service.cached_ip(plan.proxy, valid.id.endpoint_id, std::chrono::seconds(60)));
            }
        }
    }

    void duplicate_keys() {
        const auto invalid = [](const proxyq::ProviderConfig& source, std::string_view input) {
            const auto parsed = source.parse(input);
            CHECK(parsed.failure == FailureKind::InvalidResponse);
            CHECK(parsed.info.address.empty() && parsed.info.country.empty());
        };
        invalid(sources::httpbin(), R"({"origin":"192.0.2.1","origi\u006e":"192.0.2.2"})");
        invalid(sources::ipify(), R"({"ip":"192.0.2.1","i\u0070":"192.0.2.1"})");
        invalid(sources::myip(), R"({"ip":"192.0.2.2","cc":"DE","cc":"NL"})");
        invalid(sources::myip(), R"({"cc":"NL","ip":null,"ip":"192.0.2.2"})");
        invalid(sources::country_is(), R"({"country":"NL","ip":"192.0.2.1","coun\u0074ry":null})");

        // Nested keys and unused metadata are outside the selected provider's schema.
        const auto nested = sources::country_is().parse(
            R"({"meta":[{"ip":"192.0.2.3","country":"DE"}],"ip":"192.0.2.2","country":"NL",)"
            R"("extra":{"ip":"192.0.2.1","country":"BE"}})");
        CHECK(nested.failure == FailureKind::None);
        CHECK(nested.info.address == "192.0.2.2" && nested.info.country == "NL");
        const auto address = sources::ipify().parse(
            R"({"country":"DE","i\u0070":"192.0.2.1","country":"NL"})");
        CHECK(address.failure == FailureKind::None);
        CHECK(address.info.address == "192.0.2.1" && address.info.country.empty());
    }

    void ambiguous_evidence() {
        auto plan = fixture::plan();
        plan.target.reset();
        plan.providers = {sources::country_is(), sources::myip()};
        plan.required = IpRequirement::AddressAndCountry;
        for (const auto& input : std::vector<std::string>{
             std::string(R"({"ip":"192.0.2.2","country":"NL"})") + '\0' + "{}",
             R"({"ip":"192.0.2.1","ip":"192.0.2.2","country":"NL"})",
             R"({"ip":"192.0.2.2","ip":"192.0.2.1","country":"NL"})",
             R"({"ip":"192.0.2.2","country":"DE","country":"NL"})",
             R"({"ip":"192.0.2.2","country":"NL","country":"DE"})"}) {
            for (const auto mode : {proxyq::CheckMode::Auto, proxyq::CheckMode::CrossCheck}) {
                plan.mode = mode;
                plan.provider_budget = 2;
                ProxyService service([&input](const Request& req) {
                    auto reply = fixture::success(req);
                    reply.body = req.id.endpoint_id == "country.is" ? input :
                        R"({"ip":"192.0.2.2","cc":"NL"})";
                    return reply;
                });
                const auto report = service.check(plan);
                CHECK(report.provider_results.size() == 2 && report.discrepancies.empty());
                check_rejected_attempt(service, plan.proxy, report.provider_results.front());
                CHECK(report.provider_results.back().success());
                CHECK(report.ip_status == (mode == proxyq::CheckMode::Auto ?
                    IpStatus::Complete : IpStatus::Insufficient));
            }
        }
    }

    void duplicate_with_limited_budget() {
        auto plan = fixture::plan();
        plan.target.reset();
        plan.mode = proxyq::CheckMode::Auto;
        plan.provider_budget = 1;
        plan.providers = {sources::httpbin(), sources::ipify()};
        ProxyService service([](const Request& req) {
            auto reply = fixture::success(req);
            reply.body = R"({"origin":"192.0.2.1","origin":"192.0.2.2"})";
            return reply;
        });
        const auto report = service.check(plan);
        CHECK(report.ip_status == IpStatus::Insufficient && report.provider_results.size() == 1);
        CHECK(report.provider_results.front().failure == FailureKind::InvalidResponse);
        CHECK(service.stats(proxyq::Endpoint::Provider, "ipify").attempts == 0);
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
        response_length();
        cross_check_with_reserve();
        duplicate_keys();
        ambiguous_evidence();
        duplicate_with_limited_budget();
        custom();
    });
}
