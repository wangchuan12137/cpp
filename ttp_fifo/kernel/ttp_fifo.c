/* SPDX-License-Identifier: GPL-2.0 */
#include <linux/err.h>
#include <linux/kernel.h>
#include <linux/limits.h>
#include <linux/mutex.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/uaccess.h>
#include <linux/vmalloc.h>
#include <linux/wait.h>
#include <linux/workqueue.h>
#include "ttp_fifo.h"

struct ttp_fifo {
    spinlock_t lock;                /* Stage, validity, ring, generation. */
    struct mutex read_lock;         /* Readers and layout/reset operations. */
    wait_queue_head_t data_wait;    /* Blocking read: any entry is enough. */
    wait_queue_head_t event_wait;   /* poll: half full OR 100 queued entries. */
    struct work_struct full_work;
    unsigned char *storage;         /* Immutable after create. */
    size_t capacity_bytes;         /* Immutable after create. */
    struct ttp_fifo_ring ring;
    T_TTP_FIFO_ENTRY layout;
    void *cur_fifo_entry;
    bool cur_entry_valid;           /* Pending sample, including time 0/U32_MAX. */
    bool layout_valid;
    bool full_warned;              /* One full warning per create/destroy. */
    u32 generation;
    size_t first_full_slots;
};

static void ttp_fifo_full_work(struct work_struct *work)
{
    struct ttp_fifo *fifo = container_of(work, struct ttp_fifo, full_work);

    pr_warn("ttp_fifo: FIFO first reached full (%zu entries); further pushes fail with -ENOSPC until space is available\n",
            fifo->first_full_slots);
}

struct ttp_fifo *ttp_fifo_create(size_t capacity_bytes)
{
    struct ttp_fifo *fifo;
    void *storage;

    /* u32 entry size/count in the read and network formats. */
    if (!capacity_bytes || capacity_bytes > U32_MAX)
        return ERR_PTR(-EINVAL);
    fifo = kzalloc(sizeof(*fifo), GFP_KERNEL);
    if (!fifo)
        return ERR_PTR(-ENOMEM);
    storage = kvzalloc(capacity_bytes, GFP_KERNEL);
    if (!storage) {
        kfree(fifo);
        return ERR_PTR(-ENOMEM);
    }
    spin_lock_init(&fifo->lock);
    mutex_init(&fifo->read_lock);
    init_waitqueue_head(&fifo->data_wait);
    init_waitqueue_head(&fifo->event_wait);
    INIT_WORK(&fifo->full_work, ttp_fifo_full_work);
    fifo->storage = storage;
    fifo->capacity_bytes = capacity_bytes;
    ttp_ring_configure(&fifo->ring, storage, capacity_bytes, 0);
    return fifo;
}

void ttp_fifo_destroy(struct ttp_fifo *fifo)
{
    if (IS_ERR_OR_NULL(fifo))
        return;
    /* The owning driver must already have stopped producers/readers. */
    cancel_work_sync(&fifo->full_work);
    kvfree(fifo->cur_fifo_entry);
    kvfree(fifo->storage);
    kfree(fifo);
}

int ttp_fifo_set_layout(struct ttp_fifo *fifo, int node_count,
                        const int *node_index, const int *buffer_capacity)
{
    T_TTP_FIFO_ENTRY layout;
    void *entry, *old_entry;
    size_t entry_bytes;
    unsigned long flags;
    int rc;

    if (!fifo)
        return -EINVAL;
    rc = ttp_entry_measure(fifo->capacity_bytes, node_count,
                           node_index, buffer_capacity, &entry_bytes);
    if (rc)
        return rc;
    entry = kvzalloc(entry_bytes, GFP_KERNEL);
    if (!entry)
        return -ENOMEM;
    ttp_entry_prepare(entry, entry_bytes, node_count, node_index,
                       buffer_capacity, &layout);

    mutex_lock(&fifo->read_lock);
    spin_lock_irqsave(&fifo->lock, flags);
    old_entry = fifo->cur_fifo_entry;
    fifo->cur_fifo_entry = entry;
    fifo->layout = layout;
    fifo->cur_entry_valid = false;
    /* Reset again even if invalidate() was just called. No reallocation. */
    ttp_ring_configure(&fifo->ring, fifo->storage,
                        fifo->capacity_bytes, entry_bytes);
    ++fifo->generation;
    fifo->layout_valid = true;
    spin_unlock_irqrestore(&fifo->lock, flags);
    mutex_unlock(&fifo->read_lock);
    kvfree(old_entry);
    wake_up_interruptible(&fifo->data_wait);
    wake_up_interruptible(&fifo->event_wait);
    return 0;
}

