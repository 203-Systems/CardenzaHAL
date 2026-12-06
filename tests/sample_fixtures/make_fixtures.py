#!/usr/bin/env python3
"""The sample library's test files (tests/sample_test.cpp), made from a signal this script computes.

    python3 tests/sample_fixtures/make_fixtures.py [--ffmpeg PATH]

Every file here is made by this script: the sources (source16.wav, source24.wav) from sines it computes, the others
by FFmpeg from them, and the references (*.s16) by FFmpeg decoding what it encoded (the decoders FFmpeg uses for
ADPCM, A-law and mu-law are the reference the library is compared with, sample for sample). No recording, nothing of
anyone else's: the files are as free as this script (the HAL's licence). Made with FFmpeg 7.0 (libmp3lame, libvorbis,
libopus, its own FLAC, MP2 and ADPCM encoders); another FFmpeg makes other compressed bytes, which the tests take as well (they compare with the sources
within a tolerance, and with the references FFmpeg makes beside them).
"""

import argparse
import math
import os
import struct
import subprocess
import sys
import wave

HERE = os.path.dirname(os.path.abspath(__file__))
RATE = 22050
FRAMES = 2205          # 0.1 s: the codec files
SHORT = 256            # the container files


def signal(frame, channel, scale):
    t = frame / RATE
    if channel == 0:
        v = 0.45 * math.sin(2 * math.pi * 440 * t) + 0.2 * math.sin(2 * math.pi * 1234 * t)
    else:
        v = 0.4 * math.sin(2 * math.pi * 330 * t + 0.5) - 0.25 * math.sin(2 * math.pi * 2750 * t)
    v *= min(1.0, frame / 64.0)  # a short fade in: no click for the lossy coders
    return max(-scale, min(scale - 1, int(round(v * scale))))


def write_source(path, width):
    scale = 1 << (8 * width - 1)
    frames = bytearray()
    for f in range(FRAMES):
        for c in range(2):
            frames += signal(f, c, scale).to_bytes(width, "little", signed=True)
    with wave.open(path, "wb") as out:
        out.setnchannels(2)
        out.setsampwidth(width)
        out.setframerate(RATE)
        out.writeframes(bytes(frames))


