# Ondas EQ

A smart equaliser plug-in for Linux, in VST3 and CLAP.

![The EQ screen](docs/screenshots/eq.png)

## What it does

- **EQ**: 24 bands (bell, flat top, cuts from 6 to 96 dB/oct, shelves, tilt), each on Stereo, Mid or Side, static or
  dynamic. Zero latency or linear phase. An analyser that marks the resonances; hold a band to hear it alone.
- **Smart**: learns your track and corrects it toward a profile, your reference tracks or analysis files, with a
  built-in trained model. Static or following the music, weighted by zone, convertible to EQ bands.
- **Group**: one Ondas per track; each track makes room for the ones in front of it, so they mask each other less.
  Listen to what each track gives up.
- Undo and redo, A/B comparison, EQ presets, mono to 7.1.

![The Smart screen](docs/screenshots/smart.png)

![The Group screen](docs/screenshots/group.png)

## Install

Download the latest version from the [Releases](../../releases) page. Linux x86-64, Ubuntu 22.04 and later.

- **Ubuntu, Debian and derivatives**: install `ondas-eq_0.1.0_amd64.deb`. The plug-in goes to `/usr/lib/vst3` and
  `/usr/lib/clap`.
- **Other distributions**: unzip `OndasEQ-0.1.0-linux-x86_64.zip`, then copy `Ondas EQ.vst3` to `~/.vst3` and
  `Ondas EQ.clap` to `~/.clap`.

Then rescan the plug-ins in your host.

## Manual

[OndasEQ-Manual.pdf](docs/manual/OndasEQ-Manual.pdf) explains every control of the three screens.

## Build

Requirements: CMake 3.25, a C++20 compiler, [JUCE 8.0.15](https://github.com/juce-framework/JUCE) and
[clap-juce-extensions](https://github.com/free-audio/clap-juce-extensions), and the development packages of
FreeType, fontconfig, ALSA and X11.

```bash
git clone --recurse-submodules https://github.com/Donmanouche/Ondas-EQ.git
cd Ondas-EQ
cmake -B build -DONDAS_JUCE_DIR=/path/to/JUCE -DONDAS_CLAP_JUCE_DIR=/path/to/clap-juce-extensions
cmake --build build --target OndasEQ_VST3 OndasEQ_CLAP
```

## License

AGPL-3.0-or-later. The filters derive from [ZLEqualizer](https://github.com/ZL-Audio/ZLEqualizer) (AGPL-3.0).
