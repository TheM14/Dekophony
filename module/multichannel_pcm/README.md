# Multichannel PCM Source

把普通的 2.0、5.1 或 7.1 PCM 映射为一组固定位置的点对象。每个全频段声道独立保留，LFE 单独放在平面 0。输出与 [JOC Rebuilder](../joc_rebuilder/README.md) 共用 [`ObjectAudioFrame`](../../docs/object-audio.md)，可以交给扬声器或双耳渲染器。

输入为 48 kHz、交错排列的 float32 PCM。模块按布局生成空间元数据，支持自定义位置和统一增益。它不做声源分离、上混或渲染。WAV 读写与重采样由调用方负责。

## 从 WAV 渲染

在仓库根目录[构建主程序](../../README.md)后可直接处理 WAV。输入布局与目标布局分别指定，第一条命令只需要 WAV，第二条还需要耳机模型。

```sh
./build/dekophony mix.wav --input-layout 5.1 --speaker-layout 7.1.2 -o speakers.wav
./build/dekophony mix.wav --input-layout 5.1 --binaural --personalized-headphone listener.personalized_headphone -o headphones.wav
```

## 独立构建

在仓库根目录执行以下命令。需要 CMake 3.20 或更高版本、C++20 编译器和仓库公共头文件。无需 FFmpeg、JOC 码流、渲染器或 HRTF 资源。

```sh
cmake -S module/multichannel_pcm -B build/pcm-source -DDEKOPHONY_BUILD_TESTS=ON
cmake --build build/pcm-source --config Release
ctest --test-dir build/pcm-source -C Release --output-on-failure
```

## 最小调用

链接 CMake 目标 `multichannel_pcm`。下面送入一个采样时刻的六个值，调用 `finish()` 使这段短输入可以立即读出。

```cpp
#include "dekophony/multichannel_pcm.h"

int main() {
    dekophony::multichannel::PcmSource source;
    dekophony::multichannel::Options options;
    options.layout = "5.1";
    const float pcm[] = {0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f};
    dekophony::audio::ObjectAudioFrame frame;
    if (!source.open(options).ok() || !source.push(pcm).ok() ||
        !source.finish().ok() || !source.pull(frame).ok()) {
        return 1;
    }
    return frame.valid() && frame.object_count == 5 &&
           frame.plane(0)[0] == 0.4f && frame.plane(4)[0] == 0.5f ? 0 : 1;
}
```

在长流中，每次 `push` 后循环读取就绪帧，输入结束时再调用一次 `finish` 并读完余量。要换用自己的输入组件，只需在组装层提供相同的对象音频帧和采样时钟。

- [接口与分块规则](docs/multichannel-pcm.md)涵盖布局、坐标、首帧与尾帧、C 流接口和主 CLI 的 WAV 入口。
- [数学说明](docs/multichannel-pcm-math.md)推导声道置换、坐标量化与帧时间。
- [公共头文件](include/dekophony/multichannel_pcm.h)和[独立测试](tests/test_multichannel_pcm.cpp)给出完整的调用约定和示例。

独立共享库目标 `dekophony_multichannel_pcm` 通过 [C 入口](include/dekophony_multichannel_pcm.h)接收交错 float32，交付[只读对象帧](../../docs/object-audio-abi.md)。静态 C++ 目标仍为 `multichannel_pcm`。详见[调用顺序与缓冲区有效期](docs/multichannel-pcm.md)。
