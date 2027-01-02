# Asynchronous Extend Topics

The [example](topic-example.cpp) opens a named group, publishes on channel 0,
waits up to ten seconds for a message and commits the original delivery. Use a fresh test topic
on a proxy with POF and paged Topics enabled. The [sample configuration](topics.xml)
points at a local plaintext proxy on port 20000. To connect securely, use the
[Extend TLS settings](../../README.md#tls-for-extend) in the same
`tcp-initiator`. NameService discovery uses the configured cluster and proxy
names. The discovery exchange itself is plaintext.

Include `coherence/net/topic/TopicService.hpp` from a C++17 application and
link the same Coherence library used for caches. From the repository root
after configuring the native build environment, build the SDK distribution
and both installed consumers with

```sh
ant -f prj/coherence/build.xml -Ddist.version.dir="$PWD/build/topics-sdk" build stage-sdk
ant -f prj/tests/compatibility/build.xml -Dtopics.sdk="$PWD/build/topics-sdk" build
```

Pass the path to the XML file as the first argument to `topic-example`.
For TLS, build the library with OpenSSL as described in the main README.

## Ownership and configuration

`TopicService::create(xml, pof, capacity)` takes a snapshot of the XML and
application POF registrations. The optional second argument defaults to
the current system POF context. Register the same user type IDs and field
indexes on both sides before creating the service. The system protocol and
application payload use separate POF contexts. Standard evolvable objects
preserve unknown fields during a read and republish.

Keep the service handle alive. Each service owns its topics independently.
An exact topic-name mapping takes precedence over a trailing wildcard.
Among wildcard mappings the longest prefix wins. A mapping names a
`remote-topic-scheme` inside `caching-schemes`. Existing cache mappings
continue to use the cache factory.

Opening a topic or child connection, ensuring a group and releasing resources
are synchronous. Calling `ensureTopic` twice for the same name shares one
owner in that service. Releasing any alias invalidates its siblings and
closes its publishers and subscribers. A subsequent ensure opens a new owner.
Calling `release` on an old alias cannot release the replacement. No release
or close destroys the topic or its groups.

## Processing operations

Each call below returns an `Operation::Handle`. Use `get()` to wait and
`cast<T::View>` to read the result, or pass a `Completion::Handle` as the
last argument to receive a notification. Callbacks receive an
`Operation::View` with a terminal state. They execute serially on the
service's completion thread. They can submit work or close the service.
Return promptly, avoid waiting for another callback and handle application
errors inside the callback. A callback exception cannot change the result.

| Call | Successful result |
| --- | --- |
| `publisher->publish(value)` | A confirmed `Position` with its channel |
| `publisher->flush()` | NULL after earlier operations have settled. Inspect each earlier result separately. |
| `subscriber->receive()` | One `Element`, or NULL for a confirmed empty poll |
| `subscriber->receiveFor(ms)` | One `Element` before the deadline |
| `subscriber->receiveBatchFor(limit, ms)` | A non-empty `ReceiveBatch` of at most `limit` messages |
| `subscriber->commit(element)` | A `CommitResult`, including the server status and any error |
| `subscriber->owns(channel)` | A `Boolean` snapshot of the current assignment |
| `subscriber->heartbeat()` | NULL after acknowledgement |

Use a non-null POF value and keep it unchanged until publication completes.
Publishers use one explicit channel. Each publisher sends in order, and each
subscriber takes receives in order. Two workers can execute independent
owners concurrently. A dedicated timer enforces receive deadlines.
A service admits at most 256 operations by default, counting pending callback
notifications. Supply a smaller or larger positive capacity when creating it.
A closed owner or full queue rejects submission synchronously.

Create the durable subscriber group **before publishing**. Process each
element before committing it. This profile allows one outstanding poll result per
subscriber. Commit is cumulative within its channel. During long idle periods,
use explicit or scheduled heartbeats. After loss or reassignment, close and reopen the
subscriber to obtain a fresh delivery. The same channel number does not make
an earlier receipt valid again. Compare positions only within a topic.

## Bounded batches

`publishBatch` and `receiveBatch` each submit one request and return the same
`Operation` handle as the single-message API. Both accept 1 through
`coherence::net::topic::maxBatchSize` (256) items. A batch occupies one
operation slot. The publisher copies the array slots when you submit it.
Keep the values immutable. Serialization and checking the proxy's total byte
limit finish before the send, so a local encoding or size failure sends nothing.

```cpp
auto values = ObjectArray::create(2);
values[0] = String::create("first");
values[1] = String::create("second");
auto offer = publisher->publishBatch(values);
auto result = cast<PublishBatchResult::View>(offer->get());
for (size32_t i = 0; i < result->getSize(); ++i)
    {
    if (result->getOutcome(i) == PublishBatchResult::confirmed)
        std::cout << "Confirmed " << i << " on " << result->getPosition(i)->getChannel() << std::endl;
    else if (result->getOutcome(i) == PublishBatchResult::rejected)
        std::cerr << "Rejected " << i << " with " << result->getError(i) << std::endl;
    else
        std::cerr << "Unconfirmed " << i << std::endl;
    }
```

A successful operation means a valid reply arrived. Inspect the individual
outcomes before submitting more work that depends on the batch. The server's
`getAcceptedCount()` covers the answered prefix, including any indexed errors.
Only confirmed indexes have a position. The server can return `retry` when
a page fills, even if the last value fit. `topicFull` can also follow partial
acceptance. The remaining capacity is a hint in the topic's configured units.
The client never splits or resends the batch. If a reply is lost, check
`offer->isOutcomeUnknown()` and reconcile with durable state.

```cpp
auto poll = subscriber->receiveBatch(16);
auto batch = cast<ReceiveBatch::View>(poll->get());
for (size32_t i = 0; i < batch->getSize(); ++i)
    {
    auto row = batch->getElement(i);
    std::cout << row->getValue() << std::endl; // process before committing
    auto result = cast<CommitResult::View>(subscriber->commit(row)->get());
    if (!result->isOwnershipConfirmed())
        COH_THROW (IllegalStateException::create("Check group progress before continuing"));
    }
```

A poll may return fewer items than requested. A confirmed empty poll returns
a batch of size zero. A failed poll throws. Process entries in order within
each channel. Committing a later entry also acknowledges earlier entries in
that channel. You can commit the last processed element per channel after
successfully processing its entire prefix. Settle all outstanding channels
before another single or batch poll. To abandon outstanding messages, close
and reopen the subscriber. Old elements cannot be committed by a new owner.

## Timed receives and automatic heartbeats

```cpp
subscriber->setHeartbeatInterval(30000);
auto operation = subscriber->receiveBatchFor(16, 5000);
auto batch = cast<ReceiveBatch::View>(operation->get());
// Process and commit the original elements as in the batch example.
subscriber->setHeartbeatInterval(0);
```

Use `receiveFor(ms)` for one element or `receiveBatchFor(limit, ms)` for the
first available non-empty batch. Supply a duration of 1 through `INT32_MAX`
milliseconds. One monotonic deadline covers queueing, polls, backoff and
decoding. Each confirmed empty reply releases the worker for at least 50 ms
before another poll. Heartbeats, ownership queries and commits can proceed
in that gap. Other receives keep their order. A timed call uses one queue
slot until completion and never retries a transport failure.

Expiry fails the operation with `RequestTimeoutException`. Check
`isClosed()` before continuing. Expiry or cancellation in the queue or between
confirmed empty polls leaves the subscriber usable. If a poll is outstanding
or its delivery is still decoding, the subscriber closes. Reopen explicitly
to obtain any uncommitted deliveries. Use `receive()` or `receiveBatch(limit)`
for a single poll that can return empty.

Automatic heartbeats are off by default. Set a positive interval in milliseconds
(up to `INT32_MAX`) well below the server's subscriber timeout. The server
does not advertise the timeout to this client. The first heartbeat runs after
one interval. The next interval starts after acknowledgement. Setting zero
stops new renewals, and an already started request can finish. You can still
call `heartbeat()` explicitly.

Scheduled renewals share the service workers and serialize with operations
on this subscriber. A busy worker pool or a long in-flight request can delay
them. Renewals never commit messages or restore a revoked assignment. A
failed automatic heartbeat closes the subscriber and fails queued operations.
Close idle subscribers to let other group members take their channels.

## Timeouts, cancellation and recovery

- `await(ms)` returns false on timeout. `get(ms)` throws
  `RequestTimeoutException` on a wait timeout. Zero waits indefinitely.
  Either way, a wait timeout leaves the operation running.
- `cancel()` wins at most once. A queued cancellation sends nothing.
  Cancellation during an outstanding request retires that owner and cancels
  its queued work.
  Dropping the operation handle does not cancel it.
- A failed or cancelled publish or commit with `isOutcomeUnknown()` may
  already have affected storage. The client does not replay it. Check durable
  progress or reconcile with application state before deciding what to do.
- A successful commit operation can transport a negative server result.
  Check `isOwnershipConfirmed()` on that result. Only a matching, error-free
  `committed` or `alreadyCommitted` with continuing ownership confirms
  progress locally. Java can return `unowned` after advancing the group.
  An empty receive is distinct from a transport failure.
- Close cancels pending work and never commits implicitly. Wait for the
  operations you need before closing. Reopen explicitly after loss and
  tolerate redelivery of uncommitted messages.
