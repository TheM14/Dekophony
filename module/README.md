# 模块与扩展

组件在 `module/` 下平铺。目录名、CMake 目标名和 C++ 类名由实现者选择。空间音频生成端与三个输出端在内存中交换对象波形、场景和采样时间。C++ 组件使用 [`ObjectAudioFrame`](../docs/object-audio.md)，共享库之间使用 [`dekophony_object_frame`](../docs/object-audio-abi.md)。

## 组件职责与接口

| 职责 | 当前实现 | 数据流与接口 | 模型与映射 |
| --- | --- | --- | --- |
| 基础解码 | [E-AC-3 Decoder](eac3_decoder/README.md)（[EN](eac3_decoder/README.en.md)） | 从 E-AC-3 同步帧恢复多声道 PCM，按采样时间交给 JOC 重建器。 | [E-AC-3 解码](eac3_decoder/docs/eac3-decoder-math.md)（[EN](eac3_decoder/docs/eac3-decoder-math.en.md)） |
| 空间音频生成 | [JOC Rebuilder](joc_rebuilder/README.md)（[EN](joc_rebuilder/README.en.md)）、[Multichannel PCM Source](multichannel_pcm/README.md)（[EN](multichannel_pcm/README.en.md)） | 前者用基础 PCM 和码流元数据重建对象，后者把多声道 PCM 映射到固定位置。两者都输出对象帧。 | [JOC 重建](joc_rebuilder/docs/joc-rebuilder-math.md)（[EN](joc_rebuilder/docs/joc-rebuilder-math.en.md)） · [PCM 声道映射](multichannel_pcm/docs/multichannel-pcm-math.md)（[EN](multichannel_pcm/docs/multichannel-pcm-math.en.md)） |
| 扬声器渲染输出 | [Dolby Equal-Power Speaker Renderer](dolby_equal_power_speaker_renderer/README.md)（[EN](dolby_equal_power_speaker_renderer/README.en.md)） | [`dekophony::speaker::Renderer`](../include/dekophony/speaker_renderer.h) 接收对象帧，按目标布局输出等长、交错排列的多声道 PCM。 | [声像、校准与下混](dolby_equal_power_speaker_renderer/docs/dolby-equal-power-speaker-renderer-math.md)（[EN](dolby_equal_power_speaker_renderer/docs/dolby-equal-power-speaker-renderer-math.en.md)） |
| 双耳渲染输出 | [Rosella Binaural Renderer](rosella_binaural_renderer/README.md)（[EN](rosella_binaural_renderer/README.en.md)） | [`dekophony::binaural::Renderer`](../include/dekophony/binaural_renderer.h) 接收对象帧，输出左右声道 PCM。允许内部缓冲，节目结束时调用 `finish` 排空。 | [球谐函数与房间卷积](rosella_binaural_renderer/docs/rosella-binaural-math.md)（[EN](rosella_binaural_renderer/docs/rosella-binaural-math.en.md)） |
| 空间音频导出 | [Dolby Atmos Master Exporter](atmos_master_exporter/README.md)（[EN](atmos_master_exporter/README.en.md)） | [`MasterExporter`](atmos_master_exporter/include/dekophony/atmos_master_exporter.h) 直接读取对象帧，将对象波形和空间元数据写入 ADM BWF 或 DAMF。 | [ADM 与 DAMF 轨道映射](atmos_master_exporter/docs/object-export.md) |

普通多声道音源生成的对象帧可直接送入两种渲染器和母版导出器。导出器按首帧确定全频段对象槽数，每份母版最多 118 个对象、128 轨（含 Bed）。

JOC Rebuilder 从同一码流的同步帧中经 [EMDF](emdf/README.md)（[EN](emdf/README.en.md)）提取矩阵参数（ID 14）和 [OAMD](oamd/README.md)（[EN](oamd/README.en.md)）场景（ID 11），按采样时间与基础 PCM 配对。解码器和两个解析器均可独立构建。自定义音源可以直接构造对象帧。

## 共享库

`dekophony_core` 负责任务调度、流状态、WAV 写入与原有 C 入口。它在链接时引入下列六个共享库。每个组件可由宿主独立调用，均提供单独的版本查询、错误信息和 C 头文件。

| 共享库目标与 C 头文件 | 输入与输出 |
| --- | --- |
| [`dekophony_eac3`](eac3_decoder/include/dekophony_eac3.h) | 原生解复用 MP4、Matroska、MPEG-TS，解码基本流或读取外部交错 float32 PCM，交付[基础 PCM 帧](../include/dekophony_core_pcm.h) |
| [`dekophony_joc`](joc_rebuilder/include/dekophony_joc.h) | 按时间对齐原始同步帧和基础 PCM，输出对象帧 |
| [`dekophony_multichannel_pcm`](multichannel_pcm/include/dekophony_multichannel_pcm.h) | 将已知布局或位置的多声道 PCM 转换为固定位置对象帧 |
| [`dekophony_equal_power`](dolby_equal_power_speaker_renderer/include/dekophony_equal_power.h) | 将对象帧渲染为指定扬声器布局的交错 PCM |
| [`dekophony_rosella`](rosella_binaural_renderer/include/dekophony_rosella.h) | 使用耳机模型将对象帧渲染为双耳 PCM |
| [`dekophony_atmos_master`](atmos_master_exporter/include/dekophony_atmos_master.h) | 从对象帧写出 ADM BWF 或 DAMF 母版 |

EMDF、OAMD 保留独立静态目标，随 JOC 共享库编入。同步帧读取代码由 E-AC-3 和 JOC 分别编入，因而已有基础 PCM 的宿主可以只加载重建器。普通多声道 PCM 转双耳只需 `dekophony_multichannel_pcm`、`dekophony_rosella` 和对应耳机模型。

## 组件扩展与替换

[应用集成指南](../docs/integration.md)提供外部 CMake 工程和 C 流示例，说明如何选择调用层、提供缓冲区和排空尾声。

- **基础解码后端**实现 [`dekophony::decoder::Decoder`](eac3_decoder/include/dekophony/eac3_decoder.h)，调用方选择实例并将基础 PCM 交给重建器。
- **生成或导出**时，两端以[对象帧](../include/dekophony/object_audio.h)为共同约定。新音源负责填充 PCM 平面、时间戳和场景，新导出器负责把它们映射到目标文件。输入读取、输出格式和生命周期由各自组件定义。
- **扬声器或双耳渲染器**实现相应的公共 C++ 接口。例如，名为 `studio::MonitorMix` 的类可以实现 `dekophony::speaker::Renderer`，自行定义布局和声像算法。`open` 接收布局名和可选设置，`layout` 与 `output_channels` 描述输出，`render` 处理连续对象帧，`reset` 从节目起点重新开始。双耳实现另有延迟、缓冲和排空约定。
- **跨共享库**时，通过[对象音频 C ABI](../docs/object-audio-abi.md)同步借用 PCM 和场景。外部组件可以接收来自 JOC 或多声道 PCM 的对象帧，也可以把自建对象帧交给内置渲染器。
- **构建与选择**由调用方控制。可以直接链接实现，也可将其接入[文件任务](../core/task/task.cpp)和[流处理](../core/stream/stream.cpp)。项目在编译时组装组件，扬声器实现的实例创建与布局校验集中在[后端选择](../core/speaker_backend.h)。增加新目录后需要配置构建目标与调用处，目录名不会触发自动加载。

各组件的 `README.md` 包含构建、示例和公共接口说明。数学推导、格式参考或实验记录按需放在组件的 `docs/` 下。跨组件调用使用公共头文件。实现专用的滤波器、系数表和 SIMD 代码由对应组件维护。
