/* 默认周期、16 ms 对照和单帧试验共 10 组，另外扫描每个内部切分点。 */
enum { MAX_RUNS = 11 + 3 * (BLOCKS - 1) };

static Tick ns_ticks(uint64_t ns) { return (ns * TICKS_US + 500) / 1000; }

static Config scenario(const char *name, Tick period, Tick tx, Tick rx, uint64_t limit)
{
    Config c = {.clusters = TEST_CLUSTERS, .change = STATE_CHANGE_TASKS,
                .tx_period = period, .rx_period = period,
                .tx_start = tx, .rx_start = rx, .limit = limit};
    snprintf(c.name, sizeof c.name, "%s", name);
    return c;
}

static size_t build_cases(Run runs[], bool batch, unsigned inject)
{
    const Tick period = (Tick)TASK_PERIOD_US * TICKS_US;
    const Tick safe_rx = 6 * SLOT_TIME;
    const Tick tx7 = before_dma(TX_AT, 7), rx7 = before_dma(RX_AT, 7);
    size_t n = 0;
    Config base = scenario("periodic", period, ns_ticks(TX_PHASE_NS),
                           ns_ticks(RX_PHASE_NS), TX_WRITE_LIMIT);
    if (inject) {
        runs[n].cfg = base;
        strcpy(runs[n].cfg.name, "injected");
        runs[n++].cfg.inject = inject;
    }
    if (!inject || batch) runs[n++].cfg = base;
    if (!batch) return n;

    runs[n++].cfg = scenario("aligned_16ms", CYCLE, 0, safe_rx, 0);
    runs[n++].cfg = scenario("tx_16ms", CYCLE, tx7, safe_rx, 0);
    runs[n++].cfg = scenario("rx_16ms", CYCLE, 0, rx7, 0);
    runs[n++].cfg = scenario("both_16ms", CYCLE, tx7, rx7, 0);
    runs[n++].cfg = scenario("once_before", CYCLE, TX_AT - BLOCKS * CPU_BLOCK - 1, safe_rx, 1);
    runs[n++].cfg = scenario("once_after", CYCLE, TX_AT + DMA_TIME + 1, safe_rx, 1);
    runs[n++].cfg = scenario("once_tx_07", CYCLE, tx7, safe_rx, 1);
    runs[n++].cfg = scenario("once_tx_08", CYCLE, before_dma(TX_AT, 8), safe_rx, 1);
    runs[n++].cfg = scenario("once_rx_07", 10 * SLOT_TIME, 0, rx7, 1);

    for (unsigned k = 1; k < BLOCKS; ++k) {
        const Tick tx = before_dma(TX_AT, k) % period;
        const Tick rx = before_dma(RX_AT, k) % period;
        char name[32];
        snprintf(name, sizeof name, "scan_tx_%02u", k);
        runs[n++].cfg = scenario(name, period, tx, 0, 0);
        snprintf(name, sizeof name, "scan_rx_%02u", k);
        runs[n++].cfg = scenario(name, period, 0, rx, 0);
        snprintf(name, sizeof name, "scan_both_%02u", k);
        runs[n++].cfg = scenario(name, period, tx, rx, 0);
    }
    return n;
}
