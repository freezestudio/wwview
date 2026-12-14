# 功能设计：窗宽窗位 + ROI

> 适用项目：`wwview` v0.4（纯 C17、CPU 先行、SDL3 + Nuklear、TIFF/DICOM、标注叠加/编辑）  
> 版本：0.4（2026-12-12：确认 DICOM 范围，加入标注编辑模式与 ROI 互斥）  
> 参考实现：`~/Codes/Works/voilut`（MIT，C++26 + Dawn/WebGPU + ImGui + GDCM）  
> 说明：本文只借鉴 **交互行为、算法语义与边界处理**，所有代码按 C17 重新实现，不复制 C++ 源码。  
> 相关文档：[解决方案设计 v0.4](解决方案设计.md)、[功能设计：标注交互](功能设计-标注交互.md)、[命名规范](命名规范.md)

---

## 1. 功能目标

在现有 16 位 TIFF/DICOM 显示基础上，加入一套“放射科工作流”式的调窗能力：

1. **窗宽窗位（WW/WL）**：手动拖动、数值输入、预设、自动窗、直方图联动。
2. **ROI 拉框定窗**：左键在图像上拖出一个矩形，实时按框内像素的 p1/p99 计算窗值；拖动过程中窗值实时跟随，松开后保留 ROI 框。
3. **ROI 记录**：把当前 ROI 的原图坐标、尺寸、窗值、模态单位写入操作记录，供回顾/对比。
4. **探针**：悬停显示原始像素值、模态值（如 CT 的 HU）与当前显示灰度。
5. **与标注叠加/编辑共存**：labelme 多边形标注与 ROI 框各自独立；标注支持单选/编辑/隐藏/保存，ROI 不修改标注数据。
6. **CPU 先交付，GPU 后替换**：CPU 用 65536-LUT；GPU 阶段把同一公式搬到片元着色器，交互与语义不变。

非目标（本文范围）：测量工具、3D、分割、导出报告；标注编辑见 [功能设计：标注交互](功能设计-标注交互.md)。ROI 记录是“查看/对比”用途，不是诊断测量。

### 1.1 典型工作流

1. 打开 `~/data/SRb1` 目录，选中一个 DICOM；默认自动窗（p1/p99），避免 32768/65535 全黑。
2. 在图像上**左键拖出一个框**，框住线对卡/感兴趣结构；窗值随拖动实时变化。
3. 需要手动微调时，**Shift+左键**上下调窗位、左右调窗宽；或方向键微调。
4. 满意后点“记录当前 ROI”，保存原图坐标、尺寸和窗值；可导出 JSON，之后点击记录复现（跨图像会自动切到对应文件）。
5. 切到下一张时 ROI 框保留；按 `Shift+A` 在新图按同一 ROI 重算，便于对比。
6. 需要整体对比时用 `0` 重置窗、`1..6` 预设、直方图拖动窗位。
7. 打开 `~/data/1-views-2` 的 TIFF 时，labelme 多边形自动叠加；ROI 框与标注框可同时显示。按 `E` 进入标注编辑模式可选中、移动、编辑顶点、隐藏单条标注，`Ctrl+S` 保存。

---

## 2. 交互规格

### 2.1 鼠标

| 操作 | 行为 |
|---|---|
| **左键拖动（ROI 模式）** | **拉框 ROI（核心）**：按框内 p1/p99 实时定窗；拖动中虚线框，松开后实线框 |
| 左键（标注编辑模式） | 选择标注、拖动整体、拖动顶点；ROI 拉框暂停；详见 [标注交互](功能设计-标注交互.md) |
| Shift + 左键拖动 | 手动调窗：水平 = 窗宽，垂直 = 窗位；以拖动起点为基准，避免累积误差 |
| 右键拖动 | 平移 |
| 滚轮 | 以光标为中心缩放 |
| Ctrl + 滚轮 | 窗宽（指数缩放） |
| Shift + 滚轮 | 窗位（按当前窗宽比例步进） |
| 悬停 | 探针：显示原始值、模态值、显示灰度 |

> `E` 在 ROI 模式与标注编辑模式之间切换；右键平移、滚轮缩放始终可用。

### 2.2 键盘

| 按键 | 行为 |
|---|---|
| `0` | 重置窗为 p1/p99 自动窗（DICOM 默认窗作为可选按钮，P1） |
| `A` | 自动窗（整幅 p1/p99） |
| `Shift + A` | 按当前 ROI 重新定窗（切图后使用） |
| `1`…`6` | 预设窗（全范围 / 宽 / 中 / 窄 / 低值 / 高值） |
| `F` | 适应窗口 |
| `I` | 反色 |
| `L` | 双线性插值开关（与参考实现一致） |
| `O` | 标注全局显示开关 |
| `T` | 标注文字开关（避免与 `L` 冲突） |
| `E` | 切换标注编辑模式（ROI ↔ 标注） |
| `X` | 标注编辑模式：隐藏/显示选中的单条标注 |
| `Delete` / `Backspace` | 标注编辑模式：删除选中的标注 |
| `Ctrl + Z` / `Ctrl + Shift + Z` | 标注编辑模式：撤销 / 重做 |
| `Ctrl + S` / `Ctrl + D` | 标注编辑模式：保存 / 放弃修改并重新加载 |
| `Enter` / `Ctrl + Enter` | 记录当前 ROI |
| `Ctrl + E` | 导出 ROI 记录到当前目录 `roi_records.json` |
| `Ctrl + I` | 导入当前目录 `roi_records.json` |
| `Ctrl + 1`…`9` | 复现第 1–9 条 ROI 记录（跨图像自动切换） |
| `Ctrl + Backspace` | 清空 ROI 记录 |
| `R` | 顺时针旋转 90° |
| `H` / `V` | 水平 / 垂直翻转 |
| `←` / `→` | 窗位微调（Ctrl 更细） |
| `↑` / `↓` | 窗宽缩放（Ctrl 更细） |
| `[` / `]` | 上一张 / 下一张图像 |
| `,` / `.` | 上一帧 / 下一帧 |
| `Ctrl + R` | 重置图像（窗值、反色、插值、方向、视口、ROI） |
| `Esc` | 取消正在拖动的 ROI；无拖动时清除当前 ROI |
| `Q` / `Ctrl + Q` | 退出 |

> 与初稿的差异：**左键不再是平移，而是拉框 ROI；平移改到右键**。这与参考实现一致，也符合影像工作站习惯。标注编辑使用独立模式，避免与 ROI 左键冲突。

### 2.3 ROI 行为细节

