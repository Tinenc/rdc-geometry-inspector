// Attribute the *winning visibility sample*, not a marker, a mesh, or every pixel in a bin.
#include "event_provenance.hpp"
static void traceVisibilityEvents(Export& e,IReplayController* c,
    const std::map<uint32_t,const ActionDescription*>& actions,const TextureDescription& texture,
    CaptureView view,uint32_t emit,const Descriptor& table,const CaptureLayout& layout){
    using namespace rdc::event;
    const auto ref=os::read_file(os::join(e.out,"t12.bin"));const size_t n=size_t(view.w)*view.h;
    const auto cl=u32File(os::join(e.out,"t"+std::to_string(layout.clusterSlot)+".bin"));
    const uint32_t words=layout.clusterWords;const size_t rows=cl.size()/words;
    require(table.resource!=ResourceId()&&ref.size()==n*8&&rows&&view.inside(texture.width,texture.height),"Invalid event reference");
    std::vector<Pixel> reference(n);memcpy(reference.data(),ref.data(),ref.size());
    // RenderDoc can re-run cluster culling for each SetFrameEvent. Raw slot indices
    // are NOT stable. Compare complete cluster records (8/12 bytes), local triangle
    // and exact device-depth bits, reading only occupied ranges of the live table.
    auto snapshot=[&](){
        auto raw=c->GetTextureData(texture.resourceId,Subresource());
        require(raw.size()==uint64_t(texture.width)*texture.height*8,"Short event visibility surface");
        constexpr size_t page=16384;
        std::vector<uint8_t> needed((rows+page-1)/page);
        std::vector<uint32_t> slot(n,UINT32_MAX);std::vector<Match> m(n,Match::no);
        for(uint32_t y=0;y<view.h;++y)for(uint32_t x=0;x<view.w;++x){
            size_t i=size_t(y)*view.w+x;Pixel p;
            memcpy(&p,raw.data()+8*(size_t(view.y+y)*texture.width+view.x+x),8);
            if(!sameLocalDepth(p,reference[i]))continue;
            size_t k=(p.key>>7)-1;m[i]=Match::uncertain;
            if(k<rows){slot[i]=uint32_t(k);needed[k/page]=1;}
        }
        std::vector<const uint32_t*> pages(needed.size());std::vector<bytebuf> storage;storage.reserve(needed.size()); // pages reference these allocations
        for(size_t pg=0;pg<needed.size();){
            if(!needed[pg]){++pg;continue;}
            size_t first=pg;while(pg<needed.size()&&needed[pg])++pg;
            size_t a=first*page,b=std::min(rows,pg*page);uint64_t len=(b-a)*words*4;
            storage.push_back(c->GetBufferData(table.resource,table.byteOffset+a*words*4,len));auto& data=storage.back();
            require(data.size()==len,"Short event cluster table");
            for(size_t j=first;j<pg;++j)pages[j]=reinterpret_cast<const uint32_t*>(data.data())+(j-first)*page*words;
        }
        for(size_t i=0;i<n;++i)if(slot[i]!=UINT32_MAX){size_t k=slot[i],orig=(reference[i].key>>7)-1;
            if(orig<rows)m[i]=sameCluster(pages[k/page]+(k%page)*words,&cl[orig*words],words)?Match::yes:Match::no;
        }
        return m;
    };
    enum {Draw=1,Dispatch=2,Mesh=3,Invalidate=4};std::map<uint32_t,int> ops;
    for(auto u:c->GetUsage(texture.resourceId)){
        uint32_t id=u.eventId;if(!id||id>=emit)continue;
        auto it=actions.find(id);const auto* a=it==actions.end()?nullptr:it->second;
        const bool rw=u.usage>=ResourceUsage::VS_RWResource&&u.usage<=ResourceUsage::All_RWResource;
        if(rw&&a&&a->children.empty()){
            if(a->flags&(ActionFlags::MeshDispatch|ActionFlags::Dispatch)){
                if(a->dispatchDimension[0]&&a->dispatchDimension[1]&&a->dispatchDimension[2])
                  ops[id]=(a->flags&ActionFlags::MeshDispatch)?Mesh:Dispatch;
            }else if(a->flags&ActionFlags::Drawcall){if(a->numIndices&&a->numInstances)ops[id]=Draw;}
            else ops[id]=Invalidate;
        }else if(u.usage==ResourceUsage::Clear||u.usage==ResourceUsage::Discard||u.usage==ResourceUsage::CopyDst||
                 u.usage==ResourceUsage::ResolveDst||u.usage==ResourceUsage::ColorTarget||u.usage==ResourceUsage::CPUWrite)ops[id]=Invalidate;
    }
    std::vector<uint32_t> owners(n);
    size_t tested=0;
    // Prefer the latest writers under a bounded readback budget. Each event
    // is independently bracketed; unknown earlier coverage is never guessed.
    const uint64_t pairBytes=uint64_t(texture.width)*texture.height*16;
    size_t budget=size_t(std::min<uint64_t>(512,(24ull<<30)/pairBytes)),skip=0;
    for(auto [id,k]:ops)if(k!=Invalidate)++skip;
    skip=skip>budget?skip-budget:0;const bool limited=skip!=0;
    e.line("Visibility event candidates: "+std::to_string(ops.size()));
    for(auto [id,kind]:ops){
        if(kind==Invalidate){std::fill(owners.begin(),owners.end(),0);continue;}
        if(skip){--skip;continue;}
        c->SetFrameEvent(id-1,false);auto before=snapshot();
        c->SetFrameEvent(id,false);auto after=snapshot();++tested;
        bool wrote=false;
        for(size_t i=0;i<n;++i){owners[i]=witness(owners[i],before[i],after[i],id);wrote|=owners[i]==id;}
        if(wrote)e.remember(c,id,kind==Dispatch,kind==Mesh);
        if(tested%32==0)e.line("Checked visibility writers: "+std::to_string(tested));
    }
    c->SetFrameEvent(emit,false);const auto final=snapshot();size_t known=0;
    for(size_t i=0;i<n;++i){if(final[i]!=Match::yes)owners[i]=0;known+=owners[i]!=0;}
    os::write_file(os::join(e.out,"visibility_events.bin"),owners.data(),owners.size()*4);
    jset(e.meta.root,"visibilityEventPixels",Json::num(double(known)));
    jset(e.meta.root,"visibilityEventsTested",Json::num(double(tested)));
    jset(e.meta.root,"visibilityEventLimitHit",Json::boolean_(limited));
    e.line("Witnessed visibility event pixels: "+std::to_string(known));e.record();
}
