/*
 * Copyright (c) 2027 Oracle and/or its affiliates.
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
#include "coherence/net/CacheFactory.hpp"
#include "private/coherence/component/net/extend/topic/TopicWire.hpp"
#include "coherence/util/SerializationHelper.hpp"

#include <cstring>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <chrono>
#include <cstdio>

using namespace coherence::lang;
using namespace coherence::component::net::extend::topic;
using coherence::net::CacheFactory;
using coherence::run::xml::XmlElement;

template<class F> static void refused(F action)
    {
    try { action(); }
    catch (Exception::View) { return; }
    COH_THROW (IllegalStateException::create("Accepted stale operation"));
    }

static void waitForChannel(Topic::Subscriber& subscriber)
    {
    for (int i = 0; i < 150; ++i)
        {
        if (subscriber.owns(1))
            return;
        Thread::sleep(100);
        }
    COH_THROW (IllegalStateException::create("Channel 1 was never assigned"));
    }

static Delivery readOne(Topic::Subscriber& subscriber)
    {
    Delivery row{};
    waitForChannel(subscriber);
    subscriber.heartbeat();
    for (int i = 0; i < 100; ++i)
        {
        if (subscriber.receive(row))
            {
            COH_ENSURE(row.position.channel == 1);
            COH_ENSURE(cast<Integer64::View>(row.value)->getValue() == 9007199254740997LL);
            return row;
            }
        Thread::sleep(100);
        }
    COH_THROW (IllegalStateException::create("Missing Java publication"));
    }

static void testVectors()
    {
    std::ifstream input("vectors.bin", std::ios::binary | std::ios::ate);
    auto size = input.tellg();
    COH_ENSURE(size > 0 && size < 65536);
    std::string encoded(static_cast<size_t>(size), '\0');
    input.seekg(0);
    input.read(&encoded[0], static_cast<std::streamsize>(size));
    COH_ENSURE(input.good());
    auto ctx = topicContext();
    auto decode = [&](const std::string& data)
        {
        auto bytes = Array<octet_t>::create(static_cast<size32_t>(data.size()));
        std::memcpy(&bytes[0], data.data(), data.size());
        return cast<ObjectArray::View>(coherence::util::SerializationHelper::fromBinary(
                Binary::create(Array<octet_t>::View(bytes)), ctx));
        };
    auto values = decode(encoded);
    COH_ENSURE(values->length == 15);
    Position zero{};
    COH_ENSURE(cast<PagedPosition::View>(values[0])->at(0) == zero);
    Position pos{0, 9007199254740997LL, 0};
    const CommitStatus expected[] = {CommitStatus::nothingToCommit, CommitStatus::nothingToCommit,
            CommitStatus::committed, CommitStatus::alreadyCommitted, CommitStatus::unowned,
            CommitStatus::rejected};
    for (size32_t i = 1; i <= 6; ++i)
        {
        auto result = cast<CommitResult::View>(values[i]);
        COH_ENSURE(result->status == expected[i - 1] && result->matches(pos));
        COH_ENSURE(result->matches(zero) == (i == 1));
        COH_ENSURE((result->error != NULL) == (i == 6));
        COH_ENSURE(result->confirms(true) == (i == 3 || i == 4));
        COH_ENSURE(!result->confirms(false));
        }
    auto accepted = cast<SimplePublishResult::View>(values[7]);
    auto status = cast<PublisherStatus::View>(accepted->positions->get(0));
    COH_ENSURE(accepted->accepted == 1 && status->position->at(status->channel) == pos);
    COH_ENSURE(cast<SimpleReceiveResult::View>(values[8])->elements->isEmpty());

    auto partial = cast<SimplePublishResult::View>(values[9]);
    partial->validate(0, 4);
    COH_ENSURE(partial->remaining == 17 && partial->errors->exists(1) && partial->positions->exists(2));
    auto sealed = cast<SimplePublishResult::View>(values[10]);
    sealed->validate(0, 2);
    sealed->validate(0, 1);
    cast<SimplePublishResult::View>(values[11])->validate(0, 3);
    refused([&]() { accepted->validate(0, 2); }); // incomplete Success
    refused([&]() { partial->validate(1, 4); }); // wrong channel
    refused([&]() { partial->validate(0, 2); }); // excess accepted count
    for (size32_t i = 12; i <= 14; ++i) // missing, stray and overlapping indexes
        refused([&]() { cast<SimplePublishResult::View>(values[i])->validate(0, i == 14 ? 1 : 3); });

    // Type 582 v1, property 0, Int32 zero. Omitting this property must
    // leave a valid channel zero, never the -1/null singleton.
    auto zeroField = encoded.find(std::string("\x86\x09\x01\x00\x41\x00", 6));
    COH_ENSURE(zeroField != std::string::npos);
    auto omitted = encoded;
    omitted.erase(zeroField + 3, 3);
    COH_ENSURE(cast<CommitResult::View>(decode(omitted)[2])->matches(pos));
    auto wrongVersion = encoded;
    wrongVersion[zeroField + 2] = 2;
    refused([&]() { decode(wrongVersion); });
    auto code = encoded.find("Committed");
    COH_ENSURE(code != std::string::npos);
    encoded[code] = '?';
    refused([&]() { decode(encoded); });
    }

static void stock(XmlElement::View scheme)
    {
    Topic topic(scheme, "cpp-stock");
    topic.ensureGroup("cpp");
    auto pub = topic.publisher();
    auto position = pub.publish(1, Integer64::valueOf(9007199254740997LL));
    auto sub = topic.subscriber("cpp");
    auto row = readOne(sub);
    COH_ENSURE(row.position == position && sub.commit(row).ownershipConfirmed);
    topic.close();
    std::cout << "STOCK_VERIFIED" << std::endl;
    }

static void roundTrip(XmlElement::View scheme, String::View route)
    {
    testVectors();
    Topic input(scheme, COH_TO_STRING("input-" << route));
    COH_ENSURE(input.channelCount() == 3);
    input.ensureGroup("cpp");
    auto first = input.subscriber("cpp");
    auto original = readOne(first);
    first.close();
    first.close();
    std::cout << "CLOSED_UNCOMMITTED" << std::endl;
    auto second = input.subscriber("cpp");
    auto row = readOne(second);
    COH_ENSURE(row.position == original.position && row.timestamp == original.timestamp);
    refused([&]() { second.commit(original); });
    auto result = second.commit(row);
    COH_ENSURE(result.ownershipConfirmed && result.status == CommitStatus::committed);
    refused([&]() { second.commit(row); });
    second.close();
    auto third = input.subscriber("cpp");
    waitForChannel(third);
    COH_ENSURE(!third.receive(row));
    input.close();
    refused([&]() { third.heartbeat(); });
    std::cout << "REDELIVERED_COMMITTED_EMPTY" << std::endl;

    Topic output(scheme, COH_TO_STRING("output-" << route));
    output.ensureGroup("java");
    auto cancelled = output.publisher();
    cancelled.cancel();
    refused([&]() { cancelled.publish(1, Integer64::valueOf(0)); });
    auto publisher = output.publisher();
    for (int64_t n : {9007199254740993LL, 9007199254740995LL})
        {
        auto pos = publisher.publish(1, Integer64::valueOf(n));
        std::cout << "PUBLISHED " << pos.channel << " " << pos.page << " " << pos.offset << std::endl;
        }
    output.close();
    refused([&]() { publisher.publish(1, Integer64::valueOf(0)); });
    }

static void faultProbe(XmlElement::View scheme)
    {
    Topic topic(scheme, "faults");
    auto publisher = topic.publisher();
    std::thread cancel([&]()
        {
        for (int i = 0; i < 200; ++i)
            {
            if (std::ifstream("fault.applied") && std::ifstream("fault.held"))
                {
                publisher.cancel();
                return;
                }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
        });
    bool unknown = false;
    try { publisher.publish(1, Integer64::valueOf(9007199254740997LL)); }
    catch (Exception::View error)
        {
        unknown = error->getMessage()->equals("Topic mutation outcome unknown");
        }
    cancel.join();
    COH_ENSURE(unknown && std::ifstream("fault.applied") && std::ifstream("fault.held"));
    refused([&]() { publisher.publish(1, Integer64::valueOf(0)); });

    auto first = topic.subscriber("fault");
    auto stale = readOne(first);
    std::ofstream("fault.fence").close();
    refused([&]() { first.commit(stale); });
    COH_ENSURE(std::remove("fault.fence") == 0);
    COH_ENSURE(first.owns(1));
    refused([&]() { first.commit(stale); });
    first.close();
    auto next = topic.subscriber("fault");
    auto fresh = readOne(next);
    COH_ENSURE(fresh.position == stale.position);
    auto result = next.commit(fresh);
    COH_ENSURE(result.status == CommitStatus::committed && !result.ownershipConfirmed);
    topic.close();
    std::ofstream("fault.done").close();
    std::cout << "UNCERTAIN_PUBLISH_AND_FENCED_COMMIT" << std::endl;
    }

int main(int argc, char** argv)
    {
    try
        {
        COH_ENSURE(argc == 4);
        auto xml = CacheFactory::loadXmlFile(String::create(argv[1]));
        CacheFactory::configure(xml);
        auto cache = CacheFactory::getCache("extend-compatibility");
        String::View key = "topics";
        String::View value = "cache-live";
        cache->put(key, value);
        COH_ENSURE(value->equals(cache->get(key)));
        auto scheme = xml->getSafeElement("caching-schemes/remote-cache-scheme");
        if (std::string(argv[2]) == "legacy")
            {
            bool unsupported = false;
            try { Topic input(scheme, "legacy"); }
            catch (Exception::View error)
                {
                std::cout << error << std::endl;
                std::string reason = COH_TO_STRING(error);
                unsupported = reason.find("unsupported protocol: NamedTopicProtocol") != std::string::npos ||
                        reason.find("unsupported protocol: TopicServiceProtocol") != std::string::npos;
                }
            COH_ENSURE(unsupported);
            std::cout << "TOPICS_UNSUPPORTED" << std::endl;
            }
        else if (std::string(argv[2]) == "fault")
            faultProbe(CacheFactory::loadXmlFile("fault.xml")->getSafeElement(
                    "caching-schemes/remote-cache-scheme"));
        else if (std::string(argv[2]) == "stock")
            stock(scheme);
        else
            roundTrip(scheme, String::create(argv[3]));
        COH_ENSURE(value->equals(cache->remove(key)));
        CacheFactory::shutdown();
        std::cout << "CACHE_VERIFIED" << std::endl;
        return 0;
        }
    catch (Exception::View error)
        {
        std::cerr << error << std::endl;
        CacheFactory::shutdown();
        return 1;
        }
    }
