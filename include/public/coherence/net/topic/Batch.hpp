/*
 * Copyright (c) 2027 Oracle and/or its affiliates.
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
#ifndef COH_TOPIC_BATCH_HPP
#define COH_TOPIC_BATCH_HPP

#include "coherence/lang.ns"
#include "coherence/net/topic/Element.hpp"

COH_OPEN_NAMESPACE3(coherence,net,topic)

/** Maximum number of elements in one publish or receive request. */
constexpr size32_t maxBatchSize = 256;

/**
* A validated reply to a single offer. Indexes are zero-based in input order.
* A successful operation may still have a partial result. Check each outcome.
*/
class COH_EXPORT PublishBatchResult : public interface_spec<PublishBatchResult>
    {
    public:
        /** Retry can indicate a sealed page, even when all items fit. */
        enum Status { success, retry, topicFull };
        enum Outcome { confirmed, rejected, unconfirmed };

        virtual Status getStatus() const = 0;
        virtual size32_t getSize() const = 0;

        /** Server prefix length, including any indexed errors. */
        virtual size32_t getAcceptedCount() const = 0;
        /** Capacity hint in the units configured for this topic. */
        virtual int32_t getRemainingCapacity() const = 0;
        virtual Outcome getOutcome(size32_t i) const = 0;
        /** NULL unless the server confirmed a position for this input. */
        virtual Position::View getPosition(size32_t i) const = 0;
        /** NULL unless the server reported an error at this index. */
        virtual Exception::View getError(size32_t i) const = 0;
    };

/** One bounded poll in delivery order. An empty result has size zero. */
class COH_EXPORT ReceiveBatch : public interface_spec<ReceiveBatch>
    {
    public:
        virtual size32_t getSize() const = 0;
        /** Pass this original element to Subscriber::commit after processing. */
        virtual Element::View getElement(size32_t i) const = 0;
    };

COH_CLOSE_NAMESPACE3
#endif
