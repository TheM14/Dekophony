# Dolby Equal-Power Speaker Renderer

本模块实现杜比等功率扬声器渲染算法，将带空间元数据的对象音频渲染成 2.0 至 9.1.6 共 12 种布局的多声道 PCM。输入来自 [JOC Rebuilder](../joc_rebuilder/README.md)、[Multichannel PCM Source](../multichannel_pcm/README.md) 或调用方构造的 [`ObjectAudioFrame`](../../docs/object-audio.md)。模块处理动态对象、固定 Bed、ISF 声场、节目校准和跨帧增益过渡。

“等功率”描述点声源在相邻扬声器间的增益分配。对象位于两者正中时，两路振幅增益均为 $1/\sqrt{2}$，平方和为 1。节目校准、环绕下混和多个对象叠加仍会改变输出电平。

输入为 48 kHz 平面排列的 float32，输出为同采样率、同长度、交错排列的 float64。实际声道顺序由 `renderer.layout()->channels` 提供。音频文件读写、幅度限制和整数化由调用方负责。

## 独立构建

从仓库根目录执行。需要 CMake 3.20 以上、C++20 编译器及仓库公共头文件。布局和 ISF 系数随模块编译，无需 FFmpeg、码流解析器、JOC 重建器、双耳渲染器或外部声学资源。

```sh
cmake -S module/dolby_equal_power_speaker_renderer -B build/dolby-equal-power -DDEKOPHONY_BUILD_TESTS=ON
cmake --build build/dolby-equal-power --config Release
ctest --test-dir build/dolby-equal-power -C Release --output-on-failure
```

## 最小调用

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

同一节目重复调用 `render`，按实际输入长度推进 `pts_samples`。没有位置更新时令 `metadata` 为空。新节目用 `reset()` 重新计时，切换布局用 `open()`。其他算法可自行命名并实现[通用扬声器接口](../../include/dekophony/speaker_renderer.h)。上例中更换 `implementation` 的类型即可复用后续调用。项目内的文件任务与流共用[同一处后端选择](../../core/speaker_backend.h)。

- [接口与声道表](docs/dolby-equal-power-speaker-renderer.md)说明布局、输入约束、错误处理和兼容入口。
- [English mathematical notes](docs/dolby-equal-power-speaker-renderer-math.en.md) cover point panning, trim, downmix and gain ramps.
- [数学说明](docs/dolby-equal-power-speaker-renderer-math.md)推导从位置到目标矩阵、增益斜坡和逐采样混音的过程。
- [杜比等功率实现头文件](include/dekophony/dolby_equal_power_speaker.h)与[独立测试](tests/test_speaker_renderer.cpp)给出完整调用方式。[ISF 表测试](tests/test_speaker_isf.cpp)单独检查布局、行列索引与系数。

## 独立共享库

构建目标 `dekophony_equal_power` 提供[纯 C 入口](include/dekophony_equal_power.h)。它借用[完整对象帧](../../docs/object-audio-abi.md)，把双精度 PCM 直接写到调用者提供的内存。静态 C++ 目标仍为 `dolby_equal_power_speaker_renderer`。布局、时钟和属性限制见[接口说明](docs/dolby-equal-power-speaker-renderer.md)。
