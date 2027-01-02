/*
 * Copyright (c) 2027 Oracle and/or its affiliates.
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
#ifndef COH_TOPIC_POSITION_HPP
#define COH_TOPIC_POSITION_HPP

#include "coherence/lang.ns"

COH_OPEN_NAMESPACE3(coherence,net,topic)

/**
* Opaque position within a topic channel. Compare positions for equality
* within one topic. There is no global ordering across channels.
*/
class COH_EXPORT Position : public interface_spec<Position>
    {
    public:
        virtual int32_t getChannel() const = 0;
    };

COH_CLOSE_NAMESPACE3
#endif
