/*
 * Copyright (c) 2027 Oracle and/or its affiliates.
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
import com.tangosol.net.CacheFactory;
import com.tangosol.net.topic.NamedTopic;

import java.nio.file.Files;
import java.nio.file.Path;
import java.util.concurrent.TimeUnit;

/** Keep deliberate reply loss separate from the bidirectional Java observer. */
public final class TopicFaultPeer {
    public static void main(String[] args) throws Exception {
        try {
            NamedTopic<Long> topic = CacheFactory.getConfigurableCacheFactory().ensureTopic(args[0]);
            int expected = args[0].startsWith("async-batch-") ? 3 : 1;
            topic.ensureSubscriberGroup("fault");
            Files.writeString(Path.of("fault.ready"), "ready");
            long deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(90);
            while (topic.getRemainingMessages("fault") == 0) {
                if (System.nanoTime() >= deadline) {
                    throw new AssertionError("Publication never reached storage");
                }
                Thread.sleep(50);
            }
            if (topic.getRemainingMessages("fault") != expected) {
                throw new AssertionError("Unexpected publication count");
            }
            Files.writeString(Path.of("fault.applied"), "applied");
            while (!Files.exists(Path.of("fault.done"))) {
                if (System.nanoTime() >= deadline) {
                    throw new AssertionError("Fault probe did not finish");
                }
                Thread.sleep(100);
            }
            if (topic.getRemainingMessages("fault") != 0) {
                throw new AssertionError("Expected a single applied commit");
            }
            System.out.println("FAULTS_VERIFIED");
        } finally {
            CacheFactory.shutdown();
        }
    }
}
