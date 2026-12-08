# Nodetool Instruments

A collection of 15 open-source JUCE audio instrument plugins (VST3, AU, and Standalone) featured in the *Signal Relay* showcase.

## Instruments

| # | Plugin | Directory | Description |
| --- | --- | --- | --- |
| 1 | **Strata** | `plugins/grainy` | Granular texture & cinematic synthesizer |
| 2 | **DreadX** | `plugins/dreadx` | Dark cinematic & horror synthesizer |
| 3 | **WorldX** | `plugins/worldx` | Physical-modeled world instruments |
| 4 | **Physix** | `plugins/physix` | 5 physical-modeling instruments (Piano, Strings, Brass, Percussion, Plucked) |
| 5 | **ChoirX** | `plugins/choirx` | Formant choir synthesizer |
| 6 | **Rhodex** | `plugins/rhodex` | Electric tine piano |
| 7 | **DXXX** | `plugins/dxxx` | 6-operator FM synthesizer |
| 8 | **DRUMX** | `plugins/drumx` | Synthesized drum machine |
| 9 | **ImpactX** | `plugins/impactx` | Cinematic percussion & impact designer |
| 10 | **JUNO-X 60** | `plugins/junox` | Analog polyphonic synthesizer |
| 11 | **MOOGX D** | `plugins/moogx` | Analog monosynth |
| 12 | **PROPHET-X 5** | `plugins/prophetx` | 5-voice analog polysynth |
| 13 | **BassX** | `plugins/bassx` | Electric & synth bass instrument |
| 14 | **HammondX B-3** | `plugins/hammondx` | Tonewheel organ with rotary speaker |
| 15 | **GuitarX** | `plugins/guitarx` | Physical-modeled electric & acoustic guitar |

## Installation (Pre-built Releases)

Download the zip archive(s) for your platform from the [Releases](https://github.com/nodetool-ai/nodetool-instruments/releases) page:

| Platform | VST3 | AU | Standalone |
| --- | --- | --- | --- |
| macOS | `~/Library/Audio/Plug-Ins/VST3/` | `~/Library/Audio/Plug-Ins/Components/` | Drag the `.app` to Applications |
| Windows | `C:\Program Files\Common Files\VST3\` | — | Run the `.exe` |
| Linux | `~/.vst3/` | — | Run the binary |

macOS release builds are universal (Apple Silicon + Intel), signed with a Developer ID certificate, and notarized by Apple.

## Building from Source

Requires CMake 3.22+ and a C++20 compiler. JUCE is fetched automatically via CMake `FetchContent`.

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel
```

To build a single instrument (for example `JunoX`):

```bash
cmake --build build --config Release --target JunoX_All --parallel
```

On Linux, install the JUCE system dependencies first:

```bash
sudo apt-get install -y \
  libasound2-dev libx11-dev libxext-dev libxinerama-dev \
  libxrandr-dev libxcursor-dev libfreetype6-dev libfontconfig1-dev \
  libgl1-mesa-dev libcurl4-openssl-dev
```

## Releases

Push a version tag (e.g. `v1.0.0`) to trigger `.github/workflows/release.yml`, which builds, signs/notarizes (macOS), packages, and publishes all 15 instruments for macOS, Linux, and Windows.

Required repository/organization secrets for macOS signing & notarization:
- `MACOS_CERTIFICATE`
- `MACOS_CERTIFICATE_PASSWORD`
- `APPLE_API_KEY`
- `APPLE_API_KEY_ID`
- `APPLE_API_ISSUER_ID`

## License

Licensed under the [GNU Affero General Public License v3.0](LICENSE) (AGPL-3.0).
