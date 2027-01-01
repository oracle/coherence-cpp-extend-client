/*
 * Copyright (c) 2026, Oracle and/or its affiliates.
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
#include "coherence/net/CacheFactory.hpp"
#include "coherence/net/InetSocketAddress.hpp"
#include "private/coherence/component/net/extend/RemoteService.hpp"
#include "private/coherence/component/util/SafeCacheService.hpp"
#include "private/coherence/net/Socket.hpp"
#include "private/coherence/net/messaging/ConnectionInitiator.hpp"

#include <iostream>
#include <string>

using namespace coherence::lang;
using coherence::component::net::extend::RemoteService;
using coherence::component::util::SafeCacheService;
using coherence::net::CacheFactory;
using coherence::net::InetSocketAddress;
using coherence::net::Socket;
using coherence::net::messaging::ConnectionEvent;
using coherence::run::xml::XmlElement;

// Exercise client signatures independently of the signature algorithms
// implemented by the Java proxy's JSSE provider.
static void testIdentity(XmlElement::View xml)
    {
    auto tcp = xml->getSafeElement("caching-schemes/remote-cache-scheme/initiator-config/tcp-initiator");
    auto port = tcp->getSafeElement("remote-addresses/socket-address/port")->getInt32();
    auto socket = Socket::create();
    socket->setSoTimeout(5000);
    socket->setSendTimeout(5000);
    socket->connect(InetSocketAddress::create("127.0.0.1", static_cast<uint16_t>(port)), 5000);
    socket->startTls(tcp->getSafeElement("socket-provider/ssl"), 5000);
    for (char c : std::string("extend\n"))
        {
        socket->getOutputStream()->write(static_cast<octet_t>(c));
        }
    for (char c : std::string("dnetxe\n"))
        {
        COH_ENSURE(socket->getInputStream()->read() == static_cast<octet_t>(c));
        }
    socket->close();
    std::cout << "Authenticated TLS exchange passed" << std::endl;
    }

static void testReconnect(XmlElement::Handle xml)
    {
    CacheFactory::configure(xml);
    auto cache = CacheFactory::getCache("extend-compatibility");
    String::View key = "reconnect";
    String::View value = String::create(std::string(65537, 'x'));
    cache->put(key, value);

    // Keep the original cache handle and force the next get to reopen
    // the underlying connection, including discovery and verification.
    auto service = cast<SafeCacheService::Handle>(cache->getCacheService());
    auto remote = cast<RemoteService::Handle>(service->ensureRunningCacheService());
    auto original = remote->getInitiator()->ensureConnection();
    original->close();
    COH_ENSURE(value->equals(cache->get(key)));
    auto replacement = remote->getInitiator()->ensureConnection();
    COH_ENSURE(original != replacement);

    // Connection events run asynchronously. Deliver stale notifications
    // after the new channel is open to cover the race deterministically.
    remote->connectionClosed(ConnectionEvent::create(original,
            ConnectionEvent::connection_closed));
    COH_ENSURE(cache->isActive());
    remote->connectionError(ConnectionEvent::create(original,
            ConnectionEvent::connection_error));
    COH_ENSURE(cache->isActive());
    COH_ENSURE(remote->getInitiator()->ensureConnection() == replacement);
    COH_ENSURE(value->equals(cache->remove(key)));
    COH_ENSURE(!cache->containsKey(key));
    CacheFactory::shutdown();
    std::cout << "Reconnected cache put, get and remove passed" << std::endl;
    }

int main(int argc, char** argv)
    {
    try
        {
        if (argc != 3)
            {
            return 2;
            }
        auto xml = CacheFactory::loadXmlFile(String::create(argv[2]));
        if (std::string(argv[1]) == "identity")
            {
            testIdentity(xml);
            }
        else if (std::string(argv[1]) == "reconnect")
            {
            testReconnect(xml);
            }
        else
            {
            return 2;
            }
        return 0;
        }
    catch (Exception::View error)
        {
        std::cerr << error << std::endl;
        return 1;
        }
    }
