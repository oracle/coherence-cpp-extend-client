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

        // Ask for renewals during idle processing. Use an interval well
        // below the subscriber timeout configured on the server.
        subscriber->setHeartbeatInterval(30000);
        auto receive = subscriber->receiveFor(10000);
        auto publication = publisher->publish(String::create("hello"));
        auto position = cast<Position::View>(publication->get());
        std::cout << "Published on channel " << position->getChannel() << std::endl;

        auto element = cast<Element::View>(receive->get());
        std::cout << "Received " << element->getValue() << std::endl;
        auto commit = cast<CommitResult::View>(subscriber->commit(element)->get());
        if (!commit->isOwnershipConfirmed())
            COH_THROW (IllegalStateException::create("Check group progress before continuing"));
        service->close();
        return 0;
        }
    catch (Exception::View error)
        {
        std::cerr << error << std::endl;
        }
    return 1;
    }