- ROI 拉框只在 ROI 模式生效；按 `E` 进入标注编辑模式后，左键用于选择/编辑标注，不再拉框。
- 拖动起点和终点都投影到**原图坐标**；矩形自动规范化（min/max），越界部分裁剪到图像范围。
- ROI 宽或高 **< 4 原图像素**：不改变当前窗，状态栏提示“选区太小（至少 4×4）”；松开后清除该无效框。
- 拖动过程中每次鼠标移动只标记 `roi_dirty`，**每帧最多计算一次 ROI 统计**（合并同一帧内的多个 move 事件）。
- 松开时再计算一次并落定；`roi_done = true`，允许“记录当前 ROI”。
- 新一次左键拖动会替换旧 ROI；手动调窗、预设、键盘、直方图只把 `roi_windowed` 置 false，**保留 ROI 框**；`Ctrl+R` 清空 ROI。
- **切换图像时保留当前 ROI 框**；窗值优先使用该图的记忆窗（若开启“记住窗值”），否则沿用当前窗。不自动按 ROI 重算，避免覆盖记忆窗。ROI 超出新图范围时按新图裁剪显示并提示；提供 `Shift+A` /「按 ROI 重新定窗」在当图重算。历史记录始终保留。
- ROI 框颜色固定（如青色 `#78C8FF`），与 labelme 标注颜色区分；拖动中虚线，完成后实线；线宽随 HiDPI 缩放。
- ROI 框每帧按“原图坐标 → 屏幕坐标”重新投影，因此缩放、平移、旋转、翻转后仍与图像对齐。
- **注意区分**：这里的 ROI 框是“调窗工具”，不写入 labelme JSON；labelme 的 `rectangle`/`polygon` 标注由标注层独立渲染，两者可以同时显示。

### 2.4 面板与浮层

- 控制面板：窗位/窗宽滑块 + 数值输入；重置窗 / 自动 p1/p99 / DICOM 默认窗；6 个预设；直方图；反色/插值/记住窗值；适应窗口。
- 操作记录面板：记录当前 ROI、清空记录、导出/导入 JSON、点击记录复现、列出每条记录（图像名、原图 ROI、尺寸、窗位/窗宽 + 单位）。
- 图像浮层：左上角 `L ... W ... [HU]`（带黑色描边，全屏可见）；ROI 框；探针信息可放状态栏或浮层。
- 状态栏：文件名、尺寸、位深、帧号、缩放比例、光标原始值/模态值/显示灰度。

建议布局：

```text
┌──────────────────────────────────────────────────────────────┐
│ 文件  图像  视图                         [打开文件夹]        │
├──────────────────────┬───────────────────────────────────────┤
│ 窗宽窗位             │                                       │
│ 窗位 [====----] 40   │            ┌──────────┐               │
│ 窗宽 [======--] 400  │            │  ROI 框  │               │
│ [重置窗][自动][默认] │            └──────────┘               │
│ 预设 1..6            │       L 40  W 400 HU                   │
│ ┌─直方图───────────┐ │                                       │
│ │   ▁▂▅█▅▂▁        │ │                                       │
│ └──────────────────┘ │                                       │
│ 反色 插值 记住窗值   │                                       │
├──────────────────────┴───────────────────────────────────────┤
│ file.dcm  3008×2512  16-bit  zoom 100%  像素 7652 (HU 7652)  │
└──────────────────────────────────────────────────────────────┘
```

---

## 3. 数据模型（C）

```c
/* 以下类型按模块拆分，为便于阅读合并展示：
 *   image.h：ww_value_scale、ww_value_exclusion、ww_image
 *   roi.h：ww_rect、ww_roi_record、ww_interaction
 *   window.h：ww_window、ww_stats、ww_histogram、ww_voi_mode
 * window.h 包含 image.h 与 roi.h。 */

typedef struct {
    double level;   /* 窗位（存储域） */
    double width;   /* 窗宽（存储域，>= 1） */
} ww_window;

typedef struct {
    double x, y, width, height;   /* 原图像素坐标 */
} ww_rect;

typedef struct {
    bool   enabled;
    double low, high;             /* 闭区间，如 DICOM PixelPaddingValue/RangeLimit */
} ww_value_exclusion;

typedef struct {
    double slope;                 /* RescaleSlope，默认 1 */
    double intercept;             /* RescaleIntercept，默认 0 */
    double storage_offset;        /* 有符号像素内部偏移：32768 或 0 */
    bool   is_float;              /* 本期 false；浮点预留 */
} ww_value_scale;

typedef struct {
    double min_value, max_value;
    double p1, p99;
    double value_range;
} ww_stats;

typedef struct {
    uint32_t bins[256];
    double   low, high;
    uint32_t peak;
} ww_histogram;

typedef enum {
    WW_VOI_SIMPLIFIED = 0,  /* (v - (L - W/2)) / W */
    WW_VOI_DICOM      = 1,  /* PS3.3 C.11.2.1.2.1，W-1 分母 */
    WW_VOI_SIGMOID    = 2   /* 1 / (1 + exp(-4(v-L)/W)) */
} ww_voi_mode;

typedef struct {
    uint32_t id;
    char    *image_name;    /* 动态分配，UTF-8，拥有 */
    char    *image_path;    /* 动态分配，UTF-8，拥有；避免 512 字节截断 */
    uint32_t frame;         /* 帧号，单帧为 0 */
    ww_rect  rect;          /* 原图坐标 */
    ww_window window;       /* 存储域窗值 */
    ww_window window_modality; /* 模态域窗值 */
    ww_value_scale scale;   /* 用于换算模态值 */
    char     modality_unit[16];
} ww_roi_record;

typedef struct {
    /* ROI 拖拽 */
    bool   roi_active;
    bool   roi_done;
    bool   roi_windowed;    /* 当前窗是否来自 ROI 统计 */
    bool   roi_dirty;       /* 本帧需要重新统计 */
    double roi_start_x, roi_start_y;  /* 原图坐标 */
    ww_rect roi;                      /* 原图坐标 */

    /* 标注编辑模式；与 ROI 拉框互斥 */
    bool   annotation_edit_mode;

    /* 手动调窗 */
    bool     window_dragging;
    double   window_start_x, window_start_y;  /* 屏幕坐标 */
    ww_window window_base;

    /* 复用缓冲区，避免热路径分配 */
    uint32_t roi_hist[65536];
} ww_interaction;
```

要点：

