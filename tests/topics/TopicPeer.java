/*
 * Copyright (c) 2027 Oracle and/or its affiliates.
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
import com.tangosol.io.pof.ConfigurablePofContext;
import com.tangosol.internal.net.topic.PublishResult;
import com.tangosol.internal.net.topic.ReceiveResult;
import com.tangosol.internal.net.topic.SimplePublisherStatus;
import com.tangosol.internal.net.topic.SimplePublishResult;
import com.tangosol.internal.net.topic.SimpleReceiveResult;
import com.tangosol.net.CacheFactory;
import com.tangosol.net.NamedCache;
import com.tangosol.net.PagedTopicService;
import com.tangosol.internal.net.topic.impl.paged.PagedTopicCaches;
import com.tangosol.internal.net.topic.impl.paged.model.SubscriberInfo;
import com.tangosol.util.ExternalizableHelper;
import com.tangosol.util.SparseArray;

import java.util.ArrayDeque;
import com.tangosol.net.topic.NamedTopic;
import com.tangosol.net.topic.Publisher;
import com.tangosol.net.topic.Subscriber;
import com.tangosol.internal.net.topic.impl.paged.model.PagedPosition;

import java.nio.file.Files;
import java.nio.file.Path;
import java.util.concurrent.TimeUnit;

/** Independent client of the storage service. Only compiled on Topics-capable lanes. */
public final class TopicPeer {
    private static void vectors() throws Exception {
        var ctx = new ConfigurablePofContext();
        var pos = new PagedPosition(9007199254740997L, 0);
        var entries = new SparseArray<Publisher.Status>();
        entries.set(0, new SimplePublisherStatus(0, pos));
        var sparse = new SparseArray<Publisher.Status>();
        sparse.set(0, new SimplePublisherStatus(0, pos));
        sparse.set(2, new SimplePublisherStatus(0, new PagedPosition(pos.getPage(), 1)));
        var errors = new SparseArray<Throwable>();
        errors.set(1, new IllegalStateException("item refused"));
        var conflict = new SparseArray<Throwable>();
        conflict.set(0, new IllegalArgumentException("conflicting status"));
        Object[] values = {
            new PagedPosition(0, 0),
            Subscriber.CommitResult.NOTHING_TO_COMMIT,
            new Subscriber.CommitResult(0, pos, Subscriber.CommitResultStatus.NothingToCommit),
            new Subscriber.CommitResult(0, pos, Subscriber.CommitResultStatus.Committed),
            new Subscriber.CommitResult(0, pos, Subscriber.CommitResultStatus.AlreadyCommitted),
            new Subscriber.CommitResult(0, pos, Subscriber.CommitResultStatus.Unowned),
            new Subscriber.CommitResult(0, pos, new IllegalArgumentException("rejected")),
            new SimplePublishResult(0, 1, entries, null, 0, null, PublishResult.Status.Success),
            new SimpleReceiveResult(new ArrayDeque<>(), 0, ReceiveResult.Status.Success,
                    new PagedPosition(-1, Integer.MAX_VALUE)),
            new SimplePublishResult(0, 3, sparse, errors, 17, null, PublishResult.Status.TopicFull),
            new SimplePublishResult(0, 1, entries, null, 2, 42L, PublishResult.Status.Retry),
            new SimplePublishResult(0, 0, null, null, 0, null, PublishResult.Status.TopicFull),
            new SimplePublishResult(0, 3, sparse, null, 0, null, PublishResult.Status.Success),
            new SimplePublishResult(0, 1, sparse, null, 0, null, PublishResult.Status.Retry),
            new SimplePublishResult(0, 1, entries, conflict, 0, null, PublishResult.Status.Success)
        };
        Files.write(Path.of("vectors.bin"), ExternalizableHelper.toBinary(values, ctx).toByteArray());
    }

