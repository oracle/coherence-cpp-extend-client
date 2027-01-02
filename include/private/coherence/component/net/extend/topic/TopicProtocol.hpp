/*
 * Copyright (c) 2027 Oracle and/or its affiliates.
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
#ifndef COH_TOPIC_PROTOCOL_HPP
#define COH_TOPIC_PROTOCOL_HPP

#include "private/coherence/component/net/extend/topic/TopicWire.hpp"
#include "private/coherence/component/net/extend/AbstractPofProtocol.hpp"
#include "private/coherence/component/net/extend/AbstractPofRequest.hpp"
#include "private/coherence/component/net/extend/AbstractPofResponse.hpp"
#include "private/coherence/component/net/extend/PofChannel.hpp"

COH_OPEN_NAMESPACE5(coherence,component,net,extend,topic)

using coherence::net::messaging::Channel;
using coherence::net::messaging::Protocol;

// IDs are scoped to the protocol of the sending channel.
enum ServiceOp { count = 1, ensureTopic = 5, ensurePublisher = 8, ensureSimpleSubscriber = 12 };
enum TopicOp { ensureGroup = 2, destroyed = 4, publisherEvent = 6, publish = 7,
               owned = 13, commit = 17, heartbeat = 24, subscriberEvent = 25, receive = 26 };

class TopicRequest : public class_spec<TopicRequest, extends<AbstractPofRequest> >
    {
    friend class factory<TopicRequest>;
    public:
        TopicRequest(int32_t op, bool service)
            : name(self()), group(self()), value(self()), position(self()),
              m_op(op), m_service(service) {}

        MemberView<String> name;
        MemberView<String> group;
        MemberView<Binary> value;
        MemberView<PagedPosition> position;
        int32_t channel = 0;

        int32_t getTypeId() const override { return m_op; }
        void onRun(AbstractPofResponse::Handle) override {}
        void writeExternal(PofWriter::Handle out) const override
            {
            AbstractPofRequest::writeExternal(out);
            if (m_service)
                {
                out->writeString(1, name);
                if (m_op == ensureSimpleSubscriber)
                    {
                    out->writeBoolean(12, true);
                    out->writeString(13, group);
                    }
                return;
                }
            switch (m_op)
                {
                case ensureGroup:
                    out->writeString(10, group);
                    break;
                case publish:
                    {
                    out->writeInt32(10, channel);
                    auto values = ArrayList::create();
                    values->add(value);
                    out->writeCollection(11, values,
                            SystemClassLoader::getInstance()->loadByType(typeid(Binary)));
                    break;
                    }
                case receive:
                    out->writeInt32(11, 1);
                    break;
                case commit:
                    out->writeInt32(10, channel);
                    out->writeObject(11, position);
                    break;
                case heartbeat:
                case owned:
                    break;
                default:
                    COH_THROW (IllegalArgumentException::create("Unknown topic request"));
                }
            }
    private:
        const int32_t m_op;
        const bool m_service;
    };

class TopicResponse : public class_spec<TopicResponse, extends<AbstractPofResponse> >
    {
    friend class factory<TopicResponse>;
    public:
        TopicResponse() : value(self()) {}
        int32_t getTypeId() const override { return 0; }
        void readExternal(PofReader::Handle in) override
            {
            COH_ENSURE(in->getVersionId() == 1);
            AbstractPofResponse::readExternal(in);
            }
        bool isExecuteInOrder() const override { return true; }
        void run() override;
        // Set on the service thread before the waiting caller is notified.
        uint64_t receipt = 0;
        Position position{};
        int64_t timestamp = 0;
        MemberView<Binary> value;
    };

class TopicEvent : public class_spec<TopicEvent, extends<AbstractPofMessage> >
    {
    friend class factory<TopicEvent>;
    public:
        explicit TopicEvent(int32_t id)
            : type(id), allocation(self()), publisher(self()), name(self()) {}
        const int32_t type;
        int32_t ordinal = 0;
        MemberView<Collection> allocation;
        MemberView<PublisherEvent> publisher;
        MemberView<String> name;
        int32_t getTypeId() const override { return type; }
        bool isExecuteInOrder() const override { return true; }
        void run() override {}
        void readExternal(PofReader::Handle in) override
            {
            COH_ENSURE(in->getVersionId() == 1);
            AbstractPofMessage::readExternal(in);
            switch (type)
                {
                case destroyed:
                    name = in->readString(1);
                    break;
                case publisherEvent:
                    publisher = cast<PublisherEvent::View>(in->readObject(10));
                    in->readInt32Array(20);
                    break;
                case subscriberEvent:
                    ordinal = in->readInt32(10);
                    in->readInt32Array(11);
                    allocation = in->readCollection(12, ArrayList::create());
                    break;
                }
            }
    };

class TopicFactory : public class_spec<TopicFactory, extends<AbstractPofMessageFactory> >
    {
    friend class factory<TopicFactory>;
    public:
        explicit TopicFactory(bool service) : m_service(service) {}

        AbstractPofMessage::Handle instantiateMessage(int32_t op) const override
            {
            if (op == 0)
                return TopicResponse::create();
            if (m_service)
                {
                COH_ENSURE(op == count || op == ensureTopic || op == ensurePublisher ||
                        op == ensureSimpleSubscriber);
                }
            else
                {
                if (op == destroyed || op == publisherEvent || op == subscriberEvent)
                    return TopicEvent::create(op);
                COH_ENSURE(op == ensureGroup || op == publish || op == receive ||
                        op == owned || op == commit || op == heartbeat);
                }
            return TopicRequest::create(op, m_service);
            }
    private:
        const bool m_service;
    };

class TopicProtocol : public class_spec<TopicProtocol, extends<AbstractPofProtocol> >
    {
    friend class factory<TopicProtocol>;
    public:
        explicit TopicProtocol(bool service) : m_service(service) {}

        static Handle service()
            {
            static FinalHandle<TopicProtocol> protocol(System::common(), create(true));
            return protocol;
            }

        static Handle named()
            {
            static FinalHandle<TopicProtocol> protocol(System::common(), create(false));
            return protocol;
            }

        String::View getName() const override
            {
            return m_service ? "TopicServiceProtocol" : "NamedTopicProtocol";
            }
        int32_t getCurrentVersion() const override { return 1; }
        int32_t getSupportedVersion() const override { return 1; }
        AbstractPofMessageFactory::Handle instantiateMessageFactory(int32_t) const override
            {
            return TopicFactory::create(m_service);
            }
    private:
        const bool m_service;
    };

COH_CLOSE_NAMESPACE5
#endif
