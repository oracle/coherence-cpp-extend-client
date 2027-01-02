/*
 * Copyright (c) 2027 Oracle and/or its affiliates.
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
#ifndef COH_TOPIC_OPERATION_HPP
#define COH_TOPIC_OPERATION_HPP

#include "coherence/lang.ns"

COH_OPEN_NAMESPACE3(coherence,net,topic)

/**
* One local completion. A timeout on await() or get() stops only that wait.
* A receiveFor() or receiveBatchFor() deadline fails the operation itself.
* Dropping the handle neither cancels the call nor commits a message.
*/
class COH_EXPORT Operation : public interface_spec<Operation>
    {
    public:
        enum State { pending, succeeded, failed, cancelled };

        virtual State getState() const = 0;

        /** Wait up to cMillis milliseconds, or indefinitely for zero. */
        virtual bool await(int64_t cMillis = 0) const = 0;

        /**
        * Wait for the result. Throw RequestTimeoutException on a wait
        * timeout, or the operation error on cancellation or failure.
        * A successful empty receive and a void operation return NULL.
        */
        virtual Object::View get(int64_t cMillis = 0) const = 0;

        /** NULL unless failed or cancelled. */
        virtual Exception::View getError() const = 0;

        /**
        * A dispatched publish or commit may have taken effect without
        * confirmation. Reconcile with storage before considering a retry.
        */
        virtual bool isOutcomeUnknown() const = 0;

        /**
        * Complete locally as cancelled if still pending. Returns true only
        * for the winning cancellation. Cancellation during a dispatched
        * request retires the owner. Between confirmed empty polls there
        * is no outstanding receive and cancellation leaves the owner open.
        */
        virtual bool cancel() = 0;
    };

/**
* Optional notification on the service's dedicated completion thread.
* The result is available before notification. Return promptly and avoid
* waiting for another callback. Exceptions do not change the result.
*/
class COH_EXPORT Completion : public interface_spec<Completion>
    {
    public:
        virtual void onCompletion(Operation::View vOperation) = 0;
    };

COH_CLOSE_NAMESPACE3
#endif
