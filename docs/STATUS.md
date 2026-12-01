# CoD2 → Apple Silicon port: status (2026-11-30)

## Goal
Run **Call of Duty 2 Multiplayer client** (Aspyr Mac 1.3, i386 slice) natively on arm64.
User only wants MP *client* (joining servers): no single-player, no dedicated server.

## Approach
Native arm64 host process embedding Unicorn 2.1.4 to run the i386 guest code; all ~651 MP
imports (Carbon, OpenGL, libSystem, libstdc++, QuickTime, AudioToolbox/Unit, IOKit, AGL,
sockets, dlopen) reimplemented on the host (HLE). Build: `make` → `./cod2` (MP is the default; `--sp` for SP).
Game data: game/ (symlink to the Mac install) (override --root or COD2_ROOT).

## Layout
- src/emu.h / emu.c: loader, memory map, thunks (int 0x80 dispatch), guest_call, HOOK/HOOKN/DATAN macros, handles, dlmalloc guest heap.
- src/main.c: args, guest argv/envp. src/gfmt.c: guest printf/scanf (gvformat/gvscan).
- src/gl_bridges.c: 113 GL bridges (drafted by local Inkling, verified by tools/inkling/check_gl.py).
- src/libc_simple.c: 49 simple libc bridges (Inkling draft, reviewed by hand, all correct).
- tools/dis: capstone disassembler with symbols (`tools/dis tools/cod2mp_i386 <addr|sym> [n]`).
- tools/inkling/: Inkling prompts/specs/outputs; mp_imports.txt / sp_imports.txt (full import lists).
- Env: COD2_LIST_UNIMPL=1 lists unimplemented imports; COD2_STRICT=1 makes them fatal; --trace.

## Known facts
- __OINK segment = third-party loader stub, not game code; game code is plaintext. Loader skips mod_init fns >= 0x02d64000.
- All game initializers run incl. PunkBuster pbcl/pbsv; reaches _main.

## Done since last status
- Loader applies 223 external relocs; locally-defined indirect syms bound; `data_addr()`, `import_thunk()` public.
- src/cxx.c: new/delete, guards, Rb_tree/List helpers, COW std::string, RTTI data, exceptions fatal, ___dynamic_cast (full hierarchy walk; downcast then cross-cast).
- src/libc_core.c: malloc, stdio (guest FILE pool, ___sF), stat/dirent/tm, time, rune locale, setjmp/longjmp, pthreads (new Cpu+thread), regex, dlopen/dlsym.
- **GHOOK(cname, "guestsym", flags)**: patches a *game* function with `jmp` to our thunk (cdecl, args like imports). Used to replace whole Mac-layer functions.
- src/cf.c: CF bridge (guest handles → host CF objects, CFSTR constants from __cfstring, prefs under bundle id, bundle/URL).
- src/files.c: FSRef/FSSpec carry interned host paths; MacFolders::* overridden; FSGetCatalogInfo etc.; process manager; Gestalt (sysv 0x1049).
- src/macglue.h: shared helpers (cf_put/cf_get/cf_cstr/app_bundle, fsref_*/fsspec_*).

- src/platform.m: DONE per DECISION below (Cocoa window, NSOpenGLContext legacy, NSEvent pump → engine virtuals, mouse capture via CGAssociateMouseAndMouseCursorPosition, console → stdout, alerts → log). Env: COD2_WINDOW=WxH, COD2_VSYNC=n (overrides in-game Options > Graphics > Sync Every Frame = r_swapInterval; vsync = display Hz, 120 on ProMotion), COD2_HZ=n (refresh reported to game; default NSScreen.maximumFramesPerSecond).
- AIL_startup GHOOK'd → 0 (supported path: "Miles sound system initialization failed", game runs silent). Remove when audio is done.

