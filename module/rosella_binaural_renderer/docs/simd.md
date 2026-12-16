# SIMD 与运行时派发

[English](simd.en.md) · [Rosella](../README.md) · [返回 README](../../../README.md)

Rosella 的 Public 滤波器组使用向量化的 QMF 分析、合成与低频混合子带计算。房间卷积使用 FFT 和复数乘法。运行时按 CPU 能力为各个内核选择实现，保持输出逐字节一致。

```text
DEKOPHONY_SIMD=auto|scalar|sse2|avx2|avx512|neon      强制某一层（验收用）
DEKOPHONY_SIMD_LOG=1                                  打印每个 kernel 实际生效的 ISA
```

## 为什么必须"按编译单元分 ISA"

MSVC 没有 `__attribute__((target("avx2")))` 这类函数级多版本能力，一个 .cpp 只能有
一个 `/arch`。所以每个 ISA 一个编译单元，各自带自己的 `/arch:AVX2` / `/arch:AVX512`
（GCC/Clang 是 `-mavx2` / `-mavx512f`），由 `dispatch.cpp` 在运行时填函数表。
基线单元（含派发器本身、CPU 探测、标量参考实现）**不带任何 `/arch`**，它们只使用
x86-64 架构保证的 SSE2。

历史坑：早先的 `DEKOPHONY_ENABLE_AVX2` 是**全局**的，一旦打开，连"给老 CPU 用"的基线路径
都带 AVX2 指令。现在这个选项只决定是否把 AVX2 单元编进二进制。

## 目录布局

一个扁平目录，**ISA 写在文件名里，不写进子目录**——这是 FLAC 的做法
（`src/libFLAC/lpc.c` 旁边就是 `lpc_intrin_sse2.c` / `lpc_intrin_avx2.c` /
`lpc_intrin_neon.c`，CPU 探测单独放在 `cpu.c`）。

```text
module/rosella_binaural_renderer/src/simd/
    simd.h                     唯一契约头：Isa / Kernel / Kernels / 维度常量
    cpu_probe.{h,cpp}          "这台机器能不能跑 ISA X"：CPUID+XGETBV / __builtin_cpu_supports / getauxval
    dispatch.cpp               策略：DEKOPHONY_SIMD 解析、回退阶梯、填函数表、日志
    kernels_scalar.cpp         参考实现（Isa::scalar，永远编译、永远可选中）
    kernels_intrin_avx2.cpp    /arch:AVX2     -mavx2
    kernels_intrin_avx512.cpp  /arch:AVX512   -mavx512f
    kernels_intrin_neon.cpp    AArch64 默认  -march=armv8-a+simd
```

`simd.h` 的头注释里有一份同样的模块地图，改布局时两处一起改。

`rosella_simd` 是 Rosella 的私有构建目标。它为组件内的 FFT、滤波器组和房间卷积提供内核。其他组件可独立选择计算实现，无需链接此目标。

## 三条规则

1. **只有 `kernels_intrin_*.cpp` 拿更宽的编译开关。** `module/rosella_binaural_renderer/src/simd/CMakeLists.txt` 用
   `set_source_files_properties` 逐个点名，其余目标一律留在架构保证的 ISA 上。
2. **ISA 单元里不许有动态初始化。** 它们和基线代码链进同一个镜像，全局构造函数会在
   派发器看 CPU 之前就跑宽指令。常量表没问题（落在 `.rdata`）。
3. **逐位一致靠的是 lane 的划分，不是 ISA。** lane 里只能放**互相独立**的输出；单个输出
   的舍入序列、乘加分离（绝不用 FMA）、求和顺序都保持 `kernels_scalar.cpp` 原样。
   只改变 double **存放顺序**的布局改造（基函数表转秩小序、抽头表按项序、蝶形因子表
   按级连续化、ROOM 谱平面改频带主序）是允许的。

## 运行时选择

[派发器](../src/simd/dispatch.cpp)首次使用时读取 `DEKOPHONY_SIMD`。自动模式在当前构建与主机均支持的档位中按 `avx512 → avx2 → sse2 → neon → scalar` 选择。显式指定可用档位设置了上限，每个内核仍可回退到较低档位。未知、未编译或本机不可用的选项会打印诊断并恢复自动选择。更改设置后要启动新进程。

[平台探测](../src/simd/cpu_probe.cpp)在 x86 上检查处理器能力和操作系统对向量状态的支持。Linux AArch64 通过 `getauxval(AT_HWCAP)` 检查 ASIMD，其他 AArch64 构建按可用处理。x86-64 的 `sse2` 档位复用 `kernels_scalar.cpp` 的函数表。日志中的档位名表示派发选择，项目没有单独的 SSE2 实现文件。

## 历史测量

30 s 参考用例，同一二进制只切 `DEKOPHONY_SIMD`（DSP 阶段 `t_render_dsp`）：

| 用例 | `scalar` | `auto` | DSP 加速 | 端到端墙钟 |
|---|---|---|---|---|
| 双耳 Rosella | 1.256 s | **0.640 s** | **1.96×** | 1.690 → **0.941 s** |
| 扬声器 5.1 / 9.1.6 / ADM | — | — | 1.00× | 0 回归（不走这些 kernel） |

原测量中，合成基函数、13 抽头低频拼接和 128 点 FFT 分别加速 5.89、4.50 和 2.24 倍。端到端耗时还包括参数计算、拷贝与写盘。

## 验证

```powershell
$env:DEKOPHONY_SIMD_LOG='1'
$env:DEKOPHONY_SIMD='scalar'
ctest --test-dir build -C Release -R rosella -V
$env:DEKOPHONY_SIMD='auto'
ctest --test-dir build -C Release -R rosella -V
```

## 加一个新的 ISA

1. 写 `kernels_intrin_<isa>.cpp`，实现能实现的槽位，其余留 `nullptr`——派发器会逐
   kernel 回退（AVX-512 单元里的 `qmf_synthesis_basis` 就是这么处理的）。
2. 在 `module/rosella_binaural_renderer/src/simd/CMakeLists.txt` 里加进 `DEKOPHONY_SIMD_SOURCES`、`DEKOPHONY_SIMD_HAVE_<ISA>=1` 和它的编译
   开关，并在 `simd.h` / `dispatch.cpp` 里补上 `Isa`、`isa_rank`、`isa_compiled`、
   `isa_supported` 与 `DEKOPHONY_SIMD` 名字表。
3. 验证：kernel 摘要必须与标量逐字节相同，参考渲染在每个档位上的 SHA-256 都不能变。
