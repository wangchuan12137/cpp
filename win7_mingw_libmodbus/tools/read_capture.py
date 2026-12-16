#!/usr/bin/env python3
"""Validate/read TTPCAP01 files; optionally export all values to CSV (Python 3.8+)."""
import argparse
import csv
from pathlib import Path
import struct
import sys


def read_records(path):
    with path.open('rb') as source:
        if source.read(16) != b'TTPCAP01' + struct.pack('<II', 1, 16):
            raise ValueError('invalid capture header')
        while True:
            header = source.read(16)
            if not header:
                return
            if len(header) != 16:
                raise ValueError('truncated record header')
            size, cycle, relative, node_count = struct.unpack('<IIII', header)
            if not 16 <= size <= 32 * 1024 * 1024 or not 1 <= node_count <= 256:
                raise ValueError('invalid record size/node count')
            data = source.read(size - 16)
            if len(data) != size - 16:
                raise ValueError('truncated record body')
            nodes, offset = [], 0
            for _ in range(node_count):
                if offset + 8 > len(data):
                    raise ValueError('truncated node header')
                node_id, count = struct.unpack_from('<iI', data, offset)
                offset += 8
                if count > (len(data) - offset) // 4:
                    raise ValueError('node samples exceed record')
                nodes.append((node_id, memoryview(data)[offset:offset + count * 4]))
                offset += count * 4
            if offset != len(data):
                raise ValueError('extra bytes in record')
            yield cycle, relative, nodes


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture', type=Path, help='session directory or samples.bin')
    parser.add_argument('--export-csv', type=Path)
    args = parser.parse_args()
    path = args.capture / 'samples.bin' if args.capture.is_dir() else args.capture
    output = None
    try:
        if args.export_csv:
            output = args.export_csv.open('w', newline='', encoding='utf-8')
            writer = csv.writer(output)
            writer.writerow(['cluster_cycle', 'relative_cycle', 'node_id', 'sample_index', 'value'])
        records = samples = 0
        for cycle, relative, nodes in read_records(path):
            if relative != records:
                raise ValueError('non-contiguous relative cycle')
            for node_id, values in nodes:
                samples += len(values) // 4
                if output:
                    for i, (value,) in enumerate(struct.iter_unpack('<i', values)):
                        writer.writerow([cycle, relative, node_id, i, value])
            records += 1
        print('records=%d samples=%d' % (records, samples))
        return 0
    except (OSError, ValueError) as error:
        print(str(error), file=sys.stderr)
        return 1
    finally:
        if output:
            output.close()


if __name__ == '__main__':
    sys.exit(main())
