/*
 * Copyright (c) 2027, Oracle and/or its affiliates.
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
#include "private/coherence/component/net/extend/TracingCodec.hpp"
#include "private/coherence/component/net/extend/protocol/cache/AggregateAllRequest.hpp"
#include "private/coherence/component/net/extend/protocol/cache/AggregateFilterRequest.hpp"
#include "private/coherence/component/net/extend/protocol/cache/ClearRequest.hpp"
#include "private/coherence/component/net/extend/protocol/cache/ContainsAllRequest.hpp"
#include "private/coherence/component/net/extend/protocol/cache/ContainsKeyRequest.hpp"
#include "private/coherence/component/net/extend/protocol/cache/ContainsValueRequest.hpp"
#include "private/coherence/component/net/extend/protocol/cache/GetAllRequest.hpp"
#include "private/coherence/component/net/extend/protocol/cache/GetRequest.hpp"
#include "private/coherence/component/net/extend/protocol/cache/IndexRequest.hpp"
#include "private/coherence/component/net/extend/protocol/cache/InvokeAllRequest.hpp"
#include "private/coherence/component/net/extend/protocol/cache/InvokeFilterRequest.hpp"
#include "private/coherence/component/net/extend/protocol/cache/InvokeRequest.hpp"
#include "private/coherence/component/net/extend/protocol/cache/ListenerFilterRequest.hpp"
#include "private/coherence/component/net/extend/protocol/cache/ListenerKeyRequest.hpp"
#include "private/coherence/component/net/extend/protocol/cache/LockRequest.hpp"
#include "private/coherence/component/net/extend/protocol/cache/MapEventMessage.hpp"
#include "private/coherence/component/net/extend/protocol/cache/NoStorageMembers.hpp"
#include "private/coherence/component/net/extend/protocol/cache/PartialResponse.hpp"
#include "private/coherence/component/net/extend/protocol/cache/PutAllRequest.hpp"
#include "private/coherence/component/net/extend/protocol/cache/ReadyRequest.hpp"
#include "private/coherence/component/net/extend/protocol/cache/PutRequest.hpp"
#include "private/coherence/component/net/extend/protocol/cache/QueryRequest.hpp"
#include "private/coherence/component/net/extend/protocol/cache/RemoveAllRequest.hpp"
#include "private/coherence/component/net/extend/protocol/cache/RemoveRequest.hpp"
#include "private/coherence/component/net/extend/protocol/cache/NamedCacheResponse.hpp"
#include "private/coherence/component/net/extend/protocol/cache/SizeRequest.hpp"
#include "private/coherence/component/net/extend/protocol/cache/UnlockRequest.hpp"
#include "private/coherence/component/net/extend/protocol/cache/service/EnsureCacheRequest.hpp"
#include "private/coherence/component/net/extend/protocol/cache/service/DestroyCacheRequest.hpp"

COH_OPEN_NAMESPACE4(coherence,component,net,extend)
int32_t TracingCodec::property(coherence::net::messaging::Protocol::MessageFactory::View factory,
        int32_t type)
    {
    if (factory == NULL || factory->getProtocol() == NULL) return -1;
    String::View name = factory->getProtocol()->getName();
    if (name->equals("NamedCacheProtocol") && factory->getVersion() >= 12)
        {
        // Java NamedCacheFactory, CE 48e588cc1185. Every index is after the
        // existing payload, including inherited fields. Do not use protocol 13.
        switch (type)
            {
            case protocol::cache::AggregateAllRequest::type_id: return 3;
            case protocol::cache::AggregateFilterRequest::type_id: return 3;
            case protocol::cache::ClearRequest::type_id: return 2;
            case protocol::cache::ContainsAllRequest::type_id: return 2;
            case protocol::cache::ContainsKeyRequest::type_id: return 2;
            case protocol::cache::ContainsValueRequest::type_id: return 2;
            case protocol::cache::GetAllRequest::type_id: return 2;
            case protocol::cache::GetRequest::type_id: return 2;
            case protocol::cache::IndexRequest::type_id: return 5;
            case protocol::cache::InvokeAllRequest::type_id: return 3;
            case protocol::cache::InvokeFilterRequest::type_id: return 4;
            case protocol::cache::InvokeRequest::type_id: return 3;
            case protocol::cache::ListenerFilterRequest::type_id: return 7;
            case protocol::cache::ListenerKeyRequest::type_id: return 6;
            case protocol::cache::LockRequest::type_id: return 3;
            case protocol::cache::MapEventMessage::type_id: return 10;
            case protocol::cache::NoStorageMembers::type_id: return 0;
            case protocol::cache::PartialResponse::type_id: return 9;
            case protocol::cache::PutAllRequest::type_id: return 2;
            case protocol::cache::ReadyRequest::type_id: return 1;
            case protocol::cache::PutRequest::type_id: return 5;
            case protocol::cache::QueryRequest::type_id: return 5;
            case protocol::cache::RemoveAllRequest::type_id: return 2;
            case protocol::cache::RemoveRequest::type_id: return 3;
            case protocol::cache::NamedCacheResponse::type_id: return 6;
            case protocol::cache::SizeRequest::type_id: return 1;
            case protocol::cache::UnlockRequest::type_id: return 2;
            default: return -1;
            }
        }
    if (name->equals("CacheServiceProtocol") && factory->getVersion() >= 2)
        {
        switch (type)
            {
            case protocol::cache::service::EnsureCacheRequest::type_id:
            case protocol::cache::service::DestroyCacheRequest::type_id: return 2;
            default: return -1;
            }
        }
    return -1;
    }
COH_CLOSE_NAMESPACE4
