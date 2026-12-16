# Dolby Atmos Master Exporter · 对象音频母版导出接口

[构建与最小示例](../README.md) · [对象帧契约](../../../docs/object-audio.md) · [独立测试](../tests/test_master_export.cpp)

[Dolby Atmos Master Exporter](../README.md) 是对象音频的一种输出组件。ADM BWF 和 DAMF 是它提供的两种母版格式。调用方可以直接交付对象帧，也可以通过 CLI 或 C 文件任务运行从压缩音频到母版的完整流程。名称说明导出目标，具体的兼容性测试和限制见第 6 节。

当前重建器交付 16 个 PCM 平面。平面 0 是 LFE，平面 1 到 15 各承载一个全频段对象。对象的空间位置、增益和尺寸随时间变化。母版要同时保存这些波形和描述它们的元数据，使接收端可以按自己的播放布局渲染。导出器只负责把信号和描述配对写入文件。

Bed 是一组有固定扬声器标签的轨道。当前导出只需要其中的 LFE 轨。其他 Bed 轨保留给要求特定布局的接收端，写入的每个采样都是零。节目若把某个全频段信号声明为固定声道，该信号仍在对应对象轨上，通过固定坐标表达方位。增加 Bed 声道不会把它再复制一份。

## 1　选择格式和布局

| Bed | 文件中的 Bed 顺序 | LFE 轨 | 对象轨 | 合计 | ADM BWF | DAMF |
|---|---|---:|---|---:|---|---|
| 0.1 | LFE | 1 | 2–16 | 16 | 拒绝 | 默认 |
| 5.1 | L、R、C、LFE、Ls、Rs | 4 | 7–21 | 21 | 默认 | 可选 |
| 7.1 | L、R、C、LFE、Lss、Rss、Lrs、Rrs | 4 | 9–23 | 23 | 可选 | 可选 |
| 7.1.2 | L、R、C、LFE、Lss、Rss、Lrs、Rrs、Lts、Rts | 4 | 11–25 | 25 | 可选 | 可选 |

表内物理轨号从 1 开始计数。设 Bed 含 $B$ 轨，按照[对象帧映射](../../../docs/object-audio.md)，零基全频段槽 $o$ 使用平面 $o+1$，写入物理轨 $B+1+o$。例如槽 3 在内存中是平面 4，在 5.1 文件中是第 10 轨，在 0.1 文件中是第 5 轨。DAMF 标识符另见第 4 节。默认布局是本项目为各格式提供的最小选项。0.1 的适用范围见第 6 节。

```text
dekophony input.m4a -o song.adm.wav
dekophony input.m4a --bed-layout 7.1.2 -o song.legacy.wav
dekophony input.m4a --damf -o song.atmos
dekophony input.m4a --damf --bed-layout 7.1 -o song.71.atmos
```

- 输入文件名是位置参数。不指定输出文件时，在可执行文件旁的 `output/` 下生成 `<名称>.adm.wav` 或 `<名称>.atmos`。DAMF 自定义路径缺少 `.atmos` 时会补上该后缀。
- `--damf`、`--speaker-layout` 和 `--binaural` 互斥。`--bed-layout` 仅用于母版导出。显式传入空值、不支持的布局或给直接渲染模式指定输出 Bed，配置校验都会失败。CLI 返回 2，不自动改用其他布局。
- `--bed PATH` 表示外部解码的核心 PCM。它不决定文件 Bed。`--keep-raw` 保存母版衰减和量化前的音频，每个采样时刻写 16 个交错 float32，小端序，首先是 LFE，然后是对象 1 到 15。
- `--gain-db` 在导出器接收对象帧之前生效。两种母版固定为 24 位整数，超过满刻度时自动统一衰减。`--clip-action` 只控制直接渲染的 int24 WAV。

## 2　独立组件和文件任务

### C++20 对象帧接口

