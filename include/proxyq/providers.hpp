#pragma once

#include <proxyq/types.hpp>

#include <nlohmann/json.hpp>

#include <chrono>
#include <string>
#include <string_view>

namespace proxyq::providers {

    namespace detail {

        /// \brief Extract only the documented fields. Address validation is shared with custom parsers.
        inline ParsedIp decode(std::string_view body, const char* ip_key, const char* country_key = nullptr) {
            ParsedIp result;
            const auto json = nlohmann::json::parse(body.begin(), body.end(), nullptr, false);
            if (!json.is_object()) return {{}, FailureKind::InvalidResponse};
            const auto address = json.find(ip_key);
            if (address == json.end() || address->is_null()) return {{}, FailureKind::MissingData};
            if (!address->is_string()) return {{}, FailureKind::InvalidResponse};
            result.info.address = address->get<std::string>();
            if (country_key) {
                const auto country = json.find(country_key);
                if (country != json.end() && !country->is_null()) {
                    if (!country->is_string()) return {{}, FailureKind::InvalidResponse};
                    result.info.country = country->get<std::string>();
                }
            }
            return result;
        }

    } // namespace detail

    /// \brief Dual-stack caller address in JSON. No implicit geolocation request.
    inline ProviderConfig ipify() {
        return {"ipify", "https://api64.ipify.org?format=json", "ipify",
            [](std::string_view body) { return detail::decode(body, "ip"); },
            std::chrono::seconds(1), std::chrono::seconds(30)};
    }

    /// \brief Only a single literal in origin is usable. This endpoint supplies no country.
    inline ProviderConfig httpbin() {
        return {"httpbin", "https://httpbin.org/ip", "httpbin",
            [](std::string_view body) { return detail::decode(body, "origin"); },
            std::chrono::seconds(60), std::chrono::seconds(60)};
    }

    /// \brief Request the caller's address and country without sending another address to the API.
    inline ProviderConfig country_is() {
        return {"country.is", "https://api.country.is/", "country.is",
            [](std::string_view body) { return detail::decode(body, "ip", "country"); },
            std::chrono::seconds(1), std::chrono::seconds(30)};
    }

    /// \brief MyIP uses cc for the country code. The name field is not a code.
    inline ProviderConfig myip() {
        return {"myip", "https://api.myip.com", "myip",
            [](std::string_view body) { return detail::decode(body, "ip", "cc"); },
            std::chrono::seconds(1), std::chrono::seconds(30)};
    }

} // namespace proxyq::providers
