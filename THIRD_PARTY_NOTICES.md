# Third-party notices / 第三方通知

本文件记录 64-QMF / 77-hybrid 滤波器组表（`module/rosella_binaural_renderer/src/public_filterbank_tables.cpp`、
`module/joc_rebuilder/src/qmf_tables.h`）与 JOC Huffman 表（`module/joc_rebuilder/src/bitstream/joc_huffman_tables.h`）
的公开标准来源，以及 HRTF 数据与专利的边界说明。

## 公开标准来源

64-QMF → 77-hybrid 结构与 13-tap 低带 prototype 定义于
[3GPP TS 26.405 / ETSI TS 126 405](https://www.etsi.org/deliver/etsi_ts/126400_126499/126405/06.00.00_60/ts_126405v060000p.pdf)
第 5.2.2 节（Table 1 的 $Q=8$ / $Q=4$ 系数，delay 6）：

$$
G_q^p[n] = g^p[n] \cdot \exp\Bigl(j\thinspace\frac{2\pi}{Q^p}\bigl(q + \tfrac{1}{2}\bigr)(n - 6)\Bigr)
$$

64-band QMF analysis 即 ISO/IEC 14496-3/AMD1:2003 第 4.B.18.2 节的 MPEG-4
AAC/SBR 64 complex QMF bank；打包的 $64 \times 10$ 表是公开 640-tap prototype 的多相重排：

$$
A_{r,t} = \frac{(-1)^t}{128}\thinspace c_{63 - r + 64t}
$$

QMF synthesis 表为 analysis 多相矩阵 $\mathbf{A}$ 的因果左逆
$\mathbf{A}\mathbf{W} = \mathbf{P}$（ $\mathbf{P}$ 为 577-sample 延迟置换；
全链 $961 = 577 + 6 \times 64$），rank-4 分解存储：

$$
W_{b,l} = \sum_{r=1}^{4} t_{b,l,r}\thinspace\mathbf{b}_{b,r}^{\top}
$$

hybrid synthesis 表为 77→64 重组：高频带恒等 $Y_{3+b} = X_{16+b}$，低频带：

$$
Y_p = \sum_{q \in C_p}\Bigl(\mathrm{Re}\thinspace X_q + j\thinspace s_q\thinspace\mathrm{Im}\thinspace X_q\Bigr), \qquad s_q \in \lbrace \pm 1 \rbrace
$$

相同数值可在 FFmpeg（`aacps_tablegen.h`、`aacsbrdata.h`）等公开实现中查到。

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
表 7.15 和 E4.1 至 E4.7。[提取及校验工具](module/eac3_decoder/tests/check_tables.py)
只在制表或测试时使用。对数相加、帧指数策略、窗、SPX 衰减及 GAQ 系数在模块内按公式计算。

## Rosella 模型与滤波器组

用户自行提供 `.personalized_headphone` 个性化模型。本仓库不分发听者的 HRTF 或房间参数。
上述公开原型说明对应 Public 滤波器组。Captured 滤波器组的原型、旋转和混合系数
采自参考耳机渲染器的运行时缓冲区，保存在[内置系数表](module/rosella_binaural_renderer/src/captured_filterbank_tables.h)中。

## 专利说明

标准可公开获取不等于获准实施相关专利。
