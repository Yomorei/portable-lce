import ctypes
import struct
import zlib
from pathlib import Path

MAX_SAVE_SIZE = 64 * 1024 * 1024
SECTOR = 4096


class LegacyLzx:
    def __init__(self, library):
        self.library = ctypes.CDLL(str(Path(library).resolve()))
        self.decode = self.library.decode_lzx
        self.decode.argtypes = (
            ctypes.c_char_p, ctypes.c_size_t,
            ctypes.c_void_p, ctypes.c_size_t
        )
        self.decode.restype = ctypes.c_int

    def unpack(self, data, capacity, exact=True):
        if not 0 < capacity <= MAX_SAVE_SIZE:
            raise ValueError("Invalid LZX output size")

        payload = bytearray()
        offset = total = 0

        while offset < len(data):
            if data[offset] == 0 and not any(data[offset:]):
                break

            if data[offset] == 0xff:
                if len(data) - offset < 5:
                    raise ValueError("Truncated XMem frame")

                raw_size, size = struct.unpack_from(">HH", data, offset + 1)
                offset += 5
            else:
                if len(data) - offset < 2:
                    raise ValueError("Truncated XMem frame")

                raw_size = 0x8000
                size, = struct.unpack_from(">H", data, offset)
                offset += 2

            if (not 0 < raw_size <= 0x8000 or not size or
                    offset + size > len(data) or
                    total + raw_size > capacity):
                raise ValueError("Invalid XMem frame")

            payload.extend(data[offset:offset + size])
            offset += size
            total += raw_size

        if not total or (exact and total != capacity):
            raise ValueError("Incorrect XMem output size")

        packed = bytes(payload)
        output = ctypes.create_string_buffer(total)
        error = self.decode(packed, len(packed), output, total)

        if error:
            raise ValueError(f"LZX decompression failed ({error})")

        return output.raw


def rle_size(data):
    offset = total = 0

    while offset < len(data):
        marker = data.find(b"\xff", offset)

        if marker == -1:
            return total + len(data) - offset

        total += marker - offset

        if marker + 1 >= len(data):
            raise ValueError("Truncated RLE run")

        count = data[marker + 1]
        offset = marker + (3 if count >= 3 else 2)

        if offset > len(data):
            raise ValueError("Truncated RLE value")

        total += count + 1

    return total


def convert_rules(blob, decoder, embedded=False):
    type_offset = 10 if embedded else 2

    if len(blob) < 19 or blob[:2] != b"\x00\x01":
        raise ValueError("Unsupported game-rule header")

    if blob[type_offset] != 2:
        raise ValueError("Expected LZX+RLE game rules")

    first, second = struct.unpack_from(">II", blob, 11)
    size, capacity = (first, second) if embedded else (second, first)

    if size != len(blob) - 19:
        raise ValueError("Invalid game-rule payload size")

    encoded = decoder.unpack(blob[19:], capacity, exact=False)

    if rle_size(encoded) > capacity:
        raise ValueError("Invalid game-rule RLE size")

    compressed = zlib.compress(encoded)
    header = bytearray(blob[:11])
    header[type_offset] = 3

    fields = (
        (len(compressed), capacity) if embedded
        else (capacity, len(compressed))
    )

    return bytes(header) + struct.pack(">II", *fields) + compressed


def convert_region(data, decoder):
    if not data:
        return data

    original_size = len(data)
    if original_size < SECTOR:
        if any(data):
            raise ValueError(f"Invalid short region ({original_size} bytes)")
        return b""

    padded_size = (original_size + SECTOR - 1) // SECTOR * SECTOR
    data = data.ljust(max(2 * SECTOR, padded_size), b"\0")

    offsets = struct.unpack_from(">1024I", data)
    timestamps = struct.unpack_from(">1024I", data, SECTOR)

    result = bytearray(2 * SECTOR)
    struct.pack_into("<1024I", result, SECTOR, *timestamps)
    used = set()

    for index, entry in enumerate(offsets):
        if not entry:
            continue

        start, count = entry >> 8, entry & 0xff
        sectors = set(range(start, start + count))

        if (start < 2 or not count or
                (start + count) * SECTOR > len(data) or used & sectors):
            raise ValueError(f"Invalid region sector at chunk {index}")

        used.update(sectors)

        pos = start * SECTOR
        if pos + 8 > original_size:
            raise ValueError(f"Truncated region header at chunk {index}")

        length, capacity = struct.unpack_from(">II", data, pos)
        rle = bool(length & 0x80000000)
        length &= 0x7fffffff

        if (not length or length + 8 > count * SECTOR or
                pos + 8 + length > original_size):
            raise ValueError(f"Invalid region payload at chunk {index}")

        raw = decoder.unpack(
            data[pos + 8:pos + 8 + length],
            capacity,
            exact=not rle
        )

        if rle and rle_size(raw) != capacity:
            raise ValueError(f"Invalid region RLE size at chunk {index}")

        compressed = zlib.compress(raw)
        flags = 0x80000000 if rle else 0
        chunk = struct.pack("<II", len(compressed) | flags, capacity)
        chunk += compressed
        sector_count = len(chunk) // SECTOR + 1

        if sector_count >= 256:
            raise ValueError("Converted chunk exceeds sector limit")

        struct.pack_into(
            "<I", result, index * 4,
            (len(result) // SECTOR << 8) | sector_count
        )

        result.extend(chunk.ljust(sector_count * SECTOR, b"\0"))

    return bytes(result)


def convert_world(blob, decoder):
    if len(blob) < 8:
        raise ValueError("Truncated save envelope")

    marker, size = struct.unpack_from(">II", blob)

    if marker != 0 or size < 12:
        raise ValueError("Unsupported legacy save envelope")

    data = decoder.unpack(blob[8:], size)
    offset, count, original, version = struct.unpack_from(">IIHH", data)

    if not (12 <= offset <= len(data) and count and 2 <= version <= 9):
        raise ValueError("Unsupported legacy save table")

    if offset + count * 144 != len(data):
        raise ValueError("Invalid legacy file table")

    result = bytearray(12)
    table = bytearray()
    names = set()

    for index in range(count):
        pos = offset + index * 144
        name = data[pos:pos + 128].decode("utf-16-be").split("\0", 1)[0]
        encoded_name = name.encode("utf-8")
        length, start, modified = struct.unpack_from(">IIq", data, pos + 128)

        if (not name or name in names or len(encoded_name) >= 64 or
                start < 12 or start + length > offset):
            raise ValueError(f"Invalid legacy file entry {index}")

        names.add(name)
        content = data[start:start + length]

        if name.endswith(".mcr"):
            try:
                content = convert_region(content, decoder)
            except ValueError as error:
                raise ValueError(f"{name}: {error}") from error
        elif name == "requiredGameRules.grf":
            content = convert_rules(content, decoder, embedded=True)

        table.extend(encoded_name.ljust(64, b"\0"))
        table.extend(struct.pack("<IIq", len(content), len(result), modified))
        result.extend(content)

    if "level.dat" not in names:
        raise ValueError("Legacy save has no level metadata")

    struct.pack_into("<IIHH", result, 0, len(result), count, original, version)
    result.extend(table)

    return struct.pack("<II", 0, len(result)) + zlib.compress(result)
