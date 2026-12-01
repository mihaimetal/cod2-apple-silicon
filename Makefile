CC      = clang
UC      = third_party/unicorn-2.1.4
CFLAGS  = -O2 -g -Wall -Wno-unused-function -Wno-unused-variable -I$(UC)/include -Isrc
# Default: recompiled code only (no emulator). `make UNICORN=1` links the Unicorn emulator as a fallback for
# guest code that is not recompiled (development/debugging: COD2_LIFT=0 / COD2_LIFT_SKIP need it).
ifeq ($(UNICORN),1)
B       = build-uc
UCLIB   = $(UC)/build/libunicorn.a
else
B       = build
CFLAGS += -DNO_UNICORN
UCLIB   =
endif
# Mac game install (folder with "Call of Duty 2 Multiplayer.app"); its i386 code is recompiled at build time
GAME   ?= game
MPBIN   = $(GAME)/Call of Duty 2 Multiplayer.app/Contents/MacOS/Call of Duty 2 Multiplayer
LDFLAGS = $(UCLIB) -framework Cocoa -framework OpenGL -framework AudioToolbox -framework CoreAudio -framework AVFoundation -framework CoreMedia -framework IOKit -framework Carbon
SRCS_C  = $(wildcard src/*.c)
SRCS_M  = $(wildcard src/*.m)
OBJS    = $(SRCS_C:src/%.c=$(B)/%.o) $(SRCS_M:src/%.m=$(B)/%.o) $(B)/dlmalloc.o

LIFTED  = recomp/liblifted.a
cod2: $(OBJS) $(UCLIB) $(LIFTED) FORCE
	$(CC) -o $@ $(OBJS) $(LIFTED) $(LDFLAGS)
$(LIFTED): tools/cod2mp_i386 FORCE   # sub-make re-lifts when GHOOKs change (recomp/exclude.txt), else no-op
	$(MAKE) -s -C recomp gen liblifted.a
tools/cod2mp_i386:
	@test -f "$(MPBIN)" || { echo "Game not found: $(MPBIN)"; echo "Put (or symlink) the Mac game folder at ./game, or run make GAME=/path/to/folder (see README.md)"; exit 1; }
	lipo "$(MPBIN)" -thin i386 -output $@
FORCE:
.PHONY: FORCE

$(B)/recomp.o: recomp/rt.h
$(B)/%.o: src/%.c src/emu.h src/uc_none.h | $(B)
	$(CC) $(CFLAGS) -c $< -o $@
$(B)/%.o: src/%.m src/emu.h src/uc_none.h | $(B)
	$(CC) $(CFLAGS) -fobjc-arc -c $< -o $@
$(B)/dlmalloc.o: third_party/dlmalloc.c | $(B)
	$(CC) -O2 -DONLY_MSPACES=1 -DMSPACES=1 -DUSE_LOCKS=1 -DHAVE_MORECORE=0 -DHAVE_MMAP=0 -DFOOTERS=0 -w -c $< -o $@
$(B):
	mkdir -p $(B)
clean:
	rm -rf build build-uc cod2 recomp/build recomp/gen recomp/liblifted.a recomp/lift

# patched Unicorn 2.1.4 (JIT_CALLBACK_GUARD keeps uc->current_executable in sync; see STATUS.md)
$(UC)/build/libunicorn.a:
	cmake -S $(UC) -B $(UC)/build -DCMAKE_BUILD_TYPE=Release -DUNICORN_ARCH=x86 -DUNICORN_BUILD_TESTS=OFF -DBUILD_SHARED_LIBS=OFF
	cmake --build $(UC)/build -j8
