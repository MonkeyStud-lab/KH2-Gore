"""Build the four BloodFX ground decals from the local cooked pak and KH2 Steam BARs.

Usage: python tools/make_ground_decals.py BloodFX.pak 00effect.bar P_EX100.a.us output
Requires Pillow with BC4 decoding. Inputs are identified by digest before using
their package layouts. The original native system effects are preserved byte-for-byte.
"""
import argparse
import hashlib
from pathlib import Path
import struct

from PIL import Image, ImageFilter


# BloodFX ModActor material imports 42..45 (UE FName numbers 11 and 12
# resolve to suffixes _10 and _11). Their texture imports select these masks.
MASKS = ("T_BloodSplotch_02", "T_BloodSpots_01", "T_BloodSplatter_01", "T_BloodDirectionalSpots_01")
FIRST_EFFECT = 0x6B10
PAK_SHA = "faef98aab0730ae8dcc0e513f511e17e6ebe4e4209131287bd7efc201cc2da45"
SYSTEM_SHA = "d90059da299683225923857046519b88b0bfba79c37bc0c6a3628b6dc0c23caf"
SORA_SHA = "ddbb877b6d02dedcabb4ae5652b2d18ca9153e333dafe1de427a4b86459b419c"


def verified(path, digest):
    data = path.read_bytes()
    if hashlib.sha256(data).hexdigest() != digest:
        raise ValueError(f"Unsupported input revision: {path}")
    return data


def u32(data, pos):
    return struct.unpack_from("<I", data, pos)[0]


def vector(data, pos):
    return struct.unpack_from(f"<{u32(data, pos)}I", data, pos + 4)


def words(values):
    return struct.pack(f"<{len(values)}I", *values)


def align(data):
    return data + bytes(-len(data) % 16)


