#include "net.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <limits.h>
#ifndef _WIN32
#include <fcntl.h>
#include <signal.h>
#include <time.h>
#endif

int net_init(void)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
#ifdef _WIN32
    WSADATA data;
    int rc = WSAStartup(MAKEWORD(2, 2), &data);
    if (rc != 0) {
        fprintf(stderr, "WSAStartup failed: %d\n", rc);
        return -1;
    }
#else
    signal(SIGPIPE, SIG_IGN);
#endif
    return 0;
}

void net_cleanup(void)
{
#ifdef _WIN32
    WSACleanup();
#endif
}

int net_error(void)
{
#ifdef _WIN32
    return WSAGetLastError();
#else
    return errno;
#endif
}

int net_interrupted(int error)
{
#ifdef _WIN32
    return error == WSAEINTR;
#else
    return error == EINTR;
#endif
}

int net_would_block(int error)
{
#ifdef _WIN32
    return error == WSAEWOULDBLOCK;
#else
    return error == EAGAIN || error == EWOULDBLOCK;
#endif
}

void net_print_error(const char *operation)
{
    int code = net_error();
#ifdef _WIN32
    fprintf(stderr, "%s: Winsock error %d\n", operation, code);
#else
    fprintf(stderr, "%s: %s (%d)\n", operation, strerror(code), code);
#endif
}

int net_nonblock(socket_t fd)
{
#ifdef _WIN32
    u_long mode = 1;
    return ioctlsocket(fd, FIONBIO, &mode) == 0 ? 0 : -1;
#else
    int flags = fcntl(fd, F_GETFL, 0);
    return flags < 0 ? -1 : fcntl(fd, F_SETFL, flags | O_NONBLOCK);
#endif
}

void net_close(socket_t fd)
{
    if (fd == INVALID_SOCK)
        return;
#ifdef _WIN32
    closesocket(fd);
#else
    close(fd);
#endif
}

int net_shutdown_write(socket_t fd)
{
#ifdef _WIN32
    return shutdown(fd, SD_SEND);
#else
    return shutdown(fd, SHUT_WR);
#endif
}

static int address_of(const char *ip, unsigned short port, struct sockaddr_in *address)
{
    memset(address, 0, sizeof(*address));
    address->sin_family = AF_INET;
    address->sin_port = htons(port);
    if (inet_pton(AF_INET, ip, &address->sin_addr) != 1) {
        fprintf(stderr, "Use a numeric IPv4 address: %s\n", ip);
        return -1;
    }
    return 0;
}

socket_t net_listen(const char *ip, unsigned short port)
{
    struct sockaddr_in address;
    socket_t fd;
    int yes = 1;
    if (address_of(ip, port, &address) < 0)
        return INVALID_SOCK;
    fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd == INVALID_SOCK) {
        net_print_error("socket");
        return INVALID_SOCK;
    }
#ifndef _WIN32
    if (fd >= FD_SETSIZE) {
        fprintf(stderr, "Socket exceeds FD_SETSIZE\n");
        net_close(fd);
        return INVALID_SOCK;
    }
    if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, (const char *) &yes, sizeof(yes)) != 0)
        goto fail;
#else
    /* Avoid letting another Windows process reuse an active listening port. */
    if (setsockopt(fd, SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
                   (const char *) &yes, sizeof(yes)) != 0)
        goto fail;
#endif
    if (bind(fd, (struct sockaddr *) &address, sizeof(address)) != 0 ||
        listen(fd, 1) != 0 || net_nonblock(fd) != 0)
        goto fail;
    return fd;
fail:
    net_print_error("listen/bind");
    net_close(fd);
    return INVALID_SOCK;
}

socket_t net_connect(const char *ip, unsigned short port)
{
    struct sockaddr_in address;
    socket_t fd;
    if (address_of(ip, port, &address) < 0)
        return INVALID_SOCK;
    fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd == INVALID_SOCK) {
        net_print_error("socket");
        return INVALID_SOCK;
    }
#ifndef _WIN32
    if (fd >= FD_SETSIZE) {
        net_close(fd);
        return INVALID_SOCK;
    }
#endif
    /* Deliberately blocking: no SO_RCVTIMEO / application deadline here. */
    if (connect(fd, (struct sockaddr *) &address, sizeof(address)) != 0) {
        net_print_error("connect");
        net_close(fd);
        return INVALID_SOCK;
    }
    return fd;
}

socket_t net_accept(socket_t listener)
{
    socket_t fd = accept(listener, NULL, NULL);
    if (fd == INVALID_SOCK)
        return fd;
#ifndef _WIN32
    if (fd >= FD_SETSIZE) {
        net_close(fd);
        errno = EMFILE;
        return INVALID_SOCK;
    }
#endif
    if (net_nonblock(fd) != 0) {
        net_close(fd);
        return INVALID_SOCK;
    }
    return fd;
}

