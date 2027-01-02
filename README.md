# Dekophony AC-4 A-JOC Decoder

[English](README.en.md) · [解码模块](module/ac4_ajoc_decoder/README.md) · [数学模型](module/ac4_ajoc_decoder/docs/ac4-ajoc-decoder-math.md) · [对象音频接口](https://github.com/TheM14/Dekophony/blob/d51cebb23ea48dcf3f6d090d4f7184ebe0b9c2fb/docs/object-audio.md)

Dekophony AC-4 A-JOC Decoder 是一个 C++20 **AC-4 A-JOC Level 3 / Level 4** 解码器。它从 48 kHz 码流重建对象波形和空间元数据，可将对象导出为 **ADM BWF** 和 **DAMF** 母版，也可渲染为多声道扬声器或双耳耳机音频。

命令行程序 `dekophony-ac4` 直接处理文件。宿主应用可单独链接 [AC-4 A-JOC Decoder](module/ac4_ajoc_decoder/README.md)，逐帧取得 [`ObjectAudioFrame`](https://github.com/TheM14/Dekophony/blob/d51cebb23ea48dcf3f6d090d4f7184ebe0b9c2fb/include/dekophony/object_audio.h)。同一帧中的对象波形、位置和双耳模式共用采样时钟。

## 构建与运行

需要 Git、CMake 3.20 或更高版本和 C++20 编译器。以下命令在仓库根目录执行，使用 Ninja。Windows 可在 Visual Studio 2022 的 x64 开发者 PowerShell 中运行。

```sh
git submodule update --init -- third_party/dekophony
cmake -S . -B build/cli -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/cli --parallel
ctest --test-dir build/cli --output-on-failure
./build/cli/dekophony-ac4 --help
```

Git 子模块锁定 [Dekophony v2.3.1](https://github.com/TheM14/Dekophony/commit/d51cebb23ea48dcf3f6d090d4f7184ebe0b9c2fb)。请在 Git 工作树中构建。初始化子模块后即可离线构建。改用 Visual Studio 等多配置生成器时，省略 `-G Ninja`，构建加 `--config Release`，测试加 `-C Release`，程序通常位于 `build/cli/Release/`。

也可解压对应平台的 `dekophony-ac4_v<版本号>_<平台>.zip`，在包根目录运行 `.\dekophony-ac4.exe --version`（Windows）或 `./dekophony-ac4 --version`（Linux、macOS）。[持续集成](.github/workflows/ci.yml) 在三个平台上构建和测试程序及动态库。开发用头文件见[独立构建](module/ac4_ajoc_decoder/README.md#独立构建)。

- **输入**　支持 AC-4 同步流和 MP4 中的单条明文 `ac-4` 音轨。首个呈现须全部由 A-JOC 组构成。支持多组和共享对象元数据。声道式 AC-4、IMS 和混合编码呈现不在当前范围内。
- **双耳渲染**　需要自备 `.personalized_headphone` 模型。默认查找程序旁的 `HRTF/binaural.personalized_headphone`。其他输出无需该文件。
- **测试**　默认测试使用合成输入。可按[模块测试说明](module/ac4_ajoc_decoder/README.md#测试)加入本地码流和参考数据。
- **帮助**　`-h` 和 `--help` 按系统语言显示帮助。`--help=zh` 和 `--help=en` 可直接指定语言。

## 命令行用法

每次调用选择一种输出。以下示例分别处理 MP4 和裸流。省略 `-o` 时，程序将成品写入可执行文件旁的 `output/`。

```sh
./build/cli/dekophony-ac4 input.mp4 -o song.adm.wav
./build/cli/dekophony-ac4 input.mp4 --damf --bed-layout 5.1 -o song.atmos
./build/cli/dekophony-ac4 input.mp4 --speaker-layout 7.1.4 -o speakers.wav
./build/cli/dekophony-ac4 input.mp4 --binaural --personalized-headphone "listener.personalized_headphone" -o headphones.wav
./build/cli/dekophony-ac4 input.ac4 --objects -o objects.wav
./build/cli/dekophony-ac4 input.ac4 --inspect
```

| 输出格式 | 命令行选项 | 产物说明 |
|---|---|---|
| ADM BWF | 默认或 `--adm` | 单个 WAV，默认 5.1 Bed。`--trajectory-mode dense64` 按更密的时间网格写入对象轨迹 |
| DAMF | `--damf` | `.atmos`、`.atmos.audio` 和 `.atmos.metadata`，默认 0.1 Bed |
| 扬声器 WAV | `--speaker-layout` | 按[布局与声道顺序](https://github.com/TheM14/Dekophony/blob/d51cebb23ea48dcf3f6d090d4f7184ebe0b9c2fb/module/dolby_equal_power_speaker_renderer/README.md)输出多声道 PCM |
| 双耳 WAV | `--binaural` | [Rosella](https://github.com/TheM14/Dekophony/blob/d51cebb23ea48dcf3f6d090d4f7184ebe0b9c2fb/module/rosella_binaural_renderer/README.md) 立体声，默认 Public 滤波器组。节目结束后保留响应尾声 |
| 对象 WAV | `--objects` | 首轨为 LFE 保留槽，随后为全频对象。保留未施加空间增益的 float32 波形，不含场景元数据 |

**母版固定为 48 kHz、24 位整数 PCM。** `--bed-layout` 选择声床，其中只有 LFE 承载音频。节目峰值超过 1 时，全部轨道统一衰减至 −0.1 dBFS。双耳模式切换时，同一对象用过的每种模式各占一条物理轨。20 个全频对象均为 Mid 时，默认 ADM 共 26 轨。若其中一个对象从 Mid 切换到 Near 再回到 Mid，轨数为 27。详见[母版导出指南](https://github.com/TheM14/Dekophony/blob/d51cebb23ea48dcf3f6d090d4f7184ebe0b9c2fb/module/atmos_master_exporter/docs/object-export.md)。

### 电平、渲染与诊断

- `--dialnorm` 将对白参考电平设为 −31 dBFS。`--ac4-target-level N` 可指定 −31 至 0 的整数，默认 0 旁路。组增益仍然生效。`--gain-db` 对重建波形应用附加增益。
- `--binaural-mode near|mid|far` 设置对象第一条命令前的初值和非 LFE 床声道的模式，默认 Mid。母版还接受 `off`。逐对象命令按码流时刻生效。
- 扬声器和双耳 WAV 默认使用 `float32`，可分别用 `--speaker-format int24` 和 `--binaural-format int24` 改为 24 位。24 位输出的削波策略由 `--clip-action` 控制。
- `--dry-run` 探测输入并显示输出路径。`--inspect` 实际解码并报告对象数、采样数、峰值和时间原点，不写文件。`--limit N` 按编码包截取，包含预卷。`--duration S` 将指定时长向上取整到整包。
- 进度、实时倍速和预计剩余时间写入标准错误，摘要写入标准输出。`--no-progress` 保留摘要，`--quiet` 同时关闭两者。

## 模块与数据流

```mermaid
flowchart TB
    file["AC-4 / MP4"] --> decoder["AC-4 A-JOC Decoder"]
    packet["raw_ac4_frame"] --> decoder
    decoder --> frame["ObjectAudioFrame"]
    frame --> speaker["Dolby Equal-Power Speaker Renderer"]
    frame --> rosella["Rosella Binaural Renderer"]
    frame --> exporter["Dolby Atmos Master Exporter"]
    frame --> pcm["--objects"]
    speaker --> multichannel["多声道 PCM"]
    rosella --> stereo["双声道 PCM"]
    exporter --> master["ADM BWF / DAMF"]
    pcm --> objects["对象 WAV"]
```

解码器在同一会话中完成下混解码、A-SPX 带宽扩展和 A-JOC 对象重建。[数学模型](module/ac4_ajoc_decoder/docs/ac4-ajoc-decoder-math.md)推导从核心频谱到对象采样点的计算。[C++ 接口](module/ac4_ajoc_decoder/include/dekophony/ac4_ajoc_decoder.h)支持文件和逐包输入，跨动态库调用使用 [C 接口](module/ac4_ajoc_decoder/include/dekophony_ac4_ajoc.h)和[对象音频 C ABI](https://github.com/TheM14/Dekophony/blob/d51cebb23ea48dcf3f6d090d4f7184ebe0b9c2fb/docs/object-audio-abi.md)。

## 许可与参考资料

项目采用 [MIT 许可](LICENSE)。码表来源和上游声明见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。
