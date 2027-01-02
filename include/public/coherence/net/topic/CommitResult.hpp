/*
 * Copyright (c) 2027 Oracle and/or its affiliates.
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
#ifndef COH_TOPIC_COMMIT_RESULT_HPP
#define COH_TOPIC_COMMIT_RESULT_HPP

#include "coherence/lang.ns"
#include "coherence/net/topic/Position.hpp"

COH_OPEN_NAMESPACE3(coherence,net,topic)

/** Server result and local ownership confirmation are independent. */
class COH_EXPORT CommitResult : public interface_spec<CommitResult>
    {
    public:
        /**
        * Unowned can advance group progress. AlreadyCommitted may reflect
        * a higher cumulative position. Never infer redelivery from status.
        */
        enum Status { committed, alreadyCommitted, unowned, rejected, nothingToCommit };

        virtual Status getStatus() const = 0;
        /** Reported channel and position, or NULL for the empty sentinel. */
        virtual Position::View getPosition() const = 0;
        virtual Exception::View getError() const = 0;

        /** Matching, error-free Committed or AlreadyCommitted while still owned. */
        virtual bool isOwnershipConfirmed() const = 0;
    };

COH_CLOSE_NAMESPACE3
#endif
