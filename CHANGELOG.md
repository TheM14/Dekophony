# 更新日志

[English](CHANGELOG.en.md)

## v2.3.0

**每个对象都可以在播放过程中独立切换双耳模式。** 通过对象音频帧传入 Off、Near、Mid 或 Far，Rosella 按指定的采样时刻切换模式，ADM BWF 和 DAMF 导出器则按实际用到的模式自动分轨。

### Rosella 双耳渲染

- 模式切换独立于位置变化。即使对象静止，也可以在处理块内切换模式。各距离档保留独立的滤波历史，切换后已有的房间混响自然衰减。
- 选择 Off 时，Rosella 根据对象的水平位置，按等功率声像法将干声分配到左右耳，并与经过滤波的信号保持时间对齐。未指定模式的对象仍使用渲染器配置，默认为 Mid。

### ADM BWF 与 DAMF 导出

- 导出器按首个对象帧确定整份母版的全频对象数，支持 0 至 118 个输入对象。E-AC-3 JOC 重建仍输出 15 个全频对象槽和 1 路 LFE。
- 每个对象按实际使用的双耳模式分轨。例如 Near → Mid → Near 只占两轨，第二次进入 Near 时复用原轨。各轨保留完整的空间轨迹，每个采样只写入当前模式对应的轨道。LFE 始终只写一次。
- 分轨后最多支持 118 条对象轨，含 Bed 最多 128 轨。超限时导出器会报错并指出所需的对象轨数。文件任务在导出完成后报告总轨数和每轨采样数。
- ADM BWF 的节目名由 `EAC3JOC_Export` 改为 `Atmos_Master`。

### 开发接口与文档

- C++ 的 `ObjectRenderState` 新增可选字段 `binaural_mode`，省略时沿用该对象上一次设置的模式。切换模式无需增加输入 PCM 平面。
- 对象帧 C ABI 升至 v2，新版接收端仍可读取 v1 帧。C++ 的 `FrameWriter` 仅对含模式命令的帧使用 v2，其余帧继续使用 v1。
- `dekophony_object_frame_init` 默认创建 v2 帧。直接构造 C 帧并对接仅支持 v1 的接收端时，需省略模式命令并将 `abi_version` 设为 `DEKOPHONY_OBJECT_AUDIO_ABI_V1`。
- 补充 Rosella 模式切换与滤波状态的数学说明，新增英文版 ADM BWF 与 DAMF 导出指南。

## v2.2.0

**支持读取 Blu-ray 模式下生成的 `.eb3` 文件。** 扫描元数据、渲染音频或导出母版前，无需手动移除时间码。

### 文件输入与 JOC 重建

- 解复用器按文件内容识别每组音频帧前的 16 字节时间码头，保留核心子流和依赖子流，按采样数确定播放时间。未嵌入时间码的文件仍按裸流读取。
- 修复 EMDF 元数据跨音频块存放时 JOC 重建器可能误读矩阵参数的问题。旧版即使解析成功，也可能将片段之间的音频数据当作元数据。现在先按顺序拼接同一 E-AC-3 同步帧内的各段，再提取 JOC 和 OAMD 载荷。

### 输出文件校验

- 在支持相应 SHA 指令的 x86-64 和 ARM64 处理器上自动加速 SHA-256 计算，其他处理器继续使用通用实现。
- 校验时若无法打开或完整读取主输出文件，文件任务将报告 I/O 错误，避免返回仅基于部分文件内容计算的校验值。

### 系统兼容性与发布包

- Linux 发布包改用 Ubuntu 22.04（glibc 2.35）构建，macOS 部署目标降至 13.3，以便在较早的系统上运行。
- GitHub Actions 构建产物和发布压缩包的名称均加入版本号，例如 `dekophony_v2.2.0_linux.zip`。使用固定文件名下载发布包的脚本需相应更新。

### 开发接口与文档

- 新增 C++ 接口 `dekophony::eac3::read_skip_fields` 和 `dekophony::emdf::parse_fragments`，可在不合成 PCM 的情况下定位音频块中的 `skipfld` 字段并解析分段元数据。现有 C 接口 `dekophony_extract_payload` 也支持提取跨字段的载荷，C ABI 保持不变。
- 补充 Rosella Public 滤波器组的系数来源、10 抽头 QMF 合成核的独立复现方法和误差测量结果。内置系数未变。
- 在 E-AC-3 系数表旁标注对应的标准版本和表号，移除测试套件中依赖外部资料的表格提取与转储工具。

## v2.1.0

**内置 E-AC-3 解码器和容器解复用器。** 读取 JOC 元数据、渲染音频和导出母版均无需安装 FFmpeg。解码器按需生成基础 PCM，省去了整条音轨的临时 PCM 文件。

### 文件输入与选轨