    private static void verifyBatch(NamedTopic<Long> topic, long start, int count) throws Exception {
        if (topic.getRemainingMessages("java") != count) {
            throw new AssertionError("Incorrect publication count for " + topic.getName());
        }
        try (Subscriber<Long> sub = topic.createSubscriber(Subscriber.inGroup("java"))) {
            for (int i = 0; i < count; i++) {
                var row = sub.receive().get(20, TimeUnit.SECONDS);
                if (row.getChannel() != 1 || row.getValue() != start + i || !row.commit().isSuccess()) {
                    throw new AssertionError("Wrong batch element " + i + " on " + topic.getName());
                }
            }
        }
        if (topic.getRemainingMessages("java") != 0) {
            throw new AssertionError("Unexpected extra batch element");
        }
    }

    private static void await(String marker, long deadline) throws Exception {
        while (!Files.exists(Path.of(marker))) {
            if (System.nanoTime() >= deadline) {
                throw new AssertionError("Missing C++ marker " + marker);
            }
            Thread.sleep(25);
        }
    }

    private static void verifyRenewals(NamedTopic<Long> topic, String route, long deadline) throws Exception {
        await(route + ".polling", deadline);
        try (Publisher<Long> publisher = topic.createPublisher(Publisher.OrderBy.id(1))) {
            publisher.publish(9007199254741051L).get(10, TimeUnit.SECONDS);
            await(route + ".idle", deadline);
            // Observe the same subscription in storage, independently of
            // the client timer, while the first message is uncommitted.
            var service = (PagedTopicService) topic.getTopicService();
            String name = PagedTopicCaches.Names.SUBSCRIBERS.cacheNameForTopicName(topic.getName());
            NamedCache<SubscriberInfo.Key, SubscriberInfo> subscribers = service.ensureCache(
                    name, TopicPeer.class.getClassLoader());
            var keys = subscribers.keySet();
            if (keys.size() != 1) {
                throw new AssertionError("Expected one subscriber on " + topic.getName());
            }
            var key = keys.iterator().next();
            var last = subscribers.get(key).getLastHeartbeat();
            for (int n = 0; n < 2; ) {
                if (System.nanoTime() >= deadline) {
                    throw new AssertionError("Missing idle heartbeat on " + topic.getName());
                }
                Thread.sleep(50);
                var current = subscribers.get(key).getLastHeartbeat();
                if (current.isAfter(last)) {
                    ++n;
                    last = current;
                }
            }
            if (topic.getRemainingMessages("cpp") != 1) {
                throw new AssertionError("Heartbeat changed the durable position");
            }
            Files.writeString(Path.of(route + ".renewed"), "verified");
            await(route + ".batching", deadline);
            publisher.publish(9007199254741052L).get(10, TimeUnit.SECONDS);
        }
    }

