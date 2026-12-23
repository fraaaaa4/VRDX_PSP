# make: EBOOT.PBP for the PSP (after sh generate.sh). Needs the pspdev toolchain, with PSPDEV set.
PSPDEV ?= $(shell psp-config --pspdev-path)
P := $(PSPDEV)
CC := $(P)/bin/psp-gcc
G := $(wildcard gen/*.c)
ifeq ($(G),)
$(error gen/ is empty: run sh generate.sh with your ROM first)
endif
S := src/hw.c src/run.c src/vdp.c src/md.c src/sound.c src/extra.c src/poly.c src/geo.c src/style.c src/psp.c
O := $(patsubst %.c,build/%.o,$(notdir $(G) $(S))) build/vec.o
CF := -O2 -G0 -w -fno-strict-aliasing -ffunction-sections -falign-functions=16 -Isrc -Igen -I$(P)/psp/sdk/include -D__psp__ -DPSP
# The functions a race runs side by side, so that they do not push each other out of the PSP's 16 KB of code cache.
ORDER := $(shell $(P)/bin/psp-ld --help | grep -q section-ordering-file && echo -Wl,--section-ordering-file=psp/code_order.ld)
EBOOT.PBP: build/vr.elf build/PARAM.SFO $(wildcard psp/*.PNG)
	cp build/vr.elf build/vr_s.elf && $(P)/bin/psp-strip build/vr_s.elf
	$(P)/bin/pack-pbp $@ build/PARAM.SFO $(or $(wildcard psp/ICON0.PNG),NULL) NULL NULL $(or $(wildcard psp/PIC1.PNG),NULL) NULL build/vr_s.elf NULL
build/PARAM.SFO: Makefile
	@mkdir -p build; $(P)/bin/mksfoex -d MEMSIZE=1 -s APP_VER=01.00 'Virtua Racing' $@
build/vr.elf: $(O) psp/code_order.ld
	$(CC) -G0 $(ORDER) -L$(P)/psp/sdk/lib -Wl,-zmax-page-size=128 -Wl,-Map=build/vr.map -o $@ $(O) -lpspgu -lpspaudio -lpsppower -lpspdebug -lpspdisplay -lpspge -lpspctrl -lm
	$(P)/bin/psp-fixup-imports $@
build/%.o: gen/%.c src/*.h
	@mkdir -p build; $(CC) $(CF) -c $< -o $@
build/%.o: src/%.c src/*.h
	@mkdir -p build; $(CC) $(CF) -c $< -o $@
build/vec.o: src/vec.S
	@mkdir -p build; $(CC) -c $< -o $@
clean:
	rm -rf build EBOOT.PBP
.PHONY: clean
