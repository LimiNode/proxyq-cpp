#include <cassert>
#include <iostream>
#include "proxyq/proxyq.hpp"
using namespace proxyq;
int main() {
  ProxyService service([](const Request& request) {
    HttpObservation o; o.transport = TransportState::Used; o.status_code = 200; o.external_ip = request.provider.id == "a" ? "203.0.113.1" : "203.0.113.2"; o.ttfb = std::chrono::milliseconds(12); return o;
  });
  ProxyConfig proxy{"p", "127.0.0.1:8080", {}, true};
  TargetConfig target{"broker", "https://example.test/health", "HEAD", {200}, false, 1024};
  std::vector<ProviderConfig> providers{{"a", "https://ip.example"}, {"b", "https://geo.example"}};
  auto report = service.check(proxy, target, providers, CheckMode::CrossCheck, 2);
  assert(report.provider_results.size() == 2);
  assert(report.targets.at("broker").successes == 2);
  assert(!report.discrepancies.empty());
  auto future = service.check_async(proxy, target, providers, CheckMode::Auto, 2);
  assert(future.get().provider_results.size() == 1);
  service.set_transport([](const Request&) { HttpObservation o; o.transport = TransportState::Direct; o.status_code = 200; return o; });
  auto direct = service.check(proxy, target, providers, CheckMode::Auto, 1);
  assert(direct.targets.at("broker").successes == 0);
  std::cout << "proxyq tests passed\n";
}
