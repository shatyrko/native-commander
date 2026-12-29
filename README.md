# Native Commander

A file manager for macOS and Linux with a native window on each system.

This is an **early prototype**. It answers one question: can one shared core and two native windows
show a folder with 100,000 files without any delay? It lists, sorts and filters one folder. It does not
open, copy, move or delete anything yet.

## How the parts connect

```
   Linux: Qt 6 Widgets (C++)            macOS: AppKit (Swift)
   linux/                               macos/
              \                          /
               \                        /
             C interface: ffi/include/native_commander.h
                          |
             core/   the core (Rust): read, sort, filter
                          |
             bench/  nc-bench: test folder and measurements
```

The windows hold no list of files. They ask the core for each row they draw.
[docs/architecture.md](docs/architecture.md) explains the rules of the interface.

## macOS

Needs macOS 14 or newer on Apple silicon or Intel, the Xcode command line tools with Swift 6, and Rust
1.85 or newer. The scripts say what is missing and never install anything.

```
macos/test.sh                 # build, make 100,000 test files, measure, print the results, clean up
macos/run.sh [folder]         # build and open the window
macos/build.sh --universal    # one app for Apple silicon and Intel, in macos/build/
```

The first two build only for the processor of your Mac, which is faster. The universal app needs Rust for
both processors; `build.sh` names the command that adds the missing one.

`macos/test.sh` prints one block to copy and also saves it in `results/`. A window opens for about ten
seconds; leave it alone in that time. The app is signed for your own Mac only, so macOS asks again for
access to folders like Documents after every build.

## Linux

Needs Qt 6.8, CMake, Ninja, a C++20 compiler and Rust 1.85 or newer. Debian 13 has all of them.

```
linux/test.sh                                      # build, test, measure, print the results, clean up
linux/build/native-commander [folder]              # open the window after that
QT_QPA_PLATFORM=offscreen linux/test.sh            # without opening a window
```

For systems with an older Qt there is an AppImage that brings its own. It is built in a container:

```
docker run --rm -v "$PWD:/src" ubuntu:22.04 /src/linux/packaging/build-appimage.sh
```

## Measuring

`cargo run --release -p nc-bench -- --help` lists the options of the core benchmark. Both apps have
`--bench FOLDER`, `--json` and `--screenshot FILE`. A measurement without a real screen
(`offscreen`, a build server) shows the cost of the work, not how smooth it looks.

## Licence

No licence chosen yet, all rights reserved.
