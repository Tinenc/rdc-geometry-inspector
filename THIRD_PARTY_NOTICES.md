# 第三方组件

- **Dear ImGui 1.91.9b**：`third_party/imgui-1.91.9b/` 包含本项目所用的核心源码与 Win32、Direct3D 12 后端；`src/main.cpp` 的窗口和 D3D12 初始化基于该项目示例。保留原版权声明与 [MIT 许可证](third_party/imgui-1.91.9b/LICENSE.txt)。随附 `imstb_*.h` 文件各自保留原始声明。构建与安装时会将 ImGui 许可证复制到运行目录。
- **RenderDoc 1.47 replay API**：`third_party/renderdoc-1.47-api/` 包含其公开 replay API 头文件（MSVC 兼容性微调见文件内注释）；运行时需要本机安装的 `renderdoc.dll`，不随源码包分发。
- **外部运行依赖**：RenderDoc 不随此源码包分发；本仓库未包含游戏或引擎资产。
