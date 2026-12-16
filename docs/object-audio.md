# 对象音频数据模型

[模块与扩展](../module/README.md) · [公共头文件](../include/joc/object_audio.h) · [JOC 重建](../module/joc_rebuilder/docs/joc-rebuilder.md) · [重建数学](../module/joc_rebuilder/docs/joc-rebuilder-math.md) · [多声道 PCM 输入](../module/multichannel_pcm/docs/multichannel-pcm.md) · [Dolby Equal-Power Speaker Renderer](../module/dolby_equal_power_speaker_renderer/docs/dolby-equal-power-speaker-renderer.md)

一帧 `joc::audio::ObjectAudioFrame` 同时携带声音和对声音的描述。例如，一段脚步声只需一列随时间变化的振幅，另附“从左移到右”的位置和持续时间。此处还没有选定听音设备。存储采用值语义，PCM、声明和各个时间块都由帧拥有。拷贝会复制数据，可以移动移交所有权。`plane` 返回借用指针，修改、移动或销毁帧后要重新获取。

## 声音和时钟

| 字段 | 含义与缺省值 |
|---|---|
| `sample_rate` | 每秒每声道采样数，目前固定为 48000。 |
| `pts_samples` | 帧首采样相对节目起点的编号，第一帧为 0，下一帧加上本帧 `frame_samples`。 |
| `frame_samples` | 每个平面的长度，默认 1536。多声道 PCM 末帧保留实际长度，扬声器组件按实际长度输出，C 流适配层保留 1536 点的接口约定。 |
| `object_count` | 非 LFE 的 PCM 槽数 $M$，默认 0。JOC 重建器固定输出 15 个槽，多声道 PCM 源按布局输出 2、5 或 7 个槽。 |
| `pcm_planar` | 必填，共 $(M+1)N$ 个 float32，$N$ 为 `frame_samples`。平面 $i$ 的第 $n$ 点位于 $iN+n$。 |
| `metadata` | 可选 `Scene`。没有更新时延续现有状态，不能重置位置、正在进行的斜坡或 trim。 |
| `outer_offset` | 本帧外层元数据的采样偏移，默认 0。当前重建器写入 ID11 的外层偏移。 |
| `object_delay_samples` | 供使用方调度元数据的补偿，普通自建帧默认 0，JOC 输出默认 1473。这个数没有加进 PTS。 |

平面 0 固定留给 LFE，没有 LFE 时写零。平面 $1\ldots M$ 是全频段对象，顺序为下面定义的非 LFE 声明顺序。`plane(i)` 用平面号，零基对象号 $o$ 要取 `plane(o + 1)`。无效平面返回空指针。`valid()` 检查基本形状、采样率、块数和向量长度，不判断样本是否有限、内容是否对齐或空间属性是否合法。`--keep-raw` 文件在写盘时才变成交错顺序。[母版导出](../module/atmos_master_exporter/docs/object-export.md)在写文件时才根据 Bed 布局决定轨数。ADM BWF 默认 5.1，DAMF 默认 0.1。内存平面数始终不受选择影响。

## 声明与平面的对应关系

`Scene::objects` 按节目声明顺序存放，`Scene::object_count` 必须等于它的长度。此数**可以不同于 PCM 槽数**。对象类型 `ObjectKind` 有固定声道 `kBed`、由节目指定中间空间格式的 `kIsf` 和带显式位置的 `kDynamic`。每一项的 `blocks` 都要和 `Scene::blocks` 等长，不能删除不活动的对象来压缩编号。

`ProgramState` 保存节目的类型标记、各类声明数量、`isf_idx`、`bed_labels`、掩码及原始分配标记。`bed_labels` 使用 `BedChannel` 枚举，按声明顺序保留 LFE 和 LFE2。固定 Bed 的方位由标签确定。动态对象专用节目仍可在首项附带一个 LFE。`num_dynamic_objects` 和 `isf_idx` 的 −1 表示没有相应声明。空间位置或轨道对应关系应使用已展开的标签，避免把原始掩码的位顺序当作平面顺序。

调用 `audio::object_indices(scene)` 得到非 LFE 声明下标表。它跳过标成 LFE、LFE2 的 Bed 项，也处理动态节目首项的 LFE 标记。单纯的动态对象列表不需要伪造一个 LFE 声明。举例说，表中有 L、R、C、LFE、动态甲、动态乙六项，那么下标表是 `[0,1,2,4,5]`。动态甲位于 `objects[4]`，使用 `plane(4)`。LFE 只有共享的平面 0，LFE2 不产生第二个独立低频平面。

