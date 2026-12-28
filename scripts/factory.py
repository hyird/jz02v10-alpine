"""JZ02_V10 first installation. Only the explicit flash command can write a device."""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import zipfile

import firmware as fw
from firmware import digest, require
import stock

IMAGE = 'JZ02_V10-emmc.img'
ARCHIVE = 'JZ02_V10-Alpine.zip'
CHUNK = 1024 * 1024


def checked_file(path):
    require(path.is_file(), f'expected regular file: {path}')
    fields = path.with_name(path.name + '.sha256').read_text().split()
    require(fields and fields[0].lower() == digest(path), f'SHA-256 mismatch: {path}')
    return fields[0].lower()


def write_sum(path, sha):
    with path.with_name(path.name + '.sha256').open('x') as f:
        f.write(f'{sha}  {path.name}\n')


def check_backup(path):
    require(path.is_file() and path.stat().st_size == stock.SIZE, 'wrong eMMC backup size')
    with path.open('rb') as src:
        parts = stock.layout(src)
    sha = checked_file(path)
    print('Verified factory backup: SHA-256, both GPTs and 27 partitions.', flush=True)
    return parts, sha


def migrate(backup, original, target, tmp):
    # The last column of partitions.csv describes an older OpenStick layout.
    # Resolve all per-unit data by name from this unit's verified factory GPT.
    data = {}
    with backup.open('rb') as src:
        for name in stock.PRIVATE:
            raw = stock.read_at(src, *original[name])
            size = target[name][0]
            require(len(raw) <= size, f'{name} would be truncated')
            data[name] = raw.ljust(size, b'\0')
        p24 = tmp / 'p24.ext4'
        p24.write_bytes(stock.read_at(src, *original['persist']))
    persist = tmp / 'persist.img'
    subprocess.run(['bash', fw.BASE / 'scripts/make-persist.sh', p24, persist], check=True)
    data['persist'] = persist.read_bytes()
    require(len(data['persist']) == target['persist'][0], 'p12 size mismatch')
    return data


