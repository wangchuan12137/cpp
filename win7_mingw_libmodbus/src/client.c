#include "net.h"
#include "protocol.h"
#include "settings.h"
#include "fifo_reports.h"
#include "capture.h"
#include <modbus.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    uint32_t sequence;
    uint32_t value;
    uint64_t elapsed;
    unsigned received;
    int valid;
} latest_data_t;

static int configure_device(socket_t fd)
{
    const uint16_t config[] = {10, 20, 30, 40, 50};
    const unsigned count = sizeof(config) / sizeof(config[0]);
    uint8_t payload[6 + sizeof(config)], request[FRAME_MAX_SIZE];
    uint8_t response[FRAME_MAX_SIZE];
    uint32_t sum = 0;
    size_t request_length;
    unsigned i, attempt;
    put_u16(payload, (uint16_t) count);
    for (i = 0; i < count; ++i) {
        sum += config[i];
        put_u16(payload + 2 + i * 2, config[i]);
    }
    put_u32(payload + 2 + count * 2, sum);
    /* Construct once. Both sends include exactly the same sequence and CRC. */
    request_length = frame_build(request, FRAME_CONFIG, 1, payload, sizeof(payload));
    for (attempt = 1; attempt <= 2; ++attempt) {
        frame_view_t frame;
        uint16_t payload_length, status;
        int rc;
        printf("[client] Config attempt=%u, same frame bytes=%u; blocking receive (no app timeout)\n",
                attempt, (unsigned) request_length);
        if (net_send_all(fd, request, request_length) < 0 ||
            net_recv_exact(fd, response, FRAME_HEADER_SIZE) < 0)
            return -1;
        /* Validate all header fields before trusting the length. */
        rc = frame_parse(response, FRAME_HEADER_SIZE, &frame);
        if (rc < 0) return -1;
        payload_length = get_u16(response + 4);
        if (net_recv_exact(fd, response + FRAME_HEADER_SIZE, payload_length + 4) < 0)
            return -1;
        rc = frame_parse(response, FRAME_HEADER_SIZE + payload_length + 4, &frame);
        if (rc != 1 || frame.type != FRAME_CONFIG_REPLY || frame.sequence != 1 ||
            frame.payload_length != 8 || get_u16(frame.payload) != count) {
            fprintf(stderr, "Invalid configuration response\n");
            return -1;
        }
        status = get_u16(frame.payload + 2);
        printf("[client] Config response: count=%u status=%u actual_sum=%lu\n",
                (unsigned) get_u16(frame.payload), (unsigned) status,
                (unsigned long) get_u32(frame.payload + 4));
        if (attempt == 1 && status == CONFIG_FORCED_FAIL) continue;
        if (attempt == 2 && status == CONFIG_OK && get_u32(frame.payload + 4) == sum) {
            printf("[client] CONFIG PASS: applied after identical retry\n");
            return 0;
        }
        fprintf(stderr, "Configuration rejected or unexpected retry state\n");
        return -1;
    }
    return -1;
}

static int quantity_exception(modbus_t *context, uint16_t quantity)
{
    uint8_t raw[6] = {1, MODBUS_FC_READ_HOLDING_REGISTERS, 0, 0, 0, 0};
    uint8_t response[MODBUS_TCP_MAX_ADU_LENGTH];
    int rc;
    put_u16(raw + 4, quantity);
    /* Raw API is essential: high-level APIs may reject invalid sizes locally. */
    if (modbus_send_raw_request(context, raw, sizeof(raw)) < 0) return -1;
    rc = modbus_receive_confirmation(context, response);
    if (rc != 9 || response[7] != 0x83 || response[8] != MODBUS_EXCEPTION_ILLEGAL_DATA_VALUE)
        return -1;
    printf("[client] Quantity=%u -> remote exception 0x03 PASS\n", (unsigned) quantity);
    return 0;
}

