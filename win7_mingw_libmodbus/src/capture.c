#include "capture.h"
#include "protocol.h"
#include "settings.h"
#include <errno.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <conio.h>
#include <direct.h>
#include <io.h>
volatile LONG g_record_enabled = CAPTURE_AUTO_START;
static CRITICAL_SECTION control_lock;
#define LOCK() EnterCriticalSection(&control_lock)
#define UNLOCK() LeaveCriticalSection(&control_lock)
#define MAKE_DIR(path) _mkdir(path)
#else
#include <pthread.h>
#include <sys/stat.h>
#include <sys/select.h>
#include <unistd.h>
volatile int g_record_enabled = CAPTURE_AUTO_START;
static pthread_mutex_t control_lock = PTHREAD_MUTEX_INITIALIZER;
#define LOCK() pthread_mutex_lock(&control_lock)
#define UNLOCK() pthread_mutex_unlock(&control_lock)
#define MAKE_DIR(path) mkdir(path, 0777)
#endif

static unsigned long request_generation;
static unsigned long session_number;
static int stdin_closed;

int capture_control_init(void)
{
#ifdef _WIN32
    InitializeCriticalSection(&control_lock);
#endif
    return 0;
}

void capture_control_destroy(void)
{
#ifdef _WIN32
    DeleteCriticalSection(&control_lock);
#endif
}

void capture_start(void)
{
    LOCK();
    g_record_enabled = 1;
    ++request_generation;
    UNLOCK();
}

void capture_stop(void)
{
    LOCK();
    g_record_enabled = 0;
    ++request_generation;
    UNLOCK();
}

void capture_console_poll(void)
{
    int key;
    if (stdin_closed) return;
#ifdef _WIN32
    if (!_kbhit()) return;
    key = _getch();
    if (key == 0 || key == 224) { (void)_getch(); return; }
#else
    fd_set reads;
    struct timeval timeout = {0, 0};
    unsigned char ch;
    ssize_t n;
    FD_ZERO(&reads);
    FD_SET(STDIN_FILENO, &reads);
    if (select(STDIN_FILENO + 1, &reads, NULL, NULL, &timeout) <= 0) return;
    n = read(STDIN_FILENO, &ch, 1);
    if (n <= 0) { stdin_closed = 1; return; }
    key = ch;
#endif
    if (key == 'r' || key == 'R') capture_start();
    if (key == 's' || key == 'S') capture_stop();
}

void capture_writer_init(capture_writer_t *writer)
{
    memset(writer, 0, sizeof(*writer));
    writer->generation = ~0UL;
}

static int write_bytes(FILE *file, const void *data, size_t bytes)
{
    if (fwrite(data, 1, bytes, file) == bytes) return 0;
    if (!errno) errno = EIO;
    return -1;
}

static int write_le32(FILE *file, uint32_t value)
{
    uint8_t b[4];
    b[0] = (uint8_t)value;
    b[1] = (uint8_t)(value >> 8);
    b[2] = (uint8_t)(value >> 16);
    b[3] = (uint8_t)(value >> 24);
    return write_bytes(file, b, sizeof(b));
}

static int flush_file(FILE *file)
{
    if (!file) return 0;
    if (fflush(file) != 0) return -1;
#if CAPTURE_SYNC_EACH_BATCH
#ifdef _WIN32
    return _commit(_fileno(file));
#else
    return fsync(fileno(file));
#endif
#else
    return 0;
#endif
}

int capture_flush(capture_writer_t *writer)
{
    /* Data reaches disk before the corresponding CSV index is committed. */
    if (flush_file(writer->data) < 0) return -1;
    return flush_file(writer->index);
}

int capture_finish(capture_writer_t *writer)
{
    int rc = capture_flush(writer);
    if (writer->data && fclose(writer->data) != 0) rc = -1;
    if (writer->index && fclose(writer->index) != 0) rc = -1;
    if (writer->active)
        printf("[record] CLOSED %s records=%" PRIu64 "\n", writer->directory, writer->records);
    writer->data = writer->index = NULL;
    writer->active = 0;
    writer->have_cycle = 0;
    return rc;
}

