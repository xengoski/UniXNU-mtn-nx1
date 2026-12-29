#!/usr/bin/env python3
"""Sign and C-verify OS and SystemOS root policies for CI builds (iOS 27.0.1 / 24A446).

Streams each raw disk image from UniXNU's Ipsw helper directly into VerifiedRoot's
manifest.py without leaving giant raw disk copies on disk. Deletes the temporary
Cryptex1,SystemOS extracted DMG after verification to preserve runner disk space,
while keeping OS cached for the runtime builder.
"""
import argparse
import ctypes
import hashlib
import importlib.util
import io
import json
import os
import shutil
import subprocess
import sys
import uuid
from pathlib import Path


class GeneratorStream(io.RawIOBase):
    def __init__(self, gen):
        self._gen = gen
        self._buf = bytearray()

    def readable(self):
        return True

    def read(self, n=-1):
        if n is None or n < 0:
            out = bytearray(self._buf)
            self._buf.clear()
            for chunk in self._gen:
                out.extend(chunk)
            return bytes(out)
        while len(self._buf) < n:
            try:
                self._buf.extend(next(self._gen))
            except StopIteration:
                break
        out = bytes(self._buf[:n])
        del self._buf[:n]
        return out


class View(ctypes.Structure):
    _fields_ = [
        ('hashes', ctypes.c_void_p),
        ('image_bytes', ctypes.c_uint64),
        ('block_count', ctypes.c_uint64),
        ('generation', ctypes.c_uint64),
        ('volume_uuid', ctypes.c_uint8 * 16),
        ('image_sha256', ctypes.c_uint8 * 32),
    ]


