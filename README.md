# c_ww_viewer

16 位 TIFF/DICOM 医学图像窗宽窗位（WW/WL）查看器。

当前状态：**方案评估与设计 v0.3 完成，待确认压缩 DICOM/标注交互范围后开始实现。**

## 文档

- **[解决方案设计与评估 v0.3](docs/解决方案设计与评估-v3.md)**（纯 C、自研 DICOM 解析、CPU 先行、标注叠加、轻量高性能）
- **[功能设计：窗宽窗位 + ROI 拉框](docs/功能设计-窗宽窗位与ROI拉框.md)**（参考 `~/Codes/Works/voilut` 的真实交互与算法）

## 推荐技术栈（v0.3）

| 层次 | 选型 |
|---|---|
| 语言 | **C17（无 C++、无 DCMTK）** |
| 窗口/输入/线程/对话框 | SDL3 |
| UI | Nuklear |
| TIFF | libtiff |
| DICOM | **自研纯 C 只读解析器**（Part 10、Implicit/Explicit LE/BE、未压缩、RLE） |
| 标注 | cJSON + labelme JSON |
| 调窗/ROI | 左键拉框实时 p1/p99 定窗、Shift+左键手动、右键平移、直方图/探针；ROI 记录可导出/导入/复现，切换图像保留 ROI 框 |
| 渲染（MVP） | CPU 65536-LUT + SDL_Renderer |
| 渲染（二阶段） | SDL3 GPU（Metal/D3D12/Vulkan） |
| 构建 | CMake + vcpkg manifest（macOS 开发可用 Homebrew） |

## 实际数据勘察（本机）

| 项目 | `~/data/1-views-2` | `~/data/SRb1` |
|---|---|---|
| 文件 | 6 个 TIFF + 6 个 labelme JSON | 55 个 DICOM |
| 尺寸 | 3008×2512 | 3008×2512（Columns×Rows） |
| 位深 | 16 位无符号 | 16 位无符号 |
| 压缩 | 无 | 无（Implicit VR LE） |
| 字节序 | 4 个大端 + 2 个小端 | Little Endian |
| 窗值 | 无 | WC=32768 / WW=65535（显示几乎全黑） |

**关键结论：**

- DICOM 自带窗值不可用，默认必须用 1%–99% 自动窗（实测 873–8811 可见）。
- TIFF 字节序混合，libtiff 是必需项，且大端/小端都要测试。
- 55 个 15 MB DICOM 不能全载入，需要目录浏览 + 按需解码 + LRU 缓存。
- 当前 7.56 MP 数据 CPU 渲染已够 60 fps；GPU 为更大图像和调窗零 CPU 开销预留。
- 标注 JSON 需要叠加显示（多边形）。

## 可行性验证

- `poc/dicom_read.c`：纯 C、无依赖的 DICOM Part 10 解析 PoC。已解析实际 55 个 Implicit LE 文件；`dcmconv +te/+tb` 生成的 Explicit LE/BE 统计一致；`dcmcrle` 生成的 RLE 文件可正确识别为封装。
- `poc/tiff_stats.c`：已验证大端与小端 16 位 TIFF 的 libtiff 读取与像素统计。
- `poc/window_model_check.c`：纯 C 验证自动窗、ROI 窗、拖动调窗、预设窗、简化/DICOM/SIGMOID 公式、位深上限，全部通过。
- `bench/bench_lut.c`：16 位→8 位 LUT 映射性能基准。

> 仓库内所有源码/PoC/测试均为 C。

## 性能基准

```bash
cc -O3 -o bench_lut bench/bench_lut.c
./bench_lut
```

本机 Apple Silicon：4096×4096（16.8 MP）整幅逐像素 LUT 映射约 **5.94 ms**；实际按视口像素渲染会更快。
纯 C DICOM 解析 PoC：单文件读取 + 像素统计约 **10 ms**；55 文件约 **0.53 s**（含每张 7.5M 像素统计）。

## 下一步

1. 确认压缩 DICOM 范围：MVP 是否只需未压缩 + RLE？JPEG/J2K 是否必须？
2. 确认标注交互深度：只读叠加，还是需要选择/编辑/隐藏单个标注？
3. 启动 M0：以 `poc/dicom_read.c` 为基础落地正式解析器，接 libtiff + SDL3 最小窗口，在 `~/data/SRb1` 与 `~/data/1-views-2` 上跑通；随后接入 `poc/window_model_check.c` 的窗值/ROI 模型。
