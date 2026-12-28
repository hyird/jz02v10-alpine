#!/usr/bin/env python3
"""Optionally restrict USB management to one supplied Ed25519 public key."""
import base64
import os
from pathlib import Path
import struct


def write_new(path, content):
    with open(os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600), 'w') as f:
        f.write(content + '\n')


root = Path(os.environ['R']).resolve()
if root != Path(os.environ['WORK']).resolve() / 'root':
    raise SystemExit('unexpected root directory')
lines = Path(os.environ['SSH_PUBKEY']).read_text().strip().splitlines()
if len(lines) != 1:
    raise SystemExit('supply a single Ed25519 public key')
kind, data, *_ = lines[0].split()
raw = base64.b64decode(data, validate=True)
if kind != 'ssh-ed25519' or not raw.startswith(struct.pack('>I', 11) + b'ssh-ed25519' + struct.pack('>I', 32)) or len(raw) != 51:
    raise SystemExit('expected an Ed25519 public key')
write_new(root/'root/.ssh/authorized_keys', kind + ' ' + data)
