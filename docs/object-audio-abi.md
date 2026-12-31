# 对象音频 C ABI

[对象帧、坐标与时钟](object-audio.md) · [C 头文件](../include/dekophony_object_audio.h) · [应用集成](integration.md)

对象音源每次交付一帧，渲染器或导出器可在调用期间读取该帧的所有平面和场景。对象帧适用于同一进程中使用相同平台 C ABI 的组件。两端可以分别管理自己的 C++ 运行库。仅使用数据结构、回调和头文件内的辅助函数时，无需链接 `dekophony_core`。

## 生命周期与版本

- 接收方先调用 `dekophony_object_frame_validate`。`struct_size` 必须精确匹配，接受 v1 和 v2。版本覆盖所有嵌套记录和数组元素，独立于核心 ABI 8 和低层 ABI 6。
- `dekophony_object_frame_init` 默认产生 v2。v2 在 `dekophony_object_state` 的原尾部填充区使用两个字节，记录仍为 36 字节。读取 v1 时忽略这两个字节。`audio::abi::FrameWriter` 对不含模式命令的帧仍发送 v1，含命令时发送 v2。直接构造 C 帧且需要对接旧接收端时，仅在没有模式命令时可设 `abi_version = DEKOPHONY_OBJECT_AUDIO_ABI_V1`。旧接收端会拒绝 v2。
- 帧、PCM、场景及其所有数组归发送方所有。同步调用返回前，发送方必须保证数据可读且不变。接收方只读，需要跨调用保存的内容由接收方复制。任何一方都不得释放对方的内存。把裸结构写盘或传给其他进程会留下无效指针。
- `dekophony_object_frame_callback(context, frame)` 使用 `DEKOPHONY_CALL`，Windows 下为 `__cdecl`。返回 `int32_t`，取值见[状态码](../include/dekophony/error.h)。返回 `DEKOPHONY_OK` 表示整帧已接收。异常必须在所属模块内处理。
- 结构错误返回 `DEKOPHONY_ERR_INVALID_ARGUMENT`，同尺寸但版本不支持返回 `DEKOPHONY_ERR_NOT_SUPPORTED`。检查涵盖长度关系、必要指针和枚举范围。调用方仍须确保每段内存具有声明的实际长度，接收方按自身要求检查时间连续性和属性范围。

## 帧和场景

所有时间量按每声道采样点计。用 `dekophony_object_frame_init` 初始化帧，默认 48 kHz、每平面 1536 点、起点及偏移为零。短帧按实际长度设置 `frame_samples`。连续帧的 `pts_samples` 从 0 开始，每次增加上一帧的实际长度。`outer_offset` 有符号，`object_delay_samples` 单独传入，发送方不预先移动 PCM 或 PTS。

