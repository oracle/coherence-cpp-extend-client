# Private Extend Topics interoperability

This probe exercises the Java simple subscriber (TopicService 12 and
NamedTopic 26) for named groups. Each owner negotiates Messaging 3,
TopicServiceProtocol 1 and NamedTopicProtocol 1 on a dedicated Extend
connection. Caches continue to work on a proxy that refuses Topics.
The SDK has no public Topics API yet.

Process deliveries in channel order and explicitly commit the original
element. A commit is cumulative in its channel. Close preserves the group.
After loss, reopen and obtain a fresh delivery. Even when the socket
survives, connector disconnect invalidates outstanding receipts. An
ownership query cannot prevent a concurrent rebalance.

Java can report Unowned for a commit that **did** advance the group.
Keep that status separate from local refusal before dispatch and from a
lost reply whose remote effect is unknown. Only matching Committed and
AlreadyCommitted confirm progress under continuing ownership. Neither
closing nor stopping a local wait acknowledges a message. A dispatched
cancellation retires its owner. Never replay an uncertain publication
or commit.

## Qualification

Build the SDK, then build `prj/tests/compatibility/build.xml` with
`-Dtls.tests=true`. The Extend TLS workflow runs `test-extend-topics.py`
with the same resolved CE jars, OpenSSL installation and JDKs as the
cache and tracing probes. Each release gets a dedicated storage member
and a storage-disabled proxy. Each route emits a JSON result. Both 14.x
lines must reject the requested topic protocol while a cache stays usable.

The four newer lines also run an independent Java observer. It supplies
system POF vectors, publishes to C++, checks durable group progress and
compares both C++ publication receipts to the Java deliveries. After
that observer exits, a separate plaintext witness verifies a publication
whose acknowledgement was withheld. The loopback relay injects connector
loss and reassignment in the same write as the real ownership and commit
responses. It counts requests so a duplicate mutation fails the test.
