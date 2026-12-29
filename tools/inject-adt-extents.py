#!/usr/bin/env python3
"""Inject EXTMAP01 binary as /chosen/unixnu-root-extents into a UniXNU ADT file (kernel.macho.adt).

Apple Device Tree (ADT) wire format (little-endian):
  node := u32 nprops, u32 nchildren, prop[nprops], child[nchildren]
  prop := char name[32], u32 len_flags (bit 31 = placeholder, bits 30:0 = length), u8 data[align4(len)]

Re-parses the full ADT, replaces or appends "unixnu-root-extents" inside "/chosen",
and writes the exact rebuilt ADT with all other nodes/properties untouched.
"""
import argparse
import hashlib
import struct
from pathlib import Path


def align4(n):
    return (n + 3) & ~3


def parse_node(buf, off):
    nprops, nchildren = struct.unpack_from('<II', buf, off)
    off += 8
    props = []
    for _ in range(nprops):
        raw_name = buf[off:off + 32]
        off += 32
        len_flags = struct.unpack_from('<I', buf, off)[0]
        off += 4
        length = len_flags & 0x7fffffff
        flags = len_flags & 0x80000000
        data = bytes(buf[off:off + length])
        off += align4(length)
        props.append([raw_name, flags, data])
    children = []
    for _ in range(nchildren):
        child, off = parse_node(buf, off)
        children.append(child)
    return [props, children], off


def serialize_node(node, out):
    props, children = node
    out += struct.pack('<II', len(props), len(children))
    for raw_name, flags, data in props:
        assert len(raw_name) == 32
        out += raw_name
        out += struct.pack('<I', flags | len(data))
        out += data
        pad = align4(len(data)) - len(data)
        if pad:
            out += b'\x00' * pad
    for child in children:
        serialize_node(child, out)


def prop_name(raw_name):
    return raw_name.split(b'\x00', 1)[0].decode('ascii', 'replace')


def find_child(node, name):
    for child in node[1]:
        for raw_name, _, data in child[0]:
            if prop_name(raw_name) == 'name' and data.rstrip(b'\x00').decode('ascii', 'replace') == name:
                return child
    return None


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--adt-in', type=Path, required=True)
    ap.add_argument('--extents', type=Path, required=True)
    ap.add_argument('--adt-out', type=Path, required=True)
    args = ap.parse_args()

    ext = args.extents.read_bytes()
    if len(ext) < 40 or ext[:8] != b'EXTMAP01':
        raise SystemExit(f'{args.extents}: not a valid EXTMAP01 binary')
    count, cci_hint = struct.unpack_from('<II', ext, 8)
    if count == 0 or len(ext) != 16 + count * 24:
        raise SystemExit(f'{args.extents}: bad EXTMAP01 length (count={count}, len={len(ext)})')

    buf = args.adt_in.read_bytes()
    root, end = parse_node(buf, 0)
    if end != len(buf):
        raise SystemExit(f'{args.adt_in}: trailing bytes after ADT ({end} != {len(buf)})')

    chosen = find_child(root, 'chosen')
    if chosen is None:
        raise SystemExit('ADT has no /chosen node')

    key = b'unixnu-root-extents'.ljust(32, b'\x00')
    replaced = False
    for prop in chosen[0]:
        if prop_name(prop[0]) == 'unixnu-root-extents':
            prop[1] = 0
            prop[2] = ext
            replaced = True
            break
    if not replaced:
        chosen[0].append([key, 0, ext])

    out = bytearray()
    serialize_node(root, out)

    # Round-trip sanity check
    reparsed, reparsed_end = parse_node(out, 0)
    assert reparsed_end == len(out)
    rchosen = find_child(reparsed, 'chosen')
    found = [d for n, _, d in rchosen[0] if prop_name(n) == 'unixnu-root-extents']
    assert found == [ext], 'round-trip mismatch'

    args.adt_out.parent.mkdir(parents=True, exist_ok=True)
    args.adt_out.write_bytes(out)
    print(f'PASS: injected /chosen/unixnu-root-extents ({count} extents, {len(ext)} bytes, cci_hint={cci_hint:#x})')
    print(f'  ADT {len(buf)} -> {len(out)} bytes, sha256={hashlib.sha256(out).hexdigest()}')


if __name__ == '__main__':
    main()
