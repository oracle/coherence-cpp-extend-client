/*
 * Copyright (c) 2027 Oracle and/or its affiliates.
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
#include "private/coherence/component/net/extend/topic/Assignment.hpp"
#include "private/coherence/component/net/extend/topic/TopicProtocol.hpp"

#include "coherence/net/DefaultOperationalContext.hpp"
#include "coherence/util/SerializationHelper.hpp"
#include "private/coherence/component/net/extend/PofConnection.hpp"
#include "private/coherence/component/net/extend/RemoteService.hpp"
#include "private/coherence/component/util/Service.hpp"
#include "private/coherence/net/URI.hpp"
#include "private/coherence/net/messaging/ConnectionInitiator.hpp"
#include "private/coherence/security/SecurityHelper.hpp"

#include <memory>
#include <vector>

COH_OPEN_NAMESPACE5(coherence,component,net,extend,topic)

using coherence::io::Serializer;
using coherence::net::DefaultOperationalContext;
using coherence::net::URI;
using coherence::net::messaging::Message;
using coherence::net::messaging::Request;
using coherence::security::SecurityHelper;
using coherence::util::SerializationHelper;

class TopicService : public class_spec<TopicService, extends<RemoteService> >
    {
    friend class factory<TopicService>;
    public:
        ServiceInfo::ServiceType getServiceType() const override
            {
            COH_THROW (UnsupportedOperationException::create("Private topic service"));
            }

        void doConfigure(XmlElement::View scheme) override
            {
            RemoteService::doConfigure(scheme);
            auto initiator = getInitiator();
            cast<coherence::component::util::Service::Handle>(initiator)->setSerializer(topicContext());
            initiator->registerProtocol(TopicProtocol::service());
            initiator->registerProtocol(TopicProtocol::named());
            }

        Channel::Handle openChannel() override
            {
            lookupProxyServiceAddress();
            auto conn = getInitiator()->ensureConnection();
            auto factories = cast<PofConnection::Handle>(conn)->getMessageFactoryMap();
            auto verify = [&](String::View name, int32_t version)
                {
                auto factory = cast<Protocol::MessageFactory::View>(factories->get(name));
                COH_ENSURE(factory != NULL && factory->getVersion() == version);
                };
            verify("MessagingProtocol", 3);
            verify(TopicProtocol::service()->getName(), 1);
            verify(TopicProtocol::named()->getName(), 1);
            return conn->openChannel(TopicProtocol::service(), "TopicServiceProxy",
                    NULL, SecurityHelper::getCurrentSubject());
            }

        Channel::Handle control() { return m_hChannel; }
    };

class TopicReceiver : public class_spec<TopicReceiver, extends<Object>, implements<Channel::Receiver> >
    {
    friend class factory<TopicReceiver>;
    public:
        Assignment assignment;

        String::View getName() const override { return NULL; }
        Protocol::View getProtocol() const override { return TopicProtocol::named(); }
        void registerChannel(Channel::Handle) override {}
        void unregisterChannel(Channel::Handle) override { assignment.retire(); }
        void onChannelClosed(Channel::Handle) override { assignment.retire(); }

        void onMessage(Message::Handle message) override
            {
            auto event = cast<TopicEvent::View>(message);
            if (event->type == subscriberEvent)
                {
                assignment.event(event->ordinal, [&](int32_t channel)
                    {
                    return event->allocation != NULL &&
                            event->allocation->contains(Integer32::valueOf(channel));
                    });
                }
            else if (event->type == publisherEvent && event->publisher != NULL &&
                    (event->publisher->name->equals("Connected") ||
                     event->publisher->name->equals("ChannelsFreed")))
                {
                return;
                }
            else
                {
                assignment.retire();
                }
            }
    };

// PageElement is an external value with the value and DECO_RSVD_1 bits set.
// Parse both lengths before touching the application's serializer.
static Binary::View unpack(Binary::View element, Position& position, int64_t& timestamp)
    {
    auto in = element->getBufferInput();
    COH_ENSURE(in->read() == 18 && in->read() == 0x41);
    int32_t length = in->readInt32();
    COH_ENSURE(length > 0 && static_cast<size32_t>(length) < in->available());
    auto value = in->readBuffer(length)->toBinary();
    length = in->readInt32();
    COH_ENSURE(length > 0 && static_cast<size32_t>(length) == in->available());
    position = {in->readInt32(), in->readInt64(), in->readInt32()};
    timestamp = in->readInt64();
    COH_ENSURE(position.channel >= 0 && position.page >= 0 &&
            position.offset >= 0 && timestamp >= 0 && in->available() == 0);
    return value;
    }

void TopicResponse::run()
    {
    if (isFailure() || !instanceof<SimpleReceiveResult::View>(getResult()))
        return;
    auto result = cast<SimpleReceiveResult::View>(getResult());
    auto receiver = cast<TopicReceiver::Handle>(getChannel()->getReceiver());
    if (result->elements->isEmpty())
        {
        receiver->assignment.empty();
        return;
        }
    auto binaries = ObjectArray::create(result->elements->size());
    for (auto it = result->elements->iterator(); it->hasNext(); )
        {
        auto binary = cast<Binary::View>(it->next());
        Position pos{};
        int64_t timestamp = 0;
        auto value = unpack(binary, pos, timestamp);
        binaries[static_cast<size32_t>(positions.size())] = value;
        positions.push_back(pos);
        timestamps.push_back(timestamp);
        }
    values = binaries;
    receipt = receiver->assignment.deliverBatch(positions);
    }

static TopicRequest::Handle request(Channel::Handle channel, int32_t id)
    {
    return cast<TopicRequest::Handle>(channel->getMessageFactory()->createMessage(id));
    }

class Session
    {
    public:
        Session() : threads(ThreadGroup::create("Topics")), service(TopicService::create()),
                    receiver(TopicReceiver::create()) {}
        ~Session()
            {
            try { close(); } catch (...) {}
            }

        void close()
            {
            std::call_once(stopped, [&]()
                {
                receiver->assignment.retire();
                service->stop();
                COH_ENSURE(threads->join(10000) == 0);
                threads->destroy();
                });
            }

        ThreadGroup::Handle threads;
        TopicService::Handle service;
        TopicReceiver::Handle receiver;
        Channel::Handle control;
        Channel::Handle channel;
        std::once_flag stopped;
    };

class Topic::Owner
    {
    public:
        Owner(XmlElement::View xml, String::View topicName, ServiceOp role,
                String::View group = NULL)
            : scheme(xml), name(topicName), session(std::make_shared<Session>())
            {
            COH_ENSURE(name != NULL && name->length() > 0);
            auto service = session->service;
            service->setThreadGroup(session->threads);
            service->setOperationalContext(DefaultOperationalContext::create());
            service->setServiceName("RemoteTopic");
            service->configure(scheme);
            service->start();
            auto control = session->control = service->control();
            auto req = request(control, role);
            req->name = name;
            req->group = group;
            auto result = control->request(req, 15000);
            auto data = cast<ObjectArray::View>(result, false);
            if (role != ensureTopic)
                {
                COH_ENSURE(data->length == (role == ensurePublisher ? 4u : 3u));
                if (role == ensurePublisher)
                    {
                    COH_ENSURE(cast<Integer64::View>(data[1])->getValue() != 0);
                    maxBytes = cast<Integer64::View>(data[2])->getValue();
                    channels = cast<Integer32::View>(data[3])->getValue();
                    COH_ENSURE(maxBytes > 0 && channels > 0);
                    }
                else
                    {
                    COH_ENSURE(cast<SubscriberId::View>(data[1]) != NULL);
                    COH_ENSURE(group->equals(cast<SubscriberGroup::View>(data[2])->name));
                    }
                }
            auto address = role == ensureTopic ? cast<String::View>(result) : cast<String::View>(data[0]);
            auto uri = URI::create(address);
            int32_t id = Integer32::parse(uri->getSchemeSpecificPart());
            COH_ENSURE(id > 0 && id != control->getId() &&
                    address->equals(COH_TO_STRING("channel:" << id << "#NamedTopicProtocol")));
            session->channel = control->getConnection()->acceptChannel(uri,
                    session->receiver, SecurityHelper::getCurrentSubject());
            COH_ENSURE(session->channel->getId() == id &&
                    session->channel->getMessageFactory()->getVersion() == 1);
            }

        Owner* child(ServiceOp role, String::View group = NULL)
            {
            std::lock_guard<std::mutex> guard(lock);
            session->receiver->assignment.check();
            std::unique_ptr<Owner> owner(new Owner(scheme, name, role, group));
            for (auto it = children.begin(); it != children.end(); )
                if (it->expired())
                    it = children.erase(it);
                else
                    ++it;
            children.push_back(owner->session);
            return owner.release();
            }

        void close()
            {
            std::lock_guard<std::mutex> guard(lock);
            session->close();
            for (auto& ref : children)
                if (auto child = ref.lock())
                    child->close();
            children.clear();
            }

        XmlElement::View scheme;
        String::View name;
        std::shared_ptr<Session> session;
        std::vector<std::weak_ptr<Session>> children;
        std::mutex lock;
        int64_t maxBytes = 0;
        int32_t channels = 0;
    };

Topic::Topic(XmlElement::View scheme, String::View name)
    : m_owner(new Owner(scheme, name, ensureTopic)) {}

Topic::~Topic()
    {
    try { close(); } catch (...) {}
    delete m_owner;
    }

void Topic::close() { m_owner->close(); }

int32_t Topic::channelCount()
    {
    std::lock_guard<std::mutex> guard(m_owner->lock);
    auto session = m_owner->session;
    session->receiver->assignment.check();
    auto req = request(session->control, count);
    req->name = m_owner->name;
    auto n = cast<Integer32::View>(session->control->request(req, 15000))->getValue();
    COH_ENSURE(n > 0);
    return n;
    }

void Topic::ensureGroup(String::View group)
    {
    std::lock_guard<std::mutex> guard(m_owner->lock);
    COH_ENSURE(group != NULL && group->length() > 0);
    auto session = m_owner->session;
    session->receiver->assignment.check();
    auto req = request(session->channel, topic::ensureGroup);
    req->group = group;
    session->channel->request(req, 15000);
    }

Topic::Publisher Topic::publisher()
    {
    return Publisher(m_owner->child(ensurePublisher));
    }

Topic::Subscriber Topic::subscriber(String::View group)
    {
    COH_ENSURE(group != NULL && group->length() > 0);
    return Subscriber(m_owner->child(ensureSimpleSubscriber, group));
    }

Topic::Publisher::Publisher(Owner* owner) : m_owner(owner) {}
Topic::Publisher::~Publisher() { delete m_owner; }
void Topic::Publisher::close() { m_owner->session->close(); }
void Topic::Publisher::cancel() { close(); }
bool Topic::Publisher::isClosed() const
    {
    return m_owner->session->receiver->assignment.isRetired();
    }

Topic::Subscriber::Subscriber(Owner* owner) : m_owner(owner) {}
Topic::Subscriber::~Subscriber() { delete m_owner; }
void Topic::Subscriber::close() { m_owner->session->close(); }
void Topic::Subscriber::cancel() { close(); }
bool Topic::Subscriber::isClosed() const
    {
    return m_owner->session->receiver->assignment.isRetired();
    }

// One outstanding operation per owner. Close/cancel can interrupt a blocked
// wait. Never re-open a channel or retry after entering the send path.
static Object::Holder mutate(Session& session, TopicRequest::Handle req, Dispatch* dispatch)
    {
    if (dispatch)
        dispatch->begin(true);
    try
        {
        return session.channel->request(req, 15000);
        }
    catch (Exception::View error)
        {
        session.receiver->assignment.retire();
        COH_THROW (IllegalStateException::create("Topic mutation outcome unknown", error));
        }
    }

Position Topic::Publisher::publish(int32_t channel, Object::View value,
        Dispatch* dispatch, Serializer::View serializer)
    {
    auto values = ObjectArray::create(1);
    values[0] = value;
    auto result = publishBatch(channel, values, dispatch, serializer);
    // A sealed page can return Retry with a confirmed last element.
    COH_ENSURE(result->accepted == 1 && result->positions->exists(0));
    return cast<PublisherStatus::View>(result->positions->get(0))->position->at(channel);
    }

SimplePublishResult::View Topic::Publisher::publishBatch(int32_t channel, ObjectArray::View values,
        Dispatch* dispatch, Serializer::View serializer)
    {
    COH_ENSURE(channel >= 0 && channel < m_owner->channels);
    COH_ENSURE(values != NULL && values->length > 0 && values->length <= maxBatchSize);
    if (serializer == NULL)
        serializer = SystemPofContext::getInstance();

    // Encode every value before claiming the send. An invalid item or
    // oversized batch cannot leave a partially dispatched prefix.
    auto binaries = ArrayList::create();
    int64_t budget = m_owner->maxBytes;
    for (size32_t i = 0; i < values->length; ++i)
        {
        COH_ENSURE(values[i] != NULL);
        auto binary = SerializationHelper::toBinary(values[i], serializer);
        COH_ENSURE(binary->length() <= budget);
        budget -= binary->length();
        binaries->add(binary);
        }

    std::lock_guard<std::mutex> guard(m_owner->lock);
    auto session = m_owner->session;
    session->receiver->assignment.check();
    auto req = request(session->channel, topic::publish);
    req->channel = channel;
    req->values = binaries;
    auto result = cast<SimplePublishResult::View>(mutate(*session, req, dispatch));
    result->validate(channel, values->length);
    return result;
    }

bool Topic::Subscriber::receive(Delivery& result, Dispatch* dispatch, Serializer::View serializer)
    {
    auto rows = receiveBatch(1, dispatch, serializer);
    if (rows.empty())
        return false;
    result = rows.front();
    return true;
    }

std::vector<Delivery> Topic::Subscriber::receiveBatch(size32_t limit, Dispatch* dispatch,
        Serializer::View serializer)
    {
    std::unique_lock<std::mutex> guard(m_owner->lock);
    auto session = m_owner->session;
    auto& assignment = session->receiver->assignment;
    auto req = request(session->channel, topic::receive);
    req->limit = limit;
    assignment.beginReceive(limit);
    try
        {
        if (dispatch)
            dispatch->begin(false);
        }
    catch (...)
        {
        // A queued deadline or cancellation won before the send.
        assignment.empty();
        throw;
        }
    try
        {
        auto pending = session->channel->send(cast<Request::Handle>(req));
        auto response = cast<TopicResponse::View>(pending->waitForResponse(
                dispatch ? dispatch->responseTimeout() : 15000));
        auto batch = cast<SimpleReceiveResult::View>(response->getResult());
        if (batch->elements->isEmpty())
            {
            assignment.check();
            return {};
            }
        guard.unlock();
        if (serializer == NULL)
            serializer = SystemPofContext::getInstance();
        ObjectArray::View values = response->values;
        std::vector<Delivery> rows;
        rows.reserve(values->length);
        for (size32_t i = 0; i < values->length; ++i)
            {
            auto value = SerializationHelper::fromBinary(cast<Binary::View>(values[i]), serializer);
            COH_ENSURE(value != NULL);
            rows.push_back({value, response->positions[i], response->timestamps[i], response->receipt});
            }
        // Revocation during decoding makes the entire local result stale.
        assignment.checkBatch(response->receipt, rows.size());
        return rows;
        }
    catch (...)
        {
        assignment.retire();
        throw;
        }
    }

void Topic::Subscriber::heartbeat(Dispatch* dispatch)
    {
    std::lock_guard<std::mutex> guard(m_owner->lock);
    auto session = m_owner->session;
    session->receiver->assignment.check();
    if (dispatch)
        dispatch->begin(false);
    session->channel->request(request(session->channel, topic::heartbeat), 15000);
    }

static bool queryOwnership(Session& session, int32_t channel, Dispatch* dispatch)
    {
    auto& assignment = session.receiver->assignment;
    assignment.check();
    if (dispatch)
        dispatch->begin(false);
    auto reply = session.channel->request(request(session.channel, owned), 15000);
    auto channels = cast<Collection::View>(reply);
    auto contains = [&](int32_t id)
        {
        return channels != NULL && channels->contains(Integer32::valueOf(id));
        };
    // A negative query must also revoke the previous receipt. A later
    // assignment of the same channel cannot revive it.
    assignment.event(1, contains);
    assignment.check();
    return contains(channel);
    }

bool Topic::Subscriber::owns(int32_t channel, Dispatch* dispatch)
    {
    std::lock_guard<std::mutex> guard(m_owner->lock);
    return queryOwnership(*m_owner->session, channel, dispatch);
    }

Commit Topic::Subscriber::commit(const Delivery& element, Dispatch* dispatch)
    {
    std::lock_guard<std::mutex> guard(m_owner->lock);
    auto session = m_owner->session;
    auto& assignment = session->receiver->assignment;
    auto position = element.position;
    COH_ENSURE(assignment.current(element));
    COH_ENSURE(queryOwnership(*session, position.channel, dispatch));
    auto req = request(session->channel, topic::commit);
    auto paged = PagedPosition::create();
    paged->page = position.page;
    paged->offset = position.offset;
    req->channel = position.channel;
    req->position = paged;

    COH_ENSURE(assignment.current(element));
    auto reply = cast<ObjectArray::View>(mutate(*session, req, dispatch));
    COH_ENSURE(reply->length == 2 && (reply[1] == NULL || instanceof<PagedPosition::View>(reply[1])));
    auto result = cast<CommitResult::View>(reply[0]);
    // The second entry is a possibly newer head. It never replaces the
    // position attached to this delivery.
    COH_ENSURE(result->matches(position));
    bool current = assignment.current(element, result->confirms(true));
    if (result->status == CommitStatus::unowned)
        assignment.event(1, [&](int32_t id) { return id != position.channel; });
    return {result->status, result->confirms(current), result->position != NULL, result->error};
    }

COH_CLOSE_NAMESPACE5
