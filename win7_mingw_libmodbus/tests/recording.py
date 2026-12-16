#!/usr/bin/env python3
"""Actual TCP peer + actual client process + decoded on-disk record assertions."""
import csv
import os
from pathlib import Path
import socket
import struct
import subprocess
import sys
import tempfile
import time
import unittest
import zlib

ROOT = Path(__file__).resolve().parents[1]
CLIENT = Path(os.environ.get('RECORDING_CLIENT', ROOT / 'bin/demo-client'))


def entry(cycle, nodes):
    return (struct.pack('>II', cycle, len(nodes)) +
            b''.join(struct.pack('>i', node) for node, _ in nodes) +
            b''.join(struct.pack('>I', len(values)) for _, values in nodes) +
            b''.join(struct.pack('>' + 'i' * len(values), *values) for _, values in nodes))


def batch(entries):
    assert entries and len(set(map(len, entries))) == 1
    data = struct.pack('>II', len(entries), len(entries[0])) + b''.join(entries)
    return data + struct.pack('>I', zlib.crc32(data))


def read_capture(directory):
    data = (directory / 'samples.bin').read_bytes()
    assert data[:8] == b'TTPCAP01'
    assert struct.unpack_from('<II', data, 8) == (1, 16)
    records, offset = [], 16
    while offset < len(data):
        size, cycle, relative, count = struct.unpack_from('<IIII', data, offset)
        end = offset + size
        offset += 16
        nodes = []
        for _ in range(count):
            node, capacity = struct.unpack_from('<iI', data, offset)
            offset += 8
            values = list(struct.unpack_from('<' + 'i' * capacity, data, offset))
            nodes.append((node, values))
            offset += capacity * 4
        assert offset == end
        records.append((cycle, relative, nodes))
    with (directory / 'index.csv').open(newline='') as f:
        rows = list(csv.DictReader(f))
    assert len(rows) == sum(len(r[2]) for r in records)
    for row in rows:
        rec = records[int(row['record_no']) - 1]
        assert int(row['cluster_cycle']) == rec[0]
        assert int(row['relative_cycle']) == rec[1]
        node, values = next(n for n in rec[2] if n[0] == int(row['node_id']))
        disk_values = list(struct.unpack_from('<' + 'i' * len(values), data, int(row['data_offset'])))
        assert disk_values == values and int(row['sample_count']) == len(values)
    return records


class Peer:
    def __enter__(self):
        self.temp = tempfile.TemporaryDirectory()
        self.path = Path(self.temp.name)
        listeners = []
        for port in (1502, 1503):
            listener = socket.socket()
            listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            listener.bind(('127.0.0.1', port))
            listener.listen(1)
            listener.settimeout(5)
            listeners.append(listener)
        self.log = (self.path / 'client.log').open('wb')
        self.process = subprocess.Popen([str(CLIENT), '127.0.0.1'], cwd=self.path,
                                        stdin=subprocess.PIPE, stdout=self.log, stderr=subprocess.STDOUT)
        self.mb, _ = listeners[0].accept()
        self.tcp, _ = listeners[1].accept()
        for listener in listeners:
            listener.close()
        self.wait_text('[record] START')
        return self

    def text(self):
        return (self.path / 'client.log').read_text(errors='replace')

    def wait_text(self, text, count=1):
        deadline = time.monotonic() + 10
        while self.text().count(text) < count:
            if self.process.poll() is not None or time.monotonic() > deadline:
                raise AssertionError(self.text())
            time.sleep(.01)

    def command(self, text):
        self.process.stdin.write(text.encode())
        self.process.stdin.flush()

    def finish(self, good=True):
        self.tcp.shutdown(socket.SHUT_WR)
        code = self.process.wait(timeout=15)
        assert (code == 0) == good, self.text()
        return [read_capture(d) for d in sorted((self.path / 'captures').iterdir())]

    def __exit__(self, *args):
        if self.process.poll() is None:
            self.process.kill()
        self.process.wait()
        self.process.stdin.close()
        self.mb.close()
        self.tcp.close()
        self.log.close()
        self.temp.cleanup()


