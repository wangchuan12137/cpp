#!/usr/bin/env python3
"""Real socket/process tests; standard library only, Python 3.8+.

Optional: DEMO_RUNNER=wine DEMO_EXE_SUFFIX=.exe python3 tests/integration.py
The timeouts below belong to the test harness, not the C configuration client.
"""
import contextlib
import os
from pathlib import Path
import select
import shlex
import socket
import struct
import subprocess
import threading
import time
import unittest
import zlib

ROOT = Path(__file__).resolve().parents[1]
LOGS = ROOT / 'logs' / 'integration'
LOGS.mkdir(parents=True, exist_ok=True)
SUFFIX = os.environ.get('DEMO_EXE_SUFFIX', '.exe' if os.name == 'nt' else '')
RUNNER = shlex.split(os.environ.get('DEMO_RUNNER', ''))


def command(name, *args):
    if name == 'demo-client':
        args = ('--legacy-demo',) + args
    return RUNNER + [str(ROOT / 'bin' / (name + SUFFIX))] + list(args)


def exact(sock, length):
    result = b''
    while len(result) < length:
        part = sock.recv(length - len(result))
        if not part:
            raise EOFError('truncated TCP stream')
        result += part
    return result


def custom(kind, seq, payload):
    frame = struct.pack('>HBBHHI', 0xa55a, 1, kind, len(payload), 0, seq) + payload
    return frame + struct.pack('>I', zlib.crc32(frame))


def read_custom(sock):
    header = exact(sock, 12)
    magic, version, kind, length, reserved, seq = struct.unpack('>HBBHHI', header)
    assert (magic, version, reserved) == (0xa55a, 1, 0)
    assert length <= 256
    body = exact(sock, length + 4)
    assert struct.unpack('>I', body[-4:])[0] == zlib.crc32(header + body[:-4])
    return kind, seq, body[:-4]


def configuration(bad_sum=False):
    values = [10, 20, 30, 40, 50]
    return custom(1, 1, struct.pack('>H5HI', 5, *values, sum(values) + int(bad_sum)))


def mbap(tid, pdu, protocol=0):
    return struct.pack('>HHHB', tid, protocol, len(pdu) + 1, 1) + pdu


def read_mb(sock):
    head = exact(sock, 7)
    tid, protocol, size, slave = struct.unpack('>HHHB', head)
    assert protocol == 0 and slave == 1 and 2 <= size <= 254
    return tid, exact(sock, size - 1)


class RunningServer:
    number = 0

    def __init__(self, name='demo-server', ip='127.0.0.1'):
        RunningServer.number += 1
        self.path = LOGS / ('%02d-%s.log' % (self.number, name))
        self.file = self.path.open('wb')
        args = (ip,) if name == 'demo-server' else ('tcp', ip)
        self.process = subprocess.Popen(command(name, *args), cwd=str(ROOT),
                                        stdout=self.file, stderr=subprocess.STDOUT)
        self.ip = ip
        deadline = time.monotonic() + 15
        if name == 'demo-server':
            while 'READY' not in self.text:
                if self.process.poll() is not None or time.monotonic() >= deadline:
                    self.close()
                    raise RuntimeError('Server did not become ready:\n' + self.text)
                time.sleep(.02)
        else:
            time.sleep(.3)

    @property
    def text(self):
        return self.path.read_text(errors='replace')

    def connect(self):
        mb = socket.create_connection((self.ip, 1502), timeout=3)
        control = socket.create_connection((self.ip, 1503), timeout=3)
        return mb, control

    def wait(self, expected=0, timeout=5):
        code = self.process.wait(timeout=timeout)
        if (expected == 0 and code != 0) or (expected != 0 and code == 0):
            raise AssertionError('Unexpected server exit %d:\n%s' % (code, self.text))
        return code

    def close(self):
        if self.process.poll() is None:
            self.process.terminate()
            try:
                self.process.wait(timeout=3)
            except subprocess.TimeoutExpired:
                self.process.kill()
                self.process.wait(timeout=3)
        self.file.close()

    def __enter__(self):
        return self

    def __exit__(self, *args):
        self.close()


