# Zips de prueba: parecidos a los ports (uno enorme, muchos chicos, mezclados).
import os,random,shutil,sys,zipfile
d=sys.argv[1]; random.seed(7)
def dato(n,k):
    if k==0: return random.randbytes(n)
    if k==1: return (b'%d hola '%random.random().__hash__()*(n//10+1))[:n]
    o=bytearray()
    while len(o)<n:
        o+=random.randbytes(random.randrange(20,400)); 
        if len(o)>5000: a=random.randrange(len(o)-4000); o+=o[a:a+random.randrange(50,3900)]
    return bytes(o[:n])
S,D=zipfile.ZIP_STORED,zipfile.ZIP_DEFLATED
def hacer(nombre,lista,flujo=False,z64=False):
    z=f'{d}/{nombre}.zip'; b=f'{d}/{nombre}'; shutil.rmtree(b,ignore_errors=True); os.makedirs(b)
    class F:
        def __init__(s): s.f=open(z,'wb')
        def write(s,x): return s.f.write(x)
        def flush(s): s.f.flush()
        def close(s): s.f.close()
    w=F() if flujo else open(z,'wb')
    with zipfile.ZipFile(w,'w') as Z:
        for n,x,m in lista:
            i=zipfile.ZipInfo(n); i.compress_type=m
            if n.endswith('/'): Z.writestr(i,b''); os.makedirs(f'{b}/{n}',exist_ok=True); continue
            with Z.open(i,'w',force_zip64=z64) as h: h.write(x)
            os.makedirs(os.path.dirname(f'{b}/{n}'),exist_ok=True); open(f'{b}/{n}','wb').write(x)
    w.close()
M=1<<20
hacer('gigante-tal-cual',[('switch/a/a.nro',dato(90000,0),D),('switch/a/datos.bin',dato(24*M+3,0),S),('switch/a/fin.txt',b'fin',S)])
hacer('gigante-comprimido',[('switch/b/b.nro',dato(90000,0),D),('switch/b/datos.pak',dato(26*M+7,2),D),('switch/b/fin.txt',b'fin',D)],z64=True)
hacer('muchos',[('switch/c/','',S)]+[(f'switch/c/d{i%17}/ñ{i}.dat',dato(random.choice([0,1,37,5000,40000,200000]),i%3),random.choice([S,D])) for i in range(900)])
hacer('mezcla',[('switch/d/x.nro',dato(3*M,2),D),('switch/d/uno.dat',dato(6*M,2),D),('switch/d/dos.dat',dato(5*M,0),S),('switch/d/tres.dat',dato(7*M,1),D),('switch/d/uno.dat',dato(4*M,2),D),('switch/d/vacio',b'',D)]+[(f'switch/d/s{i}',dato(3000,2),D) for i in range(60)],flujo=True)
