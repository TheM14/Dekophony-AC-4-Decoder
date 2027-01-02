# AC-4 A-JOC Decoder

[English](README.en.md) · [独立构建](#独立构建) · [最小调用示例](#最小调用示例) · [解码会话](#解码会话与调用顺序) · [随机访问](#随机访问与状态恢复) · [后台索引](#后台建立索引) · [对象音频帧](#对象音频帧) · [共享库 C 接口](#动态库会话) · [数学模型](docs/ac4-ajoc-decoder-math.md)（[EN](docs/ac4-ajoc-decoder-math.en.md)）

[`dekophony::ac4::Decoder`](include/dekophony/ac4_ajoc_decoder.h) 从 48 kHz AC-4 A-JOC Level 3 / Level 4 码流重建[对象音频帧](https://github.com/TheM14/Dekophony/blob/d51cebb23ea48dcf3f6d090d4f7184ebe0b9c2fb/docs/object-audio.md)。输入可以是文件或连续的编码包。输出为平面 float32 PCM、空间 OAMD 和逐对象双耳模式。内部使用双精度，默认保留全部 64 个子带，使用严格全通滤波器，输出不限幅。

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

模块复用 Dekophony 的文件读取、FFT 和 SIMD 实现。宿主已有 Dekophony v2.3.1 的 `eac3_decoder` 和 `rosella_binaural_renderer` 目标时直接复用，否则从固定的 Git 子模块构建。只取对象帧无需母版导出器或 HRTF 文件。

在宿主项目中链接静态库时，MSVC 运行库应与[上游构建设置](https://github.com/TheM14/Dekophony/blob/d51cebb23ea48dcf3f6d090d4f7184ebe0b9c2fb/cmake/DekophonyNative.cmake)一致，Release 使用 `/MT`，Debug 使用 `/MTd`。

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

### 后台建立索引

后台索引默认关闭，仅支持文件输入。播放器交付首帧后，可在当前会话调用一次 `decoder.start_background_index()`。检查返回状态后继续读取，无需等待扫描结束。启动失败时仍可照常播放。定位时复用此会话，重新打开文件会丢失索引。

- **查看进度**　`index_progress()` 不读取文件。`indexed_samples` 是应用编辑窗口后已覆盖的 48 kHz 采样数，区间为 `[0, indexed_samples)`。`indexed_packets` 和 `total_packets` 按编码包计。裸流的总包数在计数或扫描到末尾前为 0。显示进度无需调用 `sample_count()`。即使后台状态为 `Idle`，顺序读取和前台定位也会更新索引。
- **拖动定位**　直接在解码线程调用 `seek`，沿用上面的渲染预卷。目标在已覆盖范围内时可立即复用索引，仍需预热滤波器。超出范围时前台接手解析缺口，首次远跳仍可能耗时。连续拖动时可用请求序号取消过时的定位，让最新请求接着使用已建立的索引。
- **暂停和继续**　`cancel_background_index()` 异步请求停止后台扫描，保留已发布的索引。它与 `seek` 的取消回调互相独立。在 `Cancelling` 期间重启会返回 `DEKOPHONY_ERR_STATE`，到 `Cancelled` 后可再次启动。处于 `Building` 或 `Complete` 时重复启动会返回成功，保留原有进度。`Failed` 时从进度的 `error` 读取错误码，可继续播放或重试。

以下示例中，`first_sample` 是预卷对齐后的起点。`latest` 是播放器收到新请求时更新的原子序号，`request_id` 随本次请求入队。只在定位成功后重置渲染器。

```cpp
#include <atomic>
#include "dekophony/ac4_ajoc_decoder.h"

dekophony::Status seek_for_playback(dekophony::ac4::Decoder& decoder, uint64_t first_sample,
                                    const std::atomic<uint64_t>& latest, uint64_t request_id) {
    return decoder.seek(first_sample, [&] { return latest.load() != request_id; });
}
```

三个索引接口可与 `read` 或 `seek` 并发调用。宿主应串行执行前台解码和定位，独占执行打开、关闭和销毁。会话期间保持源文件不变。`close` 和析构会停止并回收后台线程。

[后台线程](src/seek_index.cpp)使用独立的文件句柄和解析状态，遇到前台读取或定位时在包边界暂停。扫描时按处理用时和读取字节数分批限速，只解析恢复所需的参数，不合成 PCM。前后台共用最多 128 个索引项，长节目逐步扩大间隔，关闭文件后释放。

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

[`audio::ObjectAudioFrame`](https://github.com/TheM14/Dekophony/blob/d51cebb23ea48dcf3f6d090d4f7184ebe0b9c2fb/include/dekophony/object_audio.h) 拥有 PCM 和场景。示例每次读取复用同一帧，跨回调保留数据时需要复制。

- **采样**　`pts_samples` 从 0 连续递增。每个平面有 `frame_samples` 个采样点，末帧和因多次场景更新而拆开的帧可能较短。若首个双耳命令覆盖多个短包的预卷，首帧可跨包，按 `frame_samples` 读取。
- **对象**　`object_count` 只计全频对象。`plane(0)` 为 LFE，多路 LFE 分别施加电平后相加，缺少时填零。`plane(1)` 起按呈现组和组内声明顺序排列。有 LFE 时场景首项为 LFE Bed。`audio::object_indices(scene)[j]` 给出 `plane(j + 1)` 对应的场景下标。按标准顺序排列的纯床保留 BED 标签。混合或乱序的床用固定坐标对象保持原轨序。暂不支持 ISF。
- **时序**　`metadata` 为空时延续已有场景。空间命令的绝对采样点为 `pts_samples + blocks[0].block_offset_samples + object_delay_samples`。`outer_offset` 始终为零。只有首帧的非 Mid 双耳模式需要覆盖预卷时，`object_delay_samples` 才可能非零。
- **[双耳模式](docs/ac4-ajoc-decoder-math.md#93-双耳模式的覆盖与保持)**　`ObjectRenderState::binaural_mode` 有值时在命令采样点切换，缺省时保持上一值。若 `pts_samples` 和块偏移均为零，初始模式从采样点 0 生效，无需加上空间延迟。位置、大小和增益仍按各自的渐变规则变化。LFE 不携带双耳命令。

公共场景采用首份适用的节目 trim，逐对象 trim bypass 最多保存 16 个槽位。屏幕比例、深度、距离等 AC-4 专用字段没有完整的公共表示。

## 动态库会话

独立安装后，配套 C 头文件位于 `build/stage-module/include/`。共享库 `dekophony_ac4_ajoc` 的 [C 接口](include/dekophony_ac4_ajoc.h) 使用解码器 ABI 1。`dekophony_ac4_ajoc_create` 传入文件路径时用 `read`，传入 `NULL` 时用 `push`、`ready`、`pull` 和 `finish`。调用结束用 `destroy` 释放会话。`dekophony_ac4_ajoc_last_error` 返回当前线程的错误信息和阶段。

文件长度和定位分别使用 `dekophony_ac4_ajoc_sample_count`、`dekophony_ac4_ajoc_seek`。取消回调可传 `NULL`，返回非零值表示取消。两种输入都可用 `dekophony_ac4_ajoc_checkpoint` 保存状态，使用 `dekophony_ac4_ajoc_restore` 恢复，最后用 `dekophony_ac4_ajoc_checkpoint_destroy` 释放句柄。

后台索引使用 `dekophony_ac4_ajoc_start_background_index`、`dekophony_ac4_ajoc_index_progress` 和 `dekophony_ac4_ajoc_cancel_background_index`。查询成功后检查 `dekophony_ac4_index_progress.state`，在 `DEKOPHONY_AC4_INDEX_FAILED` 时读取 `error`。这些函数是 ABI 1 的新增符号，使用时需配套共享库。

[对象帧 ABI](https://github.com/TheM14/Dekophony/blob/d51cebb23ea48dcf3f6d090d4f7184ebe0b9c2fb/docs/object-audio-abi.md) 单独版本化。每次按 `dekophony_object_frame.abi_version` 读取，显式双耳命令使用 v2，其他帧可使用 v1。仅当帧为 v2 且 `has_binaural_mode` 置位时读取 `binaural_mode`，其余情况沿用前值。`read` 和 `pull` 借出的数据在下次 `read`、`pull` 或 `destroy` 前有效。

## 测试

[默认测试](tests/)使用合成数据。配置 CMake 时可指定以下本地资源。数值比较使用[绝对误差](docs/ac4-ajoc-decoder-math.md#10-数值复核)。

| CMake 变量 | 用途 |
|---|---|
| `AC4_TEST_STREAMS` | 包含 `.ac4` 裸流的目录，增加语法、对象 PCM 和公开帧测试 |
| `AC4_PCM_REFERENCE` | 与上项配合，提供同名的 `.ref` 和 `.meta` 参考文件 |
| `AC4_BACKEND_INPUT` | 固定 Mid 的测试流，启用文件 ABI 测试。构建[命令行](../../README.md)时还检查进度、母版、扬声器和对象 WAV |
| `AC4_HEADPHONE_MODEL` | 与上一项配合，增加双耳 WAV 渲染测试 |

`.ref` 按采样点交错保存 float64，实际存在的 LFE 占第一列。`.meta` 的每行以空格分隔，依次记录采样点、渐变采样数、从 0 开始的场景下标、LFE 标志、线性增益、归一化 x、y、z 和三个宽度分量。同一时刻按场景声明顺序排列。
