# 测试夹具

本目录存放可公开的合成/脱敏夹具与生成说明；真实患者/工业影像**不入库**。

## 已入库的最小夹具

- `multiframe.dcm`：4×4、16 位、2 帧、未压缩 Implicit LE
- `multiframe_rle.dcm`：同一数据的 RLE Lossless 版本
- `test_dicom` 校验两帧像素值与 RLE 解码结果

`tests/test_dicom.c` 还会在测试临时目录（`WW_TEST_TMP_DIR`，默认构建目录）运行时生成最小的合成 DICOM 夹具并立即校验：

- `bits12_signed.dcm`：12 位有符号规范化（掩码/符号扩展/存储偏移）
- `monochrome1.dcm`：MONOCHROME1 LUT 反相
- `padding.dcm`：PixelPaddingValue + PixelPaddingRangeLimit 排除区间
- `multi_window.dcm`：多值 WindowCenter/Width（`100\300` / `50\400`）与 `VOILUTFunction=SIGMOID`
- `unsupported_jpeg.dcm` / `unsupported_deflated.dcm`：返回 `WW_ERR_UNSUPPORTED`

这些合成文件无需入库；`multiframe*.dcm` 因包含 RLE 编码数据仍作为固定夹具提交。

## 目录约定

- `tests/fixtures/`：输入样本，允许提交 `.dcm`、`.tif`、`.json`（`.gitignore` 已放行）。
- `tests/golden/`：期望输出（像素统计、PGM、JSON 规范化结果等）。

## 生成工具（仅 CI/开发使用，不是运行时依赖）

- DCMTK：`dcmconv`、`dcmcrle`、`dcmdump`
- pydicom：构造 12 位有符号、MONOCHROME1、Padding、多帧
- libtiff 工具：`tiffcp`、`tiffinfo`
- labelme JSON：手写或由脚本生成

## DICOM

### Explicit VR LE/BE

```bash
# 以真实 Implicit LE 文件为底稿（本地执行，不提交原始文件）
dcmconv +te input_implicit.dcm explicit_le.dcm
dcmconv +tb input_implicit.dcm explicit_be.dcm
```

### RLE

```bash
dcmcrle input_uncompressed.dcm rle.dcm
```

### 合成样本

上述 `test_dicom` 运行时合成夹具已覆盖最小样本，无需 pydicom 或 DCMTK 即可离线验证。若需要人工检查，可用 pydicom/DCMTK 生成等价文件与 `tests/test_dicom.c` 中的构造比对。

## TIFF

- 大端：`tiffcp -B` 或使用现有大端样本转换为公开夹具。
- 小端：`tiffcp -L`。
- 覆盖条带 4 行/1344 行、`MinIsBlack`、16 位无符号。
- 压缩样本可选：LZW、Deflate、PackBits、Predictor=2。

## labelme JSON

至少覆盖：

- polygon / rectangle；
- 中文 label；
- 未知字段（`flags`、`ng`、`qualified`、`mask`）；
- 非法：缺 `points`、NaN、超大数组、尺寸不一致。

## 黄金输出

- DICOM/TIFF：尺寸、位深、min/max/p1/p99、像素校验和。
- 标注：解析后的 shape 数量、类型、点数、坐标；保存 round-trip 的规范化 JSON。
- ROI：导出/导入 round-trip JSON。

> 提交夹具前确认已脱敏；不要把 `~/data` 下的原始 DICOM/TIFF 直接复制进仓库。