只需包含 [`dekophony/atmos_master_exporter.h`](../include/dekophony/atmos_master_exporter.h)，链接 `atmos_master_exporter`。下表使用 `dekophony::atmos` 命名空间。参见[最小调用示例](../README.md)。

| `Options` 字段 | 取值与默认行为 |
|---|---|
| `format` | 默认 `Format::AdmBwf`。选择 `Format::Damf` 写出三文件母版。 |
| `bed_layout` | 省略时采用第 1 节的格式默认值。显式空字符串或不支持的布局返回 `DEKOPHONY_ERR_LAYOUT_UNSUPPORTED`。 |
| `binaural_mode` | `BinauralMode::Mid` 为默认值。另可指定 `Off`、`Near`、`Far`、`Unspecified`。LFE 固定为 Off。 |
| `trajectory_mode` | 默认 `TrajectoryMode::Compact`。`Dense64` 仅用于 ADM。DAMF 按第 5 节独立生成事件。 |
| `adm_trim` | 可选的节目级 `audio::ProgramTrim`。ADM 优先采用显式值，否则取提交的前 64 帧中第一次出现的 trim。DAMF 不接受此选项，按场景更新对象的 trim 旁路标志。 |

每个 `MasterExporter` 同时写一份母版。一次调用结束后再从其他线程接手，避免并发调用同一实例。所有路径按 UTF-8 传递。

1. `validation_errors(options)` 不访问文件。返回的每个 `Status` 用 `stage()` 指明无效字段，空列表表示选项可用。`open(path, options)` 也会校验并返回首个错误，成功后保存配置副本。`stats().bed_layout` 和 `stats().tracks` 给出实际布局和轨数。
2. `write(const audio::ObjectAudioFrame&)` 每次同步借用[一帧](../../../include/dekophony/object_audio.h)。要求 48 kHz、15 个对象和一路 LFE，帧满足 `valid()`，PCM 值均为有限数。时间戳从 0 开始，等于已接收的每轨采样数 `stats().samples`。帧长由 `frame_samples` 指定，支持不同长度的连续帧。省略 `metadata` 时沿用上一状态。具有零项声明的 `Scene` 仍是显式快照，不能当作无更新。函数返回后可立即复用输入内存。
3. 至少写一帧后调用 `finalize()`。此时全局峰值已知，导出器统一调整电平、量化并完成文件。成功后 `stats().transitions` 表示 ADM 对象块总数或 DAMF 对象事件总数，均不含 Bed。完成或取消后可用 `open` 开始下一份母版。
4. 帧结构错误或 PCM 中含 NaN、无穷大时返回 `DEKOPHONY_ERR_INVALID_ARGUMENT`。未打开、重复打开、时间戳不连续或空母版收尾返回 `DEKOPHONY_ERR_STATE`。这两类错误不消耗帧，也不更新峰值。写入 I/O 失败、已接收音频后的收尾失败或显式 `abort()` 都会关闭本次写入。析构也会清理未完成的输出。检查 `Status::code()`、`stage()` 和 `message()` 获取原因。

ADM 打开时会直接创建或截断目标 WAV，取消时删除未完成的 WAV，无法恢复同名旧文件。DAMF 的发布与回滚规则见第 4 节。`damf_manifest_path(path)` 补全清单后缀，`is_damf_member(manifest, path)` 用于检查其他输出是否占用清单或配套文件的路径。

### C 文件任务

[公共头文件](../../../include/dekophony_core.h)中 `dekophony_task_config` 版本为 5，库 ABI 为 8。以下函数使用默认 FFmpeg 后端，处理裸流或容器输入。传入的路径按 UTF-8 编码，字符串必须在同步调用结束前保持有效。

