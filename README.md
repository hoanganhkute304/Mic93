# Mic93

Mic93 is a Windows soundboard, two-deck DJ mixer, and virtual piano. Official releases are distributed at [sephoang93.com](https://sephoang93.com/).

## Build on Windows

Install CMake, Visual Studio with Desktop development with C++, and a current Windows SDK. From the repository root:

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release --target MicEffectsStudio
.\build\Release\MicEffectsStudio.exe
```

For a standalone installer, install Inno Setup 6 and compile `installer/Mic93.iss` after building the app. The resulting setup is in `dist`.

- Install VB-CABLE separately from [VB-Audio](https://vb-audio.com/Cable/) if you need a virtual microphone.
- Provide your own EOP or MIDI files for piano playback and practice. To use SoundFont samples, obtain GeneralUser GS from its [upstream project](https://github.com/mrbumpy409/GeneralUser-GS) and place `GeneralUser-GS.sf2` in `src/data`. The app can synthesize piano notes without a SoundFont.
- To connect a local build to a compatible Mic93 account service, configure its Firebase client key with `-DMIC93_FIREBASE_KEY=...` at CMake configure time. Use a build directory outside any shared files and keep service credentials on the server.

## License

Mic93 source code is provided under the [MIT License](LICENSE). Mic93 names and logos are branding assets. Third-party components retain their own terms, including [Dear ImGui](src/imgui/LICENSE.txt), Be Vietnam Pro, miniaudio, stb and TinySoundFont. Their notices are kept alongside their sources or in `src/data`.
