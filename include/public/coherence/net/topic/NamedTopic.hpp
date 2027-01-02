/*
 * Copyright (c) 2027 Oracle and/or its affiliates.
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
#ifndef COH_TOPIC_NAMED_TOPIC_HPP
#define COH_TOPIC_NAMED_TOPIC_HPP

#include "coherence/lang.ns"
#include "coherence/net/topic/Publisher.hpp"
#include "coherence/net/topic/Subscriber.hpp"

COH_OPEN_NAMESPACE3(coherence,net,topic)

/** Local topic owner. Group setup and opening a new connection are synchronous. */
class COH_EXPORT NamedTopic : public interface_spec<NamedTopic>
    {
    public:
        virtual String::View getName() const = 0;
        virtual int32_t getChannelCount() const = 0;

        /** Ensure a durable group before publishing messages it should retain. */
        virtual void ensureSubscriberGroup(String::View vsGroup) = 0;
        virtual Publisher::Handle createPublisher(int32_t nChannel) = 0;
        virtual Subscriber::Handle createSubscriber(String::View vsGroup) = 0;
        virtual bool isReleased() const = 0;

        /** Close all local aliases and children. Does not destroy the topic. */
        virtual void release() = 0;
    };

COH_CLOSE_NAMESPACE3
#endif
