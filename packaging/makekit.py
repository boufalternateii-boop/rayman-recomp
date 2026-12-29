"""makekit.py PROJECT OUT TOOLCHAIN : packs what a finished release build of PROJECT needs to be repeated with only the game code
compiled again: compiler, headers, engine objects, libraries. No game code goes in."""
import json,os,re,shutil,subprocess,sys
P,O=[os.path.abspath(a).replace('\\','/') for a in sys.argv[1:3]]; B=P+'/build/release'; T=os.path.abspath(sys.argv[3]).replace('\\','/')
norm=lambda s:os.path.normpath(s).replace('\\','/')
def real(s): return s.replace('\\','/').replace(P+'/tools/toolchain',T)
def split(c):                                   # Windows command line -> arguments
    import ctypes; from ctypes import wintypes
    f=ctypes.windll.shell32.CommandLineToArgvW; f.restype=ctypes.POINTER(wintypes.LPWSTR); n=ctypes.c_int()
    r=f(c,ctypes.byref(n)); return [r[i] for i in range(n.value)]
shutil.rmtree(O,ignore_errors=True)
for d in ('bin','inc','lib'): os.makedirs(O+'/'+d)
N=T+'/bin/ninja.exe'; cmds=subprocess.run([N,'-C',B,'-t','commands','Rayman.exe'],capture_output=True,text=True,encoding='utf-8').stdout.splitlines()
g=[split(l) for l in cmds if '/generated/game/' in l and ' -c ' in l]
a=[x for x in g[0]]; a=a[1:] if 'ccache' in a[0] else a
flags=[]; dirs=[]; i=1
while i<len(a):
    x=a[i]
    if x in('-MD',): i+=1; continue
    if x in('-MT','-MF','-o','-c'): i+=2; continue
    if x=='-isystem': dirs.append(real(a[i+1])); i+=2; continue
    if x.startswith('-I'): dirs.append(real(x[2:])); i+=1; continue
    if 'prefix-map' in x: i+=1; continue
    flags.append(x); i+=1
dirs=list(dict.fromkeys(norm(d) for d in dirs))
prof=next(f for f in flags if f.startswith('-DPSX_EXECUTION_PROFILE_CONFIG=')); 
clang=T+'/bin/clang.exe'; srcs=[norm(real(next(x for x in reversed(c) if x.endswith('.c')))) for c in g]
print(len(srcs),'game files;',len(dirs),'include folders')
need=set()
for s in (srcs[0],srcs[1],srcs[-1],next(x for x in srcs if 'dispatch' in x)):
    r=subprocess.run([clang,*flags,*sum((['-I',d] for d in dirs),[]),'-M',s],capture_output=True,text=True,cwd=B)
    if r.returncode: sys.exit(r.stderr[-2000:])
    t=re.sub(r'\\\r?\n',' ',r.stdout).split(':',1)[1]; need|={norm(x.replace('\\ ',' ')) for x in re.split(r'(?<!\\)\s+',t.strip())}
hdr=sorted(h for h in need if '/generated/game/' not in h); used=[]
for h in hdr:
    if h.lower().startswith(T.lower()+'/x86_64') or h.lower().startswith(T.lower()+'/lib/clang') or h.lower().startswith(T.lower()+'/include'):
        d=O+h[len(T):]
    else:
        base=max((x for x in dirs if h.lower().startswith(x.lower()+'/')),key=len,default=None)
        d=O+'/inc/'+(h[len(base)+1:] if base else os.path.basename(h))
        if os.path.exists(d) and open(d,'rb').read()!=open(h,'rb').read(): sys.exit('two different '+d)
    os.makedirs(os.path.dirname(d),exist_ok=True); shutil.copyfile(h,d); used.append(d[len(O)+1:])
print('headers:',*used,sep='\n  ')
flags=[f for f in flags if f!=prof and f!='-O3']+['-w']+['-DPSX_EXECUTION_PROFILE_CONFIG="profile.h"']
# link
link=split(re.sub(r'^.*?&& ("?[^&]*clang\+\+.*?) && .*$',r'\1',next(l for l in cmds if ' -o Rayman.exe' in l)))
rsp=[x for x in link if x.startswith('@')]
if rsp:
    t=open(N and B+'/build.ninja',encoding='utf-8').read(); m=re.search(r'^build Rayman\.exe: \S+ (.*?)(?: \|.*)?$',t,re.M); objs=[x.replace('$ ',' ').replace('$:',':') for x in re.split(r'(?<!\$) ',m[1])]
    libs=split('x '+re.search(r'^build Rayman\.exe:.*?LINK_LIBRARIES = (.*?)$',t,re.M|re.S)[1].replace('$:',':').replace('$ ',' '))[1:]
else: objs=[x for x in link if x.endswith('.obj')]; libs=[x for x in link if x.endswith('.a') or x.startswith('-l')]
eng=[x for x in objs if '/generated/game/' not in x.replace('\\','/')]; print(len(objs),'objects,',len(eng),'engine;',len(libs),'libraries')
os.makedirs(O+'/tmp'); names=[]
for k,x in enumerate(eng):
    n='%s/tmp/%03d_%s'%(O,k,os.path.basename(x)); shutil.copyfile(B+'/'+x,n); names.append(n)   # not llvm-strip: it writes out .bss
