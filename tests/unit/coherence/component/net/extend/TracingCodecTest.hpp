/*
 * Copyright (c) 2027, Oracle and/or its affiliates.
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
#include <cxxtest/TestSuite.h>
#include "coherence/io/OctetArrayWriteBuffer.hpp"
#include "coherence/io/pof/SimplePofContext.hpp"
#include "coherence/io/pof/UserTypeReader.hpp"
#include "private/coherence/component/net/extend/PofChannel.hpp"
#include "private/coherence/component/net/extend/PofCodec.hpp"
#include "private/coherence/component/net/extend/AbstractPofMessage.hpp"
#include "private/coherence/component/net/extend/protocol/cache/NamedCacheProtocol.hpp"
#include "private/coherence/component/net/extend/protocol/cache/service/CacheServiceProtocol.hpp"
using namespace coherence::lang;
using namespace coherence::io;
using namespace coherence::io::pof;
using namespace coherence::component::net::extend;

class TracingCodecTest : public CxxTest::TestSuite
    {
    public:
        void verify(coherence::net::messaging::Protocol::View protocol, int version,
                int type, int property, bool supported)
            {
            auto channel = PofChannel::create();
            channel->setMessageFactory(protocol->getMessageFactory(version));
            channel->setSerializer(SimplePofContext::create());
            auto message = cast<AbstractPofMessage::Handle>(channel->getMessageFactory()->createMessage(type));
            coherence::util::tracing::TraceContext carrier{
                {"traceparent", "00-0123456789abcdef0123456789abcdef-0123456789abcdef-01"},
                {"tracestate", "test=value"}};
            message->setTraceContext(carrier);
            auto buffer = OctetArrayWriteBuffer::create(1024);
            auto codec = PofCodec::create();
            codec->encode(channel, message, buffer->getBufferOutput());
            // Inspect the actual POF property independently of the codec's table.
            auto input = buffer->getReadBuffer()->getBufferInput();
            TS_ASSERT_EQUALS(input->readInt32(), type);
            int wireVersion = input->readInt32();
            TS_ASSERT_EQUALS(wireVersion, version);
            auto reader = UserTypeReader::create(input, channel, type, wireVersion);
            auto fields = reader->readMap(property);
            TS_ASSERT_EQUALS(fields != NULL && !fields->isEmpty(), supported);
            auto decoded = cast<AbstractPofMessage::Handle>(codec->decode(channel, buffer->getReadBuffer()->getBufferInput()));
            TS_ASSERT_EQUALS(decoded->getTraceContext() == carrier, supported);
            }

        void testAllJavaCacheTracingProperties()
            {
            // Independent table from Java NamedCacheFactory at CE 48e588cc1185.
            // Do not derive expectations from the C++ implementation.
            const int fields[][2] = {
                {51, 3}, // AggregateAllRequest
                {52, 3}, // AggregateFilterRequest
                {8, 2}, // ClearRequest
                {9, 2}, // ContainsAllRequest
                {2, 2}, // ContainsKeyRequest
                {3, 2}, // ContainsValueRequest
                {21, 2}, // GetAllRequest
                {4, 2}, // GetRequest
                {42, 5}, // IndexRequest
                {54, 3}, // InvokeAllRequest
                {55, 4}, // InvokeFilterRequest
                {53, 3}, // InvokeRequest
                {12, 7}, // ListenerFilterRequest
                {11, 6}, // ListenerKeyRequest
                {31, 3}, // LockRequest
                {13, 10}, // MapEventMessage
                {56, 0}, // NoStorageMembers
                {1000, 9}, // PartialResponse
                {7, 2}, // PutAllRequest
                {61, 1}, // ReadyRequest
                {5, 5}, // PutRequest
                {41, 5}, // QueryRequest
                {10, 2}, // RemoveAllRequest
                {6, 3}, // RemoveRequest
                {0, 6}, // NamedCacheResponse
                {1, 1}, // SizeRequest
                {32, 2}, // UnlockRequest
                };
            for (const auto& field : fields)
                {
                verify(protocol::cache::NamedCacheProtocol::getInstance(), 12, field[0], field[1], true);
                verify(protocol::cache::NamedCacheProtocol::getInstance(), 11, field[0], field[1], false);
                }
            }
        void testCacheServiceNegotiation()
            {
            auto protocol = protocol::cache::service::CacheServiceProtocol::getInstance();
            for (int version : {1, 2})
                for (int type : {1, 2}) verify(protocol, version, type, 2, version == 2);
            }
    };
