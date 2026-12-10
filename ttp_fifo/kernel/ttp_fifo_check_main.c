/* SPDX-License-Identifier: GPL-2.0 */
/* Build-only harness: it is not a character device or the actual TTP driver. */
#include <linux/module.h>
#include <linux/init.h>
#include "ttp_fifo.h"

static int __init ttp_fifo_check_init(void) { return 0; }
static void __exit ttp_fifo_check_exit(void) { }
module_init(ttp_fifo_check_init);
module_exit(ttp_fifo_check_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("TTP FIFO compilation harness; integrate into your driver");
