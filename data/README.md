# Python 运行时表

[English](README.en.md)

本目录保存 Python 生产路径使用的静态表数据，不保存用户 HRTF。

`tables.npz` 保存 JOC 核心解码表：

```text
analysis_window                         float64[10,64]
qmf5_window                             float64[640]
joc_huff_code_coarse_generic            int64[95,2]
joc_huff_code_fine_generic              int64[191,2]
joc_huff_code_coarse_coeff_sparse       int64[95,2]
joc_huff_code_fine_coeff_sparse         int64[191,2]
joc_huff_code_5ch_pos_index_sparse      int64[4,2]
joc_huff_code_7ch_pos_index_sparse      int64[6,2]
```

`src/joc_qmf.py` 读取 QMF 表，`src/joc_decode.py` 读取 JOC Huffman 树。

## ISF 系数数据

`oamd/metadata_params.json` 提供 ISF 压缩基系数与布局描述的查表数据。
gain、size、priority、位置、divergence 与差分/细化表在代码中按公式或
固定常量计算；size 扩散核按分组等功率声像、S448 权重和幂和，在运行时从
`speaker_layouts` 的区域几何生成（20/20/8 虚拟点、20 个尺寸节点、35/4 个
位置节点）；bed 的标签、路由和参考位置也由 `speaker_layouts` 推导。

`src/oamd_params.py` 延迟解析数据文件，`src/oamd_math.py` 按固定的 float32 运算
顺序生成系数；`src/speaker_renderer.py` 把它们接到对象目标系数上。

## 双耳渲染表

`rosella_kernels.npz` 保存 `.jochrtf` 压缩渲染和个性化路径的 Public 滤波器组（bank 1）共用的 64-QMF / 77-hybrid 表。

```text
format_version                  little-endian int32[1]
qmf_analysis_coefficients       float32[64,10]
hybrid_analysis_low_kernel      float32[3,2,13,16,2]
hybrid_synthesis_indices        int16[154,4]
hybrid_synthesis_values         float32[154]
qmf_synthesis_basis             float64[64,4,128]
qmf_synthesis_taps              float64[64,10,4]
```

**归档来源。** v1 系数来自早期对 `spatialaudio.dll` 滤波器组响应的测量，详见[来源说明](../THIRD_PARTY_NOTICES.md#rosella-public-滤波器组)。加载时将 `float32` 提升为 `float64`。`src/public_filterbank.py` 校验归档和各数组的 SHA-256，哈希值、版本号和 77 个频带中心参考值共同构成 `.jochrtf` 缓存键的一部分。

**独立复现。** 在 `python-reference` 分支根目录运行 [`tools/generate_rosella_kernels.py`](../tools/generate_rosella_kernels.py)。

```sh
python tools/generate_rosella_kernels.py --public --fetch --check
```

`--public` 用 FFmpeg n7.1 和 FDK AAC v2.0.3 的公开原型生成七个成员。`--fetch` 补齐缺失的源文件，脚本按固定的 SHA-256 校验输入。只有比对步骤 `--check` 读取原归档。将 `--check` 换为 `-o public.npz` 可独立写出新文件。

**QMF 分析与合成。** 还原 `sbr_qmf_window_us` 下标 384、512 处的符号，得到 640 点窗 $c$。脚本构造分析系数 $a$ 和 10 抽头合成核 $G$，其中 $p,k=0,\ldots,63$，$\ell=0,\ldots,9$。

$$
\begin{aligned}
a_{p,\ell}&=\frac{(-1)^\ell}{128}c_{63-p+64\ell},\\
G_{k,\ell,p}&=-256\,a_{63-p,\ell}\exp\left(j\frac{\pi(k+1/2)}{128}\left[128(\ell\bmod 2)-2p-1\right]\right).
\end{aligned}
$$

将实部和虚部交错排列，得到缩放伴随 $X_0=256 M^\top P$。$M$ 按时隙堆叠经调制的实数分析响应，$P$ 指定 577 个采样的目标延迟，级联满足 $M X_0 \approx P$。脚本将核舍入到 `float32`，对每个输出相位的 $10\times128$ 矩阵用 `float64` 做截断 SVD，保留四项。全链延迟为 $577+6\times64=961$ 个采样。

**Hybrid 分析与重组。** 按 [ETSI TS 126 405 第 5.2.2 节表 1](https://www.etsi.org/deliver/etsi_ts/126400_126499/126405/06.00.00_60/ts_126405v060000p.pdf#page=8) 的 13 抽头原型，将最低三个 QMF 带分成 $8+4+4$ 个子带。对于 $Q\in\lbrace8,4\rbrace$，先做半个频点的预旋转并舍入到 `float32`，再做整数频点调制。合成时，按 v1 频带顺序对每组 $C_p$ 的负频率分量取共轭后求和，高频带直接映射。

$$
\begin{aligned}
H_q[n]&=g_Q[n]\exp\left(j\frac{2\pi}{Q}(q+\tfrac{1}{2})(n-6)\right),\quad n=0,\ldots,12,\\
Y_p&=\sum_{q\in C_p}(\Re X_q+j\,s_q\Im X_q),\quad s_q\in\lbrace-1,1\rbrace,\quad p=0,1,2,\\
Y_{3+b}&=X_{16+b},\quad b=0,\ldots,60.
\end{aligned}
$$

**与 v1 比对。** `format_version` 和三个 `hybrid_*` 数组的内容逐字节一致。QMF 分析系数的最大绝对误差约为 `4.66e-10`，合成矩阵 `taps @ basis` 的最大绝对误差约为 `2.39e-7`。SVD 基向量的符号不唯一，核验以因子乘积为准。单独的因子和整个 NPZ 文件均不保证逐字节一致。

### 11-tap Rosella 滤波器组

`rosella_captured_kernels.npz` 保存 `--rosella-filterbank 2` 使用的滤波器组：

```text
format_version                  little-endian int32[1]
qmf_prototype                   float32[64,10]
rotation                        complex64[64]
hybrid                          complex64[22]
```

表值载入后提升为 float64/complex128；全链 latency 为 448 samples（公开版为 961）。
文件不含个性化 HRTF 或 room 调参。

标准可公开获取不等于获准实施相关专利。

`.jochrtf` 是可删除、可从 SOFA 重建的 JOC compiled HRTF cache。cache 含有源 HRTF 的变换数据，仍受源 SOFA/HRTF
数据集的许可与再分发限制约束。
