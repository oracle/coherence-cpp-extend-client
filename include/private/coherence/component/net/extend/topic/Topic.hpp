/*
 * Copyright (c) 2027 Oracle and/or its affiliates.
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
#ifndef COH_PRIVATE_TOPIC_HPP
#define COH_PRIVATE_TOPIC_HPP

#include "coherence/lang.ns"
#include "coherence/run/xml/XmlElement.hpp"

COH_OPEN_NAMESPACE5(coherence,component,net,extend,topic)

// Private single-value profile. The owner never rebinds to a new connection.
struct Position
    {
    int32_t channel;
    int64_t page;
    int32_t offset;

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

struct Commit
    {
    CommitStatus status;
    bool ownershipConfirmed;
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
                Position publish(int32_t channel, Object::View value);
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
                bool receive(Delivery& result);
                void heartbeat();
                bool owns(int32_t channel);
                Commit commit(const Delivery& element);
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