- **ROI 永远存原图坐标**，不存屏幕坐标；缩放/平移/旋转/翻转只影响投影。
- 窗值内部用**存储域**；UI 显示与 ROI 记录通过 `ww_value_scale` 换算成模态值。
- `roi_hist` 放在应用状态里复用；不要每次鼠标移动 `malloc(256KB)`。
- `ww_roi_record` 的路径字段动态分配；复制/导入时深拷贝，清空记录时释放，避免固定 512 字节截断。
- 标注编辑模式用 `annotation_edit_mode` 标记；进入后 ROI 拉框暂停，退出后恢复。

### 3.1 ROI 记录：导出 / 导入 / 复现

#### 3.1.1 记录字段

每条记录保存：

- 图像名、图像绝对路径（UTF-8，动态分配，不截断）；
- 帧号（多帧图像；单帧为 0）；
- ROI 原图坐标与尺寸；
- 窗值（存储域）+ `ww_value_scale`（slope/intercept/storage_offset）；
- 窗值（模态域，便于人读）；
- 模态单位（如 `HU`）。

字段已够用；导出时同时写存储域和模态域，复现时优先用存储域 + scale，scale 不一致时用模态域换算。

#### 3.1.2 JSON 格式（version 1）

```json
{
  "version": 1,
  "records": [
    {
      "id": 1,
      "image_name": "20250630_144048.dcm",
      "image_path": "/path/to/SRb1/20250630_144048.dcm",
      "frame": 0,
      "rect": { "x": 1200.0, "y": 800.0, "width": 512.0, "height": 512.0 },
      "window_storage": { "level": 32768.0, "width": 65535.0 },
      "window_modality": { "level": 32768.0, "width": 65535.0 },
      "scale": { "slope": 1.0, "intercept": 0.0, "storage_offset": 0.0 },
      "modality_unit": ""
    }
  ]
}
```

- 用 cJSON 生成/解析；UTF-8；路径包含空格/中文时由 cJSON 自动转义。
- **原子写**：先写 `xxx.tmp`，落盘后替换，避免半写文件；POSIX 用 `fsync` + `rename`，Windows 用 `_commit` + `MoveFileEx(..., MOVEFILE_REPLACE_EXISTING)`。
- 导入校验：
  - `version == 1`；
  - `records` 为数组，数量上限（如 10,000）；
  - `rect` 的宽高有限且 ≥0；
  - 窗值有限，`width >= 1`；
  - 非法记录跳过并汇总警告，不整体失败。
- 导入策略：**追加**到当前记录列表，重新分配本地 `id`；用户可先“清空记录”。重复记录可按 `(image_path, rect, window_storage)` 去重（可选）。
- 导出范围：全部记录；也可只导出选中记录（P2）。
- 路径选择：`SDL_ShowSaveFileDialog` / `SDL_ShowOpenFileDialog`；默认导出到当前图像目录的 `roi_records.json`。
- 导入不自动加载记录中的图像；只有用户点击“复现”才加载，避免意外 I/O。
- 跨图复现：优先在当前 playlist 中按路径匹配；不在 playlist 时按单文件打开；用 `image_generation` 丢弃过期的异步结果。

#### 3.1.3 点击复现

点击记录行的「复现」：

1. **同一图像**（路径相等）：直接设置 `roi = record.rect`、`window = record.window`，`roi_done = true`；`roi_windowed = false`（窗值是记录快照，不是刚由当前 ROI 重算），`apply_window`，重绘。
2. **不同图像**：发起异步加载该路径；加载成功后设置 ROI/窗值。加载中显示“正在加载记录…”；失败（文件不存在/损坏）时保留当前状态并报错。若希望按目标图重算，可再按 `Shift+A`。
3. **scale 不一致**（文件被替换/不同设备）：
   - 优先比较 `slope/intercept/storage_offset`；
   - 不一致时用 `window_modality` 通过当前 `ww_value_scale` 转回存储域；
   - 仍无法换算时用存储域值并提示。
4. ROI 超出目标图像范围：按目标图像裁剪显示与统计；若裁剪后 <4×4，则只显示框、不改变窗，并提示。
5. 复现不改变缩放/平移（避免跳变）；可选“定位到 ROI”（把 ROI 适配到视口）作为 P2。

#### 3.1.4 跨图像保留 ROI

- 切换图像时保留 `roi` / `roi_done`；不清空 ROI 框。窗值按“该图记忆窗优先，否则沿用当前窗”处理。
- 显示时使用 `clip(roi, new_image)` 的有效矩形；原 ROI 仍保留，切回原图时恢复完整框。
- 不同尺寸图像默认保持**原图绝对坐标**（不缩放）；若需要相对位置，可后续增加“按比例缩放 ROI”选项（P2）。
- 切换后 `roi_windowed = false`（窗值不是在新图上算的），除非用户开启“切换时按 ROI 重算”或按 `Shift+A`。
- 提供「按 ROI 重新定窗」按钮 / `Shift+A`：对当前图的裁剪后 ROI 重新统计并设窗。
- 新一次左键拖动仍会替换 ROI；`Ctrl+R` 清空。

---

## 4. 核心算法（精确规格）

### 4.1 统计：min/max + p1/p99

一次遍历 65536 桶直方图，排除填充值；`pixels` 为存储域（有符号已加偏移），统计和窗值都在存储域进行：

```c
/* hist 由调用方提供并复用（256 KB），避免放在调用栈上 */
ww_stats ww_stats_compute(const uint16_t *pixels, size_t count,
                          ww_value_exclusion exclusion, uint32_t hist[65536])
{
    memset(hist, 0, 65536 * sizeof(uint32_t));
    uint32_t min_value = 65535, max_value = 0;
    size_t included = 0;

    for (size_t i = 0; i < count; ++i) {
        uint16_t v = pixels[i];
        if (exclusion.enabled && v >= exclusion.low && v <= exclusion.high) continue;
        hist[v]++;
        if (v < min_value) min_value = v;
        if (v > max_value) max_value = v;
        included++;
    }
    if (included == 0) return (ww_stats){0};

    size_t rank = included / 100;       /* 1% */
    if (rank < 1) rank = 1;

    uint32_t p1 = min_value, p99 = max_value;
    uint64_t accumulated = 0;
    bool found = false;
    for (uint32_t v = 0; v < 65536; ++v) {
        accumulated += hist[v];
        if (!found && accumulated >= rank) { p1 = v; found = true; }
    }
    accumulated = 0;
    for (int v = 65535; v >= 0; --v) {
        accumulated += hist[v];
        if (accumulated >= rank) { p99 = (uint32_t)v; break; }
    }
    if (p99 <= p1) p99 = p1 + 1;

    return (ww_stats){
        .min_value = min_value, .max_value = max_value,
        .p1 = p1, .p99 = p99,
        .value_range = (double)(max_value - min_value)
    };
}
```

### 4.2 自动窗

