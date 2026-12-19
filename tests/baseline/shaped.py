"""Exercise unmodified HarfBuzz with the pinned FreeType and STT probes."""
import argparse
import ctypes as c
from ctypes.util import find_library
import hashlib
import json
from pathlib import Path
from statistics import median
import subprocess
import sys
from run import OUT, PIN, difference

ptr, uint, sint = c.c_void_p, c.c_uint32, c.c_int32


class Variation(c.Structure):
    _fields_ = [('tag', uint), ('value', c.c_float)]


def shape(hb, data, text, scale, weight, feature=None):
    def call(name, result, types, *args):
        f = getattr(hb, 'hb_' + name)
        f.argtypes, f.restype = types, result
        return f(*args)

    blob = call('blob_create', ptr, [c.c_char_p, uint, sint, ptr, ptr],
                data, len(data), 1, None, None)
    face = call('face_create', ptr, [ptr, uint], blob, 0)
    font = call('font_create', ptr, [ptr], face)
    buf = call('buffer_create', ptr, [])
    try:
        call('ot_font_set_funcs', None, [ptr], font)
        call('font_set_scale', None, [ptr, sint, sint], font, scale, scale)
        if weight:
            v = Variation(int.from_bytes(b'wght', 'big'), weight)
            call('font_set_variations', None, [ptr, ptr, uint], font, c.byref(v), 1)
        call('buffer_add_utf8', None, [ptr, c.c_char_p, sint, uint, sint],
             buf, text.encode(), -1, 0, -1)
        call('buffer_guess_segment_properties', None, [ptr], buf)
        features = (uint * 4)(int.from_bytes(feature, 'big'), 0, 0, 0xffffffff) if feature else None
        call('shape', None, [ptr, ptr, ptr, uint], font, buf, features, int(bool(feature)))
        n = uint()
        info = call('buffer_get_glyph_infos', c.POINTER(uint * 5), [ptr, ptr], buf, c.byref(n))
        pos = call('buffer_get_glyph_positions', c.POINTER(sint * 5), [ptr, ptr], buf, c.byref(n))
        return [(info[i][0], info[i][2], *pos[i][:4]) for i in range(n.value)]
    finally:
        for name, obj in [('buffer', buf), ('font', font), ('face', face), ('blob', blob)]:
            call(name + '_destroy', None, [ptr], obj)


def run(args):
    hb = c.CDLL(args.library or find_library('harfbuzz') or 'libharfbuzz-0.dll')
    report = []
    base = -1 if args.auto else 0
    for path, text, weight, feature in [
        (args.latin, 'AV To WA', 0, b'kern'), (args.latin, 'office ffi', 0, b'liga'),
        (args.latin, 'x\u0301 q\u0323', 0, None), (args.arabic, 'مرحبا بالعالم', 0, None),
        (args.variable, 'Variable AV', 650, None)]:
        data = path.read_bytes()
        for scale in [9*64, 1056, 32*64]:
            seq = shape(hb, data, text, scale, weight)
            if not seq or any(not item[0] for item in seq):
                raise SystemExit(f'Missing glyph in {path} for {text!a}')
            if feature and seq == shape(hb, data, text, scale, weight, feature):
                raise SystemExit(f'{path} did not exercise {feature}')
            if weight and seq == shape(hb, data, text, scale, 0):
                raise SystemExit('Expected weight-dependent shaping')
            if text.startswith('x') and not any(g[4] or g[5] for g in seq):
                raise SystemExit('Expected mark positioning')
            if text.startswith('م') and seq[0][1] <= seq[-1][1]:
                raise SystemExit('Expected RTL cluster order')
            x = y = 0
            records = [f'{scale} {weight} {len(seq)} {base}']
            for gid, _, ax, ay, dx, dy in seq:
                records.append(f'{gid} {x+dx} {y+dy}')
                x += ax
                y += ay
            payload = ('\n'.join(records) + '\n').encode()

            def probe(engine, action):
                exe = OUT / engine / 'bin' / ('probe.exe' if sys.platform == 'win32' else 'probe')
                return subprocess.check_output([exe, action, path], input=payload, timeout=120).splitlines()

            expected = probe('reference', 'shaped')
            error = difference(expected, probe('candidate', 'shaped'))
            if error or sum(s.startswith(b'case ') for s in expected) != 5 * len(seq):
                raise SystemExit(f'{path} {text!a} scale={scale}: {error or "missing tiles"}')
            for lcd in range(1, 1 if args.auto else 5):
                records[0] = f'{scale} {weight} {len(seq)} {lcd}'
                payload = ('\n'.join(records) + '\n').encode()
                expected = probe('reference' if lcd == 1 else 'reference-fir', 'shaped')
                error = difference(expected, probe('candidate', 'shaped'))
                if error or sum(s.startswith(b'case ') for s in expected) != 2 * len(seq):
                    raise SystemExit(f'{path} {text!a} scale={scale} LCD={lcd}: {error or "missing tiles"}')
            records[0] = f'{scale} {weight} {len(seq)} {base}'
            payload = ('\n'.join(records) + '\n').encode()
            item = dict(font=path.name, sha256=hashlib.sha256(data).hexdigest(),
                        text=text, scale=scale, weight=weight, positions=seq, cases=len(seq)*(5 if args.auto else 13))
            if args.bench:
                for engine in ('reference', 'candidate'):
                    samples = probe(engine, 'shaped-bench')
                    item[engine] = [[float(v) for row in samples for m, v in [row.split()]
                                     if int(m) == mode] for mode in range(5)]
                    if any(len(s) != 7 for s in item[engine]):
                        raise SystemExit('Incomplete timing data')
            report.append(item)
    print(sum(r['cases'] for r in report), 'placed tiles matched')
    if args.bench:
        for m, mode in enumerate(['gray', 'light', 'mono', 'lcd', 'lcd_v']):
            ratios = [median(r['candidate'][m])/median(r['reference'][m]) for r in report]
            print(f'{mode}: median STT/FT {median(ratios):.3f}, range {min(ratios):.3f}-{max(ratios):.3f}')
    (OUT / ('shaped-auto.json' if args.auto else 'shaped.json')).write_text(json.dumps(dict(reference=PIN, runs=report), indent=2))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ['latin', 'arabic', 'variable']:
        parser.add_argument(name, type=Path)
    parser.add_argument('--library')
    parser.add_argument('--bench', action='store_true')
    parser.add_argument('--auto', action='store_true')
    run(parser.parse_args())
