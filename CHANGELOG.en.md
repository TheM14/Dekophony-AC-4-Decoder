# Changelog

[简体中文](CHANGELOG.md)

## v1.0.5

**Faster binaural rendering in the standalone CLI.** CLI usage and the shared library C ABI are unchanged.

- Updated to [Dekophony v2.3.1](https://github.com/TheM14/Dekophony/releases/tag/v2.3.1). With `--binaural`, Rosella's default Public filter bank uses fewer operations for QMF analysis and synthesis. Room convolution reuses the input spectrum across both ears.
- Object decoding, position interpolation and binaural mode switch timing are unchanged. Existing headphone configurations continue to work.
- In upstream Rosella tests, Dekophony v2.3.1 and v2.3.0 produced bit-identical Int24 binaural output for every real-world stream tested. Only streams designed to hit a quantization boundary showed a difference of 1 LSB.

## v1.0.4

**Fixed ASF noise filling and added local recovery for out-of-range A-SPX envelope indices.** CLI usage and the shared library C ABI are unchanged.

- Corrected how the noise generator advances on each draw and when its counter wraps every 255 draws. Within each substream, the LFE and full-band channels draw from the same sequence in bitstream order.
- Noise filling uses the mean power of a nonzero band as its reference. The decoder limits the relative step count to −64 through 56 only when computing the current band's amplitude. Subsequent bands retain the full accumulated difference.
- If an accumulated A-SPX signal or noise index falls outside its range, the decoder skips high-frequency extension only for the affected interval and preserves the core spectrum. For a coupled pair, this applies to both channels. Other independent channels and A-JOC groups are unaffected.
- The decoder tracks signal and noise references separately. A valid frequency-differential envelope restores the corresponding reference, even within the same frame.

## v1.0.3

**Fixed object gain and first-frame timing issues in some A-JOC streams.** CLI usage and the shared library C ABI are unchanged.

- An object that copies gain now uses the preceding object's effective gain in the same update block, including default, held and muted values.
- A non-Mid binaural mode signalled at offset zero in the first packet applies from sample zero. Position and gain ramps keep their original timing, so changing the initial binaural mode no longer affects loudspeaker output.
- The downmix and upmix can now carry different numbers of OAMD updates. A dependent frame with no updates preserves the current scene and ongoing ramps. Independent frames now clear stale dialogue settings that could cause decoding errors.
- A-JOC streams with bed channels now map metadata to the correct channels, including LFE. A pure bed in standard order retains its channel labels. Mixed or reordered beds use stationary objects to preserve track order.
- Dense reconstruction matrices can now omit or explicitly transmit coefficients for disabled decorrelation branches.

Players that read `ObjectAudioFrame` directly should account for a possible nonzero `object_delay_samples` in the first frame. Add this delay when scheduling spatial commands. Binaural commands at sample zero still apply immediately. Use `frame_samples` for the actual length of the first frame, which can span several short packets.

## v1.0.2

**The decoder can now build a seek index in the background during playback.** Players can enable this feature to reduce the wait for the first long seek. It is available in both the C++ module and the shared library C API and is off by default. CLI usage is unchanged.

- When playing a raw stream or an MP4 file, players can query the indexed range in 48 kHz samples. Seeks reuse available entries without waiting for the full scan to finish.
- Foreground reads and seeks take priority. Players can cancel the background scan at any time and resume it later. The session retains the entries built so far.
- Seeking within the indexed range of a raw stream skips the scan of the remaining sync headers, even if the player has yet to query the programme length.

## v1.0.1

**The decoder now supports sample-accurate seeking and state restoration.** Both features are available in the C++ module and the shared library C API. CLI usage is unchanged.

- Players can query the length of raw streams and MP4 files and seek to a specific sample at 48 kHz. MP4 positions follow the edited programme timeline. After a seek, the first frame starts at timestamp zero and carries the object state and binaural modes in effect at the target.
- Sequential reads and seeks share an index. On the first long jump, the decoder skips waveform synthesis for intervening packets and resumes full decoding near the target. Cancelling a seek preserves the previous playback position.
- File and packet inputs both support checkpoints. Restoring a checkpoint in the same session recovers filter state, the timeline and pending object frames.
- Fixed the display of several equations on GitHub in both the Chinese and English mathematical guides.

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
