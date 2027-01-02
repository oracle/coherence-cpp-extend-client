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
        * Wait for one element or a non-empty batch. The positive timeout
        * (1..INT32_MAX milliseconds) includes queueing and every poll.
        * Expiry fails the operation with RequestTimeoutException. An
        * unanswered poll at expiry also closes this subscriber.
        */
        Operation::Handle receiveFor(int64_t cMillis, Completion::Handle hCallback = NULL);
        Operation::Handle receiveBatchFor(size32_t cMax, int64_t cMillis,
                Completion::Handle hCallback = NULL);

        /**
        * Cumulative acknowledgement in the original channel. Returns a
        * CommitResult. A stale or foreign receipt fails before commit dispatch.
        */
        virtual Operation::Handle commit(Element::View vElement, Completion::Handle hCallback = NULL) = 0;

        /** Returns Boolean. Ownership can change immediately after the query. */
        virtual Operation::Handle owns(int32_t nChannel, Completion::Handle hCallback = NULL) = 0;

        /**
        * Schedule acknowledged heartbeats on this subscriber. Use zero
        * (the default) to disable, or 1..INT32_MAX milliseconds, well below
        * the server's subscriber timeout. A renewal already started can finish.
        * A failed automatic renewal closes this subscriber without committing.
        */
        void setHeartbeatInterval(int64_t cMillis);

        /** Request an immediate heartbeat, independent of automatic renewal. */
        virtual Operation::Handle heartbeat(Completion::Handle hCallback = NULL) = 0;

        virtual bool isClosed() const = 0;
        /** Cancel pending calls, preserving the group and any uncommitted data. */
        virtual void close() = 0;
    };

COH_CLOSE_NAMESPACE3
#endif
