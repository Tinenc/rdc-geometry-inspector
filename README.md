# RDC Geometry Inspector

Windows 上的 RenderDoc 离线几何查看器。选择一份 `.rdc`,在原始 RGB 画面上叠加实例、网格或三角形着色;点选物体后按 **Tab**,可以用独立相机查看这一帧实际取得的三角形和深度点。查看器使用 C++20、Direct3D 12 和 Dear ImGui,通过 RenderDoc 的 **C++ Replay API** 离线回放,不需要启动游戏,也不需要 Python。

**支持范围:** 先尝试用内嵌预览或回放的 Present 画面提供 RGB；支持的普通三角列表绘制可按 Draw EID 查看 post-VS 网格。这条路径不推断世界坐标、实例或资产身份。已验证布局的 GoW E-Day 和 Phantom Blade Zero（PBZ）Nanite 捕获额外提供实例、运行时网格、簇、三角形着色、可见性重建片和逐像素拾取。运行时网格 ID 不是资产路径;只有同一捕获的标记或映射表与包目录能对上时才显示资产名。详见[使用指南](docs/USER_GUIDE.zh-CN.md)。

超分帧按主视图的实际渲染区域对齐 RGB，适用于总览着色、拾取、硬件线框、Tab 选区和整帧 3D 漫游；不会把纹理右侧和下方未使用的空间当作画面。

整帧 3D 默认显示全部距离。对已验证的 Nanite 主视图，查看器把在主相机深度写入中得到逐像素验证的普通 Draw 和 Nanite 几何放进同一深度缓冲；例如角色头发不再只显示后面的建筑。普通 Draw 可按 EID 点选，没有已知资产身份。独立的非 Nanite 抓帧仍按 Draw 查看，不推断主相机或世界空间。

## 按事件着色

选择 **Render → Event colour (Draw / Dispatch EID)**。颜色标识写入该像素最终可见几何的事件（Draw 或计算光栅 Dispatch），不是后续光照或后处理事件。鼠标悬停可读事件类型、EID 和着色器入口；灰色表示归属未知，不是同一个 Draw。总览、选区和整帧 3D 使用同一套事件颜色。详见[使用指南](docs/USER_GUIDE.zh-CN.md)。

## 如何判断另一份 RDC 是否适用