static int check_registers(modbus_t *context)
{
    uint16_t written[REGISTER_COUNT], read_back[REGISTER_COUNT];
    unsigned i;
    for (i = 0; i < REGISTER_COUNT; ++i) written[i] = (uint16_t) (1000 + i);
    if (modbus_write_registers(context, 0, REGISTER_COUNT, written) != REGISTER_COUNT ||
        modbus_read_registers(context, 0, REGISTER_COUNT, read_back) != REGISTER_COUNT)
        return -1;
    for (i = 0; i < REGISTER_COUNT; ++i) {
        printf("[client] register[%u] write=%u read=%u %s\n", i,
                (unsigned) written[i], (unsigned) read_back[i],
                written[i] == read_back[i] ? "PASS" : "FAIL");
        if (written[i] != read_back[i]) return -1;
    }
    if (modbus_read_registers(context, 10, 1, read_back) != -1 || errno != EMBXILADD)
        return -1;
    printf("[client] Address=10 -> remote exception 0x02 PASS\n");
    if (modbus_read_registers(context, 9, 2, read_back) != -1 || errno != EMBXILADD)
        return -1;
    printf("[client] Address=9 count=2 -> remote exception 0x02 PASS\n");
    if (quantity_exception(context, 0) < 0 || quantity_exception(context, 126) < 0)
        return -1;
    if (modbus_read_registers(context, 0, REGISTER_COUNT, read_back) != REGISTER_COUNT ||
        memcmp(written, read_back, sizeof(written)) != 0)
        return -1;
    printf("[client] MODBUS PASS: all 10 registers verified, connection usable after exceptions\n");
    return 0;
}

static void print_latest(const latest_data_t *latest, uint32_t *last_printed, int final)
{
    if (!latest->valid) {
        printf("[business] No sample yet\n");
        return;
    }
    printf("[business%s] latest_seq=%lu value=%lu elapsed_ms=%lu overwritten_since_print=%lu\n",
            final ? " final" : "", (unsigned long) latest->sequence,
            (unsigned long) latest->value, (unsigned long) latest->elapsed,
            (unsigned long) (latest->sequence > *last_printed ?
                             latest->sequence - *last_printed - 1 : 0));
    *last_printed = latest->sequence;
}

static int receive_legacy_reports(socket_t control, socket_t modbus_socket)
{
    stream_t *stream = (stream_t *) malloc(sizeof(*stream));
    latest_data_t latest;
    uint32_t last_printed = 0;
    uint64_t next_print = net_now_ms() + PRINT_INTERVAL_MS;
    int ended = 0, result = -1;
    if (stream == NULL) return -1;
    memset(&latest, 0, sizeof(latest));
    stream_init(stream, control);
    if (net_nonblock(control) != 0 || net_nonblock(modbus_socket) != 0) goto cleanup;
    for (;;) {
        fd_set reads;
        socket_t maximum = control > modbus_socket ? control : modbus_socket;
        unsigned budget = 32;
        int rc;
        uint64_t now;
        FD_ZERO(&reads);
        FD_SET(control, &reads);
        FD_SET(modbus_socket, &reads);
        rc = net_select(&reads, NULL, maximum, POLL_INTERVAL_MS);
        if (rc < 0) {
            if (net_interrupted(net_error())) continue;
            net_print_error("select");
            goto cleanup;
        }
        if (FD_ISSET(control, &reads) && stream_read(stream) < 0) goto cleanup;
        while (budget-- > 0) {
            frame_view_t frame;
            rc = frame_parse(stream->rx, stream->rx_len, &frame);
            if (rc == 0) break;
            if (rc < 0) {
                fprintf(stderr, "Bad report CRC/header\n");
                goto cleanup;
            }
            if (frame.type == FRAME_SAMPLE && frame.payload_length == 12 && !ended) {
                if (frame.sequence != latest.sequence + 1 || frame.sequence > SAMPLE_CYCLES ||
                    get_u32(frame.payload) != frame.sequence) {
                    fprintf(stderr, "Sample sequence/value mismatch\n");
                    goto cleanup;
                }
                /* A single overwriteable latest-value cache; no history queue. */
                latest.sequence = frame.sequence;
                latest.value = get_u32(frame.payload);
                latest.elapsed = get_u64(frame.payload + 4);
                latest.valid = 1;
                ++latest.received;
            } else if (frame.type == FRAME_END && frame.payload_length == 4 && !ended &&
                       frame.sequence == SAMPLE_CYCLES &&
                       get_u32(frame.payload) == SAMPLE_CYCLES && latest.received == SAMPLE_CYCLES) {
                ended = 1;
            } else {
                fprintf(stderr, "Unexpected report type/length/end count\n");
                goto cleanup;
            }
            stream_consume(stream, frame.total_length);
        }
        now = net_now_ms();
        if (now >= next_print) {
            print_latest(&latest, &last_printed, 0);
            next_print += PRINT_INTERVAL_MS;
        }
        if (stream->eof) {
            if (!ended || stream->rx_len != 0 || latest.received != SAMPLE_CYCLES) {
                fprintf(stderr, "TCP 1503 disconnected before END or in a partial frame\n");
                goto cleanup;
            }
            print_latest(&latest, &last_printed, 1);
            printf("[client] NORMAL EXIT: received=%u latest=%lu\n",
                    latest.received, (unsigned long) latest.sequence);
            result = 0;
            break;
        }
        /* Server keeps Modbus open until the client closes it after END/EOF. */
        if (FD_ISSET(modbus_socket, &reads)) {
            uint8_t byte;
            rc = net_recv(modbus_socket, &byte, 1);
            if (rc == 0 || rc > 0 ||
                (rc < 0 && !net_would_block(net_error()) && !net_interrupted(net_error()))) {
                fprintf(stderr, "TCP 1502 disconnected or sent unsolicited data\n");
                goto cleanup;
            }
        }
    }
cleanup:
    free(stream);
    return result;
}

