#define _POSIX_C_SOURCE 200809L
#include "../userspace/ttp_batch.h"
#include "../userspace/ttp_bulk_sender.h"
#include "../ttp_fifo_uapi.h"
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static uint8_t *make_native(size_t *length)
{
    const uint32_t data_words = 65536 / 4;
    struct ttp_fifo_read_header h = {7, 65536 + 16, 2, 0};
    uint8_t *p;
    size_t i, j;

    *length = sizeof(h) + (size_t)h.entry_count * h.entry_bytes;
    p = calloc(1, *length);
    assert(p);
    memcpy(p, &h, sizeof(h));
    for (j = 0; j < h.entry_count; ++j) {
        uint32_t *w = (uint32_t *)(p + sizeof(h) + j * h.entry_bytes);
        w[0] = (uint32_t)(1000 + 60 * j);
        w[1] = 1;
        w[2] = 42;
        w[3] = data_words;
        for (i = 0; i < data_words; ++i)
            w[4 + i] = (uint32_t)(i + j * 10000);
    }
    return p;
}

static void test_wire(void)
{
    uint8_t *native, *frame, *joined;
    size_t native_bytes, frame_bytes, i;
    struct ttp_batch_view view;

    assert(ttp_crc32("123456789", 9) == 0xcbf43926U);
    native = make_native(&native_bytes);
    frame = malloc(native_bytes);
    assert(frame);
    memcpy(frame, native, native_bytes);
    frame_bytes = native_bytes;
    assert(ttp_batch_encode(frame, &frame_bytes, native_bytes) == 0);
    assert(frame_bytes == 12 + 2 * 65552U);
    assert(ttp_get_be32(frame) == 2 && ttp_get_be32(frame + 4) == 65552);
    assert(frame[4] == 0 && frame[5] == 1 && frame[6] == 0 && frame[7] == 16);
    assert(ttp_get_be32(frame + 8) == 1000);
    assert(ttp_get_be32(frame + 8 + 65552) == 1060);
    for (i = 0; i < frame_bytes; ++i)
        assert(ttp_batch_peek(frame, i, native_bytes, &view) == 0);
    assert(ttp_batch_peek(frame, frame_bytes, native_bytes, &view) == 1);
    assert(view.entry_count == 2 && view.entry_bytes == 65552);

    joined = malloc(frame_bytes * 2);
    assert(joined);
    memcpy(joined, frame, frame_bytes);
    memcpy(joined + frame_bytes, frame, frame_bytes);
    assert(ttp_batch_peek(joined, frame_bytes * 2, native_bytes, &view) == 1);
    assert(view.frame_bytes == frame_bytes);
    assert(ttp_batch_peek(joined + view.frame_bytes, frame_bytes, native_bytes, &view) == 1);
    frame[20] ^= 1;
    assert(ttp_batch_peek(frame, frame_bytes, native_bytes, &view) == -EBADMSG);
    frame[20] ^= 1;
    memset(frame, 0xff, 8);
    assert(ttp_batch_peek(frame, frame_bytes, native_bytes, &view) == -EMSGSIZE);
    ((struct ttp_fifo_read_header *)native)->entry_count = UINT32_MAX;
    assert(ttp_batch_encode(native, &native_bytes, native_bytes) == -EBADMSG);
    free(joined);
    free(frame);
    free(native);
    puts("u32 lengths >65535, CRC vector/corruption, all split points, glued frames, overflow: PASS");
}

static void test_sender(void)
{
    struct ttp_bulk_sender sender;
    struct ttp_batch_view view;
    uint8_t *native, *received;
    size_t native_bytes, frame_bytes, used = 0, offset;
    int pair[2], small = 1024, fd;
    char path[] = "/tmp/ttp-fifo-test-XXXXXX";
    ssize_t n;

    native = make_native(&native_bytes);
    fd = mkstemp(path);
    assert(fd >= 0);
    assert(unlink(path) == 0);
    assert(write(fd, native, native_bytes) == (ssize_t)native_bytes);
    assert(lseek(fd, 0, SEEK_SET) == 0);
    assert(ttp_bulk_init(&sender, native_bytes) == 0);
    ttp_bulk_begin_drain(&sender);
    assert(ttp_bulk_read(&sender, fd) == 1);
    frame_bytes = sender.length;
    received = malloc(frame_bytes);
    assert(received);
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
    assert(setsockopt(pair[0], SOL_SOCKET, SO_SNDBUF, &small, sizeof(small)) == 0);

    assert(ttp_bulk_flush(&sender, pair[0], frame_bytes) == 0);
    assert(sender.offset > 0 && sender.offset < sender.length);
    offset = sender.offset;
    assert(ttp_bulk_flush(&sender, pair[0], frame_bytes) == 0);
    assert(sender.offset == offset); /* EAGAIN retained the unsent tail. */
    while (used < frame_bytes) {
        n = recv(pair[1], received + used, frame_bytes - used, MSG_DONTWAIT);
        if (n > 0)
            used += (size_t)n;
        else
            assert(n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK));
        assert(ttp_bulk_flush(&sender, pair[0], 4096) == 0);
    }
    assert(!ttp_bulk_pending(&sender));
    assert(ttp_batch_peek(received, used, native_bytes, &view) == 1);

    assert(lseek(fd, 0, SEEK_SET) == 0);
    assert(ttp_bulk_read(&sender, fd) == 1);
    close(pair[1]);
    assert(ttp_bulk_flush(&sender, pair[0], frame_bytes) == -1);
    assert(errno == EPIPE || errno == ECONNRESET);
    assert(ttp_bulk_pending(&sender)); /* Never reuse an incomplete frame. */
    close(pair[0]);
    close(fd);
    ttp_bulk_destroy(&sender);
    free(received);
    free(native);
    puts("short sends, EAGAIN retention, send budget, disconnected peer: PASS");
}

int main(void)
{
    test_wire();
    test_sender();
    return 0;
}