```c
double ww_image_max_value(uint32_t bits)
{
    if (bits == 0 || bits > 16) bits = 16;
    return (double)((1u << bits) - 1u);
}

double ww_window_min_auto_width(uint32_t bits)
{
    /* 16 位沿用 100 的经验下限；8 位 → 1；12 位 → 约 6 */
    return fmax(1.0, 100.0 * ww_image_max_value(bits) / 65535.0);
}

ww_window ww_window_auto(const ww_stats *stats, uint32_t bits)
{
    double min_width = ww_window_min_auto_width(bits);
    return (ww_window){
        .level = (stats->p1 + stats->p99) * 0.5,
        .width = fmax(stats->p99 - stats->p1, min_width)
    };
}
```

### 4.3 ROI 窗（拉框核心）

```c
/* 返回 false 表示 ROI 无效（太小 / 全被排除 / 空） */
bool ww_roi_compute_window(const uint16_t *pixels,
                           uint32_t width, uint32_t height,
                           ww_rect roi,
                           ww_value_exclusion exclusion,
                           uint32_t bits,
                           uint32_t hist[65536],
                           ww_window *out)
{
    int64_t x0 = (int64_t)floor(roi.x);
    int64_t y0 = (int64_t)floor(roi.y);
    int64_t x1 = (int64_t)ceil(roi.x + roi.width);
    int64_t y1 = (int64_t)ceil(roi.y + roi.height);

    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > (int64_t)width)  x1 = width;
    if (y1 > (int64_t)height) y1 = height;

    int64_t roi_width = x1 - x0;
    int64_t roi_height = y1 - y0;
    if (roi_width < 4 || roi_height < 4) {
        return false;                        /* 参考实现：小于 4×4 视为无效 */
    }

    /* 步进采样，把样本量压到 50 万以内 */
    const int64_t kTargetSamples = 500000;
    int64_t stride = 1;
    while (((roi_width + stride - 1) / stride) *
           ((roi_height + stride - 1) / stride) > kTargetSamples) {
        ++stride;
    }

    memset(hist, 0, 65536 * sizeof(uint32_t));
    int64_t included = 0;
    int64_t step_width = (roi_width + stride - 1) / stride;
    int64_t step_height = (roi_height + stride - 1) / stride;

    for (int64_t y = 0; y < step_height; ++y) {
        const uint16_t *row = pixels + (y0 + y * stride) * width + x0;
        for (int64_t x = 0; x < step_width; ++x) {
            uint16_t v = row[x * stride];
            if (exclusion.enabled && v >= exclusion.low && v <= exclusion.high) {
                continue;
            }
            hist[v]++;
            included++;
        }
    }
    if (included == 0) return false;

    int64_t rank = included / 100;
    if (rank < 1) rank = 1;

    uint32_t p1 = 0, p99 = 65535;
    bool found = false;
    int64_t accumulated = 0;
    for (uint32_t v = 0; v < 65536; ++v) {
        accumulated += hist[v];
        if (!found && accumulated >= rank) { p1 = v; found = true; }
    }
    accumulated = 0;
    for (int v = 65535; v >= 0; --v) {
        accumulated += hist[v];
        if (accumulated >= rank) { p99 = (uint32_t)v; break; }
    }
    if (p99 <= p1) p99 = p1 + 1;

    *out = (ww_window){
        .level = (p1 + p99) * 0.5,
        .width = fmax((double)(p99 - p1), ww_window_min_auto_width(bits))
    };
    return true;
}
```

**说明：**

- ROI 统计在**当前帧**的像素上做；多帧时切帧保持窗值，ROI 框保留，建议把 `roi_windowed` 置 false（提示窗值来自上一帧），用户可重新拉一次。
- 全量解码时统计精确；若使用降采样预览，ROI 坐标先按 `texture_width / meta.width` 缩放，统计是近似的。P1 可在 ROI 松开时用区域读取（`ww_region_source`）读 1:1 ROI 再精确计算，并在 UI 标注“ROI 1:1”。
- ROI 统计走存储值（有符号已加 32768 偏移），窗值也是存储域；显示/记录时再换算模态值。
- 填充值 `PixelPaddingValue/RangeLimit` 必须排除，否则 ROI 会被黑边拉低。
- 实际实现的 65536 桶直方图使用**预分配/复用缓冲区**（如 `ww_interaction.roi_hist`），不要把 256 KB 放在每次调用的栈上。

### 4.4 手动拖动调窗

```c
ww_window ww_window_drag(ww_window base, double dx, double dy,
                         double min_width, double max_width)
{
    /* 水平：指数缩放，向右增大窗宽、降低对比度 */
    double width = base.width * exp(dx / 600.0);
    if (width < min_width) width = min_width;
    if (width > max_width) width = max_width;

    /* 垂直：按当前窗宽比例平移，窄窗步进更小；向上拖动变亮 */
    double level = base.level - dy * width / 400.0;

    return (ww_window){ .level = level, .width = width };
}
```

- 每次拖动都从 `window_base`（按下时的窗）按总位移计算，**不累积**，避免松手再按时跳变。
- 整型图像 `max_width = ww_image_max_value(bits)`（8 位 255、12 位 4095、16 位 65535）；浮点按值域比例。
- 窗位限制到 `[min_value - 0.05*range, max_value + 0.05*range]`；窗宽限制到 `[1, ww_image_max_value(bits)]`（浮点按值域比例）。
- 拖动后 `roi_windowed = false`，但保留 ROI 框。

### 4.5 预设窗（按值域比例）

```c
typedef struct { const char *name; double center_ratio, width_ratio; } ww_preset;

static const ww_preset k_presets[] = {
    { "全范围", 0.5, 1.0 },
    { "宽窗 80%", 0.5, 0.8 },
    { "中窗 50%", 0.5, 0.5 },
    { "窄窗 20%", 0.5, 0.2 },
    { "低值窗", 0.25, 0.3 },
    { "高值窗", 0.75, 0.3 },
};

ww_window ww_window_from_preset(const ww_stats *stats, const ww_preset *preset)
{
    double range = fmax(stats->value_range, 1.0);
    return (ww_window){
        .level = stats->min_value + range * preset->center_ratio,
        .width = fmax(range * preset->width_ratio, 1.0)
    };
}
```

预设只依赖统计值域，跨设备/跨模态通用；DICOM 自带的多组 WindowCenter/Width 作为额外按钮。

### 4.6 显示公式（CPU 与 GPU 必须一致）

