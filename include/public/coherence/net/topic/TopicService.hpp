/*
 * Copyright (c) 2027 Oracle and/or its affiliates.
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
#ifndef COH_TOPIC_TOPIC_SERVICE_HPP
#define COH_TOPIC_TOPIC_SERVICE_HPP

#include "coherence/lang.ns"
#include "coherence/io/pof/SimplePofContext.hpp"
#include "coherence/run/xml/XmlElement.hpp"
#include "coherence/net/topic/NamedTopic.hpp"

COH_OPEN_NAMESPACE3(coherence,net,topic)

/**
* Explicit owner of Extend topics. Keep this handle alive for the entire
* session. A service has a bounded queue shared by its children. Publications
* and receives each retain order on their owner. Subscriber control requests
* can run between empty polls of a timed receive. Submission to a closed or
* saturated owner throws IllegalStateException synchronously.
*/
class COH_EXPORT TopicService : public interface_spec<TopicService>
    {
    public:
        /**
        * Snapshot a cache-config with topic-scheme-mapping and remote-topic-scheme
        * entries. Application POF defaults to the current SystemPofContext.
        * The capacity bounds admitted operations including queued callbacks.
        */
        static Handle create(coherence::run::xml::XmlElement::View vConfig,
                coherence::io::pof::SimplePofContext::View vPof = NULL,
                size32_t cCapacity = 256);

        /**
        * Synchronously open or share a topic by name within this service.
        * Throws UnsupportedOperationException if the proxy explicitly rejects
        * the required topic protocols. Connection errors remain distinct.
        */
        virtual NamedTopic::Handle ensureTopic(String::View vsName) = 0;
        virtual bool isClosed() const = 0;

        /** Release all owned topics and stop admission. Safe from a callback. */
        virtual void close() = 0;
    };

COH_CLOSE_NAMESPACE3
#endif
