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
                    new PagedPosition(-1, Integer.MAX_VALUE))
        };
        Files.write(Path.of("vectors.bin"), ExternalizableHelper.toBinary(values, ctx).toByteArray());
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
                Files.writeString(Path.of(route + ".ready"), "ready");
                Path published = Path.of(route + ".positions");
                long deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(220);
                while (!Files.exists(published)) {
                    if (System.nanoTime() >= deadline) {
                        throw new AssertionError("C++ did not finish " + route);
                    }
                    Thread.sleep(100);
                }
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
                System.out.println("ASYNC_VERIFIED " + route);
                System.out.println("VERIFIED " + route);
                Files.writeString(Path.of(route + ".verified"), "VERIFIED");
            }
        } finally {
            CacheFactory.shutdown();
        }
    }
}