```c
double ww_voi_ratio(double value, ww_window window, bool invert,
                    ww_voi_mode mode)
{
    double ratio = 0.0;

    if (mode == WW_VOI_SIGMOID) {
        double width = fmax(window.width, 1e-6);
        double exponent = -4.0 * (value - window.level) / width;
        if (exponent < -60.0) exponent = -60.0;
        if (exponent >  60.0) exponent =  60.0;
        ratio = 1.0 / (1.0 + exp(exponent));
    } else if (mode == WW_VOI_DICOM) {
        double width = fmax(window.width, 1e-6);
        if (width <= 1.0) {
            ratio = (value > window.level - 0.5) ? 1.0 : 0.0;  /* W=1 阈值 */
        } else {
            double center = window.level - 0.5;
            double lower = center - (width - 1.0) * 0.5;
            double upper = center + (width - 1.0) * 0.5;
            if (value <= lower)      ratio = 0.0;
            else if (value > upper)  ratio = 1.0;
            else ratio = (value - center) / (width - 1.0) + 0.5;
        }
    } else {
        double width = fmax(window.width, 1e-6);
        double lower = window.level - width * 0.5;
        ratio = (value - lower) / width;
    }

    if (ratio < 0.0) ratio = 0.0;
    if (ratio > 1.0) ratio = 1.0;
    return invert ? 1.0 - ratio : ratio;
}
```

- **默认模式**：DICOM 文件用 `WW_VOI_DICOM`（标准精确）；若文件声明 `VOILUTFunction=SIGMOID`，用 SIGMOID；TIFF 也用 DICOM 精确以保持一致。UI 提供“简化公式”开关。
- 参考实现 `voilut` 默认简化公式、可选 DICOM/SIGMOID；本项目为医学语义优先，默认 DICOM 精确。两者差异只在窗边界与 `W=1`，测试需覆盖。

### 4.7 存储域 ↔ 模态值

```c
double ww_scale_to_modality(const ww_value_scale *scale, double storage)
{
    if (scale->is_float) return storage;
    return (storage - scale->storage_offset) * scale->slope + scale->intercept;
}

double ww_scale_to_storage(const ww_value_scale *scale, double modality)
{
    if (scale->is_float) return modality;
    double slope = (scale->slope != 0.0) ? scale->slope : 1.0;
    return (modality - scale->intercept) / slope + scale->storage_offset;
}

double ww_scale_width_to_modality(const ww_value_scale *scale, double width)
{
    return scale->is_float ? width : width * fabs(scale->slope);
}

double ww_scale_width_to_storage(const ww_value_scale *scale, double width)
{
    if (scale->is_float) return width;
    double slope = fmax(fabs(scale->slope), 1e-12);
    return width / slope;
}

bool ww_scale_flips_display(const ww_value_scale *scale)
{
    return !scale->is_float && scale->slope < 0.0;
}
```

- 有符号像素内部加 32768 偏移；存储值 = 原始有符号 + 32768。
- 最终反色 = `user_invert XOR monochrome1 XOR ww_scale_flips_display()`；避免 MONOCHROME1 与负 slope 重复反色。
- 窗位/窗宽 UI 显示模态值；内部计算用存储域。
- 公式中的 `bits` 是**有效位深**（TIFF `BitsPerSample` / DICOM `BitsStored`），不是 `BitsAllocated`；例如 12 位存储在 16 位里，窗宽上限仍按 4095 计算。

### 4.8 键盘微调

```c
double fine = control_pressed ? 0.2 : 1.0;
double level_step = fmax(window.width * 0.02 * fine, scale.is_float ? 0.0 : 1.0);
/* ← / →：level ∓= level_step */
/* ↑ / ↓：width *= pow(1.05, ±1.0 / fine) */
```

### 4.9 直方图

- 256 桶，范围 `[min_value, max_value]`（若相等则 `max+1`），排除填充值。
- 端点闭合：`value == low` → 第 0 桶；`value == high` → 末桶。
- 绘制用 `sqrt(count/peak)` 压缩动态范围；当前窗区间半透明高亮；p1/p99 黄线；窗位蓝线。
- 在直方图上按住拖动 = 移动窗位（映射鼠标 x 到值域），`roi_windowed=false`。

### 4.10 探针

- 屏幕坐标 → 原图坐标（含方向变换），`floor` 取像素。
- 显示：原始存储值；若 `scale` 非平凡，附模态值与单位；`ww_voi_ratio` → 0..255。
- 大图预览/细节：优先读 1:1 细节层；否则读预览像素并标注“预览值”。

---

## 5. 坐标与变换

### 5.1 坐标系

| 坐标 | 含义 |
|---|---|
| 原图坐标 | 像素索引，`[0,width)×[0,height)`；ROI/记录/探针的真相 |
| 显示坐标 | 应用旋转/翻转后的图像坐标；宽高可能互换 |
| 屏幕坐标 | 窗口逻辑坐标；视口缩放/平移后 |
| 帧缓冲坐标 | 物理像素；HiDPI 下是逻辑坐标的 N 倍 |

### 5.2 变换

```c
typedef struct {
    double scale;       /* 缩放 */
    double x, y;        /* 图像左上角在视口中的位置（显示坐标） */
    int    rotation;    /* 0..3，顺时针 90° */
    bool   flip_horizontal, flip_vertical;
} ww_view;

void   ww_view_fit(ww_view *view, double image_width, double image_height,
                   double viewport_width, double viewport_height);
void   ww_view_zoom_at(ww_view *view, double screen_x, double screen_y,
                       double factor);
void   ww_view_pan(ww_view *view, double dx, double dy);
void   ww_view_screen_to_image(const ww_view *view,
                               uint32_t image_width, uint32_t image_height,
                               double screen_x, double screen_y,
                               double *image_x, double *image_y);
void   ww_view_image_to_screen(const ww_view *view,
                               uint32_t image_width, uint32_t image_height,
                               double image_x, double image_y,
                               double *screen_x, double *screen_y);
```

- `fit`：`scale = min(viewport_width/display_width, viewport_height/display_height)`，居中。
- `zoom_at`：`scale` 限制 `[0.001, 512]`；若当前比例已因 `fit` 超出该范围，则临时以当前比例为边界，避免首次滚轮跳变；`x = screen_x - (screen_x - x) * (new/old)`。
- `pan`：`x += dx; y += dy`。
- 方向变换（与渲染/着色器一致）：
  - 显示 UV → 原图 UV：旋转 0/90/180/270，再水平/垂直翻转。
  - 原图 UV → 显示 UV：逆变换。
- **ROI 存原图坐标**，每帧用 `ww_view_image_to_screen` 投影四个角；旋转 90° 时宽高互换，矩形仍正确。
- 交互起点/终点用 `ww_view_screen_to_image`；越界裁剪到图像范围。

