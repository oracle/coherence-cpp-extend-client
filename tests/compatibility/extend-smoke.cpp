/*
 * Copyright (c) 2026, Oracle and/or its affiliates.
 *
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
#include "coherence/lang/Exception.hpp"
#include "coherence/lang/String.hpp"
#include "coherence/net/CacheFactory.hpp"
#include "coherence/net/NamedCache.hpp"

#include <iostream>

using coherence::lang::Exception;
using coherence::lang::String;
using coherence::net::CacheFactory;
using coherence::net::NamedCache;

int main(int argc, char* argv[])
    {
    if (argc != 2)
        {
        std::cerr << "Usage: extend-smoke <client-cache-config.xml>" << std::endl;
        return 1;
        }

    try
        {
        CacheFactory::configure(CacheFactory::loadXmlFile(String::create(argv[1])));
        NamedCache::Handle cache = CacheFactory::getCache("extend-compatibility");
        String::View key = String::create("key");
        String::View value = String::create("coherence-cpp");
        cache->put(key, value);
        bool matched = value->equals(cache->get(key));
        cache->remove(key);
        CacheFactory::shutdown();
        if (!matched)
            {
            std::cerr << "Coherence Extend cache returned an unexpected value" << std::endl;
            return 1;
            }
        std::cout << "Coherence Extend cache put, get and remove passed" << std::endl;
        return 0;
        }
    catch (const Exception::View& error)
        {
        std::cerr << error << std::endl;
        CacheFactory::shutdown();
        return 1;
        }
    }
