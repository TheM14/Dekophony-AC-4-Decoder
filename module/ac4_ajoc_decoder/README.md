# AC-4 A-JOC Decoder

[English](README.en.md) · [独立构建](#独立构建) · [最小调用示例](#最小调用示例) · [解码会话](#解码会话与调用顺序) · [随机访问](#随机访问与状态恢复) · [对象音频帧](#对象音频帧) · [共享库 C 接口](#动态库会话) · [数学模型](docs/ac4-ajoc-decoder-math.md)（[EN](docs/ac4-ajoc-decoder-math.en.md)）

[`dekophony::ac4::Decoder`](include/dekophony/ac4_ajoc_decoder.h) 从 48 kHz AC-4 A-JOC Level 3 / Level 4 码流重建[对象音频帧](https://github.com/TheM14/Dekophony/blob/1a86f8bb4e303f7da4b7dc3572246d28483bde12/docs/object-audio.md)。输入可以是文件或连续的编码包。输出为平面 float32 PCM、空间 OAMD 和逐对象双耳模式。内部使用双精度，默认保留全部 64 个子带，使用严格全通滤波器，输出不限幅。

[核心解码与 A-SPX](src/core/) 和 [A-JOC 重建](src/ajoc/)共用位流游标和复数子带历史。[解码流水线](src/pipeline.cpp)在一个会话中维护各组的滤波器和参数队列，[交付时间轴](src/timeline.cpp)合并各组的对象与场景。

## 独立构建

需要 Git、CMake 3.20+ 和 C++20 编译器。从仓库根目录执行以下命令。

```sh
git submodule update --init -- third_party/dekophony
cmake -S module/ac4_ajoc_decoder -B build/module -DCMAKE_BUILD_TYPE=Release -DDEKOPHONY_BUILD_TESTS=ON
cmake --build build/module --config Release --parallel
ctest --test-dir build/module -C Release --output-on-failure
cmake --install build/module --config Release --prefix build/stage-module
```

模块复用 Dekophony 的文件读取、FFT 和 SIMD 实现。宿主已有 Dekophony v2.3.0 的 `eac3_decoder` 和 `rosella_binaural_renderer` 目标时直接复用，否则从固定的 Git 子模块构建。只取对象帧无需母版导出器或 HRTF 文件。

在宿主项目中链接静态库时，MSVC 运行库应与[上游构建设置](https://github.com/TheM14/Dekophony/blob/1a86f8bb4e303f7da4b7dc3572246d28483bde12/cmake/DekophonyNative.cmake)一致，Release 使用 `/MT`，Debug 使用 `/MTd`。

```cmake
add_subdirectory(path/to/Dekophony-AC-4-Decoder/module/ac4_ajoc_decoder ac4)
target_link_libraries(my_player PRIVATE ac4_ajoc_decoder)
if(MSVC)
    set_property(TARGET my_player PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()
```

## 最小调用示例

以下函数只需链接 `ac4_ajoc_decoder`。`path` 使用 UTF-8。`consume` 可在回调中读取 PCM 和场景，也可将 `frame.view()` 传给同步处理的后端。

```cpp
#include "dekophony/ac4_ajoc_decoder.h"

dekophony::Status decode_file(const std::string& path,
                              void (*consume)(const dekophony::audio::ObjectAudioFrame&)) {
    using namespace dekophony;
    ac4::Decoder decoder;
    ac4::DecodeRequest request;
    request.path = path;
    auto status = decoder.open(request);
    if (!status.ok()) { return status; }

    audio::ObjectAudioFrame frame;
    for (;;) {
        bool eof = false;
        status = decoder.read(frame, eof);
        if (!status.ok() || eof) { return status; }
        consume(frame);
    }
}
```

## 解码会话与调用顺序

- **文件输入**　`open` 解码首包以确定布局。循环调用 `read`，成功且 `eof == false` 时取得一帧。一直读到 `eof`，以收齐延迟补偿产生的尾部采样。
- **逐包输入**　调用 `open_stream` 后，每次 `push_packet` 提交一个去掉同步头和 CRC 的 `raw_ac4_frame`。每包之后在 `ready()` 为真时反复 `pull`。最后调用一次 `finish`，再取尽余帧。一次提交可能产生零帧、一帧或多帧。解码出错后可以恢复已有检查点或重新打开会话。
- **进度**　`stats().coded_frames` 是从流首算起的包位置。`stats().samples` 和 `stats().updates` 从打开或最近一次成功定位开始统计已交付的采样和场景更新。文件的 `packet_count()` 包含预卷并受 `frame_limit` 限制。MP4 使用样本表，裸流首次查询时扫描并缓存同步头计数。查询不改变读取位置。逐包模式或总数未知时返回 0。

### 随机访问与状态恢复

文件的 `sample_count()` 返回应用 MP4 编辑窗口和 `frame_limit` 后的 48 kHz 采样数。调用 `seek(sample)` 后，下一次 `read` 从目标采样开始，`pts_samples` 从 0 重新计时。加上 `sample` 即为节目位置。定位到总长度时直接读到 EOF。逐包输入的长度为 0，定位由宿主管理。

- **文件定位**　顺序读取和定位共用有数量上限的索引。第一次远跳仍需解析尚未索引的包，恢复各组的差分参数、A-SPX 相位和 OAMD。解码器在目标前预热滤波器，并在切点交付已生效的场景与双耳模式。起始波形可能与从头解码有微小差异。`seek(sample, cancelled)` 在回调返回 `true` 时返回 `DEKOPHONY_ERR_CANCELLED`。取消或定位失败时原读取位置保持不变。
- **渲染预卷**　播放器应在目标之前定位，按后端的处理块向下对齐起点。当前扬声器和 Rosella 后端可共用 512 采样点的对齐方式。定位成功后重置渲染器，从局部时间 0 开始送帧，按实际输出采样数丢弃预卷，保留跨过目标的块中剩余的采样。
- **精确恢复**　用 `Decoder::CheckpointPtr point` 接收 `checkpoint(point)` 保存的滤波器、时间轴和待取帧。`restore(point)` 可在同一次打开期间反复恢复。逐包输入恢复后先取走待取帧，从 `stats().coded_frames` 指示的下一个包继续提交。检查点由调用方持有，保存时不包含外部渲染器的状态。

### 输入范围

[码流解析器](src/toc.cpp)读取版本 2 的首个呈现，支持多组 A-JOC 和共享 OAMD。各组必须使用 A-JOC，节目内的输出布局和帧率保持不变。声道式 AC-4、IMS、HSF 和采样率倍频不在支持范围内。

[文件输入](src/input.cpp)接受以 `AC40` 或 `AC41` 同步字开始的裸流，后者校验 CRC。MP4 需要单条明文 `ac-4` 音轨和单一样本描述，使用 `stsz`、`stsc`、`stco` 或 `co64` 以及等间隔的 `stts`。支持一个速率为 1 的连续编辑窗口，先解码预卷，再裁剪交付区间。分片 MP4、多段编辑或非零合成偏移需要宿主自行解复用并处理时间轴。

### 解码选项

| `ac4::Options` | 默认值 | 作用 |
|---|---|---|
| `target_level` | `0` | 旁路 dialnorm。−31 至 −1 指定目标 dBFS，组增益始终生效 |
| `model`、`bandwidth` | `Analytic`、`Full` | 严格全通和完整带宽。其余模型和带宽用于对照 |
| `apply_aspx`、`preflatten` | `true`、`false` | 启用 A-SPX。开启预平坦化后仍须码流发出相应信令 |
| `adaptive`、`inclusive_ramps` | `true`、`true` | 允许支持的核心布局变化，矩阵在首个时隙先递增再使用 |
| `skip_first_frame`、`retain_signal_delay` | `false`、`false` | 可将首包作为静音预卷，或同时保留 PCM 和元数据的因果延迟 |

## 对象音频帧

[`audio::ObjectAudioFrame`](https://github.com/TheM14/Dekophony/blob/1a86f8bb4e303f7da4b7dc3572246d28483bde12/include/dekophony/object_audio.h) 拥有 PCM 和场景。示例每次读取复用同一帧，跨回调保留数据时需要复制。

- **采样**　`pts_samples` 从 0 连续递增。每个平面有 `frame_samples` 个采样点，末帧和因多次场景更新而拆开的帧可能较短。
- **对象**　`object_count` 只计全频对象。`plane(0)` 为 LFE，多路 LFE 分别施加电平后相加，缺少时填零。`plane(1)` 起按呈现组和组内声明顺序排列。有 LFE 时场景首项为 LFE Bed。`audio::object_indices(scene)[j]` 给出 `plane(j + 1)` 对应的场景下标。
- **时序**　`metadata` 为空时延续已有场景。命令的绝对采样点为 `pts_samples + blocks[0].block_offset_samples`，已包含元素偏移。`outer_offset` 和 `object_delay_samples` 均为零。
- **[双耳模式](docs/ac4-ajoc-decoder-math.md#93-双耳模式的覆盖与保持)**　`ObjectRenderState::binaural_mode` 有值时在命令采样点切换，缺省时保持上一值。位置、大小和增益仍按各自的渐变规则变化。LFE 不携带双耳命令。

公共场景采用首份适用的节目 trim，逐对象 trim bypass 最多保存 16 个槽位。屏幕比例、深度、距离等 AC-4 专用字段没有完整的公共表示。

## 动态库会话

独立安装后，配套 C 头文件位于 `build/stage-module/include/`。共享库 `dekophony_ac4_ajoc` 的 [C 接口](include/dekophony_ac4_ajoc.h) 使用解码器 ABI 1。`dekophony_ac4_ajoc_create` 传入文件路径时用 `read`，传入 `NULL` 时用 `push`、`ready`、`pull` 和 `finish`。调用结束用 `destroy` 释放会话。`dekophony_ac4_ajoc_last_error` 返回当前线程的错误信息和阶段。

文件长度和定位分别使用 `dekophony_ac4_ajoc_sample_count`、`dekophony_ac4_ajoc_seek`。取消回调可传 `NULL`，返回非零值表示取消。两种输入都可用 `dekophony_ac4_ajoc_checkpoint` 保存状态，使用 `dekophony_ac4_ajoc_restore` 恢复，最后用 `dekophony_ac4_ajoc_checkpoint_destroy` 释放句柄。

[对象帧 ABI](https://github.com/TheM14/Dekophony/blob/1a86f8bb4e303f7da4b7dc3572246d28483bde12/docs/object-audio-abi.md) 单独版本化。每次按 `dekophony_object_frame.abi_version` 读取，显式双耳命令使用 v2，其他帧可使用 v1。仅当帧为 v2 且 `has_binaural_mode` 置位时读取 `binaural_mode`，其余情况沿用前值。`read` 和 `pull` 借出的数据在下次 `read`、`pull` 或 `destroy` 前有效。

## 测试

[默认测试](tests/)使用合成数据。配置 CMake 时可指定以下本地资源。数值比较使用[绝对误差](docs/ac4-ajoc-decoder-math.md#10-数值复核)。

| CMake 变量 | 用途 |
|---|---|
| `AC4_TEST_STREAMS` | 包含 `.ac4` 裸流的目录，增加语法、对象 PCM 和公开帧测试 |
| `AC4_PCM_REFERENCE` | 与上项配合，提供同名的 `.ref` 和 `.meta` 参考文件 |
| `AC4_BACKEND_INPUT` | 固定 Mid 的测试流，启用文件 ABI 测试。构建[命令行](../../README.md)时还检查进度、母版、扬声器和对象 WAV |
| `AC4_HEADPHONE_MODEL` | 与上一项配合，增加双耳 WAV 渲染测试 |

`.ref` 按采样点交错保存 float64，实际存在的 LFE 占第一列。`.meta` 的每行以空格分隔，依次记录采样点、渐变采样数、从 0 开始的场景下标、LFE 标志、线性增益、归一化 x、y、z 和三个宽度分量。同一时刻按场景声明顺序排列。
