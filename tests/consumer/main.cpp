#include <proxyq/proxyq.hpp>
#ifdef TEST_KURLYK
#  include <proxyq/KurlykTransport.hpp>
#endif
#ifdef TEST_PROVIDERS
#  include <proxyq/providers.hpp>
#endif

proxyq::DiagnosticReport run_check(proxyq::ProxyService& service);

int main() {
#ifdef TEST_KURLYK
    const proxyq::KurlykTransport transport({"fixture"}, 8080, {});
    proxyq::Request denied{};
    if (transport(denied).observation.failure != proxyq::FailureKind::Unavailable) return 2;
#endif
#ifdef TEST_PROVIDERS
    const auto parsed = proxyq::providers::ipify().parse(R"({"ip":"192.0.2.1"})");
    if (parsed.info.address != "192.0.2.1") return 3;
#endif
    proxyq::ProxyService service([](const proxyq::Request& request) {
        proxyq::Reply reply(request);
        reply.observation.transport = proxyq::TransportState::Used;
        reply.observation.status_code = 200;
        reply.observation.ip.address = "2001:0db8::1";
        return reply;
    });
    const auto report = run_check(service);
    return report.ip_status == proxyq::IpStatus::Complete &&
        report.provider_results.at(0).ip.address == "2001:db8::1" ? 0 : 1;
}
