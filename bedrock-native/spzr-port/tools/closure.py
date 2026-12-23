import re,os,sys
root=sys.argv[1]; seeds=sys.argv[2:]
inc_dirs=['src','include']
def resolve(name):
    for d in inc_dirs:
        p=os.path.join(root,d,name)
        if os.path.exists(p): return p
    return None
seen=set(); order=[]
def walk(f):
    if f in seen: return
    seen.add(f); order.append(f)
    try: txt=open(f,encoding='utf-8',errors='replace').read()
    except: return
    for m in re.finditer(r'#include\s+"([^"]+)"',txt):
        r=resolve(m.group(1))
        if r: walk(r)
        else: print("  external:",m.group(1),"from",os.path.relpath(f,root),file=sys.stderr)
for s in seeds:
    p=resolve(s)
    if p: walk(p)
tot=0
for f in order:
    n=sum(1 for _ in open(f,encoding='utf-8',errors='replace'))
    tot+=n
    print(f"{n:6d} {os.path.relpath(f,root)}")
print("TOTAL",tot,"files",len(order))
