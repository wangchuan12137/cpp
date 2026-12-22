"""默认宏参数下的独立验收。用法见下方 usage，仅依赖 Python 3 标准库。"""

import csv
from collections import Counter
from decimal import Decimal
from itertools import groupby
from pathlib import Path
import sys
import traceback

FF = (0xFFFFFFFF,) * 50
ZERO = (0,) * 50
CASES = {"injected", "periodic", "aligned_16ms", "once_before", "once_after",
         "once_tx_07", "once_tx_08", "once_rx_07"}


def runs(seq):
    return " ".join(f"({v:08X},{v:08X})*{len(list(items))}" for v, items in groupby(seq))


def check_atomic(path, reads):
    # 用每次原始读数重建每组的有效序列、连续性与游程。
    expected = {(name, k) for name in reads for k in range(25)}
    with path.open(encoding="utf-8", newline="") as stream:
        for row in csv.DictReader(stream):
            name, k = row["case"], int(row["group"])
            where = (name, k)
            expected.remove(where)
            raw = [frame[2*k] for frame in reads[name]]
            valid = [v for v in raw if v != 0xFFFFFFFF]
            diffs = [b-a for a, b in zip(valid, valid[1:])]
            assert row["raw_runs"] == runs(raw) and row["valid_runs"] == runs(valid), where
            assert (row["word_a"], row["word_b"]) == (f"w{2*k:02}", f"w{2*k+1:02}"), where
            metrics = dict(reads=len(raw), valid=len(valid), ff=len(raw)-len(valid), torn=0,
                           repeats=diffs.count(0), plus_one=diffs.count(1),
                           gaps=sum(d>1 for d in diffs), skipped=sum(max(0, d-1) for d in diffs),
                           backwards=sum(d<0 for d in diffs))
            for key, value in metrics.items():
                assert int(row[key]) == value, (where, key)
            assert row["first"] == (str(valid[0]) if valid else ""), where
            assert row["last"] == (str(valid[-1]) if valid else ""), where
            result = ("NO_DATA" if not valid else "FAIL" if set(diffs)-{0, 1}
                      else "PASS" if 1 in diffs else "NO_CHANGE")
            assert row["result"] == result, where
            if name == "injected":
                assert sorted(set(valid)) == list(range(16)) and result == "PASS", where
    assert not expected, expected


def load(path, batch=False):
    # 扫描所有行的元数据和原子边界，仅保留要逐帧核对的用例。
    cases, names, cuts = {}, set(), Counter()
    reads, injections, kinds = {}, [], Counter()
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
            if event == "RX_READ":
                reads.setdefault(r["case"], []).append(words)
            if r["case"] == "injected" and event != "BUS":
                idx, start = int(r["index"]), int(r["start_tick"])
                release = idx * 10000 * 1320
                assert int(r["release_tick"]) == release, where
                assert start - release == int(r["inject_delay_ticks"]) >= 0, where
                assert int(r["end_tick"]) <= release + 10000 * 1320, where
                if event == "RX_READ":
                    kinds[kind] += 1
                    if idx == 3:
                        assert words == ZERO[:14] + FF[14:], where
                    if idx == 41:
                        assert words == (4,)*46 + (3,)*4, where
                if int(r["target_cut"]):
                    n = len(injections)
                    k = 1 + (6 + 5*n) % 24
                    assert int(r["cluster"]) == 1 + 3*n, where
                    assert event == ("TX_WRITE" if n%2 == 0 else "RX_READ"), where
                    dma_us = (1 + 3*n)*16000 + (3100 if n%2 == 0 else 5100)
                    assert start == dma_us * 1320 - k * 40 + 20, where
                    assert int(r["target_cut"]) == int(r["cut_blocks"]) == k, where
                    injections.append(k)
                else:
                    assert start == release, where
            else:
                assert int(r["target_cut"]) == int(r["inject_delay_ticks"]) == 0, where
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
    assert kinds == Counter(FULL=74, FF=51, PARTIAL=32, MIXED=3), kinds
    assert len(injections) == 33 and set(injections) == set(range(1, 25))
    path = Path(path)
    check_atomic(path.with_name(path.stem + "_atomic.csv"), reads)
    if batch:
        assert len(names) == 83, len(names)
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
    with open("check_csv.log", "w", encoding="utf-8") as log:
        try:
            if len(sys.argv) != 3 or not __debug__:
                raise ValueError("usage: python3 tests/check_csv.py single.csv batch.csv")
            single = load(sys.argv[1])
            batch = load(sys.argv[2], batch=True)
            assert single["injected"] == batch["injected"]
            check_batch(batch)
            log.write("PASS: default single/batch traces, arbitration and all 25 groups per case.\n")
        except Exception:
            traceback.print_exc(file=log)
            sys.exit(1)
