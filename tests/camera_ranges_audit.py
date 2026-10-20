import re, struct, hashlib, bisect, pathlib, argparse
p=argparse.ArgumentParser();p.add_argument('inputs',type=pathlib.Path);p.add_argument('--check',action='store_true');a=p.parse_args()
root=pathlib.Path(__file__).resolve().parents[1]
dol=(a.inputs/'extracted/GXXE01/sys/main.dol').read_bytes()
assert hashlib.sha1(dol).hexdigest()=='ff9e752ead9914af0b363ae6c831a34ccce189d2'
symbols=(a.inputs/'.cache/review-xd-decomp/config/GXXE01/symbols.txt').read_text()
funcs=[]
for line in symbols.splitlines():
 m=re.match(r'(.*?) = \.\w+:0x([0-9A-Fa-f]+); // type:function size:0x([0-9A-Fa-f]+)',line)
 if m: funcs.append((int(m[2],16),int(m[2],16)+int(m[3],16),m[1]))
funcs.sort(); starts=[f[0] for f in funcs]
def owner(pc):
 i=bisect.bisect_right(starts,pc)-1
 return funcs[i] if i>=0 and pc<funcs[i][1] else None
code=(root/'frontend/camera.c').read_text()
addresses=sorted(set(int(x,16) for x in re.findall(r'(?:RECOMP_HOOK(?:_RETURN)?|ADD|RET|PATCH)\(0x([0-9A-Fa-f]+)u',code)))
words=[]
for i in range(7):
 off,base,size=(struct.unpack_from('>I',dol,j+4*i)[0] for j in (0,0x48,0x90))
 for pos in range(0,size,4):
  ins=struct.unpack_from('>I',dol,off+pos)[0];pc=base+pos
  if ins>>26 in (16,18):
   mask,sign=(0xfffc,0x8000) if ins>>26==16 else (0x3fffffc,0x2000000)
   delta=ins&mask
   if delta&sign:delta-=sign*2
   target=(delta if ins&2 else pc+delta)&0xffffffff
   words.append((pc,target))
lines=['/* USA GXXE01 observation ranges. Reproduce/check with tests/camera_ranges_audit.py.', ' * Symbol extents and direct branch callers; no original instructions included. */', 'static const struct { uint32_t address; const char* ranges; } camera_ranges[]={']
for addr in addresses:
 f=owner(addr);assert f,hex(addr)
 selected={f}
 selected.update(c for pc,target in words if f[0]<=target<f[1] and (c:=owner(pc)))
 lines.append(f'    /* {f[2]}; {len(selected)-1} direct caller(s). */')
 ranges=','.join(f'{s:08X}-{e:08X}' for s,e,n in sorted(selected))
 lines.append(f'    {{0x{addr:08X}u,"{ranges}"}},')
lines+=['};','']
out='\n'.join(lines)
target=root/'frontend/camera_ranges.h'
if a.check: assert target.read_text()==out,'camera range audit differs'
else: target.write_text(out)
print(f'Verified retail DOL SHA-1; {len(addresses)} hook/replacement addresses, symbol extents and direct callers.')

