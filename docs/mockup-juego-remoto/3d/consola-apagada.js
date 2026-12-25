const i=new Image();i.onload=()=>{const out=(k,s)=>{const t=document.createElement('pre');t.id=k;t.textContent=s;document.body.append(t)};
const E=i.width/2000,X=92*E,Y=168*E,W=Math.round(1815*E),H=Math.round(789*E);
for(const k of['consola','consola_apagada']){let c=document.createElement('canvas');c.width=W;c.height=H;const g=c.getContext('2d',{willReadFrequently:true});g.drawImage(i,-X,-Y);
if(k=='consola')out('info',JSON.stringify({w:i.width,h:i.height,esq:[...g.getImageData(2,2,1,1).data],centro:[...g.getImageData(W/2,H/2,1,1).data]}));
else{const I=g.getImageData(0,0,W,H),d=I.data,a0=399,b0=221,a1=1602,b1=908,r=14;for(let n=0;n<W*H;n++){const x=(n%W+X)/E,y=((n/W|0)+Y)/E,m=n*4;let R=d[m],G=d[m+1],B=d[m+2];
if(x>a0&&x<a1&&y>b0&&y<b1&&Math.hypot(Math.max(0,a0+r-x,x-a1+r),Math.max(0,b0+r-y,y-b1+r))<r){const dentro=x>435&&x<1565&&y>246&&y<882,t=Math.max(0,Math.min(1,(1005-(y-222)*.55-x)/4)),z=(dentro?13:7)+t*(dentro?9:5);R=z;G=z+1;B=z+4}
else{const s=Math.max(R,G,B)-Math.min(R,G,B),l=.3*R+.59*G+.11*B,q=Math.max(0,Math.min(1,(s-14)/30)),z=l*(1-q*.42);R=z*.93;G=z*.96;B=z*1.04}
d[m]=R;d[m+1]=G;d[m+2]=B}g.putImageData(I,0,0)}
let w=W,h=H;while(w>1160){const n=document.createElement('canvas');n.width=w=Math.ceil(w/2);n.height=h=Math.ceil(h/2);const m=n.getContext('2d');m.imageSmoothingQuality='high';m.drawImage(c,0,0,w,h);c=n}
const f=document.createElement('canvas');f.width=580;f.height=252;const m=f.getContext('2d');m.imageSmoothingQuality='high';m.drawImage(c,0,0,580,252);out(k,f.toDataURL().split(',')[1])}};
