#!/usr/bin/env python3
"""Validate and package the separate V32 guarded-execution diagnostic."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import struct
import subprocess
import zipfile
from check_m5_memory import check_memory, sfo_memsize
from ppm_to_png import convert

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('stage', type=Path)
parser.add_argument('evidence', type=Path)
parser.add_argument('destination', type=Path)
args = parser.parse_args()
root = Path(__file__).resolve().parents[1]
stage, evidence, dest = args.stage.resolve(), args.evidence.resolve(), args.destination.resolve()
assert not dest.exists(), 'Use a new destination; do not overwrite a previous test'
for name in ['main.c', 'gx3d_cpu.h', 'gx3d_texture.h', 'vram_bus.h', 'render2d.h', 'present_psp.h',
             'key_bus.h', 'timer_bus.h', 'test_execution_control.c', 'test_timer_execution.c',
             'test_graphics_composition.c', 'Makefile']:
    assert (stage/name).read_bytes() == (root/'m5-probe'/name).read_bytes(), name
pbp = (stage/'EBOOT.PBP').read_bytes()
assert pbp[:4] == b'\0PBP' and len(pbp) < 34*1024*1024
offsets = list(struct.unpack_from('<8I', pbp, 8)) + [len(pbp)]
assert offsets[0] == 40 and offsets == sorted(offsets)
sfo = pbp[offsets[0]:offsets[1]]
assert b'MPH M5 Execution Continuation v32\0' in sfo
assert sfo_memsize(sfo) == 1
assert pbp[offsets[1]:offsets[2]] == (stage/'ICON0.PNG').read_bytes()
elf = pbp[offsets[6]:offsets[7]]
memory = check_memory(elf, 1)

def segments(data):
    phoff = struct.unpack_from('<I', data, 28)[0]
    stride, count = struct.unpack_from('<HH', data, 42)
    result = []
    for i in range(count):
        kind, off, addr, _, size, memsize, flags, _ = struct.unpack_from('<8I', data, phoff+i*stride)
        if kind == 1:
            assert off+size <= len(data) and size <= memsize
            result.append((addr,memsize,flags,data[off:off+size]))
    assert result
    return result

assert segments(elf) == segments((stage/'mph_m5.elf').read_bytes())
shoff = struct.unpack_from('<I', elf, 32)[0]
stride, count, names_index = struct.unpack_from('<HHH', elf, 46)
headers = [struct.unpack_from('<10I', elf, shoff+i*stride) for i in range(count)]
strings = headers[names_index]
names = elf[strings[4]:strings[4]+strings[5]]
sections = {names[s[0]:].split(b'\0',1)[0].decode():s for s in headers}
for name in ['.rodata.sceModuleInfo','.lib.ent','.lib.stub','.rodata.sceResident','.rodata.sceNid','.sceStub.text']:
    assert sections[name][5] > 0, name
trace = (evidence/'host-final/main.log').read_text()
for expected in ['MPH M5 Execution Continuation v32', 'STOP=NONE CPU=ARM9',
                 'REJECTED_ENTRY=0 STARTUP_FAULTS=0', 'ROM_SCANOUT_DUMP build/m5-rom-screens.ppm',
                 'IMAGE_RESULT NONUNIFORM_CAPTURE', 'settled=1 GRAPHICS_CORRECTNESS=UNVERIFIED',
                 'GX3D TEXTURE samples=', 'GX3D BLEND alpha_ref=', 'order=SUBMISSION']:
    assert expected in trace, expected
units = ['test_math_widths','test_gx3d_regression','test_gx3d_texture','test_gx3d_texture_mmio',
         'test_graphics_composition','test_execution_control','test_timer_execution',
         'test_gx3d','test_display','test_obj_mapping','test_dma']
for unit in units:
    unit_log = (evidence/f'host-final/{unit}.log').read_text()
    assert 'PASS' in unit_log and 'FAIL' not in unit_log and 'runtime error' not in unit_log, unit
assert 'TIMER_EXECUTION FAIL failures=18' in (evidence/'logs/timer-before.txt').read_text()
assert 'EXECUTION_FRONTIER PASS: 839 -> 874' in (evidence/'logs/frontier-validation-final.txt').read_text()
continuation = (evidence/'logs/continuation-fixed.txt').read_text()
assert 'MPH M5 Execution Continuation v32' in continuation
assert 'CAPTURE_TARGET=600' in continuation

dest.mkdir()
(dest/'data').mkdir()
(dest/'images').mkdir()
(dest/'evidence').mkdir()
shutil.copyfile(stage/'EBOOT.PBP', dest/'EBOOT.PBP')
for name in ['arm9.bin','arm7.bin','header.bin','game.nds']:
    shutil.copyfile(root/'m5-probe/data'/name, dest/'data'/name)
assert hashlib.sha256((dest/'data/game.nds').read_bytes()).hexdigest() == '7d0a98ff98e1b7c985d1f3d89b01730af1b2115061a4dfea847612d217a8b855'
for source, name in [('m5-rom-screens.ppm','hunters-host'),('gx3d-fixture-screens.ppm','triangle-fixture'),
                     ('gx3d-regression.ppm','geometry-regressions'),('gx3d-texture-screens.ppm','texture-fixture'),
                     ('composition-fixture.ppm','composition-fixture'),('m5-execution-screens.ppm','hunters-execution-stop')]:
    shutil.copyfile(stage/'build'/source, dest/'images'/f'{name}.ppm')
    convert(stage/'build'/source, dest/'images'/f'{name}.png')
for path in (evidence/'host-final').glob('*.log'):
    shutil.copyfile(path, dest/'evidence'/path.name)
shutil.copyfile(evidence/'logs/psp-build-closure.txt', dest/'evidence/psp-build.txt')
for name in ['memory-tests.txt', 'psp-memory.json', 'continuation-fixed.txt',
             'continuation-before-timers.txt', 'continuation-timers.txt',
             'continuation-single-frontier.txt', 'frontier-validation-final.txt', 'targeted-generation.txt']:
    shutil.copyfile(evidence/'logs'/name, dest/'evidence'/name)
shutil.copyfile(evidence/'logs/timer-before.txt',dest/'evidence/timer-before-expected-failure.txt')
for name in ['test_math_widths.c','test_gx3d_regression.c','test_obj_mapping.c',
             'test_gx3d_texture.c','test_gx3d_texture_mmio.c','test_graphics_composition.c',
             'test_execution_control.c','test_timer_execution.c']:
    shutil.copyfile(root/'m5-probe'/name, dest/'evidence'/name)
shutil.copyfile(root/'tools/ppm_to_png.py', dest/'ppm_to_png.py')
shutil.copyfile(root/'m5-probe/INSTALL_V32.txt', dest/'INSTALL.txt')
shutil.copyfile(root/'docs/evidence/m5-v32-gameplay-execution.txt', dest/'evidence/session-report.txt')
sources = {}
for pattern in ['*.c','*.h','*.inc','Makefile','*.x']:
    for path in stage.glob(pattern):
        sources[path.name] = hashlib.sha256(path.read_bytes()).hexdigest()
(dest/'evidence/source-sha256.json').write_text(json.dumps(sources,indent=2)+'\n')
report = {'identity':'V32 GUARDED-EXECUTION DIAGNOSTIC',
          'source_commit':subprocess.check_output(['git','rev-parse','HEAD'],cwd=root,text=True).strip(),
          'source_tree':'dirty; source hashes identify the tested snapshot',
          'host_smoke_tests':'PASS (11 test executables); full historical suite not rerun',
          'math_width_regression':'PASS (8192 independent roots and DIV status modes 0-3)',
          'texture_regression':'Seven texture formats and MMIO checkerboard pass',
          'composition_regression':'20 MMIO composition checks pass',
          'execution_regression':'27 input/resume checks and 26 timer checks pass; old timer runtime fails 18',
          'frontier':'839 -> 874 guarded bodies; two observed frontiers plus targeted branch/fallthrough closure; all 872 added bytes matched captured RAM',
          'gameplay':'NOT ESTABLISHED; see continuation-fixed.txt for the next stop',
          'remaining_graphics':'Submission-order polygons; full sorting, exact coverage/depth/color rounding, wireframe, toon/shadow/fog, windows, affine/bitmap OBJ and FIFO timing remain incomplete',
          'graphics_correctness':'NOT ESTABLISHED', 'hardware':'PENDING_OWNER_TEST',
          'psp_compiler':'psp-gcc 4.3.5; rebuilt main and 874-body overlay; unchanged startup objects',
          'host_compiler':'gcc 14; UBSan; rebuilt test/runtime sources; unchanged cached guest-bank objects',
          'pbp_bytes':len(pbp), 'pbp_sha256':hashlib.sha256(pbp).hexdigest(), **memory}
(dest/'evidence/package.json').write_text(json.dumps(report,indent=2)+'\n')
files = sorted(p for p in dest.rglob('*') if p.is_file())
sums = {str(p.relative_to(dest)):hashlib.sha256(p.read_bytes()).hexdigest() for p in files}
(dest/'SHA256SUMS').write_text(''.join(f'{sha}  {name}\n' for name,sha in sums.items()))
with zipfile.ZipFile(dest.with_suffix('.zip'),'x',zipfile.ZIP_DEFLATED) as z:
    for path in files+[dest/'SHA256SUMS']:
        z.write(path, str(path.relative_to(dest.parent)))
with zipfile.ZipFile(dest.with_suffix('.zip')) as z:
    assert z.testzip() is None
    for name,sha in sums.items():
        assert hashlib.sha256(z.read(f'{dest.name}/{name}')).hexdigest() == sha
print(json.dumps(report,indent=2))
