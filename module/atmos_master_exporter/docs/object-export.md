# ADM BWF 与 DAMF 的轨道、元数据和兼容性

[English](object-export.en.md) · [模块与导出接口](../README.md) · [命令行示例](../README.md#命令行用法) · [对象帧契约](../../../docs/object-audio.md) · [独立测试](../tests/test_master_export.cpp)

设首个成功写入的对象帧携带 $M$ 个全频段对象槽（`object_count`）。平面 0 是 LFE，随后 $M$ 个平面各承载一个对象。对象的空间位置、增益和尺寸随时间变化。母版要同时保存这些波形和描述它们的元数据，使接收端可以按自己的播放布局渲染。导出器只负责把信号和描述配对写入文件。

Bed 是一组有固定扬声器标签的轨道。当前导出只需要其中的 LFE 轨。其他 Bed 轨保留给要求特定布局的接收端，写入的每个采样都是零。节目若把某个全频段信号声明为固定声道，该信号仍在对应对象轨上，通过固定坐标表达方位。增加 Bed 声道不会把它再复制一份。

## 1. 导出格式与 Bed 布局

每份母版的输入槽数 $M$ 固定。记分轨后的对象轨数为 $R$，Bed 轨数为 $B$。要求 $0\le M\le R\le118$，总轨数 $B+R\le128$。 $M=0$ 时仅写 Bed。下表以未分轨的 JOC 输入 $M=R=15$ 为例。

| Bed | 文件中的 Bed 顺序 | LFE 轨 | 对象轨 | 合计 | ADM BWF | DAMF |
|---|---|---:|---|---:|---|---|
| 0.1 | LFE | 1 | 2–16 | 16 | 拒绝 | 默认 |
| 5.1 | L、R、C、LFE、Ls、Rs | 4 | 7–21 | 21 | 默认 | 可选 |
| 7.1 | L、R、C、LFE、Lss、Rss、Lrs、Rrs | 4 | 9–23 | 23 | 可选 | 可选 |
| 7.1.2 | L、R、C、LFE、Lss、Rss、Lrs、Rrs、Lts、Rts | 4 | 11–25 | 25 | 可选 | 可选 |

表内物理轨号从 1 开始计数。所有对象均为单一模式时，按照[对象帧映射](../../../docs/object-audio.md)，零基全频段槽 $o$（ $0 \le o < M$）使用平面 $o+1$，写入物理轨 $B+1+o$。例如槽 3 在内存中是平面 4，在 5.1 文件中是第 10 轨，在 0.1 文件中是第 5 轨。DAMF 标识符另见第 4 节。默认布局是本项目为各格式提供的最小选项。0.1 的适用范围见第 6 节。

对应的零基列号为 $B+o$。对象 1 读取平面 1，在 5.1 文件中是第 7 轨，在 0.1 文件中是第 2 轨。LFE 的零基列号在 0.1 下为 0，其余布局为 3。

### 动态双耳模式与物理轨

两种导出路径均为每条物理轨写入固定的双耳模式。[Pro Tools 的 ADM 导出说明](https://apps.avid.com/ProToolsHelp/version2025.12/enu/Content/Pro%20Tools%20Reference%20Guide/Part10_Surround/Export_ADM_files.htm)将双耳设置列入静态元数据。DAMF 的事件中虽有 `binauralRenderMode` 字段，在同一轨的多个事件中改写该字段并不能保证接收端保留变化。

[导出器](../src/master_exporter.cpp)按[逐对象双耳命令](../../../docs/object-audio.md#逐对象双耳模式)的实际采样时刻分配波形。一个对象在第一条命令前使用 `Options::binaural_mode`。同一时刻取最后一条显式命令，只统计与节目区间有交集且长度大于零的模式，不分析音量。未指定模式的轨道沿用原默认值。

设第 $o$ 个对象实际使用 $k_o$ 个不同模式，则 $R=\sum_{o=0}^{M-1} k_o$。按输入槽顺序排列，同一槽内按 Off、Near、Far、Mid 的码值顺序排列，显式配置的 Unspecified 缺省档排在最后。各轨共享原对象的完整空间轨迹，任一采样只在对应档位的轨上写入对象信号，其余轨写零。例如 Near → Mid → Near 只用两轨，第三段回到第一轨。逐样本求和可还原经同一峰值衰减和量化的原对象。LFE 始终只写一次。

20 个对象各用四档时得到 80 条对象轨，配 5.1 Bed 共 86 轨。超过对象轨或总轨限制时，`finalize()` 返回 `DEKOPHONY_ERR_INVALID_ARGUMENT` 并报告所需对象轨数。

## 2. PCM 暂存、峰值保护与量化

[共用 PCM 暂存与打包逻辑](../src/master_pcm_spool.cpp)在 `write` 时统计峰值，把 $M+1$ 路交错 float32 暂存到输出目录。临时文件使用主文件路径加 `.spool.f32`，同名文件已存在时 `open` 会失败，原文件保留。每分钟需要 $48000\times60\times(M+1)\times4$ 字节，此外还需预留成品文件的空间。临时文件在正常结束、取消或 I/O 失败后自动清理。

`finalize` 分块读回浮点样本，每块每轨最多 4096 点，在打包时补齐静音 Bed 轨。因此即使最高峰出现在最后一个采样点，第一帧也能使用正确的衰减量。整个过程只解码和重建一次，无需在内存中保留整段 PCM。

### 母版峰值保护与量化

[Dolby Atmos Music Delivery Playbook 第 7 页](https://www.dolby.com/siteassets/dolby-creator-lab/dolby-atmos-music-accelerator/dolby-atmos-music-delivery-playbook-1.pdf#page=7)指定 ADM BWF 音乐母版使用 48 kHz、24 位 PCM。[Dolby Atmos Master ADM Profile v1.0 表 23](https://developer.dolby.com/globalassets/documentation/technology/dolby_atmos_master_adm_profile_v1.0.pdf#page=16)要求 `audioTrackUID` 的 `bitDepth` 与实际音频位深一致。本导出器对 ADM BWF 和 DAMF 都固定使用这一采样率和位深。

**峰值保护与量化规则（实现约定）。** 设 $x_c[n]$ 为导出器接收的第 $c$ 路第 $n$ 个浮点采样，其中 $c = 0$ 为 LFE、 $c = 1, \ldots, M$ 为对象槽， $n$ 遍历本次实际导出的全部采样时刻。以满刻度绝对值 1 为基准，定义整段采样峰值为 $P = \max_{c,n} |x_c[n]|$。

振幅比 $r > 0$ 对应的分贝值为 $20\log_{10} r$，故 −0.1 dBFS 对应线性幅度目标 $T = 10^{-0.1/20} \approx 0.988553095$。仅当 $P > 1$ 时按 $gP = T$ 求取全部轨道共用的统一衰减系数：

$$
g =
\begin{cases}
1, & P \le 1,\\
T / P, & P > 1.
\end{cases}
$$

衰减量以正分贝值报告，定义为 $A = -20\log_{10} g$（单位：dB）。例如当末轨在节目末尾出现采样值 $-2$ 且其余采样绝对值均不超过 2 时， $P = 2$，全部轨道统一衰减约 $6.121\thinspace\mathrm{dB}$，开头处 $0.5$ 相应缩放为约 $0.247138$，末尾 $-2$ 缩放为约 $-0.988553$。当 $P \le 1$（包括 $P = 1$）时保持单位增益；全静音输入不被放大。

导出器将 $g x_c[n]$ 转回 float32，再[量化为 24 位](../../../core/foundation/pcm24.h)。量化器保留 `[-1, 1]` 的边界保护，以单精度乘以 $2^{23}-1=8388607$ 后向零截断，不加抖动。例如未衰减的 `-0.5` 缩放为 `-4194303.5`，写入整数 `-4194303`。每个采样占三个字节，ADM BWF 使用小端序，DAMF 使用大端序。

| 测量值 | C++ `stats()` | CLI 的母版 JSON 报告 |
|---|---|---|
| 输入采样峰值 $P$，从第一帧开始累计 | `input_peak` | `master_input_peak` |
| 最终衰减量 $A$，未触发时为 0 dB | `attenuation_db` | `master_attenuation_db` |
| 衰减后、量化前的线性采样峰值 | `output_peak` | `output_peak` |

触发衰减时，CLI 在 `--quiet` 下也会显示一次提示。C 文件任务通过 `DEKOPHONY_EV_WARNING` 事件提供输入峰值与衰减量。`dekophony_task_result` 和对应的 C 版 JSON 沿用原有字段，`output_peak` 为衰减后峰值，`output_over_unity_values` 为 0。

这一步保持轨道间的相对电平、时间对齐和空间元数据。峰值检测只覆盖写入各轨的离散样本。采样间真峰值、按对象元数据施加增益后的电平，以及多轨渲染叠加产生的峰值，需在相应的播放或渲染环节另行测量。

## 3. ADM BWF

`dbmd` 的第 9 段在两个 32 字节字段中分别记录创建工具和渲染工具。两者都写入 `Dekophony`，剩余字节补零。该段校验值随字段内容更新。

[写入器](../src/adm_writer.cpp)输出 RF64 WAVE，小端、48 kHz。每个采样时刻写 $3(B+R)$ 字节。若每轨有 $N$ 个采样，音频区大小为 $3N(B+R)$ 字节。`fmt ` 的声道数、字节率、块对齐以及 `ds64` 的长度均由这些量生成。奇数字节的数据块须补一个零字节到偶数边界，填充不计入音频长度。

[元数据生成器](../src/adm_metadata.cpp)同步写三类块。

| 块 | 轨道和对象之间的关系 |
|---|---|
| `axml` | 一组 DirectSpeakers Bed 和 $R$ 个独立对象。Bed 共用包 `AP_00011001`，各对象的包和声道格式按输出对象轨编号。每个对象的 Track UID 指向相应的物理轨。 |
| `chna` | 记录 $B+R$ 行。零基列 $t$ 对应轨号 $t+1$ 和 UID `ATU_` 加八位十六进制轨号。TrackFormat 和 PackFormat 引用与 XML 一致。 |
| `dbmd` | 段 10 记录总轨数。双耳模式数组按物理轨序写入 $B$ 个 Bed 项和 $R$ 个对象项。第 4 轨为 LFE，固定写 0。段长度随轨数变化，校验和按段内容重算。节目 trim 和 warp 保持原有写法。 |

以 5.1 为例，首个对象的物理轨号为 7，UID 为 `ATU_00000007`，对象 ID 为 `AO_1007`，包为 `AP_00031001`。改用 7.1.2 后物理轨号为 11，UID 为 `ATU_0000000b`，对象 ID 为 `AO_100b`，对象包仍为 `AP_00031001`。对象块本身的坐标和时间不因这些引用改变。

5.1 环绕为 `RC_Ls/RC_Rs`，坐标分别为 $(-1,-0.36397,0)$ 和 $(1,-0.36397,0)$。7.1 与 7.1.2 的侧环绕为 `RC_Lss/RC_Rss`，纵坐标为 0，另有纵坐标为 $-1$ 的后环绕。7.1.2 再增加 `RC_Lts/RC_Rts`。标签和坐标见[导出布局表](../src/bed_layout.h)与 [Dolby Atmos Master ADM Profile v1.0 表 10](https://developer.dolby.com/globalassets/documentation/technology/dolby_atmos_master_adm_profile_v1.0.pdf#page=10)。

[轨迹生成器](../src/adm_tracks.cpp)对携带逐对象双耳命令的节目处理每次更新的全部块。未提供命令时沿用原有的每次更新首块规则。它按 `audio::object_indices` 排除输入声明中的 LFE 和 LFE2。纯动态节目没有 LFE 声明时，第一个对象对应平面 1。纯 Bed 节目的非 LFE 声道按[固定方位表](../../../core/foundation/bed_channels.h)生成静止对象。保留原有 ADM 规则，动态对象关闭高度定位或高度为负时，输出高度为零。

位置使用[公共坐标映射](../../../docs/object-audio.md)。活动的动态对象将 `gain_q / 4096` 记为线性增益，尺寸和发散按 32767 归一化。不活动时保留位置并把增益改为 0，这些属性不再乘入音轨。

首个状态从采样 0 开始。后续变化使用帧起点、外层偏移、对应块偏移和帧内对象补偿之和，按第 5 节的 32 点网格对齐。默认 `compact` 写目标位置和插值长度，`dense64` 沿用既有的逐处理块展开算法。两种模式均不挪动对象 PCM。

DBMD 每轨提示编码为 Off 0、Near 1、Far 2、Mid 3、未指定 4。例如默认 5.1 Bed 的 L、R、C、LFE、Ls、Rs 六项依次是 `3, 3, 3, 0, 3, 3`，未给出逐对象命令时后续对象均为 3。导入器是否读取提示还取决于它对 DBMD 的处理。

## 4. DAMF 文件集

清单中的 `creationTool` 为 `Dekophony`，`creationToolVersion` 取自[产品版本头文件](../../../include/dekophony_version.h)。它与 DAMF 文件自身的格式版本分别记录。

按照 [Dolby 的母版格式说明](https://professionalsupport.dolby.com/s/article/Overview-of-Dolby-Atmos-Master-File-Formats?language=en_US)，清单和两个配套文件应放在同一目录。以 `song.atmos` 为例，导入时选择第一项。

| 文件 | 本项目写入的内容 |
|---|---|
| `song.atmos` | YAML 清单，版本 0.5.1，单个 home presentation，offset 为 0，fps 为 24，文件名使用带引号的相对名称。 |
| `song.atmos.audio` | CAF v1，48 kHz，有符号大端 24 位 LPCM。每包一个采样时刻，先 Bed 后对象。 |
| `song.atmos.metadata` | YAML 事件，按采样时刻和 ID 排序。`sampleRate` 为 48000，`samplePos` 以采样为单位，首个状态在 0。 |

24 fps 是导出清单的时间码设置。事件和音频共用 48 kHz 采样时钟，不把事件吸附到视频帧边界。移动时要同时移动三个文件。若重命名其中的音频或事件文件，也需同步修改清单中的引用。

**物理轨号与事件 ID 必须分开理解。** 轨道顺序由 `bedInstances[].channels` 和 `objects` 的排列给出。`events[].ID` 引用清单里的 ID，不要求它等于 CAF 列号。对象 ID 从 0.1 布局的 10 或常规布局的 $B$ 开始连续分配，共 $R$ 项。下表仍以 $R=15$ 为例。

| Bed | Bed ID | 对象 ID | 首个对象的物理轨号 |
|---|---|---|---:|
| 0.1 | 3，对应 LFE，`scBedConfiguration` 为 `[3]` | 10–24 | 2 |
| 5.1 | 0–5 | 6–20 | 7 |
| 7.1 | 0–7 | 8–22 | 9 |
| 7.1.2 | 0–9 | 10–24 | 11 |

0.1 沿用参考实现的稀疏 ID。音频文件只有 $R+1$ 列，ID 中的空缺不占音频空间。常规布局按清单顺序连续编号。各 Bed 轨在起点写入单位增益（0 dB），轨道是否静音由实际 PCM 决定。LFE（ID 3）始终写 `off`，即使在 0.1 中它排在第一轨。其他 Bed 轨与对象使用相同的 `binauralRenderMode` 编码。

写入器先在清单旁的 `.writing` 目录中准备文件，再依次发布音频、事件和清单。覆盖已有文件时会暂存旧文件，普通重命名失败时尝试恢复。三个文件的发布是三次独立操作，进程意外终止或存储设备失效时没有原子性保证。若遗留暂存目录，先检查其中是否有待恢复的文件。

## 5. DAMF 对象事件

[事件生成器](../src/damf_metadata.cpp)用 `audio::object_indices(scene)` 跳过输入声明中的 LFE 和 LFE2，按剩余顺序匹配 PCM 槽。首个快照建立起始状态，后续场景的每个块都可更新对象。缺少新场景时延续已有状态。非 LFE 声明少于 $M$ 个时，剩下的槽仍有轨道，未声明槽在该快照下标为不活动。

取帧起点 $P$、外层偏移 $W$、块偏移 $U$ 和对象补偿 $D$，单位都是采样。 $U$ 已包括场景内的元素偏移。先求 $s=P+W+U+D$，再按[公共调度规则](../../../core/foundation/metadata_timing.h)取最近的 32 点边界，正好居中时取较早边界。负时刻限到 0。首个快照固定在 0，后续变化只写入文件时长内。默认文件任务的 $D=1473$，这里不再移动 PCM。

例如 $P=0$、 $W=-17$、 $U=80$、 $D=49$ 的测试帧， $s=112$，距 96 和 128 各 16 个采样，因此写入 96。若位置过渡长度是 64，事件在 96 给出目标和 `rampLength=64`，位置在 160 达到目标。只有开始时刻做对齐。

| 字段 | 从对象帧取得的含义 |
|---|---|
| `active`、`gain` | 活动状态取 `not_active` 的反值。正线性增益 `gain_q` 除以 4096 得线性值 $g$，写为 $20\log_{10}g$ dB。静音和不活动写 `-inf`。增益只记录为元数据。 |
| `pos`、`elevation` | 右、前、上为正。固定声道按节目标签查坐标。动态坐标使用现有水平 62 格、高度 15 格的映射，禁用高度时取 0，DAMF 保留启用时的有符号高度。 |
| `size`、`snap` | 点对象尺寸为 0。各向同性取首轴，分轴尺寸取三轴最大值，除以 32767 后限在 0 到 1。吸附开关直接记录。 |
| `zones`、`importance` | 区域码 0 至 5 依次写 `all`、`no back`、`no sides`、`center back`、`screen only`、`surround only`。其他码沿用参考实现的 `all`。优先级除以 32767 后限在 0 到 1。 |
| `trimBypass` | 按输入声明下标查找 16 项旁路表。收到 trim 时，下标超出表长的对象取 `false`。没有新的 trim 时沿用前值。 |
| `binauralRenderMode` | Off、Near、Far 对应 `off`、`near`、`far`。Mid 沿用 Dolby Atmos Conversion Tool 2.1.2 从 ADM 模式码 3 转出的 `undefined`。该版本拒绝字面量 `mid`。 |

将这样的 DAMF 转回 ADM 后，`undefined` 对应模式码 4，在 [MediaInfo 模式表](https://github.com/MediaArea/MediaInfoLib/blob/master/Source/MediaInfo/Audio/File_DolbyAudioMetadata.cpp#L55-L64)中标为 `Not Indicated (Mid)`。因此 DAMF 的 Mid 依赖接收端的默认值，不能保证所有工作站都显示显式 Mid。

仅位置变化时，用一条携带目标坐标和过渡长度的事件表达。若过渡被下一目标或文件末端截断，按已走过的时长求中间位置。增益或尺寸随过渡变化时，沿用参考实现的近似方式，在起点、每隔 64 个采样及末端记录状态。增益先在线性域插值，再转为 dB。例如从采样 224 开始的 90 点增益过渡写在 224、288、314。离散属性在开始时切换。

这些规则是当前导出器的表达能力。分轴形状压成单一尺寸，增益和尺寸过渡采用离散近似。未单独表达 divergence、整套节目 trim、warp、ISF 基矩阵等扩展。布局选择对所有上述规则均无影响。ADM 和 DAMF 的字段与块表示不同，不能用两个格式的文本是否相同判断重建是否一致。

## 6. 导入兼容性与实测范围

在 Dolby Atmos Conversion Tool 2.1.2 中，将同一 DAMF 对象轨的 8 个事件按首个 Near、其余 Far 写入后，转出的 ADM 仍只有该对象的一条轨，模式为 Near。另以 5.1 Bed 加 43 或 80 条已分轨对象分别验证 ADM → DAMF 和 DAMF → ADM，轨数均保留。Off、Near、Far 对应原模式，Mid 在 DAMF 中为 `undefined`，转回 ADM 的模式码为 4。

[Dolby Atmos Master ADM Profile v1.1 第 2.1 节](https://studylib.net/doc/26266123/dolby-atmos-master-adm-profile-v1.1)规定动态对象最多 118 个，PCM 最多 128 轨。Dolby Atmos Conversion Tool 2.1.2 在实测中可转换含 118 个对象的 ADM BWF 和 DAMF，含 119 个对象时两者均被拒绝，即使 5.1 Bed 加对象仍不足 128 轨。DAMF 采用此兼容上限。该限制仅用于母版导出。

- AtmosInfo 1.1 识别全部四种 DAMF，Dolby Atmos Conversion Tool 2.1.2 均可转为 ADM BWF。0.1 在这两个读取器上可用，往返核对也保留了 LFE 与 15 个对象。没有公开规范依据可据此保证所有 Renderer 和 DAW 都接受 0.1。若工作站需要常规 Bed，可显式选择 5.1，再按其要求选择更大布局。
- 三种 ADM BWF 均使用节目名 `Atmos_Master`，可由 Dolby Atmos Conversion Tool 2.1.2 转为 DAMF。DBMD 第 9 段如实记录创建工具 `Dekophony`。该版本的转换工具仍会报告 DBMD 来源校验错误，Dolby Encoding Engine 6.5.4 附带的 `atmos_info` 在严格检查下拒绝直接导入。更改 Bed 布局无法消除此限制。
- 导出器支持 UTF-8 路径。上述两个 Dolby 命令行工具在测试中都未能直接打开中文路径下的主清单。使用这些版本时，建议为主清单和配套文件统一采用全 ASCII 路径。
