/* SPDX-License-Identifier: GPL-2.0 */
#ifndef TTP_FIFO_H
#define TTP_FIFO_H

#include <linux/fs.h>
#include <linux/poll.h>
#include "../ttp_fifo_uapi.h"
#include "ttp_fifo_core.h"

struct ttp_fifo;

/* Process context. ERR_PTR on failure; the backing FIFO is allocated once. */
struct ttp_fifo *ttp_fifo_create(size_t capacity_bytes);
/* First stop/synchronize producers and close users of this FIFO. */
void ttp_fifo_destroy(struct ttp_fifo *fifo);

/* Process context. Both operations discard all queued entries. */
int ttp_fifo_set_layout(struct ttp_fifo *fifo, int node_count,
                        const int *node_index, const int *buffer_capacity);
int ttp_fifo_invalidate(struct ttp_fifo *fifo);

/* IRQ-safe, no sleeping allocation. Supply kernel-resident data.
 * fill_node: 1 copied; 0 unknown ID ignored; negative errno.
 * Single producer: equal times collect into one entry; a changed time commits
 * the old entry. Any u32 time is valid. Unknown nodes never trigger a commit.
 * push(sample_time) explicitly flushes the last pending entry; time must match.
 */
int ttp_fifo_fill_node(struct ttp_fifo *fifo, unsigned int time,
                       int node_index, const int *data);
int ttp_fifo_push(struct ttp_fifo *fifo, u32 sample_time);

/* Invalid layout: -ENODATA; poll returns EPOLLERR. */
int ttp_fifo_get_info(struct ttp_fifo *fifo, struct ttp_fifo_info *info);
ssize_t ttp_fifo_read(struct ttp_fifo *fifo, char __user *buffer,
                      size_t length, bool nonblock);
__poll_t ttp_fifo_poll(struct ttp_fifo *fifo, struct file *file, poll_table *wait);
long ttp_fifo_ioctl(struct ttp_fifo *fifo, unsigned int cmd, unsigned long arg);

#endif
