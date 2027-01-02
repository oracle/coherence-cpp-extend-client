/*
 * Copyright (c) 2027 Oracle and/or its affiliates.
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
#ifndef COH_TOPIC_PUBLISHER_HPP
#define COH_TOPIC_PUBLISHER_HPP

#include "coherence/lang.ns"
#include "coherence/net/topic/Batch.hpp"
#include "coherence/net/topic/Operation.hpp"
#include "coherence/net/topic/Position.hpp"

COH_OPEN_NAMESPACE3(coherence,net,topic)

/** Ordered, single-channel publisher. Each instance has an independent connection. */
class COH_EXPORT Publisher : public interface_spec<Publisher>
    {
    public:
        virtual int32_t getChannel() const = 0;

        /**
        * Publish one non-null POF value. Keep the value unchanged until
        * completion. The operation returns the server-confirmed Position.
        */
        virtual Operation::Handle publish(Object::View vValue, Completion::Handle hCallback = NULL) = 0;

        /**
        * Offer 1..maxBatchSize non-null values on this channel in one request.
        * Copies array slots on submission. Keep the values immutable. The
        * total serialized size must fit the negotiated publisher byte limit.
        * Returns PublishBatchResult. No automatic splitting or replay.
        */
        Operation::Handle publishBatch(ObjectArray::View vaValues, Completion::Handle hCallback = NULL);

        /** A local barrier after previous calls. Inspect their individual results. */
        virtual Operation::Handle flush(Completion::Handle hCallback = NULL) = 0;

        virtual bool isClosed() const = 0;
        /** Cancel pending calls. For orderly shutdown, await flush first. */
        virtual void close() = 0;
    };

COH_CLOSE_NAMESPACE3
#endif
