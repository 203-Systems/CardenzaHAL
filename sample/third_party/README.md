# Vendored decoders

The sample library's FLAC, MP3 and Ogg Vorbis decoders (docs/SAMPLES.md), each one file, kept exactly as its
author publishes it: never edit them here. Their configuration is `sample/internal/config.h`, their implementations
are compiled by `sample/internal/third_party_flac.c`, `_mp3.c` and `_vorbis.c` (without our warnings; each empty when
its decoder is left out in menuconfig), and the library talks to them only from `sample/internal/flac.cpp`,
`mp3.cpp` and `vorbis.cpp`.

| File | Version | From | License (our choice of the author's) |
| --- | --- | --- | --- |
| `dr_flac.h` | dr_flac 0.13.5 (unreleased) | [mackron/dr_libs](https://github.com/mackron/dr_libs) at `dfbebc36e7a17a0f9511798c1bd77d96f0e74413` | public domain (Unlicense) or MIT No Attribution: MIT-0, [licenses/dr_libs-LICENSE.txt](../../licenses/dr_libs-LICENSE.txt) |
| `dr_mp3.h` | dr_mp3 0.7.5 (unreleased), based on [minimp3](https://github.com/lieff/minimp3) by Lion (lieff), CC0 1.0 | the same commit | the same |
| `stb_vorbis.c` | stb_vorbis 1.25 | [nothings/stb](https://github.com/nothings/stb) at `6b5799bae8a1fe3792691ef4b72ae26434c3e799` | MIT or public domain (Unlicense): MIT, [licenses/stb_vorbis-LICENSE.txt](../../licenses/stb_vorbis-LICENSE.txt) |

SHA-256 of the files as they are here (and upstream at those commits):

```
bd569c910a7c465e481fd50af84e2871e81e2154e30ac510d98f953cc0d5a546  dr_flac.h
bd539c0cafee96a73b6075607aa3caae375ca1eda7eeb8479b87b33b16212570  dr_mp3.h
97a8febc738e6a29fafc8d8bc557c7f17ad3db7ba6544485f59395cc6008b764  stb_vorbis.c
```

To update one: take the file from a newer upstream commit, unchanged; put its commit, version and hash here; run the
host tests (`CardenzaSampleTests` compares every decoder with reference PCM and runs the damaged files); build an
ESP-IDF project at -O2 and -Og (stb_vorbis needed `-fno-expensive-optimizations` at -O2 with GCC 13.2: see
`third_party_vorbis.c`) and measure the stack again (`sample/internal/decoding.h`, docs/SAMPLES.md "Stack").
