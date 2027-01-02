/*
 * Copyright (c) 2027, Oracle and/or its affiliates.
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
#include "coherence/util/tracing/Tracing.hpp"
#include <atomic>

COH_OPEN_NAMESPACE3(coherence,util,tracing)
namespace
    {
    std::shared_ptr<Tracer>& provider()
        {
        static std::shared_ptr<Tracer> value;
        return value;
        }
    }

void Tracing::setTracer(std::shared_ptr<Tracer> tracer)
    {
    std::atomic_store(&provider(), std::move(tracer));
    }

TraceContext Tracing::capture() noexcept
    {
    try
        {
        auto tracer = std::atomic_load(&provider());
        return tracer ? tracer->capture() : TraceContext();
        }
    catch (...) { return TraceContext(); }
    }

std::shared_ptr<Span> Tracing::start(const std::string& operation,
        const TraceContext& parent, bool remote) noexcept
    {
    try
        {
        auto tracer = std::atomic_load(&provider());
        return tracer ? tracer->start(operation, parent, remote) : nullptr;
        }
    catch (...) { return nullptr; }
    }
COH_CLOSE_NAMESPACE3
