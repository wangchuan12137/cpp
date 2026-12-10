/* SPDX-License-Identifier: MIT */
#include "ttp_batch.h"
#include "../ttp_fifo_uapi.h"
#include <errno.h>
#include <limits.h>
#include <string.h>

uint32_t ttp_get_be32(const void *data)
{
    const uint8_t *p = data;
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 |
           (uint32_t)p[2] << 8 | p[3];
}

static void put_be32(void *data, uint32_t value)
{
    uint8_t *p = data;
    p[0] = (uint8_t)(value >> 24);
    p[1] = (uint8_t)(value >> 16);
    p[2] = (uint8_t)(value >> 8);
    p[3] = (uint8_t)value;
}

/* IEEE CRC-32: reflected polynomial 0xEDB88320, initial/final XOR 0xFFFFFFFF. */
uint32_t ttp_crc32(const void *data, size_t bytes)
{
    const uint8_t *p = data;
    uint32_t crc = UINT32_MAX;
    size_t i;
    unsigned bit;

    for (i = 0; i < bytes; ++i) {
        crc ^= p[i];
        for (bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ (0xEDB88320U & (0U - (crc & 1U)));
    }
    return crc ^ UINT32_MAX;
}

static uint32_t get_native32(const uint8_t *p)
{
    uint32_t value;
    memcpy(&value, p, sizeof(value));
    return value;
}

static uint32_t load_word(const uint8_t *p, int big_endian)
{
    return big_endian ? ttp_get_be32(p) : get_native32(p);
}

/* Check the per-entry variable layout before traversing the node arrays. */
static int validate_entry(const uint8_t *p, size_t bytes, int big_endian)
{
    uint32_t nodes, i, j;
    size_t words = bytes / 4, used;

    if (bytes < 16 || bytes % 4)
        return -EBADMSG;
    nodes = load_word(p + 4, big_endian);
    if (!nodes || nodes > TTP_FIFO_UAPI_MAX_NODES)
        return -EBADMSG;
    used = 2 + (size_t)nodes * 2;
    if (used > words)
        return -EBADMSG;
    for (i = 0; i < nodes; ++i) {
        const uint8_t *cp = p + 4 * (2 + nodes + i);
        const uint8_t *ip = p + 4 * (2 + i);
        uint32_t capacity = load_word(cp, big_endian);
        uint32_t id = load_word(ip, big_endian);

        if (capacity > INT32_MAX || capacity > words - used)
            return -EBADMSG;
        used += capacity;
        for (j = 0; j < i; ++j) {
            const uint8_t *prev = p + 4 * (2 + j);
            uint32_t previous = load_word(prev, big_endian);
            if (id == previous)
                return -EBADMSG;
        }
    }
    return used == words ? 0 : -EBADMSG;
}

int ttp_batch_encode(void *buffer, size_t *bytes, size_t capacity)
{
    struct ttp_fifo_read_header h;
    uint8_t *p = buffer;
    size_t payload, i;

    if (!buffer || !bytes || *bytes > capacity || *bytes < sizeof(h))
        return -EINVAL;
    memcpy(&h, p, sizeof(h));
    if (h.reserved || !h.entry_count || h.entry_bytes < 16 || h.entry_bytes % 4)
        return -EBADMSG;
    payload = *bytes - sizeof(h);
    if (payload / h.entry_bytes != h.entry_count || payload % h.entry_bytes)
        return -EBADMSG;
    for (i = 0; i < h.entry_count; ++i) {
        int rc = validate_entry(p + sizeof(h) + i * h.entry_bytes,
                                 h.entry_bytes, 0);
        if (rc)
            return rc;
    }
    memmove(p + 8, p + sizeof(h), payload);
    for (i = 0; i < payload; i += 4) {
        uint32_t value = get_native32(p + 8 + i);
        put_be32(p + 8 + i, value);
    }
    put_be32(p, h.entry_count);
    put_be32(p + 4, h.entry_bytes);
    put_be32(p + 8 + payload, ttp_crc32(p, 8 + payload));
    *bytes = 12 + payload;
    return 0;
}

int ttp_batch_peek(const void *buffer, size_t available, size_t max_frame_bytes,
                    struct ttp_batch_view *view)
{
    const uint8_t *p = buffer;
    uint32_t count, bytes;
    size_t payload, i;

    if (!buffer || !view || max_frame_bytes < 12)
        return -EINVAL;
    memset(view, 0, sizeof(*view));
    if (available < 8)
        return 0;
    count = ttp_get_be32(p);
    bytes = ttp_get_be32(p + 4);
    if (!count || bytes < 16 || bytes % 4 || bytes > (max_frame_bytes - 12) / count)
        return -EMSGSIZE;
    payload = (size_t)count * bytes;
    view->entry_count = count;
    view->entry_bytes = bytes;
    view->frame_bytes = 12 + payload;
    if (available < view->frame_bytes)
        return 0;
    if (ttp_crc32(p, 8 + payload) != ttp_get_be32(p + 8 + payload))
        return -EBADMSG;
    for (i = 0; i < count; ++i) {
        int rc = validate_entry(p + 8 + i * bytes, bytes, 1);
        if (rc)
            return rc;
    }
    return 1;
}
