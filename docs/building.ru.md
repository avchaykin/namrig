# Сборка NamRig

[English](building.md) · **Русский**

При первой сборке скачиваются JUCE 9.0.7, NeuralAmpModelerCore 0.6.2 и LAME 3.100.

## macOS

Достаточно инструментов командной строки Xcode.

    brew install cmake ninja
    ./build.sh          # собирает и устанавливает ~/Applications/NamRig.app
    ./build.sh test     # запускает тесты

Файлы сборки хранятся в `~/Library/Caches/NamRig`.

## Windows

Нужны Windows 10 или 11, [Git](https://git-scm.com), [CMake](https://cmake.org) и компонент «Разработка классических приложений на C++» из Visual Studio 2022
(хватит бесплатных Build Tools). В PowerShell:

    .\build.ps1          # собирает NamRig.exe
    .\build.ps1 -Test    # ещё и запускает тесты

Файлы сборки хранятся в `%LOCALAPPDATA%\NamRig\build`.

## На GitHub

`.github/workflows/build.yml` собирает и проверяет обе версии. Тег, например `v1.0.0`, создаёт релиз.

## Исходный код

| | |
|---|---|
| `Engine` | граф, соединения, отмена действий, состояние |
| `Processors`, `NamProcessor`, `PluginHost` | блоки |
| `Looper`, `MidiInputs` | лупер и подключённые MIDI-устройства |
| `Midi` | MIDI-вход и MIDI-фильтр; путь сообщений от устройств к аудиопотоку (audio thread) |
| `Recorder`, `Player` | записи, их список, MP3; воспроизведение |
| `Spectrum`, `Displays` | блок спектра; то, что рисуют он и лупер |
| `AudioHost`, `DeviceOut` | основное устройство и дополнительные выходные устройства с коррекцией расхождения частот |
| `DemoAudio` | имитация устройств для тестов и картинок |
| `Library` | находит и описывает модели |
| `Canvas`, `NodeView`, `Sidebar`, `MainComponent`, `Theme` | интерфейс |

`docs/screenshots.sh` рисует картинки для руководства.
