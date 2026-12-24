#ifndef FEATHEROS_USER_HTTP_DOWNLOAD_H
#define FEATHEROS_USER_HTTP_DOWNLOAD_H

#include "user/tls/tls_client.h"

#include <stddef.h>

// What fetch and speedtest share: an HTTP GET that follows redirects.
namespace FeatherOS::User::Http
{

// Where a successful response's body goes. Begin and Write print their own errors and return
// false to fail the download.
class DownloadSink
{
public:
    // The status is 2xx and the body follows.
    virtual bool Begin() = 0;
    virtual bool Write(const char* data, size_t length) = 0;
    // Called before each wait for data: the most milliseconds it may take before the next call,
    // -1 for no limit of the sink's own, or 0 to stop the download.
    virtual int Wait()
    {
        return -1;
    }

protected:
    ~DownloadSink() = default;
};

enum class DownloadResult
{
    Done,
    // Wait returned 0.
    Stopped,
    Failed,
};

// Gets argument, an http or https URL whose scheme defaults to http, over family (AF_UNSPEC for
// any). Errors go to standard error after "program: ".
DownloadResult Download(const char* program, const char* argument, int family, DownloadSink* sink,
                        const Tls::Settings& tls = {});

} // namespace FeatherOS::User::Http

#endif
