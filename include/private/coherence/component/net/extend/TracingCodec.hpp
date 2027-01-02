/*
 * Copyright (c) 2027, Oracle and/or its affiliates.
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
#ifndef COH_TRACING_CODEC_HPP
#define COH_TRACING_CODEC_HPP
#include "private/coherence/net/messaging/Protocol.hpp"

COH_OPEN_NAMESPACE4(coherence,component,net,extend)
class COH_EXPORT TracingCodec
    {
    public:
        static int32_t property(coherence::net::messaging::Protocol::MessageFactory::View factory,
                int32_t type);
    };
COH_CLOSE_NAMESPACE4
#endif
