#include "net.h"
#include "protocol.h"
#include "settings.h"
#include "modbus_codec.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* This is the simulated MCU's real device register bank. */
static uint16_t device_registers[REGISTER_COUNT];
static uint16_t device_config[CONFIG_MAX_COUNT];

typedef struct {
    socket_t listeners[2];
    stream_t connections[2]; /* 0 = Modbus, 1 = configuration/reports */
    modbus_t *modbus;
    modbus_mapping_t *mapping;
    uint8_t first_config[FRAME_MAX_SIZE];
    size_t first_config_length;
    unsigned config_attempts;
    int configured;
    uint32_t samples;
    uint64_t started_at;
    uint64_t next_report;
    int started;
    int closing;
    uint64_t close_deadline;
} server_t;

static int handle_modbus(server_t *server)
{
    stream_t *stream = &server->connections[0];
    unsigned budget = 16;
    while (stream->rx_len >= 6 && budget-- > 0) {
        uint16_t length = get_u16(stream->rx + 4);
        size_t total = (size_t) length + 6;
        uint8_t response[MODBUS_TCP_MAX_ADU_LENGTH];
        int result;
        if (get_u16(stream->rx + 2) != 0 || length < 2 ||
            total > MODBUS_TCP_MAX_ADU_LENGTH) {
            fprintf(stderr, "Invalid Modbus MBAP header\n");
            return -1;
        }
        if (stream->rx_len < total)
            break; /* A partial request must not stall the other TCP channel. */
        memcpy(server->mapping->tab_registers, device_registers,
                sizeof(device_registers));
        result = modbus_encode_reply(server->modbus, stream->rx, (int) total,
                                     server->mapping, response);
        if (result < 0)
            return -1;
        memcpy(device_registers, server->mapping->tab_registers,
                sizeof(device_registers));
        printf("[1502] fc=0x%02X response=%s device[0]=%u device[9]=%u\n",
                stream->rx[7], (response[7] & 0x80) ? "exception" : "normal",
                (unsigned) device_registers[0], (unsigned) device_registers[9]);
        if (stream_queue(stream, response, (size_t) result) < 0)
            return -1;
        stream_consume(stream, total);
    }
    return 0;
}

static int handle_configuration(server_t *server, const frame_view_t *frame,
                                 const uint8_t *raw)
{
    uint16_t count, status = CONFIG_BAD_DATA;
    uint32_t actual_sum = 0, supplied_sum;
    uint8_t payload[8], response[FRAME_MAX_SIZE];
    size_t response_length;
    unsigned i;
    if (frame->type != FRAME_CONFIG || frame->payload_length < 6 || server->configured) {
        fprintf(stderr, "Unexpected configuration frame/state\n");
        return -1;
    }
    count = get_u16(frame->payload);
    if (count < 1 || count > CONFIG_MAX_COUNT || frame->payload_length != 6 + count * 2) {
        fprintf(stderr, "Invalid configuration count/length\n");
        return -1;
    }
    for (i = 0; i < count; ++i)
        actual_sum += get_u16(frame->payload + 2 + i * 2);
    supplied_sum = get_u32(frame->payload + 2 + count * 2);
    ++server->config_attempts;
    if (server->config_attempts == 1) {
        memcpy(server->first_config, raw, frame->total_length);
        server->first_config_length = frame->total_length;
        status = CONFIG_FORCED_FAIL;
    } else if (server->first_config_length != frame->total_length ||
               memcmp(server->first_config, raw, frame->total_length) != 0) {
        status = CONFIG_BAD_DATA;
    } else if (actual_sum != supplied_sum) {
        status = CONFIG_BAD_SUM;
    } else {
        for (i = 0; i < count; ++i)
            device_config[i] = get_u16(frame->payload + 2 + i * 2);
        server->configured = 1;
        status = CONFIG_OK;
        printf("[1503] Applied configuration:");
        for (i = 0; i < count; ++i) printf(" %u", (unsigned) device_config[i]);
        printf("\n");
    }
    put_u16(payload, count);
    put_u16(payload + 2, status);
    put_u32(payload + 4, actual_sum);
    response_length = frame_build(response, FRAME_CONFIG_REPLY, frame->sequence,
                                   payload, sizeof(payload));
    printf("[1503] Config attempt=%u count=%u status=%u sum=%lu%s\n",
            server->config_attempts, (unsigned) count, (unsigned) status,
            (unsigned long) actual_sum, status == CONFIG_FORCED_FAIL ? " (forced failure)" : "");
    return stream_queue(&server->connections[1], response, response_length);
}

