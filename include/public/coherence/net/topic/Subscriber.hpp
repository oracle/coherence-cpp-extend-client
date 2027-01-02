/*
 * Copyright (c) 2027 Oracle and/or its affiliates.
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
#ifndef COH_TOPIC_SUBSCRIBER_HPP
#define COH_TOPIC_SUBSCRIBER_HPP

#include "coherence/lang.ns"
#include "coherence/net/topic/Batch.hpp"
#include "coherence/net/topic/CommitResult.hpp"
#include "coherence/net/topic/Element.hpp"
#include "coherence/net/topic/Operation.hpp"

COH_OPEN_NAMESPACE3(coherence,net,topic)

/** Durable named group with at most one outstanding delivery batch per subscriber. */
class COH_EXPORT Subscriber : public interface_spec<Subscriber>
    {
    public:
        /** Poll once. Returns an Element or NULL for a confirmed empty poll. */
        virtual Operation::Handle receive(Completion::Handle hCallback = NULL) = 0;

        /**
        * Poll once for up to cMax elements (1..maxBatchSize). Returns a
        * ReceiveBatch, possibly empty. Settle the batch before polling again.
        * A commit covers earlier deliveries only within the same channel.
        */
        Operation::Handle receiveBatch(size32_t cMax, Completion::Handle hCallback = NULL);

        /**
        * Cumulative acknowledgement in the original channel. Returns a
        * CommitResult. A stale or foreign receipt fails before commit dispatch.
        */
        virtual Operation::Handle commit(Element::View vElement, Completion::Handle hCallback = NULL) = 0;

        /** Returns Boolean. Ownership can change immediately after the query. */
        virtual Operation::Handle owns(int32_t nChannel, Completion::Handle hCallback = NULL) = 0;

        /** Renew the subscriber while idle. No background heartbeats are scheduled. */
        virtual Operation::Handle heartbeat(Completion::Handle hCallback = NULL) = 0;

        virtual bool isClosed() const = 0;
        /** Cancel pending calls, preserving the group and any uncommitted data. */
        virtual void close() = 0;
    };

COH_CLOSE_NAMESPACE3
#endif
