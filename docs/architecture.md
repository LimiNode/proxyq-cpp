# Diagnostic contract

[Public types](../include/proxyq/types.hpp) · [Service](../include/proxyq/ProxyService.hpp) · [Statistics](../include/proxyq/statistics.hpp)

## One series

A `CheckPlan` identifies an enabled, saved profile by ID and revision. A profile revision must change when its route changes. A target ID must identify a fixed endpoint and response policy. Use separate IDs for a site and its API. IDs are non-secret labels. The application owns admission to its endpoint registry and any access data.

A valid plan can request one target, IP information, or both. The service processes the target first and retains every accepted sample, including failures. It does not derive a target measurement from the provider results. A zero budget turns off that branch. A plan with a missing profile ID, version zero, an invalid enabled endpoint, duplicate provider IDs, an unknown explicit single source or more than 32 sources is rejected before dispatch. Endpoints require a nonempty ID and URL, a positive body limit and a timeout from 1 to 60,000 ms.

| Result | Interpretation |
| --- | --- |
| `route` | Counts matched observations by route, including HTTP errors. A confirmed proxy 407 stops the series. |
| `target_results` | Actual attempts against the approved target. Each has its own method, status, failure and optional cumulative timing. |
| `provider_results` | Provider attempts, including partial data and reasons for failure. Geography belongs to the IP in that observation. |
| `ip_status` | Disabled, insufficient evidence, complete, or conflicting. No implicit winner on conflict. |
| `paused` | Suppressed endpoints and the remaining wait. A pause consumes no request budget. |

A transport receives only one URL per call and returns a `Reply` constructed from that request. Preserve the correlation fields when binding an asynchronous native completion. ProxyQ checks the request number, series generation, attempt, profile ID and revision, endpoint kind and ID, and method. A mismatch produces `WrongRequest` without copying the foreign status, timing, route or IP. The native adapter remains responsible for the truth of the evidence. Relabelling an unrelated response inside a transport violates the contract.

## HTTP and evidence

- `TransportState::Used` means the transport has verified use of the selected profile on that particular request. `Direct` and `Unknown` do not qualify. Configuration, HTTP success, IP address and latency alone cannot prove the path.
- A target accepts an explicitly listed 2xx status. The default is HEAD and 200. A 405 allows a single GET only with `allow_get_after_405`, a remaining target attempt and no confirmed direct route. The target budget defaults to two, including that optional fallback. A 401, 403, 405, 429 or redirect has a separate classification. Do not follow redirects or silently retry without a proxy.
- A confirmed proxy 407 stops further submissions for this profile. An unverified 407 preserves the status without assigning an authentication failure to a particular proxy. A failure at an IP service does not erase the target response.
- Transport failures and parser exceptions become typed results. The service drops raw bodies and exception text. Adapters enforce limits while receiving, avoid cookies and per-application headers, and treat credentials as host-owned. A parser consumes its view before returning.
- Provider starts are spaced by `min_interval`. Failures apply the source's cooldown. A 429 pauses that endpoint across this service's profiles for at least its cooldown and the supplied Retry-After (default 60 seconds, clamped to 1 second through 24 hours). Reservations use a monotonic clock under the service lock. Multiple processes must coordinate any shared provider quota themselves.

See [providers](providers.md) for mode selection, partial results and independent operators.

## Lifetime and concurrency

Each admitted series owns its plan, cancellation flag, shared state and a snapshot of the transport. Generation assignment and capacity reservation precede worker creation. Synchronous and asynchronous calls share a limit of two by default, configurable from 1 through 16. There is no waiting queue. Excess calls return `Busy`. An asynchronous refusal has a ready future. The service tracks at most 128 distinct endpoint keys across its lifetime and refuses new keys at capacity. Reuse stable IDs.

```cpp
auto job = service.check_async(plan);
// The caller can cancel this generation while another series progresses.
service.cancel(job.generation);
auto report = job.result.get();
```

- `cancel(generation)` addresses one series. `cancel()` marks all currently admitted series. A later submission never reuses or resets an older cancellation flag.
- Acceptance of a result and cancellation are ordered by the same lock. Already accepted samples can appear in a cancelled report. A late reply cannot record a success, populate the cache or launch the next provider. A cancelled operation retains its capacity slot until its running call returns.
- `set_transport` cancels active work and clears history. Existing callbacks keep the previous callable alive. Endpoint counters and pauses survive replacement. Transport and parser code runs without the service mutex. Shared transports must support the configured concurrency and observe `request.cancelled()`.
- `stop()` is terminal, idempotent and nonblocking. Destruction requests the same stop. The worker holds no pointer to the service. Operations own their state, and the caller owns the lifetime of anything captured by reference. From outside callbacks, check the return value of `wait_idle(timeout)` and retrieve the futures before destroying resources. Releasing the last future returned by `std::async` can wait for its worker. Native cancellation can settle later on the host's network processor.
- A blocking third-party callback cannot be forcibly interrupted. It must observe the deadline and cancellation itself. Do not block a thread that must advance the transport.

## History and comparison

`history()` copies the last 256 accepted attempts. `cached_ip(profile, provider_id, max_age)` selects the latest successful generation for the exact profile revision within a positive TTL. The caller chooses when to consult the cache. Reading it never adds a synthetic success. `stats(kind, id)` counts reserved attempts, confirmed successes and HTTP 429 responses, including across profile revisions.

`summarize` uses one target ID, method, connection condition and time window. It groups by profile ID and revision. Failures count in the denominator. The median uses measured successes only, including real zeroes. For an even sample count it averages the middle pair to microsecond precision. Nearest-rank p95 starts at 20 measured samples. Each row includes the age of its oldest observation. Connect, TLS, TTFB and total are cumulative durations from request start. Do not add them.

`rank_targets` excludes zero-success rows and returns no ranking when connection reuse is unknown. For comparable observations, higher availability precedes lower median TTFB. A missing median follows a known one at equal availability. [The example](../examples/compare.cpp) alternates two profiles and produces these synthetic results.

| Target | Profile | Successful attempts | Median TTFB |
| --- | --- | --- | --- |
| site | A | 5/5 | 92 ms |
| site | B | 5/5 | 104 ms |
| api | B | 5/5 | 92 ms |
| api | A | 5/5 | 104 ms |

Five samples give a preliminary comparison for one endpoint. An HTTPS response establishes no guarantee about WebSocket, login or other operations.
