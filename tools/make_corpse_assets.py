"""Build native KH2 corpse particle models from the private mesh export.
Inputs: mesh directory, stock Sora .a.us, BloodFX system BAR, asset output, rig header.
Requires numpy and Pillow. The generated rig and native effect directory share IDs.
"""
import argparse
import io
import math
import struct as st
from collections import defaultdict
from pathlib import Path

import numpy as np
from PIL import Image

from make_ground_decals import align, groups, u32, vector, verified, words, SORA_SHA

FIRST = 0x7000
MAX_PARTS = 8


def read_mesh(path):
    stream = io.BytesIO(path.read_bytes())
    def integer():
        return st.unpack("<I", stream.read(4))[0]
    n = integer()
    skeleton = [st.unpack("<i3f", stream.read(16)) for _ in range(n)]
    images = []
    for i in range(integer()):
        w, h = integer(), integer()
        images.append(Image.frombytes("RGBA", (w,h), stream.read(4*w*h), "raw", "BGRA"))
    positions, uv, owners, slots = [], [], [], []
    for _ in range(integer()):
        slot, n = integer(), integer()
        v = np.frombuffer(stream.read(24*n), dtype=[("xyz","<f4",3),("uv","<f4",2),("bone","<i4")])
        tri = np.frombuffer(stream.read(integer()*12), dtype="<i4").reshape(-1,3)
        if len(tri):
            positions.extend(v["xyz"][tri]); uv.extend(v["uv"][tri]); slots.extend([slot]*len(tri))
            ids = v["bone"][tri]
            owners.extend(np.where(ids[:,1] == ids[:,2], ids[:,1], ids[:,0]))
    if stream.read(1): raise ValueError("Unexpected trailing mesh data")
    pos = np.asarray(positions, dtype=float)
    # The native bone-world conversion (1A7AF0) flips model Y and Z.
    pos[:,:,1:] *= -1
    bones = np.array([b[1:] for b in skeleton]); bones[:,1:] *= -1
    return pos, np.asarray(uv), np.array(owners), np.array(slots), [b[0] for b in skeleton], bones, images


