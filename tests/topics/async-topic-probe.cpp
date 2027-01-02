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

static ObjectArray::Handle sequence(int64_t start, size32_t count)
    {
    auto values = ObjectArray::create(count);
    for (size32_t i = 0; i < count; ++i)
        values[i] = Integer64::valueOf(start + i);
    return values;
    }

static ReceiveBatch::View readBatch(Subscriber::Handle sub, size32_t limit)
    {
    assigned(sub);
    for (int attempt = 0; attempt < 100; ++attempt)
        {
        auto batch = cast<ReceiveBatch::View>(sub->receiveBatch(limit)->get(20000));
        COH_ENSURE(batch != NULL && batch->getSize() <= limit);
        if (batch->getSize())
            return batch;
        Thread::sleep(100);
        }
    COH_THROW (IllegalStateException::create("Expected a non-empty batch"));
    }

static void checkBatch(ReceiveBatch::View batch, int64_t start, size32_t count)
    {
    COH_ENSURE(batch->getSize() == count);
    for (size32_t i = 0; i < count; ++i)
        {
        auto row = batch->getElement(i);
        COH_ENSURE(row->getChannel() == 1 && row->getTimestamp() > 0);
        COH_ENSURE(cast<Integer64::View>(row->getValue())->getValue() == start + i);
        if (i)
            COH_ENSURE(!row->getPosition()->equals(batch->getElement(i - 1)->getPosition()));
        }
    }

static void confirm(Subscriber::Handle sub, Element::View row)
    {
    auto result = cast<CommitResult::View>(sub->commit(row)->get(20000));
    COH_ENSURE(result->isOwnershipConfirmed() && result->getPosition()->equals(row->getPosition()));
    }

static void batches(TopicService::Handle service, String::View route)
    {
    auto input = service->ensureTopic(COH_TO_STRING("async-batch-input-" << route));
    auto first = input->createSubscriber("cpp");
    refused([&]() { first->receiveBatch(0); });
    refused([&]() { first->receiveBatch(maxBatchSize + 1); });
    auto batch = readBatch(first, 3);
    checkBatch(batch, 9007199254741001LL, 3);
    refused([&]() { batch->getElement(3); });
    refused([&]() { first->receive()->get(20000); });
    confirm(first, batch->getElement(0));
    refused([&]() { first->receiveBatch(1)->get(20000); });
    first->close();

    // Redeliver the two unsettled rows plus the one beyond the original poll.
    auto second = input->createSubscriber("cpp");
    auto replay = readBatch(second, maxBatchSize);
    checkBatch(replay, 9007199254741002LL, 3);
    for (size32_t i = 0; i < 2; ++i)
        COH_ENSURE(replay->getElement(i)->getPosition()->equals(batch->getElement(i + 1)->getPosition()));
    refused([&]() { second->commit(batch->getElement(1))->get(20000); });
    confirm(second, replay->getElement(2));
    refused([&]() { second->commit(replay->getElement(0))->get(20000); });
    auto observer = Observer::create();
    auto empty = cast<ReceiveBatch::View>(second->receiveBatch(2, observer)->get(20000));
    COH_ENSURE(empty != NULL && empty->getSize() == 0);
    input->release();

    auto output = service->ensureTopic(COH_TO_STRING("async-batch-output-" << route));
    output->ensureSubscriberGroup("cpp");
    auto writer = output->createPublisher(1);
    refused([&]() { writer->publishBatch(ObjectArray::create(0)); });
    refused([&]() { writer->publishBatch(ObjectArray::create(maxBatchSize + 1)); });
    auto values = sequence(9007199254741011LL, 3);
    values[2] = NULL;
    refused([&]() { writer->publishBatch(values); });
    values[2] = Integer64::valueOf(9007199254741013LL);
    auto offer = writer->publishBatch(values, observer);
    values[0] = NULL; // The batch owns its array slots.
    auto receipt = cast<PublishBatchResult::View>(offer->get(20000));
    COH_ENSURE(receipt->getStatus() == PublishBatchResult::success && receipt->getSize() == 3);
    COH_ENSURE(receipt->getAcceptedCount() == 3 && receipt->getRemainingCapacity() > 0);
    refused([&]() { receipt->getOutcome(3); });
    auto reader = output->createSubscriber("cpp");
    auto delivered = readBatch(reader, 3);
    checkBatch(delivered, 9007199254741011LL, 3);
    for (size32_t i = 0; i < 3; ++i)
        {
        COH_ENSURE(receipt->getOutcome(i) == PublishBatchResult::confirmed && receipt->getError(i) == NULL);
        COH_ENSURE(receipt->getPosition(i)->equals(delivered->getElement(i)->getPosition()));
        confirm(reader, delivered->getElement(i));
        }
    output->release();

    // The fixture has two slots left on the page. The Java observer must see
    // exactly the prefix even though the caller submitted four values.
    auto tiny = service->ensureTopic(COH_TO_STRING("async-tiny-" << route));
    auto limited = tiny->createPublisher(1);
    auto oversize = limited->publishBatch(sequence(9007199254741030LL, 12));
    refused([&]() { oversize->get(20000); });
    COH_ENSURE(oversize->getState() == Operation::failed && !oversize->isOutcomeUnknown());
    COH_ENSURE(!limited->isClosed());
    auto partial = limited->publishBatch(sequence(9007199254741021LL, 4), observer);
    auto result = cast<PublishBatchResult::View>(partial->get(20000));
    COH_ENSURE(!partial->isOutcomeUnknown() && result->getStatus() == PublishBatchResult::retry);
    COH_ENSURE(result->getAcceptedCount() == 2 && result->getSize() == 4);
    for (size32_t i = 0; i < 4; ++i)
        {
        auto expected = i < 2 ? PublishBatchResult::confirmed : PublishBatchResult::unconfirmed;
        COH_ENSURE(result->getOutcome(i) == expected && result->getError(i) == NULL);
        COH_ENSURE((result->getPosition(i) != NULL) == (i < 2));
        }
    limited->flush()->get(20000);
    observer->waitFor(3);
    tiny->release();
    std::cout << "BATCH_VERIFIED" << std::endl;
    }

