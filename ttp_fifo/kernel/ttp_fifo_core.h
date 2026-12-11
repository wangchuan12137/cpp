/* SPDX-License-Identifier: GPL-2.0 */
#ifndef TTP_FIFO_CORE_H
#define TTP_FIFO_CORE_H

/* Locking and allocation are supplied by the kernel wrapper.
 * This header is also used directly by the host-side regression tests. */
#ifdef __KERNEL__
#include <linux/types.h>
#include <linux/string.h>
#include <linux/errno.h>
typedef u32 ttp_u32;
#else
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <errno.h>
typedef uint32_t ttp_u32;
#endif

#define TTP_FIFO_MAX_NODES 256
#define TTP_FIFO_NOTIFY_ENTRIES 100

/* Kernel-only view: these pointers are never copied into a FIFO record. */
typedef struct {
    int node_count;
    int *node_index;
    int *buffer_capacity;
} T_TTP_FIFO_ENTRY;

static inline int ttp_entry_measure(size_t fifo_bytes, int node_count,
                                  const int *node_index, const int *capacity,
                                  size_t *entry_bytes)
{
    size_t words, max_words;
    int i, j;

    if (sizeof(int) != 4 || !entry_bytes || !node_index || !capacity ||
        node_count < 1 || node_count > TTP_FIFO_MAX_NODES)
        return -EINVAL;
    max_words = fifo_bytes / sizeof(int);
    words = 2 + (size_t)node_count * 2;
    if (words > max_words)
        return -EMSGSIZE;
    for (i = 0; i < node_count; ++i) {
        if (capacity[i] < 0)
            return -EINVAL;
        if ((size_t)capacity[i] > max_words - words)
            return -EMSGSIZE;
        words += (size_t)capacity[i];
        for (j = 0; j < i; ++j)
            if (node_index[i] == node_index[j])
                return -EEXIST;
    }
    *entry_bytes = words * sizeof(int);
    return 0;
}

static inline void ttp_entry_prepare(void *entry, size_t entry_bytes,
                                    int node_count, const int *node_index,
                                    const int *capacity,
                                    T_TTP_FIFO_ENTRY *layout)
{
    int *words = entry;

    memset(entry, 0, entry_bytes);
    words[1] = node_count;
    layout->node_count = node_count;
    layout->node_index = words + 2;
    layout->buffer_capacity = words + 2 + node_count;
    memcpy(layout->node_index, node_index, (size_t)node_count * sizeof(int));
    memcpy(layout->buffer_capacity, capacity, (size_t)node_count * sizeof(int));
}

/* 1: matched/copied, 0: node not listed (ignored), negative: invalid data. */
static inline int ttp_entry_fill(void *entry, const T_TTP_FIFO_ENTRY *layout,
                               int node_id, const int *data)
{
    int *destination = (int *)entry + 2 + 2 * layout->node_count;
    int i;

    for (i = 0; i < layout->node_count; ++i) {
        size_t count = (size_t)layout->buffer_capacity[i];

        if (layout->node_index[i] == node_id) {
            if (count && !data)
                return -EINVAL;
            if (count)
                memmove(destination, data, count * sizeof(int));
            return 1;
        }
        destination += count;
    }
    return 0;
}

struct ttp_fifo_ring {
    unsigned char *storage;
    size_t allocated_bytes;
    size_t entry_bytes;
    size_t slots;
    size_t head;
    size_t tail;
    size_t count;
    size_t watermark;
};

static inline void ttp_ring_configure(struct ttp_fifo_ring *ring,
                                     unsigned char *storage,
                                     size_t fifo_bytes, size_t entry_bytes)
{
    memset(ring, 0, sizeof(*ring));
    ring->storage = storage;
    ring->allocated_bytes = fifo_bytes;
    ring->entry_bytes = entry_bytes;
    ring->slots = entry_bytes ? fifo_bytes / entry_bytes : 0;
    ring->watermark = (ring->slots + 1) / 2;
    if (ring->watermark > TTP_FIFO_NOTIFY_ENTRIES)
        ring->watermark = TTP_FIFO_NOTIFY_ENTRIES;
}

static inline bool ttp_ring_ready(const struct ttp_fifo_ring *ring)
{
    return ring->slots && ring->count >= ring->watermark;
}

/* The wrapper holds its spinlock while calling this function. */
static inline int ttp_ring_push(struct ttp_fifo_ring *ring, const void *entry)
{
    if (!ring->slots)
        return -ENODATA;
    if (ring->count == ring->slots)
        return -ENOSPC;
    memcpy(ring->storage + ring->tail * ring->entry_bytes,
           entry, ring->entry_bytes);
    if (++ring->tail == ring->slots)
        ring->tail = 0;
    ++ring->count;
    return 0;
}

/* Caller holds the FIFO lock. Unknown nodes and invalid inputs do not switch
 * samples. A failed enqueue preserves the pending entry and rejects new data.
 */
static inline int ttp_entry_collect(struct ttp_fifo_ring *ring, void *entry,
                                    const T_TTP_FIFO_ENTRY *layout,
                                    bool *pending, ttp_u32 time, int node_id,
                                    const int *data, bool *queued)
{
    ttp_u32 *words = entry;
    size_t header_bytes;
    int i, rc;

    *queued = false;
    for (i = 0; i < layout->node_count; ++i)
        if (layout->node_index[i] == node_id)
            break;
    if (i == layout->node_count)
        return 0;
    if (layout->buffer_capacity[i] && !data)
        return -EINVAL;

    if (*pending && words[0] != time) {
        rc = ttp_ring_push(ring, entry);
        if (rc)
            return rc;
        *queued = true;
        *pending = false;
    }
    if (!*pending) {
        header_bytes = (2 + 2 * (size_t)layout->node_count) * sizeof(int);
        memset((unsigned char *)entry + header_bytes, 0,
               ring->entry_bytes - header_bytes);
        words[0] = time;
    }
    rc = ttp_entry_fill(entry, layout, node_id, data);
    if (rc > 0)
        *pending = true;
    return rc;
}

/* Called only after a read has successfully copied a reserved head snapshot.
 * Producers may have appended records since the snapshot was taken. */
static inline void ttp_ring_commit_read(struct ttp_fifo_ring *ring, size_t count)
{
    size_t until_wrap = ring->slots - ring->head;

    if (count >= until_wrap)
        ring->head = count - until_wrap;
    else
        ring->head += count;
    ring->count -= count;
}
#endif
