# Woof Trigger Basic

A drum trigger that barks, by TwinRoots Audio. Put one instance on each drum track, choose the drum part,
and every hit plays a dog bark at the loudness of the hit.

This repository is the **source code** of Woof Trigger, with a plain interface (the standard JUCE parameter
panel). The sound is the same as the full version; only the interface is basic. Feel free to build your own
interface on top of it.

## Controls

| Control | What it does |
|---|---|
| **Drum** (Kick / Toms / Snare / Hi-hat) | The drum part on this track. Each one has its own dog, from a big dog on the kick to a small one on the hi-hat. |
| **Sensitivity** (0–100 %) | How easily a hit triggers a bark. It starts at 16.7 %: only the loudest hits bark. Turn it up until every hit barks. |
| **Mix** (0–100 %) | 0 % = drums only, 50 % = drums and barks at full level, 100 % = barks only. |
| **Kick / Toms / Snare / Hi-hat Pitch** (−12 to +12 st) | Pitch of each dog's bark, in semitones. Lower = a bigger dog. |
| **Bypass** | Hear the original drums. Same latency, so the comparison is fair. |

Fixed design choices: transient detection (it catches fast hi-hat rolls), every bark matched to the loudness of
its hit, 50 ms lookahead (reported to the DAW, so tracks stay aligned), mono and stereo tracks.

## Get it running in your DAW (with Claude Code)

1. Download this repository: green **Code** button → **Download ZIP**, then unzip it (or `git clone` it).
2. Open [Claude Code](https://claude.com/claude-code) in the unzipped folder.
3. Ask: *"Build and install this plugin for my DAW."*

Claude Code follows [BUILD_WITH_CLAUDE_CODE.md](BUILD_WITH_CLAUDE_CODE.md): it checks the tools on your computer,
builds the plugin (VST3 on Windows, macOS and Linux; also AU on macOS), installs it and tells you how to make your
DAW find it.

## Build it yourself

You need CMake 3.22+, Git and a C++17 compiler (Visual Studio 2022 on Windows, Xcode on macOS).

```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
```

The first configure downloads JUCE 8.0.15 (a few minutes). The plugin is in `build/WoofTriggerBasic_artefacts/Release/`.

## Licence

Free for personal, non-commercial use. Using it in music or audio that is sold or earns money (sales, streaming
royalties, monetized videos, ads…) needs written permission from TwinRoots Audio, which may involve a fee or a share
of the income: twinrootsaudio@gmail.com. Reviews, tutorials and demos are welcome, monetized or not.
You may not sell this plugin, a modified version of it, or its bark sounds.
The barks are original recordings (see [SOUND_LICENSES.md](SOUND_LICENSES.md)). See [LICENSE](LICENSE).

This project uses the [JUCE framework](https://juce.com), which is downloaded at build time and has its own licence terms.