class RecordingTests(unittest.TestCase):
    def test_export_tool(self):
        with Peer() as p:
            p.tcp.sendall(batch([entry(123, [(-7, [-2147483648, -1, 0, 2147483647])])]))
            p.wait_text('received=1')
            p.finish()
            directory = next((p.path / 'captures').iterdir())
            output = p.path / 'values.csv'
            result = subprocess.run([sys.executable, str(ROOT / 'tools/read_capture.py'),
                                     str(directory), '--export-csv', str(output)],
                                    capture_output=True, text=True, timeout=5)
            self.assertEqual(result.returncode, 0, result.stderr)
            with output.open(newline='') as f:
                rows = list(csv.DictReader(f))
            self.assertEqual([int(r['value']) for r in rows], [-2147483648, -1, 0, 2147483647])
            self.assertTrue(all(r['cluster_cycle'] == '123' and r['node_id'] == '-7' for r in rows))

    def test_fragmentation_gluing_and_signed_data(self):
        nodes = [(2, [-2147483648, -1, 0, 2147483647]), (-7, []), (9, [123])]
        frames = batch([entry(500, nodes), entry(501, nodes)]) + batch([entry(502, [(1, [4, 5])])])
        with Peer() as p:
            # Includes a frame split across the middle of the u32 header.
            for a, b in [(0, 1), (1, 3), (3, 7), (7, 13), (13, len(frames))]:
                p.tcp.sendall(frames[a:b])
                time.sleep(.02)
            p.wait_text('received=3')
            records = p.finish()[0]
            self.assertEqual(records, [(500, 0, nodes), (501, 1, nodes), (502, 2, [(1, [4, 5])])])

    def test_106_large_entries(self):
        values = list(range(16384))
        nodes = [(7, values)]
        frame = batch([entry(1000 + i, nodes) for i in range(106)])
        with Peer() as p:
            for start in range(0, len(frame), 31789):
                p.tcp.sendall(frame[start:start + 31789])
            p.wait_text('received=106')
            records = p.finish()[0]
            self.assertEqual(len(records), 106)
            self.assertEqual(records[-1], (1105, 105, nodes))

    def test_stop_restart_and_partial_frame(self):
        with Peer() as p:
            p.tcp.sendall(batch([entry(10, [(1, [10])])]))
            p.wait_text('received=1')
            p.command('s')
            p.wait_text('[record] CLOSED')
            # Stop continues to receive and validate these groups without saving.
            p.tcp.sendall(batch([entry(50, [(1, [50])])]))
            p.wait_text('received=2')
            frame = batch([entry(900, [(1, [900])])])
            p.tcp.sendall(frame[:5])
            p.command('r')
            p.wait_text('[record] START', 2)
            p.tcp.sendall(frame[5:])
            p.wait_text('received=3')
            # Repeated start is a new session, even without an intermediate stop.
            p.command('r')
            p.wait_text('[record] START', 3)
            p.tcp.sendall(batch([entry(2000, [(1, [2])])]))
            p.wait_text('received=4')
            records = p.finish()
            self.assertEqual([r[0][0] for r in records], [10, 900, 2000])
            self.assertTrue(all(len(r) == 1 and r[0][1] == 0 for r in records))

    def test_crc_failure_not_recorded(self):
        frame = bytearray(batch([entry(1, [(1, [2])])]))
        frame[-1] ^= 1
        with Peer() as p:
            p.tcp.sendall(frame)
            self.assertEqual(p.finish(good=False), [[]])

    def test_truncated_frame_not_recorded(self):
        with Peer() as p:
            p.tcp.sendall(batch([entry(1, [(1, [2])])])[:-1])
            self.assertEqual(p.finish(good=False), [[]])
            self.assertIn('truncated', p.text())

    def test_gap_and_duplicate_are_errors(self):
        for second in (5, 7):
            with self.subTest(second=second), Peer() as p:
                p.tcp.sendall(batch([entry(5, [(1, [2])]), entry(second, [(1, [3])])]))
                records = p.finish(good=False)
                self.assertEqual(len(records[0]), 1)
                self.assertIn('DISCONTINUITY', p.text())

    def test_length_overflow_and_bad_layout(self):
        malformed = [struct.pack('>II', 0xffffffff, 0xfffffffc),
                     struct.pack('>II', 0, 16)]
        broken = bytearray(entry(1, [(1, [2])]))
        struct.pack_into('>I', broken, 12, 500000)  # capacity larger than record
        malformed.append(batch([broken]))
        malformed.append(batch([entry(1, [(2, [1])]), broken]))
        malformed.append(batch([entry(1, [(2, [1]), (2, [3])])]))
        for frame in malformed:
            with self.subTest(frame=frame[:8]), Peer() as p:
                p.tcp.sendall(frame)
                self.assertEqual(p.finish(good=False), [[]])

    def test_reset_is_error(self):
        with Peer() as p:
            p.tcp.sendall(batch([entry(1, [(1, [2])])]))
            p.wait_text('received=1')
            p.tcp.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack('ii', 1, 0))
            p.tcp.close()
            code = p.process.wait(timeout=10)
            self.assertNotEqual(code, 0, p.text())
            self.assertEqual(len(read_capture(next((p.path / 'captures').iterdir()))), 1)


if __name__ == '__main__':
    unittest.main(verbosity=2)
