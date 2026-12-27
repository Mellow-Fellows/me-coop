# Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
# SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
# See LICENSE.md.
import argparse
import os
import re
import struct
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET

class Bits:
    def __init__(self):
        self.value, self.count = 0, 0

    def put(self, value, count):
        self.value = (self.value << count) | (value & ((1 << count) - 1))
        self.count += count

    def bytes(self):
        pad = (-self.count) % 8
        return (self.value << pad).to_bytes((self.count + pad) // 8, 'big')

def signed_bits(*values):
    return max(max(abs(v).bit_length() for v in values) + 1, 1)

def rect(x0, x1, y0, y1):
    b = Bits()
    n = signed_bits(x0, x1, y0, y1)
    b.put(n, 5)
    for v in (x0, x1, y0, y1):
        b.put(v, n)
    return b.bytes()

def translate(x, y):
    b = Bits()
    b.put(0, 1)
    b.put(0, 1)
    n = signed_bits(x, y)
    b.put(n, 5)
    b.put(x, n)
    b.put(y, n)
    return b.bytes()

def tag(code, body):
    if len(body) < 0x3f:
        return struct.pack('<H', code << 6 | len(body)) + body
    return struct.pack('<HI', code << 6 | 0x3f, len(body)) + body

def text(s):
    return s.encode('latin-1') + b'\0'

SHOW_FRAME, PLACE_OBJECT2, DO_ACTION, DEFINE_EDIT_TEXT, DEFINE_SPRITE, EXPORT_ASSETS, IMPORT_ASSETS2 = 1, 26, 12, 37, 39, 56, 71
DEFINE_SHAPE3 = 32
LINE = 0x80 | 0x08 | 0x04 | 0x01
BLOCK = LINE | 0x40 | 0x20
INPUT = 0x80 | 0x04 | 0x02 | 0x01
OUTLINES_NOSELECT = 0x10 | 0x01

FONTS = {'BioMass': 1, 'Myriad': 2}
TEXT_TEMPLATES = [
    ('BioMassText', 1, LINE, 1000, 40),
    ('MyriadText', 2, LINE, 1000, 40),
    ('MyriadBlock', 2, BLOCK, 700, 160),
    ('MyriadInput', 2, INPUT, 400, 32),
]

SVG = '{http://www.w3.org/2000/svg}'

def svg_contours(d, path, tolerance=1):
    tokens = re.findall(r'[MLCZ]|-?[0-9.]+(?:e-?[0-9]+)?', d)
    if not set(re.findall(r'[A-Za-df-z]', d)) <= set('MLCZ'):
        sys.exit(f'movie.py: {path}: only absolute M L C Z path commands are supported')
    contours, i, cur, start = [], 0, None, None
    pt = lambda x, y: (float(x) * 20, float(y) * 20)

    def cubic(p0, c1, c2, p3, depth=0):
        err = 3 ** 0.5 / 36 * max(abs(p3[k] - 3 * c2[k] + 3 * c1[k] - p0[k]) for k in (0, 1))
        if err <= tolerance or depth >= 6:
            control = tuple((3 * (c1[k] + c2[k]) - p0[k] - p3[k]) / 4 for k in (0, 1))
            return [('Q', control, p3)]
        mid = lambda a, b: ((a[0] + b[0]) / 2, (a[1] + b[1]) / 2)
        ab, bc, cd = mid(p0, c1), mid(c1, c2), mid(c2, p3)
        abc, bcd = mid(ab, bc), mid(bc, cd)
        m = mid(abc, bcd)
        return cubic(p0, ab, abc, m, depth + 1) + cubic(m, bcd, cd, p3, depth + 1)

    while i < len(tokens):
        op = tokens[i]
        if op == 'M':
            cur = start = pt(tokens[i + 1], tokens[i + 2])
            contours.append((start, []))
            i += 3
        elif op == 'L':
            end = pt(tokens[i + 1], tokens[i + 2])
            contours[-1][1].append(('L', end))
            cur, i = end, i + 3
        elif op == 'C':
            c1, c2, end = pt(*tokens[i + 1:i + 3]), pt(*tokens[i + 3:i + 5]), pt(*tokens[i + 5:i + 7])
            contours[-1][1].extend(cubic(cur, c1, c2, end))
            cur, i = end, i + 7
        elif op == 'Z':
            if cur != start:
                contours[-1][1].append(('L', start))
            cur, i = start, i + 1
        else:
            sys.exit(f'movie.py: {path}: unexpected "{op}" in a path')
    return contours

def shape_tag(shape_id, contours, rgb):
    bits, xs, ys, first = Bits(), [], [], True
    bits.put(1, 4)
    bits.put(0, 4)
    for start, edges in contours:
        x, y = round(start[0]), round(start[1])
        xs.append(x), ys.append(y)
        n = signed_bits(x, y)
        bits.put(0, 1)
        bits.put(0b00101 if first else 0b00001, 5)
        bits.put(n, 5)
        bits.put(x, n)
        bits.put(y, n)
        if first:
            bits.put(1, 1)
            first = False
        for edge in edges:
            if edge[0] == 'L':
                ex, ey = round(edge[1][0]), round(edge[1][1])
                dx, dy = ex - x, ey - y
                n = max(signed_bits(dx, dy), 2)
                bits.put(0b11, 2)
                bits.put(n - 2, 4)
                bits.put(1, 1)
                bits.put(dx, n)
                bits.put(dy, n)
            else:
                cx, cy = round(edge[1][0]), round(edge[1][1])
                ex, ey = round(edge[2][0]), round(edge[2][1])
                deltas = (cx - x, cy - y, ex - cx, ey - cy)
                n = max(signed_bits(*deltas), 2)
                bits.put(0b10, 2)
                bits.put(n - 2, 4)
                for v in deltas:
                    bits.put(v, n)
                xs.append(cx), ys.append(cy)
            x, y = ex, ey
            xs.append(x), ys.append(y)
    bits.put(0, 6)
    fill = bytes([1, 0x00]) + bytes(rgb) + bytes([0xff, 0])
    return tag(DEFINE_SHAPE3, struct.pack('<H', shape_id) + rect(min(xs), max(xs), min(ys), max(ys)) + fill + bits.bytes())

def place(depth, character, clip_depth=None):
    if clip_depth is None:
        return tag(PLACE_OBJECT2, bytes([0x06]) + struct.pack('<HH', depth, character) + translate(0, 0))
    return tag(PLACE_OBJECT2, bytes([0x46]) + struct.pack('<HH', depth, character) + translate(0, 0) + struct.pack('<H', clip_depth))

def image_tags(next_id, export, path):
    root = ET.parse(path).getroot()
    clips = {c.get('id'): [p.get('d') for p in c.iter(SVG + 'path')] for c in root.iter(SVG + 'clipPath')}
    tags, inner, depth = b'', b'', 1
    for element in root:
        name = element.tag.replace(SVG, '')
        if name in ('title', 'desc', 'defs'):
            continue
        if name != 'path' or element.get('transform') or not re.fullmatch(r'#[0-9a-fA-F]{6}', element.get('fill') or ''):
            sys.exit(f'movie.py: {path}: <{name}> is outside the supported SVG subset')
        rgb = bytes.fromhex(element.get('fill')[1:])
        clip = element.get('clip-path')
        if clip:
            ref = re.fullmatch(r'url\(#(.+)\)', clip)
            if not ref or ref.group(1) not in clips:
                sys.exit(f'movie.py: {path}: clip-path {clip} not found')
            contours = [c for d in clips[ref.group(1)] for c in svg_contours(d, path)]
            tags += shape_tag(next_id, contours, b'\0\0\0')
            inner += place(depth, next_id, clip_depth=depth + 1)
            next_id, depth = next_id + 1, depth + 1
        tags += shape_tag(next_id, svg_contours(element.get('d'), path), rgb)
        inner += place(depth, next_id)
        next_id, depth = next_id + 1, depth + 1
    inner += tag(SHOW_FRAME, b'') + tag(0, b'')
    tags += tag(DEFINE_SPRITE, struct.pack('<HH', next_id, 1) + inner)
    tags += tag(EXPORT_ASSETS, struct.pack('<HH', 1, next_id) + text(export))
    return tags, next_id + 1

def template(fonts, images=()):
    tags = b''
    for font, font_id in FONTS.items():
        file, name = fonts[font]
        tags += tag(IMPORT_ASSETS2, text(file) + bytes([1, 0]) + struct.pack('<HH', 1, font_id) + text(name))
    next_id = 10
    for export, font_id, flags, width, height in TEXT_TEMPLATES:
        edit_id, sprite_id = next_id, next_id + 1
        next_id += 2
        body = struct.pack('<H', edit_id) + rect(0, width * 20, 0, height * 20) + bytes([flags, OUTLINES_NOSELECT if flags & 0x08 else 0x01])
        body += struct.pack('<HH', font_id, 24 * 20) + bytes([0x46, 0xAD, 0xDF, 0xFF])
        if flags & 0x02:
            body += struct.pack('<H', 64)
        body += text('') + text('')
        tags += tag(DEFINE_EDIT_TEXT, body)
        inner = tag(PLACE_OBJECT2, bytes([0x26]) + struct.pack('<HH', 1, edit_id) + translate(0, 0) + text('tf')) + tag(SHOW_FRAME, b'') + tag(0, b'')
        tags += tag(DEFINE_SPRITE, struct.pack('<HH', sprite_id, 1) + inner)
        tags += tag(EXPORT_ASSETS, struct.pack('<HH', 1, sprite_id) + text(export))
    for export, path in images:
        image, next_id = image_tags(next_id, export, path)
        tags += image
    tags += tag(DO_ACTION, bytes([0]))
    tags += tag(SHOW_FRAME, b'') + tag(0, b'')
    body = rect(0, 1280 * 20, 0, 720 * 20) + struct.pack('<HH', 30 << 8, 1) + tags
    return b'FWS' + bytes([8]) + struct.pack('<I', 8 + len(body)) + body

def draw_list(path, name, tolerance=20):
    root = ET.parse(path).getroot()
    clips = {c.get('id'): [p.get('d') for p in c.iter(SVG + 'path')] for c in root.iter(SVG + 'clipPath')}
    ops, shapes = [], []

    def add(contours, rgb, mask):
        first = len(ops)
        for start, edges in contours:
            ops.append((0, start[0] / 20, start[1] / 20, 0, 0))
            for e in edges:
                if e[0] == 'L':
                    ops.append((1, e[1][0] / 20, e[1][1] / 20, 0, 0))
                else:
                    ops.append((2, e[2][0] / 20, e[2][1] / 20, e[1][0] / 20, e[1][1] / 20))
        shapes.append((rgb, mask, first, len(ops) - first))

    for element in root:
        tagname = element.tag.replace(SVG, '')
        if tagname in ('title', 'desc', 'defs'):
            continue
        if tagname != 'path' or element.get('transform') or not re.fullmatch(r'#[0-9a-fA-F]{6}', element.get('fill') or ''):
            sys.exit(f'movie.py: {path}: <{tagname}> is outside the supported SVG subset')
        mask = -1
        clip = element.get('clip-path')
        if clip:
            ref = re.fullmatch(r'url\(#(.+)\)', clip)
            if not ref or ref.group(1) not in clips:
                sys.exit(f'movie.py: {path}: clip-path {clip} not found')
            add([c for d in clips[ref.group(1)] for c in svg_contours(d, path, tolerance)], 0, -2)
            mask = len(shapes) - 1
        add(svg_contours(element.get('d'), path, tolerance), int(element.get('fill')[1:], 16), mask)
    out = [f'// Generated by asi/core/ui/overlay/movie.py from {os.path.basename(path)}: {len(shapes)} shapes, {len(ops)} drawing commands.\n',
           f'DrawOp const k{name}Ops[] = {{\n']
    out += [f'    {{{k}, {x:.2f}f, {y:.2f}f, {cx:.2f}f, {cy:.2f}f}},\n' for k, x, y, cx, cy in ops]
    out += [f'}};\nsize_t const k{name}OpCount = {len(ops)};\n', f'DrawShape const k{name}Shapes[] = {{\n']
    out += [f'    {{0x{rgb:06x}, {mask}, {first}, {count}}},\n' for rgb, mask, first, count in shapes]
    out += [f'}};\nsize_t const k{name}ShapeCount = {len(shapes)};\n']
    return ''.join(out)

def palette(declared, game):
    struct = re.search(r'struct Palette \{(.*?)\n\};', open(declared).read(), re.S)
    members = re.findall(r'^    (?:Rgb|Percent) (\w+);', struct.group(1), re.M) if struct else []
    values = re.findall(r'^    \.(\w+) = (0x[0-9A-F]{6}|\d+),$', open(game).read(), re.M)
    if not members or [name for name, _ in values] != members:
        sys.exit(f'movie.py: {game} has not exactly the values {declared} declares, in its order: '
                 f'{sorted(set(members) ^ {name for name, _ in values}) or "another order, or one twice"}')
    return ''.join(f'var {re.sub("([A-Z])", r"_\1", name).upper()} = {value};\n' for name, value in values)

def main():
    p = argparse.ArgumentParser()
    p.add_argument('--ffdec')
    p.add_argument('--script')
    p.add_argument('--palette', help='core/ui/palette.hpp: the colours a game gives')
    p.add_argument('--game-palette', help="the game's palette.hpp: their values")
    p.add_argument('--out', required=True)
    p.add_argument('--swf')
    p.add_argument('--font', action='append', default=[], help='<name>=<file>:<export name>, one for each of ' + ', '.join(FONTS))
    p.add_argument('--image', action='append', default=[], help='<export name>=<file.svg>')
    p.add_argument('--draw-list', help='<name>=<file.svg>: write the SVG as drawing commands (C++) instead of a movie')
    a = p.parse_args()
    if a.draw_list:
        name, svg = a.draw_list.split('=', 1)
        with open(a.out, 'w') as f:
            f.write(draw_list(svg, name))
        return
    if not a.ffdec or not a.script or not a.palette or not a.game_palette:
        sys.exit('movie.py: --ffdec, --script, --palette and --game-palette are needed for a movie')
    colours = palette(a.palette, a.game_palette)
    fonts = {}
    for f in a.font:
        m = re.fullmatch(r'(\w+)=([^:]+):(.+)', f)
        if not m or m.group(1) not in FONTS or m.group(1) in fonts:
            sys.exit(f'movie.py: --font {f}: not <name>=<file>:<export name>, an unknown font or one given twice')
        fonts[m.group(1)] = m.groups()[1:]
    if len(fonts) != len(FONTS):
        sys.exit(f'movie.py: --font is needed for each of {", ".join(FONTS)}')
    images = [tuple(i.split('=', 1)) for i in a.image]
    with tempfile.TemporaryDirectory() as tmp:
        base = os.path.join(tmp, 'template.swf')
        with open(base, 'wb') as f:
            f.write(template(fonts, images))
        scripts = os.path.join(tmp, 'as', 'scripts', 'frame_1')
        os.makedirs(scripts)
        with open(a.script) as script, open(os.path.join(scripts, 'DoAction.as'), 'w') as f:
            f.write(colours + script.read())
        movie = os.path.join(tmp, 'movie.swf')
        run = subprocess.run(['java', '-jar', a.ffdec, '-importScript', base, movie, os.path.join(tmp, 'as')],
                             capture_output=True, text=True)
        if run.returncode != 0 or not os.path.exists(movie) or os.path.getsize(movie) <= len(template(fonts, images)):
            sys.exit(f'movie.py: FFDec did not compile {a.script}:\n{run.stdout}\n{run.stderr}')
        data = open(movie, 'rb').read()
    if a.swf:
        with open(a.swf, 'wb') as f:
            f.write(data)
    with open(a.out, 'w') as f:
        f.write(f'// Generated by asi/core/ui/overlay/movie.py from {os.path.basename(a.script)}: {len(data)} bytes.\n')
        for i in range(0, len(data), 24):
            f.write(','.join(str(b) for b in data[i:i + 24]) + ',\n')

if __name__ == '__main__':
    main()
