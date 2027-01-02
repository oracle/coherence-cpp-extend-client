/*
 * Copyright (c) 2027, Oracle and/or its affiliates.
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
package tracing;

import com.tangosol.discovery.NSLookup;
import com.tangosol.net.CacheFactory;
import com.tangosol.net.DefaultCacheServer;
import com.tangosol.net.DistributedCacheService;
import com.tangosol.net.NamedCache;

import java.net.InetSocketAddress;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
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
            String ready = "ready";
            if (Boolean.getBoolean("test.proxy.enabled"))
                {
                // A cluster member can take the requested port before the
                // proxy binds. Publish the endpoint the proxy actually registered.
                var cluster = new InetSocketAddress("127.0.0.1", Integer.getInteger("coherence.clusterport"));
                var endpoints = NSLookup.lookupExtendProxy(cluster, "TlsProxy");
                if (endpoints.size() != 1)
                    {
                    throw new IllegalStateException("Expected one Extend endpoint, got " + endpoints);
                    }
                var endpoint = (InetSocketAddress) endpoints.iterator().next();
                if (!endpoint.getAddress().isLoopbackAddress() || endpoint.getPort() == 0)
                    {
                    throw new IllegalStateException("Unexpected Extend endpoint " + endpoint);
                    }
                ready = Integer.toString(endpoint.getPort());
                System.out.println("EXTEND_ENDPOINT requested=" + System.getProperty("test.proxy.port")
                        + " bound=" + ready);
                }
            Path signal = Path.of(System.getProperty("test.ready"));
            Path temp = signal.resolveSibling(signal.getFileName() + ".tmp");
            Files.writeString(temp, ready + "\n");
            Files.move(temp, signal, StandardCopyOption.REPLACE_EXISTING);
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
