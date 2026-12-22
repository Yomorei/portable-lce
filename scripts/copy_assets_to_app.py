#!/usr/bin/env python3

import os
import shutil
import sys
import re
import struct
import zlib
from pathlib import Path
from legacy_lzx import LegacyLzx, convert_rules, convert_world

project_source_root = Path(sys.argv[1])
build_root_dir = Path(sys.argv[2])
client_build_dir = Path(sys.argv[3])
media_archive = Path(sys.argv[4])
output_stamp = Path(sys.argv[5])

# At runtime, the client expects a `Common/` folder from the resources source and a compiled
# media archive (LinuxMedia.arc) inside of said folder at its current working directory to launch.
#
# `meson install` also handles this, but installs it to system folders, which can be annoying for
# testing. Since we want a way to run it straight from `/build` when debugging, we do this instead.
#
# this script doesn't handle copying the same way `meson install` does but it should be good enough
dest_common = Path(client_build_dir / "Common")
src_assets = Path(project_source_root / "targets" / "resources")

# clear out any old assets
if dest_common.exists():
    shutil.rmtree(dest_common, ignore_errors=True)
    shutil.rmtree(client_build_dir / "music", ignore_errors=True)
    shutil.rmtree(client_build_dir / "Sound", ignore_errors=True)
    # XXX: Check "copy DLC" bellow for info
    # shutil.rmtree(client_build_dir / "DurangoMedia", ignore_errors=True)

# copy `resources/Common` into the build directory for the client.
shutil.copytree(
    src_assets / "Common",
    dest_common,
)

# copy the media archive to `Common/Media` inside the folder we just copied.
shutil.copy(media_archive, client_build_dir / "Common" / "Media")

# copy music and Sound
shutil.copytree(
    src_assets / "Common" / "music",
    client_build_dir / "music"
)
shutil.copytree(
    src_assets / "DurangoMedia" / "Sound", 
    client_build_dir / "Sound"
)

# copy DLC
# XXX: The DLC path is handled inside of 4JLibs, the Windows64 build expects `DurangoMedia/DLC` to load DLC data from
for platform in ("Windows64Media", "DurangoMedia"):
    source_dlc = src_assets / platform / "DLC"
    if source_dlc.is_dir() and any(source_dlc.iterdir()):
        shutil.copytree(
            source_dlc,
            client_build_dir / "Windows64Media" / "DLC",
            dirs_exist_ok=True,
        )
        break

destination_dlc = client_build_dir / "Windows64Media" / "DLC"

for name in ("Cartoon Texture Pack", "Halo", "Mass Effect", "Skyrim",
             "Steampunk Texture Pack"):
    destination = destination_dlc / name

    if (destination / "TexturePack.pck").is_file():
        continue

    for platform in ("DurangoMedia", "OrbisMedia"):
        source = src_assets / platform / "DLC" / name

        if (source / "TexturePack.pck").is_file():
            shutil.copytree(source, destination, dirs_exist_ok=True)
            break

festive = src_assets / "Common" / "res" / "TitleUpdate" / "DLC" / "Festive"

if (festive / "TexturePack.pck").is_file():
    shutil.copytree(festive, destination_dlc / "Festive", dirs_exist_ok=True)

# modify the stamp so this only happens when client or media_archive targets are changed

