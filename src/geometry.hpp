#pragma once
#include <d3dcompiler.h>
#include "theme.hpp"
#include "draw_ids.hpp"
#include "json.hpp"
#include "main_draw.hpp"
#include <shellapi.h>
#include <wrl/client.h>
#include <filesystem>
#include <fstream>
#include <vector>
#include <array>
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>
#include <cstdint>
#include <cfloat>
#include <unordered_map>
#include <unordered_set>
#include <set>
#include <charconv>
#include <cstring>
namespace scene {
using Microsoft::WRL::ComPtr; namespace fs=std::filesystem; using U=uint32_t;
U W=0,H=0,frame=0; U visibleKeys=0;
constexpr U Unknown=0xffffffffu, AssetMode=4, EventMode=5;
struct Pixel{U key,inst,z,asset;}; static_assert(sizeof(Pixel)==16);
struct AssetRow {U instance,primitive,resource,hierarchy;};
static_assert(sizeof(AssetRow)==16);
std::unordered_map<U,AssetRow> assetOf;
std::unordered_map<U,U> copiesOf;
struct P4{float x,y,z,w;};
struct Mesh{ComPtr<ID3D12Resource> vb,ib;D3D12_VERTEX_BUFFER_VIEW vv{};D3D12_INDEX_BUFFER_VIEW iv{};U n;};
struct Settings{float cx=.5f,cy=.5f,zoom=1;U mode=AssetMode,lines=1,ink=43,gate=1,sel=0,solo=0;float rgbMix=.5f;U rgbWidth=0,rgbHeight=0,pinWire=0,sceneW=0,sceneH=0,nPicked=0;float pivotX=0,pivotY=0,pivotZ=0,invR=1,csY=1,snY=0,csP=1,snP=0,sx=1,sy=1,dragX=0,dragY=0,edgeWidth=1;U objTint=0,detail=0,pad=0;float viewW=1,viewH=1,aoMix=0,fadeMix=0;float capPx=1,capPy=1,capCx=0,capCy=0,capZNear=1,capZFar=1e9,capInvR=1,capFade=0,capClip=1e30f;float eyeX=0,eyeY=0,eyeZ=0,pad2=0,captureA=0,captureB=0;} p;
static_assert(sizeof(Settings)==51*4);
fs::path dir,binDir,session;std::unordered_map<U,std::string> names;
std::string primaryLabel, packageSummary, captureLabel;std::vector<std::string> notes;bool hasSecond=false,hasGeo=false;
fs::path extended(fs::path p){auto w=fs::absolute(p).native();if(w.starts_with(L"\\\\?\\"))return w;if(w.starts_with(L"\\\\"))return L"\\\\?\\UNC\\"+w.substr(2);return L"\\\\?\\"+w;}
bool validDims(U w,U h){return w&&h&&w<=32768&&h<=32768&&uint64_t(w)*h<=32000000;}
 std::vector<Pixel> pix;std::vector<Mesh> meshes;uint64_t tris=0; bool overlay=false,quiet=false,requestedMesh=false;
int rgbPercent=50, rgbSource=0;bool enableRGB=true,keepWire=false;bool peek=false;
struct RGBLayer{U w=0,h=0;ComPtr<ID3D12Resource> gpu;}; RGBLayer rgbLayers[2];
int appFrames=0; D3D12_VIEWPORT vp{}; ComPtr<ID3D12Resource> pixelbuf,readback; ComPtr<ID3D12RootSignature> root;
ComPtr<ID3D12PipelineState> flat,wire,groundPSO;D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};std::string message;
void chk(HRESULT hr){if(FAILED(hr))throw std::runtime_error("DirectX error: "+std::to_string((unsigned)hr));}
template<class T> void read(std::ifstream& f,T* dst,size_t n){if(!f.read((char*)dst,n*sizeof(T)))throw std::runtime_error("Incomplete geometry file");}
ComPtr<ID3D12Resource> buffer(size_t n,D3D12_HEAP_TYPE heap) {
 D3D12_HEAP_PROPERTIES hp{}; hp.Type=heap; hp.CreationNodeMask=hp.VisibleNodeMask=1; D3D12_RESOURCE_DESC desc{};
 desc.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;desc.Width=n;desc.Height=desc.DepthOrArraySize=desc.MipLevels=desc.SampleDesc.Count=1;desc.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
 ComPtr<ID3D12Resource> r;chk(g_pd3dDevice->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&desc,heap==D3D12_HEAP_TYPE_READBACK?D3D12_RESOURCE_STATE_COPY_DEST:D3D12_RESOURCE_STATE_GENERIC_READ,nullptr,IID_PPV_ARGS(&r)));return r;
}
ComPtr<ID3D12Resource> upload(const void* d,size_t n){auto r=buffer(n,D3D12_HEAP_TYPE_UPLOAD);void* ptr=nullptr;D3D12_RANGE no{0,0};chk(r->Map(0,&no,&ptr));memcpy(ptr,d,n);r->Unmap(0,nullptr);return r;}
#include "selection3d.hpp"
ComPtr<ID3DBlob> shader(const char* fn,const char* target){ComPtr<ID3DBlob> b,e;auto hr=D3DCompileFromFile((binDir/L"scene-rgb.hlsl").c_str(),nullptr,nullptr,fn,target,D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&b,&e);if(FAILED(hr)&&e)throw std::runtime_error(std::string((const char*)e->GetBufferPointer(),e->GetBufferSize()));chk(hr);return b;}
void reset(){
 WaitForLastSubmittedFrame();
 assetOf.clear();copiesOf.clear();names.clear();pix.clear();meshes.clear();tris=0;
 primaryLabel.clear();packageSummary.clear();captureLabel.clear();notes.clear();
 hasSecond=false;hasGeo=false;overlay=false;requestedMesh=false;enableRGB=true;keepWire=false;peek=false;
 rgbPercent=50;rgbSource=0;appFrames=0;message.clear();
 for(auto& r:rgbLayers)r={};
 pixelbuf.Reset();readback.Reset();root.Reset();flat.Reset();wire.Reset();groundPSO.Reset();
 selectBuf.Reset();coverageBuf.Reset();faceBuf.Reset();pointBuf.Reset();zbuf.Reset();patchBuf.Reset();
 zheap.Reset();zsrvHeap.Reset();objectPSO.Reset();pointPSO.Reset();prepassPSO.Reset();
 faceView={};pointView={};patchView={};fp={};zw=zh=0;
 drawOwners.clear();drawSpans.clear();visibleEvents.clear();eventCatalog.clear();eventPixels.clear();probeX=probeY=-1;resetHover();attributedPixels=geometryPixels=0;
 obj.clear();tempFaces.clear();tempPoints.clear();linkedKeys.clear();picked.clear();patches.clear();patchMask.clear();
 bandOf.clear();bandPivot={};bandRadius={};bandStats={};bandOwn={};lastPicked=Unknown;genericMeshCount=0;genericEvents.clear();mainEvents.clear();mainHits.clear();mainWires.clear();activeDraw=0;
 cameraOK=false;inspect=false;inspectAll=false;showPoints=true;groupEdges=true;autoDetail=true;showAxes=true;worldBasis=false;
 yaw=pitch=panX=panY=0;groupZoom=1;edgePx=1.05f;radius=1;contactAmount=0.f;depthCue=.72f;
 proj[0]=proj[1]=proj[2]=proj[3]=proj[4]=proj[5]=0;wholePivot={};wholeRadius=1;camEye={};lockedPivot={};lockedRadius=1;viewLocked=false;
 groupVisible=groupLinked=groupCovered=groupSamples=groupPatches=0;groupMeshCount=0;has3D=false;
 allVisible=allLinked=allCovered=allSamples=allPatches=0;
 band=bands-1;bandsWithData=0;useBands=false;hideSky=false;showGround=true;isNanite=true;medianSceneDepth=0.f;
 {float cm[6]={0.f,600.f,1500.f,5000.f,20000.f,1e30f};std::memcpy(bandLimits,cm,sizeof(cm));}
 axesBase={V3{1,0,0},V3{0,1,0},V3{0,0,1}};
 p=Settings{};
}
bool legacyDrawSnapshot=false;
void init(int argc,char**argv){
 legacyDrawSnapshot=false;
 wchar_t mod[32768];GetModuleFileNameW(nullptr,mod,32768);binDir=fs::path(mod).parent_path();
 if(auto sd=_wgetenv(L"RDC_SHADER_DIR"))binDir=fs::path(sd);auto ds=_wgetenv(L"RDC_DATASET"),ctx=_wgetenv(L"RDC_SESSION");if(!ds||!ctx)throw std::runtime_error("Start RdcInspector.exe and choose a capture.");dir=extended(ds);session=extended(ctx);
 {std::ifstream n(session/"names.tsv");std::string line;while(std::getline(n,line)){auto t=line.find(char(9));if(t!=std::string::npos)names.emplace((U)std::stoul(line.substr(0,t)),line.substr(t+1));}}
 {std::ifstream t(session/"panel.txt");std::getline(t,primaryLabel);std::getline(t,packageSummary);std::getline(t,captureLabel);std::string line;while(std::getline(t,line))notes.push_back(line);}
 for(int i=1;i<argc;i++){std::string a=argv[i];if(a=="--snapshot")quiet=true;if(a=="--wire")requestedMesh=true;if(a=="--instance")p.mode=0;if(a=="--asset")p.mode=AssetMode;if(a=="--draw-colour"||a=="--event-colour"){p.mode=EventMode;legacyDrawSnapshot=a=="--draw-colour";}if(a.starts_with("--event-probe="))sscanf_s(a.c_str()+14,"%d,%d",&probeX,&probeY);if(a=="--flat")p.lines=0;if(a.starts_with("--rgb="))rgbPercent=std::clamp(std::stoi(a.substr(6)),0,100);if(a=="--backbuffer")rgbSource=1;if(a=="--pin-wire")keepWire=true;if(a.starts_with("--zoom="))p.zoom=std::clamp(std::stof(a.substr(7)),1.f,192.f);if(a.starts_with("--isolate-asset=")){p.mode=AssetMode;p.solo=1;p.sel=(U)std::stoul(a.substr(16));}}
 // The frame-local visibility slot and its cluster table cannot be sampled in separate replays.
 // The offline pair exporter instead writes an already-resolved instance for each pixel.
 std::ifstream af(dir/"geometry.gmap",std::ios::binary|std::ios::ate);
 if(!af)throw std::runtime_error("Missing verified geometry.gmap beside the viewer.");
 auto size=(uint64_t)af.tellg();af.seekg(0);char magic[4];U width,height,entries,resources;
 read(af,magic,4);read(af,&frame,1);read(af,&width,1);read(af,&height,1);read(af,&entries,1);read(af,&resources,1);read(af,&visibleKeys,1);
 W=p.sceneW=width;H=p.sceneH=height;hasGeo=entries!=0;if(!hasGeo)rgbPercent=100;
 if(std::memcmp(magic,"GMP2",4)||!validDims(W,H)||resources>entries||size!=28ull+16ull*entries+12ull*W*H)throw std::runtime_error("Invalid synchronized capture dataset");
 for(U k=0;k<entries;k++){AssetRow row;read(af,&row,1);if(row.resource==Unknown||!assetOf.emplace(row.instance,row).second)throw std::runtime_error("Invalid asset record");++copiesOf[row.resource];}
 if(copiesOf.size()!=resources||(p.solo&&!copiesOf.contains(p.sel)))throw std::runtime_error("Unknown resource in paired capture dataset");
 std::vector<std::array<U,3>> samples(W*H);read(af,samples.data(),samples.size());pix.resize(W*H);
 U maxInst=0;for(auto& [id,row]:assetOf)maxInst=std::max(maxInst,id);
 if(uint64_t(maxInst)+1>40000000)throw std::runtime_error("Invalid instance range");
 std::vector<U> instAsset(size_t(maxInst)+1,Unknown);for(auto& [id,row]:assetOf)instAsset[id]=row.resource;
 for(size_t k=0;k<samples.size();k++){auto [key,instance,z]=samples[k];U asset=Unknown;if(key>>7){if(instance>=instAsset.size()||instAsset[instance]==Unknown)throw std::runtime_error("Missing synchronized instance");asset=instAsset[instance];}pix[k]={key,instance,z,asset};}
 pixelbuf=upload(pix.data(),pix.size()*sizeof(Pixel));
 std::ifstream rgb(dir/"image.rgbpack",std::ios::binary|std::ios::ate);if(!rgb)throw std::runtime_error("Missing image.rgbpack");
 auto rgbBytes=(uint64_t)rgb.tellg();rgb.seekg(0);char tag[4];U hdr[5];read(rgb,tag,4);read(rgb,hdr,5);
 if(std::memcmp(tag,"RGB1",4)||hdr[0]!=frame||!validDims(hdr[1],hdr[2])||((hdr[3]||hdr[4])&&!validDims(hdr[3],hdr[4]))||rgbBytes!=24ull+4ull*hdr[1]*hdr[2]+4ull*hdr[3]*hdr[4])throw std::runtime_error("Unexpected RGB reference data");
 hasSecond=hdr[3]>0;if(!hasSecond)rgbSource=0;for(U k=0;k<(hasSecond?2u:1u);k++){auto& ref=rgbLayers[k];ref.w=hdr[1+2*k];ref.h=hdr[2+2*k];std::vector<U> v(size_t(ref.w)*ref.h);read(rgb,v.data(),v.size());ref.gpu=upload(v.data(),v.size()*sizeof(U));}
 loadCamera();loadAxes();
 for(auto const& file:fs::directory_iterator(dir)){
 auto name=file.path().filename().wstring();if(!name.starts_with(L"hw_")||file.path().extension()!=L".bin")continue;
 std::ifstream f(file.path(),std::ios::binary);U nv,ni;float view[4];read(f,&nv,1);read(f,&ni,1);read(f,view,4);
 if(!ni||!nv||ni%3||nv>4000000||ni>16000000||fs::file_size(file)!=24ull+16ull*nv+4ull*ni)throw std::runtime_error("Incomplete HW export");
 std::vector<P4> v(nv);std::vector<U> ix(ni);read(f,v.data(),nv);read(f,ix.data(),ni);
 if(view[0]!=0||view[1]!=0||view[2]!=W||view[3]!=H){for(auto& a:v){a.x=((a.x+a.w)*view[2]+2*view[0]*a.w)/W-a.w;a.y=a.w-((a.w-a.y)*view[3]+2*view[1]*a.w)/H;}}
 collectHW(file.path(),v,ix);
 Mesh m; m.vb=upload(v.data(),nv*16ull);m.ib=upload(ix.data(),ni*4ull);m.vv={m.vb->GetGPUVirtualAddress(),nv*16,16};m.iv={m.ib->GetGPUVirtualAddress(),ni*4,DXGI_FORMAT_R32_UINT};m.n=ni;tris+=ni/3;meshes.push_back(std::move(m));}
 loadGenericMeshes();loadMainDraws();loadEventMap();
 finishObjects();
 if(!hasGeo&&genericMeshCount){p.mode=EventMode;inspectAll=true;viewLocked=false;}
 D3D12_DESCRIPTOR_RANGE depthRange{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,1,4,0,0};
 D3D12_ROOT_PARAMETER params[6]={};params[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;params[0].Constants={0,0,sizeof(p)/4};params[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_SRV;params[1].Descriptor={0,0};params[2].ParameterType=D3D12_ROOT_PARAMETER_TYPE_SRV;params[2].Descriptor={1,0};params[3].ParameterType=D3D12_ROOT_PARAMETER_TYPE_SRV;params[3].Descriptor={2,0};params[4].ParameterType=D3D12_ROOT_PARAMETER_TYPE_SRV;params[4].Descriptor={3,0};
 D3D12_ROOT_SIGNATURE_DESC desc{};params[5].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;params[5].DescriptorTable={1,&depthRange};params[5].ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;desc.NumParameters=6;desc.pParameters=params;desc.Flags=D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;ComPtr<ID3DBlob> sig;chk(D3D12SerializeRootSignature(&desc,D3D_ROOT_SIGNATURE_VERSION_1,&sig,nullptr));chk(g_pd3dDevice->CreateRootSignature(0,sig->GetBufferPointer(),sig->GetBufferSize(),IID_PPV_ARGS(&root)));
 auto make=[&](int kind){bool w=kind==1,group=kind>=2,pt=kind==3,ground=kind==5;auto vs=shader(ground?"groundVS":group?"groupVS":w?"meshRealVS":"fullVS","vs_5_1"),ps=shader(kind==4?"clipPS":ground?"groundPS":pt?"samplePS":group?"groupPS":w?"meshPS":"fullPS","ps_5_1");
 D3D12_GRAPHICS_PIPELINE_STATE_DESC s{};s.pRootSignature=root.Get();s.VS={vs->GetBufferPointer(),vs->GetBufferSize()};s.PS={ps->GetBufferPointer(),ps->GetBufferSize()};
 D3D12_INPUT_ELEMENT_DESC el={"POSITION",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,0,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0};if(group)el.Format=DXGI_FORMAT_R32G32B32_FLOAT;if((group&&!ground)||w)s.InputLayout={&el,1};
 auto& b=s.BlendState.RenderTarget[0]; b.SrcBlend=b.SrcBlendAlpha=D3D12_BLEND_ONE;b.DestBlend=b.DestBlendAlpha=D3D12_BLEND_ZERO;b.BlendOp=b.BlendOpAlpha=D3D12_BLEND_OP_ADD;b.LogicOp=D3D12_LOGIC_OP_NOOP;b.RenderTargetWriteMask=D3D12_COLOR_WRITE_ENABLE_ALL;s.SampleMask=UINT_MAX;s.RasterizerState.FillMode=w?D3D12_FILL_MODE_WIREFRAME:D3D12_FILL_MODE_SOLID;s.RasterizerState.CullMode=D3D12_CULL_MODE_NONE;s.RasterizerState.DepthClipEnable=TRUE;
 if(ground){b.BlendEnable=TRUE;b.SrcBlend=D3D12_BLEND_SRC_ALPHA;b.DestBlend=D3D12_BLEND_INV_SRC_ALPHA;b.SrcBlendAlpha=D3D12_BLEND_ONE;b.DestBlendAlpha=D3D12_BLEND_INV_SRC_ALPHA;}
 s.DepthStencilState.DepthEnable=FALSE;s.DepthStencilState.DepthWriteMask=D3D12_DEPTH_WRITE_MASK_ZERO;s.DepthStencilState.DepthFunc=D3D12_COMPARISON_FUNC_ALWAYS;if(group){s.DepthStencilState.DepthEnable=TRUE;s.DepthStencilState.DepthWriteMask=(kind==2||kind==5)?D3D12_DEPTH_WRITE_MASK_ZERO:D3D12_DEPTH_WRITE_MASK_ALL;s.DepthStencilState.DepthFunc=D3D12_COMPARISON_FUNC_LESS_EQUAL;s.DSVFormat=DXGI_FORMAT_D32_FLOAT;}s.PrimitiveTopologyType=pt?D3D12_PRIMITIVE_TOPOLOGY_TYPE_POINT:D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;s.NumRenderTargets=(kind==2||kind==3)?2:1;s.RTVFormats[0]=DXGI_FORMAT_R8G8B8A8_UNORM;if(s.NumRenderTargets==2)s.RTVFormats[1]=DXGI_FORMAT_R32_UINT;s.SampleDesc.Count=1;if(kind==4){b.RenderTargetWriteMask=0;}ComPtr<ID3D12PipelineState> state;chk(g_pd3dDevice->CreateGraphicsPipelineState(&s,IID_PPV_ARGS(&state)));return state;};
 flat=make(0);wire=make(1);objectPSO=make(2);pointPSO=make(3);prepassPSO=make(4);groundPSO=make(5);
 if(p.solo)pick(p.sel,true,false,false);
 for(int i=1;i<argc;i++){std::string a=argv[i];if(a.starts_with("--add-draw="))pick(GenericBase+U(std::stoul(a.substr(11))),false,true,false);if(a.starts_with("--add-instance="))pick((U)std::stoul(a.substr(15)),false,true,false);if(a.starts_with("--add-mesh="))pick((U)std::stoul(a.substr(11)),true,true,false);}
 syncSelection(false);
 for(int i=1;i<argc;i++){std::string a=argv[i];if(a.starts_with("--orbit=")&&cameraOK&&!picked.empty()){inspect=true;sscanf_s(a.c_str()+8,"%f,%f",&yaw,&pitch);}if(a=="--whole-frame"&&has3D){inspectAll=true;inspect=false;viewLocked=false;}if(a=="--all-geometry"){useBands=false;hideSky=false;}if(a.starts_with("--band=")){band=std::clamp(std::stoi(a.substr(7)),0,bands-1);useBands=true;hideSky=true;}if(a.starts_with("--group-zoom="))groupZoom=std::clamp(std::stof(a.substr(13)),.02f,512.f);if(a.starts_with("--group-pan="))sscanf_s(a.c_str()+12,"%f,%f",&panX,&panY);if(a.starts_with("--cam="))sscanf_s(a.c_str()+6,"%f,%f,%f",&camEye.x,&camEye.y,&camEye.z);if(a=="--no-samples")showPoints=false;if(a=="--hide-axes")showAxes=false;if(a.starts_with("--contact="))contactAmount=std::clamp(std::stof(a.substr(10)),0.f,1.f);if(a.starts_with("--fade="))depthCue=std::clamp(std::stof(a.substr(7)),0.f,1.f);}
 if(requestedMesh&&!meshes.empty())p.mode=3;
}
void showGeometryResolution(){
 if(hasGeo)ImGui::TextDisabled("%s %u x %u  ->  RGB %u x %u",isNanite?"Visibility":"Depth",W,H,rgbLayers[rgbSource].w,rgbLayers[rgbSource].h);
}
void ui(){
 auto& io=ImGui::GetIO();float h=io.DisplaySize.y,w=io.DisplaySize.x,side=std::min(390.f,std::max(260.f,w*.34f));float available=std::max(1.f,w-side);// Fit the active geometry and RGB to the same presentation canvas.
 const auto& rgb=rgbLayers[rgbSource];float sc=std::min(available/rgb.w,h/rgb.h);
 vp={(available-rgb.w*sc)/2,(h-rgb.h*sc)/2,rgb.w*sc,rgb.h*sc,0,1};auto m=io.MousePos;float u=(m.x-vp.TopLeftX)/vp.Width-.5f,v=(m.y-vp.TopLeftY)/vp.Height-.5f;
 bool over=(fabsf(u)<=.5f&&fabsf(v)<=.5f);
 const bool drawOnly=!hasGeo && genericMeshCount>0;
 if(!quiet&&!io.WantTextInput&&ImGui::IsKeyPressed(ImGuiKey_Tab)&&drawOnly&&has3D){inspectAll=!inspectAll;inspect=false;fitGroup();}
 if(!quiet&&!io.WantTextInput&&ImGui::IsKeyPressed(ImGuiKey_Tab)&&!drawOnly&&cameraOK&&((inspectAll&&has3D)||(!picked.empty()&&(groupLinked||groupSamples||groupPatches)))){if(inspectAll){inspectAll=false;inspect=false;}else{inspect=!inspect;fitGroup();}}
 bool threeD=inspect||inspectAll;
 if(threeD && !quiet && ImGui::IsKeyPressed(ImGuiKey_Escape)){inspect=inspectAll=false;}
 if(threeD){
  bool canvas=m.x>=0&&m.x<available&&m.y>=0&&m.y<h;
  auto fromCanvas=[&](int k){auto a=io.MouseClickedPos[k];return a.x>=0&&a.x<available&&a.y>=0&&a.y<h;};
  if(fromCanvas(0)&&ImGui::IsMouseDown(0)){yaw-=io.MouseDelta.x*.009f;pitch=std::clamp(pitch-io.MouseDelta.y*.009f,-1.56f,1.56f);}
  if((fromCanvas(1)&&ImGui::IsMouseDown(1))||(fromCanvas(2)&&ImGui::IsMouseDown(2))){panX+=2*io.MouseDelta.x/available;panY-=2*io.MouseDelta.y/h;}
  if(canvas&&io.MouseWheel){float old=groupZoom;groupZoom=std::clamp(groupZoom*powf(1.2f,io.MouseWheel),.02f,512.f);float k=groupZoom/old,x=2*m.x/available-1,y=1-2*m.y/h;panX=x+(panX-x)*k;panY=y+(panY-y)*k;}
  if(ImGui::IsKeyPressed(ImGuiKey_F))fitGroup();
  if(!quiet&&!io.WantTextInput&&!io.KeyCtrl&&!io.KeyShift){
   auto r=rotation();
   float walkMin=(medianSceneDepth>0.f&&medianSceneDepth<150.f)?1.f:100.f;
   float walkMax=(medianSceneDepth>0.f&&medianSceneDepth<150.f)?30.f:1800.f;
   float step=io.DeltaTime*(inspectAll&&!drawOnly?std::clamp(lockedRadius,walkMin,walkMax):lockedRadius)*.35f*(io.KeyAlt?4.f:1.f);
   float f=float(ImGui::IsKeyDown(ImGuiKey_W)||ImGui::IsKeyDown(ImGuiKey_UpArrow))-float(ImGui::IsKeyDown(ImGuiKey_S)||ImGui::IsKeyDown(ImGuiKey_DownArrow));
   float s=float(ImGui::IsKeyDown(ImGuiKey_D)||ImGui::IsKeyDown(ImGuiKey_RightArrow))-float(ImGui::IsKeyDown(ImGuiKey_A)||ImGui::IsKeyDown(ImGuiKey_LeftArrow));
   float u=float(ImGui::IsKeyDown(ImGuiKey_E)||ImGui::IsKeyDown(ImGuiKey_PageUp))-float(ImGui::IsKeyDown(ImGuiKey_Q)||ImGui::IsKeyDown(ImGuiKey_PageDown));
   if(f||s||u){V3 d=r.inv(V3{s*step,u*step,f*step});camEye.x+=d.x;camEye.y+=d.y;camEye.z+=d.z;}
  }
  ImGui::SetNextWindowPos({w-side,0});ImGui::SetNextWindowSize({side,h});ImGui::Begin("Inspector3D",nullptr,ImGuiWindowFlags_NoTitleBar|ImGuiWindowFlags_NoResize|ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoSavedSettings);
  ImGui::TextColored(theme::accent,"3D VIEW");ImGui::SameLine();ImGui::TextDisabled("%s",drawOnly?"Post-VS draw":inspectAll?"Whole frame":"Selection");
  showGeometryResolution();
  theme::section("SCOPE");
 if(inspectAll){
  if(drawOnly){
   if(ImGui::BeginCombo("Draw EID",std::to_string(activeDraw).c_str())){
    for(U eid:genericEvents){if(ImGui::Selectable(std::to_string(eid).c_str(),eid==activeDraw)){activeDraw=eid;fitGroup();}}
    ImGui::EndCombo();
   }
   ImGui::Text("%u post-VS triangles",obj.at(GenericBase+activeDraw).faces.n/3);
   ImGui::TextWrapped("One draw at a time, in normalized device coordinates. Not a world-space mesh or an asset ID.");
  }else{
  if(isNanite)ImGui::TextDisabled("%u Nanite instances / %u meshes",(U)assetOf.size(),(U)copiesOf.size());
  else ImGui::TextDisabled("D3D12 main-depth surface (%u x %u)",W,H);
  ImGui::Text("%u ordinary main-camera draws",(U)mainEvents.size());
  ImGui::Checkbox("Distance bands",&useBands);ImGui::SameLine();ImGui::Checkbox("Hide sky",&hideSky);
  if(useBands){
   ImGui::SetNextItemWidth(-1);
   ImGui::SliderInt("##band",&band,0,bands-1,"");
   char bLabel[64];
   if(band==bands-1)std::snprintf(bLabel,sizeof(bLabel),"All (<=sky)");
   else if(band==0)std::snprintf(bLabel,sizeof(bLabel),"<=%.0f (near)",bandLimits[1]);
   else std::snprintf(bLabel,sizeof(bLabel),"<=%.0f",bandLimits[band+1]);
   int shown=hideSky?std::min(band,bands-2):band;
   ImGui::Text("Cumulative %s  |  %s HW tris / %s patches / %s pts",bLabel,std::to_string(bandStats[shown][0]).c_str(),std::to_string(bandStats[shown][1]).c_str(),std::to_string(bandStats[shown][2]).c_str());
  } else ImGui::Text("%s HW tris  |  %s patches  |  %s points",std::to_string(allLinked).c_str(),std::to_string(allPatches).c_str(),std::to_string(allSamples).c_str());
  }
  if(ImGui::Button("Back to captured frame [Tab / Esc]")){inspectAll=false;inspect=false;}
 }
 else selectionPanel();
  theme::section("NAVIGATION");
  ImGui::TextWrapped("Left drag: rotate. Right/middle drag: pan. Wheel: zoom. WASD/arrows: walk; Q/E or PgUp/PgDn: up/down; Alt: faster. F: fit. Tab/Esc: back.");if(ImGui::Button("Fit [F]"))fitGroup();ImGui::SameLine();if(ImGui::Button("Reset capture view"))resetCaptureView();ImGui::SameLine();ImGui::Text("%.2fx",groupZoom);
  theme::section("DISPLAY");
  bool byDraw=p.mode==EventMode;
  ImGui::BeginDisabled(drawOnly);if(ImGui::Checkbox("Event colour (Draw / Dispatch EID)",&byDraw))p.mode=byDraw?EventMode:AssetMode;ImGui::EndDisabled();
  if(byDraw){ImGui::TextWrapped("Colour = event EID. Grey = unknown event.");showGroupHover(over,canvas);}
  ImGui::TextDisabled(drawOnly?"Draw-space orbit":"Capture projection (fixed)");ImGui::SameLine();ImGui::Checkbox("XYZ axes",&showAxes);ImGui::SameLine();if(!drawOnly)ImGui::Checkbox("Ground",&showGround);
  ImGui::BeginDisabled(!(inspectAll?has3D:(groupLinked||groupPatches)));ImGui::AlignTextToFramePadding();ImGui::TextColored(theme::muted,"CONTACT SHADING");ImGui::SameLine(0,8.f);ImGui::SetNextItemWidth(-1);
  ImGui::SliderFloat("##contact",&contactAmount,0.f,1.f,"",ImGuiSliderFlags_AlwaysClamp);theme::sliderValuef("%.2f",contactAmount);ImGui::EndDisabled();
  ImGui::AlignTextToFramePadding();ImGui::TextColored(theme::muted,"DEPTH FADE");ImGui::SameLine(0,22.f);ImGui::SetNextItemWidth(-1);
  ImGui::SliderFloat("##fade",&depthCue,0.f,1.f,"",ImGuiSliderFlags_AlwaysClamp);theme::sliderValuef("%.2f",depthCue);
  if(showAxes)ImGui::TextDisabled(drawOnly?"Axes: draw space":worldBasis?"Axes: UE world space":"Axes: capture camera space");
  ImGui::Checkbox("Triangle edges",&groupEdges);ImGui::SliderFloat("Edge px",&edgePx,.4f,3.f,"");theme::sliderValuef("%.1f",edgePx);ImGui::Checkbox("Unmatched depth samples",&showPoints);
  if(threeD)drawAxes(available,h);
  ImGui::End();return;
 }
 if(over&&io.MouseWheel){const float old=p.zoom;p.zoom=std::clamp(old*powf(1.35f,io.MouseWheel),1.f,192.f);p.cx+=u*(1/old-1/p.zoom);p.cy+=v*(1/old-1/p.zoom);}
 if(over&&ImGui::IsMouseDown(1)){p.cx-=io.MouseDelta.x/(vp.Width*p.zoom);p.cy-=io.MouseDelta.y/(vp.Height*p.zoom);}
 p.cx=std::clamp(p.cx,.5f/p.zoom,1-.5f/p.zoom);p.cy=std::clamp(p.cy,.5f/p.zoom,1-.5f/p.zoom);
 int x=(int)floorf((p.cx+u/p.zoom)*W),y=(int)floorf((p.cy+v/p.zoom)*H);const Pixel* pick=(over&&x>=0&&y>=0&&x<(int)W&&y<(int)H)?&pix[y*W+x]:nullptr;
 bool noOwner=pick&&unknownMain(size_t(y)*W+x);
 const auto mainHit=pick&&!mainHits.empty()?mainHits[size_t(y)*W+x]:rdc::main_draw::Hit{};
 if(mainHit.tri&&ImGui::IsMouseClicked(0))scene::pick(GenericBase+mainHit.eid,false,io.KeyCtrl);
 else if(!noOwner&&pick&&(pick->key>>7)&&ImGui::IsMouseClicked(0)){scene::pick(p.mode==AssetMode?pick->asset:pick->inst,p.mode==AssetMode,io.KeyCtrl);}
 ImGui::SetNextWindowPos({w-side,0});ImGui::SetNextWindowSize({side,h});ImGui::Begin("Geometry",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoSavedSettings);
  ImGui::TextColored(theme::accent,"GEOMETRY");ImGui::SameLine();ImGui::TextDisabled("FRAME %u",frame);
 ImGui::TextWrapped("%s",captureLabel.c_str());if(ImGui::Button("Open RDC..."))scene_open_rdc();if(hasGeo)showGeometryResolution();else ImGui::TextDisabled("%s",drawOnly?"RGB + ordinary draw geometry":"RGB preview only");
 if(!hasGeo){for(auto& n:notes)if(n.find("RenderDoc replay failed")!=std::string::npos){ImGui::TextColored(theme::danger,"REPLAY FAILED");ImGui::TextWrapped("%s",n.c_str());break;}}
 theme::section("CAPTURE");
 if(hasGeo)selectionPanel();
 if(has3D&&ImGui::Button(drawOnly?"Inspect ordinary draw geometry [Tab]":"Inspect whole frame in 3D")){inspectAll=true;inspect=false;fitGroup();}
 ImGui::BeginDisabled(!hasGeo||p.mode==EventMode);ImGui::Checkbox("Original RGB overlay",&enableRGB);
 ImGui::AlignTextToFramePadding();ImGui::TextColored(theme::muted,"RGB MIX");ImGui::SameLine(0,8.f);ImGui::SetNextItemWidth(-1);
 if(ImGui::SliderInt("##rgbmix",&rgbPercent,0,100,""))enableRGB=true;theme::sliderValuef("%.0f%%",rgbPercent);
 ImGui::EndDisabled();const char* refs[]={primaryLabel.c_str(),"Replayed backbuffer"};ImGui::SetNextItemWidth(155);ImGui::BeginDisabled(!hasSecond);ImGui::Combo("Source",&rgbSource,refs,hasSecond?2:1);ImGui::EndDisabled();
 auto& ref=rgbLayers[rgbSource];ImGui::TextDisabled("%u x %u  |  hold R: pure RGB",ref.w,ref.h);
 theme::section("RENDER");
 const char* opts[]={"Instance colour","Triangle colour","Cluster colour","HW mesh wireframe","Mesh asset colour","Event colour (Draw / Dispatch EID)"};int a=(int)p.mode;
 for(int i:{4,0,5,1,2,3}){
  ImGui::BeginDisabled((!hasGeo && !(i==EventMode && genericMeshCount)) || (i==3&&meshes.empty()&&mainWires.empty()));
  if(ImGui::RadioButton(opts[i],&a,i)&&!hasGeo&&i==EventMode){inspectAll=true;fitGroup();}
  ImGui::EndDisabled();
 }
 p.mode=a;
 if(p.mode==EventMode && hasGeo){
  U dispatches=U(std::count_if(visibleEvents.begin(),visibleEvents.end(),[](U id){auto it=eventCatalog.find(id);return it!=eventCatalog.end()&&it->second.dispatch;}));
  ImGui::Text("Known: %u draws + %u dispatches | %.1f%%",U(visibleEvents.size())-dispatches,dispatches,100.*attributedPixels/std::max(uint64_t(1),geometryPixels));
  ImGui::TextWrapped("Grey: unknown event. Hover for type, EID and shader. R: original RGB.");
 }
 ImGui::BeginDisabled(!hasGeo);
 bool l=p.lines,g=p.gate;int k=(int)p.ink;ImGui::Checkbox("Visibility boundaries",&l);p.lines=l;ImGui::AlignTextToFramePadding();ImGui::TextColored(theme::muted,"INK");ImGui::SameLine(0,34.f);ImGui::SetNextItemWidth(-1);
 ImGui::SliderInt("##ink",&k,0,90,"");theme::sliderValuef("%.0f",k);p.ink=k;
 ImGui::BeginDisabled(meshes.empty()&&mainWires.empty());ImGui::Checkbox("Auto vector wire on zoom",&autoDetail);if(ImGui::IsItemHovered())ImGui::SetTooltip("Above 1.5x: rerasterize HW wire at display resolution. Unmatched visibility edges stay pixel-based.");ImGui::Checkbox("Overlay HW wire",&overlay);ImGui::Checkbox("Reject hidden HW lines",&g);p.gate=g;if(overlay||p.mode==3){ImGui::Checkbox("Keep wire above RGB",&keepWire);}
 ImGui::EndDisabled();ImGui::EndDisabled();
 peek=!quiet && !io.WantTextInput && ImGui::IsKeyDown(ImGuiKey_R);p.rgbMix=peek?1.f:(p.mode==EventMode&&hasGeo)?0.f:enableRGB?(float)rgbPercent/100.f:0.f;p.rgbWidth=ref.w;p.rgbHeight=ref.h;p.detail=p.mode!=EventMode&&autoDetail&&(!meshes.empty()||!mainWires.empty())&&p.zoom>1.5f&&p.rgbMix<.99999f&&!peek;p.pinWire=(keepWire||p.detail)&&!peek;
 if(hasGeo&&ImGui::CollapsingHeader(statLabel(u8"整帧统计###FrameCounts","Frame statistics###FrameCounts"))){
  statRow(statLabel(u8"原视角可见三角形","Visible triangles"),visibleKeys,statLabel(u8"面","tris"),statLabel(u8"整帧可见性缓冲中的不同面数，不随选区变化。","Distinct triangle IDs in the entire captured visibility buffer; independent of the selection."));
  ImGui::TextDisabled("%s",statLabel(u8"硬件导出记录","Hardware export"));
  statRow(statLabel(u8"索引三元组","Index triplets"),tris,statLabel(u8"组","sets"),statLabel(u8"每三个导出索引算一组，未按可见性过滤、去重或移除退化面。","Raw groups of three exported indices, before visibility filtering, deduplication or degenerate rejection."));
  statRow(statLabel(u8"硬件批次","HW batches"),meshes.size(),statLabel(u8"批","batches"),nullptr);
  ImGui::Text("Ordinary main-camera draws: %u",U(mainEvents.size()));
  if(isNanite){ImGui::Text("GPUScene instances: %u",(U)assetOf.size());ImGui::Text("Nanite mesh resources: %u",(U)copiesOf.size());}
  else{ImGui::Text("D3D12 depth surface: %u x %u",W,H);}
 }
 theme::section("VIEW");
 ImGui::TextWrapped("%s",packageSummary.c_str());
 if(!notes.empty()&&ImGui::CollapsingHeader("Import notes###ImportNotes")){
  for(auto& n:notes)ImGui::TextWrapped("%s",n.c_str());
 }
 ImGui::Text("Zoom %.1fx",p.zoom);
 if(ImGui::Button("Reset view")){p.zoom=1;p.cx=p.cy=.5f;}
 ImGui::TextWrapped(p.mode==AssetMode?"Wheel: zoom. Right drag: pan. Click: highlight all copies of a mesh.":"Wheel: zoom. Right drag: pan. Click: isolate one instance.");

 if(pick&&(mainHit.eid||noOwner||(pick->key>>7))){
  const auto label=eventLabel(eventPixels[size_t(y)*W+x]);ImGui::TextWrapped("%s",label.c_str());
  if(p.mode==EventMode&&over&&!quiet&&!ImGui::IsMouseDragging(1))ImGui::SetTooltip("%s",label.c_str());
 }
 if(mainHit.tri){ImGui::Text("Pixel %d, %d | Ordinary draw %u",x,y,mainHit.eid);ImGui::Text("Post-VS triangle %u (export order)",mainHit.tri-1);}
 else if(noOwner)ImGui::TextDisabled(mainHit.eid?"Depth writer known / no matched triangle":"Nearer scene depth / unknown event");
 else if(pick&&(pick->key>>7)){ImGui::Text("Pixel %d, %d",x,y);
 ImGui::Text("Runtime mesh  %u",pick->asset);ImGui::Text("Visible copies  %u",copiesOf.at(pick->asset));ImGui::Text("Primitive  %u",assetOf.at(pick->inst).primitive);ImGui::Text("Instance  %u",pick->inst);ImGui::Text("Cluster   %u",(pick->key>>7)-1);ImGui::Text("Triangle ID in cluster  %u",pick->key&127);}else ImGui::TextDisabled("Point at the scene to inspect.");
 U named=(picked.size()&&picked.contains(lastPicked))?(assetOf.contains(lastPicked)?assetOf.at(lastPicked).resource:Unknown):((!mainHit.eid&&!noOwner&&pick&&(pick->key>>7))?pick->asset:Unknown);if(named!=Unknown){auto it=names.find(named);ImGui::TextWrapped("UE object: %s",it==names.end()?"Unresolved (runtime ID only)":it->second.c_str());}ImGui::TextDisabled("Paths use a capture map or explicit marker, checked against the package index.");ImGui::End();
}
void draw(ID3D12GraphicsCommandList* cmd,D3D12_CPU_DESCRIPTOR_HANDLE target,U rw,U rh){
 if(vp.Width<1||vp.Height<1)return; D3D12_RECT r{(LONG)vp.TopLeftX,(LONG)vp.TopLeftY,(LONG)ceilf(vp.TopLeftX+vp.Width),(LONG)ceilf(vp.TopLeftY+vp.Height)};
 cmd->RSSetViewports(1,&vp);cmd->RSSetScissorRects(1,&r);cmd->SetGraphicsRootSignature(root.Get());cmd->SetGraphicsRootShaderResourceView(4,coverageBuf->GetGPUVirtualAddress());cmd->SetGraphicsRootShaderResourceView(3,selectBuf->GetGPUVirtualAddress());if(inspect||inspectAll){cmd->SetGraphicsRootShaderResourceView(1,pixelbuf->GetGPUVirtualAddress());drawGroup(cmd,target,rw,rh);return;}p.pad=0;cmd->SetGraphicsRoot32BitConstants(0,sizeof(p)/4,&p,0);cmd->SetGraphicsRootShaderResourceView(1,pixelbuf->GetGPUVirtualAddress());cmd->SetGraphicsRootShaderResourceView(2,rgbLayers[rgbSource].gpu->GetGPUVirtualAddress());cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
 cmd->SetPipelineState(flat.Get());cmd->DrawInstanced(3,1,0,0);
 if((overlay||p.mode==3||p.detail)&&(p.rgbMix<1.f||p.pinWire)){cmd->SetPipelineState(wire.Get());for(auto& m:meshes){cmd->IASetVertexBuffers(0,1,&m.vv);cmd->IASetIndexBuffer(&m.iv);cmd->DrawIndexedInstanced(m.n,1,0,0,0);}
 for(auto& m:mainWires){p.pad=m.eid;cmd->SetGraphicsRoot32BitConstants(0,sizeof(p)/4,&p,0);cmd->IASetVertexBuffers(0,1,&m.view);cmd->DrawInstanced(m.n,1,0,0);}p.pad=0;}
}
void snap(ID3D12Resource* image,ID3D12GraphicsCommandList* cmd){
 auto desc=image->GetDesc();UINT64 bytes;g_pd3dDevice->GetCopyableFootprints(&desc,0,1,0,&fp,nullptr,nullptr,&bytes);readback=buffer(bytes,D3D12_HEAP_TYPE_READBACK);
 D3D12_TEXTURE_COPY_LOCATION src{};src.pResource=image;src.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;D3D12_TEXTURE_COPY_LOCATION dst{};dst.pResource=readback.Get();dst.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;dst.PlacedFootprint=fp;cmd->CopyTextureRegion(&dst,0,0,0,&src,nullptr);
}
void save(){if(!readback)return;U w=fp.Footprint.Width,h=fp.Footprint.Height;unsigned char* data=nullptr;chk(readback->Map(0,nullptr,(void**)&data));std::vector<unsigned char> out(18+4*w*h);out[2]=2;out[12]=w;out[13]=w>>8;out[14]=h;out[15]=h>>8;out[16]=32;out[17]=0x28;
 for(U y=0;y<h;y++)for(U x=0;x<w;x++){auto* in=data+fp.Offset+fp.Footprint.RowPitch*y+4*x;auto* dst=&out[18+4*(y*w+x)];dst[0]=in[2];dst[1]=in[1];dst[2]=in[0];dst[3]=255;}
 readback->Unmap(0,nullptr);auto name=requestedMesh?std::string("hw-preview"):p.mode!=AssetMode?std::string("preview"):p.solo?"asset-"+std::to_string(p.sel):std::string("asset-preview");if(!p.lines)name+="-flat";name+=(rgbSource?"-replay":"-capture")+std::to_string(rgbPercent);if(keepWire)name+="-pinned";if(p.zoom!=1.f)name+="-zoom";auto outFile=inspect||inspectAll?session/"group.tga":dir/(name+".tga");
 if(p.mode==EventMode){outFile=session/(legacyDrawSnapshot?"draw-colour.tga":"event-colour.tga");if(quiet){
  std::ofstream stats(session/(legacyDrawSnapshot?"draw-colour.txt":"event-colour.txt"));size_t dispatches=std::count_if(visibleEvents.begin(),visibleEvents.end(),[](U id){auto it=eventCatalog.find(id);return it!=eventCatalog.end()&&it->second.dispatch;});
  if(probeX>=0&&probeY>=0&&U(probeX)<W&&U(probeY)<H){pollGroupHover();auto eid=(inspect||inspectAll)?hoverValue:eventPixels[size_t(probeY)*W+probeX];stats<<"probe "<<probeX<<" "<<probeY<<" "<<eventLabel(eid==Unknown?0:eid)<<"\n";}
  stats<<"known_dispatches "<<dispatches<<"\nknown_draws "<<visibleEvents.size()-dispatches<<"\nattributed_pixels "<<attributedPixels
   <<"\ngeometry_pixels "<<geometryPixels<<"\nordinary_draw_eid "<<activeDraw<<"\n";}}
 std::ofstream f(outFile,std::ios::binary);if(quiet){std::ofstream stat(session/"selection.txt");stat<<picked.size()<<" "<<groupMeshCount<<" "<<groupVisible<<" "<<groupLinked<<" "<<groupCovered<<" "<<groupSamples<<" "<<groupPatches;}f.write((char*)out.data(),out.size());}
}

