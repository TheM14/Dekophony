# Dolby Equal-Power Speaker Renderer

[English](README.en.md) · [独立构建](#独立构建) · [C++ 接口](#组件边界) · [布局与声道顺序](#输出与声道顺序) · [共享库 C 接口](#共享库-c-abi-v1) · [数学模型](docs/dolby-equal-power-speaker-renderer-math.md)（[EN](docs/dolby-equal-power-speaker-renderer-math.en.md)）

本模块实现杜比等功率扬声器渲染算法，将带空间元数据的对象音频渲染成 2.0 至 9.1.6 共 12 种布局的多声道 PCM。输入来自 [JOC Rebuilder](../joc_rebuilder/README.md)、[Multichannel PCM Source](../multichannel_pcm/README.md) 或调用方构造的 [`ObjectAudioFrame`](../../docs/object-audio.md)。模块处理动态对象、固定 Bed、ISF 声场、节目校准和跨帧增益过渡。

“等功率”描述点声源在相邻扬声器间的增益分配。对象位于两者正中时，两路振幅增益均为 $1/\sqrt{2}$，平方和为 1。节目校准、环绕下混和多个对象叠加仍会改变输出电平。

输入为 48 kHz 平面 float32，输出为同采样率、同长度的交错 float64。各布局的声道顺序见[输出表](#输出与声道顺序)。

## 独立构建

从仓库根目录执行。需要 CMake 3.20 以上、C++20 编译器及仓库公共头文件。布局和 ISF 系数随模块编译，无需 FFmpeg、码流解析器、JOC 重建器、双耳渲染器或外部声学资源。

```sh
cmake -S module/dolby_equal_power_speaker_renderer -B build/dolby-equal-power -DDEKOPHONY_BUILD_TESTS=ON
cmake --build build/dolby-equal-power --config Release
ctest --test-dir build/dolby-equal-power -C Release --output-on-failure
```

## 最小调用示例

链接 CMake 目标 `dolby_equal_power_speaker_renderer`。下面在前方左端放一个单位增益的点对象，向它送入一个幅度为 0.25 的脉冲。第一对输出采样应为左 0.25、右 0。

```cpp
#include "dekophony/dolby_equal_power_speaker.h"

int main() {
    dekophony::dolby_equal_power::Renderer implementation;
    dekophony::speaker::Renderer& renderer = implementation;
    dekophony::speaker::Options options;
    options.layout = "2.0";
    if (!renderer.open(options).ok()) { return 1; }

    dekophony::audio::ObjectAudioFrame frame;
    frame.frame_samples = 32;
    frame.object_count = 1;
    frame.pcm_planar.resize(64);  // 平面 0 留给 LFE，平面 1 是对象
    frame.pcm_planar[32] = 0.25f;
    auto& scene = frame.metadata.emplace();
    scene.object_count = scene.block_count = 1;
    scene.blocks.push_back({0, 0});
    scene.objects.resize(1);
    scene.objects[0].blocks.emplace_back().render.qx = 0;

    std::vector<double> pcm;
    if (!renderer.render(frame, pcm).ok()) { return 2; }
    return pcm.size() == 64 && pcm[0] == 0.25 && pcm[1] == 0.0 ? 0 : 3;
}
```

更换算法时，可替换示例中 `implementation` 的类型，参见 [C++ 接入与迁移](#c-接入与迁移)。

## 组件边界

此处的布局表、Trim、Warp 和事件调度规则仅适用于杜比等功率实现。

[`dekophony::speaker::Renderer`](../../include/dekophony/speaker_renderer.h) 是通用 C++20 接口。`dekophony::speaker::Options` 传入目标布局和可选的初始设置，`dekophony::speaker::Layout` 描述输出声道顺序。静态库 `dolby_equal_power_speaker_renderer` 提供具体类 `dekophony::dolby_equal_power::Renderer` 和本实现的布局查询函数。每个实例处理一个节目、一种输出布局。调用方在本线程按时间顺序操作实例，可为不同节目创建独立实例。输入和输出都在内存中，组件无需访问媒体文件、解码器、EMDF/OAMD 解析器、双耳渲染器或音频设备。

| 操作 | 约定 |
|---|---|
| `dekophony::dolby_equal_power::layouts()` | 返回 `std::span<const dekophony::speaker::Layout>`。表、名称与声道名均具静态存储期。 |
| `dekophony::dolby_equal_power::find_layout(name)` | 精确匹配带点的布局名，未知名称返回 `nullptr`。 |
| `open(options)` | 必填 `options.layout`。成功后从采样 0 开始，清空原节目状态。创建失败保留先前实例状态。 |
| `layout()`、`output_channels()` | 取得当前描述和声道数。打开前分别为 `nullptr` 和 0。 |
| `render(frame, pcm)` | 只读借用 `const audio::ObjectAudioFrame&`。成功时覆盖调用方的 `std::vector<double>&`，不保留输入帧或输出缓冲区的引用。 |
| `render_view(view, pcm)` | 直接读取 `audio::ObjectAudioFrameView`，供[跨共享库的输入](../../docs/object-audio-abi.md)使用。与 `render` 共用渲染路径和时间轴。 |
| `reset()` | 保留布局、偏移设置，恢复初始 trim，清空目标矩阵、斜坡、缓存的 ISF 基和采样计数。 |

## 输入与状态

- `sample_rate` 固定 48000。首帧 `pts_samples = 0`，下一帧加上本帧的 `frame_samples`。长度须为正，支持短帧。调用者负责给出有限的 PCM 样本。
- `pcm_planar` 由 `object_count + 1` 个等长 float32 平面组成，平面 0 始终预留给 LFE。对象槽数由本帧确定，不限于 15。无 LFE 时将平面 0 置零。
- `metadata` 可省略。初始化后、第一次目标生效前，仅有 LFE 的布局会把平面 0 直送对应声道。已有目标时，省略场景会延续目标和斜坡。需要静音时应设置 `not_active` 或输入零采样。零声明场景也不会清空旧目标。
- `Scene` 按 Bed、ISF、动态对象的顺序声明。每个对象都要有 `block_count` 份状态，与 `blocks` 的共享时间表对应。只需动态对象时可保持默认的 `ProgramState`。固定声道须给出 `num_bed_objects` 与有序 `bed_labels`，包含 LFE。动态节目首项为 LFE 时，可通过 `dynamic_object_only`、`lfe_present` 和一个 Bed 声明表示。ISF 的 `isf_idx` 和 `num_isf_objects` 必须成对匹配。
- LFE 和 LFE2 共用平面 0，其余声明从平面 1 起顺序取样。没有对应 PCM 的声明仍更新增益，混音贡献为零。未配对的额外 PCM 不进入混音。声明数量或平面映射变化会重建增益矩阵。
- 位置、尺寸、发散使用公共模型的 Q15 整数，水平两轴、尺寸和发散为 0 至 32767，高度为 −32767 至 32767。省略属性时为前方中央的活动点源，`gain_q = 4096`，无尺寸、发散或吸附。`size_mode = 1` 时把同一个值写入三个轴。生产接口对参与尺寸计算的对象数量不设预算上限。

### 时间与校准

`Options::metadata_offset` 为空时使用本帧 `object_delay_samples`，显式给值会**替换**该补偿，包括显式 0。有场景时有效范围为 0 至 `frame_samples`，单位为采样。偏移影响目标切换，PCM 输出长度和 PTS 不变。

扬声器沿用历史调度。对齐前的局部时间为 `metadata_offset + Scene::sample_offset + blocks[b].block_offset_samples`，其中第一项指最终选用的补偿。最后一项已包含元素偏移，因而在此路径上元素偏移出现两次，`outer_offset` 不参与。不要为此修改公共帧。自建场景可令 `sample_offset = 0`，直接用块偏移给出相对时刻。

目标按节目起点起算的 32 点网格就近取整，正好居中时取早。已经输出的采样不能回写。帧结束时仍未到达的目标按时间顺序写入斜坡状态，下一帧继承最终状态。建议保留源的元数据帧边界。只拆分没有新事件的连续音频时，斜坡相位可跨短帧延续。具体算例见[数学说明第 9 节](docs/dolby-equal-power-speaker-renderer-math.md)。

`Options::initial_trim` 可预置 `audio::ProgramTrim`，缺省采用 warp 0 和布局的默认校准。`Scene::has_trim` 为真时整份更新，影响本次及后续的目标计算。仅更新 trim 不重算已生效的旧矩阵。无更新时沿用上一份配置。`disable_per_object` 按声明序号索引，现有字段只覆盖前 16 项，其余项按未旁路处理。

`ProgramTrim::warp_mode` 和 `global_trim_mode` 是两个独立字段。前者控制定位或环绕下混，后者选择校准方式。对 4.0、5.1、5.1.2、5.1.4，`warp_mode` 的四个值如下。

| 值 | 处理 |
|---|---|
| 0 | 在目标布局直接定位。 |
| 1 | 定位前将听音层的纵坐标映射为 $Y'=\min(2Y,1)$，上层和位置补偿保留原始纵坐标。 |
| 2 | 按原始纵坐标在中间布局定位，再用 PLIIx 将后环绕分配到同侧和对侧环绕。 |
| 3 | 按原始纵坐标在中间布局定位，再用 Standard（Lo/Ro）将后环绕仅加到同侧环绕。 |

其余布局均直接定位。6.0 可作为独立目标布局，启用校准，也可作为 4.0 在模式 2、3 下的中间布局。作为中间布局时，校准配置仍由最终目标 4.0 决定。传给 `render` 的对象帧应保留原始坐标。下混矩阵与同一输入的四种输出见[数学说明第 8、10 节](docs/dolby-equal-power-speaker-renderer-math.md)。

## 输出与声道顺序

对 $N$ 个输入采样和 $J$ 个输出声道，返回 $NJ$ 个 float64。第 $n$ 个时刻第 $k$ 路在 `pcm[n * J + k]`，名称是 `layout()->channels[k]`，下标从 0 开始。没有补帧、尾音冲刷、限幅或全局归一化。多个对象叠加时幅度可超过 1。写 WAV 或转换为整数 PCM 时由外层处理。

| 布局 | 交错 PCM 声道顺序 |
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

L/R 为左右，C 为中置，s 为环绕，rs 为后环绕，w 为前宽，tf、tm、tr 为顶前、顶中、顶后。4.0 是本工程的 Quad。LFE 为独立低频效果通道。7.1 和 9.1 系列在输出中先放后环绕、再放侧环绕。9.1.6 先放顶后、再放顶中。表中列的是现有混音器的输出，输入 PCM 布局、内部几何表、母版轨道各有自己的顺序。

[文件任务的 WAV 写入器](../../core/task/wav_writer.cpp)在超过两声道时采用 `WAVE_FORMAT_EXTENSIBLE`，`dwChannelMask = 0`。文件保留表中的 PCM 顺序。播放器或工作站需按声道编号指定输出位置。这里的布局与[母版 Bed 轨序](../atmos_master_exporter/docs/object-export.md)各有独立定义。

## 错误与恢复

`open`、`render`、`reset` 返回 `dekophony::Status`。先检查 `ok()`，失败时查看 `code()`、`stage()`、`message()`。错误阶段是渲染。失败的输出应丢弃。

| 错误 | 常见原因 |
|---|---|
| `DEKOPHONY_ERR_STATE` | 尚未打开就渲染或复位。 |
| `DEKOPHONY_ERR_LAYOUT_UNSUPPORTED` | 布局为空或未知。 |
| `DEKOPHONY_ERR_INVALID_ARGUMENT` | PCM 或场景形状错误、时间中断、动态属性超出 Q15、偏移越界、warp 超出 0 至 3、显式校准非有限或平衡超出 $[-1,1]$。 |
| `DEKOPHONY_ERR_OAMD_UNSUPPORTED_VARIANT` | Bed 数与标签不符、已指明的分组数量之和不符、ISF 配置与声明数不匹配。 |
| `DEKOPHONY_ERR_NOT_SUPPORTED` | 需要校准的布局遇到保留的全局 trim 模式。 |

帧形状、PTS 和 Q15 在渲染前检查，可更正后重新提交同一帧。调度阶段才发现的节目结构错误可能发生在部分混音之后，须先复位并从节目开头重放。渲染器会分配存储空间，没有硬实时保证。

## 文件任务与流式接口

[文件任务](../../core/task/task.cpp)保留前 64 帧的 trim 探测，把结果作为 `initial_trim` 传入。[流接口](../../core/stream/stream.cpp)随帧接收更新。现有 C 配置中 `speaker_metadata_offset = 0` 表示沿用默认值，普通文件与旧对象流为 1473，多声道 PCM 输入流为 0，完整对象帧输入使用帧内的 `object_delay_samples`。C 流接口把扬声器输出转为 float32，多声道 PCM 的短尾帧由适配层在渲染前补至 1536 点，以容纳落在补零段的偏移。[`dekophony::dolby_equal_power::Renderer` 会话](src/renderer_session.cpp)把对象帧交给模块内部的 [`SceneRenderer`](src/scene_renderer.h)。旧 `ejoc_speaker_*` C 函数使用[内核文件](src/speaker_kernel.cpp)中的 `InterleavedRenderer`，保留固定槽数、交错 PCM 与独立位置输入。

## C++ 接入与迁移

原来直接构造 `dekophony::speaker::Renderer` 的调用方，改为包含 `dekophony/dolby_equal_power_speaker.h` 并构造 `dekophony::dolby_equal_power::Renderer`。CMake 链接目标从 `speaker_renderer` 改为 `dolby_equal_power_speaker_renderer`。原有 `Options`、`Layout` 以及帧处理方法仍按原方式使用。CLI 的布局参数不变。C 接口的链接要求见[应用集成指南](../../docs/integration.md)。

自定义类可用任意名称实现 `dekophony::speaker::Renderer`。上层通过接口调用 `open`、`layout`、`output_channels`、`render` 和 `reset`。各实现自行选择布局、声像定位和元数据处理方式。`layouts` 与 `find_layout` 属于当前实现的辅助函数，其他实现可用自己的方法查询布局。[上层组装](../../core/speaker_backend.cpp)集中处理文件任务和流的实例创建及文件任务的布局校验。接入其他实现时在这里选择具体类型和布局检查方式，并将其 CMake 目标链接到 `dekophony_core`。启用内部测试或开发工具时，`dekophony_core_impl` 也需要链接该目标。主 CLI 通过共享库调用渲染器。核心通过[转发函数](../../core/api/speaker_legacy.cpp)保留低层 ABI 6，现有 `ejoc_speaker_*` 调用由同一扬声器库执行。

## 共享库 C ABI v1

链接 `dekophony_equal_power` 并包含 [C 头文件](include/dekophony_equal_power.h)。调用 `dekophony_equal_power_abi_version()` 核对版本。`dekophony_equal_power_layout(name, &channels)` 返回声道数，0 表示不支持。声道名指针在库卸载前有效。调用 `dekophony_equal_power_create(name, offset, trim, &session)` 建立会话，可选偏移和初始 Trim 均可传空。空偏移按帧取值，指向 0 的偏移会显式覆盖帧内值。

为每帧分配或复用至少 `frame_samples × 声道数` 个 double。`dekophony_equal_power_render(session, &frame, pcm, capacity)` 用元素数表示容量，输出按采样交错。输入和输出仅在调用时借用。复用前调用 `dekophony_equal_power_reset`，最后用 `dekophony_equal_power_destroy` 释放。失败时在同一线程下一次状态调用前读取 `dekophony_equal_power_last_error(&stage)`。

## 实现与验证

- [数学说明](docs/dolby-equal-power-speaker-renderer-math.md)推导从位置到目标矩阵、增益斜坡和逐采样混音的过程。
- [杜比等功率实现头文件](include/dekophony/dolby_equal_power_speaker.h)与[独立测试](tests/test_speaker_renderer.cpp)给出完整调用方式。[ISF 表测试](tests/test_speaker_isf.cpp)单独检查布局、行列索引与系数。
