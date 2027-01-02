# Dekophony AC-4 A-JOC Decoder

[简体中文](README.md) · [Decoder module](module/ac4_ajoc_decoder/README.en.md) · [Mathematical model](module/ac4_ajoc_decoder/docs/ac4-ajoc-decoder-math.en.md) · [Object audio interface](https://github.com/TheM14/Dekophony/blob/d51cebb23ea48dcf3f6d090d4f7184ebe0b9c2fb/docs/object-audio.en.md)

Dekophony AC-4 A-JOC Decoder is a C++20 decoder for **AC-4 A-JOC Level 3 and Level 4**. It reconstructs object waveforms and spatial metadata from 48 kHz streams, exports **ADM BWF** and **DAMF** masters, and renders multichannel speaker or binaural headphone audio.

Use `dekophony-ac4` to process files or link the [AC-4 A-JOC Decoder](module/ac4_ajoc_decoder/README.en.md) directly. Each [`ObjectAudioFrame`](https://github.com/TheM14/Dekophony/blob/d51cebb23ea48dcf3f6d090d4f7184ebe0b9c2fb/include/dekophony/object_audio.h) places object samples, position updates and binaural mode changes on the same sample clock.

## Build and run

Use Git, CMake 3.20 or later and a C++20 compiler. Run these Ninja commands from the repository root. On Windows, use an x64 Developer PowerShell for Visual Studio 2022.

```sh
git submodule update --init -- third_party/dekophony
cmake -S . -B build/cli -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/cli --parallel
ctest --test-dir build/cli --output-on-failure
./build/cli/dekophony-ac4 --help
```

The Git submodule pins [Dekophony v2.3.1](https://github.com/TheM14/Dekophony/commit/d51cebb23ea48dcf3f6d090d4f7184ebe0b9c2fb). Start from a Git checkout. Once the submodule is initialized, the build works offline. For a multi-configuration generator such as Visual Studio, omit `-G Ninja`, add `--config Release` to the build command and pass `-C Release` to CTest. The executable is usually in `build/cli/Release/`.

Prebuilt archives follow the name `dekophony-ac4_v<version>_<platform>.zip`. Extract the archive and run `.\dekophony-ac4.exe --version` on Windows or `./dekophony-ac4 --version` on Linux and macOS. [CI](.github/workflows/ci.yml) builds and tests the CLI and shared library on all three platforms. See [Standalone build](module/ac4_ajoc_decoder/README.en.md#standalone-build) for development headers.

- **Input** supports AC-4 sync streams and a single clear `ac-4` audio track in MP4. The first presentation must consist entirely of A-JOC groups. Multiple groups and shared object metadata are supported. Channel-based AC-4, IMS and mixed presentations are outside the supported scope.
- **Binaural rendering** requires a user-supplied `.personalized_headphone` model. The default path is `HRTF/binaural.personalized_headphone` beside the executable. Other outputs need no model.
- **Tests** use synthetic inputs by default. See the [module tests](module/ac4_ajoc_decoder/README.en.md#tests) to add local streams and reference data.
- **Help** follows the system language with `-h` or `--help`. Use `--help=zh` or `--help=en` to select a language explicitly.

## Command-line usage

Choose one output per invocation. These examples use MP4 and raw sync streams. Without `-o`, the CLI writes to `output/` beside the executable.

```sh
./build/cli/dekophony-ac4 input.mp4 -o song.adm.wav
./build/cli/dekophony-ac4 input.mp4 --damf --bed-layout 5.1 -o song.atmos
./build/cli/dekophony-ac4 input.mp4 --speaker-layout 7.1.4 -o speakers.wav
./build/cli/dekophony-ac4 input.mp4 --binaural --personalized-headphone "listener.personalized_headphone" -o headphones.wav
./build/cli/dekophony-ac4 input.ac4 --objects -o objects.wav
./build/cli/dekophony-ac4 input.ac4 --inspect
```

| Output | Option | Contents |
|---|---|---|
| ADM BWF | Default or `--adm` | One WAV with a 5.1 bed by default. Use `--trajectory-mode dense64` for a finer trajectory grid |
| DAMF | `--damf` | `.atmos`, `.atmos.audio` and `.atmos.metadata`, with a 0.1 bed by default |
| Speaker WAV | `--speaker-layout` | Multichannel PCM in the selected [channel order](https://github.com/TheM14/Dekophony/blob/d51cebb23ea48dcf3f6d090d4f7184ebe0b9c2fb/module/dolby_equal_power_speaker_renderer/README.en.md) |
| Binaural WAV | `--binaural` | [Rosella](https://github.com/TheM14/Dekophony/blob/d51cebb23ea48dcf3f6d090d4f7184ebe0b9c2fb/module/rosella_binaural_renderer/README.en.md) stereo with the Public filterbank by default. Output includes the response tail |
| Object WAV | `--objects` | An LFE slot followed by full-band objects. Float32 waveforms precede spatial gain and carry no scene metadata |

**Masters use 48 kHz, 24-bit integer PCM.** Select the bed with `--bed-layout`. Only LFE carries audio in the bed. If the programme peak exceeds unity, the exporter attenuates every track by the same amount to reach −0.1 dBFS. Each binaural mode used by an object gets one physical track. With 20 full-band objects in Mid, the default ADM has 26 tracks. If one object switches to Near and back to Mid, the total rises to 27. See the [master export guide](https://github.com/TheM14/Dekophony/blob/d51cebb23ea48dcf3f6d090d4f7184ebe0b9c2fb/module/atmos_master_exporter/docs/object-export.en.md).

### Levels, rendering and diagnostics

- `--dialnorm` targets −31 dBFS. Alternatively, `--ac4-target-level N` accepts integers from −31 to 0. The default value of 0 bypasses dialogue normalization. Group gains still apply. `--gain-db` adds gain to the reconstructed waveforms.
- `--binaural-mode near|mid|far` sets the initial object mode and the mode of non-LFE bed channels. The default is Mid. Masters also accept `off`. Subsequent per-object commands take effect at their signalled sample times.
- Speaker and binaural WAVs default to `float32`. Choose `--speaker-format int24` or `--binaural-format int24` for 24-bit output. For 24-bit output, `--clip-action` controls how to handle peaks above full scale.
- `--dry-run` probes the input and prints the planned path. `--inspect` decodes without writing files and reports objects, samples, peak and timing origin. `--limit N` counts packets including pre-roll. `--duration S` rounds the requested duration up to whole packets.
- Progress, realtime speed and ETA go to stderr. The summary goes to stdout. `--no-progress` retains the summary and `--quiet` suppresses both.

## Modules and data flow

```mermaid
flowchart TB
    file["AC-4 / MP4"] --> decoder["AC-4 A-JOC Decoder"]
    packet["raw_ac4_frame"] --> decoder
    decoder --> frame["ObjectAudioFrame"]
    frame --> speaker["Dolby Equal-Power Speaker Renderer"]
    frame --> rosella["Rosella Binaural Renderer"]
    frame --> exporter["Dolby Atmos Master Exporter"]
    frame --> pcm["--objects"]
    speaker --> multichannel["Multichannel PCM"]
    rosella --> stereo["Stereo PCM"]
    exporter --> master["ADM BWF / DAMF"]
    pcm --> objects["Object WAV"]
```

One decoder session handles downmix decoding, A-SPX bandwidth extension and A-JOC reconstruction. The [mathematical model](module/ac4_ajoc_decoder/docs/ac4-ajoc-decoder-math.en.md) follows the signal from the core spectrum to object samples. The [C++ interface](module/ac4_ajoc_decoder/include/dekophony/ac4_ajoc_decoder.h) accepts files and packets. Shared library clients use the [C interface](module/ac4_ajoc_decoder/include/dekophony_ac4_ajoc.h) and the [object audio C ABI (Chinese)](https://github.com/TheM14/Dekophony/blob/d51cebb23ea48dcf3f6d090d4f7184ebe0b9c2fb/docs/object-audio-abi.md).

## License and references

The project uses the [MIT license](LICENSE). See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) for table sources and upstream notices.