def partition(pos, owners, parent):
    # Each cut is a complete skeletal subtree. Score cuts by reduction in
    # spatial variance so that a hand, wing or leg beats a tiny helper joint.
    n = len(parent)
    descendants = np.eye(n,dtype=bool)
    for child in range(n):
        p = parent[child]
        while p >= 0 and not descendants[p,child]:
            descendants[p,child] = True
            p = parent[p]
    xyz = pos.mean(axis=1)
    labels = np.zeros(len(pos), dtype=int)
    roots = [-1]
    minimum = max(5,len(pos)//45)
    while len(roots) < MAX_PARTS:
        best = None
        for part in range(len(roots)):
            which = np.where(labels == part)[0]
            if len(which) < 2*minimum: continue
            for b, sub in enumerate(descendants):
                if b in roots: continue
                split = which[sub[owners[which]]]
                n1, n2 = len(split), len(which)-len(split)
                if min(n1,n2) < minimum: continue
                delta = xyz[split].mean(axis=0) - xyz[which].mean(axis=0)
                score = float(delta @ delta) * n1 * len(which)/n2
                if score > 0 and (best is None or score > best[0]):
                    best = score, b, split
        if best is None: break
        _, b, split = best
        labels[split] = len(roots)
        roots.append(b)
    parents = [-1]
    for root in roots[1:]:
        p = parent[root]
        while p >= 0 and p not in roots: p = parent[p]
        parents.append(roots.index(p) if p >= 0 else 0)
    return labels, roots, parents


def atlas_for(path, slots, images):
    used = sorted(set(slots))
    grid = math.ceil(math.sqrt(len(used)))
    cell = 256
    atlas = Image.new("RGBA",(cell*grid,cell*grid))
    for i, slot in enumerate(used):
        hd = path.with_name(f"{path.stem}-{slot}.dds")
        if hd.exists():
            with Image.open(hd) as source: image = source.convert("RGBA")
        elif slot < len(images): image = images[slot]
        else: raise ValueError(f"{path.stem} has no texture {slot}")
        atlas.paste(image.resize((cell,cell),Image.Resampling.LANCZOS), (i%grid*cell,i//grid*cell))
    # A solid texel patch for the internal surfaces at a separated joint.
    atlas.paste((80,9,18,255),(0,0,8,8))
    return atlas, {slot:(i%grid,i//grid) for i,slot in enumerate(used)}, grid


def cap_edges(pos, labels):
    edges = {}
    seams = defaultdict(list)
    for face, part in zip(np.round(pos,3),labels):
        for i in range(3):
            a,b = tuple(face[i]),tuple(face[(i+1)%3])
            if a == b: continue
            key = (a,b) if a<b else (b,a)
            earlier = edges.get(key)
            if earlier is None:
                edges[key]=(part,a,b)
            elif earlier[0] != part:
                other,oa,ob = earlier
                seams[(part,other)].append((b,a))
                seams[(other,part)].append((ob,oa))
    return seams


def texture_data(head, image):
    w,h = st.unpack_from("<hh",head,12)
    rgba = image.resize((w,h),Image.Resampling.LANCZOS)
    indexed = rgba.quantize(colors=256,method=Image.Quantize.FASTOCTREE)
    palette = bytearray(1024)
    colors = indexed.getpalette("RGBA")
    for i in range(len(colors)//4):
        sw = (i&0xe7)|((i&8)<<1)|((i&16)>>1)
        r,g,b,a = colors[i*4:i*4+4]
        st.pack_into("4B",palette,sw*4,r,g,b,round(a*128/255))
    return head+indexed.tobytes()+palette


def program(template, part, extent):
    # Isolate the stock pppDrawMdl3 entry and retain its variable offsets.
    base = 0x110
    entry = vector(template,base+u32(template,base+12))[-1]
    obj = base+entry
    count = st.unpack_from("<H",template,obj+38)[0]
    hdr = bytearray(template[:base])
    for corner in range(8):
        offset = corner * 16
        signs = st.unpack_from("<3f", template, offset)
        st.pack_into("<4f", hdr, offset, *(math.copysign(e+1, s) for e,s in zip(extent,signs)), 1.)
    hdr[176:240] = bytes(64)
    hdr[176] = 1
    hdr[208:224] = (1<<part).to_bytes(16,"little")
    payload = bytearray(16+40+16*count)
    payload[16:56] = template[obj:obj+40]
    st.pack_into("<ii4ii h",payload,24,0,0,0,4096*4096,0x70000000,0x70000000,384,0)
    codes = []
    for j in range(count):
        at = obj+40+16*j
        code,stride,keys,params,uses = st.unpack_from("<IHHII",template,at)
        codes.append(code)
        end = u32(template,at+24) if j+1<count else u32(template,obj+4)
        par = bytearray(template[base+params:base+params+stride])
        par[:4]=bytes(4)
        if code < 44: par[4:]=bytes(stride-4)
        if code==42: st.pack_into("<3f",par,4,1.,1.,1.)
        if code==43: st.pack_into("<4h",par,4,*(0x4000,)*4)
        if code==124: st.pack_into("<f",par,12,0.)
        if code==137: st.pack_into("<I",par,4,part)
        start=len(payload);payload+=par+words([0xfffff000])
        use_at=len(payload);payload+=template[base+uses:base+end]
        st.pack_into("<IHHII",payload,56+16*j,code,stride,1,start,use_at)
    cv=len(payload);payload+=template[base+u32(template,obj+4):base+u32(template,obj)]
    st.pack_into("<II",payload,16,len(payload),cv)
    payload+=words([0])
    ids=len(payload);payload+=words([len(codes),*codes])
    addr=len(payload);payload+=words([1,16])
    st.pack_into("<4I",payload,0,4096*4096,0,ids,addr)
    return align(hdr+payload)


def native_model(index, positions, uvs, center, texture):
    # OMD type 2 uses one textured Gouraud triangle per 32-byte record.
    verts, inv = np.unique(np.rint((positions-center)*16).astype(np.int32).reshape(-1,3),axis=0,return_inverse=True)
    if np.max(np.abs(verts)) > 32767 or len(verts)>32767 or len(positions)>32767:
        raise ValueError("OMD coordinate or index out of range")
    faces = len(positions)
    records = bytearray()
    for indices, uv in zip(inv.reshape(-1,3),uvs):
        records.extend(bytes([128])*12)
        records.extend(st.pack("<4H6H",*indices,0,*uv.reshape(-1)))
    prim = bytearray()
    for start in range(0,faces,32):
        count=min(32,faces-start)
        prim+=st.pack("<BBH4x",0,2,count)+texture[16:24]+records[32*start:32*(start+count)]
    prim+=bytes([255,255])+bytes(14)
    prim=align(prim)
    vertex_offset=32+len(prim)
    end=vertex_offset+6*len(verts)
    head=st.pack("<H6xI4x",index,faces*272)
    omd=st.pack("<4I3H2B2HI",7,32,vertex_offset,end,faces,len(verts),0,0x44,0,index,0,0)
    return align(head+omd+prim+verts.astype("<i2").tobytes())


def make_enemy(path, template, texhead, first):
    pos,uv,owners,slots,parents,bones,images=read_mesh(path)
    labels,roots,connections=partition(pos,owners,parents)
    atlas,cells,grid=atlas_for(path,slots,images)
    tex=texture_data(texhead,atlas)
    # Clamp to half-texel inside each atlas tile. Preserve the original 1.0 UV endpoint.
    uv=np.where((uv>=0)&(uv<=1),uv,uv-np.floor(uv))
    for slot,(x,y) in cells.items(): uv[slots==slot]=(uv[slots==slot]*.996+.002+[x,y])/grid
    uv=np.rint(uv*[127*16,63*16]+8).astype(int)
    caps=cap_edges(pos,labels)
    models=[]; rig=[]; programs=[]
    for i,root in enumerate(roots):
        faces=pos[labels==i];coords=faces.reshape(-1,3); center=(coords.min(0)+coords.max(0))*.5
        anchor=bones[root] if root>=0 else center
        tip=coords[np.argmax(np.linalg.norm(coords-anchor,axis=1))]
        if root<0: anchor=center-(tip-center)*.6
        if np.linalg.norm(tip-anchor)<1: tip=anchor+np.array([0,-1.,0])
        u=uv[labels==i]
        for (piece,_),edges in caps.items():
            if piece!=i: continue
            middle=np.mean(edges,axis=(0,1))
            cap=np.array([[a,b,middle] for a,b in edges])
            faces=np.concatenate((faces,cap));u=np.concatenate((u,np.full((len(cap),3,2),8,int)))
        radius=max(2,min(24,float(np.linalg.norm(coords.std(0))*.28)))
        # Three real bone landmarks recover a rigid transform from the final
        # animated pose. Prefer bones that actually influence this piece.
        ids=np.unique(owners[labels==i])
        if len(ids)<3: ids=np.arange(len(bones))
        b0=int(ids[np.argmin(np.linalg.norm(bones[ids]-anchor,axis=1))])
        b1=int(ids[np.linalg.norm(bones[ids]-bones[b0],axis=1).argmax()])
        side=np.linalg.norm(np.cross(bones[ids]-bones[b0],bones[b1]-bones[b0]),axis=1)
        b2=int(ids[side.argmax()])
        ids=[b0,b1,b2]
        rig.append((connections[i],first+i,anchor,tip,center,radius,ids,bones[ids],len(faces)*272+8192))
        programs.append(program(template,i,np.max(np.abs(faces-center),axis=(0,1))))
        models.append(native_model(i,faces,u,center,texhead))
    sections=[programs,[tex],[],models,[]]
    start=len(align(bytes(4+sum(4+len(s)*4 for s in sections)+16)))+16
    header=bytearray(words([150]));body=bytearray()
    for section in sections:
        header+=words([len(section)])
        for blob in section: header+=words([start+len(body)]);body+=align(blob)
    header+=words([12288,12544,15872,15904])
    return bytes(header)+bytes(start-len(header))+body,rig,atlas


def build(args):
    stock=verified(args.sora,SORA_SHA)[64:]
    x=stock[u32(stock,12):]; d=x[vector(x,16+32*u32(x,12))[3]:]
    pd,ts,*_=groups(d); template=d[pd[0]:pd[1]]; texhead=d[ts[0]:ts[0]+32]
    base=args.base.read_bytes();pax=base[32:];dx=u32(pax,12);old=pax[dx:];n=u32(old,12)
    offsets=vector(old,16+32*n)
    if n!=18 or len(offsets)!=2:raise ValueError("Expected the four-decal KH2 system pack")
    chunks=[old[a:b] for a,b in zip(offsets,(*offsets[1:],len(old)))]
    entries=[list(st.unpack_from("<8I",old,16+32*i)) for i in range(n)]
    for e in entries:e[0]=offsets.index(e[0])
    out=args.output;out.mkdir(parents=True,exist_ok=True); rigs=[];parts=[]
    for path in sorted(args.meshes.glob("*.mesh"),key=lambda p:p.stem):
        first=FIRST+len(parts)
        chunk,rig,atlas=make_enemy(path,template,texhead,first)
        for i in range(len(rig)):entries.append([len(chunks),i,first+i,0,0,0,0,0])
        atlas.save(out/f"-{4+len(rigs)}.png")
        rigs.append((path.stem,len(parts),len(rig)));parts.extend(rig);chunks.append(chunk)
    if not rigs or len(entries)>4096:raise ValueError("Invalid model count")
    start=len(align(bytes(16+32*len(entries)+4+4*len(chunks))))+96
    new_offsets=[];body=bytearray()
    for chunk in chunks:new_offsets.append(start+len(body));body+=align(chunk)
    head=bytearray(old[:12]+words([len(entries)]))
    for idx,*data in entries:head+=words([new_offsets[idx],*data])
    head+=words([len(chunks),*new_offsets])
    expanded=pax[:dx]+align(head)+bytes(64)+bytes([255])*32+body
    (out/'00effect.bar').write_bytes(base[:28]+words([len(expanded)])+expanded)
    if len(parts)!=791 or len(rigs)!=105: raise ValueError("Unsupported KH2 model catalog")
    with args.header.open("wb") as f:
        f.write(st.pack("<4sIII",b"K2RG",1,len(parts),len(rigs)))
        for parent,e,a,b,c,r,ids,landmarks,size in parts:
            f.write(st.pack("<iI10f3I9fI",parent,e,*a,*b,*c,r,*ids,*np.array(landmarks).flatten(),size))
        for name,begin,count in rigs:
            f.write(st.pack("<64sII",name.encode("ascii"),begin,count))
    print(f'{len(rigs)} models, {len(parts)} independently rendered pieces, {len(expanded)} bytes')


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    for n in ('meshes','sora','base','output','header'):parser.add_argument(n,type=Path)
    build(parser.parse_args())
