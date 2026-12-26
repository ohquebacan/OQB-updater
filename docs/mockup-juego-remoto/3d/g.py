import base64,sys
D=sys.argv[1]+'/';R=__import__('os').path.expanduser('~/OQB-updater/')
b=lambda f:base64.b64encode(open(f,'rb').read()).decode()
CSS=''.join(f"@font-face{{font-family:{n};src:url(data:font/ttf;base64,{b(R+'resources/fonts/'+f)})}}" for n,f in(('ins','InstrumentSans-Medium.ttf'),('bebas','BebasNeue-Regular.ttf'),('uph','upheavtt.ttf')))
FO,PA,LI,AC='#08060B','#15121A','#26202E','#D0FF00';SA='#050407'
T='#fff';G='#a3a3a3';CE='#6cc4ff';CM='#2f9bff';DO='#e6b95c';RO='#f09595';VE='#9DEA9A';J=['#5cc8ff','#ff7ab8','#b39bff']
E=lambda s:s.replace('&','&amp;')
def t(x,y,s,z,c=T,a='start',f='ins',ls=0,o=1):return f'<text x="{x}" y="{y+z*.35:.1f}" font-size="{z}" fill="{c}" fill-opacity="{o}" text-anchor="{a}" font-family="{f},ins" letter-spacing="{ls}">{E(s)}</text>'
def r(x,y,w,h,q,c,o=1,s=None,sw=1,so=1,x_=''):return f'<rect x="{x}" y="{y}" width="{w}" height="{h}" rx="{q}" fill="{c}" fill-opacity="{o}"'+(f' stroke="{s}" stroke-width="{sw}" stroke-opacity="{so}"' if s else '')+f' {x_}/>'
c=lambda x,y,q,f,o=1:f'<circle cx="{x}" cy="{y}" r="{q}" fill="{f}" fill-opacity="{o}"/>'
im=lambda n,x,y,w,h,o=1:f'<image href="data:image/png;base64,{b(D+n+".png")}" x="{x}" y="{y}" width="{w}" height="{h}" opacity="{o}"/>'
def pil(x,y,s,col,z=16,h=30):
    w=len(s)*z*.53+26;return r(x,y-h/2,w,h,h/2,col,.17)+t(x+w/2,y,s,z,col,'middle')
def boton(cx,cy,s,w,el):
    return (r(cx-w/2-6,cy-34,w+12,68,34,'none',1,T,2.5) if el else '')+r(cx-w/2,cy-28,w,56,28,AC if el else SA,1 if el else .8,None if el else AC,1.5,.6)+t(cx,cy,s,21,SA if el else AC,'middle')
DEF=f'''<svg width="0" height="0" style="position:absolute"><defs>
<linearGradient id="g1" x1="0" y1="0" x2="1" y2="1"><stop offset="0" stop-color="{CM}" stop-opacity=".40"/><stop offset="1" stop-color="{CM}" stop-opacity=".08"/></linearGradient>
<linearGradient id="g0" x1="0" y1="0" x2="1" y2="1"><stop offset="0" stop-color="#8f9bb0" stop-opacity=".16"/><stop offset="1" stop-color="#8f9bb0" stop-opacity=".04"/></linearGradient>
<radialGradient id="h"><stop offset="0" stop-color="{CM}" stop-opacity=".55"/><stop offset="1" stop-color="{CM}" stop-opacity="0"/></radialGradient>
<filter id="b" x="-30%" y="-30%" width="160%" height="160%"><feGaussianBlur stdDeviation="7"/></filter><clipPath id="fc"><rect x="303" y="85" width="906" height="538" rx="19"/></clipPath><clipPath id="fs"><rect x="303" y="85" width="906" height="248" rx="19"/></clipPath></defs></svg>'''
def ficha(y,h,on=True):return r(302,y,908,h,20,PA)+r(302,y,908,h,20,'url(#g1)' if on else 'url(#g0)',1,CE if on else '#8f9bb0',2,.75 if on else .35)
def foco(x,y,w,h,q=14):return r(x,y,w,h,q,'none',1,AC,5,.45,'filter="url(#b)"')+r(x,y,w,h,q,AC,.09,AC,3)
def marco(cont,a,punto):
    s=f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 1280 720" width="1280" height="720"><rect width="1280" height="720" fill="{FO}"/>'+r(0,0,262,640,0,PA)
    s+=t(28,33,'OQB',56,f='bebas',ls=.5)+t(28,81,'UPDATER',56,f='bebas',ls=.5)
    for P in('132,12 144,32 121,32','121,33 132,52 110,52','144,33 155,52 133,52'):s+=f'<polygon points="{P}" fill="{AC}"/>'
    y=124
    for n in('Inicio','Packs y firmwares',0,'Apps','Ports',0,'Bacán Shop','OpenPak','Nexus USB','Juego remoto',0,'Herramientas'):
        if not n:s+=r(34,y+6,198,1,0,LI);y+=13;continue
        on=n=='Juego remoto'
        if on:s+=r(25,y+6,4,38,0,AC)
        s+=t(39,y+25,n,22,AC if on else T)
        if on and punto:s+=c(223,y+25,10,CE,.25)+c(223,y+25,5,CE)
        y+=50
    s+=t(302,50,'JUEGO REMOTO',40,f='uph',ls=1)+cont+r(30,647,1220,1,0,T)+t(60,682,'v7.2.2 | 12.5GB Disponibles',22)
    w={'Instalar':77,'Abrir sala':96,'Cerrar sala':107,'Sacar':58}[a];s+=t(1219,682,a,22,T,'end')+c(1219-w-22,681,11,T)+t(1219-w-22,681,'A',14,FO,'middle')
    x=1219-w-64;s+=t(x,682,'Salir',22,T,'end')+c(x-64,681,11,T)+t(x-64,681,'+',18,FO,'middle')
    return s+'</svg>'
