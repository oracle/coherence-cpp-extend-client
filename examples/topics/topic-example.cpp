/*
 * Copyright (c) 2027 Oracle and/or its affiliates.
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
#include "coherence/net/CacheFactory.hpp"
#include "coherence/net/topic/TopicService.hpp"

#include <iostream>

using namespace coherence::lang;
using namespace coherence::net::topic;
using coherence::net::CacheFactory;

int main(int argc, char** argv)
    {
    try
        {
        auto config = CacheFactory::loadXmlFile(
                String::create(argc > 1 ? argv[1] : "topics.xml"));
        auto service = TopicService::create(config);
        auto topic = service->ensureTopic("async-example");
        topic->ensureSubscriberGroup("example-readers");
        auto publisher = topic->createPublisher(0);
        auto subscriber = topic->createSubscriber("example-readers");

        // Start publication and a heartbeat independently. Wait only when
        // the caller needs their results.
        auto publication = publisher->publish(String::create("hello"));
        auto heartbeat = subscriber->heartbeat();
        heartbeat->get();
        auto position = cast<Position::View>(publication->get());
        std::cout << "Published on channel " << position->getChannel() << std::endl;

        for (int attempt = 0; attempt < 100; ++attempt)
            {
            auto element = cast<Element::View>(subscriber->receive()->get());
            if (element == NULL)
                {
                Thread::sleep(100); // confirmed empty poll
                continue;
                }
            std::cout << "Received " << element->getValue() << std::endl;
            auto commit = cast<CommitResult::View>(subscriber->commit(element)->get());
            if (!commit->isOwnershipConfirmed())
                COH_THROW (IllegalStateException::create("Check group progress before continuing"));
            service->close();
            return 0;
            }
        service->close();
        std::cerr << "No element received" << std::endl;
        }
    catch (Exception::View error)
        {
        std::cerr << error << std::endl;
        }
    return 1;
    }
