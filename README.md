<!--

  Copyright (c) 2000, 2025, Oracle and/or its affiliates.

  Licensed under the Universal Permissive License v 1.0 as shown at
  https://oss.oracle.com/licenses/upl.

-->
-----
<img src=https://oracle.github.io/coherence/assets/images/logo-red.png><img>

[![CI Build](https://github.com/oracle/coherence-cpp-extend-client/workflows/CI%20Build/badge.svg?branch=main)](https://github.com/oracle/coherence-cpp-extend-client/actions?query=workflow%3A%22CI+Build%22+branch%3Amain)
[![License](http://img.shields.io/badge/license-UPL%201.0-blue.svg)](https://oss.oracle.com/licenses/upl/)

# Oracle Coherence for C++ Community Edition

## Contents
1. [Introduction to Coherence](#intro)
1. [How to Get Coherence Community Edition](#acquire)
1. [Introduction to Coherence for C++](#intro-cpp)
1. [Client and server compatibility](#client-and-server-compatibility)
1. [Client maintenance policy](#client-maintenance-policy)
1. [Building](#build)
1. [CLI Hello Coherence Example](#cli-hello)
1. [Programmatic Hello Coherence Example](#prog-hello)
1. [Testing](#testing)
1. [Documentation](https://docs.oracle.com/en/middleware/fusion-middleware/coherence/14.1.2/index.html)
1. [Contributing](CONTRIBUTING.md)

# <a name="intro"></a>Introduction to Coherence

[Coherence](http://coherence.community/) is a scalable, fault-tolerant, cloud-ready,
distributed platform for building grid-based applications and reliably storing data.
The product is used at scale, for both compute and raw storage, in a vast array of
industries such as critical financial trading systems, high performance telecommunication
products and eCommerce applications.

Typically these deployments do not tolerate any downtime and Coherence is chosen due to its
novel features in death detection, application data evolvability, and the robust,
battle-hardened core of the product that enables it to be seamlessly deployed and
adapted within any ecosystem.

At a high level, Coherence provides an implementation of the familiar `Map`
interface but rather than storing the associated data in the local process it is partitioned
(or sharded) across a number of designated remote nodes. This partitioning enables
applications to not only distribute (and therefore scale) their storage across multiple
processes, machines, racks, and data centers but also to perform grid-based processing
to truly harness the CPU resources of the machines.

The Coherence interface `NamedCache` (an extension of `Map`) provides methods
to query, aggregate (map/reduce style) and compute (send functions to storage nodes
for locally executed mutations) the data set. These capabilities, in addition to
numerous other features, enable Coherence to be used as a framework for writing robust,
distributed applications.

# <a name="acquire"></a>How to Get Coherence Community Edition

For more details on how to obtain and use Coherence, please see the Coherence CE [README](https://github.com/oracle/coherence/README.md).

# <a name="intro_cpp"></a>Introduction to Coherence for C++

Coherence for C++ allows C++ applications to access Coherence clustered services, including data,
data events, and data processing from outside the Coherence cluster. Typical uses of Coherence
for C++ include desktop and web applications that require access to Coherence caches.

Coherence for C++ consists of a native C++ library that connects to a Coherence\*Extend clustered
service instance running within the Coherence cluster using a high performance TCP/IP-based
communication layer. This library sends all client requests to the Coherence\*Extend clustered
service which, in turn, responds to client requests by delegating to an actual Coherence
clustered service (for example, a partitioned or replicated cache service).

A NamedCache instance is retrieved by using the `CacheFactory::getCache(...)` API call.
After it is obtained, a client accesses the `NamedCache` in the same way as it would if it
were part of the Coherence cluster. The fact that `NamedCache` operations are being sent to a
remote cluster node (over TCP/IP) is completely transparent to the client application.

> **_NOTE:_** The C++ client follows the interface and concepts of the Java client, and
> users familiar with Coherence for Java should find migrating to Coherence for C++ straightforward.

See [Developing Remote Clients for Oracle Coherence](https://docs.oracle.com/en/middleware/standalone/coherence/14.1.1.0/develop-remote-clients/creating-c-extend-clients.html)
for further details.

# Client and server compatibility

**Use the latest released C++ client** for each supported Coherence CE server
line. The client and server version numbers can differ. For example, an
application connecting to a 14.1.2 server can upgrade its C++ client without
upgrading the cluster or building the client from the `v14.1.2.0` branch.

Before upgrading, check the [native platform requirements](#native-platform-support),
including C++17 and the supported compiler versions. Keep Portable Object Format
(POF) type IDs and field indexes compatible on both sides. When the client and
proxy versions differ, use features supported by both.

## Key-set listeners

An `InKeySetFilter` listener registers for the specified keys. Registration and
removal preserve the caller's key set and subscriptions needed by other
listeners. Priming listeners receive initial values on each registration.

The Extend proxy may omit old values from subsequent updates for a key shared
by priming and ordinary listeners. Avoid mixing these registrations when old
values are required; upgrading the C++ client alone does not resolve this
server-side limitation.

## Server versions tested in CI

The [compatibility tests](.github/workflows/native-platforms.yml) and
[TLS tests](.github/workflows/extend-tls.yml) exercise the client under
development against the same six server lines.

| Coherence CE server line | Version tested |
| --- | --- |
| `14.1.1.0.x`, `14.1.2.0.x`, `15.1.1.0.x`, `26.1.0.0.x` | Latest published patch of each line |
| `26.10` | Latest `26.10.x` patch, or `26.10` if no patch is available |
| `27.01-SNAPSHOT` | Development build for early compatibility testing only |

CI [selects the released versions](tests/scripts/coherence-releases.py) from
Maven Central at run time. Each run covers one patch per released line.
If you deploy an earlier patch, test your application against that exact version.

## Cache readiness

`NamedCache::isReady()` queries whether the backing cache service can service
requests. Unlike `isActive()`, it returns false for an active distributed cache
with no storage members. Near caches, continuous query caches, and cache wrappers
forward the check to their backing cache. Released caches return false.

Readiness requires NamedCache protocol 11 or later. The tested `14.1.2.0.x`,
`15.1.1.0.x`, `26.1.0.0.x`, `26.10`, and `27.01-SNAPSHOT` server lines support it.
The `14.1.1.0.x` line negotiates protocol 10 and throws
`UnsupportedOperationException` for this operation; ordinary cache operations
remain supported. Readiness is a point-in-time observation, so applications must
still handle operation failures.

## Asynchronous Extend Topics

The development SDK supports named, durable subscriber groups and ordered,
single-channel publishers through
[`coherence::net::topic::TopicService`](include/public/coherence/net/topic/TopicService.hpp).
Publishing, receiving, explicit commits, ownership queries and heartbeats
return operation handles with timed waits and optional callbacks.
[Timed receives and automatic heartbeats](examples/topics/README.md#timed-receives-and-automatic-heartbeats)
let applications wait for data with a deadline and renew ownership during long processing.
[Batch publishing and receiving](examples/topics/README.md#bounded-batches)
support up to 256 items in one request. Publish results retain the outcome
for each input, including partial acceptance when a page fills.

The tested `15.1.1.0.x`, `26.1.0.0.x`, `26.10` and `27.01-SNAPSHOT` proxies
support this profile. The tested 14.x proxies explicitly reject Topics
negotiation with `UnsupportedOperationException`. Cache connections remain
independent. Configure a POF proxy and a paged topic, then follow the
[installed SDK example](examples/topics/README.md) for connection settings,
group setup, cancellation and handling uncertain writes.

## Client maintenance policy

We develop new features on `main` and reserve the `v14.1.1.0` and `v14.1.2.0`
client branches for exceptional fixes.

| Change | Policy for older client branches |
| --- | --- |
| New features, including [TLS and mutual TLS](#tls-for-extend) | No backports |
| Security fixes | Backport as required by existing support commitments |
| Critical correctness fixes | Evaluate case by case, especially when platform or compiler constraints prevent an upgrade |
| Routine dependency and toolchain updates | Keep on `main` unless required for a security fix |

Follow the [security reporting instructions](SECURITY.md) to report a
suspected vulnerability.

# <a name="build"></a>Building

## Native platform support

The native client and applications using its SDK require C++17 or later.

| Platform | Runtime targets | SDK toolchains |
| --- | --- | --- |
| Linux | Oracle Linux and RHEL 8.10, 9, and 10 on x86-64 and AArch64, with current OS updates | GCC Toolset 15 on 8.10, system GCC 11 on 9, and system GCC 14 on 10 |
| Windows | Windows 11 x64 on serviced releases, and Windows Server 2022 and 2025 x64 | Visual Studio 2022 17.14 (MSVC v143) and a serviced Visual Studio 2026 release (MSVC v145) |
| macOS | Sequoia 15, Tahoe 26, and Golden Gate 27 on Apple silicon, with current OS updates | Xcode 27 with Apple Clang, building on macOS Tahoe 26.6 or later |

The Windows x86 build remains available for existing 32-bit consumers pending
retirement. Solaris, 32-bit Linux, Intel macOS, and macOS 14 and earlier are
outside the new release matrix. GCC 4.8, stock GCC 8, Visual Studio 2019 and
earlier, and Xcode 15 and 16 are retired as SDK toolchains.

For releases, build each Linux architecture on Oracle Linux 8.10 with
`gcc-toolset-15` enabled. Verify that the same binary loads and an SDK consumer
runs with the stock `glibc` and `libstdc++` on each supported OS line. On Windows,
build release binaries with MSVC v143 and build SDK consumers with both MSVC
toolsets. On macOS, use Xcode 27 and the build's macOS 15.0 deployment target,
then run the release binary on macOS 15, 26, and 27.

Pull request CI runs the full Ant/CxxTest functional suite and a native Extend
cache put, get, and remove against each resolved Coherence CE release on Oracle
Linux 8, 9, and 10, Windows Server 2022 and 2025, and macOS 15, 26, and 27.
Linux covers x86-64 and AArch64, including Red Hat UBI 8, 9, and 10 userspace
with the Oracle Linux 8 client and test binaries. The Ubuntu compatibility
workflow also checks the official Coherence CE container images. Native Windows
11 x64 and full RHEL hosts require separate runtime qualification.

## Prerequisites

1. A platform and C++17 compiler from the [native platform matrix](#native-platform-support).
1. Java 21 JDK
1. Apache Ant 1.10.18 or later in the 1.10 series
1. [Ant-Contrib](https://central.sonatype.com/artifact/ant-contrib/ant-contrib/1.0b3) version 1.0b3
1. Ant-Contrib [cpptasks](https://central.sonatype.com/artifact/ant-contrib/cpptasks/1.0b5) version 1.0b5

## Building the shared library

The Coherence for C++ build system is based on Ant. To build Coherence for C++:

1. Clone this repository
1. Download Apache Ant and install it at `tools/internal/common/ant`
1. Download ant-contrib-1.0b3.jar and install it at `tools/internal/common/ant-contrib/lib`
1. Download cpptasks-1.0b5.jar and install it at `tools/internal/common/ant-contrib/lib`
1. Set `JAVA_HOME` to your Java 21 JDK
1. `cd bin`
1. On unix flavor platforms source `cfglocal.sh` from a bash shell (e.g. `. cfglocal.sh`).  On windows open a Visual Studio native tools command prompt and run `cfgwindows.cmd`
1. `cd ../prj/coherence`
1. `ant -Dbuild.type=release clean build dist` - can take from 20 minutes to over an hour depending on platform type and CPU speed

The resulting files:

* `dist/14.1.2.0.0b0/include` - the public header files
* `dist/14.1.2.0.0b0/lib` - the Coherence for C++ shared library

## TLS for Extend

Build the shared library with OpenSSL 3.5 or newer. From the repository root,
after setting up the native build environment, run

```sh
ant -f prj/coherence/build.xml -Dopenssl.dir=/opt/openssl -Dbuild.type=release clean build
```

Supply the installation prefix containing `include/openssl` and `lib`.
Set `-Dopenssl.lib.dir` for a different library directory such as `lib64`.
Make the corresponding shared libraries available to the operating system
loader at runtime. On Windows put the OpenSSL DLL directory on `PATH`.
The SDK distribution does not bundle OpenSSL. Use a clean build when
changing the provider or switching between build modes.

Configure the proxy inside the remote scheme's `initiator-config`. For
one-way TLS over a direct connection, use a configuration like this one.

```xml
<tcp-initiator>
  <socket-provider>
    <ssl>
      <server-name>proxy.example.com</server-name>
      <trust-manager>
        <cert>/etc/coherence/proxy-ca.pem</cert>
      </trust-manager>
      <require-hybrid>true</require-hybrid>
    </ssl>
  </socket-provider>
  <remote-addresses>
    <socket-address>
      <address>proxy.example.com</address>
      <port>20000</port>
    </socket-address>
  </remote-addresses>
</tcp-initiator>
```

For mTLS, add the following element inside `ssl`. Use a PEM chain with the
client certificate first and its matching PEM private key. The optional
password file supplies the first line to OpenSSL for an encrypted key.
Restrict access to both files to the client process. Credentials are read
on each connection, including reconnects.

```xml
<identity-manager>
  <cert>/etc/coherence/client-chain.pem</cert>
  <key>/etc/coherence/client-key.pem</key>
  <password-file>/run/secrets/client-key-password</password-file>
</identity-manager>
```

For discovery, replace `remote-addresses` with `name-service-addresses` and
use the cluster host and port. Set `cluster-name` and `proxy-service-name`
on the remote scheme. NameService discovery uses a separate plaintext
connection. Use direct endpoints if discovery must be confidential.
The client verifies the proxy's chain against the specified CA bundle and
checks its certificate SAN against the configured DNS name or IP address.
Every discovered or redirected proxy must match that same identity.
A DNS name is also used for SNI.

With `require-hybrid` set to `true`, the connection requires TLS 1.3 and
`X25519MLKEM768`. Omitting this setting allows OpenSSL's configured groups
and TLS 1.2 or newer. A TLS configuration never falls back to plaintext.
Omitting `socket-provider` retains plaintext TCP. Builds without
`openssl.dir` reject TLS configuration.

The [TLS workflow](.github/workflows/extend-tls.yml) runs the same six CE
versions on every hosted native platform above and on Ubuntu 24.04 x64.
Each combination tests one-way TLS and mTLS, direct and NameService-discovered
proxies, cache put/get/remove, reconnects, TLS 1.2 compatibility and rejection
of invalid credentials and peers. All platforms use the same resolved JARs.

All six lines require X25519MLKEM768 for the TLS 1.3 tests. CE 14.1.1 calls
`Subject.getSubject`, so it uses Temurin 21 EA with the 21.0.14 hybrid TLS
backport. The other five lines use Oracle JDK 25. A separate OpenSSL peer
requires ML-DSA-44, ML-DSA-65 and ML-DSA-87 client signatures. Java mTLS uses RSA
certificates. Check the deployed peer's signature support separately from
its key exchange support.

## Distributed tracing for Extend

Tracing is optional and defaults to no-op. The core SDK does not depend on
OpenTelemetry. The separate [OpenTelemetry adapter](adapters/opentelemetry/README.md)
uses your application's provider, sampling policy and exporters; install it
before using caches and run cache operations within application spans.

The client negotiates NamedCache protocol 12 and CacheService protocol 2.
Tracing can cross the Java proxy into storage members on CE 15.1.1.0.x,
26.1.0.0.x, 26.10.x and 27.01-SNAPSHOT when Java tracing is configured.
CE 14.1.1.0.x and 14.1.2.0.x retain ordinary cache compatibility without trace
propagation. See the [Java tracing configuration guide](https://docs.oracle.com/en/middleware/standalone/coherence/26.1.0/develop-applications/debugging-coherence.html).

Request, post, receive and asynchronous listener spans preserve caller/event
context across worker threads and restore prior scopes. W3C trace context is
propagated over direct or discovered endpoints, including TLS/mTLS; cache keys,
values and baggage are not added to traces. Timeouts are local observations and
do not establish cancellation of remote mutations. See the adapter guide for
build instructions, lifecycle requirements and the six-version CI assertions.

# <a name="cli-hello"></a>CLI Hello Coherence Example

The following example illustrates starting a **storage enabled** Coherence Server,
followed by a Coherence for C++ console application. Using the console, data is
inserted and retrieved. The console is then terminated and restarted and data is once again
retrieved to illustrate the permanence of the data.

## Prerequisites

1. The Coherence for C++ shared library see [Building](#build)
1. [Coherence Community Edition](https://github.com/oracle/coherence) coherence.jar

## Build Sanka

Sanka is a command line tool which can be used to run the `main` method on Coherence C++ classes

1. Set `JAVA_HOME` to your Java 21 JDK
1. `cd bin`
1. On unix flavor platforms source `cfglocal.sh` from a bash shell (e.g. `. cfglocal.sh`).  On windows open a Visual Studio native tools command prompt and run `cfgwindows.cmd`
1. `cd ../prj/sanka`
1. `ant -Dbuild.type=release` build dist

## Start a Coherence server

Unix shell:

```shell script
$JAVA_HOME/bin/java -Dcoherence.pof.enabled=true -Dcoherence.log.level=6 -jar coherence.jar
```

Windows command prompt:

```shell script
"%JAVA_HOME%/bin/java" -Dcoherence.pof.enabled=true -Dcoherence.log.level=6 -jar coherence.jar
```

## Run the `coherence::net::CacheFactory::main()` (console) using sanka

Unix shell:

```shell script
cd dist/14.1.2.0.0b0/bin
./sanka -l ../lib/libcoherence.so coherence::net::CacheFactory
````

Windows command prompt:

```shell script
.\sanka -l ..\lib\coherence.dll coherence::net::CacheFactory
```

Console:

```shell script
Map (?): cache welcomes

Map (welcomes): get english
NULL

Map (welcomes): put english Hello
NULL

Map (welcomes): put spanish Hola
NULL

Map (welcomes): put french Bonjour
NULL

Map (welcomes): get english
Hello

Map (welcomes): list
french = Bonjour
english = Hello
spanish = Hola

Map (welcomes): bye
```

Start the console again

Unix shell:

```shell script
./sanka -l ../lib/libcoherence.so coherence::net::CacheFactory
```

Windows command prompt:

```shell script
.\sanka -l ..\lib\coherence.dll coherence::net::CacheFactory
```

Console:

```shell script
Map (?): cache welcomes

Map (welcomes): list
french = Bonjour
english = Hello
spanish = Hola
```

# <a name="prog-hello"></a>Programmatic Hello Coherence Example

The following example illustrates starting a **storage enabled** Coherence server,
followed by running the `HelloCoherence` application. The `HelloCoherence` application
inserts and retrieves data from the Coherence server.

## Prerequisites

1. The Coherence for C++ shared library see [Building](#build)
1. [Coherence Community Edition](https://github.com/oracle/coherence) coherence.jar

## Build `HelloCoherence`

Copy and paste the following source to a file named `HelloCoherence.cpp`:

```c++
#include "coherence/lang.ns"

#include "coherence/net/CacheFactory.hpp"
#include "coherence/net/NamedCache.hpp"
#include "coherence/util/Iterator.hpp"

#include <iostream>

using namespace coherence::lang;

using coherence::net::CacheFactory;
using coherence::net::NamedCache;
using coherence::util::Iterator;

int main()
    {
    try
        {
        // access/create the "welcomes" cache in the Coherence cluster
        NamedCache::Handle hCache = CacheFactory::getCache("welcomes");
        std::cout << "Accessing cache \"" << hCache->getCacheName()
                  << "\" containing " << hCache->size() << " entries"
                  << std::endl;

        hCache->put(String::create("english"), String::create("Hello"));
        hCache->put(String::create("spanish"), String::create("Hola"));
        hCache->put(String::create("french"), String::create("Bonjour"));

        // list
        for (Iterator::Handle hIterator = hCache->entrySet()->iterator();
             hIterator->hasNext(); )
            {
            std::cout << hIterator->next() << std::endl;
            }

        // disconnect from the Coherence cluster
        CacheFactory::shutdown();
        }
    catch (const std::exception& e)
        {
        std::cerr << "error: " << e.what() << std::endl;
        return 1;
        }
    return 0;
    }
```

Compile `HelloCoherence.cpp` using the Coherence for C++ header files and shared library:

Using GCC on Linux or Apple Clang on macOS:

```shell script
g++ -std=c++17 -Idist/14.1.2.0.0b0/include HelloCoherence.cpp -Ldist/14.1.2.0.0b0/lib -lcoherence -o HelloCoherence
```

From a Visual Studio native tools command prompt on Windows:

```shell script
cl /std:c++17 /Zc:__cplusplus /EHsc /Idist\14.1.2.0.0b0\include HelloCoherence.cpp dist\14.1.2.0.0b0\lib\coherence.lib /Fe:HelloCoherence.exe
```

## Start a Coherence server

Unix shell:

```shell script
$JAVA_HOME/bin/java -Dcoherence.pof.enabled=true -Dcoherence.log.level=6 -jar coherence.jar
```

Windows command prompt:

```shell script
"%JAVA_HOME%/bin/java" -coherence.pof.enabled=true -Dcoherence.log.level=6 -jar coherence.jar
```

## Run `HelloCoherence`

Unix shell:

```shell script
export LD_LIBRARY_PATH=${LD_LIBRARY_PATH}:dist/14.1.2.0.0b0/lib
./HelloCoherence
```

Windows command prompt:

```shell script
set PATH=%DEV_ROOT%\dist\14.1.2.0.0b0\lib;%PATH%
HelloCoherence
```

# <a name="testing"></a>Testing

Coherence for C++ has unit and functional tests to validate builds and code changes.

## Prerequisites

1. The Coherence for C++ shared library see [Building](#build)
1. [Python 3](https://www.python.org/) on `PATH`. Use `-Dcxxtest.python=/path/to/python` to select a different executable.
1. Extract [CxxTest 4.4](https://github.com/CxxTest/cxxtest/tree/4.4) to `tools/internal/common/cxxtest` so the generator is at `cxxtest/bin/cxxtestgen`.

The functional test build uses Apache Ivy to retrieve Coherence CE `27.01-SNAPSHOT` from Sonatype's Maven Central snapshot repository.

## Building and running the tests

1. Set `JAVA_HOME` to your Java 21 JDK
1. `cd bin`
1. On unix flavor platforms source `cfglocal.sh` from a bash shell (e.g. `. cfglocal.sh`).  On windows open a Visual Studio native tools command prompt and run `cfgwindows.cmd`

```shell script
cd ../prj/tests/unit (or cd ../prj/tests/functional)
ant -Dbuild.type=release -Dextra=-Wno-error build test
```

# Contributing

Interested in contributing?  See our contribution [guidelines](CONTRIBUTING.md) for details.

# Security

Please consult the [security guide](./SECURITY.md) for our responsible security vulnerability disclosure process
