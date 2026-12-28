"""Read the original JZ02_V10 eMMC user area. Never open a device for writing."""
import csv
from pathlib import Path
import struct
import sys
import uuid
import zlib

from firmware import PART, require

SECTOR = 512
SECTORS = 7634944
SIZE = SECTOR * SECTORS
PRIVATE = ('sec', 'modemst1', 'modemst2', 'fsc', 'fsg')


def read_at(f, start, count):
    f.seek(start * SECTOR)
    data = f.read(count * SECTOR)
    require(len(data) == count * SECTOR, f'short read at LBA {start}')
    return data


def gpt(f, lba, peer, table):
    h = bytearray(read_at(f, lba, 1)[:92])
    require(h[:8] == b'EFI PART' and struct.unpack_from('<II', h, 8) == (65536, 92),
            f'invalid GPT at LBA {lba}')
    crc, = struct.unpack_from('<I', h, 16)
    h[16:20] = bytes(4)
    require(zlib.crc32(h) == crc, f'GPT header CRC at LBA {lba}')
    require(struct.unpack_from('<QQQQ', h, 24) == (lba, peer, 34, SECTORS - 34),
            'unexpected eMMC geometry')
    addr, n, size, crc = struct.unpack_from('<QIII', h, 72)
    require((addr, n, size) == (table, 28, 128), 'expected factory GPT with 28 slots')
    entries = read_at(f, table, 7)
    require(zlib.crc32(entries) == crc, f'GPT array CRC at LBA {table}')
    return h[56:72], entries


def layout(f):
    require(f.seek(0, 2) == SIZE, f'expected a {SIZE}-byte eMMC backup')
    mbr = read_at(f, 0, 1)
    require(mbr[450] == 0xee and mbr[510:] == b'\x55\xaa', 'invalid protective MBR')
    primary = gpt(f, 1, SECTORS - 1, 2)
    require(primary == gpt(f, SECTORS - 1, 1, SECTORS - 33), 'factory GPT copies disagree')
    entries = primary[1]
    with (PART / 'stock.csv').open(newline='') as table:
        expected = list(csv.DictReader(table))
    require(len(expected) == 27 and not any(entries[27 * 128:]), 'expected 27 stock partitions')
    parts = {}
    last = 33
    for i, row in enumerate(expected):
        entry = entries[i * 128:(i + 1) * 128]
        first, end = struct.unpack_from('<QQ', entry, 32)
        name = entry[56:].decode('utf-16le').rstrip('\0')
        require(name not in parts and int(row['number']) == i + 1 and name == row['name']
                and uuid.UUID(row['type_guid']).bytes_le == entry[:16]
                and last < first <= end <= SECTORS - 34
                and (first, end - first + 1) == (int(row['start_lba']), int(row['sectors'])),
                f'unsupported factory p{i + 1} ({row["name"]})')
        parts[name] = first, end - first + 1
        last = end
    return parts


if __name__ == '__main__':
    if len(sys.argv) != 3:
        sys.exit('usage: stock.py STOCK_EMMC NEW_PERSIST_EXT4')
    with Path(sys.argv[1]).open('rb') as src:
        data = read_at(src, *layout(src)['persist'])
    with Path(sys.argv[2]).open('xb') as dest:
        dest.write(data)