def build_verifier(unixnu, out_dir):
    vr = unixnu / 'kits/VerifiedRoot'
    lib_path = out_dir / 'verified-root.dylib'
    out_dir.mkdir(parents=True, exist_ok=True)
    cmd = [
        'cc', '-shared', '-fPIC', '-O2',
        '-I', str(vr / 'include'),
        str(vr / 'src/verified_root.c'),
        str(vr / 'tests/openssl_provider.c'),
    ]
    openssl_prefix = shutil.which('brew') and subprocess.run(
        ['brew', '--prefix', 'openssl@3'], capture_output=True, text=True
    ).stdout.strip()
    if openssl_prefix and Path(openssl_prefix).is_dir():
        cmd += ['-I', f'{openssl_prefix}/include', '-L', f'{openssl_prefix}/lib']
    cmd += ['-lcrypto', '-o', str(lib_path)]
    print('Compiling VerifiedRoot host verifier:', ' '.join(cmd), flush=True)
    subprocess.run(cmd, check=True)
    return lib_path


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--unixnu', type=Path, required=True)
    ap.add_argument('--device', type=Path, required=True)
    ap.add_argument('--keys', type=Path, required=True)
    ap.add_argument('--vroot-out', type=Path, required=True)
    ap.add_argument('--os', dest='os_profile', default='ios-27.0.1-24A446')
    ap.add_argument('--defconfig', default='mtn-nx1_ios27_defconfig')
    ap.add_argument('--generation', type=int, default=1)
    args = ap.parse_args()

    unixnu = args.unixnu.resolve()
    device = args.device.resolve()
    keys = args.keys.resolve()
    vroot_out = args.vroot_out.resolve()
    vroot_out.mkdir(parents=True, exist_ok=True)

    owner_priv = keys / 'owner.pem'
    owner_pub = keys / 'owner-public.pem'
    if not owner_priv.is_file() or not owner_pub.is_file():
        raise SystemExit(f'Missing owner keypair in {keys}')

    sys.path.insert(0, str(unixnu / 'scripts'))
    from unixnu.cli import parser as unixnu_parser
    from unixnu.config import Context
    from unixnu.ipsw import Ipsw
    from unixnu import userdata

    # Build UniXNU context for the selected OS profile and device
    uargs = unixnu_parser().parse_args([
        'defconfig', args.defconfig, '--os', args.os_profile, '-D', str(device),
    ])
    ctx = Context(uargs)
    root_meta = ctx.board['root']
    windows = [
        ('OS', 'OS', root_meta['os_volume_uuid'].upper(), root_meta['os_image_sha256']),
        ('SystemOS', 'Cryptex1,SystemOS', root_meta['systemos_volume_uuid'].upper(), root_meta['systemos_image_sha256']),
    ]

    spec = importlib.util.spec_from_file_location('vr_manifest', unixnu / 'kits/VerifiedRoot/tools/manifest.py')
    vr_manifest = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(vr_manifest)

    lib_path = build_verifier(unixnu, vroot_out / 'host')
    native = ctypes.CDLL(str(lib_path))
    for fn in ('vr_host_open', 'vr_host_open_header'):
        getattr(native, fn).argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_uint64, ctypes.POINTER(View)]
        getattr(native, fn).restype = ctypes.c_int
    native.vr_host_block.argtypes = [ctypes.POINTER(View), ctypes.c_uint64, ctypes.c_void_p, ctypes.c_size_t]
    native.vr_host_block.restype = ctypes.c_int

    source = Ipsw(ctx)
    policies_dir = device / 'scripts/policies' / args.os_profile
    policies_dir.mkdir(parents=True, exist_ok=True)

    for win_name, component, expected_uuid, expected_sha in windows:
        print(f'=== Fetching and signing {win_name} ({component}) ===', flush=True)
        dmg = source.disk_image(component)
        size = userdata.image_size(dmg)
        print(f'{win_name}: {dmg.name}, raw size={size} bytes ({size / 2**30:.2f} GiB)', flush=True)

        work_dir = vroot_out / win_name
        shutil.rmtree(work_dir, ignore_errors=True)
        work_dir.mkdir(parents=True, exist_ok=True)

        # Pass 1: hash and sign full raw block stream
        gen1 = userdata.disk_blocks(dmg, size)
        try:
            record = vr_manifest.make(
                GeneratorStream(gen1), size, owner_priv, owner_pub,
                expected_uuid, args.generation, work_dir,
            )
        finally:
            gen1.close()

        if record['image_sha256'] != expected_sha:
            raise SystemExit(
                f'{win_name}: image_sha256 mismatch! got {record["image_sha256"]}, expected {expected_sha}'
            )

        manifest_bytes = (work_dir / 'manifest.bin').read_bytes()
        header_bytes = manifest_bytes[:544]
        (work_dir / 'manifest.header.bin').write_bytes(header_bytes)
        key_bytes = (work_dir / 'trusted-key.bin').read_bytes()

        # Pass 2: real C signature + header + block-by-block verification
        envelope_buf = ctypes.create_string_buffer(manifest_bytes)
        header_buf = ctypes.create_string_buffer(header_bytes)
        anchor_buf = ctypes.create_string_buffer(key_bytes)
        view, hview = View(), View()
        rc_env = native.vr_host_open(envelope_buf, len(manifest_bytes), anchor_buf, args.generation, ctypes.byref(view))
        rc_hdr = native.vr_host_open_header(header_buf, len(header_bytes), anchor_buf, args.generation, ctypes.byref(hview))
        if rc_env != 0 or rc_hdr != 0:
            raise SystemExit(f'{win_name}: vr_host_open={rc_env}, vr_host_open_header={rc_hdr}')
        if bytes(hview.image_sha256) != bytes(view.image_sha256) or bytes(hview.volume_uuid) != bytes(view.volume_uuid):
            raise SystemExit(f'{win_name}: header view does not match full envelope view')

        whole = hashlib.sha256()
        gen2 = userdata.disk_blocks(dmg, size)
        block_idx = 0
        try:
            for chunk in gen2:
                whole.update(chunk)
                off = 0
                while off < len(chunk):
                    blk = chunk[off:off + 4096]
                    rc = native.vr_host_block(ctypes.byref(view), block_idx, blk, len(blk))
                    if rc != 0:
                        raise SystemExit(f'{win_name}: vr_host_block failed at block {block_idx} (rc={rc})')
                    block_idx += 1
                    off += len(blk)
        finally:
            gen2.close()

        if block_idx != view.block_count or whole.hexdigest() != expected_sha:
            raise SystemExit(f'{win_name}: block verification mismatch ({block_idx} vs {view.block_count}, {whole.hexdigest()})')

        verification = {
            'image_bytes': view.image_bytes,
            'blocks_verified': view.block_count,
            'image_sha256': whole.hexdigest(),
            'volume_uuid': str(uuid.UUID(bytes=bytes(view.volume_uuid))).upper(),
            'generation': view.generation,
            'trusted_key_sha256': hashlib.sha256(key_bytes).hexdigest(),
            'real_c_signature_and_block_verification': True,
            'header_alone_authenticated': True,
            'original_image_modified': False,
            'host_only': True,
            'boot_root_authenticated': False,
            'qemu_tested': False,
            'hardware_tested': False,
        }

        dest = policies_dir / win_name
        shutil.rmtree(dest, ignore_errors=True)
        dest.mkdir(parents=True, exist_ok=True)
        (dest / 'manifest.header.bin').write_bytes(header_bytes)
        (dest / 'trusted-key.bin').write_bytes(key_bytes)
        (dest / 'verification.json').write_text(json.dumps(verification, indent=2) + '\n')
        (dest / 'manifest.json').write_text((work_dir / 'manifest.json').read_text())

        # Save full .vroot table (for encrypted upload), drop redundant intermediate files
        shutil.move(str(work_dir / 'manifest.bin'), str(vroot_out / f'{win_name}.vroot'))
        for temp_name in ('hashes.bin', 'header.bin', 'signature.bin', 'manifest.header.bin', 'trusted-key.bin'):
            (work_dir / temp_name).unlink(missing_ok=True)

        print(f'{win_name}: PASS ({block_idx} blocks, sha256={expected_sha[:16]}..., key={verification["trusted_key_sha256"][:16]}...)', flush=True)

        # Free ~5 GiB of runner disk by deleting Cryptex1,SystemOS after verifying it; keep OS for runtime builder
        if win_name == 'SystemOS':
            try:
                dmg.unlink(missing_ok=True)
                print(f'Removed temporary {dmg.name} to preserve disk space', flush=True)
            except OSError as exc:
                print(f'Warning: could not remove {dmg}: {exc}', flush=True)

    print('All root policies signed and verified successfully.', flush=True)


if __name__ == '__main__':
    main()
