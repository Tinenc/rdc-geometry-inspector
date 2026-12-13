// Runs only for a validated Nanite main view. Generic draw inspection stays in NDC.
#include "main_draw.hpp"
namespace md = rdc::main_draw;
static void exportMainDraws(Export& e,IReplayController* c,
    const std::map<uint32_t,const ActionDescription*>& actions,
    const std::map<ResourceId,const TextureDescription*>& textures,CaptureView view,uint32_t emit) {
    const auto ref=c->GetPipelineState().GetDepthTarget();auto it=textures.find(ref.resource);
    if(it==textures.end()||ref.firstSlice||ref.firstMip||!c->GetD3D12PipelineState())return;
    const auto& t=*it->second;auto fmt=fmt_name(t);
    unsigned stride=fmt=="D32S8TYPELESS"||fmt=="D32S8"?8:
        fmt=="D32FLOAT"||fmt=="R32TYPELESS"||fmt=="R32FLOAT"?4:0;
    if(!stride||t.msSamp>1||t.arraysize!=1||!view.inside(t.width,t.height)){
        e.line("Ordinary main depth: unsupported surface "+fmt);return;}
    size_t size=size_t(view.w)*view.h;
    auto snapshot=[&](){
        auto raw=c->GetTextureData(ref.resource,Subresource());
        require(raw.size()==uint64_t(t.width)*t.height*stride,"Unexpected main depth data size");
        std::vector<float> z(size);
        for(uint32_t y=0;y<view.h;++y)for(uint32_t x=0;x<view.w;++x)
            memcpy(&z[size_t(y)*view.w+x],raw.data()+((uint64_t(view.y+y)*t.width)+view.x+x)*stride,4);
        return z;
    };
    // Follow this depth allocation only within the lifetime of its contents. A later
    // opaque/base pass can add main-camera depth even if it skipped the prepass.
    uint32_t begin=0,stop=UINT32_MAX,end=emit,last=emit;
    for(auto u:c->GetUsage(ref.resource)){
        bool reset=u.usage==ResourceUsage::Clear||u.usage==ResourceUsage::Discard||
          u.usage==ResourceUsage::CopyDst||u.usage==ResourceUsage::ResolveDst||u.usage==ResourceUsage::CPUWrite;
        if(reset&&u.eventId<emit)begin=std::max(begin,u.eventId);
        if(reset&&u.eventId>emit)stop=std::min(stop,u.eventId);
    }
    for(auto [id,a]:actions)if(id>emit&&id<stop&&a->depthOut==ref.resource&&(a->flags&ActionFlags::Drawcall))last=id;
    auto final=snapshot();
    if(last!=emit){
        c->SetFrameEvent(last,false);auto later=snapshot();bool added=false,lost=false;
        for(size_t i=0;i<size;++i){added|=md::foreground(later[i],final[i]);lost|=md::foreground(final[i],later[i]);}
        if(added&&!lost){end=last;final.swap(later);}
    }
    jset(e.meta.root,"mainDepthEvent",Json::num(end));auto vis=os::read_file(os::join(e.out,"t12.bin"));
    auto cam=os::read_file(os::join(e.out,"camera.bin"));float proj[6];
    require(cam.size()==sizeof(proj)&&vis.size()==size*8,"Missing synchronized depth or projection");
    memcpy(proj,cam.data(),sizeof(proj));std::vector<md::Hit> hits(size);
    std::vector<uint32_t> front;
    for(uint32_t i=0;i<size;++i){float native;memcpy(&native,vis.data()+i*8+4,4);
        hits[i].depth=final[i];if(md::foreground(final[i],native))front.push_back(i);}
    auto list=Json::arr();size_t bytes=0,matched=0;uint32_t candidates=0,parts=0,limited=0;
    uint64_t rasterBudget=350000000;
    for(auto& [eid,a]:actions){
        if(front.empty()||eid>end)break;
        if(eid==emit||eid<=begin)continue;
        if(a->depthOut!=ref.resource||!(a->flags&ActionFlags::Drawcall)||(a->flags&ActionFlags::MeshDispatch)||
           !a->numInstances||!a->numIndices)continue;
        c->SetFrameEvent(eid,false);
        const auto& ps=c->GetPipelineState();auto vp=ps.GetViewport(0);
        const auto& om=c->GetD3D12PipelineState()->outputMerger;
        if(ps.GetDepthTarget().resource!=ref.resource||om.depthReadOnly||!om.depthStencilState.depthWrites||
           !om.depthStencilState.depthEnable||vp.x!=view.x||vp.y!=view.y||vp.width!=view.w||vp.height!=view.h||
           vp.minDepth!=0||vp.maxDepth!=1)continue;
        if(++candidates>128){++limited;for(auto i:front)hits[i]={0,0,final[i]};matched=0;break;}
        // Bracket this draw, not the preceding candidate: clears/copies in between are not its pixels.
        c->SetFrameEvent(eid-1,false);auto before=snapshot();c->SetFrameEvent(eid,false);
        auto after=snapshot();std::vector<uint8_t> eligible(size);unsigned changed=0;
        for(auto i:front){
            // The DSV delta proves event ownership even on alpha-tested/subpixel
            // edges where CPU coverage cannot identify the individual triangle.
            if(before[i]!=final[i]||after[i]!=final[i]){
                if(hits[i].tri)--matched;
                hits[i]={0,0,final[i]};
            }
            if(after[i]==final[i]&&before[i]!=after[i]){eligible[i]=1;hits[i].eid=eid;++changed;}
        }
        if(!changed)continue;
        e.remember(c,eid);
        if(!e.wire)continue; // Visibility-only mode still knows the foreground writer.
        if(a->numIndices<3||a->numIndices%3||rid(ps.GetShader(ShaderStage::Hull))||rid(ps.GetShader(ShaderStage::Geometry)))continue;
        if(a->numInstances>64||uint64_t(a->numIndices)*a->numInstances>4500000||
           bytes+uint64_t(a->numIndices)*a->numInstances*sizeof(md::Point)>(192ull<<20)||!rasterBudget){++limited;continue;}
        auto* vs=ps.GetShaderReflection(ShaderStage::Vertex);
        if(!vs||std::none_of(vs->outputSignature.begin(),vs->outputSignature.end(),[](const SigParameter& s){
            return s.systemValue==ShaderBuiltin::Position&&s.compCount==4&&s.varType==VarType::Float;}))continue;
        std::vector<md::Point> triangles;std::vector<uint32_t> witness(size);
        std::vector<float> best(size,1.f);
        for(uint32_t instance=0;instance<a->numInstances;++instance){
            auto m=c->GetPostVSData(instance,0,MeshDataStage::VSOut);
            if(!m.unproject||m.topology!=Topology::TriangleList||m.numIndices!=a->numIndices||m.vertexByteStride<16)continue;
            auto step=m.indexByteStride;
            if(step!=0&&step!=2&&step!=4)continue;
            bytebuf ib;if(step)ib=c->GetBufferData(m.indexResourceId,m.indexByteOffset,uint64_t(m.numIndices)*step);
            if(ib.size()!=uint64_t(m.numIndices)*step)continue;
            std::vector<uint32_t> ix(m.numIndices);uint32_t nv=0;
            for(uint32_t j=0;j<m.numIndices;++j){uint32_t k=0;if(step)memcpy(&k,ib.data()+size_t(j)*step,step);else k=j;
                int64_t idx=int64_t(k)+m.baseVertex;if(idx<0||idx>=2000000){nv=0;break;}
                nv=std::max(nv,(ix[j]=uint32_t(idx))+1);}
            if(!nv||uint64_t(nv)*m.vertexByteStride>(128ull<<20))continue;
            auto vb=c->GetBufferData(m.vertexResourceId,m.vertexByteOffset,uint64_t(nv)*m.vertexByteStride);
            if(vb.size()<uint64_t(nv-1)*m.vertexByteStride+16)continue;
            for(uint32_t j=0;j<m.numIndices;j+=3){
                md::Clip clip[3];md::Point tri[3];bool good=true;
                for(int k=0;k<3;++k){memcpy(&clip[k],vb.data()+uint64_t(ix[j+k])*m.vertexByteStride,16);
                    good&=md::cameraVertex(clip[k],proj,tri[k]);}
                if(!good)continue;
                auto &a0=tri[0],&b=tri[1],&d=tri[2];
                double ux=b.x-a0.x,uy=b.y-a0.y,uz=b.z-a0.z,vx=d.x-a0.x,vy=d.y-a0.y,vz=d.z-a0.z;
                if(uy*vz==uz*vy&&uz*vx==ux*vz&&ux*vy==uy*vx)continue;
                triangles.insert(triangles.end(),tri,tri+3);const auto id=uint32_t(triangles.size()/3);
                if(rasterBudget)md::rasterWitness(clip,view.w,view.h,rasterBudget,[&](size_t i,float z){
                    if(!eligible[i])return;float delta=std::abs(z-final[i]);
                    if(delta<=std::max(2e-7f,final[i]*.00015f)&&delta<best[i]){best[i]=delta;witness[i]=id;}
                });
            }
        }
        unsigned n=0;for(auto i:front)if(witness[i])++n;
        if(!n)continue;
        os::write_file(os::join(e.out,"main_"+std::to_string(eid)+".tri"),triangles.data(),triangles.size()*sizeof(md::Point));
        for(auto i:front)if(witness[i]){if(!hits[i].tri)++matched;hits[i]={eid,witness[i],final[i]};}
        bytes+=triangles.size()*sizeof(md::Point);++parts;
        auto entry=Json::obj();jset(entry,"eid",Json::num(eid));jset(entry,"triangles",Json::num(double(triangles.size()/3)));
        jset(entry,"pixels",Json::num(n));jpush(list,std::move(entry));
    }
    if(!front.empty())os::write_file(os::join(e.out,"main_hits.bin"),hits.data(),hits.size()*sizeof(md::Hit));
    jset(e.meta.root,"mainCameraDraws",std::move(list));jset(e.meta.root,"mainDepthForeground",Json::num(double(front.size())));
    jset(e.meta.root,"mainDepthMatched",Json::num(double(matched)));jset(e.meta.root,"mainDrawLimitHit",Json::boolean_(limited||!rasterBudget));
    e.line("Ordinary main-camera draws "+std::to_string(parts)+" from "+std::to_string(candidates)+
       "; witnessed "+std::to_string(matched)+"/"+std::to_string(front.size())+" depth pixels");e.record();
}
