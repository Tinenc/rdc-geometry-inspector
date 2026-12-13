// Included inside scene:: after its upload helper. No ID from a different replay is used as an owner.
struct V3{float x,y,z;};
struct Range{U first=0,n=0;};
struct Patch{U owner,first,n;};
struct Object3{
 U visible=0,vectorVisible=0,patches=0;Range faces,points;
 V3 lo={FLT_MAX,FLT_MAX,FLT_MAX},hi={-FLT_MAX,-FLT_MAX,-FLT_MAX};
};
std::unordered_map<U,Object3> obj;
std::unordered_map<U,std::vector<V3>> tempFaces,tempPoints;
std::vector<U> linkedKeys;
rdc::DrawOwners drawOwners;
struct DrawSpan {U eid,first,n;}; // Relative vertex range within one object's packed face buffer.
std::unordered_map<U,std::vector<DrawSpan>> drawSpans;
std::set<U> visibleEvents;
uint64_t attributedPixels=0,geometryPixels=0;
struct EventInfo {bool dispatch;std::string shader;};
std::unordered_map<U,EventInfo> eventCatalog;
std::vector<U> eventPixels; // Frontmost ownership, shared by hover, stats and 2D rendering.
int probeX=-1,probeY=-1;
std::string eventLabel(U eid){
 if(!eid)return "Unknown event";
 auto it=eventCatalog.find(eid);
 // A missing catalogue entry here can only be a proven HW/generic draw fallback.
 return std::string(it!=eventCatalog.end()&&it->second.dispatch?"Dispatch":"Draw")+" EID "+std::to_string(eid)+
        "\n"+(it==eventCatalog.end()?"Shader: (not recorded)":it->second.shader);
}
bool isNanite=true;
void loadEventMap(){
 std::ifstream mf(dir/"manifest.json",std::ios::binary);std::string text((std::istreambuf_iterator<char>(mf)),{});
 auto m=rdc::Json::parse(text);
 std::string prof=m.root.string("profile");
 isNanite=(prof=="gow-nanite-v1"||prof=="pbz-nanite-v1");
 for(auto& row:m.root.array("rasterEvents")){
  auto kind=row.string("kind");U eid=U(row.number("eid"));if(eid&&(kind=="Draw"||kind=="Dispatch"))
   eventCatalog.emplace(eid,EventInfo{kind=="Dispatch",row.string("shader","Shader: (not recorded)")});
 }
 auto f=dir/"visibility_events.bin";eventPixels.resize(size_t(W)*H);
 if(!fs::exists(f))return;
 if(fs::file_size(f)!=eventPixels.size()*sizeof(U))throw std::runtime_error("Wrong event map dimensions");
 std::ifstream in(f,std::ios::binary);read(in,eventPixels.data(),eventPixels.size());
 for(U eid:eventPixels)if(eid&&!eventCatalog.contains(eid))throw std::runtime_error("Missing event metadata");
}
std::set<U> picked;
ComPtr<ID3D12Resource> selectBuf,coverageBuf,faceBuf,pointBuf,zbuf;
D3D12_VERTEX_BUFFER_VIEW faceView{},pointView{};
ComPtr<ID3D12DescriptorHeap> zheap;
ComPtr<ID3D12PipelineState> objectPSO,pointPSO,prepassPSO;
ComPtr<ID3D12DescriptorHeap> zsrvHeap;
std::vector<Patch> patches;D3D12_VERTEX_BUFFER_VIEW patchView{};ComPtr<ID3D12Resource> patchBuf;
U zw=0,zh=0;
float proj[6]{};bool cameraOK=false,inspect=false,inspectAll=false,autoDetail=true,showPoints=true,groupEdges=true;
float yaw=0,pitch=0,groupZoom=1,panX=0,panY=0,edgePx=1.05f,radius=1;
#include "orbit_axes.hpp"
#include "theme.hpp"
V3 pivot{};U lastPicked=Unknown;
U genericMeshCount=0,activeDraw=0;
std::set<U> genericEvents,mainEvents;
std::vector<rdc::main_draw::Hit> mainHits;
struct DrawWire {U eid,n;ComPtr<ID3D12Resource> buffer;D3D12_VERTEX_BUFFER_VIEW view;};
std::vector<DrawWire> mainWires;
bool unknownMain(size_t i){
 if(mainHits.empty()||mainHits[i].tri)return false;
 float z;memcpy(&z,&pix[i].z,4);return rdc::main_draw::foreground(mainHits[i].depth,z);
}
bool isMain(U id){return id>=0x80000000u&&mainEvents.contains(id-0x80000000u);}
bool finite3(V3 v);
void bound(Object3& o,V3 v);
inline constexpr U GenericBase=0x80000000u;
void loadGenericMeshes(){
 for(auto const& file:fs::directory_iterator(dir)){
  auto name=file.path().filename().wstring();if(!name.starts_with(L"gmesh_")||file.path().extension()!=L".bin")continue;
  std::ifstream f(file.path(),std::ios::binary);U nv,ni;float view[4];read(f,&nv,1);read(f,&ni,1);read(f,view,4);
  if(!ni||!nv||ni%3||nv>2000000||ni>4000000||fs::file_size(file)!=24ull+16ull*nv+4ull*ni)continue;
  std::vector<P4> p(nv);std::vector<U> ix(ni);read(f,p.data(),nv);read(f,ix.data(),ni);
  U event=rdc::batchEvent(file.path().stem().string(),"gmesh_");
  if(!event || event>=0x7fffffffu)continue;
  U id=GenericBase+event;
  auto& dest=tempFaces[id];bool good=false;
  for(size_t i=0;i<ni;i+=3){
   V3 q[3];bool ok=true;
   for(int j=0;j<3;j++){
    U k=ix[i+j];if(k>=nv){ok=false;break;}
    float iw=p[k].w;if(!(std::isfinite(iw)&&std::fabs(iw)>1e-8f)){ok=false;break;}
    // Post-VS position is clip space; dividing by w gives a stable NDC frame.
    q[j]={p[k].x/iw,p[k].y/iw,p[k].z/iw};ok&=finite3(q[j]);
   }
   if(!ok)continue;
   dest.insert(dest.end(),q,q+3);for(auto pt:q)bound(obj[id],pt);good=true;
  }
  if(good){genericEvents.insert(event);++genericMeshCount;activeDraw=*genericEvents.begin();}else tempFaces.erase(id);
 }
}
uint64_t groupVisible=0,groupLinked=0,groupCovered=0,groupSamples=0,groupPatches=0;U groupMeshCount=0;
bool has3D=false;V3 wholePivot{};float wholeRadius=1;uint64_t allVisible=0,allLinked=0,allCovered=0,allSamples=0,allPatches=0;
void bound(Object3& o,V3 v){
 o.lo={std::min(o.lo.x,v.x),std::min(o.lo.y,v.y),std::min(o.lo.z,v.z)};
 o.hi={std::max(o.hi.x,v.x),std::max(o.hi.y,v.y),std::max(o.hi.z,v.z)};
}
float bandLimits[6]={0.f,600.f,1500.f,5000.f,20000.f,1e30f};
float medianSceneDepth=0.f;
static constexpr int bands=5;
int band=bands-1,bandsWithData=0;bool useBands=false,hideSky=false,showGround=true;
V3 lockedPivot{};float lockedRadius=1;bool viewLocked=false;V3 camEye{};
std::unordered_map<U,int> bandOf;
std::array<V3,bands> bandPivot{};std::array<float,bands> bandRadius{};
std::array<std::array<uint64_t,3>,bands> bandStats{},bandOwn{};
void computeBands(){
 std::unordered_map<U,std::vector<float>> depth;
 std::vector<float> allDepths;
 for(U y=0;y<H;y++)for(U x=0;x<W;x++){
  const Pixel& s=pix[size_t(y)*W+x];if(!(s.key>>7))continue;float z;std::memcpy(&z,&s.z,4);
  float w=proj[5]/(z-proj[4]);if(w>0&&std::isfinite(w)){depth[s.inst].push_back(w);allDepths.push_back(w);}
 }
 for(const auto& hit:mainHits)if(hit.tri){float w=proj[5]/(hit.depth-proj[4]);if(w>0&&std::isfinite(w)){depth[GenericBase+hit.eid].push_back(w);allDepths.push_back(w);}}
 medianSceneDepth=0.f;
 if(!allDepths.empty()){
  std::nth_element(allDepths.begin(),allDepths.begin()+allDepths.size()/2,allDepths.end());
  medianSceneDepth=allDepths[allDepths.size()/2];
 }
 if(medianSceneDepth>0.f&&medianSceneDepth<150.f){float m[6]={0.f,6.f,15.f,50.f,200.f,1e30f};std::memcpy(bandLimits,m,sizeof(m));}
 else{float cm[6]={0.f,600.f,1500.f,5000.f,20000.f,1e30f};std::memcpy(bandLimits,cm,sizeof(cm));}
 for(auto& [id,v]:depth){std::sort(v.begin(),v.end());float d=v[v.size()/2];
  int b=0;while(b<bands-1&&d>=bandLimits[b+1])++b;bandOf[id]=b;}
 for(auto& [id,o]:obj)if(!bandOf.contains(id))bandOf[id]=0;
 for(auto& b:bandRadius)b=1;
 bandPivot={};bandStats={};bandOwn={};
 std::array<Object3,bands> ext;
 for(auto& [id,o]:obj){
  int b=bandOf.at(id);uint64_t f=o.faces.n/3,pc=o.patches/3,sp=o.points.n;
  bandOwn[b][0]+=f;bandOwn[b][1]+=pc;bandOwn[b][2]+=sp;
  for(int k=b;k<bands;k++){
   bandStats[k][0]+=f;bandStats[k][1]+=pc;bandStats[k][2]+=sp;
   if(f||pc||sp){bound(ext[k],o.lo);bound(ext[k],o.hi);}
  }
 }
 if(bandStats[0][0]||bandStats[0][1]||bandStats[0][2]){
  auto& e=ext[0];V3 c={(e.lo.x+e.hi.x)*.5f,(e.lo.y+e.hi.y)*.5f,(e.lo.z+e.hi.z)*.5f};
  for(int b=0;b<bands;b++){
   bandPivot[b]=c;auto& q=ext[b];
   bandRadius[b]=std::max({.0001f,std::hypot(q.lo.x-c.x,q.lo.y-c.y,q.lo.z-c.z),std::hypot(q.hi.x-c.x,q.hi.y-c.y,q.hi.z-c.z)});
  }
 }
 bandsWithData=(int)std::count_if(bandStats.begin(),bandStats.end(),[](auto& s){return s[0]||s[1]||s[2];});
}
V3 viewpos(float x,float y,float w){return {(x-proj[2]*w)/proj[0],(y-proj[3]*w)/proj[1],w};}
bool finite3(V3 v){return std::isfinite(v.x)&&std::isfinite(v.y)&&std::isfinite(v.z);}
void loadCamera(){std::ifstream f(dir/L"camera.bin",std::ios::binary);if(f.read((char*)proj,sizeof(proj))){cameraOK=std::all_of(proj,proj+6,[](float x){return std::isfinite(x);})&&proj[0]>0&&proj[1]>0&&proj[5]>0;}}
// Admit files only alongside a complete same-generation, native-resolution hit map.
void loadMainDraws(){
 auto index=dir/"main_hits.bin";if(!cameraOK||!hasGeo||!fs::exists(index))return;
 if(fs::file_size(index)!=uint64_t(W)*H*sizeof(rdc::main_draw::Hit))throw std::runtime_error("Invalid main-camera hit map");
 mainHits.resize(size_t(W)*H);std::ifstream f(index,std::ios::binary);read(f,mainHits.data(),mainHits.size());
 for(auto const& file:fs::directory_iterator(dir)){
  if(file.path().extension()!=L".tri")continue;U eid=rdc::batchEvent(file.path().stem().string(),"main_");
  auto bytes=fs::file_size(file);if(!eid||eid>=GenericBase||!bytes||bytes%36||bytes>(192ull<<20))continue;
  U id=GenericBase+eid;auto& vertices=tempFaces[id];vertices.resize(bytes/sizeof(V3));
  std::ifstream in(file.path(),std::ios::binary);read(in,vertices.data(),vertices.size());
  std::vector<P4> clip;clip.reserve(vertices.size());
  for(auto v:vertices){if(!finite3(v))throw std::runtime_error("Invalid main-camera vertex");bound(obj[id],v);
   clip.push_back({proj[0]*v.x+proj[2]*v.z,proj[1]*v.y+proj[3]*v.z,proj[4]*v.z+proj[5],v.z});}
  auto buf=upload(clip.data(),clip.size()*sizeof(P4));mainWires.push_back({eid,U(clip.size()),buf,{buf->GetGPUVirtualAddress(),U(clip.size()*sizeof(P4)),sizeof(P4)}});
  mainEvents.insert(eid);
 }
 std::set<std::pair<U,U>> seen;
 for(auto& hit:mainHits)if(hit.tri){
  if(!mainEvents.contains(hit.eid)||!hit.tri||hit.tri>tempFaces.at(GenericBase+hit.eid).size()/3)throw std::runtime_error("Invalid ordinary draw witness");
  if(seen.emplace(hit.eid,hit.tri).second){auto& o=obj.at(GenericBase+hit.eid);++o.visible;++o.vectorVisible;}
 }
}
// Depth patches approximate the visible surface; their topology is the pixel
// grid, not a set of original asset or compute-shader triangles.
std::vector<unsigned char> patchMask;
void loadPatches(){
 std::ifstream f(dir/L"vis_patches.bin",std::ios::binary),o(dir/L"vis_patches.own",std::ios::binary),m(dir/L"vis_patches.mask",std::ios::binary);
 if(!f||!o||!m)return;U w,h,n,covered;read(f,&w,1);read(f,&h,1);read(f,&n,1);read(f,&covered,1);
 if(w!=W||h!=H||n%3||n>0xffffffffu/12||covered>size_t(W)*H||fs::file_size(dir/L"vis_patches.bin")!=16+12ull*n||fs::file_size(dir/L"vis_patches.own")!=4ull*n||fs::file_size(dir/L"vis_patches.mask")!=(size_t(W)*H+7)/8)throw std::runtime_error("Invalid visibility patches");
 patchMask.resize((size_t(W)*H+7)/8);read(m,patchMask.data(),patchMask.size());
 if(!n){if(covered||std::any_of(patchMask.begin(),patchMask.end(),[](unsigned char v){return v!=0;}))throw std::runtime_error("Invalid empty patch mask");patchMask.clear();return;}
 std::vector<V3> v(n);std::vector<U> own(n);read(f,v.data(),n);read(o,own.data(),n);
 if(!std::all_of(v.begin(),v.end(),finite3)||!std::all_of(own.begin(),own.end(),[](U i){return assetOf.contains(i);}))throw std::runtime_error("Invalid visibility patches");
 for(U i=0;i<n;){U j=i+1;while(j<n&&own[j]==own[i])++j;patches.push_back({own[i],i,j-i});i=j;}
 for(U i=0;i<n;++i)bound(obj[own[i]],v[i]),++obj[own[i]].patches;
 patchBuf=upload(v.data(),n*sizeof(V3));patchView={patchBuf->GetGPUVirtualAddress(),U(n*sizeof(V3)),sizeof(V3)};
}
void collectHW(fs::path path,const std::vector<P4>& v,const std::vector<U>& ix){
 const U eid=rdc::batchEvent(path.stem().string(),"hw_");
 auto op=path;op.replace_extension(L".own");auto kp=path;kp.replace_extension(L".vkey");std::ifstream of(op,std::ios::binary),kf(kp,std::ios::binary);
 if(!of||!kf)return;size_t count=ix.size()/3;if(fs::file_size(op)!=4*count||fs::file_size(kp)!=4*count)return;
 std::vector<U> owners(count),keys(count);read(of,owners.data(),count);read(kf,keys.data(),count);
 for(size_t i=0;i<count;i++){
  U id=owners[i];if(id==Unknown||!assetOf.contains(id)||!keys[i])continue;
  drawOwners.observe(keys[i],id,eid); // .vkey and .own refer to this frame, unlike raw .keys.
  if(!cameraOK)continue;
  V3 q[3];bool ok=true;for(int j=0;j<3;j++){U idx=ix[i*3+j];if(idx>=v.size()){ok=false;break;}auto a=v[idx];q[j]=viewpos(a.x,a.y,a.w);ok&=finite3(q[j]);}
  if(!ok)continue;
  auto a=q[0],b=q[1],c=q[2];double u=b.x-a.x,o=b.y-a.y,t=b.z-a.z,x=c.x-a.x,y=c.y-a.y,z=c.z-a.z;
  if(o*z-t*y==0&&t*x-u*z==0&&u*y-o*x==0)continue;
  auto& dest=tempFaces[id];auto &spans=drawSpans[id];
  if(spans.empty()||spans.back().eid!=eid)spans.push_back({eid,U(dest.size()),0});spans.back().n+=3;
  dest.insert(dest.end(),q,q+3);for(auto pt:q)bound(obj[id],pt);linkedKeys.push_back(keys[i]);
 }
}
void computeWholeFrame(){
 Object3 b;bool hasBounds=false;allVisible=allLinked=allCovered=allSamples=allPatches=0;
 for(auto& [id,o]:obj){allVisible+=o.visible;allLinked+=o.faces.n/3;allCovered+=o.vectorVisible;allSamples+=o.points.n;allPatches+=o.patches/3;
  if(o.faces.n||o.points.n||o.patches){bound(b,o.lo);bound(b,o.hi);hasBounds=true;}}
 if(hasBounds){wholePivot={(b.lo.x+b.hi.x)*.5f,(b.lo.y+b.hi.y)*.5f,(b.lo.z+b.hi.z)*.5f};wholeRadius=std::max(.0001f,std::hypot(b.hi.x-wholePivot.x,b.hi.y-wholePivot.y,b.hi.z-wholePivot.z));}
 has3D=(cameraOK||genericMeshCount)&&(allLinked||allSamples||allPatches);
}
void finishObjects(){
 loadPatches();
 std::sort(linkedKeys.begin(),linkedKeys.end());linkedKeys.erase(std::unique(linkedKeys.begin(),linkedKeys.end()),linkedKeys.end());
 size_t clusters=0;for(U k:linkedKeys)clusters=std::max(clusters,size_t(k>>7)+1);
 std::vector<uint8_t> maybe(clusters,0);for(U k:linkedKeys)maybe[k>>7]=1;
 auto linked=[&](U key){size_t c=key>>7;return c<maybe.size()&&maybe[c]&&std::binary_search(linkedKeys.begin(),linkedKeys.end(),key);};
 // Distinct visible keys are counted in one sorted pass instead of a hash
 // insert on every covered pixel. A key always maps to one instance.
 std::vector<std::pair<U,U>> keyInst;
 keyInst.reserve(pix.size() / 8);
 for (const auto& s : pix) if (s.key >> 7) keyInst.emplace_back(s.key, s.inst);
 std::sort(keyInst.begin(), keyInst.end());
 keyInst.erase(std::unique(keyInst.begin(), keyInst.end(),
                           [](auto& a, auto& b) { return a.first == b.first; }), keyInst.end());
 for (auto& [k, id] : keyInst) { auto& o = obj[id]; ++o.visible; if (linked(k)) ++o.vectorVisible; }
 std::vector<std::array<U,5>> coverage(size_t(W) * H);
 for(U y=0;y<H;y++)for(U x=0;x<W;x++){
  size_t idx=size_t(y)*W+x;const auto& s=pix[idx];auto& row=coverage[idx];U front=0;U traced=eventPixels[idx];eventPixels[idx]=0;
  if(!mainHits.empty()){const auto hit=mainHits[idx];front=hit.tri?hit.eid:0;memcpy(&row[3],&hit.depth,4);
   if(unknownMain(idx)){row[0]=2;++geometryPixels;
    if(hit.eid){eventPixels[idx]=row[1]=hit.eid;++attributedPixels;visibleEvents.insert(hit.eid);}}
   if(front){eventPixels[idx]=front;row[0]=1;row[1]=front;row[2]=hit.tri;++geometryPixels;++attributedPixels;visibleEvents.insert(front);}}
  if(!(s.key>>7))continue;auto& o=obj[s.inst];bool has=linked(s.key);
  U eid=traced?traced:drawOwners.lookup(s.key,s.inst);row[4]=eid;if(!front&&row[0]!=2)++geometryPixels;
  if(!front&&row[0]!=2&&eid){++attributedPixels;visibleEvents.insert(eid);}
  // Keep the original vector coverage bit independent of event attribution.
  if(!front&&row[0]!=2){eventPixels[idx]=eid;row[0]=has?1u:0u;row[1]=eid;}
  if(cameraOK&&!has&&!(patchMask.size()&&(patchMask[(size_t(y)*W+x)/8]&(1u<<((size_t(y)*W+x)%8))))){float z;std::memcpy(&z,&s.z,4);float w=proj[5]/(z-proj[4]);if(w<=0||!std::isfinite(w))continue;
   V3 q=viewpos((2*(x+.5f)/W-1)*w,(1-2*(y+.5f)/H)*w,w);if(!finite3(q))continue;tempPoints[s.inst].push_back(q);bound(o,q);}
 }
 auto pack=[&](auto& src,bool points,auto& gpu,auto& view){
  size_t total=0;for(auto& kv:src)total+=kv.second.size();if(!total)return;if(total>UINT_MAX/sizeof(V3))throw std::runtime_error("3D vertex limit");
  std::vector<V3> all;all.reserve(total);for(auto& [id,v]:src){auto& r=points?obj[id].points:obj[id].faces;r={(U)all.size(),(U)v.size()};all.insert(all.end(),v.begin(),v.end());std::vector<V3>().swap(v);}
  gpu=upload(all.data(),all.size()*sizeof(V3));view={gpu->GetGPUVirtualAddress(),U(all.size()*sizeof(V3)),sizeof(V3)};src.clear();
 };
 coverageBuf=upload(coverage.data(),coverage.size()*sizeof(coverage[0]));pack(tempFaces,false,faceBuf,faceView);pack(tempPoints,true,pointBuf,pointView);std::vector<U>().swap(linkedKeys);
 computeWholeFrame();computeBands();}
