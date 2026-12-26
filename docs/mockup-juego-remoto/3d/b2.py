import bpy,math,sys
from mathutils import Vector as V
D=sys.argv[sys.argv.index('--')+1]
S=bpy.context.scene
def limpiar():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    global S;S=bpy.context.scene
    S.render.engine='CYCLES';S.cycles.samples=72;S.cycles.use_denoising=True;S.render.film_transparent=True
    S.view_settings.view_transform='Standard';S.render.image_settings.file_format='PNG';S.render.image_settings.color_mode='RGBA'
    try:
        P=bpy.context.preferences.addons['cycles'].preferences;P.compute_device_type='METAL';P.get_devices()
        for d in P.devices:d.use=True
        S.cycles.device='GPU'
    except Exception as e:print('cpu',e)
    w=bpy.data.worlds.new('w');S.world=w;w.use_nodes=True;w.node_tree.nodes['Background'].inputs[0].default_value=(.30,.36,.44,1);w.node_tree.nodes['Background'].inputs[1].default_value=.55
def hexa(h):
    f=lambda v:(v/12.92 if v<=.04045 else((v+.055)/1.055)**2.4)
    return tuple(f(int(h[i:i+2],16)/255) for i in(1,3,5))+(1,)
def mat(col,rough=.42,em=0,img=None,trans=0):
    m=bpy.data.materials.new('m');m.use_nodes=True;n=m.node_tree;b=n.nodes['Principled BSDF']
    b.inputs['Base Color'].default_value=hexa(col);b.inputs['Roughness'].default_value=rough
    if trans:b.inputs['Transmission Weight'].default_value=trans
    if em:b.inputs['Emission Color'].default_value=hexa(col);b.inputs['Emission Strength'].default_value=em
    if img:
        t=n.nodes.new('ShaderNodeTexImage');t.image=bpy.data.images.load(img);t.interpolation='Closest'
        b.inputs['Base Color'].default_value=(0,0,0,1);n.links.new(t.outputs[0],b.inputs['Emission Color']);b.inputs['Emission Strength'].default_value=em
    return m
def losa(pts,z,h,m,pa,bev=.08,seg=5):
    me=bpy.data.meshes.new('x');n=len(pts)
    me.from_pydata([(x,y,z) for x,y in pts]+[(x,y,z+h) for x,y in pts],[],[tuple(range(n))[::-1],tuple(range(n,2*n))]+[(i,(i+1)%n,(i+1)%n+n,i+n) for i in range(n)])
    o=bpy.data.objects.new('x',me);S.collection.objects.link(o);me.materials.append(m);o.parent=pa
    for f in me.polygons:f.use_smooth=True
    if bev:
        b=o.modifiers.new('b','BEVEL');b.width=bev;b.segments=seg;b.limit_method='ANGLE';b.angle_limit=math.radians(50);b.harden_normals=False
        o.modifiers.new('w','WEIGHTED_NORMAL')
    return o
def rr(x0,y0,x1,y1,r,n=12):
    r=r if isinstance(r,tuple) else (r,)*4;o=[]  # bl br tr tl
    for (cx,cy,a),q in zip(((x0,y0,180),(x1,y0,270),(x1,y1,0),(x0,y1,90)),r):
        q=max(q,.001);sx=1 if a in(180,90) else -1;sy=1 if a in(180,270) else -1
        o+=[(cx+sx*q+q*math.cos(math.radians(a+90*i/n)),cy+sy*q+q*math.sin(math.radians(a+90*i/n))) for i in range(n+1)]
    return o
circ=lambda x,y,r,n=40:[(x+r*math.cos(2*math.pi*i/n),y+r*math.sin(2*math.pi*i/n)) for i in range(n)]
def cruz(x,y,a,b,z,h,m,pa):
    p=[(-b,-a),(b,-a),(b,-b),(a,-b),(a,b),(b,b),(b,a),(-b,a),(-b,b),(-a,b),(-a,-b),(-b,-b)]
    losa([(x+u,y+v) for u,v in p],z,h,m,pa,.035,3)
def pantalla(x0,y0,x1,y1,z,m,pa):
    me=bpy.data.meshes.new('p');me.from_pydata([(x0,y0,z),(x1,y0,z),(x1,y1,z),(x0,y1,z)],[],[(0,1,2,3)])
    u=me.uv_layers.new()
    for i,c in enumerate(((0,0),(1,0),(1,1),(0,1))):u.data[i].uv=c
    o=bpy.data.objects.new('p',me);S.collection.objects.link(o);me.materials.append(m);o.parent=pa
