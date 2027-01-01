/*
 * Copyright (c) 2027, Oracle and/or its affiliates.
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
#include "OpenTelemetry.hpp"
#include "opentelemetry/sdk/trace/simple_processor_factory.h"
#include "opentelemetry/sdk/trace/tracer_provider_factory.h"
#include "opentelemetry/sdk/trace/tracer_provider.h"
#include "opentelemetry/sdk/trace/provider.h"
#include "opentelemetry/sdk/trace/exporter.h"
#include "opentelemetry/sdk/trace/span_data.h"
#include "opentelemetry/sdk/trace/samplers/always_off.h"
#include "opentelemetry/trace/provider.h"
#include "opentelemetry/trace/scope.h"
#include <iostream>
#include <stdexcept>
#include <thread>
#include <atomic>
namespace ct=coherence::util::tracing;
namespace ot=opentelemetry;
#define CHECK(x) do { if (!(x)) throw std::runtime_error(#x); } while (false)
class Exporter : public ot::sdk::trace::SpanExporter {
public:
    std::atomic<int> count{0};
    std::atomic<int> errors{0};
    std::unique_ptr<ot::sdk::trace::Recordable> MakeRecordable() noexcept override {
        return std::unique_ptr<ot::sdk::trace::Recordable>(new ot::sdk::trace::SpanData());
    }
    ot::sdk::common::ExportResult Export(const ot::nostd::span<std::unique_ptr<ot::sdk::trace::Recordable>>& records) noexcept override {
        count += records.size();
        for (const auto& record : records)
            if (static_cast<ot::sdk::trace::SpanData*>(record.get())->GetStatus() == ot::trace::StatusCode::kError) ++errors;
        return ot::sdk::common::ExportResult::kSuccess;
    }
    bool ForceFlush(std::chrono::microseconds) noexcept override { return true; }
    bool Shutdown(std::chrono::microseconds) noexcept override { return true; }
};
class ThrowingTracer : public ct::Tracer {
public:
    ct::TraceContext capture() const override { throw std::runtime_error("capture failure"); }
    std::shared_ptr<ct::Span> start(const std::string&, const ct::TraceContext&, bool) override {
        throw std::runtime_error("start failure");
    }
};
int main() {
    try {
        CHECK(!ct::Tracing::start("default"));
        CHECK(ct::Tracing::capture().empty());
        ct::installOpenTelemetry();
        CHECK(!ct::Tracing::start("sdk-noop"));
        auto exporter=std::unique_ptr<Exporter>(new Exporter());
        auto* recorded=exporter.get();
        auto processor=ot::sdk::trace::SimpleSpanProcessorFactory::Create(std::move(exporter));
        std::shared_ptr<ot::sdk::trace::TracerProvider> provider=ot::sdk::trace::TracerProviderFactory::Create(std::move(processor));
        ot::sdk::trace::Provider::SetTracerProvider(provider);
        auto first=ct::Tracing::start("outer");
        CHECK(first && !first->context().empty());
        auto parent=ct::Tracing::capture();
        auto nested=ct::Tracing::start("inner");
        CHECK(nested && nested->context()!=parent);
        nested->end(true);
        CHECK(ct::Tracing::capture()==parent);
        // Async scope restoration and malformed carrier isolation.
        std::atomic<bool> passed{false};
        std::thread worker([&] {
            auto remote=ct::Tracing::start("remote",parent,true);
            CHECK(remote && ct::Tracing::capture()!=parent);
            remote->end(false);
            CHECK(ct::Tracing::capture().empty());
            passed=true;
        });
        worker.join(); CHECK(passed);
        auto invalid=ct::Tracing::start("invalid",{{"traceparent","invalid"}},true);
        CHECK(invalid && invalid->context().at("traceparent").substr(3,32)!=parent.at("traceparent").substr(3,32));
        invalid->end(false);
        CHECK(ct::Tracing::capture()==parent);
        auto absent=ct::Tracing::start("absent",{},true);
        CHECK(absent && absent->context().at("traceparent").substr(3,32)!=parent.at("traceparent").substr(3,32));
        absent->end(false);
        CHECK(ct::Tracing::capture()==parent);
        ct::Tracing::setTracer(nullptr);
        CHECK(!ct::Tracing::start("disabled"));
        first->end(false);
        CHECK(recorded->count==5);
        CHECK(recorded->errors==1);
        provider->Shutdown();
        auto offExporter=std::unique_ptr<Exporter>(new Exporter());
        auto* offRecorded=offExporter.get();
        auto offProcessor=ot::sdk::trace::SimpleSpanProcessorFactory::Create(std::move(offExporter));
        std::shared_ptr<ot::sdk::trace::TracerProvider> offProvider=ot::sdk::trace::TracerProviderFactory::Create(
            std::move(offProcessor), ot::sdk::resource::Resource::GetDefault(),
            std::unique_ptr<ot::sdk::trace::Sampler>(new ot::sdk::trace::AlwaysOffSampler()));
        ot::sdk::trace::Provider::SetTracerProvider(offProvider);
        ct::installOpenTelemetry();
        ct::TraceContext unsampled{{"traceparent","00-11111111111111111111111111111111-2222222222222222-00"}, {"tracestate","test=value"}};
        auto off=ct::Tracing::start("unsampled",unsampled,true);
        CHECK(off);
        CHECK(off->context().at("traceparent").substr(3,32)==std::string(32,'1'));
        CHECK(off->context().at("traceparent").substr(53)=="00");
        CHECK(off->context().at("tracestate")=="test=value");
        off->end(false);
        CHECK(offRecorded->count==0);
        CHECK(ct::Tracing::capture().empty());
        ct::Tracing::setTracer(std::make_shared<ThrowingTracer>());
        CHECK(!ct::Tracing::start("adapter-failure"));
        CHECK(ct::Tracing::capture().empty());
        ct::Tracing::setTracer(nullptr);
        offProvider->Shutdown();
        std::cout<<"Trace context/no-op/concurrency checks passed"<<std::endl;
        return 0;
    } catch(const std::exception& error) { std::cerr<<error.what()<<std::endl; return 1; }
}
