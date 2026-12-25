i.onload=()=>{const out=(k,s)=>{const t=document.createElement('pre');t.id=k;t.textContent=s;document.body.append(t)};
const X=92,Y=168,W=1815,H=789,nuevo=()=>{const c=document.createElement('canvas');c.width=W;c.height=H;return c};
const c0=nuevo(),g0=c0.getContext('2d',{willReadFrequently:true});g0.drawImage(i,-X,-Y);const O=g0.getImageData(0,0,W,H).data;
const Z=[{r:[512,552,778,748],l:[[768,645],[815,645],[874,606]]},{r:[1226,366,1488,560],l:[[1231,458],[1183,458],[1118,504]]},{r:[1210,642,1470,834],l:[[1225,729],[1176,729],[1098,652]]}];
const cl=(v,a=0,b=1)=>Math.max(a,Math.min(b,v)),ss=(a,b,v)=>{v=cl((v-a)/(b-a));return v*v*(3-2*v)};
// el fondo detrás de cada control, a partir de su borde
const fondo=z=>{const[a,b,c,d]=z.r.map((v,n)=>v-(n%2?Y:X)),w=c-a,h=d-b,F=new Float32Array(w*h*3);
 for(let k=0;k<3;k++){const o=(x,y)=>{let s=0;for(let q=-2;q<3;q++)for(let p=-2;p<3;p++)s+=O[((y+b+q)*W+x+a+p)*4+k];return s/25};
  const L=[],R=[],T=[],A=[];for(let y=0;y<h;y++){L[y]=o(0,y);R[y]=o(w-1,y)}const yl=z.l[0][1]-Y-b,lim=E=>{const p=yl-34,f=yl+34;for(let y=p+1;y<f;y++)E[y]=E[p]+(E[f]-E[p])*(y-p)/(f-p)};lim(L);lim(R);for(let x=0;x<w;x++){T[x]=o(x,0);A[x]=o(x,h-1)}
  for(let y=0;y<h;y++)for(let x=0;x<w;x++){const u=x/(w-1),v=y/(h-1);F[(y*w+x)*3+k]=(1-u)*L[y]+u*R[y]+(1-v)*T[x]+v*A[x]-((1-u)*(1-v)*T[0]+u*(1-v)*T[w-1]+(1-u)*v*A[0]+u*v*A[w-1])}}
 return{a,b,w,h,F}};
const B=Z.map(fondo),base=g0.getImageData(0,0,W,H),bd=base.data;
const borde=(x,y,w,h)=>ss(0,14,Math.min(x,y,w-1-x,h-1-y));
const fuerza=(n,x,y)=>{const z=B[n];if(x<0||y<0||x>=z.w||y>=z.h)return 0;const j=(y*z.w+x)*3,m=((y+z.b)*W+x+z.a)*4,k=n==1?0:2,top=n==1?250:240;return cl((O[m+k]-z.F[j+k])/(top-z.F[j+k]))};
for(const n of[0,1]){const z=B[n];for(let y=0;y<z.h;y++)for(let x=0;x<z.w;x++){const f=ss(.42,.85,fuerza(n,x,y)),e=borde(x,y,z.w,z.h),j=(y*z.w+x)*3,m=((y+z.b)*W+x+z.a)*4;[66,72,80].forEach((q,k)=>{const v=z.F[j+k]+f*(q-z.F[j+k]);bd[m+k]=O[m+k]*(1-e)+v*e})}}
const camino=(g,l,ancho)=>{g.lineWidth=ancho;g.lineCap=g.lineJoin='round';g.beginPath();l.forEach(([x,y],n)=>n?g.lineTo(x-X,y-Y):g.moveTo(x-X,y-Y));g.stroke()};
const mascara=(z,conRect)=>{const c=nuevo(),g=c.getContext('2d',{willReadFrequently:true});g.filter='blur(5px)';camino(g,z.l,30);g.beginPath();for(const p of[z.l[0],z.l[2]]){g.moveTo(p[0]-X,p[1]-Y);g.arc(p[0]-X,p[1]-Y,20,0,7)}g.fill();if(conRect){const r=z.r;g.fillRect(r[0]-X+8,r[1]-Y+8,r[2]-r[0]-16,r[3]-r[1]-16)}return g.getImageData(0,0,W,H).data};
// las líneas de J1 y J2 en gris: se baja solo lo encendido
for(const n of[0,1]){const M=mascara(Z[n]),z=B[n];for(let m=0;m<W*H;m++){const e=M[m*4+3]/255;if(!e)continue;const x=m%W-z.a,y=(m/W|0)-z.b;if(x>=0&&y>=0&&x<z.w&&y<z.h&&borde(x,y,z.w,z.h)>.99)continue;const q=m*4,l=.3*bd[q]+.59*bd[q+1]+.11*bd[q+2],t=l<40?l:40+(l-40)*.3,s=ss(34,60,t);[[.5,.78],[1,1.04],[1.4,1.24]].forEach(([k0,k1],c)=>{const v=t*(k0+(k1-k0)*s);bd[q+c]=bd[q+c]*(1-e)+v*e})}}
const cb=nuevo();cb.getContext('2d').putImageData(base,0,0);
// J3 encendido: el dibujo de J1, en morado, sobre su propio fondo
const c3=nuevo(),g3=c3.getContext('2d',{willReadFrequently:true});g3.putImageData(base,0,0);{const I=g3.getImageData(0,0,W,H),d=I.data,z=B[2],dx=696+B[0].a-z.a,dy=88+B[0].b-z.b;for(let y=0;y<z.h;y++)for(let x=0;x<z.w;x++){const f=x-dx+B[0].a+X>759?0:fuerza(0,x-dx,y-dy),e=borde(x,y,z.w,z.h),j=(y*z.w+x)*3,m=((y+z.b)*W+x+z.a)*4;[179,150,255].forEach((q,k)=>{const v=z.F[j+k]+f*(q-z.F[j+k]);d[m+k]=d[m+k]*(1-e)+v*e})}g3.putImageData(I,0,0);
 g3.strokeStyle=g3.fillStyle='rgb(179,150,255)';g3.shadowColor='rgba(150,110,255,.9)';g3.shadowBlur=14;const l=[[1218,729],[1176,729],[1098,652]];camino(g3,l,5);g3.beginPath();for(const p of[l[0],l[2]]){g3.moveTo(p[0]-X,p[1]-Y);g3.arc(p[0]-X,p[1]-Y,9,0,7)}g3.fill()}
const capa=(src,z)=>{const c=nuevo(),g=c.getContext('2d');g.drawImage(src,0,0);const I=g.getImageData(0,0,W,H),M=mascara(z,true);for(let m=0;m<W*H;m++)I.data[m*4+3]=Math.min(I.data[m*4+3],Math.min(255,M[m*4+3]*1.6));g.putImageData(I,0,0);return c};
const saca=(k,c)=>{let w=W,h=H;while(w>1160){const n=document.createElement('canvas');n.width=w=Math.ceil(w/2);n.height=h=Math.ceil(h/2);const m=n.getContext('2d');m.imageSmoothingQuality='high';m.drawImage(c,0,0,w,h);c=n}const f=document.createElement('canvas');f.width=580;f.height=252;const m=f.getContext('2d');m.imageSmoothingQuality='high';m.drawImage(c,0,0,580,252);out(k,f.toDataURL().split(',')[1])};
saca('consola',cb);saca('consola_1',capa(c0,Z[0]));saca('consola_2',capa(c0,Z[1]));saca('consola_3',capa(c3,Z[2]));saca('original',c0)};
