/*
 * Copyright (c) 2027, Oracle and/or its affiliates.
 *
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
#ifndef COH_TEST_CACHE_FACTORY_FIXTURE_HPP
#define COH_TEST_CACHE_FACTORY_FIXTURE_HPP

#include "cxxtest/GlobalFixture.h"
#include "cxxtest/TestSuite.h"

#include "coherence/net/CacheFactory.hpp"

#include <iostream>

namespace
    {
    // Every functional-test executable owns a client runtime. Stop its
    // services and logger before CxxTest returns and static destruction starts.
    class CacheFactoryFixture : public CxxTest::GlobalFixture
        {
        public:
            bool tearDownWorld() override
                {
                try
                    {
                    coherence::net::CacheFactory::shutdown();
                    std::cout << "CacheFactory shutdown completed" << std::endl;
                    return true;
                    }
                catch (coherence::lang::Exception::View error)
                    {
                    std::cerr << error << std::endl;
                    TS_FAIL("CacheFactory shutdown failed");
                    return false;
                    }
                }
        };

    CacheFactoryFixture cacheFactoryFixture;
    }

#endif // COH_TEST_CACHE_FACTORY_FIXTURE_HPP