## Current stop point (2026-11-30)
**Main menu renders** (1440x900 window from saved r_mode; D3D7 path "r_rendererPreference dx7"). Game loops in main menu.
Known noise/issues: 15 missing `materials_dx7/techniquesets/filter_symmetric_N.techset` (investigate: dx7 path files missing? maybe force dx9 path); PunkBuster pbcl.mac/pbsv.mac loaded via dlopen → `_ca/_cb/_sa/_sb` unimpl every frame (stub to return 0 or skip PB load); UpdateSystemActivity unimpl; socket calls unimpl ("Couldn't allocate IP port"). Input not yet tested interactively.

## DECISION: replace the Mac platform layer at the game-function level (src/platform.m, Cocoa + NSOpenGL legacy 2.1)
Do NOT emulate Carbon windows/AGL/CGL/QuickDraw. GHOOK these game functions instead:
- **MacBuilder::BuildWindow → return 0** (skips CD-key dialog in CCallOfDutyEngine::Initialize; CD key lives in MacPreferences key at 0x2415d8, len 20 — maybe env COD2_CDKEY later) and other nib dialogs.
- **All MacDisplay::*** (list: `nm -arch i386 tools/cod2mp_i386 | c++filt | grep MacDisplay::`). Conventions:
  - Initialize() returns 0 = success (nonzero → CMacGameEngine::Run returns).
  - SetMode(w,h,bits,refresh) return ignored; CreateScreenContext(colorBits, u8 windowed(params+0x24), msType, msQuality, presentInterval, u8& out) → nonzero ptr (any gmalloc(16) dummy; stored at device+8; 0 = D3DERR). ReleaseContext(ctx&), SwapContext(ctx) → flushBuffer. GetCurrentDimensions(&w,&h) = backbuffer size. FadeIn/FadeOut(float) no-op. SetGammaRamp no-op (or later).
  - Getters (game reads CDisplayInfo, but override them): GetCardType → **3** (intel: generic ARB path; 2=nvidia,1=ati), GetGLVendor/Renderer/Extensions → guest strings from host glGetString, GetMaxTextureUnits (GL_MAX_TEXTURE_UNITS), GetMaxTextureImageUnits (0x8872), GetPCPixelShaderVersion → 0xffff0200, GetSupportsSeparateBlendFunc/AnisotropicFiltering, GetMaxSupportedAnisotropy (float!), GetVideoMemoryInfo(&total,&free) (e.g. 512MB), GetAntiAliasingMultiSampleInfo(int& bufs,int& samples,u8&,u8&,u8&), IsGLExtensionSupported(name), GetNumModes/GetNthMode(i,&w,&h,&bits,&hz)/GetCurrentMode/GetCurrentDepth, IsFullscreen/IsWindowMode/InWindowMode, GetMainWindow/GetMainPort/GetDeviceHandle (dummy nonzero), GlobalToLocal/LocalToGlobal(Point&), PointInWindow(Point), CenterRectInDisplay, StopCapture, ReleaseDisplay, SetupDisplay(int,int).
- **Engine loop**: CMacGameEngine::MacMain (0x2604a) → instead call OneShotTimer(this) (0x2641a) directly, then ReleaseDisplay. OneShotTimer does chdir(data), SetupDisplay, InstallEventHandlers, HideCursor, vtbl+0x10 GameMain (→ ShowWindow(GetMainWindow), SetIsRunning(1), WinMain). Override InstallEventHandlers (0x26166) and DrawSplashScreen (0x25cbc) to no-op. **ProcessAllEvents (0x25c26)** → set engine+0x1e=0, pump NSEvents, dispatch to engine virtuals via guest_call. Also stub ShowWindow etc. Run also calls GetMainEventQueue+FlushEventQueue.
- Engine singleton 0xda6420 (CCallOfDutyEngine vtbl 0x36cbc8): +0x14 HandleEvent, +0x18 DoMouseDown(this,u16 btn,Point,u32 mods,u32 clicks), +0x1c DoMouseUp(this,u16 btn,Point), +0x20 DoMouseMoved(this,Point delta,Point loc,u32 mods), +0x24 DoMouseWheel(this,long delta,Point,u32), +0x28 DoKeyDown(this,u8 char,u32 macKeyCode), +0x2c DoKeyUp, +0x30 DoTextInput(this,u16 ch), +0x34 IsQuitAvailable, +0x38 DoQuit. Fields: +0x1c quit flag, +0x1d isRunning, +0x1e set by ProcessAllEvents, +0x20 mouse button bits.
  - Point packed in 32 bits: low16 = v (y), high16 = h (x). Mouse buttons 1-based. Key codes = Mac virtual keycodes (NSEvent.keyCode works directly; TranslateKeyCodeToVK maps them, keycode>0x7f ignored). Wheel: sign only matters.