- 支持直接从 MP4/M4A、分片 MP4、Matroska（MKV/MKA）和 MPEG-TS/M2TS 提取 E-AC-3 音轨。单独读取分片 MP4 媒体段时，可用 `--init-segment` 指定初始化段。
- 新增选轨参数。用 `--audio-language` 设置首选语言，或用 `--audio-track` 指定 MP4 轨道 ID、Matroska 轨号或 TS PID。用 `--program` 可限定 TS 节目。
- 支持读取显示时间偏移表（`ctts`）未覆盖全部样本或含有多余偏移记录的 MP4/M4A 文件。

### 命令行管道

- 用 `-` 代替文件名，可从标准输入接收外部解复用器输出的 E-AC-3 裸流。程序暂存压缩码流，接收完毕后使用其中的 JOC 元数据渲染音频或导出母版。
- 支持边接收边渲染 48 kHz 多声道 WAV 和无头交错 float32 PCM。WAV 自动识别声道数，无头 PCM 用 `--input-format f32le` 和 `--input-layout` 指定格式及布局（2.0、5.1 或 7.1）。

### 开发接口与迁移

- 新增 C++ 流式解码器 `RawDecoder`，可分批接收压缩数据，按原始采样率输出多声道 PCM，并提供声道位置、采样时间戳和错误隐藏状态。
- 新增 C++ 解复用接口，可从文件、内存或支持随机读取的回调中提取音频包及其时间戳。
- 移除 `--ffmpeg`、文件任务配置中的 `ffmpeg_path` 和旧解码器工厂。创建内置解码器时，C 调用方改用 `dekophony_eac3_create_default`，C++ 调用方改用 `make_default_decoder()`。
- 用 `dekophony_eac3_input_create_selected` 替代 `dekophony_eac3_input_create`。该函数和新增的 `dekophony_task_execute_with_input` 均接受 `dekophony_input_selection`，传入 `NULL` 时自动选轨。
- 文件任务配置 `dekophony_task_config` 升至 v6，E-AC-3 模块 ABI 升至 2。文件任务不再接受 v4、v5 配置。使用文件任务或直接调用该模块的应用需用新版头文件重新编译并链接。

### 问题修复

- 修正元数据扫描、扬声器渲染和 ADM BWF、DAMF 导出任务报告中的 OAMD 载荷计数（`oamd_payloads`）。

## v2.0.0

**JustOneCacophony 更名为 Dekophony。** 本次重构将对象音频的生成、渲染和导出拆成可独立调用的组件。开发者可以直接向渲染器提供自己的对象音频，也可以接收 JOC 重建结果，交给自己的渲染器或导出器处理。

### 模块化与统一接口

- E-AC-3 解码、JOC 对象重建、多声道 PCM 音源、等功率扬声器渲染、Rosella 双耳渲染和 Dolby Atmos 母版导出分别提供独立的构建目标与共享库。应用可以只链接需要的组件。
- 统一对象音频帧 `ObjectAudioFrame`，将对象 PCM、空间元数据和采样时间一起传递。跨共享库调用使用对象音频 C ABI v1 的 `dekophony_object_frame`，可直接借用音频缓冲区，无需写出中间文件。
- 流式接口支持直接输入对象帧，也支持通过回调接收 JOC 重建或多声道 PCM 映射生成的对象帧。
- E-AC-3 解码器通过统一的基础 PCM 接口连接 JOC 重建器。v2.0.0 的默认后端调用 FFmpeg，替换解码后端无需改动下游组件。

### 渲染与母版导出

- 主命令行工具现在可以直接读取 2.0、5.1 和 7.1 WAV，将各声道映射到固定位置，再渲染为扬声器或双耳音频。
- 新增 DAMF 导出（`--damf`），默认使用仅含 LFE 的 0.1 Bed。若接收端不支持该布局，可用 `--bed-layout 5.1` 切换。
- ADM BWF 默认声床从 7.1.2 改为 5.1。对于 15 个对象，输出从 25 轨减至 21 轨。需要原有轨道布局时，使用 `--bed-layout 7.1.2`。
- 两种母版均以 48 kHz、24 位 PCM 写出。若任一轨的采样峰值超过满刻度，导出器会等量衰减全部轨道，将量化前的峰值降至 −0.1 dBFS，并报告衰减量。

### 相较 1.x 的主要变化

- 命令行工具由 `joc_cli` 更名为 `dekophony`。请同步更新脚本，并将 CLI 与同一版本的 `dekophony_core` 和六个组件共享库一起部署。
- 双耳渲染统一使用 Rosella，移除 `.jochrtf` 支持。请通过 `--personalized-headphone` 指定 `.personalized_headphone` 模型。
- 高层 C 接口由 `joc_*` 迁移到 `dekophony_*`。与 v1.3.4 相比，核心 ABI 版本号由 6 变为 8，低层 `ejoc_*` ABI 版本号由 4 变为 6。请使用同一版本的头文件重新编译并链接。发布包保留 `lib/`，配套 C 头文件可从对应版本的源码通过 `cmake --install` 安装。
