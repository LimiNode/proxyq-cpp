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
            // The JSON lexer can treat a raw NUL after an object as end of input.
            if (body.find('\0') != std::string_view::npos) return {{}, FailureKind::InvalidResponse};
            ParsedIp result;
            // A DOM alone would silently retain the last occurrence of a repeated key.
            bool has_address = false;
            bool has_country = false;
            bool is_ambiguous = false;
            const auto observe_key = [ip_key, country_key, &has_address, &has_country, &is_ambiguous](
                int depth, nlohmann::json::parse_event_t event, nlohmann::json& value) {
                if (depth == 1 && event == nlohmann::json::parse_event_t::key) {
                    const auto& key = value.get_ref<const std::string&>();
                    if (key == ip_key) {
                        if (has_address) is_ambiguous = true;
                        has_address = true;
                    } else if (country_key && key == country_key) {
                        if (has_country) is_ambiguous = true;
                        has_country = true;
                    }
                }
                return true;
            };
            const auto json = nlohmann::json::parse(body.begin(), body.end(), observe_key, false);
            if (is_ambiguous || !json.is_object()) return {{}, FailureKind::InvalidResponse};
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
