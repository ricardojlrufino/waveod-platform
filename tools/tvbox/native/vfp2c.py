"""The straight-line VFP code of a function -> a C function, one statement per instruction.
    python3 -I vfp2c.py code.bin listing.txt NAME START B,M,T B0 A0
START: the function's address; B,M,T: the addresses of Bass, Middle, Treble (the current values); B0: the address of
b[0] (b[0..3]); A0: of a[0] (a[0..3]; a[0] is 1 when the function normalizes and does not store it). Hex."""
import re,struct,sys
B=0x61600
d=open(sys.argv[1],'rb').read(); name=sys.argv[3]; start=int(sys.argv[4],16)
names={int(a,16):n for a,n in zip(sys.argv[5].split(','),'bmt')}
b0,a0=int(sys.argv[6],16),int(sys.argv[7],16)
out={**{b0+4*i:f'o->b[{i}]' for i in range(4)},**{a0+4*i:f'o->a[{i}]' for i in range(4)}}
regs={};body=[];used=set();stored=set()
for line in open(sys.argv[2]):
    a,op,*rest=line.split(None,2); a=int(a,16); args=rest[0].strip() if rest else ''
    if a<start: continue
    A=args.split(',')
    if op=='bx': break
    if op in('vpush','vpop','sub','add','sub.w','add.w','b.w'): continue
    if op=='movw': regs[A[0]]=int(A[1][1:],16); continue
    if op=='movt': regs[A[0]]|=int(A[1][1:],16)<<16; continue
    def var(r): used.add(r); return r
    if op.startswith(('vldr','vstr')):
        m=re.match(r'(\w+),\[(\w+)(?:,#(-?0x[0-9a-f]+))?\]',args); r,base,off=m[1],m[2],int(m[3] or '0',16)
        sp=f'sp{"d" if r[0]=="d" else "s"}_{off:x}'
        if op.startswith('vldr'):
            if base=='pc':
                wide=r[0]=='d'; v=struct.unpack_from('<d' if wide else '<f',d,((a+4)&~3)+off-B)[0]
                body.append(f'{var(r)} = {v.hex()}{"" if wide else "f"};  /* {v:.10g} */')
            elif base=='sp': body.append(f'{var(r)} = {sp};')
            else: body.append(f'{var(r)} = {names[regs[base]+off]};')
        elif base=='sp': used.add(sp); body.append(f'{sp} = {var(r)};')
        else: stored.add(regs[base]+off); body.append(f'{out[regs[base]+off]} = {var(r)};')
        continue
    k=op.split('.')[0]; wide=op.endswith('64')
    fma='st_fmad' if wide else 'st_fma'
    V=[var(x) for x in A] if not (op.startswith('vmov') and re.match(r'#?-?0x',A[1])) else [var(A[0])]
    if op.startswith('vmov') and re.match(r'#?-?0x',A[1]):                     # the immediate's IEEE bits
        bits=int(A[1].lstrip('#'),16); v=struct.unpack('<d' if wide else '<f',struct.pack('<Q' if wide else '<I',bits&(2**64-1 if wide else 2**32-1)))[0]
        body.append(f'{V[0]} = {v.hex()}{"" if wide else "f"};  /* {v:g} */')
    elif op.startswith('vcvt'): body.append(f'{V[0]} = ({"double" if op.split(".")[1]=="f64" else "float"}){V[1]};')
    elif k=='vmov': body.append(f'{V[0]} = {V[1]};')
    elif k=='vnmul': body.append(f'{V[0]} = -({V[1]} * {V[2]});')
    elif k in('vmul','vadd','vsub','vdiv'): body.append(f'{V[0]} = {V[1]} {dict(vmul="*",vadd="+",vsub="-",vdiv="/")[k]} {V[2]};')
    elif k=='vfma': body.append(f'{V[0]} = {fma}({V[1]}, {V[2]}, {V[0]});')
    elif k=='vfms': body.append(f'{V[0]} = {fma}(-{V[1]}, {V[2]}, {V[0]});')
    elif k=='vfnma': body.append(f'{V[0]} = {fma}(-{V[1]}, {V[2]}, -{V[0]});')
    elif k=='vfnms': body.append(f'{V[0]} = {fma}({V[1]}, {V[2]}, -{V[0]});')
    elif k=='vmla': body.append(f'{V[0]} = {V[0]} + {V[1]} * {V[2]};')
    elif k=='vmls': body.append(f'{V[0]} = {V[0]} - {V[1]} * {V[2]};')
    elif k=='vneg': body.append(f'{V[0]} = -{V[1]};')
    else: raise SystemExit('unknown '+line)
kinds=lambda p:sorted(r for r in used if re.match(p,r))
print(f"/* Generated from the module's assembly (tone stack function at {start:#x}): one statement per VFP instruction. */")
print(f"static void {name}(struct tone3 *o, float b, float m, float t)\n{{")
for typ,p in (('float','s\\d|sps_'),('double','d\\d|spd_')):
    v=kinds(p)
    for i in range(0,len(v),12): print(f"    {typ} "+", ".join(v[i:i+12])+";")
print("\n".join("    "+x for x in body))
if a0 not in stored: print("    o->a[0] = 1.0f;")
print("}")
