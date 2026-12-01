# Call of Duty 2 Multiplayer — native Apple Silicon port

Play **Call of Duty 2 multiplayer** natively on Apple Silicon Macs (arm64), on current macOS, no Rosetta,
no virtual machine and no Windows.

The 2006 Mac version of the game (Aspyr, patch 1.3) is a 32-bit PowerPC/Intel program. macOS has not
been able to run 32-bit programs since 2019, so it no longer starts. This project takes the game's
original Intel (i386) code and **recompiles it ahead of time into native arm64 code** when you build.
It then provides everything the old program expected from the operating system using modern
macOS APIs: OpenGL, CoreAudio, Cocoa windows and input, BSD sockets, and so on.

**No game files are included.** You need your own copy of the game (see [What you need](#what-you-need)).

## Status

- Multiplayer client: works. You can browse servers, join and play, with graphics, mouse/keyboard,
  sound and music. It runs at 120+ fps on an M-series MacBook.
- Single player, hosting a server and voice chat: **not supported** (out of scope).
- PunkBuster: **not supported**. You can only join servers with PunkBuster disabled (`sv_punkbuster 0`).
- Tested on macOS 27 (Apple Silicon). Older macOS versions that run on Apple Silicon should work but are untested.

## What you need

1. **An Apple Silicon Mac** with the Xcode Command Line Tools (`xcode-select --install`)
   and [Homebrew](https://brew.sh).
2. **The Mac version of Call of Duty 2, updated to 1.3** (Aspyr). Specifically, the folder that contains:
   ```
   Call of Duty 2 Multiplayer.app      <- its i386 program is what gets recompiled
   Call of Duty 2 Data/
       main/iw_00.iwd … iw_15.iwd, localized_english_iw00.iwd …
   ```
   Check that it's the universal ppc+i386 build:
   `lipo -info "Call of Duty 2 Multiplayer.app/Contents/MacOS/Call of Duty 2 Multiplayer"` must list `i386`.
3. **A valid CD key** for online play.

### Can I use the Windows version?

**Not by itself.** This port recompiles the *Mac* program's machine code, and the Windows `.exe` is a
different program (different code, Direct3D, Win32). So the `Call of Duty 2 Multiplayer.app` from the
Mac version is required.

The *data files* (`main/*.iwd`) are a different matter. They use the same engine format on both
platforms, and Mac 1.3 clients play on the same servers as Windows 1.3 clients. Using the `.iwd`
files from a Windows 1.3 install (copied into `Call of Duty 2 Data/main/`) together with the Mac
`.app` will probably work. **This has not been tested.**

## Setup

```sh
brew install capstone          # disassembler used by the recompiler at build time
git clone <this repo> cod2-arm64 && cd cod2-arm64

# put your game folder at ./game (move/copy it there, or symlink it)
mv "/path/to/Call of Duty 2" game        # or: ln -s "/path/to/Call of Duty 2" game

make                           # first build: ~5–10 min (recompiles ~6,800 game functions)
```

The build pulls the i386 code out of `game/Call of Duty 2 Multiplayer.app` (into `tools/cod2mp_i386`),
recompiles it to C under `recomp/gen/`, and compiles everything into `./cod2`. None of these generated
files are committed. They come from your copy of the game.

If your game is somewhere else, use `make GAME=/path/to/folder`, then run with `--root` (see below).

### CD key

The game reads its key from macOS preferences (domain `com.aspyr.callofduty2`, key `codkey`).
Set or change it with (20 characters, no dashes):

```sh
defaults write com.aspyr.callofduty2 codkey XXXXXXXXXXXXXXXXXXXX
```

Check it with `defaults read com.aspyr.callofduty2 codkey`, and remove it with
`defaults delete com.aspyr.callofduty2 codkey`. `play.sh` warns if no key is set.
If you already played the original Mac game on this account, the key it stored is reused.

## Playing

```sh
./play.sh                          # main menu
./play.sh 1.2.3.4:28960            # connect straight to a server
./play.sh +set name MyName         # any game console arguments pass through
```

`play.sh` rebuilds if needed and writes the console log to `last_run.log`. You can also run
`./cod2 [--root /path/to/game] [+game args…]` directly.

In game:

| Key | |
|---|---|
| Cmd-Return / Cmd-F | toggle fullscreen |
| `~` | console |
| Cmd-P | 20 s performance capture (written to `prof/`) |

Options > Graphics > *Sync Every Frame* turns vsync on or off. With vsync on, leave `com_maxfps`
well above your display's refresh rate (e.g. 250), or set it to 0.

### Environment variables

| Variable | Effect |
|---|---|
| `COD2_ROOT=dir` | game folder (default: `game/` next to the executable) |
| `COD2_FULLSCREEN=0/1` | override the game's fullscreen setting at startup |
| `COD2_WINDOW=WxH` | window size |
| `COD2_VSYNC=n` | force swap interval (overrides the in-game setting) |
| `COD2_LETTERBOX=1` | keep black bars in fullscreen instead of stretching small aspect differences |
| `COD2_FPSLOG=1` | print fps every 2 s |
| `COD2_AUDIO_LOG=1` | log audio calls |
| `COD2_LIST_UNIMPL=1` / `COD2_STRICT=1` | list / abort on OS functions the port does not implement |

## Troubleshooting

- **"game not found"**: `game/` (or `--root`) must contain both `Call of Duty 2 Multiplayer.app` and `Call of Duty 2 Data`.
- **Kicked by PunkBuster / can't join**: the server requires PunkBuster. Pick one with PunkBuster off.
- **No sound effects**: keep `snd_khz` at 44 (22 kHz is known to break effects).
- **The game exits with "guest code needs Unicorn"**: you hit game code the recompiler doesn't cover.
  Please open an issue with the lines around `FATAL` / `Unicorn fallback` from `last_run.log`.

## How it works

```
Call of Duty 2 Multiplayer.app (i386 Mach-O)
        │  build time
        ▼
recomp/lift.c   x86 → C, one C function per game function (capstone decoder, lazy flags,
                jump tables resolved, x87/SSE, setjmp/longjmp) → recomp/gen/*.c → liblifted.a
        │
        ▼
./cod2 (arm64)  loads the original binary into a 4 GB guest address space (data, relocations),
                runs the recompiled code natively, and services the game's ~650 OS imports:
  src/emu.c        loader, guest heap, import dispatch, host→game calls
  src/recomp.c     runtime glue for recompiled code (indirect calls, imports, setjmp/longjmp)
  src/platform.m   window, fullscreen, input, cursor (replaces the game's Carbon/AGL layer)
  src/gl_bridges.c OpenGL 2.1 (legacy context)
  src/audio.c      CoreAudio / AudioUnit / AUGraph;  src/qt.m  QuickTime music → AVAudioPlayer
  src/net*.c       BSD sockets, select, DNS;  src/libc_*.c, src/cxx.c  libc, pthreads, libstdc++
  src/cf.c, src/files.c  CoreFoundation, preferences, file system
```

Some of the game's own Mac-specific functions (display setup, event loop, console) are replaced
whole by host code (`GHOOK` in the sources). Those functions are left out of the recompilation.

`make UNICORN=1` builds a development variant that links the [Unicorn](https://www.unicorn-engine.org/)
CPU emulator (vendored in `third_party/`, with a JIT fix) as a fallback for code that isn't recompiled.
The early stages of the port ran entirely under it. That variant is needed for `COD2_LIFT=0` (pure emulation)
and `COD2_LIFT_SKIP=…` (debugging the recompiler).

Developer notes, findings and the work log are in [docs/STATUS.md](docs/STATUS.md).

## Repository layout

```
src/            host runtime (C / Objective-C)
recomp/         the x86 → C recompiler (lift.c) and the runtime header for generated code (rt.h)
tools/          dis (symbolic disassembler), xref.py, inkling/ (prompts used to draft bridge code with a local LLM)
third_party/    dlmalloc, Unicorn 2.1.4 (patched; only used by `make UNICORN=1`)
docs/STATUS.md  development notes
play.sh         launcher
game/           your Mac game folder (not in git), e.g.:
                  game/Call of Duty 2 Multiplayer.app
                  game/Call of Duty 2 Data/main/*.iwd
```

## License

GPL-3.0 (see [LICENSE](LICENSE)). Code under `third_party/` keeps its own license: dlmalloc is public domain,
and Unicorn is GPL-2.0. The default build does not use Unicorn. Builds made with `make UNICORN=1` combine
GPL-2.0-only and GPL-3.0 code, so use them locally and don't redistribute them.

## Legal

This project contains no code or data from Call of Duty 2. You must own the game. Call of Duty is a
trademark of Activision. The Mac version was published by Aspyr. This project is not affiliated with either.
