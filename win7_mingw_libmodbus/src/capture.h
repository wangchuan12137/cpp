#ifndef REPORT_CAPTURE_H
#define REPORT_CAPTURE_H
#include "fifo_reports.h"
#include <stdio.h>
#ifdef _WIN32
#include <windows.h>
extern volatile LONG g_record_enabled;
#else
extern volatile int g_record_enabled;
#endif

typedef struct {
    FILE *data;
    FILE *index;
    unsigned long generation;
    int active;
    int have_cycle;
    uint32_t first_cycle;
    uint32_t last_cycle;
    uint64_t records;
    uint64_t offset;
    char directory[512];
} capture_writer_t;

/* Initialize once before starting any producer of start/stop requests. */
int capture_control_init(void);
void capture_control_destroy(void);
void capture_start(void); /* Even repeated starts request a new session. */
void capture_stop(void);
void capture_console_poll(void); /* R=start/restart, S=stop; never blocks. */
void capture_writer_init(capture_writer_t *writer);
int capture_sync(capture_writer_t *writer);
int capture_write_entry(capture_writer_t *writer, const fifo_entry_view_t *entry);
int capture_flush(capture_writer_t *writer);
int capture_finish(capture_writer_t *writer);
#endif
