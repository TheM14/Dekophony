# 对象音频数据模型

[模块与扩展](../module/README.md) · [C++ 头文件](../include/dekophony/object_audio.h) · [跨共享库的 C ABI](object-audio-abi.md) · [JOC 重建](../module/joc_rebuilder/docs/joc-rebuilder.md) · [重建数学](../module/joc_rebuilder/docs/joc-rebuilder-math.md) · [多声道 PCM 输入](../module/multichannel_pcm/docs/multichannel-pcm.md) · [Dolby Equal-Power Speaker Renderer](../module/dolby_equal_power_speaker_renderer/docs/dolby-equal-power-speaker-renderer.md)

一帧 `dekophony::audio::ObjectAudioFrame` 同时携带声音和对声音的描述。例如，一段脚步声只需一列随时间变化的振幅，另附“从左移到右”的位置和持续时间。此处还没有选定听音设备。存储采用值语义，PCM、声明和各个时间块都由帧拥有。拷贝会复制数据，可以移动移交所有权。`plane` 返回借用指针，修改、移动或销毁帧后要重新获取。

## 声音和时钟

| 字段 | 含义与缺省值 |
|---|---|
| `sample_rate` | 每秒每声道采样数，目前固定为 48000。 |
| `pts_samples` | 帧首采样相对节目起点的编号，第一帧为 0，下一帧加上本帧 `frame_samples`。 |
| `frame_samples` | 每个平面的长度，默认 1536。多声道 PCM 末帧保留实际长度，扬声器组件按实际长度输出，C 流的完整对象帧同样保留实际长度。多声道 PCM 直连渲染和固定 16 平面输出按 1536 点补齐。 |
| `object_count` | 非 LFE 的 PCM 槽数 $M$，默认 0。JOC 重建器固定输出 15 个槽，多声道 PCM 源按布局输出 2、5 或 7 个槽。 |
| `pcm_planar` | 必填，共 $(M+1)N$ 个 float32，$N$ 为 `frame_samples`。平面 $i$ 的第 $n$ 点位于 $iN+n$。 |
| `metadata` | 可选 `Scene`。缺席表示本帧没有新场景，沿用已有状态。首次出现前各端的行为见下表。 |
| `outer_offset` | 本帧外层元数据的采样偏移，默认 0。当前重建器写入 ID11 的外层偏移。 |
| `object_delay_samples` | 供使用方调度元数据的补偿，普通自建帧默认 0，JOC 输出默认 1473。这个数没有加进 PTS。 |

平面 0 固定留给 LFE，没有 LFE 时写零。平面 $1\ldots M$ 是全频段对象，顺序为下面定义的非 LFE 声明顺序。`plane(i)` 用平面号，零基对象号 $o$ 要取 `plane(o + 1)`。无效平面返回空指针。`valid()` 检查基本形状、采样率、块数和向量长度，不判断样本是否有限、内容是否对齐或空间属性是否合法。`--keep-raw` 文件在写盘时才变成交错顺序。[母版导出](../module/atmos_master_exporter/docs/object-export.md)在写文件时才根据 Bed 布局决定轨数。ADM BWF 默认 5.1，DAMF 默认 0.1。内存平面数始终不受选择影响。

## 声明与平面的对应关系

`Scene::objects` 按节目声明顺序存放，`Scene::object_count` 必须等于它的长度。此数**可以不同于 PCM 槽数**。对象类型 `ObjectKind` 有固定声道 `kBed`、由节目指定中间空间格式的 `kIsf` 和带显式位置的 `kDynamic`。每一项的 `blocks` 都要和 `Scene::blocks` 等长，不能删除不活动的对象来压缩编号。

`ProgramState` 保存节目的类型标记、各类声明数量、`isf_idx`、`bed_labels`、掩码及原始分配标记。`bed_labels` 使用 `BedChannel` 枚举，按声明顺序保留 LFE 和 LFE2。固定 Bed 的方位由标签确定。动态对象专用节目仍可在首项附带一个 LFE。`num_dynamic_objects` 和 `isf_idx` 的 −1 表示没有相应声明。空间位置或轨道对应关系应使用已展开的标签，避免把原始掩码的位顺序当作平面顺序。

调用 `audio::object_indices(scene)` 得到非 LFE 声明下标表。它跳过标成 LFE、LFE2 的 Bed 项，没有对应标签时，若 `dynamic_object_only` 和 `lfe_present` 均为真，首项声明为 `kBed` 也按 LFE 处理。单纯的动态对象列表不需要伪造一个 LFE 声明。举例说，表中有 L、R、C、LFE、动态甲、动态乙六项，那么下标表是 `[0,1,2,4,5]`。动态甲位于 `objects[4]`，使用 `plane(4)`。LFE 只有共享的平面 0，LFE2 不产生第二个独立低频平面。

只在表和 PCM 都有对应项的范围内配对。多出的声明依然保存在元数据里，不凭空生成额外声音。多出的 JOC 槽不移动，未被矩阵激活的槽可能还有合成滤波器的短暂尾声。公共数据结构可以存储任意数量的对象槽。杜比等功率扬声器渲染器和 [Rosella Binaural Renderer](../module/rosella_binaural_renderer/docs/rosella-binaural.md) 按实际平面数取样，Rosella 要求同一节目中的平面数保持不变。现有 JOC 重建内核、母版导出和 `PCM_OBJECTS16` 兼容入口仍按 15 个对象槽工作。

## 时间块

`Scene::block_count` 必须等于 `blocks.size()`。位置更新可含多个目标块。第 $i$ 个声明、第 $b$ 个块的完整目标状态为 `objects[i].blocks[b].render`。时间取自共享的 `blocks[b]`。

