# Virtua Racing Deluxe for PSP

An unofficial native PSP port of **Virtua Racing Deluxe**. The game's own 68000 and SH-2 program is translated to C ahead of time and compiled for the PSP; the picture is drawn by the PSP's graphics chip and vector unit.

**No game data is included. You need your own copy of the game.**

## What it adds

- Up to **60FPS** (the 32X game steps 20 times a second; the pictures in between are worked out)
  by the port). `MOTION: ORIGINAL` in the pause menu switches this off.
- Races drawn at the PSP's own resolution over the whole screen with smoothed edges.
- A longer draw distance, with polygons fading in; also, if the PSP can't keep up, the view gets a little shorter
- Options for changing the time of day between dusk, day, sunset and night
- Records are saved
- You can change to have L/R as brake/accelerator
- You can restart or exit to the menu from courses and replays

## Installing

You need a PSP that runs homebrew.

1. Copy the `VirtuaRacing` folder from the release into `PSP/GAME` on the memory stick.
2. Put your ROM in the same folder. The file name does not matter, but it must end in `.32x`.

The ROM is **Virtua Racing Deluxe (USA)**, 3 MB, SHA-1 `18dfdeb50780c2623e60a6587d7ed701a1cf81f1`.

## Controls

| In a race | Layout 1 | Layout 2 |
|---|---|---|
| Accelerate | X | R |
| Brake | Square | L |
| Gear up / down | R / L | Circle / Square |
| Change view | Triangle or Circle | Triangle |
| Steer | D-pad or analog nub | D-pad or analog nub |
| Pause | Start | Start |

D-pad down and up also shift up and down.

| Elsewhere | |
|---|---|
| Menus | X or Start to go on, Circle to go back |
| Paused | up and down to choose, X to confirm, left and right to change a setting |
| Paused, shortcuts | Start or Circle resumes, Square restarts, Triangle goes to the main menu |
| Replay | Start or Circle for the pause menu, Triangle for the view |
| Any time | Select shows speed, load and pictures a second |

The button layout and the time of day can be changed in OPTIONS or in the pause menu.

## Files it writes

All in the game's folder: `vr_records.sav` and `vr_records.bak` (records), `vr_options.txt` (settings), and `vr_error.txt` if
something goes wrong.

## Known issues

- The two-player mode is not available, and I don't plan to ever enable it
- I only have a PSP 2000 so I have tested it only on that

## Building

You need the [pspdev](https://github.com/pspdev/pspdev) toolchain with `PSPDEV` set, Python 3, and your ROM.

```sh
sh generate.sh "Virtua Racing Deluxe (USA).32x"   # translates the program in your ROM to C, into gen/
make                                             # EBOOT.PBP
```

`gen/` comes from the game's program, so it is not in this repository and must not be committed.

`make -f Makefile.pc` builds a version without a window for testing on a PC; `Makefile.pc` explains how to use it.

`psp/ICON0.PNG` and `psp/PIC1.PNG` are the pictures of the PSP's menu. They show SEGA's artwork and are optional: without them
the build simply has none.

## How it works

To change the port, start with [docs/DEVELOPING.md](docs/DEVELOPING.md): how it works, where the game keeps its state, and how to
test without a PSP.

| | |
|---|---|
| `tools/gen68.py`, `tools/gensh2.py` | find the functions of the 68000 and SH-2 programs and write them as C |
| `tools/trace.txt` | addresses at which the game was seen running, which help them find those functions |
| `tools/starts.txt` | addresses of functions, from the disassembly project below |
| `src/run.c` | runs the three processors' code in turn |
| `src/hw.c`, `src/vdp.c`, `src/md.c` | the machine as the program sees it, and the Mega Drive's layers |
| `src/sound.c` | the sound chips |
| `src/geo.c`, `src/vec.S` | the races' 3D, worked out again for every picture, on the vector unit |
| `src/poly.c` | the races' flat shapes and the fading in |
| `src/style.c`, `src/extra.c` | the added settings, the pause menu, the hours of the day, the records |
| `src/psp.c` | the PSP: buttons, picture, sound and pace |

The first time it is needed, the vector unit is tried against plain C. If the two disagree, the port uses the C version: Select shows
`vfpu off`.

## Credits

- Virtua Racing and Virtua Racing Deluxe are by SEGA.
- The [Virtua Racing Deluxe disassembly](https://github.com/matiaszanolli/sega-vr-disasm) helped to understand the game, and its list of
  function addresses is `tools/starts.txt` (MIT licence, `tools/starts-LICENSE.txt`).
- [PicoDrive](https://github.com/notaz/picodrive) was the reference the port was compared with. None of its code is used.
- The [pspdev](https://github.com/pspdev) toolchain and its VFPU documentation.
- The small on-screen numbers use the DejaVu Sans Bold font.

This is a fan project, not affiliated with or endorsed by SEGA. Virtua Racing is a trademark of SEGA.

## AI usage
The port itself was made by Claude, but under heavy guidance from myself. Especially on the QoL improvements and testing, they were all my idea and tested everything.

Just as a fun fact, and a remidner for how bad AI can be to those who say that "it just does everything", this is what it thought it would be a good idea as a pause menu on a 1993 arcade game.

<img width="480" height="272" alt="image" src="https://github.com/user-attachments/assets/376e1bee-22a6-4bb5-94d2-4a8fc48283b8" />
