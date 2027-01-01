/*
 * Copyright (c) 2027, Oracle and/or its affiliates.
 *
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
#ifndef COH_READY_REQUEST_HPP
#define COH_READY_REQUEST_HPP

#include "coherence/lang.ns"

#include "private/coherence/component/net/extend/AbstractPofResponse.hpp"
#include "private/coherence/component/net/extend/protocol/cache/NamedCacheRequest.hpp"

COH_OPEN_NAMESPACE6(coherence,component,net,extend,protocol,cache)

using coherence::component::net::extend::AbstractPofResponse;


/**
* NamedCache::isReady() request (NamedCache protocol version 11).
*
*/
class COH_EXPORT ReadyRequest
    : public class_spec<ReadyRequest,
        extends<NamedCacheRequest> >
    {
    friend class factory<ReadyRequest>;
    
    // ----- constructors ---------------------------------------------------

    protected:
        /**
        * Create a new ReadyRequest instance.
        */
        ReadyRequest()
            {
            }

    private:
        /**
        * Blocked copy constructor.
        */
        ReadyRequest(const ReadyRequest&);


    // ----- Message interface ----------------------------------------------

    public:
        /**
        * {@inheritDoc}
        */
        virtual int32_t getTypeId() const
            {
            return type_id;
            }


    // ----- internal methods -----------------------------------------------

    protected:
        /**
        * {@inheritDoc}
        */
        virtual void onRun(AbstractPofResponse::Handle /*hResponse*/)
            {
            // Executed only by the server.
            }


    // ----- constants ------------------------------------------------------

    public:
        /**
        * The type identifier of this Message class.
        */
        static const int32_t type_id = 61;
    };

COH_CLOSE_NAMESPACE6

#endif // COH_READY_REQUEST_HPP
