# Local Kurlyk transport

[Adapter](../include/proxyq/KurlykTransport.hpp) · [Native checks](../tests/native.cpp) · [Loopback responders](../tests/loopback.py)

## What is available in 1.2.1

`proxyq::KurlykTransport` accepts a saved profile ID and revision, a loopback proxy port, a list of allowed endpoint IDs, URLs and methods, and an optional CA file. Every URL must use HTTP or HTTPS with an explicit `127.0.0.1` port and path. No URL, profile, revision or method outside the registry is submitted. The adapter implements a local integration test for an application-owned runtime. It cannot reach the public provider descriptors.

The host initializes Kurlyk once and drives its worker or calls `kurlyk::process()` from another thread. Set `KURLYK_AUTO_INIT=0` consistently when the application owns initialization. Use `check_async` to avoid blocking the processor. Wait for operations to finish before shutting down the shared runtime.

Each attempt creates a new `kurlyk::HttpRequest` with a unique native ID and a fresh set of headers. No broker cookies, credentials, referer or application tokens are copied. The adapter submits one HEAD or GET, disables automatic redirects and retries, and sets a body cap (at most 1 MiB) and a receive budget (four times the cap plus 128 KiB). Kurlyk uses integer seconds. The adapter also observes the plan's shorter monotonic deadline and polls cancellation at intervals up to 5 ms. It sends `try_cancel_request_by_id` for its own request only. An outstanding native callback owns its completion state independently of the service.

| Field | Interpretation |
| --- | --- |
| HTTP status | Received status when available. Synthetic 451/499 codes on native transport failures are excluded. |
| Timing | Kurlyk gives cumulative seconds from libcurl. ProxyQ converts available values to microseconds. An unavailable phase is empty. A measured zero TTFB on an HTTP response is preserved. |
| Errors | DNS, timeout, TLS, response limits and general unavailability remain distinguishable. HTTP policies are applied by the core. |
| Route | Always `Unknown` with this adapter. Kurlyk 1.2.1 exports no per-request fact of proxy use. |
| Connection reuse | `Unknown`. A fast response or zero connect time cannot establish reuse. |

The local fixture records the receiving socket independently of the library. With no exclusion, a proxy stub answers the HEAD. With `NO_PROXY=127.0.0.1`, the target answers directly. Both return 200. Neither enters the ranking. The HTTPS check accepts a CONNECT to the fixture authority only and terminates TLS locally with a temporary certificate. No request is forwarded. Only a child process receives the selected environment.

The adapter never chooses a direct fallback. A system exclusion can still cause libcurl to use the direct path. Returning `Unknown` prevents incorrect scoring but cannot prevent an external direct connection. This is the reason for the loopback restriction.

## Sharing Kurlyk with RateWeaver

Select the full client in the **common parent directory** before loading either library. Use a fresh installation prefix and consumer build directory after upgrading an older HTTP-only SDK. The following example uses both JSON provider components and one application-owned network runtime.

```cmake
find_package(kurlyk 1.2.1 EXACT CONFIG REQUIRED)
find_package(rateweaver 0.2.0 EXACT CONFIG REQUIRED COMPONENTS service providers)
find_package(proxyq 0.1.0 EXACT CONFIG REQUIRED COMPONENTS kurlyk providers)

get_target_property(selected rateweaver_deps::kurlyk INTERFACE_LINK_LIBRARIES)
if(NOT selected STREQUAL "kurlyk::kurlyk")
    message(FATAL_ERROR "Select the full Kurlyk client before loading RateWeaver")
endif()

target_link_libraries(app PRIVATE rateweaver::service rateweaver::providers
                                  proxyq::kurlyk proxyq::providers)
target_compile_definitions(app PRIVATE KURLYK_AUTO_INIT=0)
```

RateWeaver can select `RateWeaverKurlykHttp::client` if it finds the HTTP bundle first. Loading full Kurlyk later leaves that original choice in place. Linking both clients can disable WebSocket and supply conflicting AUTH and OAuth definitions. The check above catches that case during configuration. Changing header order cannot repair it. The standalone RateWeaver support for a full 1.2.0 client does not lower ProxyQ's 1.2.1 requirement.

With source checkouts, create one full `kurlyk::kurlyk` target in the parent and make the common Time Shield and JSON targets visible to both subdirectories. Use the same selection check and application target settings as above after the two subdirectories.

