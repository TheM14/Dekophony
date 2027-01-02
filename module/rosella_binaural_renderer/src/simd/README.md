# SIMD 与运行时派发

[English](README.en.md) · [Rosella](../../README.md) · [返回 README](../../../../README.md)

Rosella 的 Public 滤波器组使用向量化的 QMF 分析、合成与低频混合子带计算。房间卷积使用 FFT 和复数乘法。运行时按 CPU 能力为各个内核选择实现，保持输出逐字节一致。

```text
DEKOPHONY_SIMD=auto|scalar|sse2|avx2|avx512|neon      自动选择或指定指令集上限
DEKOPHONY_SIMD_LOG=1                                  输出各内核实际使用的指令集
```

## 按编译单元指定指令集

MSVC 按编译单元设置 `/arch`，不支持 `__attribute__((target("avx2")))` 这样的函数级指令集设置。
Rosella 将各指令集（ISA）的内核分别编译。AVX2 和 AVX-512 使用 `/arch:AVX2` 和 `/arch:AVX512`，
GCC 和 Clang 对应使用 `-mavx2` 和 `-mavx512f`。`dispatch.cpp` 在运行时填充函数表。
派发器、CPU 探测和标量参考实现均不指定 `/arch`，在 x86-64 上使用架构保证的 SSE2 基线。

早期版本全局启用 `DEKOPHONY_ENABLE_AVX2` 时，面向旧处理器的基线代码也会包含 AVX2 指令。
当前该选项只控制是否编译 AVX2 内核。

`rosella_simd` 是 Rosella 的私有构建目标。它为组件内的 FFT、滤波器组和房间卷积提供内核。其他组件可独立选择计算实现，无需链接此目标。

与 FLAC 的 `src/libFLAC/` 一样，这里用文件名标明 ISA。内核表和文件分工见 [simd.h](simd.h)，各编译单元的选项见 [CMakeLists.txt](CMakeLists.txt)。

## 编译与数值一致性要求

1. **单独设置编译选项。** `CMakeLists.txt` 通过 `set_source_files_properties` 只为相应的
   `kernels_intrin_*.cpp` 文件启用扩展指令集，其余编译单元保留架构基线。
2. **指令集专用编译单元禁止动态初始化。** 这些单元与基线代码链接到同一二进制文件中。
   全局构造函数可能在派发器检查 CPU 之前执行扩展指令。常量表可以保留在 `.rdata` 中。
3. **保持标量运算顺序。** SIMD 各通道（lane）只能并行计算相互独立的输出。每个输出的舍入顺序和求和顺序
   必须与 `kernels_scalar.cpp` 一致，乘法和加法分开执行，禁止融合为 FMA。
   允许仅调整 `double` 的存储顺序，例如基函数表以秩为最内层、抽头表按项排列、
   蝶形因子表按级连续存储、ROOM 频谱平面按频带优先排列。

## 运行时选择

[派发器](dispatch.cpp)首次使用时读取 `DEKOPHONY_SIMD`。自动模式在当前构建与主机均支持的档位中按 `avx512 → avx2 → sse2 → neon → scalar` 选择。显式指定可用档位设置了上限，每个内核仍可回退到较低档位。未知、未编译或本机不可用的选项会打印诊断并恢复自动选择。更改设置后要启动新进程。

[平台探测](cpu_probe.cpp)在 x86 上检查处理器能力和操作系统对向量状态的支持。Linux AArch64 通过 `getauxval(AT_HWCAP)` 检查 ASIMD，其他 AArch64 构建按可用处理。x86-64 的 `sse2` 档位复用 `kernels_scalar.cpp` 的函数表。日志中的档位名表示派发选择，项目没有单独的 SSE2 实现文件。

`qmf_synthesis_basis` 在 AVX-512 上一次处理 8 行输入和 16 个输出，每个输出按原顺序累加 128 个抽头。剩余行逐行计算。合成表按实际选中的内核重排，AVX-512 每组 16 个权重，其他内核每组 4 个。

## 历史测量

以下测量使用 30 秒参考用例和同一份二进制文件，仅改变 `DEKOPHONY_SIMD`。DSP 耗时取自 `t_render_dsp`。

| 用例 | `scalar` | `auto` | DSP 加速 | 端到端耗时 |
|---|---|---|---|---|
| 双耳 Rosella | 1.256 s | **0.640 s** | **1.96×** | 1.690 → **0.941 s** |
| 扬声器 5.1 / 9.1.6 / ADM | — | — | 1.00× | 未见性能下降（这些路径不调用上述内核） |

原测量中，合成基函数、13 抽头低频拼接和 128 点 FFT 分别加速 5.89、4.50 和 2.24 倍。端到端耗时还包括参数计算、拷贝与写盘。

## 验证

```powershell
$env:DEKOPHONY_SIMD_LOG='1'
$env:DEKOPHONY_SIMD='scalar'
ctest --test-dir build -C Release -R rosella -V
$env:DEKOPHONY_SIMD='auto'
ctest --test-dir build -C Release -R rosella -V
```

## 新增指令集支持

1. 在 `kernels_intrin_<isa>.cpp` 中实现新指令集支持的内核。未实现的函数指针保留为 `nullptr`，
   派发器会逐个内核回退。
2. 在 `CMakeLists.txt` 中将源文件加入 `DEKOPHONY_SIMD_SOURCES`，设置 `DEKOPHONY_SIMD_HAVE_<ISA>=1`
   和相应的编译选项。在 `simd.h` 和 `dispatch.cpp` 中更新 `Isa`、`isa_rank`、`isa_compiled`、
   `isa_supported` 与 `DEKOPHONY_SIMD` 名称表。
3. 核对各内核的摘要，确保与标量参考实现逐字节一致。各指令集的参考渲染结果应保持原有的 SHA-256。
