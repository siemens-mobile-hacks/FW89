# SPDX-License-Identifier: MIT
"""The .m3g files of FW89's M3G test MIDlet (test/java/midlets/m3g), written here from the
JSR-184 file format (M3G 1.1, "File Format"): a header section, then the objects in a zlib
section, each object referring only to the ones before it.

scene() is a World with a camera, a light, fog, a background picture, a lit textured cube
turned by a SLERP track, a morphing mesh whose weights a track moves, a skinned bar bent by a
bone's orientation track and a sprite. Everything in it is made here.
"""
import math
import struct
import zlib

IDENT = bytes([0xAB, 0x4A, 0x53, 0x52, 0x31, 0x38, 0x34, 0xBB, 0x0D, 0x0A, 0x1A, 0x0A])

# object types
T_HEADER, T_CONTROLLER, T_TRACK, T_APPEARANCE, T_BACKGROUND, T_CAMERA, T_COMPOSITING = range(7)
T_FOG, T_POLYGON, T_GROUP, T_IMAGE, T_STRIPS, T_LIGHT, T_MATERIAL, T_MESH, T_MORPHING = range(7, 16)
T_SKINNED, T_TEXTURE, T_SPRITE, T_KEYFRAMES, T_VERTICES, T_VBUFFER, T_WORLD = range(16, 23)


def u8(v): return struct.pack('<B', v)
def u16(v): return struct.pack('<H', v)
def u32(v): return struct.pack('<I', v)
def i32(v): return struct.pack('<i', v)
def f32(*v): return struct.pack(f'<{len(v)}f', *v)
def boolean(v): return u8(1 if v else 0)
def rgb(c): return bytes([c >> 16 & 255, c >> 8 & 255, c & 255])
def rgba(c): return rgb(c) + u8(c >> 24 & 255)


class File:
    def __init__(self):
        self.objects = []

    def add(self, kind, data):
        self.objects.append((kind, data))
        return len(self.objects) + 1  # 0 is null, 1 the header

    def ref(self, i):
        return u32(i or 0)

    def bytes(self, compress=True):
        body = b''.join(u8(k) + u32(len(d)) + d for k, d in self.objects)

        def section(objects, compress):
            data = zlib.compress(objects, 9) if compress else objects
            head = u8(1 if compress else 0) + u32(len(data) + 13) + u32(len(objects))
            return head + data + u32(zlib.adler32(head + data))
        content = section(body, compress)

        def header(total):
            h = bytes([1, 0]) + boolean(False) + u32(total) + u32(len(body) + 64) + \
                b'FW89 test scene\0'
            return section(u8(T_HEADER) + u32(len(h)) + h, False)
        total = len(IDENT) + len(header(0)) + len(content)
        return IDENT + header(total) + content


def object3d(user_id=0, tracks=()):
    return u32(user_id) + u32(len(tracks)) + b''.join(u32(t) for t in tracks) + u32(0)


def transformable(t=None, s=None, angle=0.0, axis=(0, 0, 1)):
    if t is None and s is None and angle == 0:
        return boolean(False) + boolean(False)
    return boolean(True) + f32(*(t or (0, 0, 0))) + f32(*(s or (1, 1, 1))) + f32(angle) + \
        f32(*axis) + boolean(False)


def node(alpha=255, picking=True):
    return boolean(True) + boolean(picking) + u8(alpha) + u32(0xFFFFFFFF) + boolean(False)


def vertex_array(f, comps, values, size=2):
    n = len(values) // comps
    fmt = '<b' if size == 1 else '<h'
    return f.add(T_VERTICES, object3d() + u8(size) + u8(comps) + u8(0) + u16(n) +
                 b''.join(struct.pack(fmt, v) for v in values))


def vertex_buffer(f, pos, pos_scale=1.0, pos_bias=(0, 0, 0), normals=0, colors=0, tex=(),
                  color=0xFFFFFFFF):
    d = object3d() + rgba(color) + u32(pos) + f32(*pos_bias) + f32(pos_scale) + u32(normals) + \
        u32(colors) + u32(len(tex))
    for array, scale, bias in tex:
        d += u32(array) + f32(*bias) + f32(scale)
    return f.add(T_VBUFFER, d)


def strips(f, indices, lengths):
    return f.add(T_STRIPS, object3d() + u8(130) + u32(len(indices)) +
                 b''.join(u16(i) for i in indices) + u32(len(lengths)) +
                 b''.join(u32(n) for n in lengths))


def material(f, ambient, diffuse, emissive=0, specular=0, shininess=0.0, tracking=False):
    return f.add(T_MATERIAL, object3d() + rgb(ambient) + rgba(diffuse) + rgb(emissive) +
                 rgb(specular) + f32(shininess) + boolean(tracking))


def polygon_mode(f, culling=160, shading=165, winding=168, two_sided=False):
    return f.add(T_POLYGON, object3d() + u8(culling) + u8(shading) + u8(winding) +
                 boolean(two_sided) + boolean(False) + boolean(True))