| 记录 | 数组和索引 |
|---|---|
| `frame` | `pcm_count` 以 float32 元素计，等于 `(object_count + 1) * frame_samples`。平面 `p` 从 `pcm_planar + p * frame_samples` 开始。平面 0 固定为 LFE，缺席时填零。 |
| `metadata` | 空指针沿用上一场景。非空时 `scene.object_count` 包含 Bed、ISF 和动态对象的全部声明，可与 `frame.object_count` 不同。`object_kinds[i]` 使用 `DEKOPHONY_OBJECT_*`。 |
| `scene.blocks` | 长度为 `block_count`。所有声明共用同一组块时刻和斜坡长度。块偏移已包含 `sample_offset`。 |
| `scene.states` | 长度 `state_count = scene.object_count * scene.block_count`。声明 `i` 在块 `b` 的完整状态位于 `i * block_count + b`。使用 64 位算术计算长度和下标。 |
| `states[j].has_binaural_mode` | v2 中为 0 时保持前值，为 1 时读取 `binaural_mode`，使用 `DEKOPHONY_OBJECT_BINAURAL_OFF/NEAR/FAR/MID` 常量（0/1/2/3）。显式 0 与省略不同。见[采样时刻与继承](object-audio.md#逐对象双耳模式)。 |
| `scene.program` | 可省略。`bed_labels` 按声明顺序排列，共 `bed_label_count` 项。LFE 和 LFE2 对应共享平面 0，余下声明依序匹配平面 1 起的对象，详见[平面映射](object-audio.md#声明与平面的对应关系)。 |
| `scene.trim` | 空指针表示没有新的校准记录。保留 warp、全局模式、九项配置及前 16 个旁路标志。此标志数组长度与可传递的 PCM 平面数无关。 |
| `scene.size_mismatch` | `mismatch_count` 项解析诊断，自建场景通常为空。 |

长度为零的数组可传空指针。标志用 0 或 1。全零初始化适合场景和时间块。请用 `dekophony_object_state_init` 设置对象默认值，包含单位增益 4096、优先级 32767、正前方坐标 (16384, 0, 0) 和启用高度。显式增益 0 表示静音。需要节目分配时用 `dekophony_object_program_init` 将无声明的动态对象数和 ISF 索引设为 −1。

## C++20 适配

[头文件适配器](../include/dekophony/object_audio_abi.h)可分别编进两个模块。发送方对持有数据的 `ObjectAudioFrame` 调用 `view()`，用 `FrameWriter` 展开嵌套的场景数组。接收方用 `FrameReader` 恢复本地场景，得到只读 `ObjectAudioFrameView`。两次转换中 `plane(p)` 都指向发送方原有的 PCM。一次同步调用无需复制音频。

```cpp
#include "dekophony/object_audio_abi.h"

int32_t send_frame(dekophony::audio::abi::FrameWriter& writer,
                   const dekophony::audio::ObjectAudioFrame& input,
                   dekophony_object_frame_callback receive, void* context) {
    if (!receive) { return DEKOPHONY_ERR_INVALID_ARGUMENT; }
    dekophony_object_frame frame{};
    auto code = writer.write(input.view(), frame);
    if (code != DEKOPHONY_OK) { return code; }
    return receive(context, &frame);
}
```

接收端在回调内声明 `dekophony::audio::ObjectAudioFrameView view`，检查 `reader.read(frame, view)` 的返回值再读取 `view.plane(p)` 和 `view.metadata`。按实例复用适配器可重复使用元数据数组容量。同一实例的下次转换或析构会让先前借用的记录失效。每个并发处理的节目应各用一个实例。

两种内置渲染器都提供 `render_view(view, output)`，与 `render(frame, output)` 进入同一条计算路径。第三方 C++ 实现若只覆盖 `render`，基类会先用 `audio::copy_frame` 建立拥有数据的副本。覆盖 `render_view` 即可避免这次复制。新增虚函数后请重新编译使用这些 C++ 类的程序。跨共享库时只传 C 结构。

## 跨组件传递时的对象帧有效期

[六个动态库](../module/README.md#共享库)中，E-AC-3 解码器交付[交错基础 PCM](../include/dekophony_core_pcm.h)，JOC 重建器和多声道 PCM 音源交付本页定义的平面对象帧。后者可直接传给 `dekophony_equal_power_render`、`dekophony_rosella_render` 或 `dekophony_atmos_master_write`。各接收端仍会核对支持的声道数、帧长和时间线。

- **JOC**　从 `dekophony_joc_output_frame` 获取帧。需要排队时，为每个在途帧保留一个[独立输出缓冲区](../module/joc_rebuilder/README.md#动态库与输出缓冲区)。等所有消费者读完再复用或销毁它。
- **多声道 PCM**　`dekophony_multichannel_pcm_pull` 在调用方提供的结构中写入借用指针。在下一次 `pull`、`reset` 或销毁音源前消费完该帧。末帧可以短于 1536 点。
- **核心流**　音源回调期间可以同步调用下游。回调返回后若仍需访问数据，应事先复制所需的 PCM 和元数据。单独复制帧头不能延长其指针的寿命。

## 核心库的对象帧输入

在[流配置](../include/dekophony_stream.h)中选择 `DEKOPHONY_STREAM_IN_OBJECT_FRAME`，输出选择 `DEKOPHONY_STREAM_OUT_SPEAKER` 或 `DEKOPHONY_STREAM_OUT_BINAURAL`，按原方式指定布局或耳机模型。用 `dekophony_stream_create` 创建后，逐帧调用 `dekophony_stream_push_object_frame(stream, &frame)`。该入口每次同步处理完整的一帧，保留真实帧长。首帧 PTS 必须为零，重复或跳跃的 PTS 会被拒绝。

默认使用每帧自己的 `object_delay_samples`。非零的流配置 `speaker_metadata_offset` 可覆盖扬声器偏移，非零的流配置 `object_delay_samples` 可覆盖双耳偏移。继续遵守渲染器约束，例如 Rosella 的平面数在同一节目内保持不变。扬声器收到新场景时，偏移不能大于该帧长度。

每次提交后用 `dekophony_stream_pull` 取出可用的交错 float32。双耳渲染可能延后给出多帧。末尾调用 `dekophony_stream_flush` 再读至空，复用时先 `dekophony_stream_reset`。[可编译的 C 示例](../tests/test_object_stream.c)演示 37 点短帧和沿用前一帧的位置。

## 核心库的对象帧输出

选择 `DEKOPHONY_STREAM_OUT_OBJECT_FRAME`，调用 `dekophony_stream_create_object_source` 创建音源。传入 `DEKOPHONY_STREAM_IN_EAC3` 时仍须由宿主提供相互对齐的码流字节和 5.1 或 7.1 基础 PCM。选择 `DEKOPHONY_STREAM_IN_PCM_LAYOUT` 可将多声道 PCM 映射为固定位置对象。两种音源都用原来的 `dekophony_stream_push` 送入数据。

下例把一个音源接到另一个已创建的 `IN_OBJECT_FRAME` 渲染流。外部渲染器也可以直接在 `forward_frame` 内读取平面和场景。

```c
#include "dekophony_stream.h"

static int32_t DEKOPHONY_CALL forward_frame(void* context, const dekophony_object_frame* frame) {
    return dekophony_stream_push_object_frame((dekophony_stream*)context, frame);
}

dekophony_error open_source(dekophony_stream* renderer, dekophony_stream** source) {
    dekophony_stream_config input = {0};
    input.struct_size = sizeof(input);
    input.struct_version = DEKOPHONY_ABI_VERSION;
    input.input = DEKOPHONY_STREAM_IN_EAC3;
    input.output = DEKOPHONY_STREAM_OUT_OBJECT_FRAME;
    return dekophony_stream_create_object_source(&input, forward_frame, renderer, source);
}
```

1. 一次 `push` 或 `flush` 可同步交付零帧到多帧。回调和上下文须保持有效直到销毁音源。回调期间禁止重入或销毁正在交付帧的音源。回调失败会终止交付，错误码向上传递。恢复时复位音源和消费端，从节目起点重新开始。
2. 音源通过回调交付全部结果，`output_channels` 与 `buffered_samples` 为 0，对它调用 `pull` 返回状态错误。`frames_out` 和 `samples_out` 统计成功交付的帧和每平面采样数。定期从渲染流拉取 PCM，避免积压。
3. 先 `flush` 音源以交付最后一帧，再 `flush` 渲染流并取完余量，最后分别销毁。多声道 PCM 音源的回调保留真实尾帧长度。旧的 `PCM_LAYOUT` 直连渲染和 `PCM_OBJECTS16` 输出仍会补齐尾帧，两条路径比较时需统一末帧长度。

动态加载核心库时，请检查版本号和所需的函数符号。