static int handle_control(server_t *server)
{
    stream_t *stream = &server->connections[1];
    unsigned budget = 16;
    while (budget-- > 0) {
        frame_view_t frame;
        int rc = frame_parse(stream->rx, stream->rx_len, &frame);
        if (rc == 0) break;
        if (rc < 0) {
            fprintf(stderr, "Invalid custom frame header/CRC\n");
            return -1;
        }
        if (handle_configuration(server, &frame, stream->rx) < 0)
            return -1;
        stream_consume(stream, frame.total_length);
    }
    return 0;
}

static int periodic_task(server_t *server, uint64_t now)
{
    uint8_t payload[12], frame[FRAME_MAX_SIZE];
    size_t length;
    if (!server->started && server->configured &&
        server->connections[0].fd != INVALID_SOCK &&
        server->connections[1].fd != INVALID_SOCK) {
        server->started = 1;
        server->started_at = now;
        server->next_report = now + REPORT_INTERVAL_MS;
        printf("[server] Start %u samples at %ums intervals\n",
                (unsigned) SAMPLE_CYCLES, (unsigned) REPORT_INTERVAL_MS);
    }
    if (!server->started || server->samples >= SAMPLE_CYCLES || now < server->next_report)
        return 0;
    ++server->samples;
    put_u32(payload, server->samples); /* Incrementing device data. */
    put_u64(payload + 4, now - server->started_at);
    length = frame_build(frame, FRAME_SAMPLE, server->samples, payload, sizeof(payload));
    if (stream_queue(&server->connections[1], frame, length) < 0)
        return -1;
    printf("[1503] Report seq=%lu value=%lu elapsed_ms=%lu (no application ACK)\n",
            (unsigned long) server->samples, (unsigned long) server->samples,
            (unsigned long) (now - server->started_at));
    server->next_report += REPORT_INTERVAL_MS;
    if (server->samples == SAMPLE_CYCLES) {
        put_u32(payload, server->samples);
        length = frame_build(frame, FRAME_END, server->samples, payload, 4);
        if (stream_queue(&server->connections[1], frame, length) < 0)
            return -1;
    }
    return 0;
}

static void add_socket(socket_t fd, fd_set *set, socket_t *maximum)
{
    FD_SET(fd, set);
    if (*maximum == INVALID_SOCK || fd > *maximum) *maximum = fd;
}