def run(ffmpeg, *arguments):
    command = [ffmpeg, "-hide_banner", "-loglevel", "error", "-y", *arguments]
    subprocess.run(command, check=True)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--ffmpeg", default="ffmpeg")
    options = parser.parse_args()
    ff = options.ffmpeg
    os.chdir(HERE)
    write_source("source16.wav", 2)
    write_source("source24.wav", 3)
    trim = "atrim=end_sample=%d" % SHORT
    short = ["-i", "source16.wav", "-af", trim, "-fflags", "+bitexact", "-flags:a", "+bitexact"]
    short24 = ["-i", "source24.wav", "-af", trim, "-fflags", "+bitexact", "-flags:a", "+bitexact"]
    exact = ["-fflags", "+bitexact", "-flags:a", "+bitexact", "-map_metadata", "-1"]

    # Containers (256 frames).
    run(ff, *short24, "-c:a", "pcm_s24le", "-map_metadata", "-1", "ext24.wav")        # WAVE_FORMAT_EXTENSIBLE
    run(ff, "-i", "source16.wav", "-af", "pan=5.1|c0=c0|c1=c1|c2=c0|c3=c1|c4=c0|c5=c1," + trim, "-fflags", "+bitexact",
        "-flags:a", "+bitexact", "-c:a", "pcm_s16le", "-map_metadata", "-1", "six.wav")
    run(ff, *short, "-c:a", "pcm_u8", "-map_metadata", "-1", "u8.wav")
    run(ff, *short, "-c:a", "pcm_f32le", "-map_metadata", "-1", "f32.wav")
    run(ff, *short, "-c:a", "pcm_f64le", "-map_metadata", "-1", "f64.wav")
    run(ff, *short, "-c:a", "pcm_s16le", "-rf64", "always", "-map_metadata", "-1", "rf64.wav")
    run(ff, *short24, "-c:a", "pcm_s24le", "-map_metadata", "-1", "-f", "w64", "pcm24.w64")
    run(ff, *short, "-c:a", "pcm_s16be", "-map_metadata", "-1", "aiff16.aiff")
    run(ff, *short24, "-c:a", "pcm_s24be", "-map_metadata", "-1", "aiff24.aiff")
    run(ff, *short, "-c:a", "pcm_s8", "-map_metadata", "-1", "-f", "aiff", "aiff8.aiff")
    run(ff, *short, "-c:a", "pcm_s16le", "-map_metadata", "-1", "-f", "aiff", "sowt.aifc")
    run(ff, *short, "-c:a", "pcm_f32be", "-map_metadata", "-1", "-f", "aiff", "fl32.aifc")
    run(ff, *short, "-c:a", "pcm_f64be", "-map_metadata", "-1", "-f", "aiff", "fl64.aifc")

    # Codecs (2205 frames), with FFmpeg's decoding as the reference where it must match exactly.
    source = ["-i", "source16.wav", *exact]
    for name, codec, form in [("ima.wav", "adpcm_ima_wav", "wav"), ("ms.wav", "adpcm_ms", "wav"),
                              ("ima4.aifc", "adpcm_ima_qt", "aiff"), ("alaw.wav", "pcm_alaw", "wav"),
                              ("ulaw.wav", "pcm_mulaw", "wav"), ("ulaw.aifc", "pcm_mulaw", "aiff")]:
        run(ff, *source, "-c:a", codec, "-f", form, name)
        reference = os.path.splitext(name)[0] + ("" if name != "ulaw.aifc" else "-aifc") + ".s16"
        run(ff, "-i", name, "-f", "s16le", "-c:a", "pcm_s16le", reference)
    os.remove("ulaw-aifc.s16")  # the same G.711 bytes as ulaw.wav's

    loop = ["-metadata", "LOOPSTART=100", "-metadata", "LOOPLENGTH=1000",
            "-metadata", "COMMENT=" + "a comment longer than the 64 bytes the loop reader copies, " * 4]
    run(ff, "-i", "source16.wav", "-fflags", "+bitexact", "-flags:a", "+bitexact", *loop, "-c:a", "flac", "flac16.flac")
    run(ff, "-i", "source24.wav", *exact, "-c:a", "flac", "flac24.flac")
    with open("flac-nolength.flac", "wb") as out:  # a pipe: STREAMINFO says no length
        out.write(subprocess.run([ff, "-hide_banner", "-loglevel", "error", "-i", "source16.wav", *exact, "-c:a", "flac",
                                  "-f", "flac", "pipe:1"], check=True, stdout=subprocess.PIPE).stdout)
    run(ff, "-i", "source16.wav", "-fflags", "+bitexact", "-flags:a", "+bitexact", "-metadata", "LOOPSTART=300",
        "-metadata", "LOOPEND=900", "-c:a", "flac", "-f", "ogg", "oggflac.oga")
    run(ff, "-i", "source16.wav", *exact, "-c:a", "libmp3lame", "-b:a", "64k", "mp3-lame.mp3")
    run(ff, "-i", "source16.wav", "-fflags", "+bitexact", "-ac", "1", "-c:a", "libmp3lame", "-b:a", "32k",
        "-write_xing", "0", "-metadata", "title=Test", "-id3v2_version", "3", "mp3-noxing.mp3")
    run(ff, "-i", "source16.wav", "-fflags", "+bitexact", "-flags:a", "+bitexact", "-map_metadata", "-1",
        "-metadata", "LOOPSTART=200", "-metadata", "LOOPEND=1500",
        "-metadata", "DESCRIPTION=" + "a comment longer than the 64 bytes the loop reader copies, " * 4,
        "-c:a", "libvorbis", "-q:a", "4", "vorbis.ogg")
    run(ff, "-i", "source16.wav", *exact, "-c:a", "mp2", "-b:a", "128k", "layer2.mp2")
    run(ff, "-i", "source16.wav", *exact, "-c:a", "libopus", "-b:a", "24k", "opus.opus")
    print("fixtures made in", HERE)


if __name__ == "__main__":
    sys.exit(main())
