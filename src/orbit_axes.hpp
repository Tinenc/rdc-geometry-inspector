// Included in scene:: after V3 and the orbit controls. Draw-only widget:
// no ImGui hit target, no camera translation/zoom, no writes to the scene depth.
bool showAxes=true,worldBasis=false;
float contactAmount=0.f,depthCue=.72f;
std::array<V3,3> axesBase={V3{1,0,0},V3{0,1,0},V3{0,0,1}};
struct OrbitRotation{
 float cy,sy,cp,sp;
 V3 operator()(V3 v)const{float z=-sy*v.x+cy*v.z;return {cy*v.x+sy*v.z,cp*v.y-sp*z,sp*v.y+cp*z};}
 V3 inv(V3 v)const{float y=cp*v.y+sp*v.z,zz=-sp*v.y+cp*v.z;return {cy*v.x-sy*zz,y,sy*v.x+cy*zz};}
};
OrbitRotation rotation(){return {std::cos(yaw),std::sin(yaw),std::cos(pitch),std::sin(pitch)};}
void loadAxes(){
 std::ifstream f(dir/L"world-axes.bin",std::ios::binary|std::ios::ate);std::array<V3,3> a{};
 if(!f||f.tellg()!=sizeof(a))return;f.seekg(0);
 if(!f.read((char*)a.data(),sizeof(a)))return;
 for(int i=0;i<3;i++)for(int j=0;j<3;j++){
  float d=a[i].x*a[j].x+a[i].y*a[j].y+a[i].z*a[j].z;
  if(!std::isfinite(d)||std::abs(d-float(i==j))>.003f)return;
 }
 axesBase=a;worldBasis=true;
}
void drawAxes(float w,float h){
 if(!showAxes||w<134||h<138)return;
 auto dl=ImGui::GetForegroundDrawList();dl->PushClipRect({0,0},{w,h},true);
 const ImVec2 o{69.f,h-79.f};
 dl->AddCircleFilled(o,53,IM_COL32(13,20,30,227),56);
 dl->AddCircle(o,53,IM_COL32(130,152,178,106),56);
 const char* caption=worldBasis?"WORLD":"CAPTURE";
 auto labelSize=ImGui::CalcTextSize(caption);
 dl->AddText({o.x-labelSize.x/2,o.y+53},IM_COL32(194,207,221,255),caption);
 struct Arm{int i;bool pos;V3 v;};
 std::array<Arm,6> arms;auto rot=rotation();
 for(int i=0;i<3;i++){auto v=rot(axesBase[i]);arms[2*i]={i,false,{-v.x,-v.y,-v.z}};arms[2*i+1]={i,true,v};}
 std::stable_sort(arms.begin(),arms.end(),[](auto a,auto b){return a.v.z>b.v.z;}); // far first
 const int rgb[3][3]={{248,99,103},{113,216,137},{99,170,255}};
 std::array<ImVec2,3> tips;
 for(auto a:arms){
  auto c=rgb[a.i];float k=a.pos?1.f:.52f;auto col=IM_COL32(int(c[0]*k),int(c[1]*k),int(c[2]*k),255);
  float len=a.pos?37.f:27.f;ImVec2 t{o.x+len*a.v.x,o.y-len*a.v.y};
  if(a.pos){tips[a.i]=t;dl->AddLine(o,t,col,2.5f);}
  else{for(int i=1;i<6;i+=2)dl->AddLine({o.x+(t.x-o.x)*i/6,o.y+(t.y-o.y)*i/6},{o.x+(t.x-o.x)*(i+1)/6,o.y+(t.y-o.y)*(i+1)/6},col,1.2f);dl->AddCircle(t,2.5f,col,12);}
 }
 dl->AddCircleFilled(o,2.6f,IM_COL32(207,217,229,255),12);
 // Labels stay legible when an axis points almost straight into the camera.
 std::array<ImVec2,3> labels{};int n=0;
 for(auto arm=arms.rbegin();arm!=arms.rend();++arm){auto a=*arm;if(!a.pos)continue;
  auto c=rgb[a.i];auto col=IM_COL32(c[0],c[1],c[2],255);auto t=tips[a.i];ImVec2 loc=t;
  auto clear=[&](ImVec2 v){for(int j=0;j<n;j++){float dx=v.x-labels[j].x,dy=v.y-labels[j].y;if(dx*dx+dy*dy<19*19)return false;}return true;};
  if(!clear(loc)){for(int j=0;j<16;j++){float ang=j*.39269908f;ImVec2 q{t.x+20*std::cos(ang),t.y+20*std::sin(ang)};if(clear(q)&&std::hypot(q.x-o.x,q.y-o.y)<45){loc=q;break;}}}
  labels[n++]=loc;dl->AddLine(t,loc,col,1.2f);dl->AddCircleFilled(loc,8.8f,col,24);
  char name[2]={char('X'+a.i),0};auto sz=ImGui::CalcTextSize(name);
  dl->AddText({std::floor(loc.x-sz.x*.5f),std::floor(loc.y-sz.y*.5f)},IM_COL32(15,24,32,255),name);
 }
 dl->PopClipRect();
}
