#include <proxyq/proxyq.hpp>

proxyq::DiagnosticReport run_check(proxyq::ProxyService& service);

int main() {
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