def unpack(release, target, tmp):
    # Use only the two system payloads. Bind them to the local layout and boot chain.
    fixed = {n: fw.PART / n for n in ('gpt-primary.bin', 'gpt-backup.bin', 'partitions.csv')}
    fixed.update({f'bootchain/{n}.bin': fw.CHAIN / (n + '.bin') for n in fw.FW if n != 'aboot'})
    require(digest(release / 'aboot.bin') == digest(fw.CHAIN / 'aboot.bin'), 'wrong aboot')
    with zipfile.ZipFile(release / ARCHIVE) as z:
        require(len(z.namelist()) == len(set(z.namelist())), 'duplicate ZIP entry')
        sums = z.read('SHA256SUMS').decode().splitlines()
        expected = {}
        for line in sums:
            sha, name = line.split('  ', 1)
            require(name not in expected, 'duplicate checksum')
            expected[name] = sha
        for name, path in fixed.items():
            require(z.read(name) == path.read_bytes() and expected[name] == digest(path), name)
        for name in ('boot.img', 'rootfs.img'):
            path = tmp / name
            require(0 < z.getinfo(name).file_size <= target[name[:-4]][0], f'bad {name} size')
            with z.open(name) as src, path.open('xb') as dest:
                shutil.copyfileobj(src, dest, CHUNK)
            require(digest(path) == expected[name], f'corrupt {name}')
    boot = (tmp / 'boot.img').read_bytes()
    cmdline = boot[64:576].split(b'\0')[0].split()
    require(boot[:8] == b'ANDROID!' and b'thwc,jz02v10\0' in boot
            and ('root=PARTUUID=' + target['rootfs'][1]).encode() in cmdline, 'wrong boot image')
    sparse = tmp / 'rootfs.img'
    length = target['rootfs'][0] // 4096 * 4096
    with sparse.open('rb') as f:
        magic, major, _, _, _, block, count = struct.unpack('<IHHHHII', f.read(20))
        require((magic, major, block, count) == (0xed26ff3a, 1, 4096, length // 4096),
                'wrong sparse rootfs geometry')
    root = tmp / 'rootfs.ext4'
    subprocess.run(['simg2img', sparse, root], check=True)
    require(root.stat().st_size == length, 'wrong expanded rootfs size')
    subprocess.run(['e2fsck', '-fn', root], check=True)
    return boot.ljust(target['boot'][0], b'\0'), root


def assemble(path, target, data, root):
    # layout() already checked that all fourteen partitions are contiguous.
    expected = hashlib.sha256()
    with path.open('xb') as disk:
        def emit(block):
            expected.update(block)
            if block.count(0) == len(block):
                disk.seek(len(block), 1)
            else:
                disk.write(block)

        emit((fw.PART / 'gpt-primary.bin').read_bytes())
        for name, (length, _) in target.items():
            start = disk.tell()
            if name == 'rootfs':
                with root.open('rb') as f:
                    while block := f.read(CHUNK):
                        emit(block)
                emit(bytes(length % 4096))
            else:
                emit(data[name])
            require(disk.tell() - start == length, f'wrong {name} length')
        emit((fw.PART / 'gpt-backup.bin').read_bytes())
        require(disk.tell() == stock.SIZE, 'wrong disk size')
        disk.flush()
        os.fsync(disk.fileno())
    require(digest(path) == expected.hexdigest(), 'full image readback failed')
    return expected.hexdigest()


def build(backup, out, release):
    require(not out.exists() and not out.is_symlink(), 'choose a new private output directory')
    require(os.geteuid() == 0, 'building the p12 calibration image requires root')
    original, source_sha = check_backup(backup)
    target = fw.layout()
    out.mkdir(mode=0o700)
    with tempfile.TemporaryDirectory(dir=out) as folder:
        tmp = Path(folder)
        data = migrate(backup, original, target, tmp)
        data.update({n: (fw.CHAIN / (n + '.bin')).read_bytes() for n in fw.FW})
        print('Prepared 14-partition layout, boot chain and per-device data.', flush=True)
        if release is None:
            release = out / 'firmware'
            subprocess.run(['bash', fw.BASE / 'build.sh', release], check=True)
        data['boot'], root = unpack(release, target, tmp)
        image = tmp / IMAGE
        sha = assemble(image, target, data, root)
        write_sum(image, sha)
        (out / 'source.sha256').write_text(source_sha + '\n')
        (tmp / (IMAGE + '.sha256')).rename(out / (IMAGE + '.sha256'))
        image.rename(out / IMAGE)
    print(f'Verified private image: {out / IMAGE}. No device was written.')


def edl(loader, command, path):
    require(loader.is_file(), 'expected an eMMC Firehose loader file')
    subprocess.run(['edl', command, path.absolute(), '--memory=emmc', f'--loader={loader.absolute()}'],
                   cwd=path.parent, check=True)


def capture(path, loader):
    require(not path.exists() and not path.is_symlink(), 'choose a new backup filename')
    require(not path.with_name(path.name + '.sha256').exists(), 'checksum file already exists')
    with tempfile.TemporaryDirectory(dir=path.parent) as folder:
        raw = Path(folder) / 'stock.bin'
        edl(loader, 'rf', raw)
        with raw.open('rb') as f:
            stock.layout(f)
        sha = digest(raw)
        os.link(raw, path)
        write_sum(path, sha)
    print(f'Saved factory backup and SHA-256: {path}')


def verify_image(backup, original, image):
    target = fw.layout()
    require(image.stat().st_size == stock.SIZE, 'wrong flash image size')
    image_sha = checked_file(image)
    with image.open('rb') as f, backup.open('rb') as src:
        require(stock.read_at(f, 0, 34) == (fw.PART / 'gpt-primary.bin').read_bytes()
                and stock.read_at(f, stock.SECTORS - 33, 33) == (fw.PART / 'gpt-backup.bin').read_bytes(),
                'image GPT mismatch')
        offset = 34
        for name, (length, _) in target.items():
            if name in stock.PRIVATE:
                expected = stock.read_at(src, *original[name]).ljust(length, b'\0')
            elif name in fw.FW:
                expected = (fw.CHAIN / (name + '.bin')).read_bytes()
            else:
                break
            sectors = length // stock.SECTOR
            require(stock.read_at(f, offset, sectors) == expected, f'wrong image partition: {name}')
            offset += sectors
    return image_sha


def check_install(backup, out):
    original, source_sha = check_backup(backup)
    require((out / 'source.sha256').read_text().strip() == source_sha,
            'image was built for a different backup')
    image_sha = verify_image(backup, original, out / IMAGE)
    print('Verified image: SHA-256, both GPTs, boot chain and original p6-p10 data.', flush=True)
    return source_sha, image_sha


def flash(backup, out, loader):
    source_sha, image_sha = check_install(backup, out)
    image = out / IMAGE
    with tempfile.TemporaryDirectory(dir=out) as folder:
        before, after = Path(folder) / 'before.bin', Path(folder) / 'after.bin'
        print('Reading the entire device before writing. Keep only this unit connected.', flush=True)
        edl(loader, 'rf', before)
        require(digest(before) == source_sha, 'device differs from backup; refusing to write')
        before.unlink()
        answer = input(f'Erase all Android data and write {image}? Type FLASH JZ02_V10: ')
        require(answer == 'FLASH JZ02_V10', 'cancelled before write')
        require(digest(image) == image_sha, 'image changed before write')
        edl(loader, 'wf', image)
        edl(loader, 'rf', after)
        require(digest(after) == image_sha, 'readback mismatch; keep device in EDL mode')
    print('Full eMMC readback passed. You may now reset the device.')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest='command', required=True)
    for action in ('backup', 'check', 'build', 'flash'):
        cmd = commands.add_parser(action)
        cmd.add_argument('stock', type=Path, help='original full eMMC backup')
        if action == 'check':
            cmd.add_argument('output', type=Path, nargs='?', help='also verify a private image directory')
        if action in ('build', 'flash'):
            cmd.add_argument('output', type=Path, help='private image directory')
        if action == 'build':
            cmd.add_argument('--firmware', type=Path, help='reuse an existing build.sh output')
        if action in ('backup', 'flash'):
            cmd.add_argument('--loader', type=Path, required=True)
    args = parser.parse_args()
    os.umask(0o077)
    subprocess.run(['sha256sum', '--quiet', '-c', 'SHA256SUMS'], cwd=fw.PART, check=True)
    if args.command == 'backup':
        capture(args.stock, args.loader)
    elif args.command == 'check' and args.output:
        check_install(args.stock, args.output)
    elif args.command == 'check':
        check_backup(args.stock)
    elif args.command == 'build':
        build(args.stock, args.output.absolute(), args.firmware)
    else:
        flash(args.stock, args.output.absolute(), args.loader)


if __name__ == '__main__':
    try:
        main()
    except (ValueError, OSError, EOFError, KeyError, struct.error, zipfile.BadZipFile,
            subprocess.CalledProcessError) as exc:
        sys.exit(f'Factory installation stopped: {exc}')
