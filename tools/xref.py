#!/usr/bin/env python3
# xref.py <thin-i386-macho> sym... : list functions that call the given import stubs / functions (E8 rel32 scan)
import struct,sys,bisect,subprocess
f=open(sys.argv[1],'rb').read()
ncmds=struct.unpack('<I',f[16:20])[0]; p=28; segs=[]; sects=[]
for i in range(ncmds):
    cmd,sz=struct.unpack('<II',f[p:p+8])
    if cmd==1:
        segname=f[p+8:p+24].rstrip(b'\0'); vm,vs,fo,fs=struct.unpack('<4I',f[p+24:p+40]); ns=struct.unpack('<I',f[p+48:p+52])[0]
        segs.append((segname,vm,fo,fs))
        for k in range(ns):
            q=p+56+68*k; sn=f[q:q+16].rstrip(b'\0'); a,s,o=struct.unpack('<3I',f[q+32:q+44]); fl,r1,r2=struct.unpack('<3I',f[q+56:q+68])
            sects.append((sn,a,s,o,fl,r1,r2))
    if cmd==2: symoff,nsyms,stroff,_=struct.unpack('<4I',f[p+8:p+24])
    if cmd==0xb: dy=struct.unpack('<18I',f[p+8:p+80])
    p+=sz
def nm(i):
    sx=struct.unpack('<I',f[symoff+12*i:symoff+12*i+4])[0]; return f[stroff+sx:f.index(b'\0',stroff+sx)].decode()
syms=[]; byname={}
for i in range(nsyms):
    t,sect,desc,val=struct.unpack('<BBhI',f[symoff+12*i+4:symoff+12*i+12])
    if t&0xe0==0 and t&0xe==0xe: syms.append((val,nm(i))); byname[nm(i)]=val
ind=dy[12]
for sn,a,s,o,fl,r1,r2 in sects:
    if fl&0xff==8 and r2==5:
        for k in range(s//5):
            ix=struct.unpack('<I',f[ind+4*(r1+k):ind+4*(r1+k)+4])[0]
            if ix&0xc0000000: continue
            byname.setdefault(nm(ix),a+5*k)
syms.sort(); addrs=[x[0] for x in syms]
text=[x for x in sects if x[0]==b'__text'][0]; _,ta,ts,to,_,_,_=text
want={byname[s]:s for s in sys.argv[2:] if s in byname}
for s in sys.argv[2:]:
    if s not in byname: print('no symbol',s)
res={}
for i in range(to,to+ts-4):
    if f[i]==0xe8:
        rel=struct.unpack('<i',f[i+1:i+5])[0]; src=ta+(i-to); dst=(src+5+rel)&0xffffffff
        if dst in want:
            j=bisect.bisect_right(addrs,src)-1
            res.setdefault(want[dst],set()).add(syms[j][1])
for k,v in res.items():
    print(k+':'); [print('   ',subprocess.run(['c++filt','-_'],input=x,capture_output=True,text=True).stdout.strip()) for x in sorted(v)]
