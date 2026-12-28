# wwview

纯 C17 的 16 位 TIFF/DICOM 医学图像窗宽窗位（WW/WL）查看器。仓库、产品与可执行文件名统一为 `wwview`。

当前状态：**M4 完成**：RLE Lossless、CJK 字体、Nuklear 控制面板（含 ROI/标注列表）、多帧播放、异步解码、**图像 LRU 缓存**、**CMake 安装规则** 与 **三平台 CI / ASan+UBSan** 均已接入；剩余 GPU 二阶段与签名/公证。

## 命名约定

| 名称 | 取值 |
|---|---|
| 仓库 / 产品 / 可执行文件 | `wwview` |
| 核心库 | `wwcore` |
| 公共符号前缀 | `ww_`（枚举值 `WW_`） |
| 公共头文件 | `include/ww/<module>.h` |

完整规则见 **[命名规范](docs/命名规范.md)**。

## 文档

- **[解决方案设计 v0.4](docs/解决方案设计.md)**（纯 C、自研 DICOM 解析、CPU 先行、标注叠加/编辑、轻量高性能）
- **[功能设计：窗宽窗位 + ROI](docs/功能设计-窗宽窗位与ROI.md)**（参考 `~/Codes/Works/voilut` 的真实交互与算法）
- **[功能设计：标注交互](docs/功能设计-标注交互.md)**（选择、移动、顶点编辑、删除、单条隐藏、保存）
- **[命名规范](docs/命名规范.md)**（项目/文件/模块/标识符/术语/版本命名）

## 推荐技术栈（v0.4）

| 层次 | 选型 |
|---|---|
| 语言 | **C17（无 C++、无 DCMTK）** |
| 窗口/输入/线程/对话框 | SDL3 |
| UI | Nuklear（控制面板）+ SDL_RenderDebugText（画布浮层） |
| TIFF | libtiff |
| DICOM | **自研纯 C 只读解析器**（Part 10、Implicit/Explicit LE/BE、未压缩、RLE；不含 Deflated/JPEG/J2K/JPEG-LS） |
| 标注 | cJSON + labelme JSON；单条选择/移动/顶点编辑/删除/隐藏/保存 |
| 调窗/ROI | 左键拉框实时 p1/p99 定窗、Shift+左键手动、右键平移、直方图/探针；`E` 切换标注编辑；ROI 记录可导出/导入/复现，切换图像保留 ROI 框 |
| 渲染（MVP） | CPU 65536-LUT + SDL_Renderer |
| 渲染（二阶段） | SDL3 GPU（Metal/D3D12/Vulkan） |
| 构建 | CMake + vcpkg manifest（macOS 开发可用 Homebrew） |

## 构建与运行

依赖：SDL3、libtiff。macOS Homebrew：

```bash
brew install sdl3 libtiff
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build
ctest --test-dir build --output-on-failure
./build/wwview                       # 空状态启动，之后自行选图/选目录
./build/wwview ~/datas               # 打开目录（递归收集图像）
./build/wwview ~/data/SRb1/20250630_144048.dcm
./build/wwview ~/data/1-views-2/0015-1.tif
```

无参数启动时不会加载任何图像：

- `Ctrl+O` 或面板 **Open image...**：原生文件对话框，默认定位到 `~/datas`（存在时）；
- `Ctrl+Shift+O` 或面板 **Open folder...**：原生目录对话框，递归收集目录下所有 DICOM/TIFF；
- 直接把文件或目录拖进窗口也可以打开；
- 打开单张图像后会收集同目录图像，`[` / `]` 或 Prev/Next 切换；
- Windows 路径统一按 UTF-8 处理，支持中文目录和文件名。

构建选项：

| 选项 | 默认 | 说明 |
|---|---|---|
| `WW_BUILD_TESTS` | `ON` | 构建并注册单元测试 |
| `WW_ENABLE_SANITIZERS` | `OFF` | Clang/GCC 下启用 ASan + UBSan |

```bash
# 安装
cmake --install build --prefix /usr/local

# 本地检查内存/未定义行为
cmake -S . -B build-san -G Ninja -DCMAKE_BUILD_TYPE=Debug -DWW_ENABLE_SANITIZERS=ON
cmake --build build-san && ctest --test-dir build-san --output-on-failure
```

CI：`.github/workflows/ci.yml` 在 Ubuntu / macOS / Windows 上通过 vcpkg 构建并运行测试，另有 Ubuntu ASan+UBSan 任务。

功能已支持：

