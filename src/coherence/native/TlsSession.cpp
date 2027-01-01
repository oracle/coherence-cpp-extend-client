/*
 * Copyright (c) 2026, Oracle and/or its affiliates.
 *
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
#include "coherence/lang.ns"
#include "coherence/io/IOException.hpp"
#include "private/coherence/native/TlsSession.hpp"
#include "private/coherence/net/SocketTimeoutException.hpp"
#include "private/coherence/util/logging/Logger.hpp"

#ifdef COH_OPENSSL
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>

#if OPENSSL_VERSION_NUMBER < 0x30500000L
#error "C++ Extend TLS requires OpenSSL 3.5 or newer"
#endif

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <exception>
#include <fstream>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#endif

COH_OPEN_NAMESPACE2(coherence,native)

using coherence::io::IOException;
using coherence::net::SocketTimeoutException;
using coherence::run::xml::XmlElement;

#ifdef COH_OPENSSL
namespace
    {
    void check(bool ok, const char* operation)
        {
        if (!ok)
            {
            const char* reason = ERR_reason_error_string(ERR_peek_last_error());
            COH_THROW_STREAM(IOException, "TLS " << operation << " failed"
                    << (reason ? ": " : "") << (reason ? reason : ""));
            }
        }

    void validate(XmlElement::View xml, std::set<std::string> allowed)
        {
        for (auto iter = xml->getElementList()->iterator(); iter->hasNext(); )
            {
            auto name = cast<XmlElement::View>(iter->next())->getName();
            if (!allowed.erase(name->getCString()))
                {
                COH_THROW_STREAM(IllegalArgumentException,
                        "Unknown or duplicate TLS element " << name);
                }
            }
        }

    String::View required(XmlElement::View xml, const char* name)
        {
        auto value = xml->getSafeElement(name)->getString();
        if (value->isEmpty())
            {
            COH_THROW_STREAM(IllegalArgumentException, "Missing TLS " << name);
            }
        return value;
        }

    // Connect OpenSSL to the SDK's native socket without handing ownership
    // of its descriptor to the library. This also retains MSG_NOSIGNAL on
    // Linux and the full-width SOCKET handle on Windows.
    class OpenSslSession final : public TlsSession
        {
        public:
            OpenSslSession(NativeSocket& socket, XmlElement::View xml, int64_t timeout)
                : m_socket(socket)
                {
                int64_t remaining = Thread::remainingTimeoutMillis();
                int64_t end = System::safeTimeMillis() +
                        std::min<int64_t>(timeout ? timeout : 30000, remaining);
                validate(xml, {"server-name", "trust-manager", "identity-manager", "require-hybrid"});
                auto name = required(xml, "server-name");
                auto trust = xml->getSafeElement("trust-manager");
                validate(trust, {"cert"});
                auto ca = required(trust, "cert");
                auto policy = xml->getSafeElement("require-hybrid")->getString("false");
                bool hybrid = policy->equals("true");
                if (!hybrid && !policy->equals("false"))
                    {
                    COH_THROW(IllegalArgumentException::create("Invalid TLS require-hybrid"));
                    }

                ERR_clear_error();
                std::unique_ptr<SSL_CTX, decltype(&SSL_CTX_free)> ctx(
                        SSL_CTX_new(TLS_client_method()), SSL_CTX_free);
                check(ctx != nullptr, "context creation");
                SSL_CTX_set_verify(ctx.get(), SSL_VERIFY_PEER, nullptr);
                check(SSL_CTX_set_min_proto_version(ctx.get(), hybrid ? TLS1_3_VERSION : TLS1_2_VERSION) == 1,
                        "minimum version");
                if (hybrid)
                    {
                    check(SSL_CTX_set1_groups_list(ctx.get(), "X25519MLKEM768") == 1,
                            "X25519MLKEM768 configuration");
                    }
                check(SSL_CTX_load_verify_locations(ctx.get(), ca->getCString(), nullptr) == 1,
                        "trust bundle");
                auto identity = xml->getElement("identity-manager");
                if (identity != NULL)
                    {
                    validate(identity, {"key", "cert", "password-file"});
                    auto key = required(identity, "key");
                    auto cert = required(identity, "cert");
                    // Never prompt on a service thread or store a password in XML.
                    std::ifstream password;
                    if (identity->getElement("password-file") != NULL)
                        {
                        password.open(required(identity, "password-file")->getCString());
                        check(password.is_open(), "client password file");
                        }
                    SSL_CTX_set_default_passwd_cb(ctx.get(), readPassword);
                    SSL_CTX_set_default_passwd_cb_userdata(ctx.get(), &password);
                    check(SSL_CTX_use_certificate_chain_file(ctx.get(), cert->getCString()) == 1,
                            "client certificate");
                    check(SSL_CTX_use_PrivateKey_file(ctx.get(), key->getCString(), SSL_FILETYPE_PEM) == 1
                            && SSL_CTX_check_private_key(ctx.get()) == 1, "client private key");
                    SSL_CTX_set_default_passwd_cb_userdata(ctx.get(), nullptr);
                    }

                m_ssl.reset(SSL_new(ctx.get()));
                SSL* ssl = m_ssl.get();
                check(ssl != nullptr, "session creation");
                const char* host = name->getCString();
                if (*host == '.' || std::strchr(host, '*') != nullptr)
                    {
                    COH_THROW(IllegalArgumentException::create("Expected a concrete TLS server name"));
                    }
                SSL_set_hostflags(ssl, X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS |
                        X509_CHECK_FLAG_NEVER_CHECK_SUBJECT);
                if (X509_VERIFY_PARAM_set1_ip_asc(SSL_get0_param(ssl), host) != 1)
                    {
                    ERR_clear_error();
                    check(SSL_set1_host(ssl, host) == 1 && SSL_set_tlsext_host_name(ssl, host) == 1,
                            "server name");
                    }

                // OpenSSL has a process-wide, finite set of BIO type IDs.
                static const int type = BIO_get_new_index();
                check(type >= 0, "BIO type allocation");
                m_method.reset(BIO_meth_new(BIO_TYPE_SOURCE_SINK | type, "Extend TCP"));
                check(m_method && BIO_meth_set_read(m_method.get(), receive) == 1
                        && BIO_meth_set_write(m_method.get(), send) == 1
                        && BIO_meth_set_ctrl(m_method.get(), control) == 1, "socket adapter");
                BIO* bio = BIO_new(m_method.get());
                check(bio != nullptr, "socket binding");
                BIO_set_data(bio, this);
                BIO_set_init(bio, 1);
                SSL_set_bio(ssl, bio, bio);
                socket.setNonBlocking();

                for (;;)
                    {
                    remaining = end - System::safeTimeMillis();
                    if (remaining <= 0 || Thread::interrupted())
                        {
                        COH_THROW(SocketTimeoutException::create("TLS handshake timeout or interrupt"));
                        }
                    ERR_clear_error();
                    int rc = SSL_connect(ssl);
                    if (rc == 1)
                        {
                        break;
                        }
                    int error = SSL_get_error(ssl, rc);
                    retry(error, "handshake");
                    socket.waitReady(error == SSL_ERROR_WANT_READ,
                            std::min<int64_t>(remaining, System::getInterruptResolution()));
                    }

                const char* group = SSL_get0_group_name(ssl);
                check(!hybrid || (group && std::strcmp(group, "X25519MLKEM768") == 0),
                        "required hybrid key exchange");
                COH_LOG("Extend TLS verified " << SSL_get_version(ssl)
                        << " group=" << (group ? group : "none")
                        << " using " << OpenSSL_version(OPENSSL_VERSION), 3);
                }

            size32_t read(octet_t* ab, size32_t cb, int64_t millis) override
                {
                return transfer(ab, nullptr, cb, millis);
                }

            size32_t write(const octet_t* ab, size32_t cb, int64_t millis) override
                {
                return transfer(nullptr, ab, cb, millis);
                }

            size32_t available() override
                {
                std::lock_guard<std::mutex> guard(m_lock);
                return static_cast<size32_t>(SSL_pending(m_ssl.get()));
                }

            void shutdown() override
                {
                std::lock_guard<std::mutex> guard(m_lock);
                if (!m_closed && !m_writePending)
                    {
                    // Best effort close_notify. The socket is nonblocking and
                    // closing must never wait for the peer's response.
                    ERR_clear_error();
                    SSL_shutdown(m_ssl.get());
                    }
                m_closed = true;
                m_ready.notify_all();
                }

        private:
            // A single SSL object is shared by the reader and writer. Never
            // hold its lock while waiting for network readiness. Socket owns
            // the overall deadline and repeats short waits after interrupts.
            size32_t transfer(octet_t* in, const octet_t* out, size32_t cb, int64_t millis)
                {
                std::unique_lock<std::mutex> guard(m_lock);
                // After WANT_WRITE, OpenSSL requires the same write to be
                // retried before any other call that could trigger I/O.
                if (in && m_writePending)
                    {
                    m_ready.wait_for(guard, std::chrono::milliseconds(millis),
                            [this] { return !m_writePending || m_closed; });
                    return m_closed ? NativeSocket::npos : 0;
                    }
                if (m_closed)
                    {
                    return NativeSocket::npos;
                    }
                size_t count = 0;
                ERR_clear_error();
                int rc = in ? SSL_read_ex(m_ssl.get(), in, cb, &count)
                            : SSL_write_ex(m_ssl.get(), out, cb, &count);
                int error = rc == 1 ? SSL_ERROR_NONE : SSL_get_error(m_ssl.get(), rc);
                if (out)
                    {
                    bool wasPending = m_writePending;
                    m_writePending = error == SSL_ERROR_WANT_WRITE;
                    if (wasPending && !m_writePending)
                        {
                        m_ready.notify_all();
                        }
                    }
                if (rc == 1)
                    {
                    return static_cast<size32_t>(count);
                    }
                m_closed = error != SSL_ERROR_WANT_READ && error != SSL_ERROR_WANT_WRITE;
                if (error == SSL_ERROR_ZERO_RETURN)
                    {
                    return NativeSocket::npos;
                    }
                retry(error, in ? "read" : "write");
                guard.unlock();
                m_socket.waitReady(error == SSL_ERROR_WANT_READ, millis);
                return 0;
                }

            void retry(int error, const char* operation)
                {
                if (m_exception)
                    {
                    std::rethrow_exception(m_exception);
                    }
                long status = SSL_get_verify_result(m_ssl.get());
                if (status != X509_V_OK)
                    {
                    COH_THROW_STREAM(IOException, "TLS server verification failed: "
                            << X509_verify_cert_error_string(status));
                    }
                check(error == SSL_ERROR_WANT_READ || error == SSL_ERROR_WANT_WRITE, operation);
                }

            static int readPassword(char* buffer, int length, int, void* data) noexcept
                {
                auto stream = static_cast<std::ifstream*>(data);
                if (stream == nullptr || !stream->getline(buffer, length))
                    {
                    return 0;
                    }
                return static_cast<int>(std::strlen(buffer));
                }

            static long control(BIO*, int command, long, void*)
                {
                return command == BIO_CTRL_FLUSH ? 1 : 0;
                }

            static int receive(BIO* bio, char* dst, int cb)
                {
                return io(bio, dst, nullptr, cb);
                }

            static int send(BIO* bio, const char* src, int cb)
                {
                return io(bio, nullptr, src, cb);
                }

            static int io(BIO* bio, char* dst, const char* src, int cb) noexcept
                {
                auto self = static_cast<OpenSslSession*>(BIO_get_data(bio));
                BIO_clear_retry_flags(bio);
                try
                    {
                    size32_t n = dst
                            ? self->m_socket.read(reinterpret_cast<octet_t*>(dst), cb, 0)
                            : self->m_socket.write(reinterpret_cast<const octet_t*>(src), cb, 0);
                    if (n == NativeSocket::npos)
                        {
                        return 0;
                        }
                    if (n > 0)
                        {
                        return static_cast<int>(n);
                        }
                    if (dst)
                        {
                        BIO_set_retry_read(bio);
                        }
                    else
                        {
                        BIO_set_retry_write(bio);
                        }
                    }
                catch (...)
                    {
                    // Do not unwind through OpenSSL's C stack.
                    self->m_exception = std::current_exception();
                    }
                return -1;
                }

            NativeSocket& m_socket;
            std::mutex m_lock;
            std::condition_variable m_ready;
            bool m_closed = false;
            bool m_writePending = false;
            std::exception_ptr m_exception;
            std::unique_ptr<BIO_METHOD, decltype(&BIO_meth_free)> m_method{nullptr, BIO_meth_free};
            std::unique_ptr<SSL, decltype(&SSL_free)> m_ssl{nullptr, SSL_free};
        };
    }

TlsSession* TlsSession::connect(NativeSocket& socket, XmlElement::View xml, int64_t millis)
    {
    return new OpenSslSession(socket, xml, millis);
    }
#else
TlsSession* TlsSession::connect(NativeSocket&, XmlElement::View, int64_t)
    {
    COH_THROW(IllegalStateException::create("TLS requires a client built with OpenSSL"));
    }
#endif

COH_CLOSE_NAMESPACE2
