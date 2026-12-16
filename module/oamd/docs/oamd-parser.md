# OAMD 载荷与场景接口

[模块与构建](../README.md) · [公共头文件](../include/oamd_parser.h) · [独立测试](../tests/test_oamd_metadata.cpp)

输入为一个完整 ID11 载荷的首字节指针和字节数。从 [EMDF](../../emdf/docs/emdf-parser.md) 提取载荷时，外层采样偏移需要另外保存。解析器自身不分配 PCM，也不推断解码器时延。

## 按需要选择入口

| 入口 | 返回的内容 | 使用范围 |
| --- | --- | --- |
| `parse_id11_state` | `OamdUpdate::frame_state`，包含节目声明、对象和时间块 | 重建及需要多块场景的应用 |
| `parse_id11` | 保留旧位置槽的更新视图 | 只接受单位置块、最多 16 槽的输入 |
| `parse_id11_verbose` | 旧视图和 `ParseTrace` | 检查元素数、位位置和 Bed 声明 |
| `parse_id11_bed_assignments` | `BedAssignment` 列表 | 只检查节目头中的 Bed 声道声明 |
| `parse_trim` | 节目 Trim 和是否存在的标志 | 只需要校准值的调用方 |

## 消费解析结果

每次调用先检查 [`Status`](../../../include/dekophony/status.h)。失败时丢弃本次输出，错误码、阶段和消息可供诊断。`parse_id11_state` 成功后，`frame_state` 拥有展开的 [`audio::Scene`](../../../docs/object-audio.md)。对象索引和时间块索引是不同的维度。第 `i` 个对象在第 `b` 个时间块中的渲染属性由 `objects[i].blocks[b].render` 给出，时间由场景的 `blocks[b]` 给出。

解析器将元素偏移 `sample_offset` 计入每个 `block_offset_samples`。把解析结果装入对象帧时，直接复制场景，并把 [EMDF 目录中的时间偏移](../../emdf/docs/emdf-parser.md) `Payload::sample_offset` 放入 `outer_offset`。后者来自 ID11 的目录项，与容器或载荷的起始位无关。[对象音频模型](../../../docs/object-audio.md)给出了各消费端的完整调度算例。

节目声明决定对象与 Bed、LFE 的关系。对象数组下标不能直接当成输出 PCM 平面号。`has_trim` 表示当前载荷是否提供新的节目 Trim，缺失时调用方可以延续上一次有效值。旧槽更新中的负坐标码表示该轴沿用原值。完整场景的 `qz` 允许负高度，不能套用旧槽的哨兵值规则。解析器对 Bed、ISF 及非活动项使用的初始位置为房间中心 `(16384, 16384, 0)`。直接构造 `ObjectRenderState{}` 则为正前方 `(16384, 0, 0)`。

[重建数学第 11 节](../../joc_rebuilder/docs/joc-rebuilder-math.md)说明采样偏移、时间调度、位置和属性换算。目标布局、ISF 渲染系数和耳机模型由各渲染器维护。