```cmake
find_package(kurlyk 1.2.1 EXACT CONFIG REQUIRED)
find_package(TimeShield 2.0 CONFIG REQUIRED)
find_package(nlohmann_json 3.11 CONFIG REQUIRED)
set(RATEWEAVER_DEPENDENCY_MODE EXISTING CACHE STRING "Use parent targets" FORCE)
set(RATEWEAVER_ENABLE_KURLYK ON)
set(RATEWEAVER_BUILD_PROVIDERS ON)
set(RATEWEAVER_INSTALL OFF)
set(PROXYQ_ENABLE_KURLYK ON)
set(PROXYQ_BUILD_PROVIDERS ON)
add_subdirectory(rateweaver-cpp)
add_subdirectory(proxyq-cpp)
```

Verify both include orders in separate translation units. Inspect the compiler dependencies for one Kurlyk include root and the same JSON headers. In this example both translation units require HTTP, WebSocket, AUTH and OAuth enabled and `KURLYK_AUTO_INIT=0`. Apply these settings consistently to every target using that runtime. Let the host initialize the network once and stop it after both services and other clients have finished.

## Proposed upstream extension for separate review

No public Kurlyk changes are part of this adapter. For a future transport, add optional facts to the final [HTTP response](https://github.com/LimiNode/kurlyk/blob/v1.2.1/include/kurlyk/http/data/HttpResponse.hpp) and propagate them to the high-level checker.

1. For the completed easy handle, query [CURLINFO_USED_PROXY](https://curl.se/libcurl/c/CURLINFO_USED_PROXY.html) when compiled and running with libcurl 8.7.0 or newer. Map a supported, successful query to proxy use or a direct connection. Keep an unknown value on unsupported versions, failed queries, missing native observations or ambiguous cancellation. Do not infer use from `reachable`, a status code, timing, configuration or IP differences.
2. That flag establishes use of **a** proxy. Require a verified explicit assignment of the selected profile to that exact request, retaining its native ID and configuration revision through completion. Keep the environment policy intact. A direct bypass must be reported and excluded from scoring. Before enabling public traffic, agree on whether a host requires a guaranteed proxy route before sending any request.
3. Consider [CURLINFO_NUM_CONNECTS](https://curl.se/libcurl/c/CURLINFO_NUM_CONNECTS.html) separately. For a successful single transfer without redirects or retries, new connection counts can help distinguish fresh and reused connections. Leave ambiguous cases unknown.
4. Qualify HTTP, HTTPS CONNECT, exclusion, unsupported libcurl, cancellation and another simultaneous client in both processing modes. Preserve existing result fields, host configuration, admission and shutdown behavior.

### Per-attempt contract to review

Collect the facts on the processing thread at transfer completion, before releasing the easy handle. The following three decisions are independent.

| Question | Evidence | Inconclusive case |
| --- | --- | --- |
| Did libcurl report a proxy for this transfer? | Check the compile-time headers, the loaded library version and the return value of `curl_easy_getinfo`. Preserve the boolean value only for a completed transfer with an attributable response. | Missing capability, cancellation, an incomplete transfer or a failed query gives `Unknown`. |
| Does the observation belong to the requested profile? | Bind the application request ID, native ID, generation, attempt and saved profile revision to one explicit assignment before submission. Require a matching completion and a host policy excluding other proxy sources and untracked proxy chains. | Environment-only selection, stale completion, a replaced configuration or an ambiguous chain cannot establish the profile. |
| Was a connection reused? | Retain the successful new-connection count independently. For a completed single HTTP exchange without redirects, retries or multiplexing, a zero count can indicate reuse. | An error, redirect, retry, multiplexed transfer or missing measurement leaves reuse unknown. |

Only a positive use observation with a verified binding can produce `Used` for the selected profile. A verified direct transfer stays `Direct`. Preserve a raw positive observation without a binding as `Unknown` for scoring. Never store credentials or proxy URLs in these facts. Keep the existing callback, admission and cancellation contracts.

Before implementing this in Kurlyk, compare local origin and stub counters with the reported use flag for the same HTTP status, including a localhost exclusion. Exercise a second request over a kept-alive connection, a fresh connection, HTTPS CONNECT, cancellation and a different client. An unavailable flag must leave route evidence unknown even when the HTTP response is successful. Perform these checks without public endpoints.
