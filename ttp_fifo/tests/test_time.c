#include "../kernel/ttp_fifo_core.h"
#include <assert.h>
#include <stdio.h>

int main(void)
{
    int ids[] = {2, 7}, caps[] = {1, 1};
    int entry[8], before[8], storage[16]; /* Two entries, 32 bytes each. */
    int a = 111, b = 222, next = 333;
    size_t bytes;
    bool pending = false, queued;
    struct ttp_fifo_ring ring;
    T_TTP_FIFO_ENTRY layout;

    assert(ttp_entry_measure(sizeof(storage), 2, ids, caps, &bytes) == 0);
    ttp_entry_prepare(entry, bytes, 2, ids, caps, &layout);
    ttp_ring_configure(&ring, (unsigned char *)storage, sizeof(storage), bytes);

    assert(ttp_entry_collect(&ring, entry, &layout, &pending, 0, 2, &a, &queued) == 1);
    assert(pending && !queued && ring.count == 0 && entry[0] == 0);
    assert(ttp_entry_collect(&ring, entry, &layout, &pending, 0, 7, &b, &queued) == 1);
    assert(!queued && entry[6] == 111 && entry[7] == 222);
    memcpy(before, entry, bytes);
    assert(ttp_entry_collect(&ring, entry, &layout, &pending, 99, 9, NULL, &queued) == 0);
    assert(!queued && !memcmp(before, entry, bytes) && ring.count == 0);
    assert(ttp_entry_collect(&ring, entry, &layout, &pending, 99, 2, NULL, &queued) == -EINVAL);
    assert(!queued && !memcmp(before, entry, bytes));

    assert(ttp_entry_collect(&ring, entry, &layout, &pending, UINT32_MAX, 2, &next, &queued) == 1);
    assert(queued && pending && ring.count == 1 && ttp_ring_ready(&ring));
    assert(!memcmp(storage, before, bytes));
    assert((uint32_t)entry[0] == UINT32_MAX && entry[6] == 333 && entry[7] == 0);
    assert(entry[1] == 2 && entry[2] == 2 && entry[3] == 7 && entry[4] == 1 && entry[5] == 1);
    assert(ttp_entry_collect(&ring, entry, &layout, &pending, 0, 7, &b, &queued) == 1);
    assert(queued && ring.count == 2 && entry[0] == 0 && entry[6] == 0 && entry[7] == 222);

    memcpy(before, entry, bytes);
    assert(ttp_entry_collect(&ring, entry, &layout, &pending, 1, 2, &a, &queued) == -ENOSPC);
    assert(!queued && pending && ring.count == 2 && !memcmp(before, entry, bytes));
    ttp_ring_commit_read(&ring, 1);
    assert(ttp_entry_collect(&ring, entry, &layout, &pending, 1, 2, &a, &queued) == 1);
    assert(queued && pending && ring.count == 2 && entry[0] == 1 && entry[6] == 111 && entry[7] == 0);

    /* Manual final flush clears pending; the next fill cannot duplicate it. */
    ttp_ring_commit_read(&ring, 2);
    assert(ttp_ring_push(&ring, entry) == 0);
    pending = false;
    assert(ttp_entry_collect(&ring, entry, &layout, &pending, 2, 7, &b, &queued) == 1);
    assert(!queued && ring.count == 1 && entry[6] == 0 && entry[7] == 222);

    /* Layout reset drops the uncommitted sample as well as queued data. */
    pending = false;
    ttp_ring_configure(&ring, (unsigned char *)storage, sizeof(storage), bytes);
    ttp_entry_prepare(entry, bytes, 2, ids, caps, &layout);
    assert(ttp_entry_collect(&ring, entry, &layout, &pending, 0, 2, &a, &queued) == 1);
    assert(!queued && ring.count == 0);
    puts("time collection: 0/U32_MAX, grouping, unknown node, reset, full retry, final flush: PASS");
    return 0;
}