def vacio(loc,rot,e=1):
    o=bpy.data.objects.new('e',None);S.collection.objects.link(o);o.location=loc;o.rotation_euler=[math.radians(a) for a in rot];o.scale=(e,)*3;return o
def luz(loc,en,size,col='#ffffff',to=(0,0,0)):
    l=bpy.data.lights.new('l','AREA');l.energy=en;l.size=size;l.color=hexa(col)[:3];o=bpy.data.objects.new('l',l);S.collection.objects.link(o);o.location=loc
    o.rotation_euler=(V(to)-V(loc)).to_track_quat('-Z','Y').to_euler()
def camara(loc,to,lens,w,h):
    c=bpy.data.cameras.new('c');c.lens=lens;o=bpy.data.objects.new('c',c);S.collection.objects.link(o);o.location=loc;o.rotation_euler=(V(to)-V(loc)).to_track_quat('-Z','Y').to_euler();S.camera=o;S.render.resolution_x=w;S.render.resolution_y=h
def sacar(n):S.render.filepath=f'{D}/{n}.png';bpy.ops.render.render(write_still=True)
CE='#3fb0ff'
def consola(pa,on=True,ac=CE):
    g=mat('#3a3e45',.45);n=mat('#0a0b0d',.25);a=mat(ac if on else '#4a5058',.28,1.1 if on else 0)
    mid=mat('#2a2d33',.4)
    losa(rr(-3.05,-1.95,3.05,1.95,.12),-.28,.56,mid,pa,.07)
    losa(rr(-4.6,-1.95,-3.12,1.95,(1.0,.08,.08,1.0)),-.3,.6,g,pa,.13);losa(rr(3.12,-1.95,4.6,1.95,(.08,1.0,1.0,.08)),-.3,.6,g,pa,.13)
    for x in(-3.085,3.085):losa(rr(x-.045,-1.9,x+.045,1.9,.02),-.24,.56,a,pa,.015,2)
    losa(rr(-2.92,-1.75,2.92,1.75,.14),.27,.03,n,pa,.01,2)
    pantalla(-2.72,-1.53,2.72,1.53,.305,mat('#000000',.2,1.25,D+'/juego.png') if on else mat('#08090b',.12),pa)
    for x,y in((-3.88,.95),(3.88,-.55)):
        losa(circ(x,y,.42),.28,.06,n,pa,.02);losa(circ(x,y,.2),.3,.26,n,pa,.04);losa(circ(x,y,.34),.5,.14,mat('#23262b',.6),pa,.05)
    cruz(-3.88,-.55,.42,.14,.28,.14,a,pa)
    for dx,dy in((0,.3),(0,-.3),(.3,0),(-.3,0)):losa(circ(3.88+dx,.95+dy,.145),.28,.13,a,pa,.04)
    losa(rr(-3.55,1.5,-3.28,1.57,.02),.28,.06,a,pa,.01,2);cruz(3.42,1.53,.13,.04,.28,.06,a,pa)
def tel(pa):
    losa(rr(-1.9,-.98,1.9,.98,.26),-.13,.26,mat('#3a3e45',.35),pa,.07);losa(rr(-1.8,-.88,1.8,.88,.2),.12,.025,mat('#0a0b0d',.2),pa,.008,2)
    pantalla(-1.48,-.83,1.48,.83,.15,mat('#000000',.2,1.25,D+'/juego.png'),pa)
def portatil(pa):
    g=mat('#3a3e45',.42);losa(rr(-2.7,-1.75,2.7,1.75,.18),-.1,.2,g,pa,.05)
    t=mat('#191b1f',.6)
    for f in range(4):
        for i in range(11):x=-2.3+i*.42;y=1.15-f*.4;losa(rr(x,y,x+.35,y+.32,.05),.09,.05,t if (f,i) not in((1,2),(2,1),(2,2),(2,3)) else mat(CE,.3,1.1),pa,.015,2)
    losa(rr(-.75,-1.5,.75,-.7,.06),.09,.015,t,pa,.005,1)
    h=vacio((0,1.75,.1),(72,0,0));h.parent=pa;losa(rr(-2.7,0,2.7,3.4,.18),-.08,.16,g,h,.05);losa(rr(-2.58,.12,2.58,3.28,.1),.075,.02,mat('#0a0b0d',.2),h,.005,1);pantalla(-2.45,.3,2.45,3.06,.1,mat('#000000',.2,1.2,D+'/juego.png'),h)