def merge_split_regions(files):
    result = []
    regions = {}

    for name, data, modified in files:
        if not name.endswith(b".mcr"):
            result.append((name, data, modified))
            continue

        match = re.fullmatch(rb"(.*)r\.(-?\d+)\.(-?\d+)\.mcr", name)
        if not match:
            raise ValueError(f"Unsupported region name: {name!r}")

        prefix, rx, rz = match.groups()
        rx, rz = int(rx), int(rz)
        target_name = prefix + f"r.{rx // 2}.{rz // 2}.mcr".encode()

        target, previous = regions.setdefault(
            target_name, (bytearray(8192), modified)
        )
        regions[target_name] = target, max(previous, modified)

        if len(data) < 8192:
            if any(data):
                raise ValueError(f"Truncated region: {name!r}")
            continue

        used = set()

        for slot, entry in enumerate(struct.unpack_from("<1024I", data)):
            if not entry:
                continue

            lx, lz = slot % 32, slot // 32

            if lx >= 16 or lz >= 16:
                raise ValueError(f"Invalid split region slot: {name!r}:{slot}")

            start, count = entry >> 8, entry & 255
            pos = start * 4096

            if start < 2 or not count or pos + 8 > len(data):
                raise ValueError(f"Invalid sector: {name!r}:{slot}")

            sectors = set(range(start, start + count))

            if used & sectors:
                raise ValueError(f"Overlapping sectors: {name!r}:{slot}")

            used.update(sectors)

            packed, capacity = struct.unpack_from("<II", data, pos)
            size = packed & 0x7fffffff
            end = pos + 8 + size

            if not size or not capacity or size + 8 > count * 4096 or end > len(data):
                raise ValueError(f"Invalid record: {name!r}:{slot}")

            new_slot = (rx * 16 + lx) % 32 + 32 * ((rz * 16 + lz) % 32)

            if struct.unpack_from("<I", target, new_slot * 4)[0]:
                raise ValueError(f"Duplicate region slot: {target_name!r}:{new_slot}")

            record = data[pos:end]
            count = (len(record) + 4095) // 4096

            struct.pack_into(
                "<I", target, new_slot * 4,
                (len(target) // 4096 << 8) | count
            )

            timestamp = 4096 + slot * 4
            target[4096 + new_slot * 4:4100 + new_slot * 4] = data[timestamp:timestamp + 4]
            target.extend(record.ljust(count * 4096, b"\0"))

    result.extend(
        (name, data, modified) for name, (data, modified) in regions.items()
    )
    return result


def native_world(path, *, split_regions=False):
    blob = path.read_bytes()
    if len(blob) < 8:
        raise ValueError(f"{path}: truncated save")

    marker, size = struct.unpack_from("<II", blob)
    if marker != 0 or size < 12:
        raise ValueError(f"{path}: unsupported save envelope")

    data = zlib.decompress(blob[8:])
    if len(data) != size:
        raise ValueError(f"{path}: invalid decompressed size")

    offset, count, original, version = struct.unpack_from("<IIHH", data)
    if not (12 <= offset <= len(data) and count and 2 <= version <= 9):
        raise ValueError(f"{path}: unsupported save table")

    width, remainder = divmod(len(data) - offset, count)
    if remainder or width not in (80, 144):
        raise ValueError(f"{path}: unsupported table entry size {width}")

    files = []
    names = set()

    for i in range(count):
        entry = data[offset + i * width:offset + (i + 1) * width]
        encoding = "utf-16-le" if width == 144 else "utf-8"
        name = entry[:-16].decode(encoding).split("\0", 1)[0].encode("utf-8")
        length, start, modified = struct.unpack_from("<IIq", entry, width - 16)

        if (not name or len(name) >= 64 or name in names or
                start < 12 or start + length > offset):
            raise ValueError(f"{path}: invalid table entry {i}")

        names.add(name)
        files.append((name, data[start:start + length], modified))

    if width == 80 and not split_regions:
        return blob

    if split_regions:
        files = merge_split_regions(files)

    result = bytearray(12)
    table = bytearray()

    for name, payload, modified in files:
        table.extend(name.ljust(64, b"\0"))
        table.extend(struct.pack("<IIq", len(payload), len(result), modified))
        result.extend(payload)

    struct.pack_into("<IIHH", result, 0, len(result), len(files), original, version)
    result.extend(table)

    return struct.pack("<II", 0, len(result)) + zlib.compress(result)


def native_rules(path):
    blob = path.read_bytes()

    if len(blob) < 19 or blob[:3] != b"\x00\x01\x03":
        raise ValueError(f"{path}: unsupported rule compression")

    capacity, size = struct.unpack_from(">II", blob, 11)
    if size != len(blob) - 19:
        raise ValueError(f"{path}: invalid compressed rule size")

    rle = zlib.decompress(blob[19:])
    if len(rle) > capacity:
        raise ValueError(f"{path}: invalid rule data")

    i = decoded = 0

    while i < len(rle):
        value = rle[i]
        i += 1

        if value == 255:
            if i >= len(rle):
                raise ValueError(f"{path}: truncated rule run")

            count = rle[i]
            i += 1

            if count >= 3:
                if i >= len(rle):
                    raise ValueError(f"{path}: truncated rule value")
                i += 1

            decoded += count + 1
        else:
            decoded += 1

        if decoded > capacity:
            raise ValueError(f"{path}: rule data exceeds capacity")

    return blob


worlds = (
    ("Halo", "Halo", "halo.mcs"),
    ("Mass Effect", "MassEffect", "masseffect.mcs"),
    ("Skyrim", "Skyrim", "skyrim.mcs"),
)


for platform_name, common_name, filename in worlds:
    source = src_assets / "DurangoMedia" / "DLC" / platform_name / "Data"
    destination = dest_common / "res" / "TitleUpdate" / "DLC" / common_name / "Data"
    destination.mkdir(parents=True, exist_ok=True)

    (destination / "GameRules.grf").write_bytes(
        native_rules(source / "GameRules.grf")
    )
    (destination / filename).write_bytes(
        native_world(source / filename, split_regions=True)
    )


source = src_assets / "Common" / "res" / "TitleUpdate" / "DLC" / "Festive" / "Data"
destination = dest_common / "res" / "TitleUpdate" / "DLC" / "Festive" / "Data"

if (source / "Festive.mcs").is_file():
    decoder = LegacyLzx(sys.argv[6])

    rules = convert_rules((source / "GameRules.grf").read_bytes(), decoder)
    world = convert_world((source / "Festive.mcs").read_bytes(), decoder)

    destination.mkdir(parents=True, exist_ok=True)

    target = destination / "festive.mcs"
    copied = destination / "Festive.mcs"

    if copied.exists() and not target.exists():
        copied.rename(target)

    target.write_bytes(world)
    (destination / "GameRules.grf").write_bytes(rules)

output_stamp.touch()