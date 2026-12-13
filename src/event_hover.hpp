// 3D picking reads the ID written by the *visible fragment*, not its display
// colour or a ray cast back into the old 2D view. One texel; no GPU wait on hover.
ComPtr<ID3D12Resource> hoverTarget,hoverRead;
ComPtr<ID3D12DescriptorHeap> hoverHeap;
UINT64 hoverFence=0;
int pendingX=-1,pendingY=-1,readyX=-1,readyY=-1;U hoverValue=0;
void resetHover(){
 hoverTarget.Reset();hoverRead.Reset();hoverHeap.Reset();hoverFence=0;
 pendingX=pendingY=readyX=readyY=-1;hoverValue=0;
}
void ensureHoverTarget(U w,U h){
 if(hoverTarget&&hoverTarget->GetDesc().Width==w&&hoverTarget->GetDesc().Height==h)return;
 // Swapchain resize is synchronized by the host.
 resetHover();D3D12_DESCRIPTOR_HEAP_DESC hd{};hd.Type=D3D12_DESCRIPTOR_HEAP_TYPE_RTV;hd.NumDescriptors=1;
 chk(g_pd3dDevice->CreateDescriptorHeap(&hd,IID_PPV_ARGS(&hoverHeap)));
 D3D12_RESOURCE_DESC d{};d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;d.Width=w;d.Height=h;
 d.MipLevels=d.DepthOrArraySize=d.SampleDesc.Count=1;d.Format=DXGI_FORMAT_R32_UINT;d.Flags=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
 D3D12_HEAP_PROPERTIES hp{};hp.Type=D3D12_HEAP_TYPE_DEFAULT;hp.VisibleNodeMask=hp.CreationNodeMask=1;
 D3D12_CLEAR_VALUE clear{};clear.Format=d.Format;
 chk(g_pd3dDevice->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_RENDER_TARGET,&clear,IID_PPV_ARGS(&hoverTarget)));
 g_pd3dDevice->CreateRenderTargetView(hoverTarget.Get(),nullptr,hoverHeap->GetCPUDescriptorHandleForHeapStart());
 hoverRead=buffer(256,D3D12_HEAP_TYPE_READBACK);
}
void pollGroupHover(){
 if(!hoverFence||g_fence->GetCompletedValue()<hoverFence)return;
 D3D12_RANGE range{0,4};void* data=nullptr;chk(hoverRead->Map(0,&range,&data));memcpy(&hoverValue,data,4);
 D3D12_RANGE none{0,0};hoverRead->Unmap(0,&none);readyX=pendingX;readyY=pendingY;hoverFence=0;
}
void showGroupHover(bool over,bool canvas){
 pollGroupHover();if(quiet||!over||!canvas)return;
 auto m=ImGui::GetIO().MousePos;
 if(readyX!=int(m.x)||readyY!=int(m.y))return;
 auto text=hoverValue?eventLabel(hoverValue==Unknown?0:hoverValue):std::string("No geometry");
 ImGui::TextWrapped("%s",text.c_str());if(!ImGui::IsMouseDragging(0)&&!ImGui::IsMouseDragging(1))ImGui::SetTooltip("%s",text.c_str());
}
void queueGroupHover(ID3D12GraphicsCommandList* cmd,U w,U h){
 if(hoverFence)return;
 auto m=ImGui::GetIO().MousePos;
 if(quiet){
  if(probeX<0||probeY<0||U(probeX)>=W||U(probeY)>=H)return;
  m={vp.TopLeftX+(probeX+.5f)*vp.Width/W,vp.TopLeftY+(probeY+.5f)*vp.Height/H};
 }
 if(!(m.x>=vp.TopLeftX&&m.y>=vp.TopLeftY&&m.x<vp.TopLeftX+vp.Width&&m.y<vp.TopLeftY+vp.Height&&m.x<w&&m.y<h&&m.x>=0&&m.y>=0))return;
 U x=U(m.x),y=U(m.y);
 D3D12_RESOURCE_BARRIER b{};b.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;b.Transition.pResource=hoverTarget.Get();
 b.Transition.StateBefore=D3D12_RESOURCE_STATE_RENDER_TARGET;b.Transition.StateAfter=D3D12_RESOURCE_STATE_COPY_SOURCE;
 cmd->ResourceBarrier(1,&b);D3D12_TEXTURE_COPY_LOCATION src{},dst{};src.pResource=hoverTarget.Get();
 src.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;dst.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;dst.pResource=hoverRead.Get();
 dst.PlacedFootprint.Footprint={DXGI_FORMAT_R32_UINT,1,1,1,256};D3D12_BOX box{x,y,0,x+1,y+1,1};
 cmd->CopyTextureRegion(&dst,0,0,0,&src,&box);std::swap(b.Transition.StateBefore,b.Transition.StateAfter);cmd->ResourceBarrier(1,&b);
 pendingX=x;pendingY=y;hoverFence=g_fenceLastSignaledValue+1;
}