- **Console/alerts/cursor**: CreateConsoleWindow 0xc439c, Sys_CreateConsole 0xc4546, Sys_ShowConsole 0xc45e2, Sys_DestroyConsole 0xc4588, Conbuf_AppendText 0xc471e → stdout/no-op. MacTools::MessageAlert (3 overloads)/QuestionAlert (2)/MessageAlertFromKey → log (+NSAlert later). MacTools::HideCursor(u8)/ShowCursor(u8,Point*)/SetCursorID(short) → host NSCursor.
- Guest runs on host main thread, so Cocoa calls are safe inside hooks. Makefile already builds src/*.m with -fobjc-arc and links Cocoa/OpenGL.
- Concern: NV_register_combiners absent on Apple Silicon; cardType 3 + ARB_fragment_program should avoid it.

## Networking: DONE (2026-11-30)
- src/net_simple.c: 11 pass-through socket bridges (Inkling draft, reviewed). src/net.c: select/setsockopt/getsockopt (timeval 8-byte guest), gethostbyname (guest hostent in one static gdata buffer).
- ioctl (libc_core.c): SIOCGIFCONF 0xc0086924 (32-bit ifconf) is filtered to AF_INET + matching AF_LINK entries (modern Macs overflow the game's 512-byte buffer); OSIOCGIFADDR 0xc020690d -> SIOCGIFADDR.
- Verified: "IP: <LAN address> (en0)"; `+serverstatus <ip:port>` prints players; `+globalservers 0 full empty` parsed 2331 servers from cod2master.activision.com:20710.
- Not yet done: actually joining a server (`+connect`) — needs user OK (CD key; PunkBuster stubbed, so only sv_punkbuster 0 servers). libwww (HTTP autoupdate/downloads) untested.

## Audio: WORKING (2026-11-30) — user heard menu music + hover SFX
- src/audio.c: real host CoreAudio objects behind guest handles. Component Manager (FindNextComponent/OpenComponent/OpenAComponent) ->
  AudioComponent; AUGraph old signatures (NewNode/GetNodeInfo); AudioUnit Set/GetProperty (render/input callbacks translated,
  pointer-carrying props fatal); AudioConverter New/FillComplexBuffer (guest input proc); AudioHardware/AudioDevice legacy API -> AudioObject (whitelist devprop_ok).
- Quirks: modern 3D mixer rejects output AudioChannelLayout (tag 0x00650002) with -10879 -> ignored (default layout kept).
  Legacy AudioConverterFillBuffer std::terminate()s in current AudioToolbox -> emulated via FillComplexBuffer (interleaved PCM only; voice recorder).
- Threading: guest code never runs on CoreAudio threads (new AudioDSP threads + Unicorn = SIGBUS in JIT write, cached W^X state).
  audio_call() hands calls from threads without a Cpu to one "cod2 audio guest" worker thread (owns its Cpu); nested calls run directly.
- src/qt.m: QuickTime Movie Toolbox -> AVAudioPlayer per movie (Movie/Track/Media/MediaHandler = same handle, timescale 1000 ms),
  Memory Manager handles (NewHandle etc: [masterPtr,size]), SoundDescription native-endian (numChannels@0x18 sampleSize@0x1a rate@0x20), QuickDraw port no-ops.
- COD2_AUDIO_LOG=1 logs audio + qt calls.
- **SIGBUS root cause FIXED (2026-11-30)**: Unicorn bug, not threading. JIT_CALLBACK_GUARD (qemu/include/tcg/tcg-apple-jit.h) restores the
  thread's W^X mode after a hook but not the cached uc->current_executable. A hook doing a nested guest_call flips the cache to "exec"
  while the guard puts the thread back in "write" -> next cached TB runs in write mode -> SIGBUS at code_gen_buffer prologue (ESR 0x8200000f).
  Triggered by menu hover SFX (nested audio callbacks). Fix: guard also sets uc->current_executable = executable. We now build a patched
  Unicorn 2.1.4 from third_party/unicorn-2.1.4 (x86 only, static libunicorn.a; Makefile builds it). Not fixed upstream as of 2.1.4/master.
  User confirmed: hovering the menu no longer crashes. (Worker-thread handoff in audio.c is kept anyway.)
- TODO: in-game 3D positional sound (needs joining a server). Voice chat: user does NOT plan to use it -> skip.

## IN-GAME: WORKING (2026-11-30)
- `./cod2 +connect 37.44.215.192:28960` joined (mp_dawnville), user played: graphics, input, audio OK.
- CD key: user stores it in `defaults write com.aspyr.callofduty2 codkey <20 chars>` (string); game reads it via CFPreferences. Never commit it.
- Fullscreen: Cmd-Return / Cmd-Enter / Cmd-F toggles native macOS fullscreen; also follows r_fullscreen at CreateScreenContext
  (override COD2_FULLSCREEN=0/1). GL surface keeps the r_mode size (kCGLCPSurfaceBackingSize) and is aspect-fit/letterboxed, but in fullscreen it stretches to fill when aspect differs <6% (COD2_LETTERBOX=1 keeps bars); mouse points are scaled per axis.
- Backspace: Cocoa sends DEL 0x7f as text; mapped to ^H (8) for the console.
- Git: repo in port/ (game binaries tools/cod2*_i386, build outputs ignored). Unicorn vendored with the JIT guard patch.

## Performance (2026-11-30)
- **Slow-store fix**: every guest store went through Unicorn's notdirty_write slow path (~30M/s), because (a) our catch-all
  UC_HOOK_MEM_UNMAPPED|PROT hook made uc_mem_hook_installed() true for all pages (never tlb_set_dirty), and (b) x86 without
  paging gives every TLB entry PAGE_EXEC, so `addr_code != -1` kept pages notdirty too. Fixes: hook is UNMAPPED-only;
  Unicorn patched (exec-all.h uc_mem_hook_installed ignores *_UNMAPPED hooks; cputlb.c notdirty_write only keeps a page
  notdirty if its region has UC_PROT_EXEC); emu.c maps only Mach-O exec segments + thunk page RWX, the rest RW.
  Menu, com_maxfps 1000, windowed: 320 -> ~850 fps. In-game (user, com_maxfps 120): 60-80 -> ~120 fps. COD2_FPSLOG=1 prints fps every 2 s.
- Remaining menu profile: ~35% in [NSOpenGLContext flushBuffer] (window-server present), rest guest JIT.
  Next candidates if in-game is still short: per-import int 0x80 cost (cpu_loop_exit per call), GL call batching.
- Local listen server (`+map mp_toujane`) crashes in VM_Resume (write to 0x5) — pre-existing, not investigated (client-only goal).
- Careful: `+set com_maxfps X` is saved to config_mp.cfg (archived dvar).
- snd_khz 22 breaks sound effects in the port (user report 2026-11-30); keep 44. Not investigated (likely audio bridge assumes 44.1k).

## NEW TRACK (2026-12-01): static recompilation x86 → C → arm64 (user said "start")
Goal: replace Unicorn JIT with ahead-of-time lifted C (native speed; CPU/JIT + per-import int 0x80 is the fps limit, not GPU).
Keep Unicorn as fallback for missed indirect targets and as the reference for differential testing.
Recon of tools/cod2mp_i386 (otool -tV dump, regenerate with `otool -tV tools/cod2mp_i386 > $TMPDIR/re/cod2mp/dis.txt`):
- __text 0x23ec..+0x23e887 (~2.3 MB), 6307 labelled funcs / 6511 text syms → boundaries from symbols.
- 41k SSE vs 1.6k x87 instrs; x87 is mostly fstps/flds (float return in st0, i386 ABI); only ~13 fldt/fstpt (80-bit).
- 152 jump tables `jmp *(,%reg,4)`, ~190 other indirect jmps (stubs/tail calls), 2471 indirect calls (vtables/fnptrs → guest-addr→native lookup table).
- 15 rdtsc, no cpuid, no lock; rep/repne string ops. No SMC. PunkBuster pbcl.mac is separate (stays stubbed).
Plan:
1. Lifter (new dir recomp/): capstone (already used by tools/dis) → one C function per guest function; regs as locals, memory via guest base ptr (keep 32-bit guest address space), lazy flags (compute only if read), jump tables resolved at lift time, calls to imports = direct C calls into existing bridges.
2. Differential harness: run lifted fn and Unicorn fn on random regs/stack/memory, compare; print only failures (token budget!).
3. Start with leaf funcs (math/string), enable via GHOOK one by one; then widen; indirect calls via lookup table, Unicorn fallback.
4. Per-instruction emit handlers (~150 opcodes): Claude writes framework + ~10 examples; local model (Inkling, or try a 27B Qwen — compare both on the same 10-handler batch, keep whichever passes more tests/min) fills the rest in batches of 5–10, verified by the harness.
User is low on Claude tokens: keep sessions short, keep logs out of context, update this section as the hand-off.

### Progress (2026-12-01): step 1 lifter DONE (untested semantics)
- recomp/lift.c (capstone 5) + recomp/rt.h. `make -C recomp gen` → recomp/gen/{lifted.h, fn_NN.c x28, imports.c} (gitignored: derived from the game binary);
  `make -C recomp -j10 liblifted.a` compiles all (~5.5 min, one slow chunk). `./lift BIN -f SYM -o DIR` lifts one function; `-stats N` = top blockers.
- Coverage: 6815 / 6837 funcs (__text + __textcoal_nt). Blockers: rdtsc 8, hlt 2, branch-into-instruction 2, shld/shrd, 1 decode gap → leave to Unicorn.
- Model: `void f_ADDR(R *r)`; GPRs in locals (LOADR/STORER around calls), xmm/x87 directly in R (x87 = double st[8]+top, fcw for fistp rounding;
  fldt/fstpt via rt_rd80/rt_wr80 — not written yet). Lazy flags QEMU-style (cc_op/dst/src/aux, cc_cond() folds when cc_op is constant; CC_EFL for ucomiss).
  df local (cld/std). Calls push the real guest return address (stack identical to guest). Jump tables → switch on index reg.
- Runtime glue NOT written yet (step 2 needs it): rt_call_import(R*,idx) (set Cpu esp, call import_fn, eax/edx, push fret if IMP_FPRET, SRET pops 4;
  does NOT pop ret), rt_call_indirect (guest addr → lifted fn table, else Unicorn; pops ret), rt_jump_indirect, rt_fallback (non-lifted callee under Unicorn),
  rt_unreachable, rt_rd80/rt_wr80. Entry from Unicorn: GHOOK-style wrapper R{esp=c->esp, other regs from uc}, copy eax/edx (+st0→fret) back.
- Caveats to verify in harness: functions with non-cdecl (regparm) static callees; imul8/16, mul/div 8/16 fail on purpose; SSE rounding assumes MXCSR nearest.

### Progress (2026-12-01): step 2 runtime glue DONE — whole game runs lifted (COD2_LIFT=all)
- src/recomp.c: entry thunks at GUEST_LTHUNKS (0x07000000, 8 B each: `int 0x82; ret; fld qword [esp-16]; ret`), function entry patched with jmp;
  lifted_enter builds R from Unicorn regs, float return via the fld tail. rt_call_import / rt_fallback / rt_call_indirect (lifted table bsearch,
  import thunks and GHOOK'd functions called directly, else nested uc_emu_start). Guest longjmp from lifted code: bridge sets uc regs, host longjmp
  to innermost lifted_enter. Functions calling setjmp are not lifted.
- Env: COD2_LIFT=all | sym,0xaddr,...; COD2_LIFT_SKIP=... . Without COD2_LIFT the game runs pure Unicorn as before.
- recomp/exclude.txt (generated from GHOOK names) keeps host-hooked functions unlifted. `make -C recomp gen` only rewrites changed files (rsync -c).
- Result: menu works with all 6740 functions lifted (user confirmed mouse + hover sound). Menu fps unchanged (~800, present-bound).
- Next: in-game fps test (user); profile remaining Unicorn time (uc_emu_start per fallback re-translates TBs); differential checker only if bugs show up.

### 2026-12-01: lifted code is now the DEFAULT (user: "i dont care about the full emulation"); COD2_LIFT=0 = pure Unicorn.
Profiling: Cmd-P in game -> 20 s capture: prof/<ts>-sample.txt (/usr/bin/sample, 1 ms) + prof/<ts>-frames.txt (fps, worst frame,
frame-time histogram, flushBuffer ms/frame, import calls per frame). Output goes to port/prof/ (next to the executable).
First capture (MG firing at ground, ~80 fps): 59% of main thread in the qsort bridge (FX_DrawAll sorting effects): every
comparator call = guest_call -> uc_emu_start -> int 0x82 -> lifted fn, with TB retranslation/tlb_reset_dirty each time.
FIX: guest_call64 now calls lifted functions natively via recomp_call() (src/recomp.c; guest longjmp -> resume Unicorn at target).
User: "better". 2nd capture (quit after 11 s): Unicorn TB work gone; main thread = render ~44%, event pump 36% (NSApp poll per
Sys_GetEvent call, mach_msg), setjmp 12% (sigprocmask/sigaltstack per lifted entry), usleep 9% (fps cap wait).
FIXES: _setjmp/_longjmp in src/recomp.c; pump() polls NSApp at most every 0.5 ms. Menu @com_maxfps 1000: ~800 -> ~970 fps (cap-bound).
frames.txt is now also written if the game quits before 20 s (atexit). Pending: user in-game re-test.
3rd capture 2026-12-01 (MG firing, vsync on @120 Hz ProMotion, com_maxfps 120): 107.8 fps avg, 46% of frames >8.3 ms (missed vblank).
Gameplay main thread: flushBuffer 38% (NSCGLSurface synchronize = vsync wait), recvfrom+select 25% (Com_Frame cap busy-loop,
~3000 polls/frame), real work ~37% (~3 ms/frame). CPU is no longer the limit; cause = two pacers (cap 1000/120=8 ms int vs 8.33 ms
vblank: cap wait pushes render start past the next vblank). Fix: with vsync keep com_maxfps well above Hz (250 or 0), or vsync off.
NET_Sleep GHOOK (src/net.c, COD2_NETSLEEP=0 disables): the com_maxfps wait loop now blocks in kevent64 (game socket readable OR
NOTE_CRITICAL timer, 50 us leeway) until 2 ms before the exact loop-exit moment (Sys_Milliseconds = (Microseconds+500)/1000 - timeBase),
then polls as before -> same frame starts, packets wake immediately. Menu @120 cap: process CPU 0.97 -> ~0.3 cores, fps unchanged (125).
select() timeouts had ~0.7 ms coalescing slack (unusable); kqueue critical timer: >95% wakes <300 us late, rare outliers 1.5-1.8 ms (< margin).
COD2_FPSLOG=1 also prints oversleep histograms. Makefile: lifted lib is re-checked every build (FORCE) so new GHOOKs get excluded from lifting
(previously a stale recomp/exclude.txt silently bypassed the hook).
Sound-destructor usleep(20/30 ms) (CSampleSound::~ waits for render notify to clear +0x10d) seen only on the quit path.

### 2026-12-01: lifter covers 6836 / 6837 functions (only `start` left: hlt) — step toward removing Unicorn
- PIC jump tables (`mov R,[B+I*4+d]; add R,B; jmp R`, B from ___i686.get_pc_thunk.bx/cx): tables inside the function are skipped
  while decoding (iterate until no new table), bound from `cmp X,imm; ja`, emitted as switch on the target address. Fixed zlib/libjpeg
  "hlt/insb/iretd/decode gap/branch into instruction" blockers AND previously-lifted functions whose table jmp went to rt_jump_indirect (Unicorn).
- rdtsc -> rt_rdtsc() (3.2 GHz from mach_absolute_time, matches our sysctl hw.cpufrequency); shld/shrd (32-bit); emms no-op; stosw.
- setjmp in lifted code: `_setjmp(rt_setjmp(r))` inline in the caller's frame; rt_setjmp tags guest jmp_buf+24 = 0x80000000|slot;
  longjmp bridge calls recomp_longjmp (restores R, enter_top, c->esp, host _longjmp). Fatal if a Unicorn frame lies between.
  Verified: `+map nosuchmap` (Com_Error -> longjmp to Com_Frame) recovers to menu; log identical to COD2_LIFT=0.
- 2026-12-01: Unicorn is now LAZY: Cpu carries gsp/gbp (guest esp/ebp at the last import entry; host->guest calls build frames there),
  cpu_uc(c) creates the engine on first need; guest_call64 enters lifted code via recomp_call (patched jmp or, in COD2_LIFT=all, direct
  lifted_table lookup). Each fallback logs "[emu] Unicorn fallback (host call|lifted call): ADDR sym" + "Unicorn engine #N created".
  Menu: 0 engines created. Fixed recomp/Makefile exclude.txt picking up commented-out GHOOKs (AIL_startup was left unlifted).
- `make NO_UNICORN=1` (objects in build-nouc/): no libunicorn linked (src/uc_none.h stubs the API); any fallback logs its address and
  is fatal. 8.2 MB binary, menu OK. Plain `make` still builds the Unicorn-fallback binary (both relink cod2 every time).
- Unicorn removal plan (remaining): host entry instead of `start`/Unicorn main; guest threads (pthread_create, audio worker) get an R
  instead of a Cpu; guest_call -> recomp_call always; unknown indirect targets fatal (log address); then make Unicorn optional (build flag).

## NEXT STEPS (in order)
1. Verify fullscreen toggle + backspace with the user.
2. dx7 techset errors (filter_symmetric_N); unknown-dvar noise.
3. Remaining unimpl list: run with COD2_LIST_UNIMPL=1. Run tests in background with timeout and `pkill -f "^./cod2"` (the game can hang/loop).
4. Interactive tests: ask the user to move/click — do NOT synthesize mouse events.

## Reference: ___dynamic_cast spec
__dynamic_cast(src, src_ti, dst_ti, src2dst): whole object = src + vtable[-2]; whole_ti = vtable[-1]; search subobjects of dst type.
32-bit typeinfo: {vptr,name}; si: +8 base; vmi: flags@8, count@12, bases@16 {ti, offset_flags: off=>>8, 1=virtual (off is vtable slot), 2=public}.
Classify by vptr-8 == address of our DATAN'd __class/__si_class/__vmi_class_type_info vtables.

## Inkling
Local worker: ~/DEV/models/mac-inkling-splash.sh start; API :8090, model inkling-2-mini-sq-20; jq --rawfile prompts; verify every output. Stop the server when done.
**This model ignores reasoning_effort "none"**: it still spent all 6000 tokens reasoning (content null) on the socket-bridge prompt (tools/inkling/sock.prompt). Need a much larger max_tokens or a smaller task.
The 15-function socket prompt looped in reasoning even with max_tokens 24000 (repeated gethostbyname edge cases). What works: small batches of one-line pass-through bridges + "Do not think long" + reasoning_effort "low" (tools/inkling/sock2.prompt: 11 bridges, ~3100 tokens, all correct). Write struct-converting bridges by hand.
PunkBuster: dlopen of */pb/* returns 0 (libc_core.c); UpdateSystemActivity stubbed (platform.m).
