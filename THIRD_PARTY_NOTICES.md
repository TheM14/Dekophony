# Third-party notices / 第三方通知

本文件记录 64-QMF / 77-hybrid 滤波器组表（`module/rosella_binaural_renderer/src/public_filterbank_tables.cpp`、
`module/joc_rebuilder/src/qmf_tables.h`）与 JOC Huffman 表（`module/joc_rebuilder/src/bitstream/joc_huffman_tables.h`）
的来源，以及 HRTF 数据与专利的边界说明。

## Rosella Public 滤波器组

**历史来源。** 项目早期记录显示，[v1 归档 `data/rosella_kernels.npz`](https://github.com/TheM14/Dekophony/blob/85105f21d4e3676b7152b97106d1661c4de97359/data/rosella_kernels.npz) 的系数来自对 `spatialaudio.dll` 滤波器组响应的测量。QMF 合成核按输出相位取前 10 个时隙，保存秩 4 的奇异值分解（SVD）因子。[C++ 内置表](module/rosella_binaural_renderer/src/public_filterbank_tables.cpp) 保留了归档中六个系数数组的原始字节。

**公开资料与独立复现。** `python-reference` 分支的 [`tools/generate_rosella_kernels.py`](https://github.com/TheM14/Dekophony/blob/python-reference/tools/generate_rosella_kernels.py) 用公开资料独立构造系数。数值验证的范围限于输出系数，原实现的计算过程无法由此确定。

- QMF 分析以 MPEG-4 AAC/SBR 的 640 点原型窗为基础（ISO/IEC 14496-3/AMD1:2003 第 4.B.18.2 节）。脚本读取 [FFmpeg n7.1 的 `sbr_qmf_window_us`](https://github.com/FFmpeg/FFmpeg/blob/n7.1/libavcodec/aacsbrdata.h#L201-L364)，还原下标 384、512 处的符号，再按 v1 约定重排和缩放。
- 低频 hybrid 的 13 抽头原型与半频点调制见 [3GPP TS 26.405 / ETSI TS 126 405 第 5.2.2 节表 1](https://www.etsi.org/deliver/etsi_ts/126400_126499/126405/06.00.00_60/ts_126405v060000p.pdf#page=8)。脚本读取 [FDK AAC v2.0.3 的 `FDK_hybrid.cpp`](https://github.com/mstorsjo/fdk-aac/blob/v2.0.3/libFDK/src/FDK_hybrid.cpp#L97-L192) 中的 8 路和 4 路原型，按 v1 频带顺序构造分析和重组表。
- 10 抽头 QMF 合成采用缩放伴随 $X_0 = 256 M^\top P$，其中 $M$ 按时隙堆叠实数形式的分析响应， $P$ 指定 577 个采样的目标延迟。级联响应近似该延迟。

独立生成的三张 hybrid 表与 v1 逐字节一致。QMF 分析系数与合成因子乘积按数值误差核验，详见[双耳渲染数学模型第 8 节](module/rosella_binaural_renderer/docs/rosella-binaural-math.md#8-77-带到双耳时域波形的合成)。

## 其他公开标准来源

### AC-3 / E-AC-3 传输层与通道码表

`module/eac3_decoder/src/eac3_reader.cpp` 的 AC-3 同步帧长度表由 A/52 的
`fscod`/`frmsizecod` 比特率表换算得到（48/44.1/32 kHz 三列），E-AC-3 帧长用标准
`frmsiz` 字段；`module/joc_rebuilder/src/bitstream/joc_parser.cpp` 的 16 bit `chanmap` 位表与 A/52
`acmod` 通道序来自 **ATSC A/52 Annex E**（等同 ETSI TS 102 366 Annex E）的
Table E2.5 / `chanmap` 定义，位置命名沿用 ETSI TS 103 420 的 JOC 名称
（Lb/Rb、Tfl/Tfr）。这些表是按公开标准写的数值，不含任何第三方实现代码。

### 原生 E-AC-3 解码表

[`eac3_tables.h`](module/eac3_decoder/src/eac3_tables.h) 中的听阈和六维向量码本
取自 [ETSI TS 102 366 V1.4.1](https://www.etsi.org/deliver/etsi_ts/102300_102399/102366/01.04.01_60/ts_102366v010401p.pdf)
表 6.15 和 E.3.1 至 E.3.7，已逐项核对 [ATSC A/52:2018](https://www.atsc.org/wp-content/uploads/2015/03/A52-2018.pdf)
表 7.15 和 E4.1 至 E4.7。对数相加、帧指数策略、窗、SPX 衰减及 GAQ 系数在模块内按公式计算。

## Rosella 模型与滤波器组

用户自行提供 `.personalized_headphone` 个性化模型。本仓库不分发听者的 HRTF 或房间参数。
Captured 滤波器组的原型、旋转和混合系数
采自参考耳机渲染器的运行时缓冲区，保存在[内置系数表](module/rosella_binaural_renderer/src/captured_filterbank_tables.h)中。

## 专利说明

标准可公开获取不等于获准实施相关专利。
