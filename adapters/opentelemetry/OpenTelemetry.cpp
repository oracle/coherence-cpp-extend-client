/*
 * Copyright (c) 2027, Oracle and/or its affiliates.
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
#include "OpenTelemetry.hpp"
#include "opentelemetry/context/runtime_context.h"
#include "opentelemetry/trace/provider.h"
#include "opentelemetry/trace/propagation/http_trace_context.h"
#include "opentelemetry/trace/scope.h"

COH_OPEN_NAMESPACE3(coherence,util,tracing)
namespace ot = opentelemetry;
namespace
    {
    class Carrier : public ot::context::propagation::TextMapCarrier
        {
        public:
            TraceContext values;
            ot::nostd::string_view Get(ot::nostd::string_view key) const noexcept override
                {
                // Only traceparent/tracestate are accepted; no cache payload or baggage.
                for (const auto& entry : values)
                    if (key == entry.first) return entry.second;
                return {};
                }
            void Set(ot::nostd::string_view key, ot::nostd::string_view value) noexcept override
                {
                try { values[std::string(key.data(), key.size())] = std::string(value.data(), value.size()); }
                catch (...) { /* telemetry must not change cache behavior */ }
                }
        };

    class OtelSpan : public Span
        {
        public:
            explicit OtelSpan(ot::nostd::shared_ptr<ot::trace::Span> span)
                : m_span(std::move(span)), m_scope(new ot::trace::Scope(m_span)) {}
            ~OtelSpan() override { end(false); }
            TraceContext context() const override
                {
                Carrier carrier;
                ot::context::Context base;
                auto context = ot::trace::SetSpan(base, m_span);
                ot::trace::propagation::HttpTraceContext().Inject(carrier, context);
                return carrier.values;
                }
            void end(bool error) noexcept override
                {
                if (m_scope)
                    {
                    if (error) m_span->SetStatus(ot::trace::StatusCode::kError);
                    m_scope.reset();
                    m_span->End();
                    }
                }
        private:
            ot::nostd::shared_ptr<ot::trace::Span> m_span;
            std::unique_ptr<ot::trace::Scope> m_scope;
        };

    class OtelTracer : public Tracer
        {
        public:
            TraceContext capture() const override
                {
                Carrier carrier;
                ot::trace::propagation::HttpTraceContext().Inject(carrier,
                        ot::context::RuntimeContext::GetCurrent());
                return carrier.values;
                }
            std::shared_ptr<Span> start(const std::string& operation,
                    const TraceContext& parent, bool remote) override
                {
                auto tracer = ot::trace::Provider::GetTracerProvider()->GetTracer("oracle.coherence.cpp");
                ot::trace::StartSpanOptions options;
                options.kind = operation.size() >= 8 && operation.compare(operation.size() - 8, 8, ".request") == 0
                        ? ot::trace::SpanKind::kClient : ot::trace::SpanKind::kInternal;
                if (!parent.empty())
                    {
                    Carrier carrier;
                    carrier.values = parent;
                    // Empty extraction base prevents stale worker context from becoming
                    // the parent when an incoming carrier is invalid.
                    auto base = ot::context::Context().SetValue(ot::trace::kIsRootSpanKey, true);
                    auto context = ot::trace::propagation::HttpTraceContext().Extract(carrier, base);
                    auto span = ot::trace::GetSpan(context)->GetContext();
                    if (!remote && span.IsValid())
                        {
                        span = ot::trace::SpanContext(span.trace_id(), span.span_id(),
                                span.trace_flags(), false, span.trace_state());
                        context = ot::trace::SetSpan(context,
                                ot::nostd::shared_ptr<ot::trace::Span>(new ot::trace::DefaultSpan(span)));
                        }
                    options.parent = context;
                    }
                else if (remote)
                    {
                    // A received message with no context must not inherit another event.
                    options.parent = ot::context::Context().SetValue(ot::trace::kIsRootSpanKey, true);
                    }
                auto span = tracer->StartSpan(operation, options);
                if (!span->GetContext().IsValid()) return nullptr;
                span->SetAttribute("rpc.system", "coherence.extend");
                span->SetAttribute("rpc.method", operation);
                return std::make_shared<OtelSpan>(std::move(span));
                }
        };
    }
void installOpenTelemetry()
    {
    Tracing::setTracer(std::make_shared<OtelTracer>());
    }
COH_CLOSE_NAMESPACE3