open(O+'/tmp/l.rsp','w').write('\n'.join('"%s"'%n for n in names)); subprocess.run([T+'/bin/llvm-ar.exe','rcs',O+'/lib/engine.a','@'+O+'/tmp/l.rsp'],check=True); shutil.rmtree(O+'/tmp')
ll=[]
for x in libs:
    if x.startswith('-l'): ll.append(x); continue
    s=real(x); s=s if ':' in s else B+'/'+s; n=os.path.basename(s); shutil.copyfile(s,O+'/lib/'+n)
    ll.append('lib/'+n)
json.dump(dict(flags=flags,libs=ll),open(O+'/args.json','w'),indent=1)
print(flags); print(ll)
# compiler: the programs, the DLLs they load, and the system files the linker opens
def deps(n,seen):
    if n.lower() in seen or not os.path.exists(T+'/bin/'+n): return
    seen[n.lower()]=n
    t=subprocess.run([T+'/bin/llvm-readobj.exe','--coff-imports',T+'/bin/'+n],capture_output=True,text=True).stdout
    for d in re.findall(r'Name: (\S+\.dll)',t): deps(d,seen)
seen={}
for n in ('clang-22.exe','ld.lld.exe'): deps(n,seen)
print('programs:',[(n,os.path.getsize(T+'/bin/'+n)>>20) for n in seen.values()])
for n in seen.values(): shutil.copyfile(T+'/bin/'+n,O+'/bin/'+n)
open(B+'/x.o','w').close()
v=subprocess.run([T+'/bin/clang++.exe','-###','-static','-mwindows','-static-libgcc','-static-libstdc++',B+'/x.o',*[x for x in ll if x.startswith('-l')]],capture_output=True,text=True).stderr
ld=split([l for l in v.splitlines() if 'ld.lld' in l or 'ld"' in l][-1]); L=[real(x[2:]) for x in ld if x.startswith('-L')]
got=set(); crt=[]
def grab(s):
    d=O+norm(s)[len(T):]; os.makedirs(os.path.dirname(d),exist_ok=True); shutil.copyfile(s,d); got.add(d[len(O)+1:]); return d[len(O)+1:]
out=[]; skip=False
for i,x in enumerate(ld[1:]):
    if skip: skip=False; continue
    if x in('-o','-m','--subsystem','-Bstatic','-Bdynamic','--start-group','--end-group'):
        if x=='-o': skip=True; continue
    if x.endswith('/x.o') or x.endswith('\\x.o'): out.append('@OBJECTS'); continue
    if x.startswith('-L'): continue
    if x.startswith('-l'):
        for d in L:
            c=[d+'/'+x[3:]] if x.startswith('-l:') else [d+'/lib'+x[2:]+'.a',d+'/lib'+x[2:]+'.dll.a']; c=[y for y in c if os.path.exists(y)]
            if c: out.append(grab(c[0])); break
        else: sys.exit('missing '+x)
        continue
    r=real(x)
    out.append(grab(r) if os.path.isfile(r) and ':' in r else x)
i=out.index('@OBJECTS'); own=[x for x in ll if not x.startswith('-l')]; out[i+1:i+1]=['@ENGINE']+own
json.dump(dict(flags=flags,link=out),open(O+'/args.json','w'),indent=1); print(out)
os.makedirs(O+'/inc',exist_ok=True); p=prof.split('=',1)[1].strip('"\\'); shutil.copyfile(real(p),O+'/inc/profile.h')

q=lambda s:'"'+s.replace('\\','/').replace('"','\\"')+'"'
open(O+'/compile.rsp','w',newline='\n').write('\n'.join(['--target=x86_64-w64-windows-gnu','-nostdinc','-isystem lib/clang/22/include','-isystem include','-I inc',*map(q,flags)])+'\n')
o=[x for x in out if x!='@ENGINE' and not x.endswith('/ld.lld')]; k=o.index('@OBJECTS')
open(O+'/link.rsp','w',newline='\n').write('\n'.join(['--stack=67108864',*o[:k],'@OBJECTS','--whole-archive','lib/engine.a','--no-whole-archive',*o[k+1:]])+'\n'); os.remove(O+'/args.json')
R=P+'/build/release'; G=O+'/game'; os.makedirs(G+'/mods')
for n in ('Rayman.execution.json','game.toml'): shutil.copyfile(R+'/'+n,G+'/'+n)
for n in ('assets','bios'): shutil.copytree(R+'/'+n,G+'/'+n)
shutil.copytree(R+'/mods/bundled',G+'/mods/bundled'); shutil.copyfile(P+'/game.toml',O+'/game.toml'); shutil.copyfile(P+'/seeds/ghidra_funcs.txt',O+'/ghidra_funcs.txt'); shutil.copyfile(os.path.join(os.path.dirname(os.path.abspath(__file__)),'..','seeds','hot.txt'),O+'/hot.txt')
shutil.copyfile(P+'/psxrecomp/recompiler/build/psxrecomp-game.exe',O+'/bin/psxrecomp-game.exe'); open(O+'/version.txt','w').write(open(os.path.join(os.path.dirname(os.path.abspath(__file__)),'..','VERSION')).read().strip())
os.makedirs(O+'/bios'); shutil.copyfile(P+'/psxrecomp/bios/SCPH1001.toml',O+'/bios/SCPH1001.toml')