int ttp_fifo_invalidate(struct ttp_fifo *fifo)
{
    void *old_entry;
    unsigned long flags;

    if (!fifo)
        return -EINVAL;
    mutex_lock(&fifo->read_lock);
    spin_lock_irqsave(&fifo->lock, flags);
    fifo->layout_valid = false;
    fifo->cur_entry_valid = false;
    old_entry = fifo->cur_fifo_entry;
    fifo->cur_fifo_entry = NULL;
    memset(&fifo->layout, 0, sizeof(fifo->layout));
    ttp_ring_configure(&fifo->ring, fifo->storage, fifo->capacity_bytes, 0);
    ++fifo->generation;
    spin_unlock_irqrestore(&fifo->lock, flags);
    mutex_unlock(&fifo->read_lock);
    kvfree(old_entry);
    wake_up_interruptible(&fifo->data_wait);
    wake_up_interruptible(&fifo->event_wait);
    return 0;
}

int ttp_fifo_fill_node(struct ttp_fifo *fifo, unsigned int time,
                       int node_index, const int *data)
{
    unsigned long flags;
    bool queued = false, became_ready = false, was_ready;
    int rc;

    if (!fifo)
        return -EINVAL;
    spin_lock_irqsave(&fifo->lock, flags);
    if (!fifo->layout_valid) {
        rc = -ENODATA;
        goto unlock;
    }
    was_ready = ttp_ring_ready(&fifo->ring);
    /* Already locked: do not call the public, locking ttp_fifo_push(). */
    rc = ttp_entry_collect(&fifo->ring, fifo->cur_fifo_entry, &fifo->layout,
                           &fifo->cur_entry_valid, time, node_index, data,
                           &queued);
    if (queued) {
        became_ready = !was_ready && ttp_ring_ready(&fifo->ring);
        if (fifo->ring.count == fifo->ring.slots && !fifo->full_warned) {
            fifo->full_warned = true;
            fifo->first_full_slots = fifo->ring.slots;
            schedule_work(&fifo->full_work);
        }
    }
unlock:
    spin_unlock_irqrestore(&fifo->lock, flags);
    if (queued)
        wake_up_interruptible(&fifo->data_wait);
    if (became_ready)
        wake_up_interruptible(&fifo->event_wait);
    return rc;
}

int ttp_fifo_push(struct ttp_fifo *fifo, u32 sample_time)
{
    unsigned long flags;
    bool was_ready, became_ready = false;
    int rc;

    if (!fifo)
        return -EINVAL;
    spin_lock_irqsave(&fifo->lock, flags);
    if (!fifo->layout_valid) {
        rc = -ENODATA;
        goto unlock;
    }
    was_ready = ttp_ring_ready(&fifo->ring);
    if (!fifo->cur_entry_valid) {
        rc = -ENODATA;
        goto unlock;
    }
    if (((u32 *)fifo->cur_fifo_entry)[0] != sample_time) {
        rc = -EINVAL;
        goto unlock;
    }
    rc = ttp_ring_push(&fifo->ring, fifo->cur_fifo_entry);
    if (!rc) {
        fifo->cur_entry_valid = false;
        became_ready = !was_ready && ttp_ring_ready(&fifo->ring);
        if (fifo->ring.count == fifo->ring.slots && !fifo->full_warned) {
            fifo->full_warned = true;
            fifo->first_full_slots = fifo->ring.slots;
            /* Queue while locked; work itself never takes fifo->lock. */
            schedule_work(&fifo->full_work);
        }
    }
unlock:
    spin_unlock_irqrestore(&fifo->lock, flags);
    if (!rc)
        wake_up_interruptible(&fifo->data_wait);
    if (became_ready)
        wake_up_interruptible(&fifo->event_wait);
    return rc;
}

int ttp_fifo_get_info(struct ttp_fifo *fifo, struct ttp_fifo_info *info)
{
    unsigned long flags;
    int rc = 0;

    if (!fifo || !info)
        return -EINVAL;
    spin_lock_irqsave(&fifo->lock, flags);
    if (!fifo->layout_valid) {
        rc = -ENODATA;
    } else {
        memset(info, 0, sizeof(*info));
        info->allocated_bytes = fifo->ring.allocated_bytes;
        info->usable_bytes = fifo->ring.slots * fifo->ring.entry_bytes;
        info->generation = fifo->generation;
        info->entry_bytes = fifo->ring.entry_bytes;
        info->entry_slots = fifo->ring.slots;
        info->queued_entries = fifo->ring.count;
        info->notify_entries = fifo->ring.watermark;
        info->layout_valid = 1;
    }
    spin_unlock_irqrestore(&fifo->lock, flags);
    return rc;
}

static bool ttp_fifo_data_or_invalid(struct ttp_fifo *fifo)
{
    unsigned long flags;
    bool ready;

    spin_lock_irqsave(&fifo->lock, flags);
    ready = !fifo->layout_valid || fifo->ring.count;
    spin_unlock_irqrestore(&fifo->lock, flags);
    return ready;
}

