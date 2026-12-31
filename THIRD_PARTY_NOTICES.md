# Third-party notices

## Dekophony

The CLI and the decoder use code from [Dekophony](https://github.com/TheM14/Dekophony).
The submodule at `third_party/dekophony` pins the source revision. Binary packages
include the upstream MIT license and third-party notices under `licenses/Dekophony/`.

## AC-4

The decoder implements the syntax and numerical tables described in ETSI TS 103 190.
Part 1 covers the ASF codebooks, A-SPX codebooks and noise sequence, and the QMF
prototype. Part 2 covers A-JOC codebooks and parameter bands. The source headers
identify the corresponding tables.

The distribution does not include test programmes, headphone models or reference
decoders. Supply your own audio and a compatible model for binaural rendering.
