# 组件基准测试

基准程序通过共享库 C 接口运行合成信号。默认启用 `DEKOPHONY_BUILD_TESTS` 的构建可以从仓库根目录执行以下命令。

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --target dekophony_bench --parallel
ctest --test-dir build -C Release -L benchmark -V
```

每个用例单独运行。第一次用完整工作负载预热，检查数据约定、时钟和信号行为。接着计时三次，报告中位数和范围，单位为毫秒。计时包含创建和释放会话、处理、排空及状态码检查，排除合成输入、波形扫描和库文件校验。每个用例校验实际加载库的路径与 CMake 目标一致，打印路径、ABI 和 SHA-256。哈希仅用于标识构建产物。

| 用例 | 合成输入与范围 | 主要检查 |
| --- | --- | --- |
| `pcm` | 5.1，80 帧另加 37 点。左前为 500 Hz 正弦，LFE 为脉冲 | 平面映射、静音泄漏、PTS 连续、短帧排空 |
| `joc` | 同一载体的 80 个完整帧，配合连续序号的[双块场景](../support/synthetic_joc.h)，单线程 | 帧时钟、元数据块数、LFE 脉冲延迟、对象能量与有限值 |
| `ffmpeg` | 由 CTest 现场编码的 4 帧 5.1 左前 440 Hz 正弦 | 帧长、布局、PTS、声道能量与 EOF。计入 FFmpeg 启动和临时文件读写，排除编码 |

CMake 找到 FFmpeg 时启用 `ffmpeg`，也可用 `-DDEKOPHONY_TEST_FFMPEG:FILEPATH=...` 指定。`decoder_fixture` 是生成输入的准备步骤。

只比较同一机器、编译配置、输入和资源下的多次结果。耗时用于观察变化，CI 根据行为检查和 API 错误判定成败。算法更新可以改变具体样本，跨版本字节比较仅适合预期计算完全不变的本地重构核验。请勿提交真实音频、个人模型、测试产物或带有本机路径的日志。
