# ProxyQ

ProxyQ is a small C++17 library for diagnostics of operator-configured HTTP proxies. It keeps three results independent: transport/proxy health, target performance, and external IP information.

The first foundation release provides a deterministic `proxyq::ProxyService` core. Callers supply a transport adapter, which keeps tests offline and makes the evidence used for proxy attribution explicit. A successful HTTP status alone is never treated as proof that a configured proxy was used. Observations must report `TransportState::Used`.

## Build

```sh
cmake -S . -B build -DPROXYQ_BUILD_TESTS=ON
cmake --build build
ctest --test-dir build --output-on-failure
```

The library is header-only. Install it and consume `proxyq::proxyq` through the generated CMake package.

## Modes

`Single` checks the first configured provider. `Auto` tries providers in order and stops after a successful target observation. `CrossCheck` evaluates the requested providers and records external-IP discrepancies. Failures are retained as typed results, including timeouts, unavailable services, invalid responses, and missing data.

The transport adapter belongs to the integration layer. It must use only operator-configured proxies and approved targets. Proxy credentials, broker cookies, tokens, and target secrets are not sent to IP-information providers.

## Scope

This PR does not add live public-provider calls, public-proxy discovery, broker session switching, or MGC integration. Those require explicit contracts and local fixture qualification first.
