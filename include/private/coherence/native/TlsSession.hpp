/*
 * Copyright (c) 2026, Oracle and/or its affiliates.
 *
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
#ifndef COH_TLS_SESSION_HPP
#define COH_TLS_SESSION_HPP

#include "private/coherence/native/NativeSocket.hpp"
#include "coherence/run/xml/XmlElement.hpp"

COH_OPEN_NAMESPACE2(coherence,native)

/** One authenticated record stream over a connected NativeSocket. */
class TlsSession
    {
    public:
        static TlsSession* connect(NativeSocket& socket,
                coherence::run::xml::XmlElement::View vSsl, int64_t cMillis);

        virtual ~TlsSession() = default;
        virtual size32_t read(octet_t* ab, size32_t cb, int64_t cMillis) = 0;
        virtual size32_t write(const octet_t* ab, size32_t cb, int64_t cMillis) = 0;
        virtual size32_t available() = 0;
        virtual void shutdown() = 0;
    };

COH_CLOSE_NAMESPACE2

#endif