/* Each full CRC-verified batch is parsed entry by entry and persisted.
 * No latest-only cache is used here; half frames survive select iterations.
 */
static int receive_reports(socket_t control, socket_t modbus_socket)
{
    uint8_t *rx = malloc(FIFO_MAX_FRAME_BYTES);
    size_t used = 0;
    capture_writer_t writer;
    uint64_t received = 0;
    int result = -1;
    capture_writer_init(&writer);
    if (!rx) return -1;
    if (net_nonblock(control) < 0 || net_nonblock(modbus_socket) < 0) goto cleanup;
    printf("[client] FIFO receive: R=start/restart recording, S=stop recording\n");
    printf("[client] Recording auto-start=%d; output=%s\n", CAPTURE_AUTO_START, CAPTURE_DIRECTORY);
    if (capture_sync(&writer) < 0) goto disk_error;
    for (;;) {
        fd_set reads;
        socket_t maximum = control > modbus_socket ? control : modbus_socket;
        int rc;
        capture_console_poll();
        if (capture_sync(&writer) < 0) goto disk_error;
        FD_ZERO(&reads);
        FD_SET(control, &reads);
        FD_SET(modbus_socket, &reads);
        rc = net_select(&reads, NULL, maximum, POLL_INTERVAL_MS);
        if (rc < 0) {
            if (net_interrupted(net_error())) continue;
            net_print_error("select");
            goto cleanup;
        }
        if (FD_ISSET(control, &reads)) {
            size_t want = FIFO_MAX_FRAME_BYTES - used;
            int n;
            if (!want) {
                fprintf(stderr, "FIFO receive buffer full without a complete frame\n");
                goto cleanup;
            }
            if (want > 65536) want = 65536;
            n = net_recv(control, rx + used, want);
            if (n == 0) {
                if (used) {
                    fprintf(stderr, "TCP 1503 closed with %zu bytes of a truncated FIFO frame\n", used);
                    goto cleanup;
                }
                printf("[client] FIFO EOF: received=%llu entries\n", (unsigned long long)received);
                result = 0;
                break;
            }
            if (n < 0) {
                int error = net_error();
                if (!net_would_block(error) && !net_interrupted(error)) {
                    net_print_error("FIFO recv");
                    goto cleanup;
                }
            } else used += (size_t)n;

            while (used) {
                fifo_batch_view_t batch;
                uint32_t i;
                rc = fifo_batch_peek(rx, used, FIFO_MAX_FRAME_BYTES, &batch);
                if (rc == 0) break;
                if (rc < 0) {
                    fprintf(stderr, "Invalid FIFO batch length/CRC/entry layout\n");
                    goto cleanup;
                }
                for (i = 0; i < batch.entry_count; ++i) {
                    fifo_entry_view_t entry;
                    capture_console_poll();
                    if (fifo_entry_parse(rx + 8 + (size_t)i * batch.entry_bytes,
                                         batch.entry_bytes, &entry) < 0) goto cleanup;
                    /* Stop skips disk writes, never TCP consumption/validation. */
                    if (capture_write_entry(&writer, &entry) < 0) goto disk_error;
                    ++received;
                }
                if (capture_flush(&writer) < 0) goto disk_error;
                printf("[client] FIFO batch entries=%lu size=%lu received=%llu\n",
                        (unsigned long)batch.entry_count, (unsigned long)batch.entry_bytes,
                        (unsigned long long)received);
                used -= batch.frame_bytes;
                if (used) memmove(rx, rx + batch.frame_bytes, used);
            }
        }
        /* No unsolicited Modbus data is expected: this mode issues no requests. */
        if (FD_ISSET(modbus_socket, &reads)) {
            uint8_t byte;
            rc = net_recv(modbus_socket, &byte, 1);
            if (rc >= 0 || (!net_would_block(net_error()) && !net_interrupted(net_error()))) {
                fprintf(stderr, "TCP 1502 disconnected or sent unsolicited data\n");
                goto cleanup;
            }
        }
    }
    goto cleanup;
disk_error:
    perror("[record] capture failed (recording cannot continue)");
cleanup:
    if (capture_finish(&writer) < 0) {
        perror("[record] flush/close");
        result = -1;
    }
    free(rx);
    return result;
}

