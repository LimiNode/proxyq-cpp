# Validation

The original draft at `de669df` passed its one CTest test. A separate set of 17 offline scenarios produced six passes and eleven differences from the intended contract. Its installed target also lacked an include directory. The new API expresses one request per observation. The scenarios below preserve those requirements without depending on the obsolete argument list. All checks execute in Release.

| Test | Coverage |
| --- | --- |
| [semantics](../tests/semantics.cpp) | Direct and unknown routes, foreign responses, target-only and IP-only checks, independent budgets, provider fallback, single source, operator identity, IPv4/IPv6 normalization and disagreements, 405, 407, 429 and rate limits |
| [operations](../tests/operations.cpp) | Cancel A, start B, finish A late, replace a running transport, destroy the service, re-enter from parsers and transports, reject excess work, finish out of order, expire cached evidence |
| [target statistics](../tests/target_statistics.cpp) | Missing and zero timings, age window, failures, even median, p95, grouping and ranking |
| [provider tests](../tests/provider_tests.cpp) | Four saved response formats, ambiguous origins, absent country, duplicate root keys (including escaped names), nested fields, raw and escaped NUL, cross-check with a third provider, attempt budgets, cache and statistics, bad schema and JSON, application-defined parser |
| [native](../tests/native.cpp) | Two loopback destinations, manual and worker modes, direct exclusion, HTTPS CONNECT, rejection of unregistered requests, manual expiry before dispatch (no request), timeout after dispatch (one request and a peer close), body limit, target policy, individual cancellation and an independent active client |
| [comparison](../examples/compare.cpp) | Two profiles and two targets with a different first candidate for each |
| [installed consumer](../tests/consumer/CMakeLists.txt) | Fresh installation, renamed prefix containing spaces, two translation units, independent core discovery and each enabled component |

## Reproduce

Run the [default build](../README.md#try-it-offline) for a standalone core. Vary `CMAKE_INSTALL_INCLUDEDIR` with a relative path such as `sdk/headers`. Header probes compile each enabled public header on its own. Tests use no public provider or external proxy. All profiles use C++17.

For the full build, install Kurlyk 1.2.1 and nlohmann/json 3.12.0. Supply their prefixes and the Asio include root when it is outside the system search path. Kurlyk's complete package also needs curl and OpenSSL.

```sh
cmake -S . -B build-full -DCMAKE_BUILD_TYPE=Release \
  -DPROXYQ_BUILD_PROVIDERS=ON -DPROXYQ_ENABLE_KURLYK=ON \
  -DCMAKE_PREFIX_PATH=/path/to/sdk -DKURLYK_ASIO_INCLUDE_DIR=/path/to/asio/include
cmake --build build-full --config Release
ctest --test-dir build-full -C Release -V
ctest --test-dir build-full -C Release --repeat until-fail:20 -R 'proxyq_(semantics|operations|target_statistics)$'
```

[CI](../.github/workflows/ci.yml) runs for pushes and pull requests. The [native script](../tests/native_ci.cmake) uses an installed full client on Linux. On Windows the test-only parent target uses the same HTTP headers with WebSocket, AUTH, OAuth and auto-init disabled, plus a pinned Schannel curl build. Set `PROXYQ_TEST_KURLYK_SOURCE_DIR` to that exact checkout only when reproducing the HTTP host fixture. No feature overrides are added to the exported ProxyQ targets.

| Test dependency | Revision |
| --- | --- |
| Kurlyk 1.2.1 | `8998ca6f167f7bfc6e34742149cbeafc2900eb7c` |
| nlohmann/json 3.12.0 | `55f93686c01528224f448c19128836e7df245f72` |
| Windows curl source | `e84766b621302deca6061aa5687a24e73bfaabbe` |

See the [route evidence proposal](kurlyk.md#proposed-upstream-extension-for-separate-review) before enabling any non-local network transport. Tests exercise HTTP diagnostics only. They do not establish production proxy attribution.