class Relay:
    """Split responses and batch three samples, for end-to-end client parsing."""
    def __init__(self, port):
        self.port = port
        self.listener = socket.socket()
        self.listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.listener.bind(('127.0.0.1', port))
        self.listener.listen(1)
        self.listener.settimeout(12)
        self.error = None
        self.thread = threading.Thread(target=self.run, daemon=True)
        self.thread.start()

    def run(self):
        try:
            with self.listener:
                client, _ = self.listener.accept()
            with client, socket.create_connection(('127.0.0.2', self.port), timeout=3) as server:
                server.settimeout(8)
                client.settimeout(8)
                buffered, batch, count = b'', b'', 0
                while True:
                    ready, _, _ = select.select([client, server], [], [], 8)
                    if not ready:
                        raise TimeoutError('relay idle')
                    for source in ready:
                        target = server if source is client else client
                        data = source.recv(8192)
                        if not data:
                            if source is server and batch:
                                client.sendall(batch)
                            target.shutdown(socket.SHUT_WR)
                            return
                        if source is client:
                            # Both request channels can be fragmented too.
                            for start in range(0, len(data), 3):
                                target.sendall(data[start:start + 3])
                            continue
                        if self.port == 1502:
                            for byte in data:
                                client.sendall(bytes([byte]))
                            continue
                        buffered += data
                        while len(buffered) >= 12:
                            size = 16 + struct.unpack_from('>H', buffered, 4)[0]
                            if len(buffered) < size:
                                break
                            frame, buffered = buffered[:size], buffered[size:]
                            if frame[3] == 2:
                                for byte in frame:
                                    client.sendall(bytes([byte]))
                                    time.sleep(.001)
                            else:
                                batch += frame
                                count += int(frame[3] == 3)
                                if count == 3 or frame[3] == 4:
                                    client.sendall(batch)
                                    batch, count = b'', 0
        except Exception as error:
            self.error = error

    def join(self):
        self.thread.join(timeout=5)
        if self.thread.is_alive():
            raise AssertionError('relay did not exit')
        if self.error:
            raise self.error


