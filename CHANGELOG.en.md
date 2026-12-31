# Changelog

[简体中文](CHANGELOG.md)

## v1.0.0

**Supports decoding 48 kHz AC-4 A-JOC Level 3 and Level 4 streams.** `dekophony-ac4` reconstructs audio objects from raw streams or MP4 files. You can export an ADM BWF or DAMF master, or render a multichannel or binaural WAV.

### File input and object reconstruction

- MP4 input supports non-fragmented files with a single unencrypted `ac-4` track. The decoder selects the first presentation, combines multiple A-JOC groups and reads shared object audio metadata (OAMD). Channel-based AC-4, IMS and mixed presentations are unsupported.
- The decoder supports A-SPX spectral extension and group gain. Use `--dialnorm` to set the dialogue reference level to −31 dBFS. Processing uses double precision and defaults to all 64 subbands and strict all-pass filters. Object PCM remains unclipped.
- The decoder tracks each object's position, size, gain and binaural mode across frames. When an MP4 edit removes pre-roll, the first audible sample inherits the object state at the cut. Ramps already in progress continue to their original endpoints.

### Rendering and master export

- The CLI exports ADM BWF with a 5.1 bed by default. Use `--damf` for DAMF, which defaults to a 0.1 bed. Both formats use one track per distinct binaural mode for each object. For example, Mid → Near → Mid uses two tracks and reuses the first when the object returns to Mid. LFE is written once.
- Use `--speaker-layout` for the loudspeaker renderer or `--binaural` for the Rosella binaural renderer, both from Dekophony v2.3.0. Rosella switches each object's binaural mode at the sample specified in the stream. Binaural rendering requires a user-supplied `.personalized_headphone` model.
- Use `--objects` to write the reconstructed waveforms to a multichannel float32 WAV. The first channel is reserved for LFE, followed by the full-band objects in declaration order.

### Developer APIs and release packages

- The `ac4_ajoc_decoder` C++ module builds independently. `dekophony::ac4::Decoder` accepts files or individual packets and delivers object PCM, spatial metadata, binaural modes and sample timing together in each `ObjectAudioFrame`.
- The Windows x64, Linux x64 and macOS arm64 packages include the CLI and the `dekophony_ac4_ajoc` shared library. To install the matching C headers, build the same source release and run `cmake --install`.
