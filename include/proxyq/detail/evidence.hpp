#pragma once

#include <proxyq/types.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#if defined(_WIN32)
#  include <winsock2.h>
#  include <ws2tcpip.h>
#else
#  include <arpa/inet.h>
#endif

namespace proxyq::detail {

    inline std::string trim(std::string_view text) {
        const auto first = text.find_first_not_of(" \t\r\n");
        if (first == std::string_view::npos) return {};
        return std::string(text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1));
    }

    /// \brief Parse a single literal. A forwarded address list cannot identify one exit.
    inline FailureKind normalize(IpInfo& ip) {
        ip.address = trim(ip.address);
        if (ip.address.empty()) return FailureKind::MissingData;
        if (ip.address.find('\0') != std::string::npos) return FailureKind::InvalidResponse;
        std::array<unsigned char, 16> binary{};
        char formatted[INET6_ADDRSTRLEN]{};
        const int family = ip.address.find(':') == std::string::npos ? AF_INET : AF_INET6;
        if (inet_pton(family, ip.address.c_str(), binary.data()) != 1 ||
            !inet_ntop(family, binary.data(), formatted, sizeof(formatted)))
            return FailureKind::InvalidResponse;
        ip.address = formatted;
        ip.family = family == AF_INET ? AddressFamily::IPv4 : AddressFamily::IPv6;

        ip.country = trim(ip.country);
        for (auto& ch : ip.country) {
            if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
        }
        if (ip.country.size() != 2 || ip.country == "XX" || ip.country == "ZZ" ||
            ip.country.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ") != std::string::npos)
            ip.country.clear();
        return FailureKind::None;
    }

    /// \brief Keep HTTP diagnostics even if route evidence is missing.
    inline FailureKind classify(const HttpObservation& sample, const TargetConfig* target) {
        const long code = sample.status_code;
        if (code == 407 && sample.transport == TransportState::Used)
            return FailureKind::ProxyAuthentication;
        if (sample.failure != FailureKind::None) return sample.failure;
        if (code == 429) return FailureKind::RateLimited;
        if (code == 405) return FailureKind::MethodNotAllowed;
        if (code == 401) return FailureKind::Unauthorized;
        if (code == 403) return FailureKind::Forbidden;
        if (code >= 300 && code < 400) return FailureKind::Redirect;
        if (code < 200 || code >= 300 || (target && std::find(
            target->expected_statuses.begin(), target->expected_statuses.end(), code)
            == target->expected_statuses.end()))
            return FailureKind::HttpError;
        return sample.transport == TransportState::Used ?
            FailureKind::None : FailureKind::UnverifiedRoute;
    }

    /// \brief Reject mismatched replies before allowing status, timings or GEO to affect a report.
    inline HttpObservation evaluate(const Request& request, Reply reply,
                                    const TargetConfig* target, const ProviderConfig* provider) {
        auto& sample = reply.observation;
        if (!(sample.id == request.id)) {
            sample = {};
            sample.id = request.id;
            sample.failure = FailureKind::WrongRequest;
        }
        sample.observed_at = std::chrono::system_clock::now();
        for (auto* value : {&sample.timings.connect, &sample.timings.tls,
                            &sample.timings.ttfb, &sample.timings.total}) {
            if (*value && (*value)->count() < 0) value->reset();
        }
        sample.failure = classify(sample, target);
        if (sample.success() && reply.body.size() > request.max_body_bytes)
            sample.failure = FailureKind::TooLarge;
        if (provider && sample.success()) {
            if (provider->parse) {
                try {
                    const auto parsed = provider->parse(reply.body);
                    sample.failure = parsed.failure;
                    sample.ip = parsed.info;
                } catch (...) {
                    sample.failure = FailureKind::InvalidResponse;
                }
            }
            if (sample.failure == FailureKind::None) sample.failure = normalize(sample.ip);
        }
        if (!provider || !sample.success()) sample.ip = {};
        return sample;
    }

    inline bool sufficient(const HttpObservation& sample, IpRequirement required) {
        return sample.success() && !sample.ip.address.empty() &&
            (required == IpRequirement::Address || !sample.ip.country.empty());
    }

    /// \brief Distinct operators must confirm an address in the same family.
    inline void compare_ip(DiagnosticReport& report, IpRequirement required) {
        const auto& samples = report.provider_results;
        const auto record = [&](Disagreement reason) {
            auto& issues = report.discrepancies;
            if (std::find(issues.begin(), issues.end(), reason) == issues.end())
                issues.push_back(reason);
        };
        bool confirmed = false;
        for (std::size_t i = 0; i < samples.size(); ++i) {
            const auto& a = samples[i];
            if (!a.success()) continue;
            for (std::size_t j = 0; j < i; ++j) {
                const auto& b = samples[j];
                if (!b.success() || a.ip.family != b.ip.family) continue;
                if (a.ip.address != b.ip.address) {
                    record(Disagreement::Address);
                } else if (!a.ip.country.empty() && !b.ip.country.empty() && a.ip.country != b.ip.country) {
                    record(Disagreement::Country);
                } else if (sufficient(a, required) && sufficient(b, required)) {
                    confirmed = true;
                }
            }
        }
        if (!report.discrepancies.empty()) report.ip_status = IpStatus::Conflict;
        else if (confirmed) report.ip_status = IpStatus::Complete;
    }

} // namespace proxyq::detail