只在表和 PCM 都有对应项的范围内配对。多出的声明依然保存在元数据里，不凭空生成额外声音。多出的 JOC 槽不移动，未被矩阵激活的槽可能还有合成滤波器的短暂尾声。公共数据结构可以存储任意数量的对象槽。杜比等功率扬声器渲染器和 [Rosella Binaural Renderer](../module/rosella_binaural_renderer/docs/rosella-binaural.md) 按实际平面数取样。现有 JOC 重建内核、母版导出和 `PCM_OBJECTS16` 兼容入口仍按 15 个对象槽工作。

## 时间块

`Scene::block_count` 必须等于 `blocks.size()`。位置更新可含多个目标块。第 $i$ 个声明、第 $b$ 个块的完整目标状态为 `objects[i].blocks[b].render`。时间取自共享的 `blocks[b]`。

- `block_offset_samples` 已经含元素偏移 `Scene::sample_offset`。原始事件采样号等于 `pts_samples + outer_offset + block_offset_samples`。请勿再加一次元素偏移。
- `ramp_duration_samples` 是从前一状态过渡到目标的时长，0 表示立刻切换。`Scene::ramp_duration_samples` 仅镜像第一块。块可跨越帧边界。
- 例如帧首 1536，外层 8，元素 16，块偏移因子 2。块内存的是 $16+32\times2=80$，事件在 1624。加 1473 后为 3097，按原有 32 点网格就近对齐得到 3104。等距时取较早点。Rebuilder 保留原始时间，网格对齐由使用方执行。
- DAMF 与 Rosella Binaural Renderer 的时间线可使用多个块。现有 ADM 轨迹读取每次更新的第一块。不能将已经带补偿的时间再当作原事件输入。
- [杜比等功率扬声器渲染的调度](../module/dolby_equal_power_speaker_renderer/docs/dolby-equal-power-speaker-renderer-math.md)保留历史行为，使用独立偏移，加上 `Scene::sample_offset` 和 `block_offset_samples`，忽略 `outer_offset`。该路径实际计入两次元素偏移。公共帧仍按上面的原始事件约定填写。

## 对象属性

下面列出直接构造 `ObjectRenderState{}` 时的值。实际载荷明确给出的零值仍是零，不能用缺省值替换它。ID11 的差分和继承在解析时已经展开。

| 属性 | 含义 | 自建对象缺省 |
|---|---|---|
| `kind`，位于声明上 | Bed、ISF 或动态对象 | 动态 |
| `not_active` | 真时对象不活动，仍保留索引 | false |
| `gain_q` | Q12 幅度，除以 4096 得线性增益 | 4096 |
| `priority_q` | 默认码 32767，显式优先级为 5 位值乘 1024 | 32767 |
| `qx, qy, qz` | 房间坐标，前两轴 0 到 32767，高度 −32767 到 32767 | 16384, 0, 0 |
| `enable_elevation` | 是否启用高度，禁用时仍保留数据 | true |
| `zone_idx, snap` | 区域控制编号、是否吸附扬声器 | 0, false |
| `size_mode, size_q[3]` | 0 点、1 各轴相同、2 按轴，宽深高三轴使用 Q15 | 0，全零 |
| `divergence_q` | 发散宽度，Q15 | 0 |

Q15 的比例单位是 $1/32768$，正端点饱和到 32767。`qx` 向右增大，`qy` 由前向后增大，`qz` 向上为正。近似理解成归一化房间坐标 $(2q_x/32768-1,1-2q_y/32768,q_z/32768)$ 即可。这里保存精确整数，避免坐标往返量化。原有 ADM 路径会把水平轴重新量化到 62 格、高度量化到 15 格，并在位置更新时把禁用或负高度按零处理。这些消费规则不回写本模型。

`Scene::has_trim` 为真时 `ProgramTrim` 带有 `warp_mode`、`global_trim_mode`、9 个配置记录及按声明编号保存的旁路标志。每条记录区分缺席、默认、禁用、显式四态。`presence` 从低位到高位依次选择中置、环绕、高度衰减（dB），上层和听音层的前后平衡（无量纲）。`disable_per_object` 沿用原有 16 个标志的容量，不能拿更大的声明编号索引。没有新 trim 时沿用先前设置。`size_mismatch` 是元素长度诊断，不参与定位。

## 自行产生一帧

```cpp
#include "joc/object_audio.h"

joc::audio::ObjectAudioFrame example() {
    joc::audio::ObjectAudioFrame a;
    a.object_count = 1;
    a.pcm_planar.resize(2 * a.frame_samples, 0.0f);
    a.pcm_planar[a.frame_samples] = 0.25f;  // 对象平面的第一个采样
    auto& s = a.metadata.emplace();
    s.program.content_dynamic = true;
    s.program.num_dynamic_objects = 1;
    s.object_count = s.block_count = 1;
    s.blocks.push_back({0, 0});
    s.objects.resize(1);
    s.objects[0].blocks.resize(1);  // 前方中央，单位增益
    return a;
}
```

这个例子用于展示数据模型。接入当前固定 16 平面的兼容入口时须提供规定数量的平面。