### 输入事件与消费时刻

所有时间均以每声道的采样数计。用 $P$ 表示 `pts_samples`，$W$ 表示 `outer_offset`，$E$ 表示 `Scene::sample_offset`，$U_b$ 表示 `blocks[b].block_offset_samples`。[OAMD 解析器](../module/oamd/src/oamd_parser.cpp)把块偏移因子 $k_b$ 还原为 $U_b=E+32k_b$。由此得到原始事件时刻 $t_b=P+W+U_b$。自建场景可以令 $W=E=0$，直接用 $U_b$ 给出帧内相对时刻。

`ramp_duration_samples` 是从前一状态到目标的过渡长度，0 表示立即切换。`Scene::ramp_duration_samples` 仅镜像第一块。过渡可以延续到下一帧。`object_delay_samples` 记为 $D$，用来把事件对齐到对应的声音。生产者保留原始时间，消费端才加补偿。切勿把 $D$ 同时加到 PTS 和事件上。

[32 点网格](../core/foundation/metadata_timing.h)按节目起点划分。将整数采样号写成 $t=32a+r$，其中 $a$ 为整数，$0\le r<32$。余数从 0 到 16 时取左边界，17 到 31 时取右边界，故对齐算子为

$$
A(t)=32\left\lfloor\frac{t+15}{32}\right\rfloor .
$$

下表针对当前实现中动态对象的位置更新。首个状态的建立与后续目标调度需要分开看。

| 消费端 | 首状态与后续更新 |
|---|---|
| [Rosella](../module/rosella_binaural_renderer/docs/rosella-binaural.md) | 首状态回填到 0，开始处理后才首次收到场景会报错。后续逐块用 $A(t_b+D)$。要求 $W\ge0$。 |
| [DAMF](../module/atmos_master_exporter/docs/object-export.md) | 首快照从 0 开始。后续逐块取 $\max(0,A(t_b+D))$，按属性变化写事件。 |
| [ADM BWF](../module/atmos_master_exporter/docs/object-export.md) | 首状态从 0 开始，后续每帧只取第一块，使用 $A(t_0+D)$。 |
| [杜比等功率扬声器](../module/dolby_equal_power_speaker_renderer/docs/dolby-equal-power-speaker-renderer.md) | 首个目标前仅直通布局所含的 LFE。目标使用 $A(P+D_s+E+U_b)$，其中 $D_s$ 默认取 $D$，可由 `metadata_offset` 替换。帧尾仍未到达的目标按顺序写入斜坡状态。 |

例如某次**后续**更新取 $P=1536$、$W=20$、$E=4$、$k_0=0$，于是 $U_0=4$，$t_0=1560$。若 $D_s=D=1473$，Rosella 与两种导出格式的目标起点为 $A(3033)=3040$。扬声器沿用历史规则，忽略 $W$ 并再次计入 $E$，得到 $A(3017)=3008$。相差的 32 点来自事件调度，平面里的 PCM 完全相同。生成端应保留各字段的原义。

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

### 房间坐标与输出坐标

Q15 以 $1/32768$ 为单位，正端饱和到 32767。写 $u=q_x/32768$、$v=q_y/32768$、$w=q_z/32768$。$u$ 由左向右增大，$v$ 由前向后增大，$w$ 向上为正。扬声器定位从这组房间坐标出发，Warp 1 拉伸的是由前向后的轴 $v$。下游的坐标变换均不回写场景。

ADM、DAMF 和 Rosella 的动态位置共用[格点映射](../core/foundation/geometry.h)。为使 32767 精确落到正端点，定义 $R_m(q)=\operatorname{round}(mq/32767)/m$，其中 $m$ 为等分数，按默认浮点环境舍入到最近整数。水平方向先用 62 等分确定位置，随后将原点移到中央并反转前后轴，高度用 15 等分。对合法输入有

$$
(x,y,z)=\bigl(2R_{62}(q_x)-1,\ 1-2R_{62}(q_y),\ R_{15}(q_z^\ast)\bigr).
$$

这里正方向依次为右、前、上。禁用高度时 $q_z^\ast=0$。启用时 DAMF 保留有符号高度，ADM 与 Rosella 动态位置取 $q_z^\ast=\max(0,q_z)$。例如缺省的 $(16384,0,0)$ 对应 $(0,1,0)$，即正前方。该格点映射只适用于相应消费端，不能用 32767 替换 Q15 的定点比例。

`gain_q` 是独立于 PCM 的对象增益。扬声器将它乘入混音系数，母版将可表达的属性写成元数据。当前 Rosella 使用位置轨迹，未把 `gain_q` 乘入波形，非活动更新只保持位置。若要所有输出都听到某段静音，生成端应同时提供静音 PCM。

`Scene::has_trim` 为真时 `ProgramTrim` 带有 `warp_mode`、`global_trim_mode`、9 个配置记录及按声明编号保存的旁路标志。每条记录区分缺席、默认、禁用、显式四态。`presence` 从低位到高位依次选择中置、环绕、高度衰减（dB），上层和听音层的前后平衡（无量纲）。`disable_per_object` 沿用原有 16 个标志的容量，不能拿更大的声明编号索引。没有新 trim 时沿用先前设置。`size_mismatch` 是元素长度诊断，不参与定位。

## 自行产生一帧

```cpp
#include "dekophony/object_audio.h"

dekophony::audio::ObjectAudioFrame example() {
    dekophony::audio::ObjectAudioFrame a;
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
