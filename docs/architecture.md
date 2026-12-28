# ProxyQ foundation architecture

The public core intentionally does not know about libcurl or Kurlyk. `Transport` is the only integration seam. An adapter may map Kurlyk response metrics into `HttpObservation`, but it must preserve `Used`, `Direct`, and `Unknown` separately. This avoids counting a `NO_PROXY` direct response as a healthy proxy.

`DiagnosticReport::targets` is keyed by target ID, so a provider or proxy is never ranked globally across unrelated broker endpoints. `CrossCheck` records disagreement without choosing a winner. Series generation and cancellation prevent a caller from accidentally treating a cancelled run as a fresh observation.
