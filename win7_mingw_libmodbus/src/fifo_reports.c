#include "fifo_reports.h"
#include "protocol.h"
#include <errno.h>
#include <limits.h>
#include <string.h>

int fifo_entry_parse(const uint8_t *data, size_t bytes, fifo_entry_view_t *entry)
{
    size_t offset;
    uint32_t i, j, nodes;
    if (!data || !entry || bytes < 16 || bytes % 4) goto bad;
    nodes = get_u32(data + 4);
    if (!nodes || nodes > FIFO_MAX_NODES || 8 + (size_t)nodes * 8 > bytes)
        goto bad;
    entry->cycle = get_u32(data);
    entry->node_count = nodes;
    offset = 8 + (size_t)nodes * 8;
    for (i = 0; i < nodes; ++i) {
        uint32_t count = get_u32(data + 8 + (size_t)(nodes + i) * 4);
        entry->nodes[i].id = get_u32(data + 8 + (size_t)i * 4);
        if (count > INT32_MAX || count > (bytes - offset) / 4) goto bad;
        for (j = 0; j < i; ++j)
            if (entry->nodes[j].id == entry->nodes[i].id) goto bad;
        entry->nodes[i].count = count;
        entry->nodes[i].samples = data + offset;
        offset += (size_t)count * 4;
    }
    if (offset != bytes) goto bad;
    return 0;
bad:
    errno = EINVAL;
    return -1;
}

int fifo_batch_peek(const uint8_t *data, size_t used, size_t limit,
                    fifo_batch_view_t *batch)
{
    size_t payload;
    uint32_t count, bytes, i;
    fifo_entry_view_t entry;
    memset(batch, 0, sizeof(*batch));
    if (used < 8) return 0;
    count = get_u32(data);
    bytes = get_u32(data + 4);
    /* Bound before multiplying; also safe for a 32-bit Win7 process. */
    if (limit < 12 || !count || bytes < 16 || bytes % 4 ||
        bytes > (limit - 12) / count) {
        errno = EMSGSIZE;
        return -1;
    }
    payload = (size_t)count * bytes;
    batch->entry_count = count;
    batch->entry_bytes = bytes;
    batch->frame_bytes = 12 + payload;
    if (used < batch->frame_bytes) return 0;
    if (frame_crc32(data, 8 + payload) != get_u32(data + 8 + payload)) {
        errno = EINVAL;
        return -1;
    }
    /* Validate the whole batch before any entry is persisted. */
    for (i = 0; i < count; ++i)
        if (fifo_entry_parse(data + 8 + (size_t)i * bytes, bytes, &entry) < 0)
            return -1;
    return 1;
}