static int open_session(capture_writer_t *writer)
{
    char path[600];
    unsigned attempt;
    unsigned long pid;
    time_t now = time(NULL);
#ifdef _WIN32
    pid = GetCurrentProcessId();
#else
    pid = (unsigned long)getpid();
#endif
    if (MAKE_DIR(CAPTURE_DIRECTORY) != 0 && errno != EEXIST) return -1;
    for (attempt = 0; attempt < 100; ++attempt) {
        int n = snprintf(writer->directory, sizeof(writer->directory),
                         "%s/session_%llu_%lu_%lu", CAPTURE_DIRECTORY,
                         (unsigned long long)now, pid, ++session_number);
        if (n < 0 || (size_t)n >= sizeof(writer->directory)) { errno = ENAMETOOLONG; return -1; }
        if (MAKE_DIR(writer->directory) == 0) break;
        if (errno != EEXIST) return -1;
    }
    if (attempt == 100) { errno = EEXIST; return -1; }
    snprintf(path, sizeof(path), "%s/samples.bin", writer->directory);
    writer->data = fopen(path, "wb");
    if (!writer->data) return -1;
    snprintf(path, sizeof(path), "%s/index.csv", writer->directory);
    writer->index = fopen(path, "wb");
    if (!writer->index) goto fail;
    (void)setvbuf(writer->data, NULL, _IOFBF, 1024U * 1024U);
    if (write_bytes(writer->data, "TTPCAP01", 8) < 0 ||
        write_le32(writer->data, 1) < 0 || write_le32(writer->data, 16) < 0)
        goto fail;
    if (fprintf(writer->index,
                "record_no,cluster_cycle,relative_cycle,node_id,sample_count,data_offset\n") < 0)
        goto fail;
    writer->records = 0;
    writer->offset = 16;
    writer->have_cycle = 0;
    writer->active = 1;
    printf("[record] START %s\n", writer->directory);
    return 0;
fail:
    {
        int saved = errno ? errno : EIO;
        (void)capture_finish(writer);
        errno = saved;
        return -1;
    }
}

int capture_sync(capture_writer_t *writer)
{
    unsigned long generation;
    int enabled;
    LOCK();
    enabled = g_record_enabled != 0;
    generation = request_generation;
    UNLOCK();
    if (writer->generation == generation && writer->active == enabled) return 0;
    if (capture_finish(writer) < 0) return -1;
    writer->generation = generation;
    if (enabled) return open_session(writer);
    return 0;
}

int capture_write_entry(capture_writer_t *writer, const fifo_entry_view_t *entry)
{
    uint64_t record_bytes = 16 + (uint64_t)entry->node_count * 8;
    uint32_t i, relative;
    uint8_t converted[4096];
    if (capture_sync(writer) < 0) return -1;
    if (!writer->active) return 0;
    if (writer->have_cycle &&
        (entry->cycle <= writer->last_cycle || entry->cycle - writer->last_cycle != 1)) {
        fprintf(stderr, "[record] DISCONTINUITY expected=%" PRIu64 " received=%" PRIu32 "\n",
                (uint64_t)writer->last_cycle + 1, entry->cycle);
        errno = EINVAL;
        return -1;
    }
    if (!writer->have_cycle) writer->first_cycle = entry->cycle;
    relative = entry->cycle - writer->first_cycle;
    for (i = 0; i < entry->node_count; ++i)
        record_bytes += (uint64_t)entry->nodes[i].count * 4;
    if (record_bytes > UINT32_MAX) { errno = EMSGSIZE; return -1; }
    if (write_le32(writer->data, (uint32_t)record_bytes) < 0 ||
        write_le32(writer->data, entry->cycle) < 0 ||
        write_le32(writer->data, relative) < 0 ||
        write_le32(writer->data, entry->node_count) < 0) return -1;
    writer->offset += 16;
    for (i = 0; i < entry->node_count; ++i) {
        uint32_t j = 0;
        const fifo_node_view_t *node = &entry->nodes[i];
        int64_t signed_id = node->id <= INT32_MAX ? (int64_t)node->id :
                            (int64_t)node->id - (int64_t)4294967296ULL;
        if (write_le32(writer->data, node->id) < 0 ||
            write_le32(writer->data, node->count) < 0) return -1;
        writer->offset += 8;
        if (fprintf(writer->index, "%" PRIu64 ",%" PRIu32 ",%" PRIu32 ",%" PRId64 ",%" PRIu32 ",%" PRIu64 "\n",
                    writer->records + 1, entry->cycle, relative,
                    signed_id,
                    node->count, writer->offset) < 0) return -1;
        while (j < node->count) {
            size_t k, count = node->count - j;
            if (count > sizeof(converted) / 4) count = sizeof(converted) / 4;
            for (k = 0; k < count; ++k) {
                uint32_t value = get_u32(node->samples + ((size_t)j + k) * 4);
                converted[k * 4] = (uint8_t)value;
                converted[k * 4 + 1] = (uint8_t)(value >> 8);
                converted[k * 4 + 2] = (uint8_t)(value >> 16);
                converted[k * 4 + 3] = (uint8_t)(value >> 24);
            }
            if (write_bytes(writer->data, converted, count * 4) < 0) return -1;
            writer->offset += count * 4;
            j += (uint32_t)count;
        }
    }
    writer->last_cycle = entry->cycle;
    writer->have_cycle = 1;
    ++writer->records;
    return 0;
}