def compositing(f, blending=68, threshold=0, depth_test=True, depth_write=True):
    return f.add(T_COMPOSITING, object3d() + boolean(depth_test) + boolean(depth_write) +
                 boolean(True) + boolean(True) + u8(blending) + u8(threshold) + f32(0, 0))


def appearance(f, material=0, polygon=0, compositing=0, fog=0, textures=(), layer=0):
    return f.add(T_APPEARANCE, object3d() + u8(layer) + u32(compositing) + u32(fog) +
                 u32(polygon) + u32(material) + u32(len(textures)) +
                 b''.join(u32(t) for t in textures))


def image(f, fmt, w, h, pixels):
    return f.add(T_IMAGE, object3d() + u8(fmt) + boolean(False) + u32(w) + u32(h) + u32(0) +
                 u32(len(pixels)) + pixels)


def texture(f, img, blending=227, wrap=241, filt=210):
    return f.add(T_TEXTURE, object3d() + transformable() + u32(img) + rgb(0) + u8(blending) +
                 u8(wrap) + u8(wrap) + u8(208) + u8(filt))


def keyframes(f, interpolation, times, values, duration, comps, repeat=193):
    d = object3d() + u8(interpolation) + u8(repeat) + u8(0) + u32(duration) + u32(0) + \
        u32(len(times) - 1) + u32(comps) + u32(len(times))
    for t, v in zip(times, values):
        d += u32(t) + f32(*v)
    return f.add(T_KEYFRAMES, d)


def controller(f, speed=1.0):
    return f.add(T_CONTROLLER, object3d() + f32(speed, 1.0) + i32(0) + i32(0) + f32(0) + i32(0))


def track(f, seq, ctrl, prop):
    return f.add(T_TRACK, object3d() + u32(seq) + u32(ctrl) + u32(prop))


def quat(axis, deg):
    a = math.radians(deg) / 2
    n = math.sqrt(sum(c * c for c in axis))
    return tuple(c / n * math.sin(a) for c in axis) + (math.cos(a),)


