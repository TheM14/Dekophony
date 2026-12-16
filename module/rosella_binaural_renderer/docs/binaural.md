# Rosella Binaural Renderer

[English](binaural.en.md) · [模块 README](../README.md) · [C++ 接口](rosella-binaural.md) · [数学模型](rosella-binaural-math.md) · [返回项目](../../../README.md)

Rosella 用听者提供的 `.personalized_headphone` 模型将[对象音频帧](../../../docs/object-audio.md)渲染成 48 kHz 双声道 PCM。模型给出方向响应、耳间差异、距离参数和房间系数。渲染器自行解析 JSON，运行时无需调用外部声学软件。模型不随项目分发。

## 文件渲染

```sh
dekophony input.m4a --binaural --personalized-headphone "HRTF/listener.personalized_headphone" -o headphones.wav
dekophony input.m4a --binaural --binaural-mode near --rosella-filterbank 2
```

未给路径时，CLI 读取可执行文件所在目录下的 `HRTF/binaural.personalized_headphone`。单独指定 `--personalized-headphone` 也使用该路径。缺少模型会报错。`--rosella-filterbank` 和 `--personalized-headphone` 仅用于 `--binaural`。

`--binaural-mode` 默认 `mid`。`near` 采用近距参数，房间发送为零。`mid` 与 `far` 各自使用模型中的距离参数，同时计算直达声和房间声。LFE 总是通过固定的低频增益进入两耳。`off` 仅用于[母版导出](../../atmos_master_exporter/docs/object-export.md)的元数据。

| `--rosella-filterbank` | 滤波器组 | 低频抽头 | 高频延迟 | 已补偿的总延迟 |
| --- | --- | ---: | ---: | ---: |
| 1（默认） | Public | 13 | 6 个时隙 | 961 点 |
| 2 | Captured | 11 | 3 个时隙 | 448 点 |

两套系数均已内置。每个时隙为 64 个采样。分析、合成、历史缓冲和结束时所需的静音长度随选择一起切换。详见[滤波器组验证记录](rosella_filterbank.en.md)。

`--binaural-tail-seconds` 默认 5 秒，指定排空房间响应的静音预算。`--binaural-tail-threshold` 默认 `1e-8`，用于文件末尾近静音裁切。`--binaural-chunk-frames` 是兼容参数，当前每批固定为 98304 点。`--binaural-format` 默认为 `float32`，可选 `int24`。

上面两个尾声参数在文件任务中给 0 时沿用默认值。WAV 长度还受批处理和裁切影响，计算示例见[数学说明第 9 节](rosella-binaural-math.md)。

## 集成

- **独立 C++**　链接 `rosella_binaural_renderer`，通过 `dekophony::rosella::create` 创建 `dekophony::binaural::Renderer`。直接提交对象帧并收集每次 `render` 和末次 `finish` 的返回值。参见[最小示例](../README.md)。
- **文件任务**　设置 `dekophony_task_config.operation = DEKOPHONY_OP_BINAURAL`，填写 `personalized_headphone_path`。文件任务负责重建、渲染和 WAV 封装。
- **C 流**　设置 `dekophony_stream_config.output = DEKOPHONY_STREAM_OUT_BINAURAL`，填写 `personalized_headphone_path`。可用 E-AC-3 与对应的基础 PCM、固定对象平面或[多声道 PCM](../../multichannel_pcm/docs/multichannel-pcm.md)作为输入。`dekophony_stream_pull` 可能暂时返回零点，输入结束后调用 `dekophony_stream_flush` 并继续读取至空。

两个 C 配置都按 UTF-8 传入模型路径。`binaural_mode` 为 1、2、3 时分别选择 Near、Far、Mid，零值取 Mid。`rosella_filterbank` 为零时选 Public。请将保留字段清零。高层 `dekophony_*` ABI 为 8。

低层 [`ejoc_*` ABI](../../../include/eac3joc_core.h) 已升至 6。此前直接传入方向场、复增益或房间系数的双耳接口已移除。使用这些接口的宿主需要改用上面的文件任务、C 流或独立 C++ 接口，提供 Rosella 模型并重新链接。

[数据与系数来源](../../../THIRD_PARTY_NOTICES.md)