def cat(P,n=10):
    o=[];L=len(P)
    for i in range(L):
        a,b,c,d=(V(P[(i+j)%L]) for j in(-1,0,1,2))
        for k in range(n):
            t=k/n;q=.5*((2*b)+(c-a)*t+(2*a-5*b+4*c-d)*t*t+(3*b-a-3*c+d)*t**3);o.append((q.x,q.y))
    return o
def mando(pa,ac,on):
    g=mat('#41454c' if on else '#2c2f34',.42);n=mat('#0d0e11',.35);a=mat(ac if on else '#454a51',.3,1.15 if on else 0)
    R=[(0,1.35),(1.2,1.42),(2.3,1.25),(2.95,.35),(3.35,-1.1),(3.0,-1.95),(2.3,-1.75),(1.45,-.75),(0,-.72)]
    losa(cat(R+[(-x,y) for x,y in R[1:-1][::-1]]),-.45,.9,g,pa,.3,9)
    losa(cat([(x*1.035,y*1.04-.01) for x,y in R]+[(-x*1.035,y*1.04-.01) for x,y in R[1:-1][::-1]]),-.06,.1,a,pa,.03,3)
    for x,y in((-1.95,.55),(1.0,-.2)):
        losa(circ(x,y,.5),.44,.05,n,pa,.02);losa(circ(x,y,.25),.45,.35,n,pa,.03);losa(circ(x,y,.41),.74,.17,mat('#1c1e22',.6),pa,.07)
    cruz(-1.0,-.2,.45,.15,.42,.17,a,pa)
    for dx,dy in((0,.36),(0,-.36),(.36,0),(-.36,0)):losa(circ(1.95+dx,.55+dy,.18),.42,.17,a,pa,.05)
    for x in(-.45,.45):losa(circ(x,.72,.1),.43,.07,a,pa,.02)
def luces(ac=CE):
    luz((-5,-7,9),620,5);luz((7,3,6),420,4,ac);luz((-7,6,4),300,4,'#bcd8ff');luz((0,-8,1),110,6)
def arcos():
    m=mat(CE,.3,2.2)
    for i,r in enumerate((.55,1.0,1.45)):
        c=bpy.data.curves.new('a','CURVE');c.dimensions='3D';c.bevel_depth=.085;c.bevel_resolution=6;c.use_fill_caps=True;s=c.splines.new('POLY');K=28;s.points.add(K)
        for j in range(K+1):a=math.radians(45+90*j/K);s.points[j].co=(r*math.cos(a),0,r*math.sin(a),1)
        o=bpy.data.objects.new('a',c);S.collection.objects.link(o);c.materials.append(m);o.location=(-1.35,.4,1.35)

limpiar();luces('#a98bff');mando(vacio((0,0,0),(58,0,-14)),'#9a78ff',True);camara((0,-15,2.4),(0,0,0),62,560,400);sacar('j3v')
limpiar();luces()
g=mat('#3a3e45',.4);a=mat(CE,.3,1.2);p=vacio((0,0,0),(62,-32,-12))
def anillo(R,r,m,x,z):
    bpy.ops.mesh.primitive_torus_add(major_radius=R,minor_radius=r,major_segments=64,minor_segments=20);o=bpy.context.object;o.parent=p;o.location=(x,0,z);o.data.materials.append(m)
    for f in o.data.polygons:f.use_smooth=True
anillo(1.05,.34,g,-1.7,0);anillo(1.05,.12,a,-1.7,.3)
losa(rr(-.6,-.26,2.9,.26,.2),-.25,.5,g,p,.1);losa(rr(1.75,-1.05,2.2,-.1,.08),-.22,.44,a,p,.06);losa(rr(2.42,-.85,2.87,-.1,.08),-.22,.44,a,p,.06)
camara((0,-15,2.4),(.15,0,0),70,560,400);sacar('llave')
limpiar();luces()
g=mat('#3a3e45',.42);a=mat(CE,.3,1.3);p=vacio((0,0,-1.1),(4,0,-18))
losa(rr(-2.3,-1.3,2.3,1.3,.45),-.4,.8,g,p,.16)
for i in range(4):
    f=vacio((-.9+i*.6,-1.31,0),(90,0,0));f.parent=p;losa(circ(0,0,.12),-.02,.08,a,f,.02,2)
for x,r in((-1.75,-12),(1.75,12)):
    h=vacio((x,.9,.3),(0,r,0));h.parent=p;losa(circ(0,0,.17),0,2.5,g,h,.08);losa(circ(0,0,.18),2.05,.18,a,h,.02,2)
arcos()
for o in S.objects:
    if o.type=='CURVE':o.location=(0,.6,.45);o.scale=(.9,)*3
camara((0,-15,3.4),(0,0,.35),68,560,400);sacar('router')
