# 更新日志

[English](CHANGELOG.en.md)

## v1.0.0

**支持 48 kHz AC-4 A-JOC Level 3 和 Level 4 解码。** `dekophony-ac4` 可从裸流或 MP4 文件重建音频对象，导出 ADM BWF 或 DAMF 母版，也可渲染为多声道 WAV 或双耳 WAV。

### 文件输入与对象重建

- MP4 输入支持含单条未加密 `ac-4` 音轨的非分片文件。解码器读取首个呈现，可合并多组 A-JOC，并解析各组共享的对象音频元数据（OAMD）。暂不支持声道式 AC-4、IMS 和混合编码呈现。
- 支持 A-SPX 频谱扩展和组增益。用 `--dialnorm` 可将对白参考电平设为 −31 dBFS。解码器内部使用双精度，默认保留全部 64 个子带，采用严格全通滤波器，对象 PCM 不限幅。
- 解码器跨帧跟踪对象的位置、大小、增益和双耳模式。裁去 MP4 预卷时，首个可听采样点继承裁剪处的对象状态，尚未结束的渐变继续到原定终点。

### 渲染与母版导出

- 默认导出 ADM BWF，使用 5.1 Bed。用 `--damf` 导出 DAMF，默认使用 0.1 Bed。两种格式都按对象实际用到的双耳模式分轨。例如 Mid → Near → Mid 只占两轨，第二次进入 Mid 时复用原轨。LFE 始终只写一次。
- `--speaker-layout` 和 `--binaural` 分别调用 Dekophony v2.3.0 的扬声器渲染器和 Rosella 双耳渲染器。Rosella 按码流指定的采样时刻为每个对象切换双耳模式。双耳渲染需要自备 `.personalized_headphone` 模型。
- 用 `--objects` 可将重建的对象波形写入多轨 float32 WAV。首轨为 LFE 保留槽，随后按码流声明顺序写入全频对象。

### 开发接口与发布包

- C++ 模块 `ac4_ajoc_decoder` 可独立构建。`dekophony::ac4::Decoder` 支持文件和逐包输入，通过 `ObjectAudioFrame` 逐帧交付对象 PCM、空间元数据、双耳模式和采样时间。
- Windows x64、Linux x64 和 macOS arm64 发布包均包含命令行程序和解码器共享库 `dekophony_ac4_ajoc`。配套 C 头文件可从同一版本的源码通过 `cmake --install` 安装。
