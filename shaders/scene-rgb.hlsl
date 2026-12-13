cbuffer Settings : register(b0) {
 float2 center; float zoom; uint mode;
 uint lines; uint ink; uint depthGate; uint selected;
 uint isolate; float rgbMix; uint rgbWidth; uint rgbHeight;
 uint pinWire; uint sceneW; uint sceneH; uint nPicked;
 float3 pivot; float invR; float csY,snY,csP,snP;
 float sx,sy,dragX,dragY; float edgeWidth; uint objTint,detail,pad;
 float viewW,viewH,aoMix,fadeMix;
 float capPx,capPy,capCx,capCy,capZNear,capZFar,capInvR,capFade,capClip;
 float3 camEye; float pad2; float captureA,captureB;
}
StructuredBuffer<uint4> pixels : register(t0); // packed visibility, GPUScene instance, reverse device Z bits, Nanite runtime mesh resource ID
StructuredBuffer<uint> referenceRGB : register(t1);
struct Coverage {uint4 hit;uint nativeEvent;};
StructuredBuffer<Coverage> hwCoverage : register(t3); // Front hit (coverage, EID, ordinary triangle, depth) + original Nanite event.
StructuredBuffer<uint> selectedInstances : register(t2);
bool chosen(uint id){uint lo=0,hi=nPicked;while(lo<hi){uint k=(lo+hi)/2;uint v=selectedInstances[k];if(v<id)lo=k+1;else hi=k;}if(lo>=nPicked)return false;return selectedInstances[lo]==id;}
float3 rgbAt(int2 q) {
 q=clamp(q,0,int2(rgbWidth-1,rgbHeight-1));
 uint packed=referenceRGB[q.y*rgbWidth+q.x];
 return float3(packed&1023u,(packed>>10)&1023u,(packed>>20)&1023u)/1023.0;
}
float3 sampleOriginal(float2 uv) {
 float2 pos=uv*float2(rgbWidth,rgbHeight)-.5;int2 q=int2(floor(pos));float2 f=frac(pos);
 return lerp(lerp(rgbAt(q),rgbAt(q+int2(1,0)),f.x),lerp(rgbAt(q+int2(0,1)),rgbAt(q+1),f.x),f.y);
}
// Both the palette and these reference colours are display-referred; the slider mixes displayed RGB.
float4 composite(float3 geometry,float2 uv) {
 if(rgbMix<=0)return float4(geometry,1);
 return float4(lerp(geometry,sampleOriginal(uv),rgbMix),1);
}
struct V { float4 p:SV_Position; float2 uv:TEXCOORD0; };
V fullVS(uint i:SV_VertexID) {
 V o; float2 uv=float2((i<<1)&2,i&2); o.p=float4(uv*float2(2,-2)+float2(-1,1),0,1);
 o.uv=center+(uv-.5)/zoom;return o;
}
V meshVS(float4 p:POSITION) {
 V o; float2 halfClip=(p.xy*float2(.5,-.5)+.5*p.w);
 o.uv=halfClip; // homogeneous; meshPS obtains source pixel from the viewport instead.
 o.p=float4(((halfClip-center*p.w)*zoom)*float2(2,-2),p.z,p.w);
 return o;
}
uint hash32(uint x) {x+=0x9e3779b9u;x^=x>>16;x*=0x7feb352du;x^=x>>15;x*=0x846ca68bu;return x^(x>>16);}
float3 colour(uint id) {
 uint a=hash32(id); float h=float(a&65535)/65536;
 float3 base=saturate(abs(frac(h+float3(0,2./3.,1./3.))*6-3)-1);
 return lerp(.27,1.,base)*(.75+.25*float((a>>16)&255)/255.);
}
float3 drawColour(uint eid) {return eid ? colour(eid) : float3(.31,.31,.31);}
uint drawAt(int2 q){q=clamp(q,0,int2(sceneW-1,sceneH-1));return hwCoverage[q.y*sceneW+q.x].hit.y;}
uint4 fetch(int2 q) { q=clamp(q,0,int2(sceneW-1,sceneH-1));return pixels[q.y*sceneW+q.x]; }
float4 fullPS(V v):SV_Target {
 if(any(v.uv<0)||any(v.uv>=1)) return float4(.035,.045,.057,1);
 int2 q=int2(v.uv*float2(sceneW,sceneH));uint4 s=fetch(q);uint cluster=s.x>>7;
 if(rgbMix>=1) return float4(sampleOriginal(v.uv),1);
 uint4 hit=hwCoverage[q.y*sceneW+q.x].hit;
 if(hit.x==2)return mode==5?float4(drawColour(hit.y),1):composite(float3(.23,.23,.23),v.uv);
 if(hit.z){
  uint owner=0x80000000u+hit.y;
  float3 c=mode==5?drawColour(hit.y):mode==3?float3(.048,.060,.078):colour(mode==1?hash32(hit.y)^hit.z:owner);
  if(mode!=5&&isolate&&!chosen(owner))c*=.13;
  int2 l=max(q-int2(1,0),0),t=max(q-int2(0,1),0);
  uint4 a=hwCoverage[l.y*sceneW+l.x].hit,b=hwCoverage[t.y*sceneW+t.x].hit;
  if(lines&&mode!=3&&(a.y!=hit.y||b.y!=hit.y||(mode!=5&&!detail&&(a.z!=hit.z||b.z!=hit.z))))c*=1-float(ink)/100;
  return mode==5?float4(c,1):composite(c,v.uv);
 }
 if(!cluster||mode==3) return composite(float3(.048,.060,.078),v.uv);
 if(mode==5) {
  uint eid=drawAt(q);float3 c=drawColour(eid);
  if(lines && (eid!=drawAt(q-int2(1,0)) || eid!=drawAt(q-int2(0,1))))c*=1-float(ink)/100;
  return float4(c,1); // Flat and constant per draw; R above still shows pure RGB.
 }
 uint key=mode==4?s.w:(mode==0?s.y:(mode==1?s.x:cluster));
 float3 c=colour(key);if(isolate && !chosen(s.y))c*=.13;
 uint4 l=fetch(q-int2(1,0)), t=fetch(q-int2(0,1));
 if(lines && !(detail&&hwCoverage[q.y*sceneW+q.x].hit.x) && (s.x!=t.x||s.x!=l.x))c*=1-float(ink)/100;
 if(lines && !(detail&&hwCoverage[q.y*sceneW+q.x].hit.x) && (mode==4?(s.w!=t.w||s.w!=l.w):(s.y!=t.y||s.y!=l.y)))c*=.60;
 return composite(c,v.uv);
}
struct Frag {float4 p:SV_Position; noperspective float2 uv:TEXCOORD0;};
V meshRealVS(float4 pos:POSITION) {
 V o=meshVS(pos);o.uv=pos.xy/pos.w*float2(.5,-.5)+.5;return o;
}
float4 meshPS(Frag v):SV_Target {
 if(any(v.uv<0)||any(v.uv>=1)) discard;
 int2 q=int2(v.uv*float2(sceneW,sceneH));uint4 s=fetch(q),hit=hwCoverage[q.y*sceneW+q.x].hit;
 if(pad&&depthGate&&(!hit.z||hit.y!=pad))discard;
 if(hit.x==2){s.z=hit.w;s.y=0xffffffffu;}
 if(hit.z){s.z=hit.w;s.y=0x80000000u+hit.y;}
 if(depthGate && (v.p.z+max(0.0000004,abs(v.p.z)*.0008)<asfloat(s.z)))discard;
 if(isolate && !chosen(s.y))discard;
 float3 wireColour=mode==3?lerp(.3,1.,colour(s.y)):float3(1.,.96,.87);
 return pinWire?float4(wireColour,1):composite(wireColour,v.uv);
}

