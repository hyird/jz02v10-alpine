#!/usr/bin/env python3
"""Check partition layout, assemble Android v0 boot, and bundle a fresh sparse ext4 root."""
import csv
import gzip
import hashlib
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import uuid
import zipfile
import zlib

BASE = Path(__file__).resolve().parents[1]
PART = BASE / 'partitions'
CHAIN = PART / 'bootchain'
NAMES = 'cdt sbl1 rpm tz hyp sec modemst1 modemst2 fsc fsg aboot persist boot rootfs'.split()
FW = NAMES[:5] + ['aboot']
PAGE = 2048


def require(ok, message):
    if not ok:
        raise ValueError(message)


def digest(path):
    with path.open('rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def layout():
    result = {}
    headers = []
    for kind, loc, lba, peer, tab in [('primary', 512, 1, 7634943, 2),
                                      ('backup', 16384, 7634943, 1, 7634911)]:
        data = (PART / f'gpt-{kind}.bin').read_bytes()
        if kind == 'primary':
            require(data[510:512] == b'\x55\xaa' and data[450] == 238, 'protective MBR')
        h = bytearray(data[loc:loc+92])
        require(h[:8] == b'EFI PART' and struct.unpack_from('<I', h, 12)[0] == 92, kind)
        crc = struct.unpack_from('<I', h, 16)[0]
        h[16:20] = bytes(4)
        require(zlib.crc32(h) == crc, 'GPT header CRC')
        require(struct.unpack_from('<QQQQ', h, 24) == (lba, peer, 34, 7634910), 'GPT LBAs')
        t, n, sz, crc = struct.unpack_from('<QIII', h, 72)
        require((t, n, sz) == (tab, 16, 128), 'unexpected partition array')
        rows = data[1024:] if kind == 'primary' else data[:16384]
        require(len(data) == (34 if kind == 'primary' else 33)*512 and
                len(rows) == 16384 and zlib.crc32(rows[:n*sz]) == crc, 'GPT array CRC')
        require(not any(rows[len(NAMES)*sz:]), 'unexpected additional partitions')
        headers.append((h[56:72], rows))
    require(headers[0] == headers[1], 'GPT copies disagree')
    with (PART / 'partitions.csv').open(encoding='utf-8-sig', newline='') as f:
        table = list(csv.reader(f))[1:]
    require(len(table) == len(NAMES), 'CSV row count')
    last = 33
    for idx, row in enumerate(table):
        raw = rows[idx*128:(idx+1)*128]
        name = raw[56:].decode('utf-16le').rstrip('\0')
        first, end, attrs = struct.unpack_from('<QQQ', raw, 32)
        require(int(row[1]) == idx+1 and row[2] == name == NAMES[idx], 'order')
        length = end-first+1
        require(first == last+1 and length > 0 and int(row[8]) == 0, name+' range')
        require(list(map(int, row[3:7])) == [first, end, length, length*512], name+' CSV')
        require(uuid.UUID(row[9]).bytes_le == raw[:16] and uuid.UUID(row[10]).bytes_le == raw[16:32]
                and int(row[11], 0) == attrs, name+' GUID/flags')
        if name in FW:
            require((CHAIN / (name+'.bin')).stat().st_size == length*512, name+' length')
        if name in ('persist', 'boot', 'rootfs'):
            expected = {'persist': (19528, 19591), 'boot': (19592, 52359),
                        'rootfs': (52360, 7634910)}
            require((first, end) == expected[name], name+' partition layout bounds')
            require(first % 8 == 0, name+' alignment')
        result[name] = (length*512, row[10])
        last = end
    require(last == 7634910 and result['boot'][0] == 16*1024**2, 'partition layout')
    return result


def ramdisk():
    # Reproduce the board's original directory-only newc ramdisk.
    data = bytearray()
    for name, fields in [(b'.', [0x57313, 0o40755, 0, 0, 2, 0x6B313282, 0, 8, 0x30]),
                         (b'TRAILER!!!', [0, 0, 0, 0, 1, 0, 0, 0, 0])]:
        data.extend(b'070701')
        for v in fields + [0, 0, len(name)+1, 0]:
            data.extend(f'{v:08X}'.encode())
        data.extend(name+b'\0')
        data.extend(bytes(-len(data) % 4))
    return subprocess.check_output(['gzip', '-9nc'], input=bytes(data).ljust(512, b'\0'))


def boot(work, parts):
    kern = (work/'kernel/Image.gz').read_bytes()
    image = gzip.decompress(kern)
    dt = (work/'kernel/board.dtb').read_bytes()
    require(image[56:60] == b'ARMd' and 0x80000 + len(image) < 0x1e00000, 'ARM64 size')
    require(dt[:4] == b'\xd0\x0d\xfe\xed' and b'thwc,jz02v10\0' in dt, 'board DTB')
    rd = ramdisk()
    (work/'Image.gz-dtb').write_bytes(kern+dt)
    (work/'ramdisk.gz').write_bytes(rd)
    cmdline = (f"earlycon root=PARTUUID={parts['rootfs'][1]} rootwait rootfstype=ext4 rw "
               "console=ttyMSM0,115200 no_framebuffer=true")
    subprocess.run(['mkbootimg', '--header_version', '0', '--kernel', 'Image.gz-dtb',
                    '--ramdisk', 'ramdisk.gz', '--base', '0x80000000',
                    '--kernel_offset', '0x00080000', '--ramdisk_offset', '0x02000000',
                    '--tags_offset', '0x01e00000', '--second_offset', '0',
                    '--pagesize', str(PAGE), '--cmdline', cmdline, '--output', 'boot.img'],
                   cwd=work, check=True)
    b = (work/'boot.img').read_bytes()
    require(b[:8] == b'ANDROID!' and len(b) <= parts['boot'][0] and len(b) % PAGE == 0, 'boot')
    ks = len(kern)+len(dt)
    require(struct.unpack_from('<9I', b, 8) ==
            (ks, 0x80080000, len(rd), 0x82000000, 0, 0, 0x81e00000, PAGE, 0), 'Android header')
    off = PAGE + (ks+PAGE-1)//PAGE*PAGE
    require(b[64:576].split(b'\0')[0] == cmdline.encode() and b[PAGE:PAGE+ks] == kern+dt
            and b[off:off+len(rd)] == rd, 'boot payload')


def package(work, out, parts):
    boot(work, parts)
    with (work/'rootfs.img').open('rb') as f:
        magic, major, _, _, _, block, count = struct.unpack('<IHHHHII', f.read(20))
    require((magic, major, block) == (0xed26ff3a, 1, 4096) and
            count == parts['rootfs'][0]//4096, 'rootfs sparse header')
    files = {n: work/n for n in ('boot.img', 'rootfs.img')}
    files.update({n: PART/n for n in ('gpt-primary.bin', 'gpt-backup.bin', 'partitions.csv')})
    files.update({f'bootchain/{n}.bin': CHAIN/(n+'.bin') for n in FW if n != 'aboot'})
    sha = {n: digest(p) for n, p in files.items()}
    aboot_sha = digest(CHAIN/'aboot.bin')
    name = 'JZ02_V10-Alpine.zip'
    archive = work/name
    access = ('USB SSH requires the supplied public key.' if
              (work/'root/root/.ssh/authorized_keys').is_file() else
              'USB SSH root has an empty password. Set it with passwd after login.')
    with zipfile.ZipFile(archive, 'x', zipfile.ZIP_DEFLATED, compresslevel=6) as z:
        for n, p in files.items():
            z.write(p, n)
        z.writestr('SHA256SUMS', ''.join(f'{v}  {k}\n' for k, v in sha.items()))
        z.writestr('README.txt', 'JZ02_V10 only, 7634944 x 512 bytes.\n'
                   'Keep original sec, modemst1, modemst2, fsc, fsg. No NV images included.\n'
                   'boot.img: Android v0, p13. rootfs.img: Android sparse ext4, p14.\n'
                   'p12 persist is private. Migrate from factory before changing layouts.\n'
                   'Use the included CSV to verify partition names, offsets and lengths.\n'
                   'GPT primary: LBA 0..33, backup: LBA 7634911..7634943.\n'
                   'Never write GPT alone. Back up and migrate device data offline.\n'
                   'Open Wi-Fi JZ02-V10, 2.4 GHz HT40+ preferred. USB ACM 115200 and RNDIS 192.168.68.1. Both networks share LTE via IPv4 NAT.\n'
                   + access + '\nSeparate p11 aboot.bin SHA256: '+aboot_sha+'\n')
    with zipfile.ZipFile(archive) as z:
        for n in files:
            with z.open(n) as f:
                require(hashlib.file_digest(f, 'sha256').hexdigest() == sha[n], n+' verification')
    out.mkdir(mode=0o700)
    shutil.copyfile(CHAIN/'aboot.bin', out/'aboot.bin')
    shutil.copyfile(archive, out/name)
    require(digest(out/'aboot.bin') == aboot_sha and digest(out/name) == digest(archive),
            'Output mismatch')
    for f in (out/name, out/'aboot.bin'):
        print(digest(f), f.name)


if __name__ == '__main__':
    parts = layout()
    if sys.argv[1:] == ['check']:
        print('JZ02_V10: both GPT CRCs, 14 CSV records, boot chain lengths OK')
    elif sys.argv[1:] == ['blocks']:
        print(parts['rootfs'][0]//4096)
    elif len(sys.argv) == 4 and sys.argv[1] == 'package':
        package(Path(sys.argv[2]), Path(sys.argv[3]), parts)
    else:
        sys.exit('usage: firmware.py check | blocks | package WORK OUTPUT')
