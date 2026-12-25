const W=1200,H=860,C={j1:'#2f9dff',j3:'#ff4f9d',j3v:'#8b63ff',off:null};
const im=new Image();im.onload=()=>{
 const c=document.createElement('canvas');c.width=W;c.height=H;const g=c.getContext('2d',{willReadFrequently:true});g.imageSmoothingQuality='high';g.drawImage(im,-165,-285,4032,2268);
 const S=g.getImageData(0,0,W,H).data,N=W*H,L=new Float32Array(N);for(let i=0;i<N;i++)L[i]=.3*S[i*4]+.59*S[i*4+1]+.11*S[i*4+2];
 // fondo: lo claro que toca el borde
 const B=new Uint8Array(N),q=[];const pon=i=>{if(!B[i]&&L[i]>150){B[i]=1;q.push(i)}};
 for(let x=0;x<W;x++){pon(x);pon(N-W+x)}for(let y=0;y<H;y++){pon(y*W);pon(y*W+W-1)}
 while(q.length){const i=q.pop(),x=i%W;if(x)pon(i-1);if(x<W-1)pon(i+1);if(i>=W)pon(i-W);if(i<N-W)pon(i+W)}
 // distancia al borde (dos pasadas)
 const d=new Float32Array(N).fill(1e4);for(let i=0;i<N;i++)if(B[i])d[i]=0;
 for(let y=1;y<H;y++)for(let x=1;x<W-1;x++){const i=y*W+x;d[i]=Math.min(d[i],d[i-1]+1,d[i-W]+1,d[i-W-1]+1.41,d[i-W+1]+1.41)}
 for(let y=H-2;y>=0;y--)for(let x=W-2;x>0;x--){const i=y*W+x;d[i]=Math.min(d[i],d[i+1]+1,d[i+W]+1,d[i+W+1]+1.41,d[i+W-1]+1.41)}
 let M=Float32Array.from(d,v=>v>3.2?1:0);for(let n=0;n<2;n++){const T=M.slice();for(let y=2;y<H-2;y++)for(let x=2;x<W-2;x++){let u=0;for(let j=-2;j<3;j++)for(let i=-2;i<3;i++)u+=T[(y+j)*W+x+i];M[y*W+x]=u/25}}
 const cl=(v,a=0,b=1)=>Math.max(a,Math.min(b,v)),so=(e,v)=>cl(.5-(v)/e); // so: 1 dentro, 0 fuera
 const caja=(x,y,x0,y0,x1,y1,r)=>{const u=Math.max(x0+r-x,x-x1+r),v=Math.max(y0+r-y,y-y1+r);return Math.hypot(Math.max(u,0),Math.max(v,0))+Math.min(Math.max(u,v),0)-r};
 for(const k in C){const o=g.createImageData(W,H),O=o.data,h=C[k],R=h&&[1,3,5].map(i=>parseInt(h.slice(i,i+2),16));
  for(let i=0;i<N;i++){const x=i%W,y=i/W|0,l=L[i];let a=cl(M[i]*1.15-.08);if(!a)continue;
   const s=l/255;let v=Math.pow(s,.92)*(h?1.22:1.0)+.012,p=[v*.94*255,v*.985*255,v*1.08*255];
   const e=Math.exp(-Math.max(0,d[i]-3)/9)*(.35+.65*cl((x-250)/700))*.34;       // luz de borde
   const lz=h?R:[120,130,145];p=p.map((c,j)=>c+lz[j]*e*(h?.75:.35));
   // división del agarre: de la orilla de afuera a donde nace la empuñadura
   {const X=x>603.5?1207-x:x,ax=88,ay=318,bx=338,by=604,ux=bx-ax,uy=by-ay,LL=Math.hypot(ux,uy),k=((X-ax)*ux+(y-ay)*uy)/LL/LL;
    const e0=((y-ay)*ux-(X-ax)*uy)/LL+13*Math.sin(Math.PI*cl(k)),gr=X<420?so(2.5,-e0+3):0;
    if(gr){const px=((x*.94+y*.34)%13+13)%13-6.5,py=((y*.94-x*.34)%13+13)%13-6.5,pt=so(2,Math.hypot(px,py)-2.4)*cl((d[i]-22)/20)*.17;
     const z=(.54+cl((l-16)/70)*.56)*(1-pt),G=h?R:[84,89,98],br=Math.exp(-Math.max(0,e0-3)/4)*.16;
     p=p.map((c,j)=>c*(1-gr)+gr*(cl(G[j]*z+cl((l-56)/70)*60,0,255)+255*br*(h?.8:.3)+(h?0:0)))}
    const su=X<420?so(2.5,Math.abs(e0)-3):0;p=p.map(c=>c*(1-su*.88))}
   if(h){
    let m=0;for(const[u,w]of[[892.5,180],[814,255.5],[971,256.5],[892.5,331]])m=Math.max(m,so(2.5,Math.hypot(x-u,y-w)-36));
    m=Math.max(m,so(2.5,Math.min(caja(x,y,372,400,543,453,9),caja(x,y,431,342,485,511,9))));
    if(m){const t=cl((l-88)/50),z=.56+cl((l-14)/70)*.62;p=p.map((c,j)=>{const q=cl(R[j]*z+cl((l-52)/60)*40,0,255);return c*(1-m)+m*(q*(1-t)+252*t)})}
    let n=0;for(const[u,w,r,f]of[[316.5,247,70,4],[747,418,70,4],[676.5,254,26,2.6]])n=Math.max(n,so(2.5,Math.abs(Math.hypot(x-u,y-w)-r)-f));
    if(n)p=p.map((c,j)=>c*(1-n)+n*cl(R[j]*1.08+22,0,255));
    let b=0;for(const[u,w,r]of[[316.5,247,70],[747,418,70]])b=Math.max(b,Math.exp(-Math.abs(Math.hypot(x-u,y-w)-r)/11)*.3);p=p.map((c,j)=>c+R[j]*b*(1-n)) }
   O[i*4]=p[0];O[i*4+1]=p[1];O[i*4+2]=p[2];O[i*4+3]=a*255}
  g.putImageData(o,0,0);const f=document.createElement('canvas');f.width=800;f.height=573;const G=f.getContext('2d');G.imageSmoothingQuality='high';G.drawImage(c,0,0,800,573);
  const t=document.createElement('pre');t.id=k;t.textContent=f.toDataURL('image/png').split(',')[1];document.body.append(t)}
 document.title='listo'};im.src=DATO;
