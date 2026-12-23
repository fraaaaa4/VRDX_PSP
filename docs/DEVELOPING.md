# Working on the port

What you need to know before changing something: how the translated game and the hand-written parts fit together, where the
game keeps its state, how a picture is made, and how to test without a PSP.

## The idea

The game's program is translated once, function by function, from machine code to C (`generate.sh` writes it to `gen/`).
The hand-written code in `src/` gives that C a machine to run on, replaces the few functions that are worth replacing, and
draws the picture with the PSP's own means. The game's rules, physics, cars and menus are always the original's.

| Where | What |
|---|---|
| `gen/` | the game, translated. Never edit it: change the translator or take the function over (below) |
| `src/vr.h`, `m68k_rt.h`, `sh2_rt.h` | types, memory access, and the macros the translated code is written with |
| `src/run.c` | which processor runs when, and when time passes |
| `src/hw.c`, `vdp.c`, `md.c`, `sound.c` | the machine around the processors |
| `src/geo.c`, `poly.c`, `vec.S` | the races' 3D |
| `src/style.c`, `extra.c` | what the port adds to the game |
| `src/psp.c` | everything that needs the PSP |
| `src/host.c` | the same place on a PC, for tests |

`psp.c` and `host.c` both provide `on_pads`, `on_vblank`, `on_flip` and `fatal`. Nothing else in `src/` knows which of the two it
is linked with.

## Running the game

There are three processors: the 68000 and two SH-2s. Each SH-2 has a stack of its own, and `go()` in `run.c` changes from one to
the other (coroutines, all in one PSP thread).

They do not run at the same time, and nothing counts cycles. A processor runs until it waits for something. The translator
recognises such waiting loops and puts `POLL` into them, which hands over to the next processor. When all of them wait, and only
then, `idle68()` lets half a field pass. A vertical blank calls `on_pads()`, the game's interrupt, `extra_blank()` and
`on_vblank()`.

So the game never slows down by itself. If the PSP is late, `on_vblank` leaves pictures out before it lets the game fall
behind.

### Memory

All memories hold the console's 16-bit words in the host's byte order, so a word is one load. Use the helpers in `vr.h`: `m8`,
`m16`, `m32` read, `p8`, `p16`, `p32` write, `m32a` and `p32a` are for addresses that divide by 4. The two frame buffers are the
exception: they keep the console's byte order, because the PSP's graphics chip reads them as they are.

## The translator

`tools/gen68.py` and `tools/gensh2.py` follow the program from its entry points, from the addresses in `tools/trace.txt` (seen
running in an emulator) and from `tools/starts.txt`. `m68k.py` and `sh2.py` know the instructions.

- `f_01234` is the 68000 function at ROM offset 0x1234. `sh_01234` is the SH-2 function at 0x06001234.
- Most jumps are to addresses the translator can work out. For the others it relies on `tools/trace.txt`, where a line
  `J1 <address of the jump> <target> 1` (SH-2; `J0` for the 68000) says where a jump has been seen to go.
- A jump to an address that has no function ends in `unported()`: the PSP shows the address and writes it to `vr_error.txt`. To
  cure it, add such a line and run `generate.sh` again. If the 68000's main loop made the jump, use `ff0000` as the address
  of the jump. A 68000 function can also go into `tools/starts.txt`, by its ROM offset alone.

### Taking a function over

1. Add its address to `OWN` in `gen68.py` or `gensh2.py` and run `generate.sh`. The translated version is now called
   `gen_01234`, and the build fails until step 2 is done.
2. Write `f_01234` or `sh_01234` in `src/`. It may call `gen_01234` before, after, or not at all.
3. Leave the processor as the original would: results in the registers, and the return address taken. An SH-2 function ends with
   `s->pc = s->pr`, a 68000 one with `RET68()`. The existing ones in `poly.c` and `style.c` are examples.

`PATCH` in `gensh2.py` adds lines of C before single instructions.