```c
#include "dekophony_core.h"

dekophony_error export_master(const char *input, const char *output, int damf,
                        const char *bed, dekophony_task_result *result) {
    dekophony_task_config cfg = {0};
    cfg.struct_size = sizeof cfg;
    cfg.struct_version = DEKOPHONY_TASK_CONFIG_VERSION;
    cfg.input_path = input;
    cfg.output_path = output;
    cfg.operation = damf ? DEKOPHONY_OP_DAMF : DEKOPHONY_OP_ADM_BWF;
    cfg.bed_layout = bed;
    cfg.adm_binaural_mode = DEKOPHONY_BINAURAL_MID;
    return dekophony_task_execute(&cfg, NULL, result);
}
```

`bed_layout == NULL` 按格式选择默认值。非空指针必须指向表中可用的布局名。可先用 `dekophony_task_validate` 取得具体的字段错误。旧版 v4 结构以其原始大小传入时，库仅读取已存在的字段，布局视为未指定。依赖原来 25 轨输出的程序应升级到 v5 并显式设置 `"7.1.2"`。

`adm_binaural_mode` 为两种母版指定双耳播放提示。CLI 的 `--binaural-mode` 默认为 Mid，也可选择 Off、Near 或 Far。所有对象和非 LFE 的 Bed 轨共用该设置，LFE 固定为 Off。静音轨也预先写入提示，方便在工作站中补录或替换音频。该设置不会改变 PCM。

使用 C 接口时，若要复现 CLI 默认值，请像上例一样显式传入 `DEKOPHONY_BINAURAL_MID`。v5 的零值表示 Off，v4 仍将零值按 Mid 处理。

`dekophony_task_result.output_samples` 是每轨采样数，`output_format_actual` 为 `DEKOPHONY_FORMAT_PCM24`。字节数及 SHA-256 针对主文件，ADM 是整个 WAV，DAMF 仅是清单。核对 DAMF 音频或事件时分别比较两个配套文件。

### 文件任务与独立调用如何共用同一入口

[文件任务](../../../core/task/task.cpp)将对象帧移交写入线程，由这个线程调用 `MasterExporter::write`。任务层保留输入文件读取、进度、取消和报告。为保持短片段导出行为，任务在 ADM 导出前从输入码流的前 64 帧预读节目 trim，通过 `adm_trim` 传入。独立调用方不需要提供码流。既有 JOC 输入每帧 1536 个采样，导出器始终使用帧上的采样时间戳。

设 Bed 的轨数为 $B$，对象槽号为 $o\in\{0,\ldots,14\}$。从零开始数，文件内对象列号是 $B+o$，对应内存平面 $o+1$。例如对象 1 总是读平面 1，在 5.1 文件中是第 7 轨，在 0.1 文件中是第 2 轨。对两种格式，零基 LFE 列号在 0.1 下为 0，其余布局为 3。

[共用 PCM 暂存与打包逻辑](../src/master_pcm_spool.cpp)在 `write` 时统计峰值，把 16 路交错 float32 暂存到输出目录。临时文件使用主文件路径加 `.spool.f32`，同名文件已存在时 `open` 会失败，原文件保留。每分钟需要 $48000\times60\times16\times4=184\,320\,000$ 字节，此外还需预留成品文件的空间。临时文件在正常结束、取消或 I/O 失败后自动清理。

`finalize` 分块读回浮点样本，每块每轨最多 4096 点，在打包时补齐静音 Bed 轨。因此即使最高峰出现在最后一个采样点，第一帧也能使用正确的衰减量。整个过程只解码和重建一次，无需在内存中保留整段 PCM。

需要接入其他对象音频导出器时，在组装层把同一个 `ObjectAudioFrame` 交给新的组件。新组件负责自己的轨道表、元数据和文件生命周期。无需改动重建器、扬声器或双耳渲染器，也无需依赖本模块的私有写入器。

### 母版峰值保护与量化