int main(int argc, char **argv)
{
    int legacy = argc > 1 && strcmp(argv[1], "--legacy-demo") == 0;
    int first_arg = legacy ? 2 : 1;
    const char *ip = argc > first_arg ? argv[first_arg] : DEFAULT_SERVER_IP;
    modbus_t *context = NULL;
    socket_t control = INVALID_SOCK;
    int modbus_connected = 0, result = EXIT_FAILURE;
    if (argc > first_arg + 1) {
        fprintf(stderr, "Usage: %s [--legacy-demo] [server-IPv4]\n", argv[0]);
        return EXIT_FAILURE;
    }
    if (capture_control_init() < 0) return EXIT_FAILURE;
    if (net_init() < 0) { capture_control_destroy(); return EXIT_FAILURE; }
    context = modbus_new_tcp(ip, MODBUS_PORT);
    if (context == NULL) goto cleanup;
    modbus_set_slave(context, 1);
    /* This is only the Modbus transaction timeout, not config timeout. */
    modbus_set_response_timeout(context, 2, 0);
    if (modbus_connect(context) != 0) {
        fprintf(stderr, "Modbus connect: %s\n", modbus_strerror(errno));
        goto cleanup;
    }
    modbus_connected = 1;
    control = net_connect(ip, CONTROL_PORT);
    if (control == INVALID_SOCK) goto cleanup;
    if (legacy && configure_device(control) < 0) goto cleanup;
    if (legacy && check_registers(context) < 0) {
        fprintf(stderr, "Modbus validation failed: %s\n", modbus_strerror(errno));
        goto cleanup;
    }
    if ((legacy ? receive_legacy_reports(control, (socket_t)modbus_get_socket(context)) :
                  receive_reports(control, (socket_t)modbus_get_socket(context))) == 0)
        result = EXIT_SUCCESS;
cleanup:
    net_close(control);
    if (modbus_connected) modbus_close(context);
    if (context != NULL) modbus_free(context);
#ifdef _WIN32
    /* libmodbus 3.1.12 starts Winsock once on a successful TCP connect but its
     * close/free do not call WSACleanup. Balance that reference explicitly. */
    if (modbus_connected) WSACleanup();
#endif
    net_cleanup();
    capture_control_destroy();
    return result;
}