static int run_server(server_t *server)
{
    unsigned turn = 0;
    for (;;) {
        fd_set reads, writes;
        socket_t maximum = INVALID_SOCK;
        unsigned i;
        int rc;
        uint64_t now;
        FD_ZERO(&reads);
        FD_ZERO(&writes);
        for (i = 0; i < 2; ++i) {
            stream_t *stream = &server->connections[i];
            if (server->listeners[i] != INVALID_SOCK)
                add_socket(server->listeners[i], &reads, &maximum);
            if (stream->fd != INVALID_SOCK) {
                if (!stream->eof) add_socket(stream->fd, &reads, &maximum);
                if (stream_pending(stream)) add_socket(stream->fd, &writes, &maximum);
            }
        }
        rc = net_select(&reads, &writes, maximum, POLL_INTERVAL_MS);
        if (rc < 0) {
            if (net_interrupted(net_error())) continue;
            net_print_error("select");
            return -1;
        }
        for (i = 0; i < 2; ++i) {
            unsigned index = (i + turn) % 2;
            stream_t *stream = &server->connections[index];
            socket_t listener = server->listeners[index];
            if (listener != INVALID_SOCK && FD_ISSET(listener, &reads)) {
                socket_t accepted = net_accept(listener);
                if (accepted == INVALID_SOCK) {
                    if (!net_would_block(net_error()) && !net_interrupted(net_error())) {
                        net_print_error("accept");
                        return -1;
                    }
                } else {
                    stream_init(stream, accepted);
                    net_close(listener);
                    server->listeners[index] = INVALID_SOCK;
                    printf("[server] Connected TCP %u\n", index == 0 ? MODBUS_PORT : CONTROL_PORT);
                }
            }
            if (stream->fd == INVALID_SOCK) continue;
            if (!stream->eof && FD_ISSET(stream->fd, &reads) && stream_read(stream) < 0)
                return -1;
            if ((index == 0 ? handle_modbus(server) : handle_control(server)) < 0)
                return -1;
            if (stream_flush(stream) < 0) return -1;
            if (stream->eof && (!server->closing || stream->rx_len != 0)) {
                fprintf(stderr, "TCP %u disconnected early or ended with a partial frame\n",
                        index == 0 ? MODBUS_PORT : CONTROL_PORT);
                return -1;
            }
        }
        turn ^= 1;
        now = net_now_ms();
        if (periodic_task(server, now) < 0) return -1;
        if (!server->closing && server->samples == SAMPLE_CYCLES &&
            !stream_pending(&server->connections[0]) &&
            !stream_pending(&server->connections[1])) {
            /* END is followed by TCP FIN. Client then closes both channels.
             * Waiting here is nonblocking and bounded only during shutdown. */
            if (net_shutdown_write(server->connections[1].fd) != 0) {
                net_print_error("shutdown");
                return -1;
            }
            server->closing = 1;
            server->close_deadline = now + CLOSE_DRAIN_MS;
        }
        if (server->closing) {
            if (server->connections[0].eof && server->connections[1].eof) {
                printf("[server] NORMAL EXIT: samples=%lu, both peers closed\n",
                        (unsigned long) server->samples);
                return 0;
            }
            if (now >= server->close_deadline) {
                fprintf(stderr, "Peer did not close during shutdown drain\n");
                return -1;
            }
        }
    }
}

int main(int argc, char **argv)
{
    server_t *server;
    const char *ip = argc > 1 ? argv[1] : "127.0.0.1";
    int result = EXIT_FAILURE;
    unsigned i;
    if (argc > 2) {
        fprintf(stderr, "Usage: %s [bind-IPv4]\n", argv[0]);
        return EXIT_FAILURE;
    }
    if (net_init() < 0) return EXIT_FAILURE;
    server = (server_t *) calloc(1, sizeof(*server));
    if (server == NULL) {
        net_cleanup();
        return EXIT_FAILURE;
    }
    for (i = 0; i < 2; ++i) {
        server->listeners[i] = INVALID_SOCK;
        stream_init(&server->connections[i], INVALID_SOCK);
    }
    server->modbus = modbus_new_tcp("127.0.0.1", MODBUS_PORT);
    server->mapping = modbus_mapping_new(0, 0, REGISTER_COUNT, 0);
    if (server->modbus == NULL || server->mapping == NULL) goto cleanup;
    server->listeners[0] = net_listen(ip, MODBUS_PORT);
    if (server->listeners[0] == INVALID_SOCK) goto cleanup;
    server->listeners[1] = net_listen(ip, CONTROL_PORT);
    if (server->listeners[1] == INVALID_SOCK) goto cleanup;
    printf("[server] READY %s:%u + %s:%u, single-thread nonblocking\n",
            ip, MODBUS_PORT, ip, CONTROL_PORT);
    if (run_server(server) == 0) result = EXIT_SUCCESS;
cleanup:
    for (i = 0; i < 2; ++i) {
        net_close(server->listeners[i]);
        net_close(server->connections[i].fd);
    }
    if (server->mapping != NULL) modbus_mapping_free(server->mapping);
    /* No modbus_connect was made for this in-memory encoder context. */
    if (server->modbus != NULL) modbus_free(server->modbus);
    free(server);
    net_cleanup();
    return result;
}
