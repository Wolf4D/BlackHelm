import json,subprocess,os
CLI="C:/FPSC Maped/build/AltitudeEditor-cli.exe"
BS=chr(92)
cands=json.load(open('cands.json'))
idx={v:k for k,v in (l.split(' ',1) for l in open('dumps/index.txt').read().splitlines())}
ok=bad=0
for n,(m,l,x1,y1,x2,y2,seg) in enumerate(cands):
    src=json.load(open('dumps/%s.json'%idx[m]))
    path=src['segments'][seg-1]['path'].replace(BS,'/')
    ops=[{"op":"room","layer":l,"x1":x1,"y1":y1,"x2":x2,"y2":y2,"seg":path}]
    json.dump(ops,open('c.json','w'))
    subprocess.run([CLI,'--edit-map','new','c.json','c.fpm'],capture_output=True,text=True)
    subprocess.run([CLI,'--dump-map','c.fpm','--no-entities','--out','c_dump.json'],capture_output=True)
    gen=json.load(open('c_dump.json'))
    sc={(c['l'],c['x'],c['y']):c for c in src['cells']}
    gc={(c['l'],c['x'],c['y']):c for c in gen['cells']}
    diffs=[]
    for L in (l,):
        for x in range(x1,x2+1):
            for y in range(y1,y2+1):
                a=sc.get((L,x,y)); b=gc.get((L,x,y))
                fa=None if not a else (a['tile'],a['rot'],a['ground'],a['symbol'],a['orient'])
                fb=None if not b else (b['tile'],b['rot'],b['ground'],b['symbol'],b['orient'])
                if fa!=fb: diffs.append(((L,x,y),fa,fb))
    if diffs: bad+=1; print('DIFF',os.path.basename(m),l,(x1,y1,x2,y2),path,diffs[:3],len(diffs))
    else: ok+=1
print('ok',ok,'bad',bad)
