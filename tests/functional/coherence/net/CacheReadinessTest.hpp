/*
 * Copyright (c) 2027, Oracle and/or its affiliates.
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
#include "cxxtest/TestSuite.h"
#include "coherence/lang.ns"
#include "coherence/net/CacheFactory.hpp"
#include "coherence/net/cache/ContinuousQueryCache.hpp"
#include "coherence/net/cache/LocalCache.hpp"
#include "coherence/net/cache/NearCache.hpp"
#include "coherence/net/cache/WrapperNamedCache.hpp"
#include "coherence/util/ConverterCollections.hpp"
#include "coherence/util/NullImplementation.hpp"
#include "coherence/util/filter/AlwaysFilter.hpp"
#include "private/coherence/component/net/extend/RemoteNamedCache.hpp"
#include "private/coherence/component/util/SafeNamedCache.hpp"

using namespace coherence::lang;
using namespace coherence::net;
using namespace coherence::net::cache;
using namespace coherence::util;
using coherence::util::filter::AlwaysFilter;
using coherence::component::net::extend::RemoteNamedCache;
using coherence::component::util::SafeNamedCache;

class CacheReadinessTest : public CxxTest::TestSuite
    {
    public:
        void tearDown()
            {
            CacheFactory::shutdown();
            }

        void testReadyCacheAndRelease()
            {
            NamedCache::Handle hCache = CacheFactory::getCache("dist-readiness");
            bool fSupported = supportsReadiness(hCache);
            TS_ASSERT(hCache->isActive());
            assertReadiness(hCache, fSupported, true);
            hCache->put(String::create("ready"), String::create("value"));
            TS_ASSERT(Object::equals(hCache->get(String::create("ready")), String::create("value")));
            hCache->remove(String::create("ready"));

            WrapperNamedCache::Handle hWrapper = WrapperNamedCache::create(hCache);
            NearCache::Handle hNear = NearCache::create(LocalCache::create(), hCache,
                    CachingMap::listen_none);
            ConverterCollections::EntryConverter::View vConverter =
                    ConverterCollections::EntryConverter::create(
                            NullImplementation::getConverter(), NullImplementation::getConverter());
            NamedCache::Handle hConverted = ConverterCollections::ConverterNamedCache::create(
                    hCache, vConverter, vConverter);
            ContinuousQueryCache::Handle hView = ContinuousQueryCache::create(
                    hCache, AlwaysFilter::getInstance());
            assertReadiness(hWrapper, fSupported, true);
            assertReadiness(hNear, fSupported, true);
            assertReadiness(hConverted, fSupported, true);
            assertReadiness(hView, fSupported, true);
            hView->release();
            TS_ASSERT(!hView->isReady());
            CacheFactory::releaseCache(hCache);
            TS_ASSERT(!hCache->isActive());
            TS_ASSERT(!hCache->isReady());
            TS_ASSERT(!hWrapper->isReady());
            TS_ASSERT(!hNear->isReady());
            TS_ASSERT(!hConverted->isReady());
            }

        void testActiveWithoutStorageIsNotReady()
            {
            // The fixture maps this cache to a dedicated storage-disabled
            // service. It stays active while the normal service remains ready.
            NamedCache::Handle hCache = CacheFactory::getCache("dist-readiness-unavailable");
            bool fSupported = supportsReadiness(hCache);
            TS_ASSERT(hCache->isActive());
            assertReadiness(hCache, fSupported, false);
            NamedCache::Handle hWrapper = WrapperNamedCache::create(hCache);
            NamedCache::Handle hNear = NearCache::create(LocalCache::create(), hCache,
                    CachingMap::listen_none);
            ConverterCollections::EntryConverter::View vConverter =
                    ConverterCollections::EntryConverter::create(
                            NullImplementation::getConverter(), NullImplementation::getConverter());
            NamedCache::Handle hConverted = ConverterCollections::ConverterNamedCache::create(
                    hCache, vConverter, vConverter);
            assertReadiness(hWrapper, fSupported, false);
            assertReadiness(hNear, fSupported, false);
            assertReadiness(hConverted, fSupported, false);
            CacheFactory::releaseCache(hCache);
            TS_ASSERT(!hCache->isReady());
            }

        void testDestroyedCacheIsNotReady()
            {
            NamedCache::Handle hCache = CacheFactory::getCache("dist-readiness-destroyed");
            assertReadiness(hCache, supportsReadiness(hCache), true);
            CacheFactory::destroyCache(hCache);
            TS_ASSERT(!hCache->isActive());
            TS_ASSERT(!hCache->isReady());
            }

    private:
        bool supportsReadiness(NamedCache::Handle hCache)
            {
            RemoteNamedCache::View vRemote = cast<RemoteNamedCache::View>(
                    cast<SafeNamedCache::View>(hCache)->getNamedCache());
            int32_t nVersion = vRemote->getChannel()->getMessageFactory()->getVersion();
            // Readiness starts at 11; tracing advances the client to 12.
            // The two older server lines still negotiate their own maximum.
            TS_ASSERT(nVersion == 10 || nVersion == 11 || nVersion == 12);
            String::View vsServer = System::getProperty("coherence.test.server.version");
            if (vsServer != NULL)
                {
                int32_t nExpected = vsServer->startsWith("14.1.1") ? 10
                        : vsServer->startsWith("14.1.2") ? 11 : 12;
                TS_ASSERT_EQUALS(nVersion, nExpected);
                }
            return nVersion >= 11;
            }

        void assertReadiness(NamedCache::View vCache, bool fSupported, bool fReady)
            {
            if (fSupported)
                {
                TS_ASSERT_EQUALS(vCache->isReady(), fReady);
                }
            else
                {
                TS_ASSERT_THROWS(vCache->isReady(), UnsupportedOperationException::View);
                }
            }
    };
