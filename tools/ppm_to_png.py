#!/usr/bin/env python3
"""Losslessly convert this diagnostic's binary RGB PPM captures to PNG."""
import argparse
from pathlib import Path
import struct
import zlib


def convert(source, destination):
    with Path(source).open('rb') as stream:
        assert stream.readline().strip() == b'P6'
        width, height = map(int, stream.readline().split())
        assert stream.readline().strip() == b'255'
        pixels = stream.read()
    assert len(pixels) == width * height * 3
    stride = width * 3
    rows = b''.join(b'\0' + pixels[i:i + stride] for i in range(0, len(pixels), stride))
    compressed = zlib.compress(rows)
    assert zlib.decompress(compressed) == rows

    def chunk(kind, data):
        return (struct.pack('>I', len(data)) + kind + data +
                struct.pack('>I', zlib.crc32(kind + data) & 0xffffffff))

    png = (b'\x89PNG\r\n\x1a\n' +
           chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 2, 0, 0, 0)) +
           chunk(b'IDAT', compressed) + chunk(b'IEND', b''))
    with Path(destination).open('xb') as stream:
        stream.write(png)
    print(f'{destination}: {width}x{height}; RGB samples preserved exactly')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('destination', type=Path)
    args = parser.parse_args()
    convert(args.source, args.destination)