### 5.3 HiDPI

- 输入事件是窗口逻辑坐标；视图与 CPU 纹理使用渲染/物理像素。
- 鼠标事件进入视图/ROI 前先经 `SDL_RenderCoordinatesFromWindow` 转成渲染坐标，避免 Retina 下逻辑/物理坐标混用导致 ROI 框与鼠标错位。
- CPU 渲染缓冲/纹理用物理像素（`SDL_GetWindowSizeInPixels`）；采样时把物理像素换算成图像坐标。
- 线宽、虚线长度、字体用 `ui_scale = dpi_scale` 放大。
- ROI 存原图坐标，不受 DPI 影响。

---

## 6. 渲染设计

### 6.1 CPU（MVP）

```text
1. 按当前窗值重建 65536 LUT（调窗时）
2. 屏幕像素循环：
     screen -> view -> display -> orientation -> original
     raw = sample(image)
     rgba = lut[raw]
3. 上传屏幕大小的 ARGB8888 纹理
4. 画图像纹理
5. 画标注多边形（若有；隐藏形状跳过）
6. 画选中高亮 / 顶点手柄（编辑模式）
7. 画 ROI 框（虚线/实线）
8. 画窗值文字 / 探针 / UI（Nuklear）
```

- 图像纹理 = 屏幕大小，不随原图尺寸增长。
- ROI 框：`SDL_RenderLines` 或 `SDL_RenderGeometry` 画四边；拖动中用短线段实现虚线。
- 颜色：ROI 青色 `(120,200,255)`；标注用调色板；窗值文字白/青 + 黑色描边。
- 探针：鼠标移动时更新；不需要每帧重算。
- 直方图：Nuklear 自定义绘制（矩形/线）。

### 6.2 GPU（第二阶段）

- 图像：`R16_UNORM` 纹理 + 片元着色器；uniform：`level,width,invert,mode,transform`。
- 调窗只更新 uniform；ROI 统计仍在 CPU（≤500k 样本，毫秒级）。
- ROI 框/标注：2D 几何管线（顶点色）或叠加纹理；文字用字体图集。
- 着色器公式必须与 `ww_voi_ratio` 逐像素一致；测试用 PGM 对比。
- 大图：mipmap + 瓦片 + LRU；ROI 统计在预览上近似，松开时可按区域读取精确重算（P1）。

### 6.3 与标注叠加的层级

```text
图像 → labelme 多边形/标签 → 选中高亮/顶点手柄 → ROI 框 → 窗值浮层 → UI 面板
```

- ROI 框始终在最上层（交互反馈优先）。
- 标注坐标也经同一个 `ww_view_image_to_screen` 投影，旋转/翻转/缩放后跟随图像。
- `O` 控制标注全局显示；`T` 控制标注文字；`X` 控制选中单条；`E` 切换编辑模式；ROI 框不受 `O/T/X/E` 影响。
- ROI 记录与标注数据完全分离，不修改 JSON。

---

## 7. 状态机

```text
IDLE（ROI 模式）
 ├─ 左键按下（无 Shift）→ ROI_DRAG
 ├─ Shift+左键按下      → WINDOW_DRAG
 ├─ 右键按下            → PAN_DRAG
 └─ E                   → ANNOTATION_IDLE（标注编辑模式）

ROI_DRAG
 ├─ 鼠标移动 → 更新 roi（原图坐标），标记 roi_dirty
 ├─ 每帧：若 roi_dirty 且 ROI 有效 → 统计 + 设窗 + 重绘
 ├─ 左键松开 → 有效：ROI_DONE；无效：清除 ROI + 提示
 └─ Esc → 取消 ROI

WINDOW_DRAG
 ├─ 鼠标移动 → ww_window_drag(window_base, 总位移) + 设窗
 ├─ 左键松开 → IDLE
 └─ Esc → 取消，恢复 window_base

PAN_DRAG
 ├─ 鼠标移动 → pan
 └─ 右键松开 → IDLE
```

标注编辑模式使用独立状态机（`ANNOTATION_IDLE` / `ANNOTATION_DRAG_SHAPE` / `ANNOTATION_DRAG_VERTEX`），详见 [功能设计：标注交互](功能设计-标注交互.md)。`E` 在两种模式间切换时强制回到 IDLE；标注编辑模式下左键不进入 ROI_DRAG。

- UI 正在使用鼠标（面板/滚动条/输入框）时不进入拖拽。
- 无图像时忽略。
- 图像切换：强制回 IDLE；**保留当前 ROI 框**（按新图裁剪显示）；历史记录保留；标注编辑模式退出，未保存修改按提示处理。
- `Ctrl+R`：清空 ROI、窗值、反色、插值、方向、视口；不修改标注文件。

---

## 8. 性能设计

| 操作 | 预算 |
|---|---|
| ROI 统计（≤500k 样本，65536 桶） | 0.5–1.5 ms |
| LUT 重建（65536） | 0.1–0.5 ms |
| CPU 视口渲染（2560×1440） | 1–2.5 ms |
| 拖框一帧总计 | < 5 ms（≥ 60 fps 预算内） |
| 直方图（256 桶，整图） | 首图一次，约 5–10 ms |
| 标注命中测试（≤1000 顶点） | < 0.1 ms |
| 标注保存（1–10 KB JSON，原子写） | < 10 ms |

措施：

- ROI 统计**每帧最多一次**，合并在鼠标移动事件；ROI 整数边界未变时跳过。
- 复用 `roi_hist[65536]`，热路径零分配。
- 样本上限 50 万（步进采样），大 ROI 也不会退化。
- 调窗只重建 LUT，不重新解码/上传原图。
- 55 个 DICOM 的目录浏览只保留当前图像；ROI 只作用于当前图像。
- 预览/降采样大图：ROI 统计在预览上做；松开后可选择 1:1 区域读取精确重算（P1）。
- 标注编辑只更新局部几何与撤销栈，不重新解析 JSON；保存才写文件。

---

## 9. 测试规格

### 9.1 单元测试（移植参考实现的 `window_model_test.cxx`）

