# 测试夹具

本目录存放可公开的合成/脱敏夹具与生成说明；真实患者/工业影像**不入库**。

## 已入库的最小夹具

- `multiframe.dcm`：4×4、16 位、2 帧、未压缩 Implicit LE
- `multiframe_rle.dcm`：同一数据的 RLE Lossless 版本
- `test_dicom` 校验两帧像素值与 RLE 解码结果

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

### pydicom 合成样本

建议生成以下最小文件（8×8 或 16×16 即可）：

- `bits12_signed.dcm`：`BitsAllocated=16`、`BitsStored=12`、`PixelRepresentation=1`
- `monochrome1.dcm`：`PhotometricInterpretation=MONOCHROME1`
- `padding.dcm`：`PixelPaddingValue=0`、`PixelPaddingRangeLimit=0`
- `multiframe.dcm`：`NumberOfFrames=2`
- `unsupported_jpeg.dcm`：传输语法设为 JPEG Baseline，仅验证返回 `WW_ERR_UNSUPPORTED`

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
