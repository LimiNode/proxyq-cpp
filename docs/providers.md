# Exit IP providers

[Descriptors and parsers](../include/proxyq/providers.hpp) · [Saved fixtures](../tests/fixtures) · [Tests](../tests/provider_tests.cpp)

Enable `PROXYQ_BUILD_PROVIDERS` to build the optional `proxyq::providers` target. It uses nlohmann/json. Choosing a descriptor makes no request. The caller supplies and approves the transport. The bundled Kurlyk adapter only accepts loopback fixtures.

```cpp
proxyq::CheckPlan plan;
plan.proxy.id = "office";
plan.required = proxyq::IpRequirement::AddressAndCountry;
plan.mode = proxyq::CheckMode::Auto;
plan.providers = {proxyq::providers::country_is(), proxyq::providers::myip()};
plan.provider_budget = 2;
```

## Selection and evidence

- An empty list or a zero provider budget disables IP checks. The default budget allows up to four submissions, each to a configured source. A paused source consumes no attempt.
- `Single` uses the explicitly selected ID or the first source. It never substitutes another source.
- `Auto` advances on timeout, network failure, 429, server error, oversized body, invalid JSON, invalid schema, missing information or insufficient route evidence. A valid IP without a country satisfies an address request. When country is required, the address remains in the report and the next source is tried.
- `CrossCheck` queries distinct operator IDs and distinct configured URLs within budget. The host must identify aliases of the same operator honestly. Confirmation needs two usable independent observations in one address family. One eligible operator, one attempt or only an IPv4/IPv6 pair yields `Insufficient`. Different addresses in one family or different known countries for one address yield a conflict. An unverified, direct or failed observation contributes no address.
- Surrounding whitespace is trimmed. IPv4 uses dotted decimal. IPv6 uses lower-case hexadecimal and compressed zeroes, including a hexadecimal suffix for IPv4-mapped addresses. A list, zone, port, invalid literal or absent address cannot identify an exit. Country codes are uppercased. Missing, malformed, `XX` and `ZZ` codes give no country.

Built-in parsers require each field they use to occur at most once in the root object. This applies to decoded JSON names, even if the two values match. Nested fields and unused metadata do not participate. A raw NUL anywhere in the body invalidates the response, even after a complete object. The JSON escape `\u0000` is valid in unused string metadata.

Either a duplicate selected field or a raw NUL consumes one attempt with `InvalidResponse`, contributes no address or country, and adds no successful cache entry. `Auto` may try the next provider within budget. A single valid operator in `CrossCheck` yields `Insufficient`. Custom parsers own their schema checks.

## Sources and limits

Official descriptions checked on 2026-12-29. The local intervals below are conservative application defaults. Recheck each operator's terms before enabling an external integration. All four descriptors request only the caller's own information. The tests use static JSON with documentation addresses.

| Descriptor | HTTPS request and fields | Local minimum interval / cooldown | Operator information |
| --- | --- | --- | --- |
| `ipify()` | `https://api64.ipify.org?format=json`, `ip` | 1 s / 30 s | [ipify](https://www.ipify.org/) documents a dual-stack endpoint and no usage limit for basic IP lookup. |
| `httpbin()` | `https://httpbin.org/ip`, `origin` | 60 s / 60 s | [httpbin specification](https://httpbin.org/spec.json) describes the caller IP. It gives no country, quota or commercial service guarantee. Verify permission for the intended deployment. |
| `country_is()` | `https://api.country.is/`, `ip` and `country` | 1 s / 30 s | [Country.is](https://country.is/) permits commercial use without a key and documents an infrastructure limit of 10 requests/second per IP. |
| `myip()` | `https://api.myip.com`, `ip` and `cc` | 1 s / 30 s | [MyIP.com](https://www.myip.com/api-docs/) permits commercial use, requests attribution when possible and describes capacity limits. `XX` represents unknown geography. |

## Application-defined provider

The core also accepts a custom parser without JSON. `operator_id` identifies an independent source. A parser must not retain its input view. The service validates the result even when a transport supplies a pre-parsed address.

```cpp
proxyq::ProviderConfig source{
    "office-ip", "https://operator.invalid/exit", "operator",
    [](std::string_view text) {
        proxyq::ParsedIp result;
        result.info.address = std::string(text);
        return result;
    }};
source.min_interval = std::chrono::seconds(30);
source.cooldown = std::chrono::minutes(1);
```

The `city` and `asn` fields are available to custom sources. The built-in subset extracts only the address and, when supported, the country code.
