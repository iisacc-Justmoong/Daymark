"""Check the actual macOS ICNS pixels without launching the application."""

from pathlib import Path
import struct
import sys
import unittest
import zlib

BUILD = Path(sys.argv.pop(1)).resolve()


def png_pixels(data):
    """Decode 8-bit RGB/RGBA PNGs; reject unsupported or malformed inputs."""
    if data[:8] != b'\x89PNG\r\n\x1a\n':
        raise ValueError('not a PNG')
    compressed = bytearray()
    offset = 8
    while offset < len(data):
        length, kind = struct.unpack('>I4s', data[offset:offset + 8])
        chunk = data[offset + 8:offset + 8 + length]
        if kind == b'IHDR':
            width, height, depth, color, compression, filtering, interlace = struct.unpack('>IIBBBBB', chunk)
            if depth != 8 or color not in (2, 6) or (compression, filtering, interlace) != (0, 0, 0):
                raise ValueError('unsupported PNG format')
        elif kind == b'IDAT':
            compressed.extend(chunk)
        offset += length + 12
    channels = 4 if color == 6 else 3
    stride = width * channels
    raw = zlib.decompress(compressed)
    if len(raw) != height * (stride + 1):
        raise ValueError('invalid PNG payload')
    previous = bytearray(stride)
    rows = []
    for y in range(height):
        start = y * (stride + 1)
        method = raw[start]
        row = bytearray(raw[start + 1:start + stride + 1])
        for i in range(stride):
            left = row[i - channels] if i >= channels else 0
            above = previous[i]
            upper_left = previous[i - channels] if i >= channels else 0
            if method == 1:
                predictor = left
            elif method == 2:
                predictor = above
            elif method == 3:
                predictor = (left + above) // 2
            elif method == 4:
                p = left + above - upper_left
                distances = (abs(p - left), abs(p - above), abs(p - upper_left))
                predictor = (left, above, upper_left)[distances.index(min(distances))]
            elif method == 0:
                predictor = 0
            else:
                raise ValueError('unsupported PNG filter')
            row[i] = (row[i] + predictor) & 255
        rows.append(row)
        previous = row
    return width, height, channels, b''.join(rows)


def icns_representations(path):
    """Return ICNS payloads by type, checking the complete container bounds."""
    data = path.read_bytes()
    if data[:4] != b'icns' or struct.unpack('>I', data[4:8])[0] != len(data):
        raise ValueError('invalid ICNS container')
    result = {}
    offset = 8
    while offset < len(data):
        kind, length = struct.unpack('>4sI', data[offset:offset + 8])
        if length < 8 or offset + length > len(data):
            raise ValueError('invalid ICNS representation')
        result[kind] = data[offset + 8:offset + length]
        offset += length
    return result


class IconShapeTests(unittest.TestCase):
    def assert_shape(self, data, expected_size):
        """Verify both the padding and curved cutout at a particular size."""
        width, height, channels, pixels = png_pixels(data)
        self.assertEqual((width, height, channels), (expected_size, expected_size, 4))

        def alpha(x, y):
            return pixels[(int(y * height) * width + int(x * width)) * channels + 3]

        for x, y in ((0.01, 0.01), (0.05, 0.5), (0.12, 0.12)):
            self.assertEqual(alpha(x, y), 0, (expected_size, x, y))
        for x, y in ((0.5, 0.5), (0.5, 0.15), (0.15, 0.5)):
            self.assertGreater(alpha(x, y), 240, (expected_size, x, y))

    def test_iconset(self):
        """The source representations must retain the mask at every size."""
        iconset = BUILD / 'generated/Daymark.iconset'
        for size in (16, 32, 128, 256, 512):
            for scale in (1, 2):
                name = f'icon_{size}x{size}{"@2x" if scale == 2 else ""}.png'
                with self.subTest(name=name):
                    self.assert_shape((iconset / name).read_bytes(), size * scale)
    def test_bundled_icns(self):
        """The actual bundled ICNS, not just its inputs, must retain the mask."""
        icon = BUILD / 'Daymark.app/Contents/Resources/Daymark.icns'
        self.assertEqual(icon.read_bytes(), (BUILD / 'generated/Daymark.icns').read_bytes())
        contents = icns_representations(icon)
        for kind, size in ((b'ic11', 32), (b'ic12', 64), (b'ic07', 128),
                           (b'ic08', 256), (b'ic09', 512), (b'ic10', 1024)):
            with self.subTest(kind=kind):
                self.assert_shape(contents[kind], size)


if __name__ == '__main__':
    unittest.main()
