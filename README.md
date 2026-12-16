# JustOneCacophony — C++ Core

[English](README.en.md) · [模块与扩展](module/README.md) · [数学说明](docs/math.md) · [Dolby Atmos Master Exporter](module/atmos_master_exporter/README.md) · [Rosella Binaural Renderer](module/rosella_binaural_renderer/docs/binaural.md) · [SIMD 派发](module/rosella_binaural_renderer/docs/simd.md)

JustOneCacophony 的 C++ 实现：E-AC-3 JOC 码流解析、对象重建与渲染的执行内核。它从 E-AC-3
同步帧中提取 EMDF、ID14 JOC 参数与 ID11 OAMD 元数据，结合 FFmpeg 解码出的核心 PCM（N=5 或 7）
重建 LFE 与 15 路对象 PCM，并输出 ADM BWF、DAMF、指定扬声器布局的 WAV，或由 Rosella 使用用户提供的
`.personalized_headphone` 模型输出双耳 WAV。

这是研究代码，不是完整、标准兼容或生产级的 JOC 解码器。它只覆盖已实现的码流形态，遇到未知
变体时明确报错，而不是假装一切都很和谐。

## 构建

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

Windows（MSVC / VS 2022，静态 CRT）、Linux 与 macOS 由 `.github/workflows/ci.yml` 同时构建并跑
单元测试；本地只验证 MSVC。浮点行为是逐字节验收的一部分，因此不启用 fast-math：MSVC 用
`/fp:precise`，其他编译器用 `-fno-fast-math`。

最重的双耳循环由**运行时派发**：同一份二进制里装多套 ISA 代码，启动时按 CPUID/XGETBV 选最宽
的一套，输出逐字节不变（见 [SIMD 与运行时派发](module/rosella_binaural_renderer/docs/simd.md)）。`JOC_ENABLE_AVX2` /
`JOC_ENABLE_AVX512` 默认均为 ON，控制编译时包含的指令集。以下命令只构建基线版本。

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DJOC_ENABLE_AVX2=OFF -DJOC_ENABLE_AVX512=OFF
```

该版本可在仅支持基线指令集（SSE2）的 x86-64 处理器上运行。

### 路径与编码

库内部所有路径都是 **UTF-8**，只在系统边界转换（`core/foundation/fs_utf8.*`）：Windows 上经
`std::filesystem::path`（内部 UTF-16）落到 `_wfopen`/`CreateProcessW`，其他平台直接是字节。
命令行参数在 Windows 上由 `GetCommandLineW` + `CommandLineToArgvW` 重新解析，控制台设为
UTF-8，因此日文/中文等非 ASCII 路径（含 ffmpeg 子进程与输出文件）都能正常工作；单元测试里有
一条非 ASCII 路径的回归用例守在 `ctest` 里。

## 产物

| 产物 | 说明 |
|---|---|
| `joc_core.dll` | 执行内核：码流解析、JOC/OAMD、DSP、扬声器与双耳渲染、ADM BWF、DAMF 与 WAV 落盘、文件任务、流式接口 |
| `joc_cli.exe` | 文件任务命令行前端 |
| `include/joc_core.h` | 引擎、遥测与文件任务接口（纯 C） |
| `include/joc_stream.h` | 面向嵌入者的流式 push/pull 接口（纯 C，仅包含它即可） |

## 命令行

输入文件是位置参数。**默认输出 5.1 Bed 的 ADM BWF**（21 轨）。`--damf` 默认使用仅含 LFE 的 0.1 Bed（16 轨）。
两种格式都可用 `--bed-layout` 选择 5.1、7.1 或 7.1.2。选用 `--speaker-layout` 或 `--binaural` 时直接渲染 WAV。
未指定 `-o` 时写入可执行文件旁的 `output/`。[导出说明](module/atmos_master_exporter/docs/object-export.md)列出轨道顺序、导入测试和兼容性限制。

**ADM BWF 和 DAMF 均固定导出为 48 kHz、24 位整数 PCM。** 导出器先扫描整段 LFE 和全部对象。仅当最大采样绝对值超过 1 时，才对所有轨道统一衰减，使采样峰值降至 **−0.1 dBFS**。随后量化为 24 位，向零截断，不加抖动。触发衰减时，CLI 会显示衰减量，JSON 报告也会记录。

导出时需在输出目录额外预留约 184 MB/分钟的临时空间。`--keep-raw` 可另存衰减前的 `float32` 音频。`--clip-action` 只适用于直接渲染的 WAV。

```powershell
# 默认导出 ADM BWF
joc_cli input.m4a
#   -> output/input.adm.wav