static void expectTimeout(Operation::Handle op)
    {
    COH_ENSURE(op->await(10000));
    COH_ENSURE(op->getState() == Operation::failed && !op->isOutcomeUnknown());
    COH_ENSURE(instanceof<coherence::net::RequestTimeoutException::View>(op->getError()));
    try { op->get(); }
    catch (coherence::net::RequestTimeoutException::View) { return; }
    COH_THROW (IllegalStateException::create("Expected a receive timeout"));
    }

static void waitForFile(const std::string& path)
    {
    for (int i = 0; i < 300; ++i)
        {
        if (std::ifstream(path).good())
            return;
        Thread::sleep(50);
        }
    COH_THROW (IllegalStateException::create(COH_TO_STRING("Missing marker " << path.c_str())));
    }

static void timedReceives(TopicService::Handle service, String::View route)
    {
    auto topic = service->ensureTopic(COH_TO_STRING("async-wait-" << route));
    auto sub = topic->createSubscriber("cpp");
    assigned(sub);
    refused([&]() { sub->receiveFor(0); });
    refused([&]() { sub->receiveBatchFor(1, -1); });
    refused([&]() { sub->receiveBatchFor(0, 1000); });
    refused([&]() { sub->receiveFor(INT64_MAX); });
    refused([&]() { sub->setHeartbeatInterval(-1); });
    refused([&]() { sub->setHeartbeatInterval(INT64_MAX); });

    std::string prefix = route;
    auto watcher = Observer::create();
    auto first = sub->receiveFor(20000, watcher);
    COH_ENSURE(!first->await(100));
    // Prove that an empty poll yields to a control request on its own lane.
    sub->heartbeat()->get(5000);
    COH_ENSURE(first->getState() == Operation::pending);
    std::ofstream(prefix + ".polling").close();
    auto row = cast<Element::View>(first->get(25000));
    COH_ENSURE(row->getChannel() == 1 &&
            cast<Integer64::View>(row->getValue())->getValue() == 9007199254741051LL);

    // No further client operations until Java observes two idle renewals.
    sub->setHeartbeatInterval(150);
    std::ofstream(prefix + ".idle").close();
    waitForFile(prefix + ".renewed");
    sub->setHeartbeatInterval(0);
    confirm(sub, row);

    auto second = sub->receiveBatchFor(3, 20000, watcher);
    COH_ENSURE(!second->await(100));
    std::ofstream(prefix + ".batching").close();
    auto batch = cast<ReceiveBatch::View>(second->get(25000));
    checkBatch(batch, 9007199254741052LL, 1);
    confirm(sub, batch->getElement(0));
    expectTimeout(sub->receiveFor(230, watcher));
    watcher->waitFor(3);
    topic->release();
    refused([&]() { sub->setHeartbeatInterval(50); });
    std::cout << "TIMED_RECEIVES_VERIFIED" << std::endl;
    }

