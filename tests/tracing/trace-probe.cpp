/*
 * Copyright (c) 2027, Oracle and/or its affiliates.
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
#include "OpenTelemetry.hpp"
#include "coherence/net/CacheFactory.hpp"
#include "coherence/net/NamedCache.hpp"
#include "coherence/util/AbstractMapListener.hpp"
#include "coherence/util/MapEvent.hpp"
#include "coherence/util/filter/AlwaysFilter.hpp"
#include "coherence/util/processor/ExtractorProcessor.hpp"
#include "coherence/util/extractor/IdentityExtractor.hpp"
#include "coherence/util/aggregator/Count.hpp"
#include "coherence/net/RequestTimeoutException.hpp"
#include "coherence/util/HashSet.hpp"
#include "coherence/util/processor/AbstractProcessor.hpp"
#include "coherence/util/processor/PriorityProcessor.hpp"
#include "coherence/io/pof/SystemPofContext.hpp"
#include "opentelemetry/exporters/ostream/span_exporter_factory.h"
#include "opentelemetry/sdk/trace/simple_processor_factory.h"
#include "opentelemetry/sdk/trace/tracer_provider_factory.h"
#include "opentelemetry/sdk/trace/tracer_provider.h"
#include "opentelemetry/sdk/trace/provider.h"
#include "opentelemetry/trace/provider.h"
#include "opentelemetry/trace/scope.h"
#include <atomic>
#include <chrono>
#include <fstream>
#include <iostream>
#include <thread>

using namespace coherence::lang;
using namespace coherence::net;
using namespace coherence::util;
namespace ct = coherence::util::tracing;
namespace ot = opentelemetry;

class TraceTestProcessor : public class_spec<TraceTestProcessor,
        extends<processor::AbstractProcessor>, implements<coherence::io::pof::PortableObject> > {
    friend class factory<TraceTestProcessor>;
    int m_delay;
protected:
    TraceTestProcessor(int delay = 0) : m_delay(delay) {}
public:
    void readExternal(coherence::io::pof::PofReader::Handle in) override { m_delay = in->readInt32(0); }
    void writeExternal(coherence::io::pof::PofWriter::Handle out) const override { out->writeInt32(0, m_delay); }
};
COH_REGISTER_PORTABLE_CLASS(22221, TraceTestProcessor);

class Listener : public class_spec<Listener, extends<AbstractMapListener> > {
    friend class factory<Listener>;
public:
    std::atomic<int> events{0};
    std::atomic<int> contexts{0};
    std::atomic<int> errors{0};
    FinalHandle<NamedCache> cache;
protected:
    Listener(NamedCache::Handle c) : cache(self(), c) {}
public:
    void entryInserted(MapEvent::View) override { seen(); }
    void entryUpdated(MapEvent::View) override { seen(); }
    void entryDeleted(MapEvent::View) override { seen(); }
    void seen() {
        if (!ct::Tracing::capture().empty()) ++contexts;
        try {
            auto before = ct::Tracing::capture();
            cache->get(String::create("reentrant"));
            if (before != ct::Tracing::capture()) ++errors;
        } catch (...) { ++errors; }
        ++events;
    }
};

int main(int argc, char** argv) {
    if (argc != 5) { std::cerr << "trace-probe config trace-output enabled|disabled capable|legacy\n"; return 2; }
    bool enabled = std::string(argv[3]) == "enabled";
    bool capable = std::string(argv[4]) == "capable";
    std::ofstream output(argv[2]);
    auto exporter = ot::exporter::trace::OStreamSpanExporterFactory::Create(output);
    auto processor = ot::sdk::trace::SimpleSpanProcessorFactory::Create(std::move(exporter));
    std::shared_ptr<ot::sdk::trace::TracerProvider> provider = ot::sdk::trace::TracerProviderFactory::Create(std::move(processor));
    ot::sdk::trace::Provider::SetTracerProvider(provider);
    if (enabled) ct::installOpenTelemetry();
    auto tracer = ot::trace::Provider::GetTracerProvider()->GetTracer("cpp.tracing.test");
    try {
        CacheFactory::configure(CacheFactory::loadXmlFile(String::create(argv[1])));
        auto root = tracer->StartSpan("cpp.cache.operations");
        {
            ot::trace::Scope scope(root);
            auto original = ct::Tracing::capture();
            auto cache = CacheFactory::getCache("extend-compatibility");
            auto listener = Listener::create(cache);
            cache->addMapListener(listener);
            String::View key = String::create("trace-key");
            String::View value = String::create("value");
            cache->put(key, value);
            if (!value->equals(cache->get(key))) throw std::runtime_error("cache value mismatch");
            auto result = cache->invoke(key, processor::ExtractorProcessor::create(extractor::IdentityExtractor::getInstance()));
            if (!value->equals(result)) throw std::runtime_error("processor result mismatch");
            cache->aggregate(Filter::View(filter::AlwaysFilter::getInstance()), aggregator::Count::create());
            cache->entrySet(filter::AlwaysFilter::getInstance());
            cache->remove(key);
            for (int i=0; i<100 && listener->events.load()<2; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(50));
            if (listener->events.load()<2) throw std::runtime_error("listener did not deliver events");
            if (enabled && capable && listener->contexts.load()<2) throw std::runtime_error("listener lost trace context");
            cache->removeMapListener(listener);
            if (listener->errors) throw std::runtime_error("reentrant listener context/cache failure");
            bool rejected = false;
            try { cache->invoke(key, TraceTestProcessor::create()); }
            catch (Exception::View error) {
                if (std::string(error->getMessage()->getCString()).find("expected trace test error") == std::string::npos) throw;
                rejected = true;
            }
            if (!rejected) throw std::runtime_error("server exception was not delivered");
            auto slow = processor::PriorityProcessor::create(TraceTestProcessor::create(500));
            slow->setRequestTimeoutMillis(50);
            bool timedOut = false;
            try { cache->invoke(key, slow); }
            catch (RequestTimeoutException::View) { timedOut = true; }
            if (!timedOut) throw std::runtime_error("slow operation did not time out");
            std::this_thread::sleep_for(std::chrono::milliseconds(700));
            cache->put(key, value);
            if (!value->equals(cache->get(key))) throw std::runtime_error("cache failed after timeout");
            cache->remove(key);
            if (original != ct::Tracing::capture()) throw std::runtime_error("caller context leaked");
            CacheFactory::releaseCache(cache);
        }
        root->End();
        if (!ct::Tracing::capture().empty()) throw std::runtime_error("root context leaked");
        // Two callers must retain distinct traces, including cache acquisition.
        std::atomic<int> errors{0};
        auto worker = [&](int index) {
            try {
                auto parent = tracer->StartSpan("cpp.concurrent." + std::to_string(index));
                {
                    ot::trace::Scope scope(parent);
                    auto before = ct::Tracing::capture();
                    auto cache = CacheFactory::getCache("extend-compatibility");
                    String::View key = String::create(("thread-"+std::to_string(index)).c_str());
                    cache->put(key, key);
                    if (!key->equals(cache->get(key))) ++errors;
                    cache->remove(key);
                    if (before != ct::Tracing::capture()) ++errors;
                }
                parent->End();
                if (!ct::Tracing::capture().empty()) ++errors;
            } catch (...) { ++errors; }
        };
        std::thread a(worker, 1), b(worker, 2); a.join(); b.join();
        if (errors) throw std::runtime_error("concurrent trace/cache failure");
        CacheFactory::shutdown();
        // New channel generation must not retain the previous caller's context.
        CacheFactory::configure(CacheFactory::loadXmlFile(String::create(argv[1])));
        auto reconnect = tracer->StartSpan("cpp.reconnect");
        {
            ot::trace::Scope scope(reconnect);
            auto cache = CacheFactory::getCache("extend-compatibility");
            String::View key = String::create("reconnect");
            cache->put(key, key);
            if (!key->equals(cache->get(key))) throw std::runtime_error("reconnect cache mismatch");
            cache->remove(key);
            CacheFactory::destroyCache(cache);
            CacheFactory::shutdown();
        }
        reconnect->End();
        ct::Tracing::setTracer(nullptr);
        provider->ForceFlush();
        provider->Shutdown();
        std::cout << "TRACE_CACHE_OK " << (enabled ? "enabled" : "disabled") << " " << (capable ? "capable" : "legacy") << std::endl;
        return 0;
    } catch (Exception::View error) { std::cerr << error << std::endl; }
      catch (const std::exception& error) { std::cerr << error.what() << std::endl; }
    CacheFactory::shutdown();
    ct::Tracing::setTracer(nullptr);
    provider->Shutdown();
    return 1;
}