## Where the game keeps its state

68000 work RAM, as offsets for `ram68`:

| Offset | |
|---|---|
| 0x0002 (long) | the scene: the routine the main loop calls |
| 0xc87e (word) | the step within the scene |
| 0xc8c5 | the pause's step (8: paused, while 0xc87e is 0x10) |
| 0xc8a0 (word) | the course |
| 0xc8c9 | the car: 0 formula, 1 stock, 2 prototype |
| 0xc80e | bit 3: the next race is a replay |
| 0xa019 | the mode menu's cursor |
| 0xef08, 0xbd0 bytes | the best 24 of each course and car |
| 0xfdaa, 0xd8 bytes | lap records |
| 0xfda8, 0xfda9 | mirrored courses, the level |

Scenes (the long at 0x0002):

| Value | Scene |
|---|---|
| 0x885586 | the title and its demo |
| 0x8926d2, 0x892a40 | the mode menu: set up, then running |
| 0x88e90c, 0x88d864 | car select, course select |
| 0x884a3e, 0x885100, 0x884d98 | a race is set up |
| 0x884cbc, 0x885024, 0x885308 | the race |
| 0x885618 | the replay |
| 0x88fb98, 0x8909ae, 0x891122 | the end of a race and its results |
| 0x892056 | the records |
| 0x893312 | OPTIONS |

A race steps the game every three fields, 20 times a second.

In SH-2 memory (`sdram`), 0x600ca00 is the world's matrix (the camera), 0x600ca30 the player's car, and 0xc000 the list of the
course's stretches the game wants drawn, 0xc10e how many.

## How a race's picture is made

1. **Gathering** (`geo_take`). The game's SH-2 code asks for one model after the other. Only its address and its matrix are
   noted. `further` adds the stretches of the course the game itself leaves out.
2. **Pairing** (`join`). When the game shows the frame, every matrix is paired with the one the same thing had a step earlier.
3. **Working out** (`geo_build`), once for each picture of the PSP, at a moment between the two steps. Models are read once into
   a form that is quick to use (`Kit`). `vec_corners` brings corners to the screen and says which are out of view. `vec_shapes`
   finds each shape's box, side, distance and shade, and whether there is anything of it to see. `vec_edges4` and `vec_edges3`
   write the outline, with its colour, straight into the list of corners the graphics chip reads.
4. **Order.** There is no depth buffer, because video memory is full. Shapes are sorted by distance (`order`), as the original
   does, and drawn far to near.
5. **Drawing** (`shapes` in `psp.c`): sky, solid shapes, flat shapes (`poly_build`), then the 32X frame buffer's text on top.
   The solid shapes are a list of the chip's own commands (`fans`), two words a shape.

The original fills every dot that the edge of a shape touches. That is why the outlines are half a dot larger on all
sides. Without it, thin lines vanish and gaps open between shapes.

Races are drawn at 960 x 512 and brought down to 480 x 272. If that takes the chip too long (`heavy`), it stops by itself.
`geo_far` is how far the view reaches. `on_vblank` looks at the last three fields, one step of the game, every field: it shortens
the view when they took 90 % of their time or a field came late, and lets it out again after half a second below 80 %.

The text comes from the frame buffer, which the game soon draws in again. `words_copy` takes it out first, so neither waits for
the other. `fb_mark` says which 32-byte pieces of each line may hold something; only those are copied and drawn.

All other screens are made of the Mega Drive's layers (`md.c`) and the 32X's frame buffer, both as 8-bit textures.

### Things to keep in mind

- **Video memory** is used to the last byte: four 480 x 272 screens and the large picture. Anything new has to go somewhere else.
- **The cache.** What the graphics chip reads must be written back first. `shapes` does it once, after everything is ready.
- **`LINE_NEW`** (`vr.h`) tells the PSP that 64 bytes are about to be written whole, so that it does not read them from memory
  first. What was in them is lost: only use it on whole lines that are yours, and write every byte you want to keep after it. The
  PC build fills such lines with rubbish, so that a mistake shows.
