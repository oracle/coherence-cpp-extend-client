/*
 * Copyright (c) 2027, Oracle and/or its affiliates.
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
#ifndef COH_TRACING_HPP
#define COH_TRACING_HPP

#include "coherence/lang/compatibility.hpp"
#include <map>
#include <memory>
#include <string>

COH_OPEN_NAMESPACE3(coherence,util,tracing)

/** String carrier shared by Extend and optional tracing adapters. */
typedef std::map<std::string, std::string> TraceContext;

/** A span and its thread-bound scope. End restores the previous scope.
 * Implementations must not throw from end(). A span must be ended on the
 * thread that started it. Contexts, rather than scopes, cross thread boundaries.
 */
class COH_EXPORT Span
    {
    public:
        virtual ~Span() = default;
        virtual TraceContext context() const = 0;
        virtual void end(bool error) noexcept = 0;
    };

/** Application-owned instrumentation adapter. No exporter is installed by Coherence.
 * Methods may be called concurrently. A null span means no instrumentation.
 */
class COH_EXPORT Tracer
    {
    public:
        virtual ~Tracer() = default;
        virtual TraceContext capture() const = 0;
        virtual std::shared_ptr<Span> start(const std::string& operation,
                const TraceContext& parent, bool remote) = 0;
    };

/** Optional process-wide tracing. The default is no-op with no SDK dependency.
 * Install before using caches. Replacing an adapter is thread safe; existing
 * spans finish with their original adapter. Disable after shutting down caches
 * and before destroying the application's telemetry provider.
 * Compile adapters and consumers with the same compiler/runtime ABI as the SDK.
 */
class COH_EXPORT Tracing
    {
    public:
        static void setTracer(std::shared_ptr<Tracer> tracer);
        static TraceContext capture() noexcept;
        static std::shared_ptr<Span> start(const std::string& operation,
                const TraceContext& parent = TraceContext(), bool remote = false) noexcept;
    };

COH_CLOSE_NAMESPACE3
#endif