def masks_from_pak(pak):
    # This verified pak stores uncompressed legacy UE packages sequentially.
    footer = pak.rindex(b"\xe1\x12\x6f\x5a")
    index_start = struct.unpack_from("<Q", pak, footer + 8)[0]
    entries = []
    pos = 0
    while pos < index_start:
        offset, size, unpacked, compression = struct.unpack_from("<QQQI", pak, pos)
        if offset or size != unpacked or compression or pos + 53 + size > index_start:
            raise ValueError("Unexpected pak entry")
        data = memoryview(pak)[pos + 53:pos + 53 + size]
        if hashlib.sha1(data).digest() != pak[pos + 28:pos + 48]:
            raise ValueError("Bad pak entry checksum")
        entries.append(data)
        pos += 53 + size

    masks = {}
    for i, entry in enumerate(entries):
        if entry[:4] != b"\xc1\x83\x2a\x9e":
            continue
        header = bytes(entry)
        path_len = u32(header, 32)
        name = header[36:36 + path_len - 1].split(b"/")[-1].decode()
        if name not in MASKS:
            continue
        bulk, export = entries[i + 1], bytes(entries[i + 2])
        pf = export.index(b"PF_BC4\x00")
        width, height = struct.unpack_from("<II", export, pf - 16)
        length, disk_size, offset = struct.unpack_from("<IIQ", export, pf + 19)
        if length != disk_size or length != (width * height // 2) or offset + length > len(bulk):
            raise ValueError(f"Invalid BC4 mip for {name}")
        masks[name] = Image.frombytes("L", (width, height), bytes(bulk[offset:offset + length]), "bcn", 4)
    return [masks[name] for name in MASKS]


def groups(dpd):
    offset = 4
    result = []
    for _ in range(5):
        offsets = vector(dpd, offset)
        result.append(offsets)
        offset += 4 + 4 * len(offsets)
    return result


def sprite_program(template, shape_id):
    # The source is a one-entry native shape program. Keep the original
    # local-variable layout, use its ordinary world draw matrix, and make
    # the color/scale constant. The C++ mark owns orientation and fade.
    blob = bytearray(template)
    # The native loader consults these bitfields before uploading resources.
    blob[176:192] = (1 << shape_id).to_bytes(16, "little")
    blob[192:208] = (1 << shape_id).to_bytes(16, "little")
    start = 0x110
    entry, = vector(blob, start + u32(blob, start + 12))
    base = start + entry
    frames = 4096 * 4096
    struct.pack_into("<4I", blob, base + 16, 0, frames, 0x70000000, 0x70000000)
    struct.pack_into("<I", blob, start, frames)
    count = struct.unpack_from("<H", blob, base + 38)[0]
    for i in range(count):
        pos = base + 40 + i * 16
        code, stride, keys, params, uses = struct.unpack_from("<IHHII", blob, pos)
        loc = start + params
        if code in (31, 39, 42, 43):
            # Keep the table size and terminator; make every keyed value constant.
            for k in range(keys):
                v = loc + k * stride + 4
                if code == 42:
                    struct.pack_into("<3f", blob, v, 1., 1., 1.)
                elif code == 43:
                    struct.pack_into("<4h", blob, v, *(0x4000,) * 4)
                else:
                    blob[v:v + stride - 4] = bytes(stride - 4)
        elif code == 113:
            struct.pack_into("<I", blob, pos, 112)  # pppDrawMatrix, full world transform
        elif code == 125:
            struct.pack_into("<f", blob, loc + 12, 0.)  # disable template depth bias
        elif code == 142:
            struct.pack_into("<I", blob, loc + 4, shape_id)
    ids = start + u32(blob, start + 8)
    for i, code in enumerate(vector(blob, ids)):
        if code == 113:
            struct.pack_into("<I", blob, ids + 4 + 4 * i, 112)
    return blob


def make_dpd(sora, masks):
    # Reuse the game's single-quad data layout and four non-overlapping
    # texture slots. Only the additional DPD owns these textures and programs.
    pax = sora[64:]
    dpx = pax[u32(pax, 12):]
    offsets = vector(dpx, 16 + 32 * u32(dpx, 12))
    plain = dpx[offsets[1]:offsets[2]]
    art = dpx[offsets[3]:]
    pd = groups(plain)[0]
    _, textures, shapes, _, _ = groups(art)
    particle = plain[pd[2]:pd[3]]
    shape = art[shapes[8]:shapes[8] + 112]
    sections = [[], [], [], [], []]
    for i, (mask, slot) in enumerate(zip(masks, (0, 1, 3, 4))):
        sections[0].append(sprite_program(particle, i))
        head = art[textures[slot]:textures[slot] + 32]
        width, height = struct.unpack_from("<hh", head, 12)
        pixels = mask.resize((width, height), Image.Resampling.LANCZOS).tobytes()
        palette = bytearray(1024)
        for value in range(256):
            # PSMT8 uses the PS2 CSM1 palette ordering.
            index = (value & 0xe7) | ((value & 8) << 1) | ((value & 16) >> 1)
            struct.pack_into("4B", palette, index * 4, 255, 255, 255, round(value * 128 / 255))
        sections[1].append(head + pixels + palette)
        quad = bytearray(shape)
        struct.pack_into("<h", quad, 0, i)
        quad[64:72] = head[16:24]  # shape TEX0 points at this texture and palette
        # The KH sprite uses fixed-point XY and UV at 1/16 units.
        struct.pack_into("<8h", quad, 80, -512, -512, 512, 512, 8, 8, (width-1)*16, (height-1)*16)
        quad[96:104] = bytes((128, 128, 128, 128, 0x44, 0, 0x43, 0))
        sections[2].append(quad)
    header_size = 4 + sum(4 + 4 * len(section) for section in sections) + 16
    first = (header_size + 15) // 16 * 16 + 16
    table, body = bytearray(words([150])), bytearray()
    for section in sections:
        table.extend(words([len(section)]))
        for part in section:
            table.extend(words([first + len(body)]))
            body.extend(align(part))
    table.extend(words([12288, 12544, 15872, 15904]))
    return bytes(table) + bytes(first - len(table)) + body


def extend_system(system, dpd):
    # 00effect.bar has one syst PAX. The existing PAX recipes, flags and
    # original DPD are retained; only directory offsets and counts change.
    pax = system[32:]
    prefix = pax[:u32(pax, 12)]
    dpx = pax[len(prefix):]
    old_count = u32(dpx, 12)
    old_dpd, = vector(dpx, 16 + 32 * old_count)
    entries = bytearray(dpx[16:16 + 32 * old_count])
    new_offset = len(align(bytes(16 + len(entries) + 32 * len(MASKS) + 12))) + 96
    for i in range(old_count):
        struct.pack_into("<I", entries, 32 * i, new_offset)
    original = dpx[old_dpd:]
    new_dpd = new_offset + len(align(original))
    for i in range(len(MASKS)):
        entries.extend(struct.pack("<8I", new_dpd, i, FIRST_EFFECT + i, 0, 0, 0, 0, 0))
    header = dpx[:12] + words([old_count + len(MASKS)]) + entries + words([2, new_offset, new_dpd])
    expanded = prefix + align(header) + bytes(64) + bytes([255])*32 + align(original) + dpd
    return system[:28] + words([len(expanded)]) + expanded


def original_masks():
    """Four deterministic, original silhouettes for installations without BloodFX."""
    import math
    import random
    from PIL import ImageDraw
    masks=[]
    for index in range(4):
        rng=random.Random(56391+index)
        image=Image.new("L",(512,512))
        draw=ImageDraw.Draw(image)
        for island in range([34,65,46,42][index]):
            angle=rng.uniform(0,math.tau)
            distance=rng.uniform(0,195)
            x=256+distance*math.cos(angle)
            y=256+distance*math.sin(angle)*(.46 if index==3 else .84)
            radius=rng.uniform(3,16) if island else [80,25,65,50][index]
            outline=[]
            for i in range(40):
                a=i*math.tau/40
                r=radius*rng.uniform(.74,1.22)
                if index==2 and i%8==0: r*=1.6
                outline.append((x+r*math.cos(a),y+r*math.sin(a)))
            draw.polygon(outline,fill=rng.randrange(195,256))
        masks.append(image.filter(ImageFilter.GaussianBlur(.85)))
    return masks

def build(args):
    masks = original_masks() if str(args.pak)=="original" else masks_from_pak(verified(args.pak, PAK_SHA))
    # BloodFX adds 180 degrees of decal roll to materials 10 and 11.
    masks[2:] = [mask.transpose(Image.Transpose.ROTATE_180) for mask in masks[2:]]
    dpd = make_dpd(verified(args.sora, SORA_SHA), masks)
    system = extend_system(verified(args.system, SYSTEM_SHA), dpd)
    args.output.mkdir(parents=True, exist_ok=True)
    (args.output / "00effect.bar").write_bytes(system)
    for i, mask in enumerate(masks):
        # A white texture receives the same deep red tint as the native version.
        # Preserve the entire BC4 mip as PNG alpha for the HD renderer.
        rgba = Image.new("RGBA", mask.size, "white")
        rgba.putalpha(mask)
        rgba.save(args.output / f"-{i}.png")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("pak", "system", "sora", "output"):
        parser.add_argument(key, type=Path)
    build(parser.parse_args())
