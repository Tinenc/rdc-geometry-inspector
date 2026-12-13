#include "module.hpp"
#include <sstream>
using namespace rdc;
using U=uint32_t; namespace fs=std::filesystem;
template<class T> void get(std::ifstream& f,T* v,size_t n){if(!f.read((char*)v,n*sizeof(T)))throw std::runtime_error("truncated input");}
struct Sample{U key,inst;float z;}; struct Pos{float x,y,z,w;};struct Proj{double x,y,z;bool ok;};
struct Hit{U canonical=0,owner=~0u,count=0;bool conflict=false;};
static std::string link(const std::string &dir){
 fs::path d=fs::absolute(os::wide(dir));std::ifstream f(d/L"geometry.gmap",std::ios::binary);U h[7];get(f,h,7);const U w=h[2],ht=h[3];if(h[0]!=0x32504d47||uint64_t(w)*ht>32000000)throw std::runtime_error("bad geometry");
 f.seekg(h[4]*16LL,std::ios::cur);std::vector<Sample> px(size_t(w)*ht);get(f,px.data(),px.size());uint64_t touched=0,known=0,conflicts=0,all=0;
 for(auto& ent:fs::directory_iterator(d)){
  auto file=ent.path();if(file.extension()!=L".keys"||!file.filename().wstring().starts_with(L"hw_"))continue;
  auto mesh=file;mesh.replace_extension(L".bin");std::ifstream kf(file,std::ios::binary),mf(mesh,std::ios::binary);
  U nv,ni;float vp[4];get(mf,&nv,1);get(mf,&ni,1);get(mf,vp,4);
  if(!nv||!ni||ni%3||nv>4000000||ni>16000000||fs::file_size(file)!=ni/3*4ull)throw std::runtime_error("bad keys/mesh size");
  std::vector<Pos> vb(nv);std::vector<Proj> v(nv);std::vector<U> ix(ni),key(ni/3),owner(ni/3,~0u),refkey(ni/3);
  get(mf,vb.data(),nv);get(mf,ix.data(),ni);get(kf,key.data(),key.size());
  for(U i=0;i<nv;++i){auto a=vb[i];v[i]={(double(a.x)/a.w+1)*vp[2]*.5+vp[0],(1-double(a.y)/a.w)*vp[3]*.5+vp[1],double(a.z)/a.w,false};auto& q=v[i];q.ok=a.w>1e-5&&std::isfinite(q.x)&&std::isfinite(q.y)&&std::isfinite(q.z)&&std::abs(q.x)<1e7&&std::abs(q.y)<1e7;}
  std::unordered_map<U,Hit> votes;
  // Never join raw slot numbers between replays. Within THIS draw one slot is one cluster.
  // Match triangle-local number, interior coverage and interpolated depth against the reference.
  for(size_t ti=0;ti<key.size();++ti){
   auto i=ti*3;if(ix[i]>=nv||ix[i+1]>=nv||ix[i+2]>=nv)throw std::runtime_error("bad index");
   auto a=v[ix[i]],b=v[ix[i+1]],c=v[ix[i+2]];auto ky=key[ti];if(!(ky>>7)||!a.ok||!b.ok||!c.ok)continue;
   auto& vote=votes[ky>>7];if(vote.conflict)continue;
   double bx=b.x-a.x,by=b.y-a.y,cx=c.x-a.x,cy=c.y-a.y,D=bx*cy-by*cx;if(std::abs(D)<1e-9)continue;
   int x0=std::max(0,int(std::ceil(std::min({a.x,b.x,c.x})-.5))),x1=std::min(int(w)-1,int(std::floor(std::max({a.x,b.x,c.x})-.5)));
   int y0=std::max(0,int(std::ceil(std::min({a.y,b.y,c.y})-.5))),y1=std::min(int(ht)-1,int(std::floor(std::max({a.y,b.y,c.y})-.5)));
   if(x1<x0||y1<y0)continue;
   int area=(x1-x0+1)*(y1-y0+1);int step=std::max(1,int(std::sqrt(area/1024.0)));
   double zx=((b.z-a.z)*cy-(c.z-a.z)*by)/D,zy=((c.z-a.z)*bx-(b.z-a.z)*cx)/D;
   for(int y=y0;y<=y1&&!vote.conflict;y+=step)for(int x=x0;x<=x1;x+=step){
    auto s=px[size_t(y)*w+x];if(!(s.key>>7)||(s.key&127)!=(ky&127))continue;
    double dx=x+.5-a.x,dy=y+.5-a.y,wb=(dx*cy-dy*cx)/D,wc=(dy*bx-dx*by)/D;
    if(wb<.002||wc<.002||wb+wc>.998)continue;
    double z=a.z+dx*zx+dy*zy,tol=std::max(2e-12,3e-7*std::abs(z))+.004*(std::abs(zx)+std::abs(zy));
    if(std::abs(z-s.z)>tol)continue;
    if(vote.count&&(vote.canonical!=(s.key>>7)||vote.owner!=s.inst)){vote.conflict=true;break;}
    vote.canonical=s.key>>7;vote.owner=s.inst;++vote.count;
   }
  }
  for(size_t i=0;i<key.size();++i){auto k=votes.find(key[i]>>7);if(k==votes.end())continue;auto& hit=k->second;if(!hit.conflict&&hit.count>=2){owner[i]=hit.owner;refkey[i]=(hit.canonical<<7)|(key[i]&127);known++;}}
  for(auto& kv:votes){if(kv.second.count)touched++;if(kv.second.conflict)conflicts++;}
  all+=key.size();auto path=file;path.replace_extension(L".own");std::ofstream of(path,std::ios::binary);of.write((char*)owner.data(),owner.size()*4);if(!of)throw std::runtime_error("owner write");path.replace_extension(L".vkey");std::ofstream rf(path,std::ios::binary);rf.write((char*)refkey.data(),refkey.size()*4);if(!rf)throw std::runtime_error("reference write");
 }
 std::ostringstream o;o<<"{\"emittedTriplets\":"<<all<<",\"linkedTriplets\":"<<known<<",\"witnessedBatchClusters\":"<<touched<<",\"ambiguousBatchClusters\":"<<conflicts<<"}";return o.str();

}
static Json::Value handle(const Json &q) {
    auto j = Json::parse(link(q.root.string("dir")));
    jset(j.root, "ok", Json::boolean_(true));
    return j.root;
}
RDC_MODULE(rdc_link, handle)
