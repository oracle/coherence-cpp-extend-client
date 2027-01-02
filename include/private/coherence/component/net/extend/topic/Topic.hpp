/*
 * Copyright (c) 2027 Oracle and/or its affiliates.
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
#ifndef COH_PRIVATE_TOPIC_HPP
#define COH_PRIVATE_TOPIC_HPP

#include "coherence/lang.ns"
#include "coherence/run/xml/XmlElement.hpp"
#include "coherence/io/Serializer.hpp"
#include "coherence/net/topic/Batch.hpp"
#include <vector>

COH_OPEN_NAMESPACE5(coherence,component,net,extend,topic)

using coherence::net::topic::maxBatchSize;
class SimplePublishResult;

// An owner never rebinds to a new connection.
struct Position
    {
    int32_t channel;
    int64_t page;
    int32_t offset;

    bool precedes(const Position& other) const
        {
        return page < other.page || (page == other.page && offset < other.offset);
        }

    bool operator==(const Position& other) const
        {
        return channel == other.channel && page == other.page && offset == other.offset;
        }
    };

struct Delivery
    {
    Object::Holder value;
    Position position;
    int64_t timestamp;
    uint64_t receipt;
    };

enum class CommitStatus
    {
    committed, alreadyCommitted, unowned, rejected, nothingToCommit
    };

// The asynchronous caller claims each possible send under the same lock
// as cancellation. A commit can involve a separate read-only ownership query.
struct Dispatch
    {
    virtual void begin(bool mutation) = 0;
    virtual int64_t responseTimeout() const { return 15000; }
    protected:
        ~Dispatch() = default;
    };

struct Commit
    {
    CommitStatus status;
    bool ownershipConfirmed;
    bool hasPosition;
    Exception::View error;
    };

class COH_EXPORT Topic
    {
    public:
        class Owner;
        class COH_EXPORT Publisher
            {
            public:
                explicit Publisher(Owner* owner);
                ~Publisher();
                Publisher(const Publisher&) = delete;
                Publisher& operator=(const Publisher&) = delete;
                Position publish(int32_t channel, Object::View value,
                        Dispatch* dispatch = NULL, coherence::io::Serializer::View serializer = NULL);
                TypedHandle<const SimplePublishResult> publishBatch(int32_t channel, ObjectArray::View values,
                        Dispatch* dispatch, coherence::io::Serializer::View serializer);
                bool isClosed() const;
                void cancel();
                void close();
            private:
                Owner* m_owner;
            };

        class COH_EXPORT Subscriber
            {
            public:
                explicit Subscriber(Owner* owner);
                ~Subscriber();
                Subscriber(const Subscriber&) = delete;
                Subscriber& operator=(const Subscriber&) = delete;
                bool receive(Delivery& result, Dispatch* dispatch = NULL,
                        coherence::io::Serializer::View serializer = NULL);
                std::vector<Delivery> receiveBatch(size32_t limit, Dispatch* dispatch,
                        coherence::io::Serializer::View serializer);
                void heartbeat(Dispatch* dispatch = NULL);
                bool owns(int32_t channel, Dispatch* dispatch = NULL);
                Commit commit(const Delivery& element, Dispatch* dispatch = NULL);
                bool isClosed() const;
                void cancel();
                void close();
            private:
                Owner* m_owner;
            };

        Topic(coherence::run::xml::XmlElement::View scheme, String::View name);
        ~Topic();
        Topic(const Topic&) = delete;
        Topic& operator=(const Topic&) = delete;

        int32_t channelCount();
        void ensureGroup(String::View group);
        Publisher publisher();
        Subscriber subscriber(String::View group);
        void close();

    private:
        Owner* m_owner;
    };

COH_CLOSE_NAMESPACE5
#endif