def checker(w, h, a, b, cell):
    return b''.join(bytes(rgb(a if ((x // cell + y // cell) & 1) else b))
                    for y in range(h) for x in range(w))


CUBE_FACES = (  # normal, then the four corners counter-clockwise seen from outside
    ((0, 0, 1), ((-1, -1, 1), (1, -1, 1), (1, 1, 1), (-1, 1, 1))),
    ((0, 0, -1), ((1, -1, -1), (-1, -1, -1), (-1, 1, -1), (1, 1, -1))),
    ((1, 0, 0), ((1, -1, 1), (1, -1, -1), (1, 1, -1), (1, 1, 1))),
    ((-1, 0, 0), ((-1, -1, -1), (-1, -1, 1), (-1, 1, 1), (-1, 1, -1))),
    ((0, 1, 0), ((-1, 1, 1), (1, 1, 1), (1, 1, -1), (-1, 1, -1))),
    ((0, -1, 0), ((-1, -1, -1), (1, -1, -1), (1, -1, 1), (-1, -1, 1))),
)


def cube(f, tex):
    pos, nrm, tc, idx = [], [], [], []
    for k, (n, corners) in enumerate(CUBE_FACES):
        for c, uv in zip(corners, ((0, 1), (1, 1), (1, 0), (0, 0))):
            pos += [v * 64 for v in c]
            nrm += [v * 127 for v in n]
            tc += uv
        idx += [k * 4, k * 4 + 1, k * 4 + 3, k * 4 + 2]
    p = vertex_array(f, 3, pos)
    nm = vertex_array(f, 3, nrm, 1)
    t = vertex_array(f, 2, tc)
    vb = vertex_buffer(f, p, 1 / 64, normals=nm, tex=((t, 1.0, (0, 0, 0)),))
    ib = strips(f, idx, [4] * 6)
    m = material(f, 0x404040, 0xFFFFFFFF, 0, 0x808080, 24.0)
    ap = appearance(f, m, polygon_mode(f), textures=(tex,))
    return vb, ib, ap


def scene():
    f = File()
    tex = texture(f, image(f, 99, 16, 16, checker(16, 16, 0xF0C040, 0x3060C0, 4)))
    bg_img = image(f, 99, 8, 8, b''.join(bytes(rgb(0x102030 + (y * 12 << 16) + (x * 10 << 8)))
                                         for y in range(8) for x in range(8)))
    bg = f.add(T_BACKGROUND, object3d() + rgba(0xFF000020) + u32(bg_img) + u8(33) + u8(33) +
               i32(0) + i32(0) + i32(16) + i32(16) + boolean(True) + boolean(True))
    fog = f.add(T_FOG, object3d() + rgb(0x203040) + u8(81) + f32(6.0, 20.0))
    ctrl = controller(f)

    # the cube, turning once in 4 s about a tilted axis
    vb, ib, ap = cube(f, tex)
    turn = keyframes(f, 177, [0, 1000, 2000, 3000],
                     [quat((1, 2, 0), a) for a in (0, 90, 180, 270)], 4000, 4)
    t_turn = track(f, turn, ctrl, 268)
    cube_mesh = f.add(T_MESH, object3d(10, (t_turn,)) + transformable(t=(-1.4, 0.6, 0)) +
                      node() + u32(vb) + u32(1) + u32(ib) + u32(ap))

    # a morphing diamond: base, a tall target, a wide target; the weights swing in 2 s
    base = [0, 60, 0, -50, 0, 0, 0, -60, 0, 50, 0, 0, 0, 0, 40]
    tall = [0, 110, 0, -30, 0, 0, 0, -110, 0, 30, 0, 0, 0, 0, 40]
    wide = [0, 30, 0, -110, 0, 0, 0, -30, 0, 110, 0, 0, 0, 0, 40]
    cols = [255, 60, 60, 60, 255, 60, 60, 60, 255, 255, 255, 60, 255, 255, 255]
    col = vertex_array(f, 3, [c - 256 if c > 127 else c for c in cols], 1)
    morph_ib = strips(f, [4, 0, 1, 4, 1, 2, 4, 2, 3, 4, 3, 0], [3, 3, 3, 3])
    morph_ap = appearance(f, polygon=polygon_mode(f, culling=162), fog=fog)

    def mvb(p):
        return vertex_buffer(f, vertex_array(f, 3, p), 1 / 64, colors=col)
    vbs = [mvb(p) for p in (base, tall, wide)]
    weights = keyframes(f, 176, [0, 1000, 2000], [(0, 1), (1, 0), (0, 1)], 2000, 2)
    t_w = track(f, weights, ctrl, 266)
    morph = f.add(T_MORPHING, object3d(20, (t_w,)) + transformable(t=(1.4, 0.6, 0)) + node() +
                  u32(vbs[0]) + u32(1) + u32(morph_ib) + u32(morph_ap) + u32(2) + u32(vbs[1]) +
                  f32(0) + u32(vbs[2]) + f32(1))

    # a bar of 5 rings along x bent by its second bone
    bar_pos, bar_idx = [], []
    for i in range(5):
        x = -100 + i * 50
        bar_pos += [x, -12, 12, x, 12, 12, x, 12, -12, x, -12, -12]
    for side in range(4):
        strip = []
        for i in range(5):
            strip += [i * 4 + side, i * 4 + (side + 1) % 4]
        bar_idx += strip
    bar_vb = vertex_buffer(f, vertex_array(f, 3, bar_pos), 1 / 100, color=0xFF60D060)
    bar_ib = strips(f, bar_idx, [10] * 4)
    bar_ap = appearance(f, polygon=polygon_mode(f, culling=162, shading=164))
    bend = keyframes(f, 177, [0, 1000, 2000], [quat((0, 0, 1), a) for a in (-50, 50, -50)],
                     2000, 4)
    t_bend = track(f, bend, ctrl, 268)
    bone1 = f.add(T_GROUP, object3d(32, (t_bend,)) + transformable() + node() + u32(0))
    bone0 = f.add(T_GROUP, object3d(31) + transformable() + node() + u32(1) + u32(bone1))
    skeleton = f.add(T_GROUP, object3d(30) + transformable() + node() + u32(1) + u32(bone0))
    skinned = f.add(T_SKINNED, object3d(40) + transformable(t=(0, -1.2, 0)) + node() +
                    u32(bar_vb) + u32(1) + u32(bar_ib) + u32(bar_ap) + u32(skeleton) + u32(3) +
                    u32(bone0) + u32(0) + u32(12) + i32(1) +
                    u32(bone1) + u32(8) + u32(12) + i32(1) + u32(bone0) + u32(8) + u32(4) + i32(1))

    # a sprite with transparent corners, blended
    spr_px = b''
    for y in range(8):
        for x in range(8):
            d = (x - 3.5) ** 2 + (y - 3.5) ** 2
            spr_px += rgba(0xFFFFE080 if d < 12 else 0)
    spr_img = image(f, 100, 8, 8, spr_px)
    spr_ap = appearance(f, compositing=compositing(f, 64, depth_write=False), layer=1)
    sprite = f.add(T_SPRITE, object3d(50) + transformable(t=(0, 1.6, 0), s=(0.8, 0.8, 0.8)) +
                   node() + u32(spr_img) + u32(spr_ap) + boolean(True) + i32(0) + i32(0) +
                   i32(8) + i32(8))

    cam = f.add(T_CAMERA, object3d(1) + transformable(t=(0, 0, 6)) + node() + u8(50) +
                f32(50, 1.0, 1.0, 50))
    light = f.add(T_LIGHT, object3d(2) + transformable(angle=-30, axis=(1, 1, 0)) + node() +
                  f32(1, 0, 0) + rgb(0xFFFFFF) + u8(129) + f32(1.0, 45, 0))
    amb = f.add(T_LIGHT, object3d(3) + transformable() + node() + f32(1, 0, 0) + rgb(0x404040) +
                u8(128) + f32(1.0, 45, 0))
    children = [cam, light, amb, cube_mesh, morph, skinned, sprite]
    f.add(T_WORLD, object3d(100) + transformable() + node() + u32(len(children)) +
          b''.join(u32(c) for c in children) + u32(cam) + u32(bg))
    return f.bytes()


if __name__ == '__main__':
    import sys
    sys.stdout.buffer.write(scene())