void fitGroup(){yaw=pitch=panX=panY=0;groupZoom=1;viewLocked=false;camEye={};}
void resetCaptureView(){fitGroup();}
void syncSelection(bool gpuBusy=true){
 if(gpuBusy)WaitForLastSubmittedFrame();
 std::vector<U> ids(picked.begin(),picked.end());p.nPicked=(U)ids.size();p.solo=!ids.empty();if(ids.empty())ids.push_back(Unknown);
 selectBuf=upload(ids.data(),ids.size()*sizeof(U));std::set<U> assets;groupVisible=groupLinked=groupCovered=groupSamples=groupPatches=0;
 Object3 b;bool hasBounds=false;
 for(U id:picked){auto& o=obj[id];if(assetOf.contains(id))assets.insert(assetOf.at(id).resource);groupVisible+=o.visible;groupLinked+=o.faces.n/3;groupCovered+=o.vectorVisible;groupSamples+=o.points.n;groupPatches+=o.patches/3;if(o.faces.n||o.points.n||o.patches){bound(b,o.lo);bound(b,o.hi);hasBounds=true;}}
 groupMeshCount=(U)assets.size();if(hasBounds){pivot={(b.lo.x+b.hi.x)*.5f,(b.lo.y+b.hi.y)*.5f,(b.lo.z+b.hi.z)*.5f};radius=std::max(.0001f,std::hypot(b.hi.x-pivot.x,b.hi.y-pivot.y,b.hi.z-pivot.z));}
 if(picked.empty())inspect=false;fitGroup();
}
void pick(U id,bool byMesh,bool toggle,bool update=true){
 if((byMesh&&!copiesOf.contains(id))||(!byMesh&&!assetOf.contains(id)&&!isMain(id)))return;
 std::vector<U> hits;if(byMesh){for(auto& [i,row]:assetOf)if(row.resource==id)hits.push_back(i);}else hits.push_back(id);
 bool remove=toggle&&std::all_of(hits.begin(),hits.end(),[](U i){return picked.contains(i);});if(!toggle)picked.clear();
 for(auto i:hits){if(remove)picked.erase(i);else picked.insert(i);}lastPicked=hits.front();if(update)syncSelection();
}
const char* statLabel(const char8_t* zh,const char* en){
 return ImGui::GetFont()->FindGlyphNoFallback(0x7f51)?reinterpret_cast<const char*>(zh):en;
}
std::string separatedCount(uint64_t n){
 auto t=std::to_string(n);for(size_t i=t.size();i>3;i-=3)t.insert(i-3,",");return t;
}
// The triangle breakdown shares one denominator. Replay entries and pixels do not.
void statRow(const char* label,uint64_t n,const char* unit,const char* tip,bool sub=false){
 float end=ImGui::GetCursorPosX()+ImGui::GetContentRegionAvail().x;
 std::string val=separatedCount(n)+" "+unit;
 if(sub)ImGui::SetCursorPosX(ImGui::GetCursorPosX()+9.f);
 ImGui::TextUnformatted(label);bool hovered=ImGui::IsItemHovered();
 ImGui::SameLine(0,6.f);ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(),end-ImGui::CalcTextSize(val.c_str()).x));
 ImGui::TextUnformatted(val.c_str());
 if(tip&&(hovered||ImGui::IsItemHovered())){ImGui::BeginTooltip();ImGui::PushTextWrapPos(ImGui::GetFontSize()*25.f);ImGui::TextUnformatted(tip);ImGui::PopTextWrapPos();ImGui::EndTooltip();}
}
void selectionCounts(){
 const char* faceUnit=statLabel(u8"面","tris");
 theme::section(statLabel(u8"原视角 · 选区","Captured view / selection"));
 statRow(statLabel(u8"可见三角形","Visible triangles"),groupVisible,faceUnit,
  statLabel(u8"原帧 Nanite 可见性缓冲的不同面，或在主深度像素得到验证的普通 Draw 面。旋转视角不改变该数。","Distinct Nanite visibility IDs or ordinary post-VS triangles witnessed at the captured main depth. Orbiting does not change the count."));
 statRow(statLabel(u8"已匹配网格","With mesh"),groupCovered,faceUnit,
  statLabel(u8"上述可见面中，查看器已找到对应顶点和索引的面数。","Visible triangles with matching vertex and index data."),true);
 statRow(statLabel(u8"未匹配网格","Without mesh"),groupVisible-groupCovered,faceUnit,
  statLabel(u8"其余可见面。未匹配不等于都由计算着色器绘制；深度点数也不是面数。","Remaining visible triangles. Unmatched does not imply compute rasterization. A point is not a triangle."),true);
 if(ImGui::CollapsingHeader(statLabel(u8"Tab 可用数据###TabGeometryCounts","Tab geometry###TabGeometryCounts"),inspect?ImGuiTreeNodeFlags_DefaultOpen:ImGuiTreeNodeFlags_None)){
  statRow(statLabel(u8"硬件三角形条目","HW triangle entries"),groupLinked,statLabel(u8"个","entries"),
   statLabel(u8"可绘制的非退化硬件三角形条目，可能含遮挡面或跨批次的重复条目。不是资产总面数。","Drawable, nondegenerate HW triangle entries. May include hidden faces or duplicates across batches. Not the source asset total."));
  statRow(statLabel(u8"可见面重建片","Visibility patches"),groupPatches,faceUnit,
   statLabel(u8"由同一实例中深度接近、且在相机空间局部相邻的 2x2 像素块生成的近似表面，不跨深度或宽度断层，允许分离；不是游戏原始三角形。","Approximate surface from 2x2 blocks with matching instance, similar depth and locally adjacent samples; no crossing depth or width gaps and patches may be separate. Not the original game triangles."));
  statRow(statLabel(u8"深度采样","Depth samples"),groupSamples,statLabel(u8"点","pts"),
   statLabel(u8"未匹配区域中可用于三维显示的像素采样。一面可覆盖多个像素；隐藏点不改变可用数量。","Usable pixel samples from unmatched regions. One face can cover several pixels. Hiding points does not change this count."));
  if(groupLinked)ImGui::TextDisabled("%s",statLabel(u8"条目可含不可见面或重复面。","Entries may be hidden or repeated."));
 }
}
void selectionPanel(){
 U ordinary=U(std::count_if(picked.begin(),picked.end(),isMain));
 ImGui::TextColored(theme::accent,"SELECTION  %u mesh / %u instances",groupMeshCount,U(picked.size())-ordinary);
 if(ordinary)ImGui::Text("%u ordinary draw(s); no asset ID",ordinary);
 if(picked.empty()){ImGui::TextWrapped("Click to select. Ctrl+click adds or removes. Mesh mode selects all visible copies.");return;}
 if(picked.size()==1){auto id=*picked.begin();if(isMain(id))ImGui::Text("Main camera / Draw EID %u",id-GenericBase);else ImGui::Text("Mesh %u  /  Instance %u",assetOf.at(id).resource,id);}else if(!ordinary&&groupMeshCount==1)ImGui::Text("Mesh %u (selected copies)",assetOf.at(*picked.begin()).resource);
 selectionCounts();
 if(picked.size()>1&&ImGui::CollapsingHeader(statLabel(u8"各实例的原视角可见面###PerInstance","Captured visible faces per instance###PerInstance"))){
  ImGui::BeginChild("selectedRows",{0,100},ImGuiChildFlags_Borders);
  for(U id:picked)if(isMain(id))ImGui::Text("Draw %u / %u witnessed tris",id-GenericBase,obj.at(id).visible);else ImGui::Text("%u  / mesh %u  / %u tris",id,assetOf.at(id).resource,obj.at(id).visible);
  ImGui::EndChild();
 }
 if(cameraOK&&groupSamples){
  const bool zh=ImGui::GetFont()->FindGlyphNoFallback(0x7f51)!=nullptr;
  const bool pointsShown=!inspect||showPoints;
  const char* note=nullptr;
  if(zh)note=pointsShown?reinterpret_cast<const char*>(u8"未重建的像素仍作为深度点显示。"):reinterpret_cast<const char*>(u8"未重建像素的深度点已隐藏。");
  else note=pointsShown?"Pixels without a rebuilt surface remain depth points.":"Leftover depth points are hidden.";
  ImGui::TextColored(theme::accent,"%s",note);
 }
 bool enabled=cameraOK&&(groupLinked||groupSamples||groupPatches);ImGui::BeginDisabled(!enabled);
 if(ImGui::Button(inspect?"Back to captured frame [Tab]":"Inspect selection in 3D [Tab]"))inspect=!inspect;ImGui::EndDisabled();
 if(!enabled)ImGui::TextWrapped("No calibrated 3D data. Reimport with this viewer.");
 if(ImGui::Button("Clear selection")){picked.clear();syncSelection();}
}
#include "event_hover.hpp"
void ensureDepth(U w,U h){
 if(zbuf&&zw==w&&zh==h)return;
 // Swap-chain resize waits for all prior submissions before releasing its targets.
 if(!zheap){D3D12_DESCRIPTOR_HEAP_DESC d{};d.NumDescriptors=2;d.Type=D3D12_DESCRIPTOR_HEAP_TYPE_DSV;chk(g_pd3dDevice->CreateDescriptorHeap(&d,IID_PPV_ARGS(&zheap)));}
 if(!zsrvHeap){D3D12_DESCRIPTOR_HEAP_DESC desc{};desc.NumDescriptors=1;desc.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;desc.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;chk(g_pd3dDevice->CreateDescriptorHeap(&desc,IID_PPV_ARGS(&zsrvHeap)));}
 zbuf.Reset();D3D12_HEAP_PROPERTIES hp{};hp.Type=D3D12_HEAP_TYPE_DEFAULT;hp.CreationNodeMask=hp.VisibleNodeMask=1;
 D3D12_RESOURCE_DESC d{};d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;d.Width=w;d.Height=h;d.DepthOrArraySize=d.MipLevels=d.SampleDesc.Count=1;d.Format=DXGI_FORMAT_R32_TYPELESS;d.Flags=D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
 D3D12_CLEAR_VALUE cv{};cv.Format=DXGI_FORMAT_D32_FLOAT;cv.DepthStencil.Depth=1;chk(g_pd3dDevice->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_DEPTH_WRITE,&cv,IID_PPV_ARGS(&zbuf)));auto ds=zheap->GetCPUDescriptorHandleForHeapStart();D3D12_DEPTH_STENCIL_VIEW_DESC zd{};zd.Format=DXGI_FORMAT_D32_FLOAT;zd.ViewDimension=D3D12_DSV_DIMENSION_TEXTURE2D;
 g_pd3dDevice->CreateDepthStencilView(zbuf.Get(),&zd,ds);ds.ptr+=g_pd3dDevice->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);zd.Flags=D3D12_DSV_FLAG_READ_ONLY_DEPTH;g_pd3dDevice->CreateDepthStencilView(zbuf.Get(),&zd,ds);
 D3D12_SHADER_RESOURCE_VIEW_DESC sr{};sr.Format=DXGI_FORMAT_R32_FLOAT;sr.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;sr.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;sr.Texture2D.MipLevels=1;g_pd3dDevice->CreateShaderResourceView(zbuf.Get(),&sr,zsrvHeap->GetCPUDescriptorHandleForHeapStart());zw=w;zh=h;
}
void drawGroup(ID3D12GraphicsCommandList* cmd,D3D12_CPU_DESCRIPTOR_HANDLE rt,U w,U h){
 ensureDepth(w,h);ensureHoverTarget(w,h);
 D3D12_CPU_DESCRIPTOR_HANDLE targets[]={rt,hoverHeap->GetCPUDescriptorHandleForHeapStart()};
 float clear[4]{};cmd->ClearRenderTargetView(targets[1],clear,0,nullptr);
 auto ds=zheap->GetCPUDescriptorHandleForHeapStart();cmd->OMSetRenderTargets(1,&rt,FALSE,&ds);cmd->ClearDepthStencilView(ds,D3D12_CLEAR_FLAG_DEPTH,1,0,0,nullptr);
 bool drawOnly=!hasGeo&&genericMeshCount!=0;
 bool bandView=!drawOnly&&inspectAll&&useBands;
 bool skyHidden=!drawOnly&&inspectAll&&hideSky;
 int viewBand=bandView?band:bands-1;
 if(skyHidden&&viewBand>=bands-1)viewBand=bands-2;
 bool fitCumulative=inspectAll&&(bandView||skyHidden);
 int maxBand=skyHidden?bands-2:bands-1;
 if(!viewLocked){
  auto& q=fitCumulative?bandPivot[maxBand]:(inspectAll?wholePivot:pivot);
  lockedPivot=q;lockedRadius=fitCumulative?bandRadius[maxBand]:(inspectAll?wholeRadius:radius);
  if(drawOnly){auto &o=obj.at(GenericBase+activeDraw);
   lockedPivot={(o.lo.x+o.hi.x)*.5f,(o.lo.y+o.hi.y)*.5f,(o.lo.z+o.hi.z)*.5f};
   lockedRadius=std::max(.0001f,std::hypot(o.hi.x-lockedPivot.x,o.hi.y-lockedPivot.y,o.hi.z-lockedPivot.z));}
  viewLocked=true;}
 p.pivotX=lockedPivot.x;p.pivotY=lockedPivot.y;p.pivotZ=lockedPivot.z;p.invR=1/lockedRadius;auto r=rotation();p.csY=r.cy;p.snY=r.sy;p.csP=r.cp;p.snP=r.sp;
 p.capPx=proj[0];p.capPy=proj[1];p.capCx=proj[2];p.capCy=proj[3];p.capInvR=lockedRadius;p.capFade=lockedRadius*3;
 p.eyeX=camEye.x;p.eyeY=camEye.y;p.eyeZ=camEye.z;
 // Distance clipping happens per instance via bandOf in selected(); the shader
 // must not clip on the orbit-camera depth (that changed the content on rotate).
 p.capClip=1e30f;
 // Fixed depth mapping from the captured camera: near at the origin, far past
 // the farthest geometry. Independent of the displayed distance level so the
 // depth competition between near and far surfaces never changes.
 V3 frustumCenter=fitCumulative?bandPivot[maxBand]:(inspectAll?wholePivot:pivot);
 float frustumRadius=fitCumulative?bandRadius[maxBand]:(inspectAll?wholeRadius:radius);
 p.capZNear=std::max(std::max(.1f,proj[5]/std::max(.01f,1.f-proj[4])),frustumCenter.z-frustumRadius*4.f);p.capZFar=std::max(p.capZNear+1.f,frustumCenter.z+frustumRadius*4.f);
 p.captureA=proj[4];p.captureB=proj[5];p.sx=p.sy=groupZoom;p.pad2=drawOnly?1.f:0.f;
 if(drawOnly){p.capPx=p.capPy=2.f;p.capCx=p.capCy=0;p.capZNear=.05f;p.capZFar=12.f;
  p.sx*=vp.Height/vp.Width;p.capInvR=1;p.capFade=4.f;}
 p.dragX=panX;p.dragY=panY;p.edgeWidth=groupEdges?edgePx:0;
 p.viewW=vp.Width;p.viewH=vp.Height;p.aoMix=contactAmount;p.fadeMix=depthCue;
 // Distance bands are cumulative over the CAPTURED camera depth (bandOf),
 // never over the current orbit camera. Rotating or walking must not add or
 // remove geometry.
 auto selected=[&](U id){
  if(drawOnly)return id==GenericBase+activeDraw;
  if(!inspectAll)return picked.contains(id);
  int b=bandOf.contains(id)?bandOf.at(id):0;
  if(skyHidden&&b==bands-1)return false;
  return b<=viewBand;};
 uint64_t linked=allLinked,patchTris=allPatches,samples=allSamples;
 if(!inspectAll){linked=groupLinked;patchTris=groupPatches;samples=groupSamples;}
 auto tintOf=[&](U id){if(p.mode==EventMode)return drawOnly?activeDraw:isMain(id)?id-GenericBase:0u;auto it=assetOf.find(id);return p.mode==AssetMode&&it!=assetOf.end()?it->second.resource:id;};
 auto drawList=[&](bool points,ID3D12PipelineState* pipe){
  auto& view=points?pointView:faceView;if(!view.SizeInBytes)return;
  cmd->SetPipelineState(pipe);cmd->IASetPrimitiveTopology(points?D3D_PRIMITIVE_TOPOLOGY_POINTLIST:D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);cmd->IASetVertexBuffers(0,1,&view);
  for(auto& [id,o]:obj){if(!selected(id))continue;auto span=points?o.points:o.faces;if(!span.n)continue;p.detail=points&&p.mode==EventMode&&!drawOnly;p.pad=isMain(id)?id-GenericBase:0;
   if(p.mode==EventMode&&!points&&!drawOnly&&pipe==objectPSO.Get()){
    auto ranges=drawSpans.find(id);if(ranges!=drawSpans.end()){
     for(auto part:ranges->second){p.objTint=part.eid;cmd->SetGraphicsRoot32BitConstants(0,sizeof(p)/4,&p,0);cmd->DrawInstanced(part.n,1,span.first+part.first,0);}
     continue;
    }
   }
   p.objTint=p.detail?id:tintOf(id);cmd->SetGraphicsRoot32BitConstants(0,sizeof(p)/4,&p,0);cmd->DrawInstanced(span.n,1,span.first,0);}
 };
 auto drawPatches=[&](ID3D12PipelineState* pipe){
  p.pad=0;p.detail=p.mode==EventMode;if(!patchView.SizeInBytes)return;
  cmd->SetPipelineState(pipe);cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);cmd->IASetVertexBuffers(0,1,&patchView);
  for(auto& q:patches)if(selected(q.owner)){p.objTint=p.detail?q.owner:tintOf(q.owner);cmd->SetGraphicsRoot32BitConstants(0,sizeof(p)/4,&p,0);cmd->DrawInstanced(q.n,1,q.first,0);}
 };
 if(linked||patchTris){
  cmd->OMSetRenderTargets(0,nullptr,FALSE,&ds);if(linked)drawList(false,prepassPSO.Get());drawPatches(prepassPSO.Get());cmd->OMSetRenderTargets(0,nullptr,FALSE,nullptr);
  D3D12_RESOURCE_BARRIER b{};b.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;b.Transition.pResource=zbuf.Get();b.Transition.Subresource=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
  b.Transition.StateBefore=D3D12_RESOURCE_STATE_DEPTH_WRITE;b.Transition.StateAfter=D3D12_RESOURCE_STATE_DEPTH_READ|D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;cmd->ResourceBarrier(1,&b);
  auto ro=ds;ro.ptr+=g_pd3dDevice->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);cmd->OMSetRenderTargets(1,&rt,FALSE,&ro);
  if(showGround&&!drawOnly){cmd->SetPipelineState(groundPSO.Get());cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);cmd->SetGraphicsRoot32BitConstants(0,sizeof(p)/4,&p,0);cmd->DrawInstanced(6,1,0,0);}
  ID3D12DescriptorHeap* heap=zsrvHeap.Get();cmd->SetDescriptorHeaps(1,&heap);cmd->SetGraphicsRootDescriptorTable(5,heap->GetGPUDescriptorHandleForHeapStart());
  cmd->OMSetRenderTargets(2,targets,FALSE,&ro);if(linked)drawList(false,objectPSO.Get());drawPatches(objectPSO.Get());
  cmd->OMSetRenderTargets(0,nullptr,FALSE,nullptr);std::swap(b.Transition.StateAfter,b.Transition.StateBefore);cmd->ResourceBarrier(1,&b);
 }
 if(showPoints&&samples){cmd->OMSetRenderTargets(2,targets,FALSE,&ds);drawList(true,pointPSO.Get());}
 cmd->OMSetRenderTargets(1,&rt,FALSE,nullptr);if(p.mode==EventMode)queueGroupHover(cmd,w,h);
}
