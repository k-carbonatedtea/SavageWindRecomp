// Nonblocking TCP listeners on IPv4 loopback, used by Control and ActorMgr.
#pragma once
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
#include <stdbool.h>
#include <stdint.h>

#ifdef _WIN32
typedef SOCKET LocalSocket;
#define BAD_SOCKET INVALID_SOCKET
#define close_socket closesocket
static inline bool socket_again(void) { int e = WSAGetLastError(); return e == WSAEWOULDBLOCK || e == WSAEINTR; }
static inline bool nonblocking(LocalSocket s) { u_long on = 1; return ioctlsocket(s, FIONBIO, &on) == 0; }
#else
typedef int LocalSocket;
#define BAD_SOCKET (-1)
#define close_socket close
static inline bool socket_again(void) { return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR; }
static inline bool nonblocking(LocalSocket s) {
    int flags = fcntl(s, F_GETFL, 0);
    return s < FD_SETSIZE && flags >= 0 && fcntl(s, F_SETFL, flags | O_NONBLOCK) == 0;
}
#endif

static inline void local_listener_close(LocalSocket s) {
    if (s != BAD_SOCKET) close_socket(s);
#ifdef _WIN32
    WSACleanup();
#endif
}

static inline LocalSocket local_listener_open(unsigned port, int backlog) {
#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa)) return BAD_SOCKET;
#endif
    LocalSocket s = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in address = {0};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons((uint16_t)port);
    int on = 1;
#ifdef _WIN32
    // Prevent another program from binding the same port and taking the game's connections.
    int option = SO_EXCLUSIVEADDRUSE;
#else
    int option = SO_REUSEADDR;
#endif
    if (s != BAD_SOCKET && nonblocking(s) && !setsockopt(s, SOL_SOCKET, option, (const char *)&on, sizeof on) &&
        !bind(s, (struct sockaddr *)&address, sizeof address) && !listen(s, backlog)) return s;
    local_listener_close(s);
    return BAD_SOCKET;
}
