/*
 * Copyright (c) 2027 Oracle and/or its affiliates.
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
#ifndef COH_TOPIC_ELEMENT_HPP
#define COH_TOPIC_ELEMENT_HPP

#include "coherence/lang.ns"
#include "coherence/net/topic/Position.hpp"

COH_OPEN_NAMESPACE3(coherence,net,topic)

/**
* Immutable delivery. Keep the original element until processing completes.
* The receipt belongs only to the delivering subscriber and assignment.
*/
class COH_EXPORT Element : public interface_spec<Element>
    {
    public:
        virtual Object::View getValue() const = 0;
        virtual Position::View getPosition() const = 0;
        virtual int32_t getChannel() const = 0;

        /** Cluster timestamp in milliseconds since the Unix epoch. */
        virtual int64_t getTimestamp() const = 0;
    };

COH_CLOSE_NAMESPACE3
#endif