[Dolby Atmos Music Delivery Playbook 第 7 页](https://www.dolby.com/siteassets/dolby-creator-lab/dolby-atmos-music-accelerator/dolby-atmos-music-delivery-playbook-1.pdf#page=7)指定 ADM BWF 音乐母版使用 48 kHz、24 位 PCM。[Dolby Atmos Master ADM Profile v1.0 表 23](https://developer.dolby.com/globalassets/documentation/technology/dolby_atmos_master_adm_profile_v1.0.pdf#page=16)要求 `audioTrackUID` 的 `bitDepth` 与实际音频位深一致。本导出器对 ADM BWF 和 DAMF 都固定使用这一采样率和位深。

**峰值保护和取整方式由本项目决定。** 设 $x_c[n]$ 为导出器收到的第 $c$ 路第 $n$ 个浮点采样，$c=0$ 对应 LFE，$c=1,\ldots,15$ 对应对象。$n$ 遍历本次实际导出的全部采样时刻。满刻度的绝对值为 1，整段的采样峰值为 $P=\max_{c,n}|x_c[n]|$。

振幅比 $r>0$ 对应 $20\log_{10}r$ 分贝，因此 −0.1 dBFS 对应线性振幅 $T=10^{-0.1/20}\approx0.988553095$。仅在 $P>1$ 时求解 $gP=T$，得到全部轨道共用的固定增益

$$
g=\begin{cases}
1,& P\leq 1,\\
T/P,& P>1.
\end{cases}
$$

衰减量按正数报告，$A=-20\log_{10}g$，单位为 dB。例如最后一轨在节目末尾出现 $-2$，其余采样的绝对值都小于 2，则 $P=2$，全部轨道衰减约 6.121 dB。开头的 $0.5$ 同时缩小到约 $0.247138$，末尾的 $-2$ 变成约 $-0.988553$。若 $P=1$，即使高于目标 $T$，仍保持原电平。全静音也不会被放大。

导出器将 $g x_c[n]$ 转回 float32，再[量化为 24 位](../../../core/foundation/pcm24.h)。量化器保留 `[-1, 1]` 的边界保护，以单精度乘以 $2^{23}-1=8388607$ 后向零截断，不加抖动。例如未衰减的 `-0.5` 缩放为 `-4194303.5`，写入整数 `-4194303`。每个采样占三个字节，ADM BWF 使用小端序，DAMF 使用大端序。

| 测量值 | C++ `stats()` | CLI 的母版 JSON 报告 |
|---|---|---|
| 输入采样峰值 $P$，从第一帧开始累计 | `input_peak` | `master_input_peak` |
| 最终衰减量 $A$，未触发时为 0 dB | `attenuation_db` | `master_attenuation_db` |
| 衰减后、量化前的线性采样峰值 | `output_peak` | `output_peak` |

触发衰减时，CLI 在 `--quiet` 下也会显示一次提示。C 文件任务通过 `DEKOPHONY_EV_WARNING` 事件提供输入峰值与衰减量。`dekophony_task_result` 和对应的 C 版 JSON 沿用原有字段，`output_peak` 为衰减后峰值，`output_over_unity_values` 为 0。

这一步保持轨道间的相对电平、时间对齐和空间元数据。峰值检测只覆盖写入各轨的离散样本。采样间真峰值、按对象元数据施加增益后的电平，以及多轨渲染叠加产生的峰值，需在相应的播放或渲染环节另行测量。

## 3　ADM BWF

`dbmd` 的第 9 段在两个 32 字节字段中分别记录创建工具和渲染工具。两者都写入 `Dekophony`，剩余字节补零。该段校验值随字段内容更新。

[写入器](../src/adm_writer.cpp)输出 RF64 WAVE，小端、48 kHz。每个采样时刻写 $3(B+15)$ 字节。若每轨有 $N$ 个采样，音频区大小为 $3N(B+15)$ 字节。`fmt ` 的声道数、字节率、块对齐以及 `ds64` 的长度均由这些量生成。奇数字节的数据块须补一个零字节到偶数边界，填充不计入音频长度。

[元数据生成器](../src/adm_metadata.cpp)同步写三类块。

| 块 | 轨道和对象之间的关系 |
|---|---|
| `axml` | 一组 DirectSpeakers Bed 和 15 个独立对象。Bed 共用包 `AP_00011001`，各对象的包和声道格式按槽编号。每个对象的 Track UID 指向相应的物理轨。 |
| `chna` | 记录 $B+15$ 行。零基列 $t$ 对应轨号 $t+1$ 和 UID `ATU_` 加八位十六进制轨号。TrackFormat 和 PackFormat 引用与 XML 一致。 |
| `dbmd` | 段 10 记录总轨数。双耳模式数组按物理轨序写入 $B$ 个 Bed 项和 15 个对象项。第 4 轨为 LFE，固定写 0。段长度随轨数变化，校验和按段内容重算。节目 trim 和 warp 保持原有写法。 |

以 5.1 为例，首个对象的物理轨号为 7，UID 为 `ATU_00000007`，对象 ID 为 `AO_1007`，包为 `AP_00031001`。改用 7.1.2 后物理轨号为 11，UID 为 `ATU_0000000b`，对象 ID 为 `AO_100b`，对象包仍为 `AP_00031001`。对象块本身的坐标和时间不因这些引用改变。

5.1 环绕为 `RC_Ls/RC_Rs`，坐标分别为 $(-1,-0.36397,0)$ 和 $(1,-0.36397,0)$。7.1 与 7.1.2 的侧环绕为 `RC_Lss/RC_Rss`，纵坐标为 0，另有纵坐标为 $-1$ 的后环绕。7.1.2 再增加 `RC_Lts/RC_Rts`。标签和坐标见[导出布局表](../src/bed_layout.h)与 [Dolby Atmos Master ADM Profile v1.0 表 10](https://developer.dolby.com/globalassets/documentation/technology/dolby_atmos_master_adm_profile_v1.0.pdf#page=10)。

[轨迹生成器](../src/adm_tracks.cpp)使用每次场景更新的首块。它按 `audio::object_indices` 排除输入声明中的 LFE 和 LFE2。纯动态节目没有 LFE 声明时，第一个对象对应平面 1。纯 Bed 节目的非 LFE 声道按[固定方位表](../../../core/foundation/bed_channels.h)生成静止对象。保留原有 ADM 规则，动态对象关闭高度定位或高度为负时，输出高度为零。

位置使用[公共坐标映射](../../../docs/object-audio.md)。活动的动态对象将 `gain_q / 4096` 记为线性增益，尺寸和发散按 32767 归一化。不活动时保留位置并把增益改为 0，这些属性不再乘入音轨。

首个状态从采样 0 开始。后续变化使用帧起点、外层偏移、首块偏移和帧内对象补偿之和，按第 5 节的 32 点网格对齐。默认 `compact` 写目标位置和插值长度，`dense64` 沿用既有的逐处理块展开算法。两种模式均不挪动对象 PCM。

DBMD 每轨提示编码为 Off 0、Near 1、Far 2、Mid 3、未指定 4。例如默认 5.1 Bed 的 L、R、C、LFE、Ls、Rs 六项依次是 `3, 3, 3, 0, 3, 3`，后续 15 个对象均为 3。导入器是否读取提示还取决于它对 DBMD 的处理。

## 4　DAMF 文件集

清单中的 `creationTool` 为 `Dekophony`，`creationToolVersion` 取自[产品版本头文件](../../../include/dekophony_version.h)。它与 DAMF 文件自身的格式版本分别记录。

按照 [Dolby 的母版格式说明](https://professionalsupport.dolby.com/s/article/Overview-of-Dolby-Atmos-Master-File-Formats?language=en_US)，清单和两个配套文件应放在同一目录。以 `song.atmos` 为例，导入时选择第一项。

| 文件 | 本项目写入的内容 |
|---|---|
| `song.atmos` | YAML 清单，版本 0.5.1，单个 home presentation，offset 为 0，fps 为 24，文件名使用带引号的相对名称。 |
| `song.atmos.audio` | CAF v1，48 kHz，有符号大端 24 位 LPCM。每包一个采样时刻，先 Bed 后对象。 |
| `song.atmos.metadata` | YAML 事件，按采样时刻和 ID 排序。`sampleRate` 为 48000，`samplePos` 以采样为单位，首个状态在 0。 |

24 fps 是导出清单的时间码设置。事件和音频共用 48 kHz 采样时钟，不把事件吸附到视频帧边界。移动时要同时移动三个文件。若重命名其中的音频或事件文件，也需同步修改清单中的引用。

**物理轨号与事件 ID 必须分开理解。** 轨道顺序由 `bedInstances[].channels` 和 `objects` 的排列给出。`events[].ID` 引用清单里的 ID，不要求它等于 CAF 列号。

| Bed | Bed ID | 对象 ID | 首个对象的物理轨号 |
|---|---|---|---:|
| 0.1 | 3，对应 LFE，`scBedConfiguration` 为 `[3]` | 10–24 | 2 |
| 5.1 | 0–5 | 6–20 | 7 |
| 7.1 | 0–7 | 8–22 | 9 |
| 7.1.2 | 0–9 | 10–24 | 11 |

0.1 沿用参考实现的稀疏 ID。音频文件只有 16 列，ID 中的空缺不占音频空间。常规布局按清单顺序连续编号。各 Bed 轨在起点写入单位增益（0 dB），轨道是否静音由实际 PCM 决定。LFE（ID 3）始终写 `off`，即使在 0.1 中它排在第一轨。其他 Bed 轨与对象使用相同的 `binauralRenderMode` 编码。

写入器先在清单旁的 `.writing` 目录中准备文件，再依次发布音频、事件和清单。覆盖已有文件时会暂存旧文件，普通重命名失败时尝试恢复。三个文件的发布是三次独立操作，进程意外终止或存储设备失效时没有原子性保证。若遗留暂存目录，先检查其中是否有待恢复的文件。

## 5　DAMF 对象事件

[事件生成器](../src/damf_metadata.cpp)用 `audio::object_indices(scene)` 跳过输入声明中的 LFE 和 LFE2，按剩余顺序匹配 PCM 槽。首个快照建立起始状态，后续场景的每个块都可更新对象。缺少新场景时延续已有状态。声明少于 15 个对象时，剩下的槽仍有轨道，未声明槽在该快照下标为不活动。

取帧起点 $P$、外层偏移 $W$、块偏移 $U$ 和对象补偿 $D$，单位都是采样。$U$ 已包括场景内的元素偏移。先求 $s=P+W+U+D$，再按[公共调度规则](../../../core/foundation/metadata_timing.h)取最近的 32 点边界，正好居中时取较早边界。负时刻限到 0。首个快照固定在 0，后续变化只写入文件时长内。默认文件任务的 $D=1473$，这里不再移动 PCM。

例如 $P=0$、$W=-17$、$U=80$、$D=49$ 的测试帧，$s=112$，距 96 和 128 各 16 个采样，因此写入 96。若位置过渡长度是 64，事件在 96 给出目标和 `rampLength=64`，位置在 160 达到目标。只有开始时刻做对齐。

| 字段 | 从对象帧取得的含义 |
|---|---|
| `active`、`gain` | 活动状态取 `not_active` 的反值。正线性增益 $g=\mathrm{gain\_q}/4096$ 写为 $20\log_{10}g$ dB。静音和不活动写 `-inf`。增益只记录为元数据。 |
| `pos`、`elevation` | 右、前、上为正。固定声道按节目标签查坐标。动态坐标使用现有水平 62 格、高度 15 格的映射，禁用高度时取 0，DAMF 保留启用时的有符号高度。 |
| `size`、`snap` | 点对象尺寸为 0。各向同性取首轴，分轴尺寸取三轴最大值，除以 32767 后限在 0 到 1。吸附开关直接记录。 |
| `zones`、`importance` | 区域码 0 至 5 依次写 `all`、`no back`、`no sides`、`center back`、`screen only`、`surround only`。其他码沿用参考实现的 `all`。优先级除以 32767 后限在 0 到 1。 |
| `trimBypass` | 按输入声明下标查找 16 项旁路表。没有新的 trim 时沿用前值。 |
| `binauralRenderMode` | Off、Near、Far 对应 `off`、`near`、`far`。Mid 沿用 Dolby Atmos Conversion Tool 2.1.2 从 ADM 模式码 3 转出的 `undefined`。该版本拒绝字面量 `mid`。 |

将这样的 DAMF 转回 ADM 后，`undefined` 对应模式码 4，在 [MediaInfo 模式表](https://github.com/MediaArea/MediaInfoLib/blob/master/Source/MediaInfo/Audio/File_DolbyAudioMetadata.cpp#L55-L64)中标为 `Not Indicated (Mid)`。因此 DAMF 的 Mid 依赖接收端的默认值，不能保证所有工作站都显示显式 Mid。

仅位置变化时，用一条携带目标坐标和过渡长度的事件表达。若过渡被下一目标或文件末端截断，按已走过的时长求中间位置。增益或尺寸随过渡变化时，沿用参考实现的近似方式，在起点、每隔 64 个采样及末端记录状态。增益先在线性域插值，再转为 dB。例如从采样 224 开始的 90 点增益过渡写在 224、288、314。离散属性在开始时切换。

这些规则是当前导出器的表达能力。分轴形状压成单一尺寸，增益和尺寸过渡采用离散近似。未单独表达 divergence、整套节目 trim、warp、ISF 基矩阵等扩展。布局选择对所有上述规则均无影响。ADM 和 DAMF 的字段与块表示不同，不能用两个格式的文本是否相同判断重建是否一致。

## 6　导入范围

以下为已有版本的导入实测记录，工具版本和路径会影响结果。

- AtmosInfo 1.1 识别全部四种 DAMF，Dolby Atmos Conversion Tool 2.1.2 均可转为 ADM BWF。0.1 在这两个读取器上可用，往返核对也保留了 LFE 与 15 个对象。没有公开规范依据可据此保证所有 Renderer 和 DAW 都接受 0.1。若工作站需要常规 Bed，可显式选择 5.1，再按其要求选择更大布局。
- 三种 ADM BWF 可由同一转换工具转为 DAMF。工具对原项目及本版本都会报节目名和 DBMD 校验问题，AtmosInfo 严格检查拒绝直接导入项目生成的 ADM。更改 Bed 未消除这些限制。
- 导出器支持 UTF-8 路径。上述两个 Dolby 命令行工具在测试中都未能直接打开中文路径下的主清单。使用这些版本时，建议为主清单和配套文件统一采用全 ASCII 路径。

## 共享库 C ABI v1

包含 [dekophony_atmos_master.h](../include/dekophony_atmos_master.h)，调用 `dekophony_atmos_master_config_init` 设置缺省值。`format` 取 0 导出 ADM BWF，取 1 导出 DAMF。`bed_layout` 留空指针时按格式选默认值。验证函数 `dekophony_atmos_master_validate` 从索引 0 开始逐项返回问题，`issue_count` 给出问题总数。打开时同样检查参数。

用 `dekophony_atmos_master_open(path, &config, &master)` 创建会话。逐帧调用 `dekophony_atmos_master_write(master, &frame)`，仅在调用期间借用[对象帧](../../../docs/object-audio-abi.md)，仍要求 15 个对象槽和 LFE。最后调用 `dekophony_atmos_master_finalize`，通过 `dekophony_atmos_master_get_stats` 取得布局、轨数、峰值、衰减和事件统计。布局名由会话持有，继续写入、完成或销毁前应复制。无论成功或失败均用 `dekophony_atmos_master_destroy` 释放，未完成时取消输出。失败后可在同一线程下一次状态调用前复制 `dekophony_atmos_master_last_error(&stage)`。
