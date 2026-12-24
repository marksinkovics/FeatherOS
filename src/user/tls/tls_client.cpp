#include "user/tls/tls_client.h"

#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/error.h>
#include <mbedtls/net_sockets.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include <psa/crypto.h>

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

// The configuration names these two; they live here so that the static library links them.
extern "C"
{

    int mbedtls_hardware_poll(void*, unsigned char* output, size_t length, size_t* produced)
    {
        *produced = 0;
        while (*produced < length)
        {
            const ssize_t got = getrandom(output + *produced, length - *produced, 0);
            if (got <= 0)
            {
                return -1;
            }
            *produced += static_cast<size_t>(got);
        }
        return 0;
    }

    int64_t mbedtls_ms_time(void)
    {
        timespec now = {};
        clock_gettime(CLOCK_MONOTONIC, &now);
        return static_cast<int64_t>(now.tv_sec) * 1000 + now.tv_nsec / 1000000;
    }

} // extern "C"

namespace FeatherOS::User::Tls
{

struct Session::Impl
{
    int descriptor = -1;
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config config;
    mbedtls_x509_crt roots;
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context random;
    char error[160] = "";
};

namespace
{

int SendCallback(void* context, const unsigned char* data, size_t length)
{
    const int descriptor = *static_cast<int*>(context);
    for (;;)
    {
        const ssize_t sent = send(descriptor, data, length, MSG_NOSIGNAL);
        if (sent >= 0)
        {
            return static_cast<int>(sent);
        }
        if (errno != EINTR)
        {
            return MBEDTLS_ERR_NET_SEND_FAILED;
        }
    }
}

int ReceiveCallback(void* context, unsigned char* data, size_t length)
{
    const int descriptor = *static_cast<int*>(context);
    for (;;)
    {
        const ssize_t received = recv(descriptor, data, length, 0);
        if (received >= 0)
        {
            return static_cast<int>(received);
        }
        if (errno == EAGAIN)
        {
            return MBEDTLS_ERR_SSL_TIMEOUT;
        }
        if (errno != EINTR)
        {
            return MBEDTLS_ERR_NET_RECV_FAILED;
        }
    }
}

// The whole bundle is read into memory: it is a PEM text of about 200 KB.
bool ReadFile(const char* path, char** text, size_t* length)
{
    const int descriptor = open(path, O_RDONLY);
    if (descriptor < 0)
    {
        return false;
    }
    size_t capacity = 1 << 18;
    size_t size = 0;
    char* buffer = static_cast<char*>(malloc(capacity));
    while (buffer != nullptr)
    {
        if (size + 1 >= capacity)
        {
            capacity *= 2;
            char* grown = static_cast<char*>(realloc(buffer, capacity));
            if (grown == nullptr)
            {
                free(buffer);
                buffer = nullptr;
                break;
            }
            buffer = grown;
        }
        const ssize_t got = read(descriptor, buffer + size, capacity - size - 1);
        if (got <= 0)
        {
            break;
        }
        size += static_cast<size_t>(got);
    }
    close(descriptor);
    if (buffer == nullptr)
    {
        return false;
    }
    buffer[size] = '\0';
    *text = buffer;
    *length = size + 1;
    return true;
}

void Fail(char* error, size_t size, const char* what, int code)
{
    char reason[100];
    mbedtls_strerror(code, reason, sizeof(reason));
    snprintf(error, size, "%s: %s (-0x%04x)", what, reason, static_cast<unsigned>(-code));
}

void Destroy(Session::Impl* impl)
{
    mbedtls_ssl_free(&impl->ssl);
    mbedtls_ssl_config_free(&impl->config);
    mbedtls_x509_crt_free(&impl->roots);
    mbedtls_ctr_drbg_free(&impl->random);
    mbedtls_entropy_free(&impl->entropy);
    delete impl;
}

} // namespace

Session* Session::Open(int descriptor, const char* host, const Settings& settings, char* error,
                       size_t error_size)
{
    if (!settings.insecure && !ClockIsPlausible(time(nullptr)))
    {
        snprintf(error, error_size, "the clock is not set (run ntp, or use -k)");
        return nullptr;
    }
    if (psa_crypto_init() != PSA_SUCCESS)
    {
        snprintf(error, error_size, "psa_crypto_init failed");
        return nullptr;
    }
    auto* impl = new Impl;
    impl->descriptor = descriptor;
    mbedtls_ssl_init(&impl->ssl);
    mbedtls_ssl_config_init(&impl->config);
    mbedtls_x509_crt_init(&impl->roots);
    mbedtls_entropy_init(&impl->entropy);
    mbedtls_ctr_drbg_init(&impl->random);

    int code =
        mbedtls_ctr_drbg_seed(&impl->random, mbedtls_entropy_func, &impl->entropy, nullptr, 0);
    if (code != 0)
    {
        Fail(error, error_size, "random generator", code);
        Destroy(impl);
        return nullptr;
    }
    code = mbedtls_ssl_config_defaults(&impl->config, MBEDTLS_SSL_IS_CLIENT,
                                       MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT);
    if (code != 0)
    {
        Fail(error, error_size, "configuration", code);
        Destroy(impl);
        return nullptr;
    }
    mbedtls_ssl_conf_rng(&impl->config, mbedtls_ctr_drbg_random, &impl->random);
    mbedtls_ssl_conf_min_tls_version(&impl->config, MBEDTLS_SSL_VERSION_TLS1_2);

    if (settings.insecure)
    {
        mbedtls_ssl_conf_authmode(&impl->config, MBEDTLS_SSL_VERIFY_NONE);
    }
    else
    {
        const char* path =
            settings.bundle_path != nullptr ? settings.bundle_path : DefaultBundlePath;
        char* text = nullptr;
        size_t length = 0;
        if (!ReadFile(path, &text, &length))
        {
            snprintf(error, error_size, "%s: %s", path, strerror(errno));
            Destroy(impl);
            return nullptr;
        }
        // A positive result counts the certificates that failed to parse, which a bundle with
        // unsupported roots may have; none parsing at all is the failure.
        code = mbedtls_x509_crt_parse(&impl->roots, reinterpret_cast<unsigned char*>(text), length);
        free(text);
        if (code < 0 || impl->roots.version == 0)
        {
            Fail(error, error_size, path, code < 0 ? code : MBEDTLS_ERR_X509_CERT_UNKNOWN_FORMAT);
            Destroy(impl);
            return nullptr;
        }
        mbedtls_ssl_conf_authmode(&impl->config, MBEDTLS_SSL_VERIFY_REQUIRED);
        mbedtls_ssl_conf_ca_chain(&impl->config, &impl->roots, nullptr);
    }

    code = mbedtls_ssl_setup(&impl->ssl, &impl->config);
    if (code == 0)
    {
        code = mbedtls_ssl_set_hostname(&impl->ssl, host);
    }
    if (code != 0)
    {
        Fail(error, error_size, "setup", code);
        Destroy(impl);
        return nullptr;
    }
    mbedtls_ssl_set_bio(&impl->ssl, &impl->descriptor, SendCallback, ReceiveCallback, nullptr);

    do
    {
        code = mbedtls_ssl_handshake(&impl->ssl);
    } while (code == MBEDTLS_ERR_SSL_WANT_READ || code == MBEDTLS_ERR_SSL_WANT_WRITE);
    if (code != 0)
    {
        if (code == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED)
        {
            char flags[200];
            mbedtls_x509_crt_verify_info(flags, sizeof(flags), "",
                                         mbedtls_ssl_get_verify_result(&impl->ssl));
            for (char* end = flags + strlen(flags);
                 end > flags && (end[-1] == '\n' || end[-1] == ' ');)
            {
                *--end = '\0';
            }
            snprintf(error, error_size, "certificate for %s refused: %s", host, flags);
        }
        else if (code == MBEDTLS_ERR_SSL_TIMEOUT)
        {
            snprintf(error, error_size, "handshake timed out");
        }
        else
        {
            Fail(error, error_size, "handshake", code);
        }
        Destroy(impl);
        return nullptr;
    }
    auto* session = new Session;
    session->m_impl = impl;
    return session;
}

void Session::Close()
{
    mbedtls_ssl_close_notify(&m_impl->ssl);
    Destroy(m_impl);
    delete this;
}

ssize_t Session::Read(char* data, size_t length)
{
    for (;;)
    {
        const int code =
            mbedtls_ssl_read(&m_impl->ssl, reinterpret_cast<unsigned char*>(data), length);
        if (code >= 0)
        {
            return code;
        }
        switch (code)
        {
        case MBEDTLS_ERR_SSL_WANT_READ:
        case MBEDTLS_ERR_SSL_WANT_WRITE:
        case MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET:
            continue;
        case MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY:
        case MBEDTLS_ERR_SSL_CONN_EOF:
            return 0;
        case MBEDTLS_ERR_SSL_TIMEOUT:
            snprintf(m_impl->error, sizeof(m_impl->error), "timed out");
            return -1;
        default:
            Fail(m_impl->error, sizeof(m_impl->error), "read", code);
            return -1;
        }
    }
}

bool Session::Write(const char* data, size_t length)
{
    while (length > 0)
    {
        const int code =
            mbedtls_ssl_write(&m_impl->ssl, reinterpret_cast<const unsigned char*>(data), length);
        if (code == MBEDTLS_ERR_SSL_WANT_READ || code == MBEDTLS_ERR_SSL_WANT_WRITE)
        {
            continue;
        }
        if (code < 0)
        {
            Fail(m_impl->error, sizeof(m_impl->error), "write", code);
            return false;
        }
        data += code;
        length -= static_cast<size_t>(code);
    }
    return true;
}

bool Session::HasPending() const
{
    return mbedtls_ssl_get_bytes_avail(&m_impl->ssl) > 0;
}

const char* Session::Error() const
{
    return m_impl->error;
}

} // namespace FeatherOS::User::Tls