- **The code cache** holds 16 KB, less than a race's functions need. `psp/code_order.ld` puts those that run together side by
  side. It was found from a trace of a race. Without it, or with a linker that does not know the option, the game is a little
  slower and nothing else.
- **The chip's corner pointer** goes on by itself from the last corner drawn. The loops use that and send only a count.
- **Pictures are shown by an interrupt** (`blank_int`), a fixed two fields after their moment. The game's thread never waits for
  the screen.

## The sound

The chips are played sample by sample. After a change to them, compare `PCM=file` of two builds byte by byte. The FM
voices run from one change of an envelope to the next (`eg_rest`), the tone generators from one edge of the wave to the next.

## The vector unit

`vec.S` holds the inner loops. Everything in it exists again in C (`c_corners`, `c_shapes`, `c_edges`...). `vec_try` compares the two before
the first use, and if they disagree the C version is used from then on.

It cannot run on a PC, so `tools/vec2c.py` turns the assembled code back into C (`src/vec_c.c`), and the PC build runs that. If
you change `vec.S`:

- use instructions `vec2c.py` knows, or teach it the new one from the
  [vfpu documentation](https://pspdev.github.io/vfpu-docs);
- addresses for `lv.q` and `sv.q` must divide by 16;
- put no vector instruction into a branch's delay slot;
- change the C twin too, and run the PC build with `VEC=0` and `VEC=1`: the pictures must be the same.

## Testing on a PC

```sh
make -f Makefile.pc
GEP=2 ./vrhost rom.32x 2400 -k 550:556:3 -k 750:756:3 -k 950:956:3 -k 1150:1156:3 -k 1450:1456:3 -k 1700:2400:0 -s 2300
```

This starts a race and saves the picture of field 2300 as `g02300.ppm`. `-k from:to:button` holds a button; `Makefile.pc` lists the
buttons. Text and menu screens are saved as `p*.ppm`.

Settings in the environment:

| | |
|---|---|
| `GEP=2` | races as on the PSP. 1: the original's geometry, drawn by the port. Without it: everything as the 32X would |
| `VEC=0` or `1` | the loops in C, or those of `vec.S` |
| `FAR=1c00000` | how far the view reaches, in hex. 400000 is one square of the course |
| `HOUR=0` to `3` | dawn, day, sunset, night |
| `SMOOTH=1` | pictures between two steps of the game |
| `NOFADE=1` | no fading in |
| `SCN=1` | prints every change of scene |
| `RND=n` | random buttons, a different session for each n |
| `LV=1` | with `RND`: also leaves races from the pause at random |
| `REPLAY=field` | starts a replay at that field |
| `SAVE=dir/` | keeps the records there |
| `PCM=file` | the sound as 16-bit stereo |
| `MD=1` | writes work RAM and SH-2 memory to `x_ram.bin` at the end |
| `MARKCHK=1` | checks that everything in the frame buffers lies in pieces marked in `fb_mark` |
| `MDCHK=n`, `GECHK=n` | every n fields, compares the fast layer or the chip's picture with the plain renderer |

Before a release: a few dozen `RND` sessions of 20000 fields that end with "ran 20000 frames", and pictures of all five courses.

## Small jobs

- **A line in the pause menu:** `ROW_` in `style.h`, its name and value in `panel_make`, what it does in `pause_pad`, and, if it is
  to be kept, `options` in `psp.c`.
- **Another time of day:** `time_name`, and the tables in `hour_solid` and `hour_sky`.
- **Other buttons:** `on_pads` in `psp.c`.
- **The two-player mode** is still in the game. `extra_blank` only skips its entry in the mode menu.

## Style

`.clang-format` holds the layout of the C code (`clang-format -i`). Not for `font.h` and `vec_c.c`, which are generated. Comments say
why, or what the game expects, rather than what the line does.