    public static void main(String[] args) throws Exception {
        try {
            vectors();
            var factory = CacheFactory.getConfigurableCacheFactory();
            for (String route : new String[]{"direct", "discovered"}) {
                NamedTopic<Long> input = factory.ensureTopic("input-" + route);
                NamedTopic<Long> output = factory.ensureTopic("output-" + route);
                input.ensureSubscriberGroup("cpp");
                output.ensureSubscriberGroup("java");
                try (Publisher<Long> pub = input.createPublisher(Publisher.OrderBy.id(1))) {
                    var status = pub.publish(9007199254740997L).get(20, TimeUnit.SECONDS);
                    if (status.getChannel() != 1) {
                        throw new AssertionError("Wrong Java channel");
                    }
                }
                NamedTopic<TopicPayload> source = factory.ensureTopic("async-input-" + route);
                NamedTopic<Object> sink = factory.ensureTopic("async-output-" + route);
                source.ensureSubscriberGroup("cpp");
                sink.ensureSubscriberGroup("java");
                try (Publisher<TopicPayload> pub = source.createPublisher(Publisher.OrderBy.id(1))) {
                    pub.publish(new TopicPayload(9007199254740997L, route)).get(20, TimeUnit.SECONDS);
                }
                NamedTopic<Long> batchIn = factory.ensureTopic("async-batch-input-" + route);
                NamedTopic<Long> batchOut = factory.ensureTopic("async-batch-output-" + route);
                NamedTopic<Long> tiny = factory.ensureTopic("async-tiny-" + route);
                batchIn.ensureSubscriberGroup("cpp");
                batchOut.ensureSubscriberGroup("java");
                tiny.ensureSubscriberGroup("java");
                // A FIXED 64-unit page advertises a 64-byte batch limit too.
                // Leave two slots for a legal four-value C++ offer.
                try (Publisher<Long> pub = tiny.createPublisher(Publisher.OrderBy.id(1))) {
                    for (int i = 0; i < 62; ++i) {
                        pub.publish(9007199254740959L + i);
                    }
                    pub.flush().get(20, TimeUnit.SECONDS);
                }
                if (tiny.getRemainingMessages("java") != 62) {
                    throw new AssertionError("Did not seed the partial-offer page");
                }
                try (Publisher<Long> pub = batchIn.createPublisher(Publisher.OrderBy.id(1))) {
                    for (int i = 0; i < 4; i++) {
                        pub.publish(9007199254741001L + i).get(20, TimeUnit.SECONDS);
                    }
                }
                NamedTopic<Long> waiting = factory.ensureTopic("async-wait-" + route);
                waiting.ensureSubscriberGroup("cpp");
                Files.writeString(Path.of(route + ".ready"), "ready");
                Path published = Path.of(route + ".positions");
                long deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(220);
                verifyRenewals(waiting, route, deadline);
                await(published.toString(), deadline);
                if (waiting.getRemainingMessages("cpp") != 0) {
                    throw new AssertionError("Timed receives did not advance the group");
                }
                System.out.println("IDLE_RENEWALS_VERIFIED " + route);
                var positions = Files.readAllLines(published);
                if (input.getRemainingMessages("cpp") != 0 || output.getRemainingMessages("java") != 2
                        || positions.size() != 2) {
                    throw new AssertionError("Unexpected durable progress");
                }
                try (Subscriber<Long> sub = output.createSubscriber(Subscriber.inGroup("java"))) {
                    for (int i = 0; i < 2; i++) {
                        var row = sub.receive().get(20, TimeUnit.SECONDS);
                        var pos = (PagedPosition) row.getPosition();
                        String receipt = row.getChannel() + " " + pos.getPage() + " " + pos.getOffset();
                        if (!receipt.equals(positions.get(i)) || row.getChannel() != 1
                                || row.getValue() != 9007199254740993L + i * 2 || !row.commit().isSuccess()) {
                            throw new AssertionError("Wrong C++ element or commit " + receipt);
                        }
                    }
                }
                if (output.getRemainingMessages("java") != 0) {
                    throw new AssertionError("Java commit did not advance the group");
                }
                if (source.getRemainingMessages("cpp") != 0 || sink.getRemainingMessages("java") != 2) {
                    throw new AssertionError("Unexpected public API group progress");
                }
                try (Subscriber<Object> sub = sink.createSubscriber(Subscriber.inGroup("java"))) {
                    var first = sub.receive().get(20, TimeUnit.SECONDS);
                    var value = (TopicPayload) first.getValue();
                    if (first.getChannel() != 1 || value.id != 9007199254740997L
                            || !route.equals(value.extra) || !first.commit().isSuccess()) {
                        throw new AssertionError("Lost an evolvable field or reordered publications");
                    }
                    var second = sub.receive().get(20, TimeUnit.SECONDS);
                    if (second.getChannel() != 1 || !Long.valueOf(9007199254740999L).equals(second.getValue())
                            || !second.commit().isSuccess()) {
                        throw new AssertionError("Wrong second publication");
                    }
                }
                if (sink.getRemainingMessages("java") != 0) {
                    throw new AssertionError("Java subscriber did not consume public API publications");
                }
                if (batchIn.getRemainingMessages("cpp") != 0 || batchOut.getRemainingMessages("cpp") != 0) {
                    throw new AssertionError("C++ batch commit did not advance the group");
                }
                verifyBatch(batchOut, 9007199254741011L, 3);
                verifyBatch(tiny, 9007199254740959L, 64);
                System.out.println("BATCH_VERIFIED " + route);
                System.out.println("ASYNC_VERIFIED " + route);
                System.out.println("VERIFIED " + route);
                Files.writeString(Path.of(route + ".verified"), "VERIFIED");
            }
        } finally {
            CacheFactory.shutdown();
        }
    }
}
