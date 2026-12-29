#ifdef _WIN32
#  include <windows.h>
#endif
#include <proxyq/ProxyService.hpp>

proxyq::DiagnosticReport run_check(proxyq::ProxyService& service) {
    proxyq::CheckPlan plan;
    plan.proxy.id = "local";
    plan.providers.push_back({"fixture", "https://provider.invalid/ip", "operator", {}});
    auto operation = service.check_async(plan);
    return operation.result.get();
}
