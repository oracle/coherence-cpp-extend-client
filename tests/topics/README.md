# Extend Topics interoperability

The private probe exercises the Java simple subscriber (TopicService 12 and
NamedTopic 26) for named groups. Each owner negotiates Messaging 3,
TopicServiceProtocol 1 and NamedTopicProtocol 1 on a dedicated Extend
connection. Caches continue to work on a proxy that refuses Topics.
The public probe and [example](../../examples/topics/README.md) compile and
link against the staged SDK distribution without private headers.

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

Build and stage the SDK with `build stage-sdk -Ddist.version.dir="$PWD/build/topics-sdk"`,
then build `prj/tests/compatibility/build.xml` with `-Dtls.tests=true` and
`-Dtopics.sdk="$PWD/build/topics-sdk"`. The Extend TLS workflow runs `test-extend-topics.py`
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

The installed client also round-trips a Java v2 POF payload through a C++
v1 class, verifies alias and session isolation, and closes the service
from a completion callback. Java checks both publication order and the
unknown v2 field. Additional plaintext controls exercise queue saturation,
local cancellation before dispatch, wait timeouts, and an applied commit
whose acknowledgement is dropped. Each fault scenario runs with an
independent Java witness. Its final durable count and the relay's actual
mutation count must both match.

The installed probe exercises bounded batches on both routes in every
transport mode. Java seeds four messages for a bounded receive, verifies
partial commit and redelivery through the C++ probe, then checks the final
durable count. A second group compares each C++ publication position with
its own delivery. A separate fixed-size page holds 62 of 64 entries before
a four-value offer. The proxy must confirm two positions and leave two
unconfirmed. Java checks the full stored sequence. Java-generated POF vectors
also cover sparse errors, TopicFull, Retry and malformed indexes.

Two additional plaintext scenarios with independent Java witnesses withhold
a three-value publish reply or drop its cumulative commit reply. The relay
counts exactly one offer and one commit in each scenario.

Timed single and batch receives start before the independent Java publisher
sends any data. An explicit heartbeat must complete while the first receive
is pending. With the first delivery held and no further application calls,
Java checks two advances of the same subscriber's storage heartbeat timestamp.
The group must still have its uncommitted message. Java publishes a second
message for the bounded batch wait and verifies both commits. An empty wait
must fail with a receive timeout. These assertions run on both connection
paths in plaintext, TLS and mTLS.

A separate plaintext relay holds a receive reply through its deadline, then
drops an automatic heartbeat reply on the replacement subscriber. The client
must reopen after each failure and commit the original position exactly once.
The relay checks the publication and commit counts. The witness checks the
durable result.