static void timingFaults(XmlElement::View config)
    {
    auto service = TopicService::create(config);
    auto topic = service->ensureTopic("async-timing-faults");
    auto writer = topic->createPublisher(1);
    auto pos = cast<Position::View>(writer->publish(Integer64::valueOf(9007199254741053LL))->get(20000));
    waitForFile("fault.applied");
    auto first = topic->createSubscriber("fault");
    assigned(first);
    auto watcher = Observer::create();
    auto held = first->receiveBatchFor(2, 1500, watcher);
    waitForFile("fault.held");
    expectTimeout(held);
    COH_ENSURE(first->isClosed() && !held->cancel());

    auto second = topic->createSubscriber("fault");
    assigned(second);
    auto row = cast<Element::View>(second->receiveFor(15000)->get(20000));
    COH_ENSURE(pos->equals(row->getPosition()));
    second->setHeartbeatInterval(100);
    for (int i = 0; i < 300 && !second->isClosed(); ++i)
        Thread::sleep(50);
    COH_ENSURE(second->isClosed());
    refused([&]() { second->commit(row)->get(20000); });

    auto fresh = topic->createSubscriber("fault");
    assigned(fresh);
    auto replay = cast<Element::View>(fresh->receiveFor(15000)->get(20000));
    COH_ENSURE(pos->equals(replay->getPosition()));
    COH_ENSURE(cast<Integer64::View>(replay->getValue())->getValue() == 9007199254741053LL);
    confirm(fresh, replay);
    watcher->waitFor(1);
    service->close();
    COH_ENSURE(watcher->count == 1);
    std::ofstream("fault.done").close();
    std::cout << "TIMING_FAULTS_VERIFIED" << std::endl;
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
    batches(service, route);
    timedReceives(service, route);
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

static void batchFaults(XmlElement::View config, String::View name, bool loseCommit)
    {
    auto service = TopicService::create(config);
    auto topic = service->ensureTopic(name);
    auto writer = topic->createPublisher(1);
    auto offered = writer->publishBatch(sequence(9007199254741031LL, 3));
    for (int i = 0; i < 200; ++i)
        {
        if (std::ifstream("fault.applied") && (loseCommit || std::ifstream("fault.held")))
            break;
        Thread::sleep(50);
        }
    COH_ENSURE(std::ifstream("fault.applied").good());
    if (loseCommit)
        {
        auto result = cast<PublishBatchResult::View>(offered->get(20000));
        COH_ENSURE(result->getAcceptedCount() == 3);
        }
    else
        {
        COH_ENSURE(std::ifstream("fault.held").good());
        auto queued = writer->publishBatch(sequence(42, 2));
        COH_ENSURE(offered->cancel() && offered->isOutcomeUnknown());
        COH_ENSURE(queued->getState() == Operation::cancelled && !queued->isOutcomeUnknown());
        COH_ENSURE(writer->isClosed());
        }

    auto reader = topic->createSubscriber("fault");
    auto rows = readBatch(reader, 3);
    checkBatch(rows, 9007199254741031LL, 3);
    if (!loseCommit)
        {
        // Coalesced disconnect and reallocation precede the ownership reply.
        std::ofstream("fault.fence").close();
        auto blocked = reader->commit(rows->getElement(2));
        refused([&]() { blocked->get(20000); });
        COH_ENSURE(!blocked->isOutcomeUnknown() && std::remove("fault.fence") == 0);
        assigned(reader);
        for (size32_t i = 0; i < 3; ++i)
            refused([&]() { reader->commit(rows->getElement(i))->get(20000); });
        reader->close();
        reader = topic->createSubscriber("fault");
        auto fresh = readBatch(reader, 3);
        checkBatch(fresh, 9007199254741031LL, 3);
        for (size32_t i = 0; i < 3; ++i)
            COH_ENSURE(fresh->getElement(i)->getPosition()->equals(rows->getElement(i)->getPosition()));
        rows = fresh;
        }
    auto commit = reader->commit(rows->getElement(2));
    if (loseCommit)
        {
        refused([&]() { commit->get(20000); });
        COH_ENSURE(commit->getState() == Operation::failed && commit->isOutcomeUnknown());
        COH_ENSURE(reader->isClosed());
        }
    else
        {
        auto result = cast<CommitResult::View>(commit->get(20000));
        COH_ENSURE(result->getStatus() == CommitResult::committed && !result->isOwnershipConfirmed());
        }
    service->close();
    std::ofstream("fault.done").close();
    std::cout << (loseCommit ? "BATCH_LOST_COMMIT" : "BATCH_FAULTS") << std::endl;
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
        if (profile == "timing")
            timingFaults(config);
        else if (profile == "batch-lost" || profile == "batch-fault")
            batchFaults(config, String::create(argv[3]), profile == "batch-lost");
        else if (profile == "lost")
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
