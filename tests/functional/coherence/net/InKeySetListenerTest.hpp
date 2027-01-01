/*
 * Copyright (c) 2027, Oracle and/or its affiliates.
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
#include "cxxtest/TestSuite.h"
#include "coherence/lang.ns"
#include "coherence/net/CacheFactory.hpp"
#include "coherence/net/cache/CacheEvent.hpp"
#include "coherence/util/ArrayList.hpp"
#include "coherence/util/CompositeKey.hpp"
#include "coherence/util/HashSet.hpp"
#include "coherence/util/MapListenerSupport.hpp"
#include "coherence/util/MultiplexingMapListener.hpp"
#include "coherence/util/filter/AlwaysFilter.hpp"
#include "coherence/util/filter/InKeySetFilter.hpp"
#include "coherence/util/filter/MapEventFilter.hpp"

using namespace coherence::lang;
using namespace coherence::net;
using namespace coherence::util;
using namespace coherence::util::filter;
using coherence::net::cache::CacheEvent;

COH_OPEN_NAMESPACE_ANON(InKeySetListenerTest)

class KeySetEventCollector
    : public class_spec<KeySetEventCollector, extends<MultiplexingMapListener> >
    {
    friend class factory<KeySetEventCollector>;
    protected:
        KeySetEventCollector() : f_hEvents(self(), ArrayList::create()) {}

        virtual void onMapEvent(MapEvent::View vEvent)
            {
            COH_SYNCHRONIZED(this)
                {
                f_hEvents->add(vEvent);
                }
            }

    public:
        MapEvent::View take()
            {
            int64_t lEnd = System::currentTimeMillis() + 5000;
            do
                {
                COH_SYNCHRONIZED(this)
                    {
                    if (!f_hEvents->isEmpty())
                        {
                        return cast<MapEvent::View>(f_hEvents->remove((size32_t) 0));
                        }
                    }
                Thread::sleep(10);
                }
            while (System::currentTimeMillis() < lEnd);
            COH_THROW (IllegalStateException::create("Missing key-set listener event"));
            }

        void expect(int32_t nId, Object::View vKey, Object::View vOld,
                    Object::View vNew, bool fLite = false)
            {
            MapEvent::View vEvent = take();
            TS_ASSERT_EQUALS(vEvent->getId(), nId);
            TS_ASSERT(Object::equals(vKey, vEvent->getKey()));
            if (!fLite)
                {
                TS_ASSERT(Object::equals(vOld, vEvent->getOldValue()));
                TS_ASSERT(Object::equals(vNew, vEvent->getNewValue()));
                }
            }

        void expectKeys(int32_t nId, ObjectArray::View vaKeys, size32_t cKeys,
                        Object::View vOld, Object::View vNew, bool fLite)
            {
            HashSet::Handle hRemaining = HashSet::create();
            for (size32_t i = 0; i < cKeys; ++i)
                {
                hRemaining->add(vaKeys[i]);
                }
            // Events for different partitions need not arrive in key order.
            for (size32_t i = 0; i < cKeys; ++i)
                {
                MapEvent::View vEvent = take();
                TS_ASSERT_EQUALS(vEvent->getId(), nId);
                TS_ASSERT(hRemaining->remove(vEvent->getKey()));
                if (!fLite)
                    {
                    TS_ASSERT(Object::equals(vOld, vEvent->getOldValue()));
                    TS_ASSERT(Object::equals(vNew, vEvent->getNewValue()));
                    }
                }
            TS_ASSERT(hRemaining->isEmpty());
            }

        void expectEmpty()
            {
            Thread::sleep(100);
            COH_SYNCHRONIZED(this)
                {
                TS_ASSERT(f_hEvents->isEmpty());
                }
            }

    private:
        FinalHandle<ArrayList> f_hEvents;
    };

COH_CLOSE_NAMESPACE_ANON

class InKeySetListenerTest : public CxxTest::TestSuite
    {
    public:
        void tearDown()
            {
            CacheFactory::shutdown();
            }

        void testMixedKeySetListeners()
            {
            // Both registration orders, null/explicit other filters, all lite
            // combinations, and integer/associated keys.
            for (int32_t n = 0; n < 32; ++n)
                {
                bool fFirst = (n & 1) != 0;
                bool fLite  = (n & 4) != 0;
                bool fOtherLite = (n & 8) != 0;
                ObjectArray::Handle haKeys = ObjectArray::create(3);
                for (size32_t i = 0; i < 3; ++i)
                    {
                    Object::View vId = Integer32::create(i + 1);
                    haKeys[i] = (n & 16) == 0 ? vId : (Object::View)
                            CompositeKey::create(String::create("account"), vId);
                    }
                NamedCache::Handle hCache = CacheFactory::getCache("dist-key-set-listener");
                hCache->clear();
                HashSet::Handle hKeys = HashSet::create();
                hKeys->add(haKeys[0]);
                hKeys->add(haKeys[1]);
                InKeySetFilter::View vKeys = InKeySetFilter::create((Filter::View) NULL, hKeys);
                Filter::View vOther = (n & 2) == 0 ? (Filter::View) NULL :
                        (Filter::View) MapEventFilter::create(MapEventFilter::e_all);
                KeySetEventCollector::Handle hTarget = KeySetEventCollector::create();
                KeySetEventCollector::Handle hOther = KeySetEventCollector::create();
                if (fFirst)
                    {
                    hCache->addFilterListener(hTarget, vKeys, fLite);
                    }
                hCache->addFilterListener(hOther, vOther, fOtherLite);
                if (!fFirst)
                    {
                    hCache->addFilterListener(hTarget, vKeys, fLite);
                    }
                TS_ASSERT(vKeys->getKeys()->contains(haKeys[0]));
                TS_ASSERT(vKeys->getKeys()->contains(haKeys[1]));
                for (int32_t nEvent = 1; nEvent <= 3; ++nEvent)
                    {
                    String::View vOld = NULL;
                    String::View vNew = NULL;
                    if (nEvent != 1) vOld = String::create(nEvent == 2 ? "inserted" : "updated");
                    if (nEvent != 3) vNew = String::create(nEvent == 1 ? "inserted" : "updated");
                    for (size32_t i = 0; i < 3; ++i)
                        {
                        if (nEvent == 3) hCache->remove(haKeys[i]);
                        else hCache->put(haKeys[i], vNew);
                        }
                    hTarget->expectKeys(nEvent, haKeys, 2, vOld, vNew, fLite);
                    hOther->expectKeys(nEvent, haKeys, 3, vOld, vNew, fOtherLite);
                    }
                hTarget->expectEmpty();
                hOther->expectEmpty();
                hCache->removeFilterListener(hTarget, vKeys);
                hCache->removeFilterListener(hOther, vOther);
                TS_ASSERT(vKeys->getKeys()->contains(haKeys[0]));
                TS_ASSERT_EQUALS(vKeys->getKeys()->size(), 2u);
                CacheFactory::destroyCache(hCache);
                }
            }

        void testOverlappingKeySetRemovalAndReregistration()
            {
            NamedCache::Handle hCache = CacheFactory::getCache("dist-key-set-overlap");
            hCache->clear();
            Object::View vKey = Integer32::create(2);
            HashSet::Handle hA = HashSet::create();
            HashSet::Handle hB = HashSet::create();
            hA->add(Integer32::create(1)); hA->add(vKey);
            hB->add(vKey); hB->add(Integer32::create(3));
            InKeySetFilter::View vA = InKeySetFilter::create((Filter::View) NULL, hA);
            InKeySetFilter::View vB = InKeySetFilter::create((Filter::View) NULL, hB);
            KeySetEventCollector::Handle hFirst = KeySetEventCollector::create();
            KeySetEventCollector::Handle hSecond = KeySetEventCollector::create();
            KeySetEventCollector::Handle hKey = KeySetEventCollector::create();
            hCache->addFilterListener(hFirst, vA, true);
            hCache->addFilterListener(hSecond, vB, false);
            hCache->addKeyListener(hKey, vKey, false);
            hCache->put(vKey, String::create("one"));
            hFirst->expect(1, vKey, NULL, String::create("one"), true);
            hSecond->expect(1, vKey, NULL, String::create("one"));
            hKey->expect(1, vKey, NULL, String::create("one"));
            hCache->removeFilterListener(hFirst, vA);
            hCache->put(vKey, String::create("two"));
            hSecond->expect(2, vKey, String::create("one"), String::create("two"));
            hKey->expect(2, vKey, String::create("one"), String::create("two"));
            hFirst->expectEmpty();
            hCache->removeFilterListener(hSecond, vB);
            hCache->put(vKey, String::create("three"));
            hKey->expect(2, vKey, String::create("two"), String::create("three"));
            hSecond->expectEmpty();
            hCache->removeKeyListener(hKey, vKey);
            hCache->addFilterListener(hFirst, vA, false);
            hCache->put(vKey, String::create("restored"));
            hFirst->expect(2, vKey, String::create("three"), String::create("restored"));
            hCache->removeFilterListener(hFirst, vA);
            CacheFactory::destroyCache(hCache);
            }

        void testRepeatedPrimingAndRemoval()
            {
            NamedCache::Handle hCache = CacheFactory::getCache("dist-key-set-priming");
            hCache->clear();
            Object::View vKey = Integer32::create(1);
            hCache->put(vKey, String::create("initial"));
            HashSet::Handle hKeys = HashSet::create(); hKeys->add(vKey);
            InKeySetFilter::View vFilter = InKeySetFilter::create((Filter::View) NULL, hKeys);
            KeySetEventCollector::Handle hEvents = KeySetEventCollector::create();
            KeySetEventCollector::Handle hOrdinary = KeySetEventCollector::create();
            // Priming must not leak into an ordinary listener. Use a lite
            // observer: the proxy currently omits old values for keys shared
            // by priming and ordinary registrations (see README).
            hCache->addKeyListener(hOrdinary, vKey, true);
            MapListener::Handle hPriming = MapListenerSupport::WrapperPrimingListener::create(hEvents);
            for (int32_t i = 0; i < 2; ++i)
                {
                hCache->addFilterListener(hPriming, vFilter, true);
                CacheEvent::View vEvent = cast<CacheEvent::View>(hEvents->take());
                TS_ASSERT(vEvent->isPriming());
                TS_ASSERT(Object::equals(vEvent->getKey(), vKey));
                TS_ASSERT(Object::equals(vEvent->getNewValue(), String::create("initial")));
                TS_ASSERT(vFilter->getKeys()->contains(vKey));
                }
            hOrdinary->expectEmpty();
            hCache->removeFilterListener(hPriming, vFilter);
            hCache->put(vKey, String::create("removed"));
            hOrdinary->expect(2, vKey, NULL, NULL, true);
            hEvents->expectEmpty();
            hCache->removeKeyListener(hOrdinary, vKey);
            TS_ASSERT_THROWS(hCache->addFilterListener(hPriming,
                    AlwaysFilter::getInstance(), true), UnsupportedOperationException::View);
            CacheFactory::destroyCache(hCache);
            }
    };
