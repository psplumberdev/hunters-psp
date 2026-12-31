#!/usr/bin/env python3
"""Recompile recovered release code with exact dispatch/byte verification.

Keeps recovered banks outside generated/recomp and the PSP build. This does not
claim to reproduce original RAM captures or to integrate runtime dispatch.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import tomllib

ROOT = Path(__file__).resolve().parents[1]
ARRAY = re.compile(r'static const uint8_t (\w+)\[\] = \{(.*?)\};', re.S)
GUARD = re.compile(r'static const NdsStaticValidation (\w+) = \{0x([0-9A-Fa-f]+)u, (\d+)u, (\w+), 0, 0u\};')
ROW = re.compile(r'^    \{0x([0-9A-Fa-f]+)u, ([01])u, (\w+), &(\w+)\},$', re.M)


def verify(source, folder):
    cfg = tomllib.loads((folder / 'recovered.toml').read_text())
    base = cfg['program']['load_address']
    image = (folder / 'code-with-holes.bin').read_bytes()
    mask = (folder / 'known-bytes.bin').read_bytes()
    assert hashlib.sha1(image).hexdigest() == cfg['identity']['sha1']
    assert len(image) == len(mask) == cfg['program']['size']
    arrays = {name: bytes(int(b, 16) for b in re.findall(r'0x([0-9a-fA-F]{2})u', body))
              for name, body in ARRAY.findall(source)}
    guards = {}
    for name, address, length, data in GUARD.findall(source):
        address, length = int(address, 16), int(length)
        offset = address - base
        assert 0 <= offset and offset + length <= len(image), name
        assert all(mask[offset:offset + length]), f'{name}: guard includes unknown bytes'
        assert len(arrays[data]) == length and arrays[data] == image[offset:offset + length], name
        guards[name] = address, length
    expected = {tuple(row[:2]): tuple(row[2:])
                for row in json.loads((folder / 'dispatch.json').read_text())}
    actual = {}
    for address, thumb, _, guard in ROW.findall(source):
        key = int(address, 16), int(thumb)
        assert key not in actual, f'Duplicate dispatch {key}'
        actual[key] = guards[guard]
    missing, extra = expected.keys() - actual.keys(), actual.keys() - expected.keys()
    assert not missing and not extra, f'Dispatch differs: missing={len(missing)} extra={len(extra)}; missing sample={sorted(missing)[:5]}'
    lengths = re.findall(r'const unsigned g_dispatch_\w+_len = (\d+)u;', source)
    assert lengths == [str(len(actual))], 'Exported dispatch length does not match table'
    changed = [k for k in expected if expected[k] != actual[k]]
    assert not changed, f'Validation bounds changed at {changed[:5]}'
    return len(actual), len(guards)


def build_one(args, bank):
    folder = args.recovered / bank['bank']
    name = 'recovered_' + bank['bank']
    command = [str(args.recompiler), '--config', str(folder / 'recovered.toml'),
               '--bin', str(folder / 'code-with-holes.bin'), '--out', str(args.out),
               '--bank', name, '--shards', '2', '--stable-address-shards',
               '--max-function-bytes', '512', '--validate-live-bytes']
    env = dict(os.environ, NDSRECOMP_NO_RELOC_SCAN='1')
    if not args.verify_existing:
        result = subprocess.run(command, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        (args.out / (name + '.log')).write_text(result.stdout)
        assert result.returncode == 0, f'{name}: recompiler exit {result.returncode}'
    paths = [args.out / (name + suffix) for suffix in ('.h', '_00.c', '_01.c', '_dispatch.c')]
    assert all(p.is_file() and p.stat().st_size for p in paths), f'{name}: missing compiler output'
    source = paths[-1].read_text()
    # Release capture banks prune rows owned by preceding banks. Generating a
    # whole guarded body can reintroduce those rows; keep precisely the exported
    # release keys. The emitted body bytes and validation ranges stay unchanged.
    expected = {tuple(row[:2]) for row in json.loads((folder / 'dispatch.json').read_text())}
    omitted = []
    def keep_row(match):
        key = int(match[1], 16), int(match[2])
        if key in expected:
            return match[0]
        omitted.append(key)
        return ''
    if not args.verify_existing:
        source = ROW.sub(keep_row, source)
        source, replaced = re.subn(r'(const unsigned g_dispatch_' + re.escape(name) + r'_len = )\d+u;',
                                  lambda m: m[1] + str(len(expected)) + 'u;', source)
        assert replaced == 1, f'{name}: cannot update exported dispatch length'
        paths[-1].write_text(source)
    count, guards = verify(source, folder)
    if args.syntax_check:
        command = [args.cc, '-std=c99', '-fsyntax-only', '-Werror=implicit-function-declaration',
                   '-DNDS_STATIC_CPU=' + ('1' if bank['cpu'] == 'arm7' else '0'),
                   '-I' + str(ROOT / 'vendor/ndsrecomp/recompiler/armv4t'),
                   '-I' + str(ROOT / 'vendor/ndsrecomp/external/arm-recomp-core/common'),
                   *map(str, paths[1:])]
        check = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        (args.out / (name + '.' + Path(args.cc).name + '.compile.log')).write_text(check.stdout)
        assert check.returncode == 0, f'{name}: C compilation failed; see .compile.log'
    return {'bank': bank['bank'], 'dispatch_rows': count, 'guard_bodies': guards,
            'preceding_owned_rows_omitted': None if args.verify_existing else len(omitted),
            'exact_dispatch_and_guard_bytes': True, 'c_syntax_pass': args.syntax_check,
            'source_sha256': {p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in paths}}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--recovered', type=Path, required=True)
    parser.add_argument('--out', type=Path, required=True)
    parser.add_argument('--recompiler', type=Path, default=ROOT / 'build/recompiler/nds_recompile')
    parser.add_argument('--syntax-check', action='store_true')
    parser.add_argument('--cc', default='cc')
    parser.add_argument('--verify-existing', action='store_true')
    parser.add_argument('--report', type=Path)
    parser.add_argument('--bank', action='append')
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    manifest = json.loads((args.recovered / 'recovery-manifest.json').read_text())
    banks = [b for b in manifest['banks'] if not args.bank or b['bank'] in args.bank]
    passed, failed = [], []
    def run(bank):
        try:
            return build_one(args, bank), None
        except (AssertionError, ValueError, KeyError, OSError) as exc:
            return None, {'bank': bank['bank'], 'error': str(exc)}
    with ThreadPoolExecutor(max_workers=2) as pool:
        for index, (ok, error) in enumerate(pool.map(run, banks), 1):
            if error:
                failed.append(error)
                print(json.dumps(error), flush=True)
            else:
                passed.append(ok)
            if index % 25 == 0:
                print(f'Checked {index}/{len(banks)}; passed={len(passed)} failed={len(failed)}', flush=True)
    report = {'scope': 'Recovered release-code sources; original capture inventory and PSP integration unchanged',
              'runner_sha256': manifest['runner_sha256'],
              'recompiler_sha256': hashlib.sha256(args.recompiler.read_bytes()).hexdigest(),
              'c_syntax_compiler': args.cc if args.syntax_check else None,
              'passed_count': len(passed), 'failed_count': len(failed),
              'dispatch_rows': sum(b['dispatch_rows'] for b in passed),
              'banks': passed, 'failures': failed}
    (args.report or args.out / 'verification.json').write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps({k: v for k, v in report.items() if k not in ('banks', 'failures')}, indent=2))
    raise SystemExit(bool(failed))


if __name__ == '__main__':
    main()
