#pragma once

#include <proxyq/proxyq.hpp>

#include <chrono>
#include <cstddef>
#include <iostream>
#include <stdexcept>
#include <string>

namespace fixture {

    inline std::size_t checks = 0;

    inline void check(bool passed, const char* expression, int line) {
        ++checks;
        if (!passed) throw std::runtime_error(std::to_string(line) + ": " + expression);
    }

    template<class Test>
    int run(Test test) {
        try {
            test();
            std::cout << checks << " checks passed\n";
            return 0;
        } catch (const std::exception& e) {
            std::cerr << "check " << checks << " failed at " << e.what() << '\n';
            return 1;
        }
    }

    inline proxyq::CheckPlan plan() {
        proxyq::CheckPlan p;
        p.proxy.id = "profile";
        p.target = proxyq::TargetConfig{"site", "https://site.invalid/health"};
        p.providers = {{"left", "https://left.invalid/", "one", {}},
                       {"right", "https://right.invalid/", "two", {}}};
        return p;
    }

    inline proxyq::Reply success(const proxyq::Request& request) {
        proxyq::Reply reply(request);
        auto& sample = reply.observation;
        sample.transport = proxyq::TransportState::Used;
        sample.status_code = 200;
        if (request.id.endpoint == proxyq::Endpoint::Provider) sample.ip.address = "192.0.2.1";
        return reply;
    }

} // namespace fixture

#define CHECK(expression) fixture::check(static_cast<bool>(expression), #expression, __LINE__)
