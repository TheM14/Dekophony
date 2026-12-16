# 双耳渲染接口与 Rosella 实现

[模块 README](../README.md) · [共享库 C 接口](rosella-abi.md) · [对象帧定义](../../../docs/object-audio.md) · [数学模型](rosella-binaural-math.md)

## 1　可替换的边界

[`dekophony::binaural::Renderer`](../../../include/dekophony/binaural_renderer.h) 是 C++20 接口。一个实例按时间顺序处理一个节目。上层持有 `std::unique_ptr<Renderer>`。对象提供者和双耳消费者共享 `audio::ObjectAudioFrame` 或其只读视图，不需要转成 E-AC-3、元数据字节串、固定 16 路文件或扬声器输出。

| 调用 | 成功后的约定 |
| --- | --- |
| `render(frame, stereo)` | 读取整帧，调用期间借用输入。将当前可交付的数据写入 `stereo`，覆盖原内容。允许暂时为空。 |
| `render_view(view, stereo)` | 从[对象帧 C ABI](../../../docs/object-audio-abi.md)恢复的 `audio::ObjectAudioFrameView` 可直接交给此入口。与 `render` 共用缓冲和时间轴。 |
| `finish(stereo)` | 交付尚未返回的节目和尾声，覆盖原内容。空节目和重复结束都返回空。结束后再次 `render` 需先复位。 |
| `reset()` | 保留资源和设置，清除采样时钟、元数据、滤波历史、待交付音频和结束状态。下次从 PTS 0 开始。 |
| `stats()` | 返回按单声道计的已接收采样数、已调度的场景数、变化的对象目标计数及已补偿的滤波器延迟。首次回填不计入位置变化。 |

输出为 48 kHz `std::vector<double>`，次序为 `L0,R0,L1,R1,…`。每耳采样数等于元素数除以 2。浮点幅度可能超过 1，组件内不定标、不截断、不写 WAV。调用者按顺序拼接结果，不能按输入长度截断每一次输出。对同一实例的调用须串行。

替换时实现 `render`、`finish`、`reset` 和 `stats`，若需要直接借用 PCM 则另实现 `render_view`，在自己的程序中创建对应实例。核心的文件和流入口通过[双耳适配层](../../../core/binaural_backend.cpp)调用共享库。更换核心使用的实现时一并替换适配层和链接目标。参数文件、滤波器组及装载错误由各实现的工厂处理。新实现可以有不同的处理批长与尾声策略。对象提供者、扬声器组件和母版导出均不需要读取双耳设置。

## 2　输入帧与元数据

- `sample_rate=48000`，`frame_samples=N>0`，`object_count=M`。`pcm_planar` 按平面连续存放 $(M+1)N$ 个 float32。第 0 平面为 LFE，没有时写零。每个节目固定 $M$，允许 $M=0$，也可多于 15。更换对象平面数前先 `reset`。
- `pts_samples` 从零开始，每帧增加上一帧的实际 $N$。输入可分成不同长度，末帧直接给实际长度。`valid()` 检查形状，调用者负责提供有限 PCM 与合法坐标。
- `metadata` 为空时沿用历史。提供场景时按 `audio::object_indices` 配对声明与平面，跳过 LFE/LFE2。每个对象的块数应等于 `block_count`。全动态列表可直接从第一个全频对象开始。纯 Bed 用 `program.bed_labels` 取固定坐标，多出的声明不产生 PCM。
- 动态对象更新使用 `qx/qy/qz`、`enable_elevation` 和 `not_active`。省略位置时，默认构造的有效 `ObjectRenderState` 位于正前方。非活跃块保持上一位置。没有场景的节目按原点渲染。对象增益、大小、区域、扬声器 trim 等不在该路径应用，具体见[数学说明第 2 节](rosella-binaural-math.md)。
- 有场景时 `outer_offset` 必须非负。每个块的事件为 `pts_samples + outer_offset + block_offset_samples`。元素偏移已计入块偏移。首个场景的首块在处理开始前回填到 0。后续事件加 `object_delay_samples` 后按[公共时间算例](../../../docs/object-audio.md)对齐到最近的 32 点边界，等距取早，再应用 `ramp_duration_samples`。上游负责给出对象对齐延迟，Rosella 不再叠加 JOC 专用常数。