| 组 | 用例 |
|---|---|
| 自动窗 | `level=(p1+p99)/2`；`width>=1`；窗边界映射 0/1 |
| ROI 窗 | 右半 ROI 与整图自动窗明显不同；`2×2` ROI 返回 false；填充值排除 |
| 拖动调窗 | 右拖增宽、左拖变窄、下拖降窗位；宽高钳制 `[1,65535]`；同一像素灰度变化 |
| 预设窗 | 全范围→宽→中→窄宽度递减；低值窗窗位 < 高值窗 |
| 公式 | 简化 50/100/150 → 0/0.5/1；DICOM 50/99.5/149 → 0/0.5/1；W=1 阈值；SIGMOID 中心与 L+W/2；反色 |
| 模态值 | CT `storage_offset=32768`、intercept=-1024 → HU；slope=0.5；负 slope 反色 |
| 位深 | 8/12/16 位窗宽上限 255/4095/65535；最小自动窗宽 1/约6/100 |
| 直方图 | 值==low 落第 0 桶；值==high 落末桶；peak |
| 填充值 | 统计/直方图/ROI 都排除 |
| 多帧 | 当前帧像素；`stored_frame` 偏移 |

> 上述核心算法已用 `poc/window_poc.c`（纯 C、无 SDL/DICOM 依赖）按参考测试逐项校验，全部通过。

### 9.2 交互/坐标测试

- `screen_to_image(image_to_screen(p)) ≈ p`，覆盖缩放、平移、旋转 0/90/180/270、翻转组合。
- ROI 拖到图像外：裁剪；反向拖动：规范化；NaN/Inf：忽略。
- ROI <4×4：窗值不变；释放后清除框。
- 状态机：左键/Shift+左键/右键互斥；Esc 取消；UI 捕获鼠标时不触发；`E` 切换模式后左键不误触发 ROI。
- HiDPI：逻辑/物理坐标换算后 ROI 仍对齐。
- 标注选择/编辑/隐藏/保存测试见 [功能设计：标注交互](功能设计-标注交互.md)。

#### 9.2.1 ROI 记录 / 导出 / 复现

- 导出 → 导入 round-trip：字段、数值、ROI 坐标一致（浮点误差 <1e-6）。
- 点击复现（同一图像）：ROI 框与窗值立即恢复。
- 点击复现（不同图像）：异步加载后恢复；加载失败保留原状态并报错。
- scale 不一致：用模态窗值换算到当前存储域；换算失败时回退存储值并提示。
- 缺失/损坏图像：不崩溃、不改变当前图像；给出错误。
- 跨图像保留 ROI：切换后框仍在；不同尺寸图像按裁剪显示；`Shift+A` 在当图重算。
- JSON：非法版本/缺字段/NaN/超大数组均安全拒绝或跳过。
- 原子写：模拟中断不留下半写文件；临时文件清理。

### 9.3 集成/视觉

- 真实 DICOM `~/data/SRb1/*.dcm`：默认窗（32768/65535）vs 自动窗（873–8811）；拉框右侧量程，窗值实时变化。
- 真实 TIFF `~/data/1-views-2/*.tif`：大端/小端；拉框后窗值与预期 p1/p99 一致。
- ROI 框在缩放/平移/旋转后仍贴合图像。
- 标注叠加与 ROI 框同时显示，颜色/层级正确。
- 直方图高亮/黄线/窗位线与当前窗一致。

### 9.4 性能/模糊

- 7.5M 像素全图 ROI：步进采样后 <2 ms。
- 连续拖框 10 秒：帧率 ≥30 fps，无内存增长。
- ROI 随机矩形模糊测试：不崩溃、不越界。
- 与参考实现数值对齐：同一 fixture、同一窗值，`voi_ratio` 与 ROI p1/p99 误差 ≤1。

---

## 10. 与 v0.4 架构的集成

### 10.1 新增/修改模块

```text
include/ww/
  window.h             # ww_window/ww_stats/ww_histogram/ww_value_scale/预设/公式
  roi.h                # ww_rect/ROI 记录/状态机辅助
src/core/
  window.c             # 统计、自动窗、ROI 窗、拖动、预设、voi_ratio
  roi.c                # 矩形规范化/裁剪/记录
  view.c               # 扩展方向变换
  annotations.c        # 标注选择/命中/编辑/撤销（与 ROI 独立）
src/io/
  roi_json.c           # ROI 记录导出/导入（cJSON、原子写）
  labelme.c            # labelme JSON 解析/保存
src/ui/
  input.c              # 鼠标/键盘状态机（ROI 与标注模式切换）
  overlay.c            # ROI 框/窗值文字/探针/标注选中高亮
  histogram.c          # 256 桶直方图绘制/交互
  ui.c                 # 面板/记录面板/标注列表
tests/
  test_window.c        # 移植参考测试
  test_roi.c           # 坐标/状态机/边界
  test_roi_io.c        # 导出/导入/复现/跨图
  test_annotations.c   # 选择/编辑/隐藏/撤销
  test_labelme.c       # 解析/保存 round-trip
```

### 10.2 渲染器接口

```c
typedef struct ww_renderer {
    void (*set_window)(void *context, ww_window window);
    void (*set_invert)(void *context, bool invert);
    void (*set_transform)(void *context, const ww_view *view);
    void (*draw_image)(void *context, const ww_image *image,
                       const uint8_t lut[65536]);
    void (*draw_annotations)(void *context, const ww_annotations *annotations,
                             const ww_view *view, bool edit_mode);
    void (*draw_roi)(void *context, ww_rect screen_rect, bool active);
    /* ... */
} ww_renderer;
```

- CPU 实现：LUT + 屏幕缓冲 + SDL_Renderer。
- GPU 实现：R16_UNORM + 着色器 + 2D 标注管线。
- 应用层只调 `set_window` / `set_transform` / `draw_annotations` / `draw_roi`，不关心后端。

### 10.3 应用状态

在 v0.4 的 `ww_app_state` 中增加：

```c
ww_window window;              /* 当前窗 */
ww_stats stats;                /* 整图统计 */
ww_histogram histogram;        /* 256 桶 */
ww_view view;                  /* scale/x/y/rotation/flip */
ww_interaction interaction;    /* ROI/拖动/标注模式状态 */
ww_roi_record *records;        /* 动态数组，导入上限 10,000 */
size_t record_count;
size_t record_capacity;
bool invert, linear_filter;
ww_voi_mode voi_mode;

/* 标注 */
ww_annotations annotations;    /* 当前图像标注、选中、dirty */
bool annotation_edit_mode;     /* 与 interaction.annotation_edit_mode 同步 */

/* 点击记录复现（跨图像时异步） */
bool replay_pending;
char *replay_path;             /* 动态分配，UTF-8 */
ww_roi_record replay_record;
bool reapply_roi_on_switch;    /* 可选：切图自动按 ROI 重算，默认 false */
```

### 10.4 与标注的配合