struct G {float4 pos:SV_Position; noperspective float3 bary:TEXCOORD0; float3 view:TEXCOORD1; float3 grid:TEXCOORD2; float depth:TEXCOORD3; float clip:SV_ClipDistance0;};
// The 3D view is the captured camera itself: points are in captured camera
// space and we project with its original matrix. Rotating orbits the scene
// around the current camera position, so the axis follows WASD movement and
// yaw=pitch=0 reproduces the RDC frame exactly.
float4 project(float3 c){
 float3 v=c-camEye;float w=v.z;
 float2 clip=float2(capPx*v.x+capCx*w,capPy*v.y+capCy*w);
 float z=capZFar*(w-capZNear)/(capZFar-capZNear);
 return float4(clip*float2(sx,sy)+float2(dragX,dragY)*w,z,w);
}
float3 orbit(float3 pos){
 float3 a=pos-camEye;
 float3 b=float3(csY*a.x+snY*a.z,a.y,-snY*a.x+csY*a.z);
 return float3(b.x,csP*b.y-snP*b.z,snP*b.y+csP*b.z)+camEye;
}
G groupVS(float3 pos:POSITION,uint i:SV_VertexID){
 float3 c=orbit(pos);
 if(pad2>0.5){ // The post-VS draw has no known game projection or metric camera.
  float3 a=(pos-pivot-camEye)*invR;
  float3 b=float3(csY*a.x+snY*a.z,a.y,-snY*a.x+csY*a.z);
  c=camEye+float3(b.x,csP*b.y-snP*b.z,snP*b.y+csP*b.z+2.5);
 }
 G o;o.pos=project(c);o.depth=o.pos.z/o.pos.w;o.clip=1;
 uint j=i%3;o.bary=float3(j==0,j==1,j==2);o.view=c;o.grid=pos;return o;
}
static const float2 groundQuad[6]={float2(-1,-1),float2(1,-1),float2(-1,1),float2(-1,1),float2(1,-1),float2(1,1)};
G groundVS(uint i:SV_VertexID){
 float2 q=groundQuad[i];float3 a=camEye+float3(q.x,-.35,q.y)*capInvR;
 float3 c=orbit(a);G o;o.pos=project(c);o.depth=o.pos.z/o.pos.w;o.clip=1;
 o.bary=0;o.view=c;o.grid=a-camEye;return o;
}
float4 groundPS(G v):SV_Target{
 float2 t=v.grid.xz*4/capInvR;float2 w=max(fwidth(t),1e-5);
 float2 cell=abs(frac(t)-.5)/w;
 float gridLine=1-saturate(min(cell.x,cell.y)-.5);
 float fade=saturate(1-length(v.grid.xz)*capInvR/3.2);
 float3 base=float3(.085,.115,.15);
 return float4(lerp(base,float3(.25,.42,.52),gridLine*.75),fade*(.16+.42*gridLine));
}
Texture2D<float> orbitDepth : register(t4);
static const float2 taps[12]={
 float2(.18,.10),float2(-.16,.29),float2(-.31,-.18),float2(.22,-.37),
 float2(.49,.05),float2(-.32,.49),float2(-.49,-.39),float2(.47,-.49),
 float2(.86,.26),float2(-.34,.86),float2(-.90,-.26),float2(.28,-.92)};
