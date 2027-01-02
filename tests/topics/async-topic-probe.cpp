/*
 * Copyright (c) 2027 Oracle and/or its affiliates.
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
// Compile and link against the installed SDK only.
#include "coherence/io/AbstractEvolvable.hpp"
#include "coherence/io/pof/PortableObject.hpp"
#include "coherence/io/pof/PortableObjectSerializer.hpp"
#include "coherence/io/pof/SystemPofContext.hpp"
#include "coherence/net/CacheFactory.hpp"
#include "coherence/net/RequestTimeoutException.hpp"
#include "coherence/net/topic/TopicService.hpp"

#include <atomic>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <thread>

using namespace coherence::lang;
using namespace coherence::net::topic;
using namespace coherence::io::pof;
using coherence::net::CacheFactory;
using coherence::run::xml::XmlElement;

class Payload : public class_spec<Payload, extends<coherence::io::AbstractEvolvable>,
                                implements<PortableObject> >
    {
    friend class factory<Payload>;
    public:
        int64_t id = 0;
        int32_t getImplVersion() const override { return 1; }
        void readExternal(PofReader::Handle in) override { id = in->readInt64(0); }
        void writeExternal(PofWriter::Handle out) const override { out->writeInt64(0, id); }
    };

class Observer : public class_spec<Observer, extends<Object>, implements<Completion> >
    {
    friend class factory<Observer>;
    public:
        explicit Observer(TopicService::Handle service = NULL)
            : m_service(self(), service), m_caller(std::this_thread::get_id()) {}

        void onCompletion(Operation::View op) override
            {
            if (std::this_thread::get_id() == m_caller || op->getState() == Operation::pending)
                return;
            if (m_service != NULL)
                {
                op->get();
                m_service->close();
                }
            ++count;
            // Subsequent callbacks must still run.
            COH_THROW (IllegalStateException::create("Intentional callback failure"));
            }

        void waitFor(int n)
            {
            for (int i = 0; i < 400 && count < n; ++i)
                Thread::sleep(50);
            COH_ENSURE(count == n);
            }

        std::atomic<int> count{0};

    private:
        FinalHandle<TopicService> m_service;
        std::thread::id m_caller;
    };

template<class F> static void refused(F attempt)
    {
    try { attempt(); }
    catch (Exception::View) { return; }
    COH_THROW (IllegalStateException::create("Expected rejection"));
    }

static void assigned(Subscriber::Handle sub)
    {
    for (int i = 0; i < 150; ++i)
        {
        if (cast<Boolean::View>(sub->owns(1)->get(20000))->getValue())
            return;
        Thread::sleep(100);
        }
    COH_THROW (IllegalStateException::create("No assignment"));
    }

static Element::View readOne(Subscriber::Handle sub)
    {
    assigned(sub);
    sub->heartbeat()->get(20000);
    for (int i = 0; i < 100; ++i)
        {
        auto row = cast<Element::View>(sub->receive()->get(20000));
        if (row != NULL)
            {
            COH_ENSURE(row->getChannel() == 1 && row->getTimestamp() > 0);
            return row;
            }
        Thread::sleep(100);
        }
    COH_THROW (IllegalStateException::create("Expected one element"));
    }

static void exchange(XmlElement::Handle xml, String::View route)
    {
    System::loadLibrary(NULL);
    auto pof = cast<SimplePofContext::Handle>(SystemPofContext::getInstance()->clone());
    pof->registerUserType(22321, TypedClass<Payload>::create(), PortableObjectSerializer::create(22321));
    auto service = TopicService::create(xml, pof);
    auto other = TopicService::create(xml);
    // The service must have taken a snapshot of both configuration inputs.
    pof->unregisterUserType(22321);
    xml->ensureElement("topic-scheme-mapping/topic-mapping/scheme-name")->setString("changed");
    String::View name = COH_TO_STRING("async-input-" << route);
    auto input = service->ensureTopic(name);
    auto alias = service->ensureTopic(name);
    auto separate = other->ensureTopic(name);
    COH_ENSURE(input == alias && separate != input && input->getChannelCount() == 3);
    input->ensureSubscriberGroup("cpp");
    auto first = input->createSubscriber("cpp");
    auto uncommitted = readOne(first);
    first->close();
    auto second = input->createSubscriber("cpp");
    auto row = readOne(second);
    COH_ENSURE(row->getPosition()->equals(uncommitted->getPosition()));
    COH_ENSURE(row->getTimestamp() == uncommitted->getTimestamp());
    auto payload = cast<Payload::View>(row->getValue());
    COH_ENSURE(payload->id == 9007199254740997LL && payload->getFutureData() != NULL);
    auto stale = second->commit(uncommitted);
    refused([&]() { stale->get(20000); });
    COH_ENSURE(stale->getState() == Operation::failed && !stale->isOutcomeUnknown());
    auto result = cast<CommitResult::View>(second->commit(row)->get(20000));
    COH_ENSURE(result->getStatus() == CommitResult::committed && result->isOwnershipConfirmed());
    COH_ENSURE(result->getPosition()->equals(row->getPosition()) && result->getError() == NULL);
    alias->release();
    COH_ENSURE(input->isReleased() && second->isClosed() && !separate->isReleased());
    auto replacement = service->ensureTopic(name);
    input->release();
    COH_ENSURE(service->ensureTopic(name) == replacement && !replacement->isReleased());
    auto empty = replacement->createSubscriber("cpp");
    assigned(empty);
    COH_ENSURE(empty->receive()->get(20000) == NULL);
    other->close();

    auto output = service->ensureTopic(COH_TO_STRING("async-output-" << route));
    output->ensureSubscriberGroup("java");
    auto publisher = output->createPublisher(1);
    auto observer = Observer::create();
    auto one = publisher->publish(payload, observer);
    auto two = publisher->publish(Integer64::valueOf(9007199254740999LL), observer);
    publisher->flush()->get(20000);
    auto p1 = cast<Position::View>(one->get());
    auto p2 = cast<Position::View>(two->get());
    COH_ENSURE(p1->getChannel() == 1 && p2->getChannel() == 1 && !p1->equals(p2));
    COH_ENSURE(!one->cancel() && !one->isOutcomeUnknown());
    observer->waitFor(2);
    auto closing = Observer::create(service);
    publisher->flush(closing)->get(20000);
    closing->waitFor(1);
    COH_ENSURE(service->isClosed() && output->isReleased() && publisher->isClosed());
    refused([&]() { publisher->publish(payload); });
    service->close();
    std::cout << "ASYNC_ROUND_TRIP" << std::endl;
    }

static void faults(XmlElement::View config)
    {
    auto service = TopicService::create(config, NULL, 2);
    auto topic = service->ensureTopic("async-faults");
    auto publisher = topic->createPublisher(1);
    auto watcher = Observer::create();
    auto uncertain = publisher->publish(Integer64::valueOf(9007199254740997LL), watcher);
    for (int i = 0; i < 200; ++i)
        {
        if (std::ifstream("fault.applied") && std::ifstream("fault.held"))
            break;
        Thread::sleep(50);
        }
    COH_ENSURE(std::ifstream("fault.applied") && std::ifstream("fault.held"));
    COH_ENSURE(!uncertain->await(1));
    bool timedOut = false;
    try { uncertain->get(1); }
    catch (coherence::net::RequestTimeoutException::View) { timedOut = true; }
    COH_ENSURE(timedOut && uncertain->getState() == Operation::pending);
    auto local = publisher->publish(Integer64::valueOf(0), watcher);
    refused([&]() { publisher->flush(); });
    COH_ENSURE(local->cancel() && !local->cancel() && !local->isOutcomeUnknown());
    COH_ENSURE(!publisher->isClosed() && uncertain->cancel() && !uncertain->cancel());
    COH_ENSURE(uncertain->isOutcomeUnknown() && publisher->isClosed());
    COH_ENSURE(uncertain->getState() == Operation::cancelled && uncertain->getError() != NULL);
    watcher->waitFor(2);
    auto first = topic->createSubscriber("fault");
    auto stale = readOne(first);
    std::ofstream("fault.fence").close();
    auto blocked = first->commit(stale);
    refused([&]() { blocked->get(20000); });
    COH_ENSURE(!blocked->isOutcomeUnknown() && std::remove("fault.fence") == 0);
    assigned(first);
    refused([&]() { first->commit(stale)->get(20000); });
    first->close();
    auto next = topic->createSubscriber("fault");
    auto fresh = readOne(next);
    COH_ENSURE(fresh->getPosition()->equals(stale->getPosition()));
    COH_ENSURE(cast<Integer64::View>(fresh->getValue())->getValue() == 9007199254740997LL);
    auto result = cast<CommitResult::View>(next->commit(fresh)->get(20000));
    COH_ENSURE(result->getStatus() == CommitResult::committed && !result->isOwnershipConfirmed());
    service->close();
    COH_ENSURE(watcher->count == 2);
    std::ofstream("fault.done").close();
    std::cout << "ASYNC_FAULTS" << std::endl;
    }

static void lostCommit(XmlElement::View config)
    {
    auto service = TopicService::create(config);
    auto topic = service->ensureTopic("async-lost-commit");
    auto publisher = topic->createPublisher(1);
    publisher->publish(Integer64::valueOf(9007199254740997LL))->get(20000);
    for (int i = 0; i < 200 && !std::ifstream("fault.applied"); ++i)
        Thread::sleep(50);
    COH_ENSURE(std::ifstream("fault.applied").good());
    auto sub = topic->createSubscriber("fault");
    auto element = readOne(sub);
    auto observer = Observer::create();
    auto commit = sub->commit(element, observer);
    refused([&]() { commit->get(20000); });
    COH_ENSURE(commit->getState() == Operation::failed && commit->isOutcomeUnknown());
    COH_ENSURE(sub->isClosed() && !commit->cancel());
    observer->waitFor(1);
    service->close();
    std::ofstream("fault.done").close();
    std::cout << "ASYNC_LOST_COMMIT" << std::endl;
    }

static void legacy(XmlElement::View config)
    {
    CacheFactory::configure(CacheFactory::loadXmlFile("client.xml"));
    auto cache = CacheFactory::getCache("extend-compatibility");
    String::View key = "async-topics";
    String::View value = "independent";
    cache->put(key, value);
    auto service = TopicService::create(config);
    bool unsupported = false;
    try { service->ensureTopic("async-legacy"); }
    catch (UnsupportedOperationException::View failure)
        {
        std::string reason = COH_TO_STRING(failure);
        unsupported = reason.find("unsupported protocol: NamedTopicProtocol") != std::string::npos ||
                reason.find("unsupported protocol: TopicServiceProtocol") != std::string::npos;
        }
    service->close();
    COH_ENSURE(unsupported && value->equals(cache->remove(key)));
    std::cout << "ASYNC_LEGACY_CACHE_VERIFIED" << std::endl;
    }

int main(int argc, char** argv)
    {
    try
        {
        COH_ENSURE(argc == 4);
        auto config = CacheFactory::loadXmlFile(String::create(argv[1]));
        std::string profile = argv[2];
        if (profile == "lost")
            lostCommit(config);
        else if (profile == "fault")
            faults(config);
        else if (profile == "legacy")
            legacy(config);
        else
            exchange(config, String::create(argv[3]));
        CacheFactory::shutdown();
        return 0;
        }
    catch (Exception::View error)
        {
        std::cerr << error << std::endl;
        CacheFactory::shutdown();
        return 1;
        }
    }