- labelme 解析/保存在 `labelme.c`；标注选择/编辑在 `annotations.c`；ROI 在 `roi.c`，三者独立。
- 渲染顺序：图像 → 标注 → 选中高亮/顶点手柄 → ROI → 文字 → UI。
- 标注开关 `O` 全局、`T` 文字、`X` 单条隐藏；`E` 标注编辑模式；`Ctrl+S` 保存。
- ROI 记录导出到独立的 `roi_records.json`，**不修改 labelme JSON**；标注保存只写回 labelme JSON；导入 ROI 记录只追加，不自动加载图像。
- ROI 拉框与标注编辑互斥：编辑模式下左键不拉框；退出模式后恢复。

---

## 11. 里程碑

| 阶段 | 内容 | 工期 |
|---|---|---|
| F1 | `window.c`：统计/自动窗/ROI 窗/拖动/预设/公式 + 单测 | 3–4 天 |
| F2 | `input.c` + `overlay.c`：左键拉框、虚线/实线、实时定窗 | 3–4 天 |
| F3 | 直方图/探针/面板/ROI 记录 + 导出/导入/复现 | 3–4 天 |
| F4 | 真实 TIFF/DICOM 联调、跨图保留、性能、边界、文档 | 2–3 天 |
| **合计** | | **约 2–2.5 周** |

对应 v0.4 的 M1–M3；标注编辑增加 M3 工作量，详见解决方案设计里程碑。

---

## 12. 参考实现映射

| `voilut` 位置 | 行为 | 本项目 C 模块 |
|---|---|---|
| `imaging/include/image_model.h` | `WindowSetting/Rect/ValueScale/ValueExclusion` | `include/ww/window.h`、`include/ww/roi.h` |
| `imaging/src/image_model.cxx` | 统计、自动窗、ROI 窗、拖动、预设、voi_ratio | `src/core/window.c` |
| `tests/window_model_test.cxx` | 11 组数值/边界测试 | `tests/test_window.c` |
| `apps/app_ops.cxx` | `reset_window`、`apply_preset`、`nudge_window`、`update_roi_drag`、`apply_roi_window`、`record_current_roi` | `src/core/window.c`、`src/core/roi.c`、`src/ui/app.c` |
| `apps/input.cxx` | 左键 ROI、Shift+左键调窗、右键平移、滚轮 | `src/ui/input.c` |
| `apps/ui.cxx` | 面板、直方图、ROI 记录、浮层 | `src/ui/ui.c`、`histogram.c`、`overlay.c` |
| `imaging/src/viewport.cxx` | fit/zoom/pan/screen↔image | `src/core/view.c` |
| `imaging/src/orientation.cxx` | 旋转/翻转 UV 变换 | `src/core/view.c` |
| `shaders/image.wgsl` | 简化/DICOM/SIGMOID 映射 | GPU 阶段 `shaders/image.hlsl` |
| `apps/detail_cache.h` / `region_source.h` | 大图细节/区域读取 | P1：`ww_region_source` |

### 12.1 与参考实现的差异

| 项目 | voilut | 本项目 |
|---|---|---|
| 语言/UI | C++26 + Dawn + ImGui | C17 + SDL3 + Nuklear |
| DICOM | GDCM | 自研纯 C 解析器 |
| 渲染 | GPU 优先 | CPU LUT 先交付，GPU 二阶段 |
| 默认 VOI | 简化公式 | **DICOM 精确**（可切简化/SIGMOID） |
| 浮点 | 支持 | P2 |
| 大图细节 | 4×4096² 纹理数组 + 区域读取 | P1（先全量解码 7.56 MP 数据） |
| 标注 | 无 | labelme 多边形叠加 + 单条选择/移动/顶点编辑/删除/隐藏/撤销/保存 |
| ROI 统计 | 预览/全量按纹理尺寸 | 全量精确；预览近似并标注，P1 支持 1:1 区域精确重算 |
| ROI 记录 | 有 | 有（同类字段）+ JSON 导出/导入 + 点击复现 + 跨图像保留 |

---

## 13. 验收标准

1. 左键拖框，窗值随拖动实时变化；松开后 ROI 框保留，虚线变实线。
2. ROI <4×4 不改变窗值，给出提示。
3. Shift+左键可手动调窗；右键平移；滚轮缩放；Ctrl/Shift+滚轮调窗宽/窗位。
4. `0` 重置窗为自动窗、`A` 自动窗、`Shift+A` 按 ROI 重算、`1..6` 预设、`Ctrl+R` 重置图像。
5. 直方图高亮当前窗，p1/p99 黄线，拖动可移动窗位。
6. 探针显示原始值、HU（若有）、显示灰度。
7. ROI 记录可保存/清空，记录原图坐标、尺寸、窗值与单位；默认导出到当前目录 `roi_records.json`。
8. ROI 记录可导出 JSON、导入 JSON；导出→导入 round-trip 一致。
9. 记录可复现：同一图像立即恢复；不同图像加载后恢复（当前同步，M4 改异步）；缺失文件报错且不破坏当前状态。
10. 切换图像时 ROI 框保留；不同尺寸图像按裁剪显示；`Shift+A` 在新图重算。
11. ROI 框在缩放/平移/旋转/翻转后仍对齐。
12. 真实 DICOM 默认窗几乎全黑，拉框/自动窗后可见；TIFF 大端/小端均正确。
13. 7.5 MP 图像连续拖框 ≥30 fps；ROI 统计 <2 ms。
14. CPU/GPU 同一窗值输出逐像素一致（±1）。
15. 标注与 ROI 同时显示，互不修改数据；`E` 模式切换后左键语义正确。
16. 标注可单条选择、整体移动、顶点编辑、删除、隐藏、撤销/重做；`Ctrl+S` 保存后重新加载一致。
17. 标注保存保留未知字段；编辑带 `mask` 的形状有提示；未保存修改切换/退出有提示。

---

## 14. 参考代码索引（只读参考）

- `~/Codes/Works/voilut/imaging/include/image_model.h`
- `~/Codes/Works/voilut/imaging/src/image_model.cxx`
- `~/Codes/Works/voilut/tests/window_model_test.cxx`
- `~/Codes/Works/voilut/apps/app_ops.cxx`
- `~/Codes/Works/voilut/apps/input.cxx`
- `~/Codes/Works/voilut/apps/ui.cxx`
- `~/Codes/Works/voilut/imaging/src/viewport.cxx`
- `~/Codes/Works/voilut/imaging/src/orientation.cxx`
- `~/Codes/Works/voilut/shaders/image.wgsl`

本项目验证程序：`poc/window_poc.c`（编译：`cc -O2 -o window_poc poc/window_poc.c -lm`）。

> `voilut` 为 MIT 许可。本项目只参考行为与算法，C 实现为独立编写；若直接复用少量代码，将在 NOTICE 中保留版权与许可声明。
