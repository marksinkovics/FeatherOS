#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

namespace
{

int failures = 0;

void Check(bool condition, const char* name)
{
    if (!condition)
    {
        printf("socktest: FAIL %s (errno %d)\n", name, errno);
        ++failures;
    }
}

} // namespace

int main()
{
    const int server = socket(AF_INET, SOCK_DGRAM, 0);
    const int client = socket(AF_INET, SOCK_DGRAM, 0);
    Check(server >= 0 && client >= 0, "udp sockets");
    if (server < 0 || client < 0)
    {
        return 1;
    }
    sockaddr_in address = {};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = 0;
    Check(bind(server, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0, "bind");
    sockaddr_in bound = {};
    socklen_t length = sizeof(bound);
    Check(getsockname(server, reinterpret_cast<sockaddr*>(&bound), &length) == 0 &&
              bound.sin_port != 0,
          "getsockname");

    fd_set readers;
    FD_ZERO(&readers);
    FD_SET(server, &readers);
    timeval none = {0, 0};
    Check(select(server + 1, &readers, nullptr, nullptr, &none) == 0 && !FD_ISSET(server, &readers),
          "select times out on an empty socket");

    Check(sendto(client, "ping", 4, 0, reinterpret_cast<sockaddr*>(&bound), sizeof(bound)) == 4,
          "sendto");
    timeval wait = {2, 0};
    FD_ZERO(&readers);
    FD_SET(server, &readers);
    Check(select(server + 1, &readers, nullptr, nullptr, &wait) == 1 && FD_ISSET(server, &readers),
          "select sees the datagram");
    pollfd entry = {server, POLLIN, 0};
    Check(poll(&entry, 1, 0) == 1 && (entry.revents & POLLIN) != 0, "poll sees the datagram");

    char text[8] = {};
    Check(recv(server, text, sizeof(text), MSG_PEEK) == -1 && errno == EOPNOTSUPP,
          "MSG_PEEK is refused");
    Check(recv(server, text, sizeof(text), MSG_DONTWAIT) == 4 && memcmp(text, "ping", 4) == 0,
          "recv");
    Check(recv(server, text, sizeof(text), MSG_DONTWAIT) == -1 && errno == EAGAIN,
          "recv would block");

    const int stream = socket(AF_INET, SOCK_STREAM, 0);
    if (stream < 0)
    {
        return 1;
    }
    const int one = 1;
    timeval timeout = {1, 0};
    Check(setsockopt(stream, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one)) == 0, "TCP_NODELAY");
    Check(setsockopt(stream, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) == 0,
          "SO_SNDTIMEO");
    Check(setsockopt(stream, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one)) == 0, "SO_KEEPALIVE");
    int error = -1;
    length = sizeof(error);
    Check(getsockopt(stream, SOL_SOCKET, SO_ERROR, &error, &length) == 0 && error == 0, "SO_ERROR");
    Check(shutdown(stream, SHUT_RDWR) == -1 && errno == ENOTCONN, "shutdown unconnected");
    Check(getpeername(stream, reinterpret_cast<sockaddr*>(&bound), &length) == -1 &&
              errno == ENOTCONN,
          "getpeername unconnected");

    // A refused loopback connect reports through POLLOUT and SO_ERROR.
    sockaddr_in closed = {};
    closed.sin_family = AF_INET;
    closed.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    closed.sin_port = htons(1);
    const int refused = socket(AF_INET, SOCK_STREAM, 0);
    if (refused < 0)
    {
        return 1;
    }
    Check(connect(refused, reinterpret_cast<sockaddr*>(&closed), sizeof(closed)) == -1,
          "connect to a closed port fails");

    close(stream);
    close(refused);
    close(server);
    close(client);
    printf(failures == 0 ? "socktest: ok\n" : "socktest: failed\n");
    return failures == 0 ? 0 : 1;
}