class DemoTests(unittest.TestCase):
    def run_client(self, label):
        result = subprocess.run(command('demo-client', '127.0.0.1'), cwd=str(ROOT),
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=16)
        text = result.stdout.decode(errors='replace')
        (LOGS / (label + '-client.log')).write_text(text, encoding='utf-8')
        self.assertEqual(result.returncode, 0, text)
        self.assertIn('CONFIG PASS', text)
        self.assertIn('MODBUS PASS', text)
        self.assertIn('received=20 latest=20', text)
        self.assertEqual(text.count('write='), 10)
        self.assertIn('overwritten_since_print=', text)
        self.assertLess(text.count('[business]'), 20)
        return text

    def test_01_complete_client_server(self):
        with RunningServer() as server:
            self.run_client('normal')
            server.wait()
            self.assertEqual(server.text.count('Report seq='), 20)
            self.assertIn('Config attempt=1 count=5 status=1', server.text)
            self.assertIn('Config attempt=2 count=5 status=0', server.text)

    def test_02_upstream_local_suite(self):
        if os.environ.get('DEMO_SKIP_UPSTREAM'):
            self.skipTest('explicitly excluded by test invocation')
        with RunningServer('unit-test-server') as server:
            result = subprocess.run(command('unit-test-client', 'tcp', '127.0.0.1'),
                                    stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                    cwd=str(ROOT), timeout=45)
            text = result.stdout.decode(errors='replace')
            (LOGS / 'upstream-client.log').write_text(text, encoding='utf-8')
            self.assertEqual(result.returncode, 0, text[-6000:])
            self.assertIn('ALL TESTS PASS WITH SUCCESS', text)
            self.assertIn('External connection timeout: SKIP', text)
            server.wait()

    def test_03_real_client_through_fragmenting_batching_proxy(self):
        with RunningServer(ip='127.0.0.2') as server:
            relays = [Relay(1502), Relay(1503)]
            self.run_client('fragmented-and-batched')
            for relay in relays:
                relay.join()
            server.wait()

    def test_04_server_coalescing_partial_modbus_and_periodic_reports(self):
        with RunningServer() as server:
            mb, control = server.connect()
            with mb, control:
                # Two complete configurations in one send: server must parse both.
                frame = configuration()
                control.sendall(frame + frame)
                self.assertEqual(struct.unpack('>HHI', read_custom(control)[2]), (5, 1, 150))
                self.assertEqual(struct.unpack('>HHI', read_custom(control)[2]), (5, 0, 150))
                values = list(range(300, 310))
                write = mbap(1, b'\x10' + struct.pack('>HHB10H', 0, 10, 20, *values))
                read = mbap(2, b'\x03' + struct.pack('>HH', 0, 10))
                single = mbap(3, b'\x06' + struct.pack('>HH', 9, 999))
                combined = write + read + single
                for start in range(0, len(combined), 7):
                    mb.sendall(combined[start:start + 7])
                self.assertEqual(read_mb(mb), (1, b'\x10\x00\x00\x00\x0a'))
                self.assertEqual(read_mb(mb), (2, b'\x03\x14' + struct.pack('>10H', *values)))
                self.assertEqual(read_mb(mb), (3, b'\x06\x00\x09\x03\xe7'))
                partial = mbap(4, b'\x03\x00\x09\x00\x01')
                mb.sendall(partial[:8])
                samples = []
                for _ in range(2):
                    kind, seq, payload = read_custom(control)
                    self.assertEqual(kind, 3)
                    samples.append(seq)
                # Timer has advanced with an incomplete Modbus request pending.
                mb.sendall(partial[8:])
                self.assertEqual(read_mb(mb), (4, b'\x03\x02\x03\xe7'))
                while True:
                    kind, seq, payload = read_custom(control)
                    if kind == 4:
                        self.assertEqual((seq, struct.unpack('>I', payload)[0]), (20, 20))
                        break
                    self.assertEqual(kind, 3)
                    self.assertEqual(struct.unpack('>I', payload[:4])[0], seq)
                    samples.append(seq)
                self.assertEqual(samples, list(range(1, 21)))
                self.assertEqual(control.recv(1), b'')
            server.wait()

    def test_05_remote_exception_matrix_and_recovery(self):
        cases = [
            (b'\x03\x00\x0a\x00\x01', 2),
            (b'\x03\x00\x09\x00\x02', 2),
            (b'\x03\x00\x00\x00\x00', 3),
            (b'\x03\x00\x00\x00\x7e', 3),
            (b'\x03', 3),
            (b'\x06\x00\x0a\x00\x01', 2),
            (b'\x10\x00\x00\x00\x00\x00', 3),
            (b'\x10\x00\x09\x00\x02\x04\x00\x01\x00\x02', 2),
            (b'\x10\x00\x00\x00\x02\x02\x00\x01', 3),
            # 124 data words would exceed the 260-byte ADU limit. Supply a
            # bounded but invalid quantity/byte-count pair to test exception 3.
            (b'\x10\x00\x00\x00\x7c\x00', 3),
            (b'\x41', 1),
        ]
        with RunningServer() as server:
            mb, control = server.connect()
            with mb, control:
                mb.sendall(b''.join(mbap(i, pdu) for i, (pdu, _) in enumerate(cases, 1)))
                for i, (pdu, code) in enumerate(cases, 1):
                    self.assertEqual(read_mb(mb), (i, bytes([pdu[0] | 0x80, code])))
                mb.sendall(mbap(80, b'\x03\x00\x00\x00\x0a'))
                self.assertEqual(read_mb(mb), (80, b'\x03\x14' + bytes(20)))
            server.wait(expected=1)

    def test_06_bad_configuration_checksum_not_applied(self):
        with RunningServer() as server:
            mb, control = server.connect()
            with mb, control:
                frame = configuration(bad_sum=True)
                control.sendall(frame)
                self.assertEqual(struct.unpack('>HHI', read_custom(control)[2]), (5, 1, 150))
                control.sendall(frame)
                self.assertEqual(struct.unpack('>HHI', read_custom(control)[2]), (5, 2, 150))
            server.wait(expected=1)
            self.assertNotIn('Applied configuration', server.text)

    def test_07_changed_retry_not_applied(self):
        with RunningServer() as server:
            mb, control = server.connect()
            with mb, control:
                control.sendall(configuration())
                read_custom(control)
                control.sendall(configuration(bad_sum=True))
                self.assertEqual(struct.unpack('>HHI', read_custom(control)[2])[1], 3)
            server.wait(expected=1)
            self.assertNotIn('Applied configuration', server.text)

    def bad_stream(self, index, data, reset=False):
        with RunningServer() as server:
            mb, control = server.connect()
            sockets = [mb, control]
            try:
                target = sockets[index]
                if data:
                    target.sendall(data)
                if reset:
                    linger_format = 'HH' if os.name == 'nt' else 'ii'
                    target.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER,
                                      struct.pack(linger_format, 1, 0))
                    target.close()
                else:
                    target.shutdown(socket.SHUT_WR)
                server.wait(expected=1)
            finally:
                for sock in sockets:
                    sock.close()

    def test_08_bad_custom_crc(self):
        frame = bytearray(configuration())
        frame[-1] ^= 1
        self.bad_stream(1, frame)

    def test_09_truncated_custom_frame(self):
        self.bad_stream(1, configuration()[:15])

    def test_10_truncated_modbus_frame(self):
        self.bad_stream(0, mbap(1, b'\x03\x00\x00\x00\x01')[:9])

    def test_11_invalid_mbap_length(self):
        self.bad_stream(0, struct.pack('>HHH', 1, 0, 65535))

    def test_12_invalid_mbap_protocol(self):
        self.bad_stream(0, mbap(1, b'\x03\x00\x00\x00\x01', protocol=1))

    def test_13_disconnect_modbus(self):
        self.bad_stream(0, b'')

    def test_14_disconnect_control(self):
        self.bad_stream(1, b'')

    def test_15_control_reset(self):
        self.bad_stream(1, b'', reset=True)

    def test_16_client_detects_configuration_disconnect(self):
        ready = threading.Event()
        errors = []

        def fake_server():
            try:
                with socket.socket() as ml, socket.socket() as cl:
                    for listener, port in [(ml, 1502), (cl, 1503)]:
                        listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
                        listener.bind(('127.0.0.1', port))
                        listener.listen(1)
                        listener.settimeout(8)
                    ready.set()
                    mb, _ = ml.accept()
                    control, _ = cl.accept()
                    with mb, control:
                        read_custom(control)
                        # Header is valid, payload is incomplete, then peer EOF.
                        control.sendall(custom(2, 1, struct.pack('>HHI', 5, 1, 150))[:15])
            except Exception as error:
                errors.append(error)
                ready.set()

        thread = threading.Thread(target=fake_server, daemon=True)
        thread.start()
        self.assertTrue(ready.wait(timeout=8))
        if errors:
            raise errors[0]
        result = subprocess.run(command('demo-client', '127.0.0.1'),
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=10)
        self.assertNotEqual(result.returncode, 0, result.stdout.decode(errors='replace'))
        thread.join(timeout=3)
        self.assertFalse(thread.is_alive())
        if errors:
            raise errors[0]


if __name__ == '__main__':
    unittest.main(verbosity=2)