def portada():
    s=ficha(84,540)+f'<ellipse cx="985" cy="240" rx="260" ry="150" fill="url(#h)" clip-path="url(#fc)"/>'+im('portada',730,88,474,282)
    s+=t(334,136,'TU SWITCH,',62,f='bebas',ls=1)+t(334,194,'EN OTRA PANTALLA',62,f='bebas',ls=1)
    s+=t(334,242,'Juega con tus amigos desde el celular,',20)+t(334,268,'la PC u otra Switch.',20)
    s+=boton(464,326,'Instalar',260,True)+pil(616,314,'Beta',DO)+t(616,346,'10 MB',16,G)
    for i,(n,a,q) in enumerate((('j1','Hasta tres a la vez',('Tus amigos entran a jugar','contigo en la misma consola.')),('llave','Entran con un código',('Un ID y una clave. Los','cambias cuando quieras.')),('router','En casa o por internet',('Por tu Wi-Fi, o desde','cualquier otro lugar.')))):
        x=334+i*287;s+=r(x,424,270,126,14,PA,1,CE,1,.3)+(im(n,x+74,376,122,87) if n=='j1' else im(n,x+60,364,150,107))+t(x+18,484,a,19)+t(x+18,509,q[0],15.5,G)+t(x+18,530,q[1],15.5,G)
    s+=t(334,576,'Para Android, Windows u otra Switch con CFW. En iPhone, con una PC con Windows.',16)
    s+=t(334,602,'Tu firmware 23.5.0 es de los que probaron sus autores.',16,VE)+t(1178,602,'NX Remote Play, de ElectroTamp',15,G,'end')
    return marco(s,'Instalar',True)
def sala(on,gente,sel):
    n=len(gente);s=ficha(84,250,on)
    if on:s+=f'<ellipse cx="1048" cy="176" rx="200" ry="130" fill="url(#h)" clip-path="url(#fs)"/>'
    s+=im('sw_on' if on else 'sw_off',905,98,290,126)+''.join(im(f'sw_{i+1}',905,98,290,126) for i in range(n))
    s+=t(334,127,'SALA ABIERTA' if on else 'SALA CERRADA',52,f='bebas',ls=1)
    s+=t(334,166,'En el otro equipo, abre NX Remote Play y escribe:' if on else 'Nadie puede entrar. Ábrela y te damos un código.',18)
    for g,(l,v) in enumerate((('ID','K7P2M'),('CLAVE','9XQ4T'))):
        x0=334+g*298;s+=t(x0+2,197,l,15,CE if on else G,ls=1.5)
        for i,k in enumerate(v):
            x=x0+i*54;s+=r(x,212,48,62,10,SA,.75,CE if on else '#8f9bb0',1.5,.8 if on else .3)+(t(x+24,244,k,48,T,'middle','bebas') if on else r(x+18,241,12,4,2,G,.6))
    s+=t(334,305,'Quien tenga el código puede controlar tu consola.' if on else 'El código aparece aquí al abrir la sala.',16,DO if on else G)
    s+=boton(1048,287,'Cerrar sala' if on else 'Abrir sala',232,sel=='boton')
    for i in range(3):
        x=302+i*308;q=gente[i] if i<n else None;el=sel==i;k=J[i]
        s+=r(x,402,292,146,16,PA,1,k if q else T,1.5 if q else 1,.7 if q else .16)
        if q:s+=r(x,402,292,146,16,k,.08)
        if el:s+=foco(x,402,292,146,16).replace('fill-opacity="0.09"','fill-opacity="0"')
        s+=im(('j1','j3','j3v')[i] if q else 'off',x+126,349,160,115)
        s+=t(x+20,440,f'J{i+1}',40,k if q else '#5d5964',f='uph')
        s+=t(x+20,490,q[0] if q else ('Libre' if on else 'Vacío'),20,T if q else G)
        s+=t(x+20,519,q[1] if q else ('Esperando jugador' if on else 'Abre la sala para jugar'),16,G)
        if el:s+=pil(x+212,519,'Sacar',RO)
    for i,o in enumerate(('Código nuevo','Cómo conectarse','Jugar otra Switch','Quitar')):
        x=302+i*230.5;off=i==0 and not on
        s+=r(x,566,216.5,56,14,PA,1,T,1,.16)+t(x+108,594,o,18,RO if i==3 else (G if off else T),'middle')
    return marco(s,'Sacar' if sel!='boton' else ('Cerrar sala' if on else 'Abrir sala'),on)
S=[('1-portada','Sin instalar',portada()),('2-sala-cerrada','Instalado, sala cerrada',sala(False,[],'boton')),('3-sala-abierta','Sala abierta, esperando',sala(True,[],'boton')),('4-jugando','Con dos jugadores',sala(True,[('Celular de la sala','Misma red · 12 min'),('PC del cuarto','Internet · 3 min')],0))]
H='<!doctype html><html lang="es"><meta charset="utf-8"><title>Juego remoto: vista previa</title><style>'+CSS
for n,_,x in S:open(D+n+'.html','w').write(H+'body{margin:0}svg{display:block}</style>'+DEF+x)
open(D+'previa.html','w').write(H+'body{margin:0;background:#1b1a1d;color:#eee;font:18px ins;padding:32px}main{max-width:1280px;margin:auto}h2{font:18px ins;margin:36px 0 12px}main svg{display:block;width:100%;height:auto;border-radius:12px}</style>'+DEF+'<main>'+''.join(f'<h2>{i+1}. {q}</h2>{x}' for i,(_,q,x) in enumerate(S))+'</main>')
