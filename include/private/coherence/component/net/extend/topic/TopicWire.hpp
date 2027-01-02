/*
 * Copyright (c) 2027 Oracle and/or its affiliates.
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
#ifndef COH_TOPIC_WIRE_HPP
#define COH_TOPIC_WIRE_HPP

#include "private/coherence/component/net/extend/topic/Topic.hpp"
#include "coherence/io/pof/SystemPofContext.hpp"
#include "coherence/util/ArrayList.hpp"
#include "coherence/util/SparseArray.hpp"
#include "coherence/util/UUID.hpp"

COH_OPEN_NAMESPACE5(coherence,component,net,extend,topic)

using coherence::io::pof::PofReader;
using coherence::io::pof::PofWriter;
using coherence::io::pof::PortableObject;
using coherence::io::pof::PortableObjectSerializer;
using coherence::io::pof::SimplePofContext;
using coherence::io::pof::SystemPofContext;
using coherence::util::ArrayList;
using coherence::util::Binary;
using coherence::util::Collection;
using coherence::util::LongArray;
using coherence::util::SparseArray;

// These Java system types are scoped to the topic initiator. Incoming
// result types are never serialized back to storage by this client.
template<class T> class Result
    : public class_spec<T, extends<Object>, implements<PortableObject> >
    {
    public:
        void writeExternal(PofWriter::Handle) const override
            {
            COH_THROW (UnsupportedOperationException::create("receive-only topic result"));
            }
    };

template<int Id> class EnumValue
    : public class_spec<EnumValue<Id>, extends<Object>, implements<PortableObject> >
    {
    friend class factory<EnumValue<Id>>;
    public:
        EnumValue() : name(this->self()) {}
        MemberView<String> name;
        void readExternal(PofReader::Handle in) override
            {
            name = in->readString(0);
            COH_ENSURE(name != NULL);
            }
        void writeExternal(PofWriter::Handle out) const override
            {
            out->writeString(0, name);
            }
    };

using PublishStatus = EnumValue<541>;
using ReceiveStatus = EnumValue<545>;
using PublisherEvent = EnumValue<547>;
using CommitCode = EnumValue<583>;

class PagedPosition : public class_spec<PagedPosition, extends<Object>, implements<PortableObject> >
    {
    friend class factory<PagedPosition>;
    public:
        int64_t page = 0;
        int32_t offset = 0;

        void readExternal(PofReader::Handle in) override
            {
            COH_ENSURE(in->getVersionId() == 0);
            page = in->readInt64(0);
            offset = in->readInt32(1);
            }

        void writeExternal(PofWriter::Handle out) const override
            {
            out->writeInt64(0, page);
            out->writeInt32(1, offset);
            }

        Position at(int32_t channel) const
            {
            return {channel, page, offset};
            }
    };

class PublisherStatus : public Result<PublisherStatus>
    {
    friend class factory<PublisherStatus>;
    public:
        PublisherStatus() : position(self()) {}
        int32_t channel = 0;
        MemberView<PagedPosition> position;
        void readExternal(PofReader::Handle in) override
            {
            channel = in->readInt32(0);
            position = cast<PagedPosition::View>(in->readObject(1));
            }
    };

// Keep these batch codecs distinct from the earlier single-element types.
// The standalone protocol probe also instantiates these templates.
class SimplePublishResult : public Result<SimplePublishResult>
    {
    friend class factory<SimplePublishResult>;
    public:
        SimplePublishResult() : positions(self()), errors(self()), status(self()) {}
        int32_t channel = 0;
        int32_t accepted = 0;
        int32_t remaining = 0;
        MemberView<LongArray> positions;
        MemberView<LongArray> errors;
        MemberView<PublishStatus> status;

        void readExternal(PofReader::Handle in) override
            {
            COH_ENSURE(in->getVersionId() == 0);
            channel = in->readInt32(0);
            accepted = in->readInt32(1);
            positions = in->readLongArray(2, SparseArray::create());
            errors = in->readLongArray(3, SparseArray::create());
            remaining = in->readInt32(4);
            // The proxy prepares the next page. Skip its private retry cookie.
            status = cast<PublishStatus::View>(in->readObject(6));
            }

        // OfferProcessor numbers positions and errors by original index.
        // Never compact a sparse array or assign positions to an unanswered suffix.
        void validate(int32_t expected, size32_t count) const
            {
            COH_ENSURE(count > 0 && count <= maxBatchSize && channel == expected);
            COH_ENSURE(accepted >= 0 && static_cast<size32_t>(accepted) <= count);
            COH_ENSURE(status != NULL && remaining >= 0);
            COH_ENSURE(status->name->equals("Retry") || status->name->equals("TopicFull") ||
                    (status->name->equals("Success") && static_cast<size32_t>(accepted) == count));
            auto valid = [&](LongArray::View array)
                {
                return array == NULL || array->isEmpty() ||
                        (array->getFirstIndex() >= 0 && array->getLastIndex() < accepted);
                };
            COH_ENSURE(valid(positions) && valid(errors));
            Position previous{channel, -1, -1};
            for (int32_t i = 0; i < accepted; ++i)
                {
                bool placed = positions != NULL && positions->exists(i);
                bool failed = errors != NULL && errors->exists(i);
                COH_ENSURE(placed != failed);
                if (failed)
                    {
                    COH_ENSURE(instanceof<Exception::View>(errors->get(i)));
                    continue;
                    }
                auto item = cast<PublisherStatus::View>(positions->get(i));
                COH_ENSURE(item != NULL && item->channel == channel && item->position != NULL);
                auto position = item->position->at(channel);
                COH_ENSURE(position.page >= 0 && position.offset >= 0 && previous.precedes(position));
                previous = position;
                }
            }
    };

class SimpleReceiveResult : public Result<SimpleReceiveResult>
    {
    friend class factory<SimpleReceiveResult>;
    public:
        SimpleReceiveResult() : elements(self()) {}
        MemberView<Collection> elements;
        void readExternal(PofReader::Handle in) override
            {
            COH_ENSURE(in->getVersionId() == 0);
            elements = in->readCollection(0, ArrayList::create());
            COH_ENSURE(in->readInt32(1) == 0);
            auto status = cast<ReceiveStatus::View>(in->readObject(2));
            COH_ENSURE(status->name->equals("Success"));
            auto head = cast<PagedPosition::View>(in->readObject(3));
            COH_ENSURE(head->page == -1 && head->offset == INT32_MAX);
            COH_ENSURE(elements->size() <= maxBatchSize);
            }
    };

class SubscriberGroup : public Result<SubscriberGroup>
    {
    friend class factory<SubscriberGroup>;
    public:
        SubscriberGroup() : name(self()) {}
        MemberView<String> name;
        void readExternal(PofReader::Handle in) override
            {
            name = in->readString(0);
            COH_ENSURE(in->readInt64(1) == 0);
            }
    };

class SubscriberId : public Result<SubscriberId>
    {
    friend class factory<SubscriberId>;
    public:
        void readExternal(PofReader::Handle in) override
            {
            int32_t notification = in->readInt32(0);
            int32_t member = in->readInt32(1);
            COH_ENSURE(member > 0);
            COH_ENSURE(cast<coherence::util::UUID::View>(in->readObject(2)) != NULL);
            COH_ENSURE(in->readInt64(3) ==
                    ((static_cast<int64_t>(member) << 32) | static_cast<uint32_t>(notification)));
            }
    };

class CommitResult : public Result<CommitResult>
    {
    friend class factory<CommitResult>;
    public:
        CommitResult() : position(self()), error(self()) {}
        int32_t channel = 0;
        MemberView<PagedPosition> position;
        MemberView<Exception> error;
        CommitStatus status = CommitStatus::rejected;

        void readExternal(PofReader::Handle in) override
            {
            COH_ENSURE(in->getVersionId() == 1);
            channel = in->readInt32(0);
            position = cast<PagedPosition::View>(in->readObject(1));
            String::View code = cast<CommitCode::View>(in->readObject(2))->name;
            error = cast<Exception::View>(in->readObject(3));
            if (code->equals("Committed"))
                status = CommitStatus::committed;
            else if (code->equals("AlreadyCommitted"))
                status = CommitStatus::alreadyCommitted;
            else if (code->equals("Unowned"))
                status = CommitStatus::unowned;
            else if (code->equals("NothingToCommit"))
                status = CommitStatus::nothingToCommit;
            else if (!code->equals("Rejected"))
                COH_THROW (IllegalArgumentException::create("Unknown Java commit status"));
            }

        bool confirms(bool current) const
            {
            return current && error == NULL && (status == CommitStatus::committed ||
                    status == CommitStatus::alreadyCommitted);
            }

        bool matches(const Position& requested) const
            {
            if (status == CommitStatus::nothingToCommit && channel == -1 && position == NULL)
                return true;
            return position != NULL && position->at(channel) == requested;
            }
    };

template<class T> void registerType(SimplePofContext::Handle ctx, int32_t id)
    {
    ctx->registerUserType(id, TypedClass<T>::create(), PortableObjectSerializer::create(id));
    }

static inline SimplePofContext::Handle topicContext()
    {
    auto ctx = cast<SimplePofContext::Handle>(SystemPofContext::getInstance()->clone());
    registerType<PublisherStatus>(ctx, 540);
    registerType<PublishStatus>(ctx, 541);
    registerType<SimplePublishResult>(ctx, 542);
    registerType<ReceiveStatus>(ctx, 545);
    registerType<SimpleReceiveResult>(ctx, 546);
    registerType<PublisherEvent>(ctx, 547);
    registerType<SubscriberGroup>(ctx, 560);
    registerType<PagedPosition>(ctx, 580);
    registerType<CommitResult>(ctx, 582);
    registerType<CommitCode>(ctx, 583);
    registerType<SubscriberId>(ctx, 599);
    return ctx;
    }

COH_CLOSE_NAMESPACE5
#endif
