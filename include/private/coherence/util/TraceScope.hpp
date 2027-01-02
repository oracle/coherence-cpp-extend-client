/*
 * Copyright (c) 2027, Oracle and/or its affiliates.
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
#ifndef COH_TRACE_SCOPE_HPP
#define COH_TRACE_SCOPE_HPP
#include "coherence/util/tracing/Tracing.hpp"
#include <exception>

COH_OPEN_NAMESPACE2(coherence,util)
/** Restores thread context and ends spans on every exit, including exceptions. */
class TraceScope
    {
    public:
        TraceScope(const std::string& operation,
                const tracing::TraceContext& parent = tracing::TraceContext(),
                bool remote = false, bool enabled = true)
            : m_span(enabled ? tracing::Tracing::start(operation, parent, remote) : nullptr),
              m_exceptions(std::uncaught_exceptions()), m_error(false) {}
        ~TraceScope()
            {
            if (m_span) m_span->end(m_error || std::uncaught_exceptions() > m_exceptions);
            }
        tracing::TraceContext context() const noexcept
            {
            try { return m_span ? m_span->context() : tracing::TraceContext(); }
            catch (...) { return tracing::TraceContext(); }
            }
        void failed() { m_error = true; }
        TraceScope(const TraceScope&) = delete;
        TraceScope& operator=(const TraceScope&) = delete;
    private:
        std::shared_ptr<tracing::Span> m_span;
        int m_exceptions;
        bool m_error;
    };
COH_CLOSE_NAMESPACE2
#endif
