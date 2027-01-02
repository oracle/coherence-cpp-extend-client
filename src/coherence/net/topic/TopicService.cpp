/*
 * Copyright (c) 2027 Oracle and/or its affiliates.
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
#include "coherence/net/topic/TopicService.hpp"

#include "coherence/io/pof/SystemPofContext.hpp"
#include "coherence/net/CacheFactory.hpp"
#include "coherence/net/messaging/ConnectionException.hpp"
#include "private/coherence/component/net/extend/topic/TopicExecutor.hpp"
#include "private/coherence/component/net/extend/topic/TopicWire.hpp"

#include <map>
#include <vector>

COH_OPEN_NAMESPACE3(coherence,net,topic)

namespace wire = coherence::component::net::extend::topic;
using coherence::io::pof::SimplePofContext;
using coherence::io::pof::SystemPofContext;
using coherence::run::xml::XmlElement;

namespace
    {
    // A lambda can outlive the submitting thread. Keep its SDK references
    // escaped until the worker has consumed the input.
    template<class T>
    std::shared_ptr<FinalView<T> > pin(typename T::View value)
        {
        return std::make_shared<FinalView<T> >(System::common(), value);
        }

    class TopicPosition : public class_spec<TopicPosition, extends<Object>, implements<Position> >
        {
        friend class factory<TopicPosition>;
        public:
            explicit TopicPosition(wire::Position pos) : position(pos) {}
            const wire::Position position;
            int32_t getChannel() const override { return position.channel; }

            bool equals(Object::View other) const override
                {
                auto pos = cast<TopicPosition::View>(other, false);
                return pos != NULL && pos->position == position;
                }

            size32_t hashCode() const override
                {
                return static_cast<size32_t>(position.page ^ (position.page >> 32)) ^
                        static_cast<size32_t>(position.channel) * 31u ^
                        static_cast<size32_t>(position.offset);
                }
        };

    class TopicElement : public class_spec<TopicElement, extends<Object>, implements<Element> >
        {
        friend class factory<TopicElement>;
        public:
            explicit TopicElement(const wire::Delivery& row)
                : m_value(self(), row.value), m_position(self(), TopicPosition::create(row.position)),
                  m_time(row.timestamp), m_receipt(row.receipt) {}

            int32_t getChannel() const override { return m_position->getChannel(); }
            Position::View getPosition() const override { return m_position; }
            Object::View getValue() const override { return m_value; }
            int64_t getTimestamp() const override { return m_time; }

            wire::Delivery delivery() const
                {
                return {getValue(), m_position->position, m_time, m_receipt};
                }

        private:
            FinalView<Object> m_value;
            FinalView<TopicPosition> m_position;
            const int64_t m_time;
            const uint64_t m_receipt;
        };

    class BatchReceipt : public class_spec<BatchReceipt, extends<Object>, implements<PublishBatchResult> >
        {
        friend class factory<BatchReceipt>;
        public:
            BatchReceipt(wire::SimplePublishResult::View result, size32_t count)
                : m_status(result->status->name->equals("Success") ? success :
                        result->status->name->equals("Retry") ? retry : topicFull),
                  m_accepted(static_cast<size32_t>(result->accepted)), m_remaining(result->remaining),
                  m_items(self(), ObjectArray::create(count))
                {
                for (size32_t i = 0; i < m_accepted; ++i)
                    {
                    if (result->errors != NULL && result->errors->exists(i))
                        (*m_items)[i] = result->errors->get(i);
                    else
                        {
                        auto item = cast<wire::PublisherStatus::View>(result->positions->get(i));
                        (*m_items)[i] = TopicPosition::create(item->position->at(result->channel));
                        }
                    }
                }

            Status getStatus() const override { return m_status; }
            size32_t getSize() const override { return m_items->length; }
            size32_t getAcceptedCount() const override { return m_accepted; }
            int32_t getRemainingCapacity() const override { return m_remaining; }

            Outcome getOutcome(size32_t i) const override
                {
                if ((*m_items)[i] == NULL)
                    return unconfirmed;
                return instanceof<Position::View>((*m_items)[i]) ? confirmed : rejected;
                }

            Position::View getPosition(size32_t i) const override
                {
                return cast<Position::View>((*m_items)[i], false);
                }

            Exception::View getError(size32_t i) const override
                {
                return cast<Exception::View>((*m_items)[i], false);
                }

        private:
            const Status m_status;
            const size32_t m_accepted;
            const int32_t m_remaining;
            FinalHandle<ObjectArray> m_items;
        };

    class TopicBatch : public class_spec<TopicBatch, extends<Object>, implements<ReceiveBatch> >
        {
        friend class factory<TopicBatch>;
        public:
            explicit TopicBatch(const std::vector<wire::Delivery>& rows)
                : m_rows(self(), ObjectArray::create(static_cast<size32_t>(rows.size())))
                {
                for (size32_t i = 0; i < m_rows->length; ++i)
                    (*m_rows)[i] = TopicElement::create(rows[i]);
                }

            size32_t getSize() const override { return m_rows->length; }
            Element::View getElement(size32_t i) const override { return cast<Element::View>((*m_rows)[i]); }

        private:
            FinalHandle<ObjectArray> m_rows;
        };

    class TopicCommit : public class_spec<TopicCommit, extends<Object>, implements<CommitResult> >
        {
        friend class factory<TopicCommit>;
        public:
            TopicCommit(const wire::Commit& result, Position::View position)
                : m_status(convert(result.status)), m_confirmed(result.ownershipConfirmed),
                  m_error(self(), result.error), m_position(self(), result.hasPosition ? position : NULL) {}

            Status getStatus() const override { return m_status; }
            bool isOwnershipConfirmed() const override { return m_confirmed; }
            Exception::View getError() const override { return m_error; }
            Position::View getPosition() const override { return m_position; }

        private:
            static Status convert(wire::CommitStatus status)
                {
                switch (status)
                    {
                    case wire::CommitStatus::committed: return committed;
                    case wire::CommitStatus::alreadyCommitted: return alreadyCommitted;
                    case wire::CommitStatus::unowned: return unowned;
                    case wire::CommitStatus::rejected: return rejected;
                    case wire::CommitStatus::nothingToCommit: return nothingToCommit;
                    }
                COH_THROW (IllegalArgumentException::create("Unknown commit status"));
                }

            const Status m_status;
            const bool m_confirmed;
            FinalView<Exception> m_error;
            FinalView<Position> m_position;
        };

    using Pool = std::shared_ptr<wire::Executor>;
    using Lane = std::shared_ptr<wire::Lane>;
    using Pof = std::shared_ptr<FinalView<SimplePofContext> >;
    using Writer = std::shared_ptr<wire::Topic::Publisher>;
    using Reader = std::shared_ptr<wire::Topic::Subscriber>;

    class RemotePublisher : public class_spec<RemotePublisher, extends<Object>, implements<Publisher> >
        {
        friend class factory<RemotePublisher>;
        public:
            RemotePublisher(Pool pool, Lane lane, Pof pof, Writer writer, int32_t channel)
                : m_pool(pool), m_lane(lane), m_pof(pof), m_writer(writer), m_channel(channel) {}

            int32_t getChannel() const override { return m_channel; }
            bool isClosed() const override { return m_pool->closed(m_lane) || m_writer->isClosed(); }
            void close() override { m_pool->close(m_lane); }

            Operation::Handle publish(Object::View value, Completion::Handle callback) override
                {
                COH_ENSURE_PARAM(value);
                COH_ENSURE(!isClosed());
                return m_pool->submit(m_lane, callback, [writer = m_writer, pof = m_pof,
                        channel = m_channel, input = pin<Object>(value)](wire::Dispatch& dispatch)
                    {
                    auto position = writer->publish(channel, *input, &dispatch, *pof);
                    return TopicPosition::create(position);
                    });
                }

            Operation::Handle offer(ObjectArray::View values, Completion::Handle callback)
                {
                COH_ENSURE(!isClosed());
                COH_ENSURE(values != NULL && values->length > 0 && values->length <= maxBatchSize);
                auto snapshot = ObjectArray::create(values->length);
                for (size32_t i = 0; i < values->length; ++i)
                    {
                    COH_ENSURE(values[i] != NULL);
                    snapshot[i] = values[i];
                    }
                return m_pool->submit(m_lane, callback, [writer = m_writer, pof = m_pof,
                        channel = m_channel, input = pin<ObjectArray>(snapshot)](wire::Dispatch& dispatch)
                    {
                    ObjectArray::View batch = *input;
                    auto result = writer->publishBatch(channel, batch, &dispatch, *pof);
                    return BatchReceipt::create(result, batch->length);
                    });
                }

            Operation::Handle flush(Completion::Handle callback) override
                {
                COH_ENSURE(!isClosed());
                return m_pool->submit(m_lane, callback, [](wire::Dispatch&) -> Object::View
                    {
                    return NULL;
                    });
                }

        private:
            const Pool m_pool;
            const Lane m_lane;
            const Pof m_pof;
            const Writer m_writer;
            const int32_t m_channel;
        };

    class RemoteSubscriber : public class_spec<RemoteSubscriber, extends<Object>, implements<Subscriber> >
        {
        friend class factory<RemoteSubscriber>;
        public:
            RemoteSubscriber(Pool pool, Lane lane, Pof pof, Reader reader)
                : m_pool(pool), m_lane(lane), m_pof(pof), m_reader(reader) {}

            bool isClosed() const override { return m_pool->closed(m_lane) || m_reader->isClosed(); }
            void close() override { m_pool->close(m_lane); }

            Operation::Handle receive(Completion::Handle callback) override
                {
                return read(0, callback);
                }

            Operation::Handle read(int64_t millis, Completion::Handle callback)
                {
                COH_ENSURE(!isClosed());
                return m_pool->submit(m_lane, callback,
                        [reader = m_reader, pof = m_pof](wire::Dispatch& dispatch) -> Object::View
                    {
                    wire::Delivery delivery{};
                    if (!reader->receive(delivery, &dispatch, *pof))
                        return NULL;
                    return TopicElement::create(delivery);
                    }, true, millis);
                }

            Operation::Handle poll(size32_t limit, Completion::Handle callback, int64_t millis = 0)
                {
                COH_ENSURE(!isClosed());
                COH_ENSURE(limit > 0 && limit <= maxBatchSize);
                return m_pool->submit(m_lane, callback,
                        [reader = m_reader, pof = m_pof, limit, millis](wire::Dispatch& dispatch) -> Object::View
                    {
                    auto rows = reader->receiveBatch(limit, &dispatch, *pof);
                    if (millis && rows.empty())
                        return NULL;
                    return TopicBatch::create(rows);
                    }, true, millis);
                }

            void schedule(int64_t millis)
                {
                COH_ENSURE(!isClosed());
                m_pool->schedule(m_lane, millis);
                }

            Operation::Handle commit(Element::View row, Completion::Handle callback) override
                {
                auto original = cast<TopicElement::View>(row);
                COH_ENSURE_PARAM(original);
                COH_ENSURE(!isClosed());
                return m_pool->submit(m_lane, callback, [reader = m_reader,
                        element = pin<TopicElement>(original)](wire::Dispatch& dispatch)
                    {
                    auto result = reader->commit((*element)->delivery(), &dispatch);
                    return TopicCommit::create(result, (*element)->getPosition());
                    });
                }

            Operation::Handle owns(int32_t channel, Completion::Handle callback) override
                {
                COH_ENSURE(channel >= 0);
                COH_ENSURE(!isClosed());
                return m_pool->submit(m_lane, callback,
                        [reader = m_reader, channel](wire::Dispatch& dispatch)
                    {
                    return Boolean::valueOf(reader->owns(channel, &dispatch));
                    });
                }

            Operation::Handle heartbeat(Completion::Handle callback) override
                {
                COH_ENSURE(!isClosed());
                return m_pool->submit(m_lane, callback,
                        [reader = m_reader](wire::Dispatch& dispatch) -> Object::View
                    {
                    reader->heartbeat(&dispatch);
                    return NULL;
                    });
                }

        private:
            const Pool m_pool;
            const Lane m_lane;
            const Pof m_pof;
            const Reader m_reader;
        };

    using Topics = std::map<std::string, std::shared_ptr<FinalHandle<NamedTopic> > >;
    struct Registry
        {
        std::mutex mutex;
        Topics topics;
        bool closed = false;
        };

    class RemoteTopic : public class_spec<RemoteTopic, extends<Object>, implements<NamedTopic> >
        {
        friend class factory<RemoteTopic>;
        public:
            RemoteTopic(Pool pool, Pof pof, XmlElement::View scheme, String::View name,
                    std::shared_ptr<Registry> registry)
                : m_pool(pool), m_pof(pof), m_registry(registry), m_name(self(), name),
                  m_topic(scheme, name), m_count(m_topic.channelCount()) {}

            String::View getName() const override { return m_name; }
            int32_t getChannelCount() const override { return m_count; }

            bool isReleased() const override
                {
                std::lock_guard<std::mutex> lock(m_mutex);
                return m_released;
                }

            void ensureSubscriberGroup(String::View group) override
                {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_pool->checkOpen();
                COH_ENSURE(!m_released);
                m_topic.ensureGroup(group);
                }

            Publisher::Handle createPublisher(int32_t channel) override
                {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_pool->checkOpen();
                COH_ENSURE(!m_released && channel >= 0 && channel < m_count);
                Writer writer(new wire::Topic::Publisher(m_topic.publisher()));
                auto lane = child([writer]() { writer->close(); });
                return RemotePublisher::create(m_pool, lane, m_pof, writer, channel);
                }

            Subscriber::Handle createSubscriber(String::View group) override
                {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_pool->checkOpen();
                COH_ENSURE(!m_released);
                Reader reader(new wire::Topic::Subscriber(m_topic.subscriber(group)));
                auto lane = child([reader]() { reader->close(); });
                lane->heartbeat = [reader]() { reader->heartbeat(); };
                return RemoteSubscriber::create(m_pool, lane, m_pof, reader);
                }

            void release() override
                {
                std::vector<std::weak_ptr<wire::Lane> > children;
                {
                std::lock_guard<std::mutex> lock(m_mutex);
                if (m_released)
                    return;
                m_released = true;
                children.swap(m_children);
                }
                std::vector<Lane> active;
                for (auto& ref : children)
                    if (auto lane = ref.lock())
                        active.push_back(lane);
                m_pool->retireChildren(active);
                if (auto registry = m_registry.lock())
                    {
                    std::lock_guard<std::mutex> lock(registry->mutex);
                    std::string key = getName();
                    auto found = registry->topics.find(key);
                    if (found != registry->topics.end() &&
                            get_pointer(NamedTopic::Handle(*found->second)) == this)
                        registry->topics.erase(found);
                    }
                m_topic.close();
                }

        private:
            Lane child(std::function<void()> stop)
                {
                auto lane = std::make_shared<wire::Lane>(stop);
                m_children.erase(std::remove_if(m_children.begin(), m_children.end(),
                        [](const auto& ref) { return ref.expired(); }), m_children.end());
                m_children.push_back(lane);
                return lane;
                }

            const Pool m_pool;
            const Pof m_pof;
            const std::weak_ptr<Registry> m_registry;
            FinalView<String> m_name;
            wire::Topic m_topic;
            const int32_t m_count;
            mutable std::mutex m_mutex;
            bool m_released = false;
            std::vector<std::weak_ptr<wire::Lane> > m_children;
        };

    // Keep cache and topic mappings independent. Exact names win over the
    // longest matching prefix. Unknown or ambiguous schemes fail closed.
    XmlElement::View findScheme(XmlElement::View config, const std::string& name)
        {
        auto list = config->getSafeElement("topic-scheme-mapping");
        std::string selected;
        size_t best = 0;
        for (auto it = list->getElements("topic-mapping"); it->hasNext(); )
            {
            auto mapping = cast<XmlElement::View>(it->next());
            std::string pattern = mapping->getSafeElement("topic-name")->getString()->trim();
            COH_ENSURE(!pattern.empty());
            bool wildcard = pattern.back() == '*';
            if (wildcard)
                pattern.pop_back();
            COH_ENSURE(pattern.find('*') == std::string::npos);
            if (wildcard ? name.compare(0, pattern.size(), pattern) != 0 : name != pattern)
                continue;
            auto rank = pattern.size() * 2 + (wildcard ? 1 : 2);
            if (rank < best)
                continue;
            COH_ENSURE(rank != best);
            best = rank;
            selected = mapping->getSafeElement("scheme-name")->getString()->trim()->getCString();
            }
        if (selected.empty())
            COH_THROW (IllegalArgumentException::create("No matching topic mapping"));
        auto schemes = config->getSafeElement("caching-schemes");
        XmlElement::View result;
        for (auto it = schemes->getElements("remote-topic-scheme"); it->hasNext(); )
            {
            auto scheme = cast<XmlElement::View>(it->next());
            if (selected == scheme->getSafeElement("scheme-name")->getString()->trim()->getCString())
                {
                COH_ENSURE(result == NULL);
                result = scheme;
                }
            }
        if (result == NULL)
            COH_THROW (IllegalArgumentException::create("Missing remote-topic-scheme"));
        return result;
        }

    class RemoteTopicService : public class_spec<RemoteTopicService, extends<Object>,
            implements<TopicService> >
        {
        friend class factory<RemoteTopicService>;
        public:
            RemoteTopicService(XmlElement::View config, SimplePofContext::View pof, size32_t capacity)
                : m_registry(std::make_shared<Registry>()), m_config(self(), config), m_pof(pin<SimplePofContext>(pof)),
                  m_pool(std::make_shared<wire::Executor>(capacity))
                {
                try
                    {
                    m_threads[3] = std::thread([pool = m_pool]() { pool->runDeadlines(); });
                    for (int i = 0; i < 3; ++i)
                        m_threads[i] = std::thread([pool = m_pool, callbacks = i == 2]()
                            {
                            pool->run(callbacks);
                            });
                    }
                catch (...)
                    {
                    close();
                    throw;
                    }
                }

            ~RemoteTopicService()
                {
                close();
                }

            NamedTopic::Handle ensureTopic(String::View name) override
                {
                COH_ENSURE(name != NULL && name->trim()->length() != 0);
                std::string key = name;
                std::lock_guard<std::mutex> lock(m_registry->mutex);
                COH_ENSURE(!m_registry->closed);
                auto it = m_registry->topics.find(key);
                if (it != m_registry->topics.end() && !(*it->second)->isReleased())
                    return *it->second;

                auto scheme = findScheme(m_config, key);
                RemoteTopic::Handle topic;
                try
                    {
                    topic = RemoteTopic::create(m_pool, m_pof, scheme, name, m_registry);
                    }
                catch (coherence::net::messaging::ConnectionException::View failure)
                    {
                    // A missing protocol is different from a bad address,
                    // TLS failure, or unreachable proxy. Preserve the cause.
                    for (Exception::View cause = failure; cause != NULL; cause = cause->getCause())
                        {
                        String::View message = cause->getMessage();
                        if (message != NULL && (message->equals("unsupported protocol: NamedTopicProtocol")
                                || message->equals("unsupported protocol: TopicServiceProtocol")))
                            COH_THROW (UnsupportedOperationException::create(
                                    "Extend proxy does not support Topics", failure));
                        }
                    COH_THROW (failure);
                    }
                m_registry->topics[key] = std::make_shared<FinalHandle<NamedTopic> >(System::common(), topic);
                return topic;
                }

            bool isClosed() const override
                {
                std::lock_guard<std::mutex> lock(m_registry->mutex);
                return m_registry->closed;
                }

            void close() override
                {
                Topics topics;
                {
                std::lock_guard<std::mutex> lock(m_registry->mutex);
                if (m_registry->closed)
                    return;
                m_registry->closed = true;
                topics.swap(m_registry->topics);
                }
                m_pool->shutdown();
                for (auto& entry : topics)
                    {
                    try { (*entry.second)->release(); } catch (...) {}
                    }
                // Workers only retain the executor. A callback may release
                // the last service handle or close its own service.
                for (auto& thread : m_threads)
                    {
                    if (thread.joinable())
                        {
                        if (thread.get_id() == std::this_thread::get_id())
                            thread.detach();
                        else
                            thread.join();
                        }
                    }
                }

        private:
            const std::shared_ptr<Registry> m_registry;
            FinalView<XmlElement> m_config;
            const Pof m_pof;
            const Pool m_pool;
            std::thread m_threads[4];
        };
    }

// Keep the original public virtual interfaces intact. Only the native
// Extend owners currently implement these single-request operations.
Operation::Handle Publisher::publishBatch(ObjectArray::View values, Completion::Handle callback)
    {
    auto publisher = dynamic_cast<RemotePublisher*>(this);
    if (publisher == NULL)
        COH_THROW (UnsupportedOperationException::create("Publisher does not support batches"));
    return publisher->offer(values, callback);
    }

static RemoteSubscriber& nativeSubscriber(Subscriber* owner)
    {
    auto subscriber = dynamic_cast<RemoteSubscriber*>(owner);
    if (subscriber == NULL)
        COH_THROW (UnsupportedOperationException::create("Requires a native Extend subscriber"));
    return *subscriber;
    }

Operation::Handle Subscriber::receiveBatch(size32_t limit, Completion::Handle callback)
    {
    return nativeSubscriber(this).poll(limit, callback);
    }

Operation::Handle Subscriber::receiveFor(int64_t millis, Completion::Handle callback)
    {
    COH_ENSURE(millis > 0);
    return nativeSubscriber(this).read(millis, callback);
    }

Operation::Handle Subscriber::receiveBatchFor(size32_t limit, int64_t millis, Completion::Handle callback)
    {
    COH_ENSURE(millis > 0);
    return nativeSubscriber(this).poll(limit, callback, millis);
    }

void Subscriber::setHeartbeatInterval(int64_t millis)
    {
    nativeSubscriber(this).schedule(millis);
    }

TopicService::Handle TopicService::create(XmlElement::View config,
        SimplePofContext::View pof, size32_t capacity)
    {
    COH_ENSURE_PARAM(config);
    // Complete SDK and application registrations even in a Topics-only process.
    System::loadLibrary(NULL);
    if (pof == NULL)
        pof = SystemPofContext::getInstance();
    auto application = cast<SimplePofContext::Handle>(pof->clone());
    application->setReferenceEnabled(pof->isReferenceEnabled());
    auto snapshot = CacheFactory::loadXml(config->toString());
    return RemoteTopicService::create(snapshot, application, capacity);
    }

COH_CLOSE_NAMESPACE3
