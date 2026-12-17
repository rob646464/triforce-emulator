# states.py <run.exe> <frames> <every>: one game per cartridge chip, with and without saving+loading; must be identical
import subprocess,sys,os,re,concurrent.futures as cf
R,N,K=sys.argv[1:4]; D='roms/'; L=os.listdir(D); R=os.path.abspath(R)
want=['Super Mario World (USA).sfc','Star Fox (USA).sfc','Yoshi','Super Mario RPG','Kirby Super Star (USA)','Star Ocean (Japan)','Street Fighter Alpha 2 (USA)','Tengai Makyou Zero (Japan)','Momotarou Dentetsu Happy','Metal Combat','Daikaijuu Monogatari II','Mega Man X2 (USA)','Mega Man X3 (USA)','Super Mario Kart (USA)','Pilotwings (USA)','Dungeon Master (USA)','SD Gundam GX','Top Gear 3000 (USA)','F1 ROC - Race of Champions (USA)','Exhaust Heat II','Hayazashi Nidan Morita Shougi (Japan)','Hayazashi Nidan Morita Shougi 2','Chrono Trigger (USA)','Donkey Kong Country (USA)','Doom (USA)','Terranigma (Europe)']
js=[]
for w in want:
    m=[x for x in L if x.startswith(w) and x.endswith('.sfc')]
    if not m: print('no',w); continue
    js.append((m[0],[]))
for s in ('Super Game Boy (World) (Rev 2).sfc','Super Game Boy 2 (Japan).sfc'): js.append((s,['-g','roms/gb/Pokemon - Red Version (USA, Europe) (SGB Enhanced).gb']))
js.append(('../../'+os.environ.get('BSROM',''),['-g',os.environ.get('PACK','')])) if os.environ.get('BSROM') else None
def go(j,x,t):
    o=subprocess.run([R,D+j[0],N,'build/st/'+t+re.sub(r'\W','',j[0])[:24]]+j[1]+x,capture_output=True,encoding='latin1').stdout
    q=re.search(r'sound hash (\w+)',o); h=re.search(r' hash (\w+)\s*$',o); return (q and q[1],h and h[1],o.strip()[-60:])
bad=0
with cf.ThreadPoolExecutor(10) as e:
    r=[(j,e.submit(go,j,[],'a'),e.submit(go,j,['-s',K],'b')) for j in js]
    for j,a,b in r:
        a,b=a.result(),b.result(); ok=a[:2]==b[:2] and a[0]; bad+=not ok; print('same' if ok else 'DIFF',j[0][:50],a[:2] if ok else (a,b))
print(bad,'different of',len(js))
