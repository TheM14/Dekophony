# Third-party notices / 第三方通知

本文件记录 `data/rosella_kernels.npz`（`src/public_filterbank.py` 使用的滤波器组表）
的来源，以及 HRTF 数据与专利的边界说明。

## Rosella Public 滤波器组

**历史来源。** 项目早期记录显示，[v1 归档 `data/rosella_kernels.npz`](https://github.com/TheM14/Dekophony/blob/85105f21d4e3676b7152b97106d1661c4de97359/data/rosella_kernels.npz) 的系数来自对 `spatialaudio.dll` 滤波器组响应的测量。QMF 合成核按输出相位取前 10 个时隙，保存秩 4 的奇异值分解（SVD）因子。

**公开资料与独立复现。** `python-reference` 分支的 [`tools/generate_rosella_kernels.py`](tools/generate_rosella_kernels.py) 用公开资料独立构造系数。数值验证的范围限于输出系数，原实现的计算过程无法由此确定。

- QMF 分析以 MPEG-4 AAC/SBR 的 640 点原型窗为基础（ISO/IEC 14496-3/AMD1:2003 第 4.B.18.2 节）。脚本读取 [FFmpeg n7.1 的 `sbr_qmf_window_us`](https://github.com/FFmpeg/FFmpeg/blob/n7.1/libavcodec/aacsbrdata.h#L201-L364)，还原下标 384、512 处的符号，再按 v1 约定重排和缩放。
- 低频 hybrid 的 13 抽头原型与半频点调制见 [3GPP TS 26.405 / ETSI TS 126 405 第 5.2.2 节表 1](https://www.etsi.org/deliver/etsi_ts/126400_126499/126405/06.00.00_60/ts_126405v060000p.pdf#page=8)。脚本读取 [FDK AAC v2.0.3 的 `FDK_hybrid.cpp`](https://github.com/mstorsjo/fdk-aac/blob/v2.0.3/libFDK/src/FDK_hybrid.cpp#L97-L192) 中的 8 路和 4 路原型，按 v1 频带顺序构造分析和重组表。
- 10 抽头 QMF 合成采用缩放伴随 $X_0 = 256 M^\top P$，其中 $M$ 按时隙堆叠实数形式的分析响应，$P$ 指定 577 个采样的目标延迟。级联响应近似该延迟。

独立生成的三张 hybrid 表与 v1 逐字节一致。QMF 分析系数与合成因子乘积按数值误差核验，详见[数据说明](data/README.md#双耳渲染表)。

## HRTF 数据与 `.jochrtf`

`.jochrtf` 含有特定源 SOFA/HRTF 数据集的变换系数与 delay；其使用、复制与再分发
仍受源数据集许可约束，权限不明确时应作为私有 cache 保存。

## 专利说明

标准可公开获取不等于获准实施相关专利。