- **无图像启动 + 原生文件/目录浏览 + 拖放打开**，默认浏览 `~/datas`；
- DICOM Part 10，Implicit/Explicit VR LE/BE，未压缩 8/16 位；
- **DICOM 文件窗与 VOI**：保留多值 WindowCenter/Width（最多 16 组），按 `W` 或面板按钮在文件窗间切换；`VOILUTFunction=SIGMOID` 时自动启用 SIGMOID 映射；
- TIFF 8/16 位、大小端、条带读取（libtiff 处理压缩/字节序）；
- 1%–99% 自动窗、6 个预设、存储域/模态值换算；
- 65536 项 LUT + 屏幕像素 CPU 渲染；
- **左键拉框 ROI 实时 p1/p99 定窗**，拖动中虚线框、松开后实线框；
- **Shift+左键手动调窗**，`Shift+A` 按当前 ROI 重算；
- **256 桶直方图浮层**，高亮当前窗区间、p1/p99 线；直方图主体拖动移动窗位，拖动窗区左右边界线调整窗宽；面板仅标题栏可拖动，双击标题栏复位；
- **ROI 记录**：`Enter` 记录当前 ROI 的原图坐标、尺寸、存储域/模态域窗值；
- **JSON 导出/导入**：`Ctrl+E` 导出到当前目录 `roi_records.json`，`Ctrl+I` 导入；
- **点击记录复现**：`Ctrl+1..9` 复现第 1–9 条记录，跨图像自动切换；
- **跨图像保留 ROI**：`[` / `]` 上一张/下一张，ROI 框保留，`Shift+A` 在新图重算；
- **labelme 标注叠加**：自动加载 `foo.tif.json` / `foo.json`；
- **标注编辑**：`E` 进入编辑模式，左键选择、拖动整体、拖动顶点；`F2` 编辑标签；`Delete` 删除；`X` 单条隐藏；
- **撤销/重做**：`Ctrl+Z` / `Ctrl+Shift+Z`；
- **保存**：`Ctrl+S` 原子写回 labelme JSON，保留未知字段；`Ctrl+Shift+S` 另存为；`Ctrl+D` 放弃修改；有未保存修改时切换图像/退出弹出保存/放弃/取消提示；
- **RLE Lossless DICOM 解码**：PackBits 解压、16 位字节平面重组、符号/位深规范化；支持单帧与多帧 BOT 分帧；
- **多帧播放**：未压缩/RLE 多帧 DICOM，`[`/`]` 切图像、`,`/`.` 切帧，逐帧统计/自动窗；
- **异步解码**：图像打开与切换在工作线程完成，加载期间 UI 不阻塞；
- **图像 LRU 缓存**：缓存已解码图像（4 张 / 512 MB 上限），切换或复现记录命中缓存时不再重复解码；当前显示图像由应用持有，不参与淘汰；
- **CJK 标签字体**：stb_truetype 按标注字符烘焙图集，中文标签和中文文件名正常显示；
- **高分屏字体与 UI 缩放**：按窗口显示比例（Retina 2x 等）缩放 Nuklear 字号、行高与面板尺寸；HUD 改用 stb_truetype 字体与半透明底板，不再使用 8px SDL 调试字体；标注顶点手柄同步缩放；
- **可拖动面板**：wwview 控制面板、Images 列表面板和直方图面板均可拖动，双击复位，窗口缩放/换屏后自动收回可见区域；
- **图像列表**：Images 面板列出当前图像列表，点击切换；First/Prev/Next/Last、Refresh 重扫目录、A-Z/Z-A 排序、滚轮滚动、当前项自动滚动可见；`Home`/`End`/`PageUp`/`PageDown` 键盘操作；
- **Nuklear 控制面板**：窗位/窗宽滑块、自动/重置/适应、6 个预设、反色、标注显示/编辑、ROI 记录与导入导出、帧切换；修复 Nuklear 每帧两次 `nk_clear` 导致窗口状态（列表/面板滚动偏移）丢失的问题；
- **ROI/标注列表**：点击记录复现，点击标注选中，隐藏/删除选中标注；
- 滚轮缩放、右键平移、探针、反色、`L` 双线性插值、`Ctrl+方向键` 精细调窗、旋转/翻转、适应窗口；
- 目录参数自动选择第一个 DICOM/TIFF。

已用本机数据验证：55 个 Implicit LE DICOM + 6 个大小端 TIFF 全部加载；`dcmconv +te/+tb` 生成的 Explicit LE/BE 统计一致；`dcmcrle` 生成的 RLE 文件解码后统计与原始一致；`tests/fixtures/multiframe*.dcm` 验证 2 帧未压缩/RLE 解码与帧切换；`test_dicom` 另通过运行时合成夹具覆盖 12 位有符号、MONOCHROME1、Padding 排除、多值窗/VOILUTFunction 与非支持传输语法。

