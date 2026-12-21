"""默认宏参数下的独立验收。用法见下方 usage，仅依赖 Python 3 标准库。"""

import csv
from collections import Counter
from decimal import Decimal
import sys

FF = (0xFFFFFFFF,) * 50
ZERO = (0,) * 50
CASES = {"periodic", "aligned_16ms", "once_before", "once_after",
         "once_tx_07", "once_tx_08", "once_rx_07"}


def load(path, batch=False):
    # 扫描所有行的元数据和原子边界，仅保留要逐帧核对的用例。
    cases, names, cuts = {}, set(), Counter()
    with open(path, encoding="utf-8-sig", newline="") as stream:
        for line, r in enumerate(csv.DictReader(stream), 2):
            where = f"{path}:{line} {r['case']} {r['event']}"
            names.add(r["case"])
            event = r["event"]
            t = Decimal(r["time_us"])
            slot = int(t // 1000) % 16
            assert int(r["cluster"]) == t // 16000, where
            assert (int(r["round"]), int(r["slot"])) == (slot // 4, slot), where
            assert event in ("TX_WRITE", "BUS", "RX_READ"), where
            if event == "BUS":
                assert t % 16000 == 4000, where
            words = tuple(int(r[f"w{i:02}"], 16) for i in range(50))
            assert words[::2] == words[1::2], where
            valid = 200 - 4 * words.count(0xFFFFFFFF)
            kind = ("FF" if valid == 0 else "PARTIAL" if valid < 200 else
                    "FULL" if len(set(words)) == 1 else "MIXED")
            assert (int(r["valid_bytes"]), r["kind"]) == (valid, kind), where
            if event == "TX_WRITE":
                assert kind == "FULL", where
            if r["case"].startswith("scan_"):
                _, port, k = r["case"].split("_")
                if int(r["cut_blocks"]) != -1:
                    assert event in ("TX_WRITE", "RX_READ"), where
                    assert int(r["cut_blocks"]) == int(k), where
                    assert (int(r["cpu_wait_ticks"]), int(r["fpga_wait_ticks"])) == (1650, 20), where
                    cuts[port, int(k), event] += 1
                if port == "tx" and event == "BUS" and r["cluster"] in ("5", "25"):
                    # 第 5 周期同值多源，第 25 周期在状态变化时新旧混合。
                    old, new = (7, 8) if r["cluster"] == "5" else (39, 40)
                    assert (int(r["min_tx"]), int(r["max_tx"])) == (old, new), where
                    n = int(k) * 2
                    assert words == (new // 10,) * n + (old // 10,) * (50 - n), where
            if r["case"] in CASES:
                events = cases.setdefault(r["case"], {})
                events.setdefault(event, []).append((t, words))
    if batch:
        assert len(names) == 82, len(names)
        assert cuts == Counter({(port, k, event): 20
                                for k in range(1, 25)
                                for port in ("tx", "rx", "both")
                                for event in ("TX_WRITE", "RX_READ")
                                if port in ("both", event[:2].lower())}), "scan collisions"
    return cases


def check_periodic(events):
    # 发送任务在 0,10,... ms 更新。slot3 在 16k+3.1 ms 取最后一次写。
    writes = [(i * 10000, (i // 10,) * 50) for i in range(160)]
    bus = [(k * 16000 + 4000, ((k * 16000 + 3100) // 100000,) * 50)
           for k in range(100)]
    assert events["TX_WRITE"] == writes, "periodic TX"
    assert events["BUS"] == bus, "periodic bus"
    # 每次到达 slot5 的帧只在紧随的第一个 10 ms 调度点出现一次。
    reads = [(i * 10000, FF) for i in range(160)]
    for t, frame in bus:
        i = (t + 1100 + 9999) // 10000
        reads[i] = (i * 10000, frame)
    assert events["RX_READ"] == reads, "periodic RX"


def check_batch(cases):
    assert CASES <= cases.keys(), f"missing {CASES - cases.keys()}"
    check_periodic(cases["periodic"])
    aligned = cases["aligned_16ms"]
    assert len(aligned["TX_WRITE"]) == 100
    for event, offset in (("BUS", 4000), ("RX_READ", 6000)):
        want = [(t + offset, data) for t, data in aligned["TX_WRITE"]]
        assert aligned[event] == want, f"aligned {event}"

    # 一次写入。发送撞车时先发前缀，接收撞车时先读到新数据的后缀。
    for name, n in (("once_before", 50), ("once_after", 0),
                    ("once_tx_07", 14), ("once_tx_08", 16), ("once_rx_07", 50)):
        events = cases[name]
        assert len(events["TX_WRITE"]) == 1 and events["TX_WRITE"][0][1] == ZERO, name
        first = [ZERO[:n] + FF[n:], FF[:n] + ZERO[n:]]
        for event in ("BUS", "RX_READ"):
            if name == "once_rx_07" and event == "RX_READ":
                first = [FF[:14] + ZERO[14:], ZERO[:14] + FF[14:]]
            data = [frame for _, frame in events[event]]
            assert data == first + [FF] * (len(data) - 2), f"{name} {event}"


if __name__ == "__main__":
    if len(sys.argv) != 3 or not __debug__:
        sys.exit("usage: python3 tests/check_csv.py samples/single.csv samples/batch.csv")
    check_periodic(load(sys.argv[1])["periodic"])
    check_batch(load(sys.argv[2], batch=True))
    print("CSV checks passed")
