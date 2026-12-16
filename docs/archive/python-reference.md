# Python Reference 归档

[项目主页](../../README.md) · [当前组件](../../module/README.md) · [现行数学说明](../math.md)

Python 参考实现已停止主动同步。历史源码、数学说明、运行时表及其来源说明保存在独立的 Git 历史中。当前框架的构建、运行和测试均不读取该分支。

| 归档项 | 标识 |
|---|---|
| 参考分支 | `python-reference` |
| 固定提交 | `faf8f5e58f2d514c6a7b6d2dfdd655751ac5432e` |
| Git 树 | `3a1614ceca81dd391c4c067372c13c1e4eba7c04` |
| 内容 | 58 个文件，含 `LICENSE`、`THIRD_PARTY_NOTICES.md`、`docs/`、`src/`、`data/` 和原始入口 |

固定版本包含 2026 年 12 月的 JOC QMF 缩放与渲染状态修订，亦保留多声道 PCM 输入、OAMD 属性及布局表。它比 `4aef8db` 晚 11 次提交。查阅时用上表中的提交号确认版本，本地的远程跟踪引用可能停在较早的版本。

## 查阅与恢复

在含上述提交的仓库中，可直接查看单个文件，或把当时的完整目录导出到 ZIP。以下命令不切换工作分支。浅克隆或仅含主分支的副本可能没有该对象，先用第一条命令确认。

```sh
git show --no-patch --format="%H %T" faf8f5e58f2d514c6a7b6d2dfdd655751ac5432e
git show faf8f5e58f2d514c6a7b6d2dfdd655751ac5432e:src/joc_qmf.py
git -c core.autocrlf=false -c core.eol=lf archive --format=zip --prefix=python-reference-faf8f5e/ -o python-reference-faf8f5e.zip faf8f5e58f2d514c6a7b6d2dfdd655751ac5432e
```

首条命令的第二列应与表中的树标识相同。归档时保留原目录，以便按旧文档中的文件名查阅。Git 树标识用于核对文件内容，ZIP 外壳的字节可能随工具版本变化。

如需脱离原仓库保留完整演进过程，在 `python-reference` 指向表中提交的仓库内执行以下命令。创建的 Git bundle 含该版本可达的全部 48 次提交。最后一条命令从本地文件恢复到独立目录。

```sh
git bundle create python-reference-faf8f5e.bundle refs/heads/python-reference
git bundle verify python-reference-faf8f5e.bundle
git clone -b python-reference python-reference-faf8f5e.bundle python-reference-history
```

## 值得对照的实现

| 研究问题 | 归档中的位置 | 当前入口 |
|---|---|---|
| 如何从元数据解出矩阵，并在时频平面应用系数 | `src/joc_decode.py`、`src/joc_qmf.py` 的 `interp_matrix`、`qmf_analysis_step` 和 `surround_post_frame` | [对象重建数学](../../module/joc_rebuilder/docs/joc-rebuilder-math.md) |
| 坐标、对象块和轨迹如何展开 | `src/oamd_bits.py`、`src/oamd_tracks.py` | [OAMD](../../module/oamd/README.md) 与[对象帧](../object-audio.md) |
| 多声道 PCM 如何转为固定位置对象 | `src/multichannel_binaural.py` 的 `object_positions` 与 `pcm_to_objects` | [PCM 映射](../../module/multichannel_pcm/docs/multichannel-pcm-math.md) |
| 如何处理对象尺寸、Bed 路由和 ISF | `src/oamd_math.py`、`src/bed_layout.py`、`data/oamd/metadata_params.json` | [扬声器数学](../../module/dolby_equal_power_speaker_renderer/docs/dolby-equal-power-speaker-renderer-math.md) |
| 声像分配、校准与环绕下混如何组合 | `src/speaker_renderer.py`、`src/trim_balance.py`、`src/speaker_layouts.py` | [杜比等功率渲染](../../module/dolby_equal_power_speaker_renderer/README.md) |
| 滤波器组、直达声与房间响应如何组合 | `src/public_filterbank.py`、`src/rosella_captured_filterbank.py`、`src/rosella_direct.py`、`src/rosella_room.py` | [Rosella 数学](../../module/rosella_binaural_renderer/docs/rosella-binaural-math.md) |
| ADM 音频轨和元数据如何配对 | `src/adm_assemble.py`、`src/adm_serializer.py`、`src/adm_validate.py` | [母版导出](../../module/atmos_master_exporter/docs/object-export.md) |
| 历史数组的含义、形状及来源 | `data/README.md`、`data/*.npz`、`THIRD_PARTY_NOTICES.md` | [当前表和资源说明](../../THIRD_PARTY_NOTICES.md) |

## 对照边界

旧版默认 7.1.2 Bed，现行 ADM BWF 默认 5.1，DAMF 默认 0.1。比较 ADM 轨道时先显式选择相同布局，并核对母版峰值保护是否触发。旧版保留的 `.jochrtf` 路径、Python 命令行参数及元数据旁文件仅供历史研究。当前双耳实现使用用户提供的 `.personalized_headphone` 模型。

研究历史差异时，记录所用提交、PCM 声道顺序、增益、帧起点与延迟基准。参考实现与现行模块有不同的更新历史，当前行为以对应模块的接口、实现和回归用例为准。
