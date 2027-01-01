# Optional OpenTelemetry adapter

The core Coherence SDK has no OpenTelemetry dependency. Its default tracing
provider is no-op. This separate static adapter uses the application's global
OpenTelemetry provider and W3C `traceparent`/`tracestate` propagation. It does not
install an exporter, change sampling, or transmit baggage, cache keys, or values.

Build the core SDK normally, then build the adapter against its public installed
headers and library. The CI reference is OpenTelemetry C++ 1.30.0, built with
C++17 and `WITH_STL=CXX17`. Use the same OpenTelemetry ABI, compiler, C++ runtime,
and debug/release configuration in the adapter and application. In particular,
match the MSVC runtime and iterator debugging settings. When the SDK contains
both libraries, CMake selects `coherence-debug` for Debug and `coherence` for
Release configurations, including Visual Studio multi-configuration builds.
For a TLS-enabled SDK,
make its OpenSSL library directory available during linking and execution
(`LD_LIBRARY_PATH` on Linux, `DYLD_LIBRARY_PATH` on macOS, `PATH` on Windows). The adapter is linked
into the application so it uses the same OpenTelemetry global provider and
thread context as application instrumentation.

```sh
cmake -S adapters/opentelemetry -B build/otel-adapter \
  -DCOHERENCE_ROOT=/path/to/coherence-sdk \
  -DCMAKE_PREFIX_PATH=/path/to/opentelemetry-install \
  -DCMAKE_BUILD_TYPE=Release
cmake --build build/otel-adapter --config Release
cmake --install build/otel-adapter --config Release --prefix /path/to/adapter
```

Link `coherence_opentelemetry`, the matching Coherence shared library, and the
application's OpenTelemetry SDK/exporter. `OpenTelemetry.hpp` is installed under
`include/coherence/opentelemetry`. Applications building the adapter as a CMake
subdirectory can link its `coherence_opentelemetry` target directly.

After configuring the application's OpenTelemetry provider and before using
caches:

```cpp
#include "OpenTelemetry.hpp"

coherence::util::tracing::installOpenTelemetry();
// Run cache operations within application-owned OpenTelemetry spans.
// At application shutdown, after all caches and callbacks have stopped:
coherence::util::tracing::Tracing::setTracer(nullptr);
// Then flush and shut down the application's telemetry provider.
```

Without a configured OpenTelemetry provider, installing the adapter remains
no-op. The application controls sampling and export. Unsampled valid contexts
are propagated; span recording and context propagation are separate decisions.
Adapter failures are isolated from cache operations. A custom provider can
implement the SDK's neutral `Tracer`/`Span` interfaces without exposing any
OpenTelemetry type through the core SDK headers.

## Protocol and lifecycle

The client advertises NamedCache 12 and CacheService 2, negotiating down for older
servers. CE 14.1.1.0.x and 14.1.2.0.x keep ordinary cache operations without trace
propagation. The 15.1.1.0.x, 26.1.0.0.x, 26.10.x and 27.01-SNAPSHOT lines support
tracing when their Java tracing runtime is configured. NamedCache 13 continuous
aggregation is outside this feature.

The wire map in `TracingCodec.cpp` follows Java CE `48e588cc1185`: 27 NamedCache
message families and two CacheService request types. Tracing properties are
appended after existing message fields and omitted on legacy protocols.
`NoStorageMembers` is a notification with no request ID, as in Java; its tracing
carrier occupies property 0.

A synchronous request span covers submission, response/error, and timeout. Post
and receive spans identify their message type; asynchronous listeners capture
the received event's context and restore the dispatcher thread's previous scope
on completion. Reentrant callbacks can make cache calls under that event span.
Contexts are stored on individual messages/tasks, never on a channel or listener
registration. Each new connection negotiates capabilities again. Error status
is recorded without copying exception text or cache payloads into attributes.
Timeouts do not imply the remote operation was cancelled or rolled back.

## Verification

The core CxxTest suite checks all wire property indexes, round trips, legacy
omission, and service version negotiation. `trace-context-test` checks the default
no-op provider, nested scopes, asynchronous capture/restoration, malformed parent
isolation, and disabling the adapter while spans are active.

The existing native Ant/CxxTest and TLS matrices remain in place. The TLS workflow
also builds the adapter using a staged public SDK and runs `trace-probe` against
two separate Java members: a storage-disabled Extend proxy and a storage member.
Both members must complete a storage operation before client testing begins;
a listening proxy alone does not establish fixture readiness.
Each of the six exact CE versions is tested with tracing enabled and disabled,
direct and NameService-discovered endpoints, and plaintext, TLS and mTLS.

Assertions cover real cache acquisition, CRUD, processors, aggregation, queries,
listener delivery, concurrent callers, reentrant callbacks, remote errors,
timeouts, late responses and fresh connections. Exported trace IDs **and parent
ancestry** must connect C++ to proxy to storage on capable servers. Disabled and
legacy lanes must retain cache behavior without correlating server spans to the
application trace. Raw spans, Java logs, and per-case JSON results are retained
as CI artifacts. The fixture explicitly registers only its own test processor
with the server execution policy.
