#ifndef DEMO_SETTINGS_H
#define DEMO_SETTINGS_H
#define MODBUS_PORT 1502
#define CONTROL_PORT 1503
#define REGISTER_COUNT 10
#define CONFIG_MAX_COUNT 32
#define REPORT_INTERVAL_MS 200
#define PRINT_INTERVAL_MS 700
#define SAMPLE_CYCLES 20
#define POLL_INTERVAL_MS 10
#define CLOSE_DRAIN_MS 2000
/* Default real-device receive format: u32 count + u32 size + entries + CRC. */
#define FIFO_MAX_FRAME_BYTES (16U * 1024U * 1024U)
#define CAPTURE_DIRECTORY "captures"
#define CAPTURE_AUTO_START 1
#define CAPTURE_SYNC_EACH_BATCH 1
#define DEFAULT_SERVER_IP "127.0.0.1"
#endif
