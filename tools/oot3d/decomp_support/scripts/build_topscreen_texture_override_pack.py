#!/usr/bin/env python3
"""Build the TopScreen texture override pack (an empty O3TU v2 pack)."""

from __future__ import annotations

import argparse
import struct
from pathlib import Path


NCCH_ROMFS_SUPERBLOCK_SIZE = 0x1000
INVALID_ROMFS_OFFSET = 0xFFFFFFFF


def fnv1a64(data: bytes) -> int:
    value = 0xCBF29CE484222325
    for byte in data:
        value ^= byte
        value = (value * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return value


def read_level3_romfs_file(image: Path, relative_path: str) -> bytes:
    """Read one file from a raw-IVFC or Level-3 service-view RomFS."""
    with image.open("rb") as stream:
        stream.seek(0, 2)
        image_size = stream.tell()
        stream.seek(0)
        prefix = stream.read(4)
        level3_base = NCCH_ROMFS_SUPERBLOCK_SIZE if prefix == b"IVFC" else 0
        if level3_base + 0x28 > image_size:
            raise ValueError("truncated original RomFS image")
        stream.seek(level3_base)
        header_data = stream.read(0x28)
        header = struct.unpack("<10I", header_data)
        if header[0] != 0x28:
            raise ValueError("original RomFS has no Level-3 header")
        directory_metadata_offset = header[3]
        directory_metadata_size = header[4]
        file_metadata_offset = header[7]
        file_metadata_size = header[8]
        file_data_offset = header[9]

        def read_metadata(offset: int, table_offset: int, table_size: int,
                          fixed_size: int) -> bytes:
            if offset >= table_size or fixed_size > table_size - offset:
                raise ValueError("RomFS metadata offset is outside its table")
            stream.seek(level3_base + table_offset + offset)
            data = stream.read(fixed_size)
            if len(data) != fixed_size:
                raise ValueError("truncated RomFS metadata")
            return data

        def read_directory(offset: int) -> tuple[int, int, str]:
            fixed = read_metadata(
                offset, directory_metadata_offset, directory_metadata_size,
                24)
            _, sibling, child_directory, child_file, _, name_size = (
                struct.unpack("<6I", fixed))
            if name_size % 2 != 0 or 24 + name_size > (
                    directory_metadata_size - offset):
                raise ValueError("invalid RomFS directory name")
            name_data = stream.read(name_size)
            if len(name_data) != name_size:
                raise ValueError("truncated RomFS directory name")
            return sibling, child_directory, child_file, name_data.decode(
                "utf-16-le")

        def read_file(offset: int) -> tuple[int, int, int, str]:
            fixed = read_metadata(
                offset, file_metadata_offset, file_metadata_size, 32)
            _, sibling, data_offset, data_size, _, name_size = struct.unpack(
                "<IIQQII", fixed)
            if name_size % 2 != 0 or 32 + name_size > (
                    file_metadata_size - offset):
                raise ValueError("invalid RomFS file name")
            name_data = stream.read(name_size)
            if len(name_data) != name_size:
                raise ValueError("truncated RomFS file name")
            return sibling, data_offset, data_size, name_data.decode(
                "utf-16-le")

        parts = tuple(part for part in relative_path.split("/") if part)
        if not parts:
            raise ValueError("empty RomFS path")
        directory_offset = 0
        for component in parts[:-1]:
            _, child_directory, _, _ = read_directory(directory_offset)
            visited: set[int] = set()
            while child_directory != INVALID_ROMFS_OFFSET:
                if child_directory in visited:
                    raise ValueError("cyclic RomFS directory list")
                visited.add(child_directory)
                sibling, _, _, name = read_directory(child_directory)
                if name == component:
                    directory_offset = child_directory
                    break
                child_directory = sibling
            else:
                raise FileNotFoundError(relative_path)

        _, _, child_file, _ = read_directory(directory_offset)
        visited_files: set[int] = set()
        while child_file != INVALID_ROMFS_OFFSET:
            if child_file in visited_files:
                raise ValueError("cyclic RomFS file list")
            visited_files.add(child_file)
            sibling, data_offset, data_size, name = read_file(child_file)
            if name == parts[-1]:
                absolute_data_offset = level3_base + file_data_offset + data_offset
                if (absolute_data_offset > image_size or
                        data_size > image_size - absolute_data_offset):
                    raise ValueError("RomFS file payload is outside the image")
                stream.seek(absolute_data_offset)
                data = stream.read(data_size)
                if len(data) != data_size:
                    raise ValueError("truncated RomFS file payload")
                return data
            child_file = sibling
    raise FileNotFoundError(relative_path)


def build_texture_pack() -> bytes:
    """Build the O3TU v2 pack the TopScreen launch option points at.

    Layout: `O3TU`, then `<III>` version 2, native override count, profile
    texture count. The pack carries no texture: the runtime composes the HUD
    sheet from the game's own RomFS textures and its own drawings."""
    return b"O3TU" + struct.pack("<III", 2, 0, 0)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    output = build_texture_pack()
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(output)
    print(f"wrote {len(output)} bytes: {args.output}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