joc_cli input.m4a --bed-layout 7.1.2 -o out/adm.wav  # 沿用原来的 25 轨
joc_cli input.m4a --damf                             # output/input.atmos 及两份配套文件
joc_cli input.m4a --damf --bed-layout 5.1 -o out/mix.atmos

# 扬声器布局
joc_cli input.m4a --speaker-layout 5.1           # -> output/<名称>.5.1.wav
joc_cli input.m4a --speaker-layout 7.1.4 --speaker-output out/714.wav --speaker-format int24

# 双耳（默认取 <exe>/HRTF/binaural.personalized_headphone）
joc_cli input.m4a --binaural
joc_cli input.m4a --binaural --personalized-headphone HRTF/listener.personalized_headphone
#   -> output/<名称>.binaural.wav
joc_cli input.m4a --binaural --personalized-headphone --rosella-filterbank 2   # 新版 Rosella 滤波器组

# 其它常用开关
joc_cli input.m4a --duration 30 --gain-db -3 --trajectory-mode dense64
joc_cli input.eac3 --metadata-only --print-metadata summary   # 只解析并打印元数据
```

`--speaker-format` / `--binaural-format` 默认 `float32`；`int24` 若会削波按 `--clip-action`
处理（默认 `ask`，非交互终端下需显式给出 `continue`/`float32`/`abort`）。`--duration` 以**秒**
为单位；`--object-delay-samples`、`--speaker-metadata-offset`、`--binaural-tail-seconds`、
`--binaural-tail-threshold`（默认 1e-8，双耳尾音裁切阈值）等默认值与上游一致。命令总是写出
`<输出>.report.json`（`--report-json` 可改路径）。

`--rosella-filterbank 1|2` 选择 Rosella 个性化模型使用的滤波器组：`1`（默认）是 13 taps /
6 slots 的公开滤波器组，`2` 是 11 taps / 3 slots 的捕获版。两者延迟分别为 961 / 448 samples，
系数、历史缓冲与排空长度各自独立。详见 [Rosella 滤波器组](module/rosella_binaural_renderer/docs/rosella_filterbank.en.md)。

**与上游参数的差异**：`--backend python` 与 metadata sidecar（`--metadata-dir`/
`--metadata-cache`/`--metadata-backend sidecar`）在本构建中不可用，给出时立刻报错并说明原因，
而不是静默忽略。本构建额外提供 `--bed`（已解码的 6 或 8 通道交错 float32 PCM，给出后不调用 ffmpeg
解码）、`--work-dir`、`--report-json`、`--dry-run`、
`--quiet`、`--rosella-filterbank`。

## 扬声器布局与声道顺序

`--speaker-layout` 只接受下表 12 个布局，PCM/WAV 的声道顺序就是表里的顺序：

| 布局 | 声道顺序 |
|---|---|
| 2.0 | L, R |
| 3.1 | L, R, C, LFE |
| 4.0 | L, R, Lrs, Rrs |
| 5.1 | L, R, C, LFE, Ls, Rs |
| 6.0 | L, R, Ls, Rs, Lrs, Rrs |
| 7.1 | L, R, C, LFE, Lrs, Rrs, Ls, Rs |
| 5.1.2 | L, R, C, LFE, Ls, Rs, Ltm, Rtm |
| 5.1.4 | L, R, C, LFE, Ls, Rs, Ltf, Rtf, Ltr, Rtr |
| 7.1.2 | L, R, C, LFE, Lrs, Rrs, Ls, Rs, Ltm, Rtm |
| 7.1.4 | L, R, C, LFE, Lrs, Rrs, Ls, Rs, Ltf, Rtf, Ltr, Rtr |
| 9.1.4 | L, R, C, LFE, Lrs, Rrs, Ls, Rs, Ltf, Rtf, Ltr, Rtr, Lw, Rw |
| 9.1.6 | L, R, C, LFE, Lrs, Rrs, Ls, Rs, Ltf, Rtf, Ltr, Rtr, Ltm, Rtm, Lw, Rw |

`4.0` 是本项目补充的 Quad 布局（L R Lrs Rrs）。上表按 [Dolby Equal-Power Speaker Renderer](module/dolby_equal_power_speaker_renderer/README.md)
实际输出排列。7.1、9.1 系列先放后环绕、再放侧环绕。集成时可查询 `layout()->channels`，
详见[扬声器接口](module/dolby_equal_power_speaker_renderer/docs/dolby-equal-power-speaker-renderer.md)。

多声道 WAV 使用 `WAVE_FORMAT_EXTENSIBLE`，`dwChannelMask = 0`：文件不声明 Windows 扬声器位置，
PCM 声道顺序严格按上表，不按掩码位序重排。播放器、ASIO、DAW 或其他设备需要按声道编号自行完成
输出映射；本项目保证各 PCM 声道的内容和编号符合上表，不保证下游播放器自动识别杜比扬声器位置。

`--speaker-layout` 只接受上表 12 个名字；其它名字按未知布局报错。

扬声器渲染从节目元数据读取 warp、trim 和前后平衡。对 4.0、5.1、5.1.2、5.1.4，
warp 0 直接定位，warp 1 在定位前将听音层的纵坐标拉伸为 $Y'=\min(2Y,1)$。
warp 2 和 warp 3 保留原始纵坐标，在具有侧、后两对环绕的中间布局上定位，再分别用
PLIIx（同侧和对侧）或 Standard（Lo/Ro，仅同侧）下混。校准参数按最终目标布局选择。
逐块增益、停用、区域、高度、尺寸、吸附、发散、ISF 基矩阵和 Bed 分配的计算见
[扬声器渲染数学说明](module/dolby_equal_power_speaker_renderer/docs/dolby-equal-power-speaker-renderer-math.md)。

扬声器与双耳渲染器按实际对象平面数取样，支持一帧内多个位置块，按各块的时间和过渡长度调度。当前 JOC 重建输出 1 路 LFE 和 15 个全频段对象槽。ADM 沿用每次更新的首个位置块。DAMF 按块写入事件。两者均对应 15 个全频段对象槽。

## 库集成

C++20 可单独构建 [E-AC-3 Decoder](module/eac3_decoder/README.md) 和 [JOC Rebuilder](module/joc_rebuilder/README.md)。前者目前封装 FFmpeg 命令行，后者通过内存接收基础 PCM，输出[对象音频帧](docs/object-audio.md)。[重建数学](module/joc_rebuilder/docs/joc-rebuilder-math.md)给出帧和子带定义、逐项公式、频带分配表和从输入到输出的算例。

独立的 [Rosella Binaural Renderer](module/rosella_binaural_renderer/README.md) 通过[双耳渲染接口](module/rosella_binaural_renderer/docs/rosella-binaural.md)接收对象帧，输出左右耳交错 PCM。详见[双耳数学模型](module/rosella_binaural_renderer/docs/rosella-binaural-math.md)。

普通 2.0、5.1、7.1 PCM 可通过独立的 [Multichannel PCM Source](module/multichannel_pcm/README.md) 生成同一格式的对象音频帧。每个全频段声道对应一个固定位置对象，LFE 单独保留。C 流接口选择 `JOC_STREAM_IN_PCM_LAYOUT` 即可接入扬声器或双耳渲染，详见[布局与分块规则](module/multichannel_pcm/docs/multichannel-pcm.md)。

引擎与文件任务使用 `joc_core.h`：`joc_task_validate` / `joc_task_execute` 跑一个文件任务并
通过回调返回状态事件。文件任务配置 v5 增加 `bed_layout`，库 ABI 升至 7，仍可读取 v4 配置。`joc_task_result` 的字节数与 SHA-256 在 DAMF 模式下对应 `.atmos` 清单。

播放器或解码组件使用 `joc_stream.h`：调用方按自己的节奏推入 E-AC-3 字节与对应的核心 PCM
（或已重建的 objects16），再拉取渲染后的 PCM。两路输入可分块，结束时须在同一采样处对齐。若节目中途仅切换环绕相移标志，流接口按当前帧切换，文件任务沿用初始配置。

```c
joc_stream_config config = {0};
config.struct_size = sizeof(config);
config.input = JOC_STREAM_IN_EAC3;      /* 或 JOC_STREAM_IN_PCM_OBJECTS16 */
config.output = JOC_STREAM_OUT_SPEAKER; /* 或 BINAURAL / PCM_OBJECTS16 */
config.speaker_layout_name = "5.1";
joc_stream* stream = NULL;
joc_stream_create(&config, &stream);
/* 循环：joc_stream_push(...) / joc_stream_pull(...) */
joc_stream_flush(stream);
joc_stream_destroy(stream);
```

契约：状态实例私有、可并存；同一实例的 push/pull 必须在同一线程；渲染是有状态的，
因此**本版本不提供 seek**——定位需要从流起点重新解码。Rosella 在内部补偿 961 或 448 点的滤波器延迟，按批次交付音频。`joc_stream_flush` 负责排空双耳房间尾音。

## 目录

```text
include/     公共 C ABI：joc_core.h（引擎/文件任务）、joc_stream.h（流式）、eac3joc_core.h（低层 ABI 6）
include/joc/ 共享 PCM、对象音频、扬声器与双耳渲染契约和状态类型
module/      eac3_decoder、emdf、oamd、joc_rebuilder、multichannel_pcm、
             dolby_equal_power_speaker_renderer、rosella_binaural_renderer、
             atmos_master_exporter
