"""Host-only tests with synthetic partition tables and a simulated EDL device."""
import csv
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest.mock import patch
import uuid
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
import factory
import firmware
import stock


def factory_gpt(disk, move_modem=False):
    disk.truncate(stock.SIZE)
    mbr = bytearray(512)
    mbr[450], mbr[510:] = 0xee, b'\x55\xaa'
    disk.write(mbr)
    entries = bytearray(28 * 128)
    with (firmware.PART / 'stock.csv').open() as f:
        for i, row in enumerate(csv.DictReader(f)):
            start = int(row['start_lba'])
            if move_modem and row['name'] == 'modemst1':
                start -= 1
            struct.pack_into('<16s16sQQQ72s', entries, i * 128, uuid.UUID(row['type_guid']).bytes_le,
                             uuid.UUID(int=i + 1).bytes_le, start, start + int(row['sectors']) - 1,
                             0, row['name'].encode('utf-16le'))
    last = stock.SECTORS - 1
    for here, other, table in ((1, last, 2), (last, 1, last - 32)):
        header = bytearray(struct.pack('<8sIIIIQQQQ16sQIII', b'EFI PART', 65536, 92, 0, 0,
                                      here, other, 34, last - 33, bytes(16), table, 28, 128,
                                      zlib.crc32(entries)))
        struct.pack_into('<I', header, 16, zlib.crc32(header))
        disk.seek(here * 512)
        disk.write(header)
        disk.seek(table * 512)
        disk.write(entries)


class FactoryLayout(unittest.TestCase):
    def test_offsets_and_backup_crc(self):
        with tempfile.TemporaryFile() as disk:
            factory_gpt(disk)
            parts = stock.layout(disk)
            self.assertEqual([parts[k] for k in stock.PRIVATE],
                             [(396352, 32), (276480, 3072), (279552, 3072), (284672, 2), (393280, 3072)])
            self.assertEqual(parts['persist'], (2067552, 65536))
            disk.seek(-512 + 56, 2)
            disk.write(b'X')
            with self.assertRaisesRegex(ValueError, 'header CRC'):
                stock.layout(disk)

    def test_valid_crc_wrong_layout(self):
        with tempfile.TemporaryFile() as disk:
            factory_gpt(disk, move_modem=True)
            with self.assertRaisesRegex(ValueError, 'modemst1'):
                stock.layout(disk)


class FlashGuards(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.out = Path(tmp.name)
        self.backup = self.out / 'original.bin'
        self.backup.write_bytes(b'original')
        self.image = self.out / factory.IMAGE
        self.image.write_bytes(b'new')
        self.source = firmware.digest(self.backup)
        (self.out / 'source.sha256').write_text(self.source)
        self.device, self.calls = b'original', []

    def transfer(self, loader, command, path):
        self.calls.append(command)
        if command == 'rf':
            path.write_bytes(self.device)
        elif command == 'wf':
            self.device = path.read_bytes()
        else:
            self.fail(command)

    def run_flash(self, response='FLASH JZ02_V10'):
        with patch.object(factory, 'check_backup', return_value=({}, self.source)), \
             patch.object(factory, 'verify_image', return_value=firmware.digest(self.image)), \
             patch.object(factory, 'edl', self.transfer), patch('builtins.print'), \
             patch('builtins.input', return_value=response):
            factory.flash(self.backup, self.out, None)

    def test_wrong_device(self):
        self.device = b'other'
        with self.assertRaisesRegex(ValueError, 'differs'):
            self.run_flash()
        self.assertEqual(self.calls, ['rf'])

    def test_cancel(self):
        with self.assertRaisesRegex(ValueError, 'cancelled'):
            self.run_flash('no')
        self.assertEqual(self.calls, ['rf'])

    def test_full_readback(self):
        self.run_flash()
        self.assertEqual(self.calls, ['rf', 'wf', 'rf'])
        self.assertEqual(self.device, b'new')

    def test_bad_readback(self):
        transfer = self.transfer

        def incomplete_write(loader, command, path):
            transfer(loader, command, path)
            if command == 'wf':
                self.device = b'incomplete'

        self.transfer = incomplete_write
        with self.assertRaisesRegex(ValueError, 'readback mismatch'):
            self.run_flash()


if __name__ == '__main__':
    unittest.main()