尚未接入：GPU 二阶段渲染、更完整的 Nuklear 主题/布局、签名/公证与三平台安装包。

## 实际数据勘察（本机）

| 项目 | `~/data/1-views-2` | `~/data/SRb1` |
|---|---|---|
| 文件 | 6 个 TIFF + 6 个 labelme JSON | 55 个 DICOM（目录另有 3 个 TIFF） |
| 尺寸 | 3008×2512 | 3008×2512（Columns×Rows） |
| 位深 | 16 位无符号 | 16 位无符号 |
| 压缩 | 无 | 无（Implicit VR LE） |
| 字节序 | 4 个大端 + 2 个小端 | Little Endian |
| 窗值 | 无 | WC=32768 / WW=65535（显示几乎全黑） |

**关键结论：**

- DICOM 自带窗值不可用，默认必须用 1%–99% 自动窗（实测 873–8811 可见）。
- TIFF 字节序混合，libtiff 是必需项，且大端/小端都要测试。
- 55 个 15 MB DICOM 不能全载入，需要目录浏览 + 按需解码 + LRU 缓存；`SRb1` 目录另有 3 个 TIFF，浏览时需按扩展名过滤。
- 当前 7.56 MP 数据 CPU 渲染已够 60 fps；GPU 为更大图像和调窗零 CPU 开销预留。
- 标注 JSON 需要叠加显示（多边形），并支持单条选择、移动、顶点编辑、删除、隐藏和保存回 JSON。
- 压缩 DICOM 范围已确认：**仅未压缩 + RLE**；Deflated、JPEG Lossless/Baseline、JPEG 2000、JPEG-LS 不纳入当前版本。

## 可行性验证

- `poc/dicom_reader_poc.c`：纯 C、无依赖的 DICOM Part 10 解析 PoC。已解析实际 55 个 Implicit LE 文件；`dcmconv +te/+tb` 生成的 Explicit LE/BE 统计一致；`dcmcrle` 生成的 RLE 文件可正确识别为封装。
- `poc/tiff_loader_poc.c`：已验证大端与小端 16 位 TIFF 的 libtiff 读取与像素统计。
- `poc/window_poc.c`：纯 C 验证自动窗、ROI 窗、拖动调窗、预设窗、简化/DICOM/SIGMOID 公式、位深上限，全部通过。
- `bench/bench_lut.c`：16 位→8 位 LUT 映射性能基准。

> **PoC 边界**：`dicom_reader_poc.c` 只做原始 16 位统计，尚未实现 `BitsStored` 掩码/符号扩展、`PixelPaddingRangeLimit`、多值窗、`VOILUTFunction` 和功能组；正式 P0/P1 实现必须补齐。PoC 使用 `atof/atol`，正式实现必须使用与 locale 无关的 DS/IS 解析。Explicit LE/BE、RLE 等转换夹具未入库，生成方法见 `tests/fixtures/README.md`。
>
> 仓库内所有源码/PoC/测试均为 C。PoC 文件名与正式模块同名，`_poc` 后缀表示独立验证程序。

## 性能基准

```bash
cc -O3 -o bench_lut bench/bench_lut.c
./bench_lut
```

本机 Apple Silicon：4096×4096（16.8 MP）整幅逐像素 LUT 映射约 **5.94 ms**；实际按视口像素渲染会更快。
纯 C DICOM 解析 PoC：单文件读取 + 像素统计约 **10 ms**；55 文件约 **0.53 s**（含每张 7.5M 像素统计）。
M1 ROI：3008×2512 全图 ROI 步进采样（≤500k 样本）约 **0.45 ms**。

## 已确认范围

- **压缩 DICOM**：仅支持未压缩 + RLE；Deflated、JPEG Lossless/Baseline、JPEG 2000、JPEG-LS 不纳入当前版本。
- **标注交互**：支持单条标注的选择、移动、顶点编辑、删除、隐藏和保存回 labelme JSON；MVP 为单选，多选作为 P2。

## 下一步

1. 打包/签名：三平台安装包、macOS Universal + 公证、Windows 签名。
2. 测试：补 12 位有符号、MONOCHROME1、Padding、Deflated/JPEG 不支持提示等回归样本。
3. GPU 二阶段（可选）：SDL3 GPU + 着色器，保持 CPU/GPU 逐像素一致。