ssize_t ttp_fifo_read(struct ttp_fifo *fifo, char __user *buffer,
                      size_t length, bool nonblock)
{
    struct ttp_fifo_read_header header;
    size_t count, first, bytes, head;
    unsigned long flags;
    ssize_t rc;

    if (!fifo)
        return -EINVAL;
    for (;;) {
        if (mutex_lock_interruptible(&fifo->read_lock))
            return -ERESTARTSYS;
        spin_lock_irqsave(&fifo->lock, flags);
        if (!fifo->layout_valid) {
            rc = -ENODATA;
            goto unlock_both;
        }
        if (!length) {
            rc = 0;
            goto unlock_both;
        }
        bytes = fifo->ring.entry_bytes;
        if (length < sizeof(header) || length - sizeof(header) < bytes) {
            rc = -EMSGSIZE;
            goto unlock_both;
        }
        if (fifo->ring.count)
            break;
        spin_unlock_irqrestore(&fifo->lock, flags);
        mutex_unlock(&fifo->read_lock);
        if (nonblock)
            return -EAGAIN;
        rc = wait_event_interruptible(fifo->data_wait,
                                      ttp_fifo_data_or_invalid(fifo));
        if (rc)
            return rc;
    }

    count = min(fifo->ring.count, (length - sizeof(header)) / bytes);
    head = fifo->ring.head;
    first = min(count, fifo->ring.slots - head);
    header.generation = fifo->generation;
    header.entry_bytes = bytes;
    header.entry_count = count;
    header.reserved = 0;
    spin_unlock_irqrestore(&fifo->lock, flags);

    /* No spinlock across copy_to_user. Keep these occupied slots reserved:
     * producer may append but cannot overwrite; read_lock excludes reset.
     */
    if (copy_to_user(buffer, &header, sizeof(header)) ||
        copy_to_user(buffer + sizeof(header),
                     fifo->storage + head * bytes, first * bytes) ||
        (first < count && copy_to_user(buffer + sizeof(header) + first * bytes,
                                       fifo->storage,
                                       (count - first) * bytes))) {
        mutex_unlock(&fifo->read_lock);
        return -EFAULT;            /* No entries consumed on failure. */
    }
    spin_lock_irqsave(&fifo->lock, flags);
    ttp_ring_commit_read(&fifo->ring, count);
    spin_unlock_irqrestore(&fifo->lock, flags);
    mutex_unlock(&fifo->read_lock);
    return sizeof(header) + count * bytes;

unlock_both:
    spin_unlock_irqrestore(&fifo->lock, flags);
    mutex_unlock(&fifo->read_lock);
    return rc;
}

__poll_t ttp_fifo_poll(struct ttp_fifo *fifo, struct file *file, poll_table *wait)
{
    unsigned long flags;
    __poll_t result;

    if (!fifo)
        return EPOLLERR;
    poll_wait(file, &fifo->event_wait, wait);
    spin_lock_irqsave(&fifo->lock, flags);
    result = !fifo->layout_valid ? EPOLLERR :
             ttp_ring_ready(&fifo->ring) ? EPOLLIN | EPOLLRDNORM : 0;
    spin_unlock_irqrestore(&fifo->lock, flags);
    return result;
}

long ttp_fifo_ioctl(struct ttp_fifo *fifo, unsigned int cmd, unsigned long arg)
{
    void __user *argp = (void __user *)arg;
    struct ttp_fifo_layout_request request;
    struct ttp_fifo_info info;
    int *ids, *caps, rc;
    size_t bytes;

    if (!fifo)
        return -EINVAL;
    switch (cmd) {
    case TTP_FIFO_IOC_INVALIDATE:
        return ttp_fifo_invalidate(fifo);
    case TTP_FIFO_IOC_GET_INFO:
        rc = ttp_fifo_get_info(fifo, &info);
        if (rc)
            return rc;
        return copy_to_user(argp, &info, sizeof(info)) ? -EFAULT : 0;
    case TTP_FIFO_IOC_SET_LAYOUT:
        if (copy_from_user(&request, argp, sizeof(request)))
            return -EFAULT;
        if (request.reserved || !request.node_count ||
            request.node_count > TTP_FIFO_UAPI_MAX_NODES)
            return -EINVAL;
        bytes = (size_t)request.node_count * sizeof(int);
        ids = memdup_user(u64_to_user_ptr(request.node_index_ptr), bytes);
        if (IS_ERR(ids))
            return PTR_ERR(ids);
        caps = memdup_user(u64_to_user_ptr(request.buffer_capacity_ptr), bytes);
        if (IS_ERR(caps)) {
            kfree(ids);
            return PTR_ERR(caps);
        }
        rc = ttp_fifo_set_layout(fifo, request.node_count, ids, caps);
        kfree(caps);
        kfree(ids);
        return rc;
    default:
        return -ENOTTY;
    }
}
