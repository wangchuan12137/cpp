/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
#ifndef TTP_FIFO_UAPI_H
#define TTP_FIFO_UAPI_H

#include <linux/types.h>
#include <linux/ioctl.h>

#define TTP_FIFO_UAPI_MAX_NODES 256U

/* User pointers, never kernel pointers. Arrays contain node_count signed ints. */
struct ttp_fifo_layout_request {
    __u32 node_count;
    __u32 reserved;                 /* Must be zero. */
    __aligned_u64 node_index_ptr;
    __aligned_u64 buffer_capacity_ptr;
};

struct ttp_fifo_info {
    __aligned_u64 allocated_bytes;
    __aligned_u64 usable_bytes;
    __u32 generation;
    __u32 entry_bytes;
    __u32 entry_slots;
    __u32 queued_entries;
    __u32 notify_entries;
    __u32 layout_valid;             /* Always 1 on a successful query. */
};

/* Native endian read() envelope, followed by entry_count complete entries.
 * This is NOT part of the TCP frame. It keeps size/data atomic across changes.
 */
struct ttp_fifo_read_header {
    __u32 generation;
    __u32 entry_bytes;
    __u32 entry_count;
    __u32 reserved;                 /* Zero. */
};

/* Check the existing driver's ioctl numbers before merging. */
#define TTP_FIFO_IOC_MAGIC      0xb7
#define TTP_FIFO_IOC_SET_LAYOUT _IOW(TTP_FIFO_IOC_MAGIC, 0x01, struct ttp_fifo_layout_request)
#define TTP_FIFO_IOC_INVALIDATE _IO(TTP_FIFO_IOC_MAGIC, 0x02)
#define TTP_FIFO_IOC_GET_INFO   _IOR(TTP_FIFO_IOC_MAGIC, 0x03, struct ttp_fifo_info)

#endif
