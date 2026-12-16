# Multichannel PCM Source 接口

[模块 README](../README.md) · [C++20 头文件](../include/dekophony/multichannel_pcm.h) · [数学说明](multichannel-pcm-math.md) · [对象音频模型](../../../docs/object-audio.md)

`dekophony::multichannel::PcmSource` 接收已经解码的多声道 PCM。输入布局决定每列声音所在的位置，目标设备由后续渲染器选择。与 JOC 载体不同，这里的 PCM 已经是各扬声器声道的节目内容，调用方无需提供同步帧、JOC 参数或 OAMD 载荷。

## 输入配置

| `Options` 字段 | 默认值 | 约定 |
|---|---|---|
| `layout` | `"auto"` | 空串和 `"auto"` 按声道数选择。显式名称见下表。 |
| `channels` | 0 | 自动选择时必填。指定布局后可以省略，非零值必须一致。 |
| `sample_rate` | 48000 | 单位 Hz。其他采样率须在输入前转换。 |
| `gain_db` | 0 | 统一幅度增益，单位 dB，包含 LFE。要求有限值，线性增益须能存为有限的 float32。 |
| `positions` | 空 | 留空使用预设。覆盖时按输入顺序跳过 LFE，给每个全频段声道提供一个 `Position{x,y,z}`。各轴均在 $[-1,1]$ 内，正方向依次为右、前、上。 |

`layouts()` 枚举内置布局。`find_layout(name, channels)` 返回匹配项的指针，未匹配时返回空指针。描述符和声道表在程序运行期始终有效。`Options::layout` 是字符串视图，提供名称的字符串需保持有效至 `open` 返回。

| 布局 | 每个采样时刻的交错输入顺序 | `object_count` | 输出平面 0 起的顺序 |
|---|---|---:|---|
| 2.0 | FL FR | 2 | 静音 FL FR |
| 5.1 | FL FR FC LFE BL BR | 5 | LFE FL FR FC BL BR |
| 7.1 | FL FR FC LFE BL BR SL SR | 7 | LFE FL FR FC BL BR SL SR |

自动选择只检查声道数。6 声道沿用项目的后环绕约定，无法仅凭数量区分后环绕和侧环绕。若左右环绕位于正侧方，可以覆盖位置。声道顺序不同的输入须先重排。尤其要区分这里的 5.1 节目声道 BL/BR 和 [Decoder 的 5.1 载体](../../eac3_decoder/docs/eac3-decoder.md) Ls/Rs。前者直接映射到左后、右后位置，后者要结合 JOC 矩阵重建对象。

```cpp
dekophony::multichannel::Options options;
options.layout = "5.1";
options.positions = {{-1, 1, 0}, {1, 1, 0}, {0, 1, 0},
                     {-1, 0, 0}, {1, 0, 0}};
```

## 调用顺序和所有权

1. `open(options)` 校验配置并从采样 0 开始。`layout()` 返回选中的布局，首次成功打开前为空指针。重新成功打开会丢弃上一段输入。
2. `push(interleaved)` 接收 `std::span<const float>`，长度按 **float 元素**计，必须是声道数的整数倍。成功时全部复制，调用方可立即复用缓冲。允许一次提交多帧或仅提交一个采样时刻。打开期间空输入不改变状态。
3. 只要 `ready()` 为真就调用 `pull(frame)`。每次读出一帧，每平面正常为 1536 点。帧独立拥有 PCM 与元数据，重复使用同一个输出变量会覆盖它的旧内容。
4. `finish()` 标记输入结束，重复调用安全。继续读到 `ready()` 为假。最后不足 1536 点时按实际长度交付，整帧结束或空输入均不追加空帧。
5. `reset()` 保留布局、位置及增益，清空缓冲并重置采样计数。下一帧重新提供场景。更换布局调用 `open`。

所有返回 `dekophony::Status` 的方法均应检查 `ok()`。配置错、非整组输入返回 `DEKOPHONY_ERR_INVALID_ARGUMENT`。打开前操作、结束后继续写入或未就绪时读取返回 `DEKOPHONY_ERR_STATE`。可用 `stage()` 和 `message()` 定位错误。各实例的缓冲独立，同一实例按顺序调用。

## 对象帧和元数据

`pcm_planar` 由上表的各个平面依次拼接。`pts_samples` 是每声道起始采样编号，按实际 `frame_samples` 递增。`outer_offset` 和 `object_delay_samples` 均为 0。

首帧的 `metadata` 是一个 `Scene`，含一个从采样 0 立即生效的块。全频段对象使用 `kDynamic` 表达显式坐标，坐标在本段节目中保持固定。增益为 4096（单位增益），尺寸、发散和斜坡时长为零。其他属性沿用[公共默认值](../../../docs/object-audio.md)。后续帧省略 `metadata`，使用方继续沿用首帧场景。

有 LFE 时，`Scene::objects` 先声明一个 `kBed` 类型、标签为 `kLfe` 的对象，再声明全频段对象。2.0 仍保留静音平面 0，场景只声明两个定位对象。使用 `audio::object_indices(scene)` 取得全频段对象的声明下标，避免把平面号直接当作声明下标。

## 现有入口的适配

- [C 流接口](../../../include/dekophony_stream.h)选择 `DEKOPHONY_STREAM_IN_PCM_LAYOUT`。`pcm_layout` 描述输入，`speaker_layout_name` 描述扬声器输出。每次推送填写 `channels`、`sample_rate = 48000` 和每声道的 `sample_count`。`consumed_samples` 计入本次已接收但尚未组成整帧的采样。自定义位置目前通过 C++ 接口提供。
- [流适配层](../../../core/stream/stream.cpp)将短尾帧的各平面补至 1536 点再交给[杜比等功率扬声器渲染器](../../dolby_equal_power_speaker_renderer/docs/dolby-equal-power-speaker-renderer.md)，因此元数据偏移可以落在补零段。[Rosella 双耳渲染器](../../rosella_binaural_renderer/docs/rosella-binaural.md)使用实际平面数，C 流同样补齐尾帧。`DEKOPHONY_STREAM_OUT_PCM_OBJECTS16` 按固定的 `[16][1536]` 适配，未用平面和尾帧余量补零。`samples_in` 在排空后只计真实输入。固定 PCM 位置的两项默认元数据延迟均为 0，显式非零配置仍生效。
- 开启 `DEKOPHONY_BUILD_TESTS` 或 `DEKOPHONY_BUILD_DEVTOOLS` 时，根工程可构建 [`dekophony_multichannel`](../../../core/cli/multichannel/dekophony_multichannel.cpp)。此 WAV 工具通过同一条流路径调用 Rosella Binaural Renderer，需要 `.personalized_headphone` 模型。非 48 kHz 文件的[重采样](../../../core/cli/multichannel/pcm_resampler.cpp)由该工具完成，核心库和 PCM 音源均不包含 WAV 输入适配代码。

```sh
dekophony_multichannel input.wav --layout 5.1 --model model.personalized_headphone -o stereo.wav
```

本组件只生成内存中的场景与声音，不生成 OAMD 二进制载荷。当前文件任务与母版导出器的入口保持原样。
