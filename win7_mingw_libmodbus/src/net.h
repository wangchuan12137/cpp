#ifndef DEMO_NET_H
#define DEMO_NET_H
#include <stddef.h>
#include <stdint.h>
#ifdef _WIN32
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#ifndef WINVER
#define WINVER 0x0601
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
typedef SOCKET socket_t;
#define INVALID_SOCK INVALID_SOCKET
#else
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
typedef int socket_t;
#define INVALID_SOCK (-1)
#endif

#define STREAM_CAPACITY 8192
typedef struct {
    socket_t fd;
    uint8_t rx[STREAM_CAPACITY];
    size_t rx_len;
    uint8_t tx[STREAM_CAPACITY];
    size_t tx_begin;
    size_t tx_end;
    int eof;
} stream_t;

int net_init(void);
void net_cleanup(void);
int net_error(void);
int net_interrupted(int error);
int net_would_block(int error);
void net_print_error(const char *operation);
int net_nonblock(socket_t fd);
void net_close(socket_t fd);
int net_shutdown_write(socket_t fd);
socket_t net_listen(const char *ip, unsigned short port);
socket_t net_connect(const char *ip, unsigned short port);
socket_t net_accept(socket_t listener);
int net_recv(socket_t fd, void *buffer, size_t size);
int net_send(socket_t fd, const void *buffer, size_t size);
int net_send_all(socket_t fd, const uint8_t *buffer, size_t size);
int net_recv_exact(socket_t fd, uint8_t *buffer, size_t size);
uint64_t net_now_ms(void);
int net_select(fd_set *reads, fd_set *writes, socket_t max_fd, unsigned wait_ms);
void stream_init(stream_t *stream, socket_t fd);
int stream_read(stream_t *stream);
int stream_flush(stream_t *stream);
int stream_queue(stream_t *stream, const void *data, size_t size);
void stream_consume(stream_t *stream, size_t size);
int stream_pending(const stream_t *stream);
#endif
