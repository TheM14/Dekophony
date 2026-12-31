# 对象音频数据模型

[English reference](object-audio.en.md) · [模块与扩展](../module/README.md) · [C++ 头文件](../include/dekophony/object_audio.h) · [跨共享库的 C ABI](object-audio-abi.md) · [JOC 重建](../module/joc_rebuilder/README.md#输入和输出) · [重建数学](../module/joc_rebuilder/docs/joc-rebuilder-math.md) · [多声道 PCM 输入](../module/multichannel_pcm/README.md#输入配置) · [Dolby Equal-Power Speaker Renderer](../module/dolby_equal_power_speaker_renderer/README.md#输出与声道顺序)

一帧 `dekophony::audio::ObjectAudioFrame` 同时携带各声源的时域波形及其空间与渲染元数据，与目标播放设备解耦。该类型采用值语义，由帧对象独占管理 PCM、场景声明及全部时间块；拷贝执行深复制，移动转移所有权。`plane(i)` 返回指向内部缓冲区的借用指针，修改、移动或销毁帧对象后须重新获取。

## 对象帧字段与采样时钟

| 字段 | 含义与缺省值 |
|---|---|
| `sample_rate` | 每秒每声道采样数，目前固定为 48000。 |
| `pts_samples` | 帧首采样相对节目起点的编号，第一帧为 0，下一帧加上本帧 `frame_samples`。 |
| `frame_samples` | 每个平面的长度，默认 1536。多声道 PCM 末帧保留实际长度，扬声器组件按实际长度输出，C 流的完整对象帧同样保留实际长度。多声道 PCM 直连渲染和固定 16 平面输出按 1536 点补齐。 |
| `object_count` | 非 LFE 的 PCM 槽数 $M$，默认 0。JOC 重建器固定输出 15 个槽，多声道 PCM 源按布局输出 2、5 或 7 个槽。 |
| `pcm_planar` | 必填，共 $(M+1)N$ 个 float32， $N$ 为 `frame_samples`。平面 $i$ 的第 $n$ 点位于 $iN+n$。 |
| `metadata` | 可选 `Scene`。缺席表示本帧没有新场景，沿用已有状态。首次出现前各端的行为见下表。 |
| `outer_offset` | 本帧外层元数据的采样偏移，默认 0。当前重建器写入 ID11 的外层偏移。 |
| `object_delay_samples` | 供使用方调度元数据的补偿，普通自建帧默认 0，JOC 输出默认 1473。这个数没有加进 PTS。 |

平面 0 固定留给 LFE，没有 LFE 时写零。平面 $1\ldots M$ 是全频段对象，顺序为下面定义的非 LFE 声明顺序。`plane(i)` 用平面号，零基对象号 $o$ 要取 `plane(o + 1)`。无效平面返回空指针。`valid()` 检查基本形状、采样率、块数、向量长度及双耳模式码，不判断样本是否有限、内容是否对齐或空间属性是否合法。`--keep-raw` 文件在写盘时才变成交错顺序。[母版导出](../module/atmos_master_exporter/docs/object-export.md)在写文件时才根据 Bed 布局和各对象使用的双耳模式决定轨数。内存平面数始终不受选择影响。

## 声明与平面的对应关系

`Scene::objects` 按节目声明顺序存放，`Scene::object_count` 必须等于它的长度。此数**可以不同于 PCM 槽数**。对象类型 `ObjectKind` 有固定声道 `kBed`、由节目指定中间空间格式的 `kIsf` 和带显式位置的 `kDynamic`。每一项的 `blocks` 都要和 `Scene::blocks` 等长，不能删除不活动的对象来压缩编号。

`ProgramState` 保存节目的类型标记、各类声明数量、`isf_idx`、`bed_labels`、掩码及原始分配标记。`bed_labels` 使用 `BedChannel` 枚举，按声明顺序保留 LFE 和 LFE2。固定 Bed 的方位由标签确定。动态对象专用节目仍可在首项附带一个 LFE。`num_dynamic_objects` 和 `isf_idx` 的 −1 表示没有相应声明。空间位置或轨道对应关系应使用已展开的标签，避免把原始掩码的位顺序当作平面顺序。

调用 `audio::object_indices(scene)` 可获取非 LFE 声明下标列表。该函数跳过标签为 LFE 或 LFE2 的 Bed 项；在无对应标签时，若 `dynamic_object_only` 与 `lfe_present` 同时为真，首项 `kBed` 声明亦按 LFE 处理。纯动态对象列表无需构造虚拟 LFE 声明。例如，声明依次为 L、R、C、LFE 及两路动态对象（下标 4、5）时，返回的下标列表为 `[0, 1, 2, 4, 5]`，其中首个动态对象位于 `objects[4]` 并对应 `plane(4)`。LFE 与 LFE2 共享平面 0，不另建独立低频平面。

只在表和 PCM 都有对应项的范围内配对。多出的声明依然保存在元数据里，不凭空生成额外声音。多出的 JOC 槽不移动，未被矩阵激活的槽可能还有合成滤波器的短暂尾声。公共数据结构可以存储任意数量的对象槽。杜比等功率扬声器渲染器和 [Rosella Binaural Renderer](../module/rosella_binaural_renderer/README.md#输入帧与元数据) 按实际平面数取样，Rosella 要求同一节目中的平面数保持不变。[母版导出器](../module/atmos_master_exporter/README.md)按首个有效帧确定对象槽数，分轨后每份母版最多支持 118 条对象轨。JOC 重建内核和 `PCM_OBJECTS16` 兼容入口仍按 15 个对象槽工作。

## 时间块

`Scene::block_count` 必须等于 `blocks.size()`。位置更新可含多个目标块。第 $i$ 个声明、第 $b$ 个块的完整目标状态为 `objects[i].blocks[b].render`。时间取自共享的 `blocks[b]`。

### 元数据事件的调度与对齐

所有时间均以每声道的采样数计。用 $P$ 表示 `pts_samples`， $W$ 表示 `outer_offset`， $E$ 表示 `Scene::sample_offset`， $U_b$ 表示 `blocks[b].block_offset_samples`。[OAMD 解析器](../module/oamd/README.md#场景数据与时间偏移)把块偏移因子 $k_b$ 还原为 $U_b=E+32k_b$。由此得到原始事件时刻 $t_b=P+W+U_b$。自建场景可以令 $W=E=0$，直接用 $U_b$ 给出帧内相对时刻。

`ramp_duration_samples` 是从前一状态到目标的过渡长度，0 表示立即切换。`Scene::ramp_duration_samples` 仅镜像第一块。过渡可以延续到下一帧。`object_delay_samples` 记为 $D$，用来把事件对齐到对应的声音。生产者保留原始时间，消费端才加补偿。切勿把 $D$ 同时加到 PTS 和事件上。JOC 默认补偿的[脉冲测量与时间原点](../module/joc_rebuilder/docs/joc-rebuilder-math.md#附录-c-基础-pcm-与重建延迟的分段核验)见重建数学附录 C。

[32 点网格](../core/foundation/metadata_timing.h)按节目起点划分。将整数采样号写成 $t=32a+r$，其中 $a$ 为整数， $0\le r<32$。余数从 0 到 16 时取左边界，17 到 31 时取右边界，故对齐算子为

$$
A(t)=32\left\lfloor\frac{t+15}{32}\right\rfloor .
$$

下表针对当前实现中动态对象的位置更新。首个状态的建立与后续目标调度需要分开看。

| 消费端 | 首状态与后续更新 |
|---|---|
| [Rosella](../module/rosella_binaural_renderer/README.md#输入帧与元数据) | 首状态回填到 0，开始处理后才首次收到场景会报错。后续逐块用 $A(t_b+D)$。要求 $W\ge0$。 |
| [DAMF](../module/atmos_master_exporter/docs/object-export.md) | 首快照从 0 开始。后续逐块取 $\max(0,A(t_b+D))$，按属性变化写事件。 |
| [ADM BWF](../module/atmos_master_exporter/docs/object-export.md) | 首状态从 0 开始，后续位置按 $A(t_b+D)$ 对齐。携带逐对象双耳命令时处理全部块，否则只取每帧首块。 |
| [杜比等功率扬声器](../module/dolby_equal_power_speaker_renderer/README.md#时间与校准) | 首个目标前仅直通布局所含的 LFE。目标使用 $A(P+D_s+E+U_b)$，其中 $D_s$ 默认取 $D$，可由 `metadata_offset` 替换。帧尾仍未到达的目标按顺序写入斜坡状态。 |

例如某次**后续**更新取 $P=1536$、 $W=20$、 $E=4$、 $k_0=0$，于是 $U_0=4$， $t_0=1560$。若 $D_s=D=1473$，Rosella 与两种导出格式的目标起点为 $A(3033)=3040$。扬声器沿用历史规则，忽略 $W$ 并再次计入 $E$，得到 $A(3017)=3008$。相差的 32 点来自事件调度，平面里的 PCM 完全相同。生成端应保留各字段的原义。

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
| `binaural_mode` | 本对象在该块的离散双耳模式命令 | `std::nullopt`，沿用前值 |

### 逐对象双耳模式

生产者通过 `scene.objects[i].blocks[b].render.binaural_mode` 提交 `audio::BinauralMode`。编码为 Off（0）、Near（1）、Far（2）、Mid（3）。省略命令时沿用该对象的前值，初始值取渲染器配置（默认 Mid）。显式 Off 是立体声旁路。命令按非 LFE 声明顺序关联原 PCM 平面。内存中的平面数保持不变，[母版导出器](../module/atmos_master_exporter/docs/object-export.md#动态双耳模式与物理轨)在写文件时按模式分轨。位置不变时也可切换模式，位置等其他属性仍须提供该块的完整目标状态。

时刻 $t_b=0$ 的命令从采样 0 开始生效，覆盖变换预卷。其余命令从 $t_b+D$ 起生效，同一对象同一采样以最后一条显式命令为准。模式不使用位置的 32 点对齐或渐变。若输入已按文件时间轴完成补偿和剪裁，令 $D=0$，把剪入点继承的模式作为初值提交。

AC-4 A-JOC 生产者须先按[ETSI TS 103 190-2 表 120a、120b 和 121](https://www.etsi.org/deliver/etsi_ts/103100_103199/10319002/01.03.01_60/ts_10319002v010301p.pdf#page=203)解析所属子流的公共头。`hp_operation_mode` 的 0、1、2 分别强制 Off、Near、Far，3 表示逐对象控制。此时 `hp_render_mode_obj` 的 3 才表示 Mid。公共头明确禁用耳机元数据或非差分首块省略对象模式时，生产者须显式发送 Mid。普通差分块省略时可以不发送命令。

### 房间坐标与输出坐标

Q15 以 $1/32768$ 为单位，正端饱和到 32767。写 $u=q_x/32768$、 $v=q_y/32768$、 $w=q_z/32768$。 $u$ 由左向右增大， $v$ 由前向后增大， $w$ 向上为正。扬声器定位从这组房间坐标出发，Warp 1 拉伸的是由前向后的轴 $v$。下游的坐标变换均不回写场景。

ADM、DAMF 与 Rosella 的动态位置共用 [格点映射](../core/foundation/geometry.h)。为保证最大正码值 32767 精确映射至正端点，定义 $m$ 等分量化映射 $R_m(q) = \operatorname{round}(mq / 32767) / m$（按默认浮点舍入模式取最近整数）。水平两轴取 $m = 62$ 并平移反转至房间中心坐标系，高度轴取 $m = 15$。对合法输入，输出坐标为：

$$
(x, y, z) = \bigl(2R_{62}(q_x) - 1,\ 1 - 2R_{62}(q_y),\ R_{15}(q_z^\ast)\bigr).
$$

式中 $+x$、 $+y$、 $+z$ 依次指向右、前、上。禁用高度时取 $q_z^\ast = 0$；启用高度时，DAMF 保留有符号高度 $q_z^\ast = q_z$，而 ADM 与 Rosella 动态位置取 $q_z^\ast = \max(0, q_z)$。例如默认码值 $(16384, 0, 0)$ 对应正前方 $(0, 1, 0)$。该格点映射仅适用于上述消费端，不得以 32767 替代 Q15 的基准分母 32768。

`gain_q` 是独立于 PCM 的对象增益。扬声器将它乘入混音系数，母版将可表达的属性写成元数据。当前 Rosella 使用位置轨迹，未把 `gain_q` 乘入波形，非活动更新只保持位置。若要所有输出都听到某段静音，生成端应同时提供静音 PCM。

`Scene::has_trim` 为真时 `ProgramTrim` 带有 `warp_mode`、`global_trim_mode`、9 个配置记录及按声明编号保存的旁路标志。每条记录区分缺席、默认、禁用、显式四态。`presence` 从低位到高位依次选择中置、环绕、高度衰减（dB），上层和听音层的前后平衡（无量纲）。`disable_per_object` 沿用原有 16 个标志的容量，不能拿更大的声明编号索引。没有新 trim 时沿用先前设置。`size_mismatch` 是元素长度诊断，不参与定位。

## 对象帧构造示例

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