## 3　创建 Rosella

调用 [`dekophony::rosella::create(options, renderer, summary)`](../include/dekophony/rosella_binaural.h)。成功时替换输出指针，模型归新实例所有。可选的 `std::string* summary` 接收模型摘要。创建失败保留已有指针。接口返回 [`dekophony::Status`](../../../include/dekophony/status.h)，用 `ok()` 判断，失败时读取 `code()`、`stage()` 和 `message()`。

| `Options` 字段 | 取值与默认值 |
| --- | --- |
| `model_path` | 必填，UTF-8 文件路径。工厂不搜索目录。 |
| `profile` | `Profile::Near`（1）、`Far`（2）、`Mid`（3，默认），对所有全频对象生效。 |
| `filterbank` | `Filterbank::Public`（1，默认）或 `Captured`（2）。分析和合成同步切换，分别补偿 961 或 448 个采样。 |
| `tail_seconds` | 默认 5.0。非负有限秒数，换算后的整块静音长度须能以 uint32 表示。零仍包含保护块。 |

模型为 `.personalized_headphone` JSON。解析路径是 `personalized_hrtf.virtualizer_parameters.rosella_coefficients`。该整数数组要通过 rp 标记、长度和校验检查。支持 48 kHz、表 A+B 且无 C 的变体。表 A 维度为 64、选项数为 3、标量小于 0.5，表 B 使用 20 个相位标记和 36 个方向项。原始 rp 二进制和其他表型不在此接口的支持范围内。模型只在创建时读取，重置时不重复加载。

| 情况 | 状态与处理 |
| --- | --- |
| 选项无效、帧形状或时间不连续、节目中途换平面数 | `DEKOPHONY_ERR_INVALID_ARGUMENT`。在提交场景前被拒绝的输入可修正后重交。 |
| 模型找不到、读取失败、数据错误、表型不支持 | 分别为 `DEKOPHONY_ERR_HRTF_NOT_FOUND`、`DEKOPHONY_ERR_IO`、`DEKOPHONY_ERR_HRTF_FORMAT`、`DEKOPHONY_ERR_NOT_SUPPORTED`。 |
| 编码事件倒退、斜坡重叠、首场景过晚 | `DEKOPHONY_ERR_OAMD_UNSUPPORTED_VARIANT`。时间线可能已部分更新，修正后从复位状态重新送入。 |
| 结束后继续输入，或场景调度失败后未复位 | `DEKOPHONY_ERR_STATE`。失败调用的音频不得使用。 |

## 4　缓冲与宿主适配

Rosella 按 98304 点一批运行。比如每次传入 1536 点，前 63 次可能都没有输出，第 64 次才返回首批扣除滤波器延迟后的数据。`finish` 排空不足一批的节目和尾声。最后一个控制块若不足 512 点，内部补零量会在整段输出末尾扣除。具体长度见[数学说明第 9 节](rosella-binaural-math.md)。

文件任务将输出转换为 float32 后按尾部阈值决定写盘长度，默认阈值 $10^{-8}$。完整对象帧按实际长度渲染。C 流的多声道 PCM 直连路径将短末帧补到 1536 点，`samples_in` 只计实际输入。`dekophony_stream_flush` 排空剩余数据，`dekophony_stream_pull` 按容量读出交错 float32。C 配置中的零值使用宿主默认值，包括 Mid、Public 及 5 秒尾声。JOC 文件任务中，`--binaural-tail-seconds 0` 和 `--binaural-tail-threshold 0` 分别沿用 5 秒与 $10^{-8}$。C 流设置 `reserved_binaural_flags = DEKOPHONY_STREAM_F_EXPLICIT_TAIL` 后，`binaural_tail_seconds` 按实际秒数解释，包括 0。普通 WAV 输入的 CLI 默认尾声为 2 秒，显式指定 0 秒与直接调用 C++ 工厂传入 `tail_seconds=0` 一致。C++ 工厂的枚举须使用上表中的有效值。

[独立调用示例](../README.md) · [文件和 C 流入口](binaural.md) · [回归测试](../tests/test_rosella_binaural.cpp)
