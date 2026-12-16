# Rosella Binaural Renderer

Rosella 将 [`ObjectAudioFrame`](../../docs/object-audio.md) 渲染为 48 kHz 左右耳交错的双精度 PCM。它直接读取对象位置、LFE 和听者的 `.personalized_headphone` 模型，提供 Near、Mid、Far 三档距离及两套滤波器组。输入可以来自 JOC、[多声道 PCM](../multichannel_pcm/README.md)或调用者自己构造的对象帧。

## 独立构建

需要 CMake 3.20 以上和 C++20 编译器。从仓库根目录运行以下命令。FFT、分析与合成系数及 [SIMD 运行时派发](docs/simd.md) 均由本组件维护。构建和基础测试无需声学资源、FFmpeg、JOC 解码器或扬声器渲染器。

```sh
cmake -S module/rosella_binaural_renderer -B build/rosella -DCMAKE_BUILD_TYPE=Release
cmake --build build/rosella --config Release
ctest --test-dir build/rosella -C Release --output-on-failure
```

实际渲染需要自行提供受支持的 48 kHz 模型。配置时追加 `-DDEKOPHONY_TEST_ROSELLA_MODEL:FILEPATH="/path/to/binaural.personalized_headphone"` 可启用双滤波器组的端到端测试。项目不附带听者的个性化文件。

默认构建提供两个目标。`rosella_binaural_renderer` 是原有 C++ 静态库。`dekophony_rosella` 是独立共享库，通过[对象帧 C ABI](../../docs/object-audio-abi.md)接收 PCM 和场景，提供独立的双精度输出缓冲区。只需要共享库时可执行 `cmake --build build/rosella --config Release --target dekophony_rosella`。直接使用共享库的 C 调用示例见[Rosella C 接口](docs/rosella-abi.md)。

## 最小调用

使用 CMake 的 `add_subdirectory` 加入本目录，链接静态目标 `rosella_binaural_renderer`。下例将一个对象帧渲染到 `output`。完整节目循环调用 `render`，依次收集每次输出，最后只调用一次 `finish`。

```cpp
#include "dekophony/rosella_binaural.h"

dekophony::Status render_one(const std::string& path, const dekophony::audio::ObjectAudioFrame& frame,
                       std::vector<double>& output) {
    dekophony::rosella::Options options;
    options.model_path = path;
    std::unique_ptr<dekophony::binaural::Renderer> renderer;
    auto status = dekophony::rosella::create(options, renderer);
    if (!status.ok()) { return status; }

    status = renderer->render(frame, output);
    if (!status.ok()) { return status; }
    std::vector<double> end;
    status = renderer->finish(end);
    if (status.ok()) { output.insert(output.end(), end.begin(), end.end()); }
    return status;
}
```

短节目可能在 `finish` 才收到第一对采样。调用者可以实现 [`dekophony::binaural::Renderer`](../../include/dekophony/binaural_renderer.h)，在上层组装处换用自己的创建函数和资源。Rosella 的模型与参数只出现在[专属工厂](include/dekophony/rosella_binaural.h)中。

[接口、资源与错误处理](docs/rosella-binaural.md) · [数学模型与时序推导](docs/rosella-binaural-math.md) · [独立示例和测试](tests/test_rosella_binaural.cpp) · [文件与流式调用](docs/binaural.md) · [滤波器组](docs/rosella_filterbank.en.md) · [SIMD](docs/simd.md)