core/        api、cli、task、stream 及共享的 foundation
tests/       跨模块集成与公共头文件测试
docs/        对象音频数据模型和跨模块数学概览
```

各组件的 `README.md`、`CMakeLists.txt`、`include/`、`src/`、`docs/` 和 `tests/` 一起维护。链接相应 CMake 目标即可获得头文件路径。手动编译 C++ 客户端时，需同时提供 `include/` 和所用组件的 `module/<组件>/include/`。可从 [EMDF](module/emdf/README.md) 与 [OAMD](module/oamd/README.md) 开始了解元数据解析。

`module/` 下的 QMF、双耳滤波器组和 JOC Huffman 表的来源记录见
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。

ISF 压缩基系数与布局描述以查表方式提供：表数据写在生成头文件 `module/dolby_equal_power_speaker_renderer/src/isf_tables.h` 中，
与代码一起编译进二进制，运行时不读取数据文件。gain、size、priority、位置、divergence
与差分/细化值都在代码中计算，size 核由扬声器布局的 region 几何生成，bed 路由由布局表推导。

## 数学实现

主要文档化阶段：

- dense JOC 差分还原与去量化；
- 参数带到 64 个 QMF 子带的映射；
- 跨帧参数插值（无上一帧时硬切，对象消失后按零矩阵发布）；
- 帧级 JOC 状态机（正常 / 保持 / 硬切 / 核心直通）；
- analysis / inverse QMF、环绕声道延迟与 FIR 状态；
- LFE 1217-sample 延迟与逐点 clipgain 斜坡；
- OAMD Q15 坐标转换；
- 基于目标布局 region 的等功率声像；
- OAMD 元数据应用（每块增益与 inactive、zone/elevation、size 核、snap、divergence、位置细化、priority 尺寸预算、ISF 矩阵、bed 分配）；
- 布局位置补偿与逐样本增益斜坡；
- float32 与 PCM24 输出量化；
- Rosella 双耳渲染，支持两套滤波器组、三种距离模式及独立 LFE 处理。

解码与渲染所用的公式见[数学说明](docs/math.md)。

## 兼容性说明

### `joc_clipgain` 的施加方式

当前实现将 8 位字段拆成 3 位的 `x` 与 5 位的 `y`，计算帧目标 `g = 2^(x−4)·(1 + y/32)`，范围为 0.0625 至 15.75。
复位后第一帧直接使用目标，此后每帧前 256 点从上一帧目标线性过渡。每个载体和 LFE 都在输入端逐点乘以这个增益。
载体随后进入延迟与 QMF 处理，LFE 直接延迟 1217 点。正常输出在合成或延迟后钳位，再乘用户增益。
时变增益不能移到合成后统一相乘。与规范印刷式的差异及数值示例见[重建数学第 3、9 节](module/joc_rebuilder/docs/joc-rebuilder-math.md)。

`object_delay_samples` 默认 **1473**，用于 OAMD 事件对齐。基础 PCM 保留一个音频块的起始偏移时，这一数值涵盖 256 点核心偏移与 1217 点重建延迟。测量条件见[重建数学第 11.2 节](module/joc_rebuilder/docs/joc-rebuilder-math.md)。

### `joc_dmx_config_idx` 0..4

覆盖全部五个档位：$N = 5, 7, 7, 5, 7$，相位开关 $\sigma(k) = (k \in \lbrace 3, 4 \rbrace)$ 同时门控 Ls/Rs 的
$-j$ 旋转与 band-0 21-tap FIR。$N=7$ 档位必须解出 **8 通道**床，并按通道码映射：

| $k$ | 额外那一对 | 解码器给出 8 通道的顺序 | JOC 输入序（床下标） |
|---|---|---|---|
| 1 | Lb/Rb | FL FR FC LFE **BL BR** SL SR | 0 1 2 6 7 4 5 |
| 2 / 4 | Tfl/Tfr | FL FR FC LFE SL SR TFL TFR | 0 1 2 4 5 6 7 |

ffmpeg 侧只在 $N=5$ 档位传 `-ac 6`；$N=7$ 档位不传 `-ac`，保留解码器自身的布局
（`-ac 6` 会把 5.1.2/7.1 下混成 5.1，`-ac 8` 会把 5.1.2 重映射成 7.1，两者都会丢信息）。

**跨层一致性校验**（§11.2）：子流声明的全频段通道数必须等于 $N$，`joc_ext_config_idx` 非零
时报未映射变体，对象数超过 15 时截断到 15 并记入 diagnostics——这几项会改变 DSP 输入，不一致就
拒绝。额外那一对的**身份**只进元数据、不进 DSP（§10.1）：依赖子流 `chanmap` 与 $k$ 不一致、或
OAMD 声明的 bed 布局可以比核心子流实际编码的声道多（例如 9.1.6 bed 只编 5.1 核心），只有核心
声道在 bed 布局里找不到位置才记 diagnostics 并照常解码，床映射按 `chanmap` 的通道码走。
同一音频帧里出现多个含 ID11/ID14 的 EMDF 容器时，按规格 §8.2 + Table 56 的关联规则打分：
OAMD 与 JOC 载荷 groupid 相同且 ID14 能完整解析的优先，其次只看 ID14 能否解析；唯一最高分才用，
其余记入 diagnostics（`emdf/extra_container_ignored`）。额外那一对在 10 槽 ADM 骨架上的落位
（$k = 1 \to 6/7$、$k \in \lbrace 2, 4 \rbrace \to 8/9$）会被记录，但床通道按现行契约不作为输出通道。

### 帧状态与 JOC 解码状态机

每个帧都带一个状态，非零状态按诊断报告。非零状态使该帧不能用于渲染，渲染器因此保持上一帧矩阵或输出
核心 PCM 直通，而不还原该帧的矩阵：2 不支持的下混配置，3 对象数截断到 15，4 未知参数带索引，
5 非法 `offset_ts`，6 字节对齐后存在尾随数据，7 ID14 载荷在 `joc_data` 内提前结束。文件任务对
`joc_dmx_config_idx` 超出 0..4 的输入更早在元数据扫描阶段按不支持变体拒绝。状态 3 仍给出截断后的
对象列表（供诊断），状态 2、4 在出错的头字段处停止解析，状态 7 则保留完整的头、clipgain、序号和
对象参数，只缺对象矩阵。

状态 7 只在 EMDF 容器本身完整时才分类：容器长度越界、或载荷短到连 12 bit 的 `joc_header` 都放
不下仍是传输错误，文件任务与流接口还要求同一容器里的 ID11 载荷能解析。容器完整而载荷在
`joc_data` 中提前结束的帧按无效帧处理（保持上一帧矩阵），文件任务和流接口因此继续解码而不中断，
流接口统计里的 `truncated_joc_frames` 记录这类帧，`joc_check_id14_padding` 对它们仍报
`JOC_ERR_BITSTREAM_TRUNCATED`。

渲染随后按帧级状态机运行：正常、保持、硬切、核心直通。正常渲染期间出现 JOC 参数不可用的帧时
进入保持，继续发布上一帧末的矩阵；连续六个不可用帧只把内部保持状态推进一档、仍保持；出现有效
帧后重新对齐序号。渲染器离开初始状态后序号回到 0、序号不匹配、或声明的核心声道数变化都
触发硬切：所有对象矩阵清零、每个对象的 previous 状态置零，核心声道数变化还清空 LFE 延迟环
但保留 clipgain 斜坡状态。首个有效帧之前，渲染器输出核心 PCM 直通。

首个有效帧之前缺少 JOC EMDF 时，槽 0..7 依次承载 LFE、L、R、C、Ls、Rs 和额外两路，
各自延迟 1217 点，空槽补零。已开始重建后缺帧则沿用上一帧末矩阵处理新声音。
整条输入都缺少有效 JOC 时无法确定布局。载荷内部截断单独计入 `truncated_joc_frames`。
时序、增益和错误恢复见[重建数学](module/joc_rebuilder/docs/joc-rebuilder-math.md)。

## 许可

MIT，见 [LICENSE](LICENSE)；第三方来源与专利边界见
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。