float contact(G v,float3 normal){
 if(aoMix<=0)return 1;
 float pixelScale=0.5*viewH*sy*capPy/max(v.view.z,1e-5);
 float pxRadius=clamp(.20*pixelScale,3,32);
 float reach=2.4*pxRadius/max(pixelScale,1e-5);
 float accum=0;int2 extent=int2(viewW,viewH);
 float2 pix=float2(v.pos.x/v.pos.w*.5+.5,1-(v.pos.y/v.pos.w*.5+.5))*float2(viewW,viewH);
 [unroll]for(int i=0;i<12;i++){
 int2 q=int2(floor(pix+taps[i]*pxRadius));if(any(q<0)||any(q>=extent))continue;
  float d=orbitDepth.Load(int3(q,0));if(d>=.999999)continue; // empty background casts no shadow
  float w=capZNear*capZFar/(capZFar-d*(capZFar-capZNear));
  float2 ndc=(float2(q)+.5)/float2(viewW,viewH)*float2(2,-2)+float2(-1,1);
  ndc=(ndc-float2(dragX,dragY)*w)/float2(sx,sy);
  float3 delta=float3((ndc.x-capCx)*w/capPx,(ndc.y-capCy)*w/capPy,w)-v.view;
  float len=length(delta);float above=dot(normal,delta)/max(len,1e-5);
  accum+=saturate(above-.085)*saturate(1-len/reach);
 }
 return 1-aoMix*min(.68,accum*(2.0/12.0));
}
float rangeCue(float z){return fadeMix*smoothstep(0,capFade,z);}
// Ordinary post-VS triangles can be alpha tested. Discard fronts demonstrably
// absent in the captured depth, in BOTH passes. This is not a material replay.
void capturedCutout(float3 v){
 if(pad==0||v.z<=0)return;
 float2 uv=((float2(capPx,capPy)*v.xy/v.z+float2(capCx,capCy))*float2(.5,-.5)+.5);
 if(any(uv<0)||any(uv>=1))return;
 uint2 q=uint2(uv*float2(sceneW,sceneH));float z=asfloat(hwCoverage[q.y*sceneW+q.x].hit.w);
 float projected=captureA+captureB/v.z;
 float bias=max(.000002,abs(projected)*.0005);
 if(projected>z+bias)discard;
}
float4 clipPS(G v):SV_Target{capturedCutout(v.grid);return float4(0,0,0,0);}
struct EventOutput {float4 colour:SV_Target0;uint eid:SV_Target1;};
uint geometryEvent(G v){
 if(!detail)return objTint; // real HW geometry / ordinary Draw / generic Draw
 if(v.grid.z<=0)return 0;
 float2 uv=(float2(capPx,capPy)*v.grid.xy/v.grid.z+float2(capCx,capCy))*float2(.5,-.5)+.5;
 if(any(uv<0)||any(uv>=1))return 0;
 int2 q=int2(uv*float2(sceneW,sceneH));uint4 refPix=fetch(q);
 // A reconstructed patch or point carries its original instance; never borrow
 // an unrelated event from the geometry projected in front of that instance.
 if(!(refPix.x>>7)||refPix.y!=objTint)return 0;
 return hwCoverage[q.y*sceneW+q.x].nativeEvent;
}
EventOutput groupPS(G v){
 capturedCutout(v.grid);
 float3 n=cross(ddx(v.view),ddy(v.view));n*=rsqrt(max(dot(n,n),1e-24));float3 toEye=normalize(-v.view);
 if(dot(n,toEye)<0)n=-n;
 float3 key=normalize(float3(-.55,.65,-.62));float hemi=.5+.5*n.y;
 float diffuse=.31+.17*hemi+.59*saturate(dot(n,key));
 float spec=.15*pow(saturate(dot(n,normalize(key+toEye))),19);
 uint eid=mode==5?geometryEvent(v):0;float3 base=mode==5?drawColour(eid):colour(objTint);
 float3 fill=(base*diffuse+spec*lerp(base,float3(1,1,1),.68))*contact(v,n);
 float fade=rangeCue(v.view.z);
 fill=lerp(fill,base*.43+float3(.05,.07,.10),.48*fade);
 if(mode==5)fill=base;
 float3 dw=max(fwidth(v.bary),1e-7);float3 dist=v.bary/dw;
 float edge=min(dist.x,min(dist.y,dist.z));
 float lineMask=1-smoothstep(edgeWidth*.5-.35,edgeWidth*.5+.65,edge);
 // Dense sub-pixel triangles should not turn a whole surface into black ink.
 float ink=lerp(.88,.36,fade)*lerp(.48,1,smoothstep(1,8,1/max(dw.x,max(dw.y,dw.z))));
 EventOutput o;o.eid=eid?eid:0xffffffffu;o.colour=float4(edgeWidth>0?fill*(1-ink*lineMask):fill,1);return o;
}
EventOutput samplePS(G v){
 EventOutput o;o.eid=mode==5?geometryEvent(v):0;if(mode==5){o.colour=float4(drawColour(o.eid),1);if(!o.eid)o.eid=0xffffffffu;return o;}
 float3 src=lerp(colour(objTint),float3(.5,.8,.95),.60);
 o.colour=float4(lerp(src,src*.45+float3(.05,.07,.10),.70*rangeCue(v.view.z)),1);return o;
}