打开 RDC 后查看本次导入的 `manifest.json` 和 `replay.log`。前者的 `profile`、
`layoutEvidence` 与 `depthEvent` 记录了本帧实际匹配结果；后者记录候选 shader 指纹和不匹配的原因。
目前已验证的**样本**是 GoW 的 `t10 / 8 B` 和 PBZ 的 `t9 / 12 B`。寄存器号是当前着色器的绑定，不是 UE 版本号。相同布局也可能被编译为不同指纹；未知指纹不推断逐像素归属。UE4、UE5 非 Nanite 尚无本机样本验证。详见[如何确认新游戏的布局](docs/USER_GUIDE.zh-CN.md#如何确认新游戏的布局)。

## 架构

一个 EXE + 六个功能模块 DLL,模块间用稳定的 C ABI(`include/rdc_abi.h`,UTF-8 JSON 字符串)通信:

| 模块 | 职责 |
| --- | --- |
| `RdcInspector.exe` (`modules/app`) | 纯加载器：加载 `scene.dll` 并调用其 C ABI 入口 |
| `common.dll` | 文件系统、SHA-256、PNG 解码(WIC)、JSON、进程调用 |
| `replay.dll` | RenderDoc 1.47 C++ Replay API,回放并导出可见性/网格/相机/画面 |
| `importer.dll` | 逐像素索引解码、可见面重建片、缓存与会话文件 |
| `assets.dll` | IoStore 目录索引与运行时 ID → UE 对象路径核对 |
| `link.dll` | 硬件三角形与可见性像素的归属匹配 |
| `scene.dll` | 唯一的 D3D12/Dear ImGui 窗口(ImGui 选择面板 + 后台导入 + 查看器：选区、整帧、距离裁剪、走动) |

`scene.dll` 链接 `d3d12.dll`,会干扰 RenderDoc 的设备重建,因此由 EXE **按需延迟加载**(只在启动查看器时)。

## 从源码运行

环境:Windows x64、支持 D3D12 的显卡、Visual Studio 的「使用 C++ 的桌面开发」和 Windows SDK、CMake 3.20+、RenderDoc 1.47(提供 `renderdoc.dll` 的 replay API）。Dear ImGui 与 RenderDoc 1.47 replay API 头文件已随仓库提供,无需拉取子模块。

在仓库根目录的 PowerShell 中执行:

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release --parallel
.\build\app\Release\RdcInspector.exe
```

若自动探测不到 RenderDoc,配置时指定 `cmake -S . -B build -A x64 -Drenderdoc_dll=<path to renderdoc.dll>`。CMake 会从该 DLL 的导出名生成导入库。构建产物(`RdcInspector.exe`、六个 DLL、`scene-rgb.hlsl`)由 CMake 放到同一运行目录;不要单独复制 EXE。

1. 启动后只有一个 Dear ImGui 窗口：在窗口内指定 RDC;如果没有找到 RenderDoc,手动选择 `qrenderdoc.exe`(仅作安装路径提示;回放实际使用同目录的 `renderdoc.dll`)。
2. 保留勾选「导出三维网格和精细线框」,点击 **打开查看器**。导入在该窗口的后台线程进行,完成后窗口直接切换到三维查看器,不会再弹出新窗口。首次导入需要离线回放,后续可复用缓存。
3. 点击物体,**Ctrl + 单击**增减选区;**Tab** 进入或退出三维视图。左键旋转,右键或中键平移,滚轮缩放,**F** 重新居中。

无界面脚本化调用:`RdcInspector.exe --headless <capture.rdc>`(加 `--snapshot` 可导出一帧快照后退出)。

## 面数怎么读

| 位置 | 数据 | 含义 |
| --- | --- | --- |
| 原视角 · 选区 | 去重的可见面 | 原帧 Nanite 可见性缓冲中至少占一个像素的面。**已匹配网格 + 未匹配网格 = 可见三角形**。 |
| Tab 可用数据 → 硬件三角形条目 | 三角形条目 | 实际可绘制的硬件网格条目，可包含原视角不可见的面或跨批次的重复面，不是资产总面数。 |
| Tab 可用数据 → 可见面重建片 | 三角片 | 同一实例中深度接近、且在相机空间局部相邻（不跨深度或宽度断层）的像素反投影得到的近似表面，不是游戏原始三角形，允许分离。 |
| Tab 可用数据 → 深度采样 | 点 | 未匹配硬件网格且未形成重建片的剩余像素。 |

这些数字描述捕获数据，不会随旋转变化。选择"网格"会包含当前帧共享运行时网格的所有可见实例；选择"实例"只选点中的一个。一个人物不一定是一个实例。

## 测试和分发

测试默认**不构建**;需要时显式启用:

```powershell
cmake -S . -B build -A x64 -DBUILD_TESTING=ON
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
cmake --install build --config Release --prefix dist
```

`rdc_tests` 覆盖 JSON、SHA-256、资产路径规范化、可见面重建片、会话文件与模块错误路径;不需要游戏文件或真实捕获。最后一条命令生成可整体分发的 `dist/`;运行机器仍需 RenderDoc 1.47 与 D3D12 环境。

## 源码目录

| 路径 | 用途 |
| --- | --- |
| `modules/app`、`modules/*` | 单一入口与各功能模块 DLL |
| `include/`、`cpp/` | 模块 C ABI、JSON、Windows 工具 |
| `src/`、`shaders/` | D3D12 绘制、选区、三维交互、线框和 RGB 叠加 |
| `tests/`、`docs/` | C++ 合成测试与完整操作指南 |
| `third_party/` | Dear ImGui 1.91.9b、RenderDoc 1.47 replay API 头文件 |
| `cmake/` | 生成 RenderDoc 导入库的 `.def` |

运行缓存位于 `<RdcInspector.exe 所在目录>\cache`，按捕获摘要和模式隔离；缓存版本不同（包括没有版本）时完整重建，旧目录保留，不按缺项打补丁。请解压到有写权限的文件夹。源码仓库不包含游戏包、RDC、采集截图、运行缓存或预编译程序。
