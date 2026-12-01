import re,sys
protos=[l.strip() for l in open('gl_protos.txt') if l.strip()]
def expect(p):
    m=re.match(r'(.+?)\s*\b(gl\w+)\s*\((.*)\);',p); ret,name,args=m.group(1).strip(),m.group(2),m.group(3).strip()
    out=[]; slot=0
    if args!='void':
        for a in args.split(','):
            a=a.strip(); t=re.sub(r'\s*\b\w+$','',a).strip() if not a.endswith('*') else a
            if '*' in a: t=a[:a.rfind('*')+1].strip(); out.append(('P',slot,t)); slot+=1
            elif re.search(r'\bGL(double|clampd)\b',t): out.append(('AD',slot,t)); slot+=2
            elif re.search(r'\bGL(float|clampf)\b',t): out.append(('AF',slot,t)); slot+=1
            else: out.append(('A',slot,t)); slot+=1
    return name,ret,out
got={}
for f in ('gl_batch_aa.out.c','gl_batch_ab.out.c'):
    for l in open(f):
        m=re.match(r'HOOK\((\w+),\s*0\)\s*\{(.*)\}\s*$',l.strip())
        if m: got[m.group(1)]=m.group(2)
bad=0
for p in protos:
    name,ret,args=expect(p)
    body=got.get(name)
    if body is None: print('MISSING',name); bad+=1; continue
    acc=re.findall(r'\b(AD|AF|A|P)\((\d+)\)',body)
    exp=[(k,str(s)) for k,s,_ in args]
    isret='RET(' in body
    if acc!=exp or isret!=(ret!='void') or f'{name}(' not in body.replace(' (','('):
        print('MISMATCH',name,'\n  proto:',p,'\n  got:  ',body,'\n  want:',exp,'ret' if ret!='void' else ''); bad+=1
print('checked',len(protos),'bad',bad, 'extra', set(got)-{expect(p)[0] for p in protos})
