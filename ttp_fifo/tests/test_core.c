#include "../kernel/ttp_fifo_core.h"
#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>

static void test_layout(void)
{
    int ids[] = {2, 7, 10}, caps[] = {2, 1, 3};
    int a[] = {100, 101}, b[] = {200}, c[] = {300, 301, 302};
    int entry[14], before[14], duplicate[] = {2, 2, 10};
    size_t bytes = 0;
    T_TTP_FIFO_ENTRY layout;

    assert(ttp_entry_measure(1024, 3, ids, caps, &bytes) == 0);
    assert(bytes == sizeof(entry));
    ttp_entry_prepare(entry, bytes, 3, ids, caps, &layout);
    assert(layout.node_count == 3 && entry[1] == 3);
    assert(layout.node_index == entry + 2);
    assert(layout.buffer_capacity == entry + 5);
    assert(ttp_entry_fill(entry, &layout, 10, c) == 1);
    assert(ttp_entry_fill(entry, &layout, 2, a) == 1);
    assert(ttp_entry_fill(entry, &layout, 7, b) == 1);
    assert(entry[8] == 100 && entry[9] == 101 && entry[10] == 200);
    assert(entry[11] == 300 && entry[12] == 301 && entry[13] == 302);
    memcpy(before, entry, bytes);
    assert(ttp_entry_fill(entry, &layout, 99, NULL) == 0);
    assert(memcmp(before, entry, bytes) == 0);
    assert(ttp_entry_fill(entry, &layout, 2, NULL) == -EINVAL);
    assert(ttp_entry_measure(1024, 3, duplicate, caps, &bytes) == -EEXIST);
    assert(ttp_entry_measure(55, 3, ids, caps, &bytes) == -EMSGSIZE);
    caps[0] = -1;
    assert(ttp_entry_measure(1024, 3, ids, caps, &bytes) == -EINVAL);
    caps[0] = INT_MAX;
    assert(ttp_entry_measure(1024, 3, ids, caps, &bytes) == -EMSGSIZE);
    assert(ttp_entry_measure(1024, 0, ids, caps, &bytes) == -EINVAL);
    assert(ttp_entry_measure(1024, 257, ids, caps, &bytes) == -EINVAL);
    puts("layout, offsets, unknown node, duplicate, and bounds: PASS");
}

static void test_thresholds(void)
{
    unsigned char storage[4096], entry[4] = {0};
    struct ttp_fifo_ring ring;
    size_t i;

    ttp_ring_configure(&ring, storage, sizeof(storage), sizeof(entry));
    assert(ring.slots == 1024 && ring.watermark == 100);
    for (i = 0; i < 99; ++i) assert(ttp_ring_push(&ring, entry) == 0);
    assert(!ttp_ring_ready(&ring));
    assert(ttp_ring_push(&ring, entry) == 0 && ttp_ring_ready(&ring));
    ttp_ring_commit_read(&ring, 100);
    assert(ring.count == 0 && !ttp_ring_ready(&ring));

    ttp_ring_configure(&ring, storage, 65, 8);
    assert(ring.slots == 8 && ring.watermark == 4);
    for (i = 0; i < 3; ++i) {
        unsigned char item[8] = {0};
        assert(ttp_ring_push(&ring, item) == 0);
    }
    assert(!ttp_ring_ready(&ring));
    {
        unsigned char item[8] = {0};
        assert(ttp_ring_push(&ring, item) == 0);
    }
    assert(ttp_ring_ready(&ring));
    ttp_ring_configure(&ring, storage, 17, 8);
    assert(ring.slots == 2 && ring.watermark == 1);
    ttp_ring_configure(&ring, storage, 7, 8);
    assert(ring.slots == 0 && ttp_ring_push(&ring, entry) == -ENODATA);
    puts("half-full / 100-entry thresholds and capacity floor: PASS");
}

static void test_random_ring(void)
{
    size_t trial;
    srand(1234);
    for (trial = 0; trial < 64; ++trial) {
        size_t entry_size = 4 * (1 + (size_t)(rand() % 64));
        size_t slots = 1 + (size_t)(rand() % 128);
        size_t capacity = slots * entry_size + entry_size - 1;
        unsigned char *memory = malloc(capacity + 16);
        unsigned char *entry = malloc(entry_size);
        struct ttp_fifo_ring ring;
        unsigned expected[128], next = 1;
        size_t head = 0, count = 0, operation, i;
        assert(memory && entry);
        memset(memory, 0xa5, capacity + 16);
        ttp_ring_configure(&ring, memory, capacity, entry_size);
        assert(ring.slots == slots);
        for (operation = 0; operation < 20000; ++operation) {
            if (rand() % 2) {
                memset(entry, 0, entry_size);
                memcpy(entry, &next, sizeof(next));
                if (count == slots) {
                    assert(ttp_ring_push(&ring, entry) == -ENOSPC);
                } else {
                    assert(ttp_ring_push(&ring, entry) == 0);
                    expected[(head + count) % slots] = next++;
                    ++count;
                }
            } else if (count) {
                size_t n = 1 + (size_t)rand() % count;
                for (i = 0; i < n; ++i) {
                    unsigned actual;
                    size_t slot = (ring.head + i) % slots;
                    memcpy(&actual, ring.storage + slot * entry_size, sizeof(actual));
                    assert(actual == expected[(head + i) % slots]);
                }
                ttp_ring_commit_read(&ring, n);
                head = (head + n) % slots;
                count -= n;
            }
            assert(ring.count == count && ring.head < slots && ring.tail < slots);
            for (i = capacity; i < capacity + 16; ++i) assert(memory[i] == 0xa5);
        }
        free(entry);
        free(memory);
    }
    puts("1,280,000 ring operations, wrap, no-overwrite, guard bytes: PASS");
}

static void test_reconfigure(void)
{
    unsigned char storage[1001], entry[20] = {0};
    struct ttp_fifo_ring ring;
    size_t i;

    ttp_ring_configure(&ring, storage, sizeof(storage), 20);
    for (i = 0; i < 40; ++i)
        assert(ttp_ring_push(&ring, entry) == 0);
    ttp_ring_commit_read(&ring, 10);
    assert(ring.count == 30 && ring.head == 10);
    ttp_ring_configure(&ring, storage, sizeof(storage), 0); /* Invalidate. */
    assert(ring.count == 0 && ring.slots == 0 && ring.entry_bytes == 0);
    assert(!ttp_ring_ready(&ring));
    assert(ttp_ring_push(&ring, entry) == -ENODATA);
    ttp_ring_configure(&ring, storage, sizeof(storage), 0); /* Repeat reset. */
    ttp_ring_configure(&ring, storage, sizeof(storage), 16);
    assert(ring.storage == storage && ring.allocated_bytes == 1001);
    assert(ring.count == 0 && ring.head == 0 && ring.tail == 0);
    assert(ring.slots == 62 && ring.watermark == 31);
    assert(ttp_ring_push(&ring, entry) == 0);
    ttp_ring_configure(&ring, storage, sizeof(storage), 12); /* Direct change. */
    assert(ring.count == 0 && ring.head == 0 && ring.tail == 0);
    assert(ring.slots == 83 && ring.watermark == 42);
    puts("invalidate, repeated reset, layout resize/discard, fixed backing allocation: PASS");
}

int main(void)
{
    test_layout();
    test_thresholds();
    test_random_ring();
    test_reconfigure();
    return 0;
}
