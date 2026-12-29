# ProxyQ

[Русский](README-RU.md) · [API and lifetime](docs/architecture.md) · [Providers](docs/providers.md) · [Kurlyk integration](docs/kurlyk.md)

ProxyQ is a C++17 header-only library for checking a saved proxy profile against an approved HTTP endpoint. It keeps **route evidence**, **the target response** and **exit IP information** separate. A failed geolocation lookup leaves a good target measurement intact.

This is a draft API. The core works offline with an application-supplied transport. The optional Kurlyk 1.2.1 adapter accepts **loopback fixtures only**. Kurlyk does not expose the actual route, so the adapter returns `Unknown` even after HTTP 200. Only observations with a confirmed `Used` route can count toward availability or IP confirmation.

## Try it offline

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
cmake --install build --config Release --prefix ./sdk
```

The [example](examples/compare.cpp) alternates two profiles for each of two fictional endpoints. The preferred profile changes with the endpoint. Timings are HTTP time to first byte (TTFB). The library never switches a running connection.

```cpp
#include <proxyq/proxyq.hpp>

#include <utility>

proxyq::DiagnosticReport measure(proxyq::Transport transport) {
    proxyq::ProxyService service(std::move(transport));
    proxyq::CheckPlan plan;
    plan.proxy = {"office", 1}; // Saved profile ID and configuration revision.
    plan.target = proxyq::TargetConfig{"site", "https://site.invalid/health"};
    return service.check(plan); // One HEAD, no IP providers.
}
```

A transport receives a single `Request` and constructs a `Reply` from that request. It must bind the native completion to the original request, enforce the deadline and body limit, and supply trustworthy route evidence. Keep credentials, cookies and application headers in the host. A provider request never includes the target URL.

## CMake components

Use CMake 3.21 or later. Set `CMAKE_PREFIX_PATH` to the relocated SDK and any dependency prefixes.

```cmake
find_package(proxyq 0.1.0 EXACT CONFIG REQUIRED)
target_link_libraries(app PRIVATE proxyq::proxyq)
```

| Feature | Build option | Component and target | Header |
| --- | --- | --- | --- |
| Operations and comparison | Always | `proxyq::proxyq` | `<proxyq/proxyq.hpp>` |
| JSON provider descriptors and parsers | `PROXYQ_BUILD_PROVIDERS=ON` | `providers`, `proxyq::providers` | `<proxyq/providers.hpp>` |
| Local Kurlyk transport | `PROXYQ_ENABLE_KURLYK=ON` | `kurlyk`, `proxyq::kurlyk` | `<proxyq/KurlykTransport.hpp>` |

For both optional components, use `find_package(proxyq CONFIG REQUIRED COMPONENTS providers kurlyk)`. Provide `nlohmann_json::nlohmann_json` (3.11+) and `kurlyk::kurlyk` (1.2.1) through the parent or installed packages. The core needs only C++17 and system threads. The build downloads no dependencies. Native tests use Python 3 and the OpenSSL command-line tool to create a temporary local certificate.

When using RateWeaver in the same process, [select full Kurlyk first](docs/kurlyk.md#sharing-kurlyk-with-rateweaver) in the parent project. The example checks the selected target before building the application.

## Choosing a check

- Leave `providers` empty or set `provider_budget = 0` for target-only operation. Omit `target` or set `target_budget = 0` for IP only.
- `Single` uses `single_provider_id` or the first configured source. `Auto` advances until the requested IP or IP and country are available. `CrossCheck` compares independent operators within one address family. One usable source yields `Insufficient`.
- `check_async` returns a generation and a future. Cancel one generation with `service.cancel(job.generation)`. Retain the future and obtain its report with `job.result.get()`. Call `stop()` and `wait_idle(timeout)` before tearing down resources used by adapters.

See the [contract](docs/architecture.md) for concurrency, cooldowns, history and comparison rules. [Validation](docs/validation.md) describes the local fixtures, relocation checks and supported build profiles.
