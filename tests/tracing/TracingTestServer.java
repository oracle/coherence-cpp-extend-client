/*
 * Copyright (c) 2027, Oracle and/or its affiliates.
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
package tracing;

import com.tangosol.net.CacheFactory;
import com.tangosol.net.DefaultCacheServer;
import com.tangosol.net.DistributedCacheService;
import com.tangosol.net.NamedCache;

import java.nio.file.Files;
import java.nio.file.Path;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;

/** Signals readiness only after the member can execute a storage operation. */
public class TracingTestServer
    {
    public static void main(String[] args) throws Exception
        {
        DefaultCacheServer server = DefaultCacheServer.startServerDaemon();
        try
            {
            server.waitForServiceStart();
            NamedCache<?, ?> cache = CacheFactory.getCache("extend-compatibility");
            DistributedCacheService service = (DistributedCacheService) cache.getCacheService();
            long deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(90);
            while (service.getStorageEnabledMembers().isEmpty())
                {
                if (System.nanoTime() >= deadline)
                    {
                    throw new IllegalStateException("No storage member joined the tracing fixture");
                    }
                Thread.sleep(100);
                }
            cache.size();
            Files.writeString(Path.of(System.getProperty("test.ready")), "ready\n");
            System.out.println("TRACE_SERVER_READY localStorage=" + service.isLocalStorageEnabled()
                    + " storageMembers=" + service.getStorageEnabledMembers().size());
            new CountDownLatch(1).await();
            }
        finally
            {
            server.shutdownServer();
            }
        }
    }