int net_recv(socket_t fd, void *buffer, size_t size)
{
    return (int) recv(fd, (char *) buffer, (int) size, 0);
}

int net_send(socket_t fd, const void *buffer, size_t size)
{
    return (int) send(fd, (const char *) buffer, (int) size, 0);
}

int net_send_all(socket_t fd, const uint8_t *buffer, size_t size)
{
    size_t sent = 0;
    while (sent < size) {
        int rc = net_send(fd, buffer + sent, size - sent);
        if (rc < 0 && net_interrupted(net_error()))
            continue;
        if (rc <= 0) {
            if (rc < 0) net_print_error("send");
            return -1;
        }
        sent += (size_t) rc;
    }
    return 0;
}

int net_recv_exact(socket_t fd, uint8_t *buffer, size_t size)
{
    size_t received = 0;
    while (received < size) {
        int rc = net_recv(fd, buffer + received, size - received);
        if (rc < 0 && net_interrupted(net_error()))
            continue;
        if (rc <= 0) {
            if (rc < 0) net_print_error("recv");
            else fprintf(stderr, "Peer closed during blocking configuration receive\n");
            return -1;
        }
        received += (size_t) rc;
    }
    return 0;
}

uint64_t net_now_ms(void)
{
#ifdef _WIN32
    return (uint64_t) GetTickCount64();
#else
    struct timespec time;
    clock_gettime(CLOCK_MONOTONIC, &time);
    return (uint64_t) time.tv_sec * 1000 + (uint64_t) time.tv_nsec / 1000000;
#endif
}

int net_select(fd_set *reads, fd_set *writes, socket_t max_fd, unsigned wait_ms)
{
    struct timeval timeout;
    timeout.tv_sec = (long) (wait_ms / 1000);
    timeout.tv_usec = (long) (wait_ms % 1000) * 1000;
#ifdef _WIN32
    (void) max_fd;
    return select(0, reads, writes, NULL, &timeout);
#else
    return select(max_fd + 1, reads, writes, NULL, &timeout);
#endif
}

void stream_init(stream_t *stream, socket_t fd)
{
    memset(stream, 0, sizeof(*stream));
    stream->fd = fd;
}

int stream_read(stream_t *stream)
{
    int rc;
    if (stream->eof || stream->rx_len == sizeof(stream->rx))
        return 0;
    rc = net_recv(stream->fd, stream->rx + stream->rx_len,
                  sizeof(stream->rx) - stream->rx_len);
    if (rc > 0) {
        stream->rx_len += (size_t) rc;
        return 0;
    }
    if (rc == 0) {
        stream->eof = 1;
        return 0;
    }
    if (net_would_block(net_error()) || net_interrupted(net_error()))
        return 0;
    net_print_error("recv");
    return -1;
}

int stream_pending(const stream_t *stream)
{
    return stream->tx_begin < stream->tx_end;
}

int stream_flush(stream_t *stream)
{
    /* A bounded number of sends keeps the other connection/timer responsive. */
    unsigned budget = 8;
    while (stream_pending(stream) && budget-- > 0) {
        size_t count = stream->tx_end - stream->tx_begin;
#ifdef DEMO_SEND_CHUNK
        if (count > DEMO_SEND_CHUNK) count = DEMO_SEND_CHUNK;
#endif
        int rc = net_send(stream->fd, stream->tx + stream->tx_begin, count);
        if (rc > 0) {
            stream->tx_begin += (size_t) rc;
        } else if (rc < 0 && (net_would_block(net_error()) ||
                              net_interrupted(net_error()))) {
            break;
        } else {
            if (rc < 0) net_print_error("send");
            else fprintf(stderr, "send returned zero\n");
            return -1;
        }
    }
    if (!stream_pending(stream))
        stream->tx_begin = stream->tx_end = 0;
    return 0;
}

int stream_queue(stream_t *stream, const void *data, size_t size)
{
    if (stream->tx_begin != 0) {
        memmove(stream->tx, stream->tx + stream->tx_begin,
                stream->tx_end - stream->tx_begin);
        stream->tx_end -= stream->tx_begin;
        stream->tx_begin = 0;
    }
    if (size > sizeof(stream->tx) - stream->tx_end) {
        fprintf(stderr, "Bounded TX queue full: peer is too slow\n");
        return -1;
    }
    memcpy(stream->tx + stream->tx_end, data, size);
    stream->tx_end += size;
    return 0;
}

void stream_consume(stream_t *stream, size_t size)
{
    memmove(stream->rx, stream->rx + size, stream->rx_len - size);
    stream->rx_len -= size;
}
