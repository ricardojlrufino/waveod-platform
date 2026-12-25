"""Coefficients and tapers of AMP UK 50JP -> uk50jp_data.h:  python3 -I gen_data.py code.bin decomp.c  (decomp.c from Dec.java)."""
import re,struct,sys
B=0x61600
d=open(sys.argv[1],'rb').read(); src=open(sys.argv[2]).read()
init=src[src.index('void entry_00061750'):src.index('void entry_00062020')]
h={int(a,16):struct.unpack('<f',struct.pack('<I',int(v,16)))[0] for a,v in re.findall(r'_DAT_000(6[0-9a-f]{4}) = (0x[0-9a-f]{8});',init)}
def L(v): 
    s=f"{v:.9g}"; s+="" if ('.' in s or 'e' in s) else ".0"; return s+"f"
def sos(b,a0,a): return "{ %s }"%", ".join([L(h[x]) for x in b]+[L(h[a0]) if a0 else "1.0f"]+[L(h[x]) for x in a])
r=lambda p,n=3:[p+4*i for i in range(n)]
o=["/* Generated from the module's Init (GP-150 V1.1.1, AMP UK 50JP): coefficients at 48 kHz. */"]
def one(n,v): o.append(f"static const struct sos {n} = {v};")
one("NRM_PRE1",sos(r(0x645e4),None,[0x6450c,0x64510])); one("NRM_PRE2",sos(r(0x645f0),None,[0x64514,0x64518]))
one("BRT_PRE1",sos(r(0x645cc),None,[0x644fc,0x64500])); one("BRT_PRE2",sos(r(0x645d8),None,[0x64504,0x64508]))
h.update({0x70000:h[0x644f0],0x70004:h[0x644f4],0x70008:h[0x644f8]})
one("NRM_LOWPASS",sos(r(0x644f0),0x644f0,[0x644f4,0x644f8]))
one("BRT_EQ1",sos(r(0x64644),0x6454c,[0x64550,0x64554])); one("BRT_EQ2",sos(r(0x64650),0x64558,[0x6455c,0x64560]))
o.append("static const struct sos POWER[6] = {")
for i in range(6): o.append("    %s,"%sos(r(0x645fc+12*i),None,[0x6451c+8*i,0x64520+8*i]))
o.append("};")
for n,a in (("GAIN_TAPER",0x64328),("POW2_TAPER",0x64194)):
    t=struct.unpack_from('<101f',d,a-B); o.append(f"static const float {n}[101] = {{")
    for i in range(0,101,8): o.append("    "+", ".join(L(x) for x in t[i:i+8])+",")
    o.append("};")
print("\n".join(o))
