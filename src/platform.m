// cod2 native arm64 runner — platform layer: Cocoa window + NSOpenGLContext (legacy 2.1) + event pump.
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
// Replaces the game's Mac layer (MacDisplay::*, CMacGameEngine event loop, MacTools cursor/alerts,
// console window) at the game-function level via GHOOK. See STATUS.md "DECISION".
#define GL_SILENCE_DEPRECATION 1
#import <Cocoa/Cocoa.h>
#import <OpenGL/gl.h>
#import <OpenGL/OpenGL.h>
#include "emu.h"
#include <spawn.h>
#include <mach/mach_time.h>
#include <fcntl.h>
#include <sys/stat.h>
#include "macglue.h"

// ---------------------------------------------------------------------------
// state
// ---------------------------------------------------------------------------
static NSWindow *g_win;
static NSOpenGLView *g_view;
static NSOpenGLContext *g_ctx;
static void prof_start(void);
static int g_w = 640, g_h = 480;          // backbuffer size (window content, points == pixels)
static uint32_t g_dummy_window, g_dummy_ctx;
static int g_captured;                    // mouse captured: cursor hidden + disassociated
static int g_want_hidden;                 // game asked for hidden cursor
static int g_cursor_hidden;
static uint32_t g_vendor, g_renderer, g_ext;
static uint32_t g_engine;

@interface CoD2Window : NSWindow
@end
@implementation CoD2Window
- (BOOL)canBecomeKeyWindow { return YES; }
- (BOOL)canBecomeMainWindow { return YES; }
@end

@interface CoD2Delegate : NSObject <NSWindowDelegate>
@end
static void release_mouse(void);
static void layout_view(void);
static int g_close_requested;
static int g_is_fs;                       // window is in native fullscreen
@implementation CoD2Delegate
- (BOOL)windowShouldClose:(id)sender { g_close_requested = 1; return NO; }
- (void)windowDidResignKey:(NSNotification *)n { release_mouse(); }
- (void)windowDidResize:(NSNotification *)n { layout_view(); }
- (void)windowDidEnterFullScreen:(NSNotification *)n { g_is_fs = 1; layout_view(); }
- (void)windowDidExitFullScreen:(NSNotification *)n { g_is_fs = 0; layout_view(); }
@end
static CoD2Delegate *g_delegate;

static void app_init(void) {
    static int done;
    if (done) return;
    done = 1;
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    // minimal menu so Cmd-Q works
    NSMenu *bar = [NSMenu new], *appm = [NSMenu new];
    NSMenuItem *it = [NSMenuItem new];
    [bar addItem:it];
    [appm addItemWithTitle:@"Quit Call of Duty 2" action:@selector(terminate:) keyEquivalent:@"q"];
    [it setSubmenu:appm];
    [NSApp setMainMenu:bar];
    [NSApp finishLaunching];
    g_delegate = [CoD2Delegate new];
}

static void ctx_init(void) {
    if (g_ctx) return;
    NSOpenGLPixelFormatAttribute attrs[] = {
        NSOpenGLPFAOpenGLProfile, NSOpenGLProfileVersionLegacy,
        NSOpenGLPFADoubleBuffer, NSOpenGLPFAAccelerated,
        NSOpenGLPFAColorSize, 24, NSOpenGLPFAAlphaSize, 8,
        NSOpenGLPFADepthSize, 24, NSOpenGLPFAStencilSize, 8,
        0};
    NSOpenGLPixelFormat *pf = [[NSOpenGLPixelFormat alloc] initWithAttributes:attrs];
    if (!pf) { LOG("platform: no pixel format\n"); exit(1); }
    g_ctx = [[NSOpenGLContext alloc] initWithFormat:pf shareContext:nil];
    [g_ctx makeCurrentContext];
    g_vendor = gstrdup((const char *)glGetString(GL_VENDOR));
    g_renderer = gstrdup((const char *)glGetString(GL_RENDERER));
    g_ext = gstrdup((const char *)glGetString(GL_EXTENSIONS));
    LOG("platform: GL %s / %s / %s\n", glGetString(GL_VERSION), (char *)GPn(g_vendor), (char *)GPn(g_renderer));
}

// The GL drawable keeps the game's mode size (fixed surface backing size); the view is
// aspect-fit (letterboxed) inside a black content view, so fullscreen just scales it.
static void layout_view(void) {
    if (!g_win || !g_view) return;
    NSRect b = [[g_win contentView] bounds];
    double sx = b.size.width / g_w, sy = b.size.height / g_h;
    double s = fmin(sx, sy);
    double vw = g_w * s, vh = g_h * s;
    // Fullscreen: if the mode's aspect is close to the screen's (e.g. 1440x900 on a notched
    // 1512x949 area), stretch to fill instead of leaving thin black bars. COD2_LETTERBOX=1 keeps bars.
    const char *lb = getenv("COD2_LETTERBOX");
    if (g_is_fs && !(lb && *lb == '1') && fmax(sx, sy) / s < 1.06) { vw = b.size.width; vh = b.size.height; }
    [g_view setFrame:NSMakeRect(floor((b.size.width - vw) / 2), floor((b.size.height - vh) / 2), vw, vh)];
    CGLContextObj cgl = [g_ctx CGLContextObj];
    GLint dim[2] = {g_w, g_h};
    CGLSetParameter(cgl, kCGLCPSurfaceBackingSize, dim);
    CGLEnable(cgl, kCGLCESurfaceBackingSize);
    [g_ctx update];
}
static void set_fullscreen(int fs) {
    if (!g_win || fs == g_is_fs) return;
    [g_win toggleFullScreen:nil];
}

static void window_init(int w, int h) {
    app_init();
    ctx_init();
    g_w = w; g_h = h;
    if (g_win) {
        if (!g_is_fs) [g_win setContentSize:NSMakeSize(w, h)];
        layout_view();
        return;
    }
    NSRect r = NSMakeRect(0, 0, w, h);
    g_win = [[CoD2Window alloc] initWithContentRect:r
                                          styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable
                                            backing:NSBackingStoreBuffered defer:NO];
    [g_win setTitle:@"Call of Duty 2 Multiplayer"];
    [g_win setDelegate:g_delegate];
    [g_win setReleasedWhenClosed:NO];
    [g_win setAcceptsMouseMovedEvents:YES];
    [g_win setCollectionBehavior:NSWindowCollectionBehaviorFullScreenPrimary];
    [g_win setBackgroundColor:[NSColor blackColor]];
    NSView *root = [[NSView alloc] initWithFrame:r];
    [root setWantsLayer:YES];
    [[root layer] setBackgroundColor:CGColorGetConstantColor(kCGColorBlack)];
    g_view = [[NSOpenGLView alloc] initWithFrame:r pixelFormat:[g_ctx pixelFormat]];
    [g_view setWantsBestResolutionOpenGLSurface:NO];
    [g_view setOpenGLContext:g_ctx];
    [root addSubview:g_view];
    [g_win setContentView:root];
    [g_win center];
    [g_win makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
    [g_ctx setView:g_view];
    [g_ctx makeCurrentContext];
    layout_view();
}

static void show_cursor(int show) {
    if (show && g_cursor_hidden) { [NSCursor unhide]; g_cursor_hidden = 0; }
    if (!show && !g_cursor_hidden) { [NSCursor hide]; g_cursor_hidden = 1; }
}
static void capture_mouse(void) {
    if (g_captured || !g_win || ![g_win isKeyWindow]) return;
    g_captured = 1;
    show_cursor(0);
    NSRect f = [g_win frame];
    CGFloat sh = [[NSScreen screens][0] frame].size.height;
    CGWarpMouseCursorPosition(CGPointMake(NSMidX(f), sh - NSMidY(f)));
    CGAssociateMouseAndMouseCursorPosition(false);
}
static void release_mouse(void) {
    if (!g_captured) return;
    g_captured = 0;
    CGAssociateMouseAndMouseCursorPosition(true);
    show_cursor(1);
}

// ---------------------------------------------------------------------------
// engine dispatch
// ---------------------------------------------------------------------------
static uint32_t engine(Cpu *c) {
    if (!g_engine) g_engine = guest_call(c, sym_addr("__Z16GetMacGameEnginev"), 0, NULL);
    return g_engine;
}
static void vcall(Cpu *c, uint32_t off, int n, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4) {
    uint32_t e = engine(c);
    uint32_t args[5] = {e, a1, a2, a3, a4};
    guest_call(c, rd32(rd32(e) + off), n + 1, args);
}
enum { V_MOUSEDOWN = 0x18, V_MOUSEUP = 0x1c, V_MOUSEMOVED = 0x20, V_WHEEL = 0x24, V_KEYDOWN = 0x28,
       V_KEYUP = 0x2c, V_TEXT = 0x30, V_QUIT = 0x38 };
static uint32_t mkpt(int x, int y) { return ((uint32_t)(uint16_t)x << 16) | (uint16_t)y; }

static uint32_t local_pt(NSEvent *ev) {
    NSPoint p = [ev locationInWindow];
    if ([ev window] != g_win) {
        NSPoint s = [NSEvent mouseLocation];
        p = [g_win convertPointFromScreen:s];
    }
    p = [g_view convertPoint:p fromView:nil];
    NSSize vs = [g_view bounds].size;
    if (vs.width > 0 && vs.height > 0) { p.x *= g_w / vs.width; p.y *= g_h / vs.height; }
    return mkpt((int)p.x, g_h - (int)p.y);
}

static uint16_t mod_keys_down;   // bitmask of modifier keycodes currently down
static int mod_bit(unsigned short kc) {
    switch (kc) {
    case 0x37: return 0; case 0x38: return 1; case 0x39: return 2; case 0x3a: return 3;
    case 0x3b: return 4; case 0x3c: return 5; case 0x3d: return 6; case 0x3e: return 7;
    case 0x36: return 8;
    }
    return -1;
}
static NSEventModifierFlags mod_flag(unsigned short kc) {
    switch (kc) {
    case 0x37: case 0x36: return NSEventModifierFlagCommand;
    case 0x38: case 0x3c: return NSEventModifierFlagShift;
    case 0x39: return NSEventModifierFlagCapsLock;
    case 0x3a: case 0x3d: return NSEventModifierFlagOption;
    case 0x3b: case 0x3e: return NSEventModifierFlagControl;
    }
    return 0;
}

static void dispatch(Cpu *c, NSEvent *ev) {
    NSEventType t = [ev type];
    switch (t) {
    case NSEventTypeLeftMouseDown: case NSEventTypeRightMouseDown: case NSEventTypeOtherMouseDown: {
        if (!g_captured && g_want_hidden) {
            NSPoint p = [ev locationInWindow];
            if ([ev window] == g_win && p.y < g_h) capture_mouse();
        }
        if (!g_captured && g_want_hidden) break;
        vcall(c, V_MOUSEDOWN, 4, (uint32_t)[ev buttonNumber] + 1, local_pt(ev), 0, (uint32_t)[ev clickCount]);
        break;
    }
    case NSEventTypeLeftMouseUp: case NSEventTypeRightMouseUp: case NSEventTypeOtherMouseUp:
        vcall(c, V_MOUSEUP, 2, (uint32_t)[ev buttonNumber] + 1, local_pt(ev), 0, 0);
        break;
    case NSEventTypeMouseMoved: case NSEventTypeLeftMouseDragged: case NSEventTypeRightMouseDragged:
    case NSEventTypeOtherMouseDragged: {
        if (!g_captured && g_want_hidden) break;
        int dx = (int)lround([ev deltaX]), dy = (int)lround([ev deltaY]);
        if (dx || dy) vcall(c, V_MOUSEMOVED, 3, mkpt(dx, dy), local_pt(ev), 0, 0);
        break;
    }
    case NSEventTypeScrollWheel: {
        double d = [ev scrollingDeltaY];
        if (d != 0) vcall(c, V_WHEEL, 3, d > 0 ? 1 : (uint32_t)-1, local_pt(ev), 0, 0);
        break;
    }
    case NSEventTypeKeyDown: case NSEventTypeKeyUp: {
        unsigned short kc = [ev keyCode];
        NSString *ign = [ev charactersIgnoringModifiers];
        unichar ch0 = [ign length] ? [ign characterAtIndex:0] : 0;
        uint32_t ch = ch0 < 0x80 ? ch0 : 0;
        if (t == NSEventTypeKeyDown) {
            vcall(c, V_KEYDOWN, 2, ch, kc, 0, 0);
            NSString *s = [ev characters];
            for (NSUInteger i = 0; i < [s length]; i++) {
                unichar u = [s characterAtIndex:i];
                if (u >= 0xf700 && u <= 0xf8ff) continue;   // function keys
                if (u == 0x7f) u = 8;                        // Cocoa backspace = DEL; console wants ^H
                vcall(c, V_TEXT, 1, u, 0, 0, 0);
            }
        } else {
            vcall(c, V_KEYUP, 2, ch, kc, 0, 0);
        }
        break;
    }
    case NSEventTypeFlagsChanged: {
        unsigned short kc = [ev keyCode];
        int b = mod_bit(kc);
        if (b < 0) break;
        int down = ([ev modifierFlags] & mod_flag(kc)) != 0;
        if (kc != 0x39) {   // for paired keys the flag may stay set by the other key: toggle instead
            down = !(mod_keys_down & (1u << b));
        }
        if (down) { mod_keys_down |= 1u << b; vcall(c, V_KEYDOWN, 2, 0, kc, 0, 0); }
        else { mod_keys_down &= ~(1u << b); vcall(c, V_KEYUP, 2, 0, kc, 0, 0); }
        break;
    }
    default: break;
    }
}

static void pump(Cpu *c) {
    // Com_EventLoop/Sys_GetEvent call this many times per frame (and in the com_maxfps wait loop); each NSApp
    // poll is a mach_msg round trip (~36% of the main thread). Poll at most every 0.5 ms.
    static uint64_t last; uint64_t now = mach_absolute_time();
    static mach_timebase_info_data_t tb; if (!tb.denom) mach_timebase_info(&tb);
    if (last && (now - last) * tb.numer / tb.denom < 500000) return;
    last = now;
    @autoreleasepool {
        for (;;) {
            NSEvent *ev = [NSApp nextEventMatchingMask:NSEventMaskAny untilDate:[NSDate distantPast]
                                                inMode:NSDefaultRunLoopMode dequeue:YES];
            if (!ev) break;
            NSEventType t = [ev type];
            int is_key = t == NSEventTypeKeyDown || t == NSEventTypeKeyUp || t == NSEventTypeFlagsChanged;
            // Cmd-combos go to the menu (Cmd-Q, Cmd-H); Cmd-Tab is handled by the system
            if (t == NSEventTypeKeyDown && ([ev modifierFlags] & NSEventModifierFlagCommand)) {
                unsigned short kc = [ev keyCode];
                if (kc == 0x24 || kc == 0x4c || kc == 0x03) {   // Cmd-Return / Cmd-Enter / Cmd-F
                    if (![ev isARepeat]) set_fullscreen(!g_is_fs);
                    continue;
                }
                if (kc == 0x23) {   // Cmd-P: start a 20 s profile capture (see prof_start)
                    if (![ev isARepeat]) prof_start();
                    continue;
                }
                if (kc == 0x09) {   // Cmd-V: console/chat paste on ^V (Field_CharEvent -> Sys_GetClipboardData)
                    // DoTextInput drops non-isprint chars, so queue SE_CHAR (2) directly; time 0 = now
                    static uint32_t queev;
                    if (!queev) queev = sym_addr("__Z12Sys_QueEventi14sysEventType_tiiiPv");
                    uint32_t a[6] = {0, 2, 0x16, 0, 0, 0};
                    guest_call(c, queev, 6, a);
                    continue;
                }
                [NSApp sendEvent:ev];
                continue;
            }
            if (g_win && ([ev window] == g_win || is_key || g_captured)) dispatch(c, ev);
            if (!is_key) [NSApp sendEvent:ev];
        }
    }
    if (g_close_requested) { g_close_requested = 0; vcall(c, V_QUIT, 0, 0, 0, 0, 0); }
    if (g_want_hidden && !g_captured && g_win && [g_win isKeyWindow] && [NSApp isActive]) {
        // regain capture after Cmd-Tab back only on click (handled in dispatch)
    }
}

// ---------------------------------------------------------------------------
// CMacGameEngine
// ---------------------------------------------------------------------------
// MacMain: Carbon timer + RunApplicationEventLoop -> call OneShotTimer directly
GHOOK(eng_macmain, "__ZN14CMacGameEngine7MacMainEv", 0) {
    uint32_t self = A(0);
    guest_call(c, sym_addr("__ZN14CMacGameEngine12OneShotTimerEv"), 1, &self);
    release_mouse();
    RET(0);
}
GHOOK(eng_install, "__ZN14CMacGameEngine20InstallEventHandlersEv", 0) { RET(0); }
GHOOK(eng_splash, "__ZN14CMacGameEngine16DrawSplashScreenEPKc", 0) { RET(0); }
GHOOK(eng_pae, "__ZN14CMacGameEngine16ProcessAllEventsEv", 0) {
    uint32_t e = engine(c);
    wr8(e + 0x1e, 0);
    pump(c);
    RET(rd8(e + 0x1c));
}
HOOK(GetMainEventQueue, 0) { RET(0x7e570001); }
HOOK(FlushEventQueue, 0) { RET(0); }
HOOK(ShowWindow, 0) { if (g_win) [g_win makeKeyAndOrderFront:nil]; RET(0); }
HOOK(HideWindow, 0) { RET(0); }
HOOK(CGAssociateMouseAndMouseCursorPosition, 0) { RET(0); }
HOOK(CGWarpMouseCursorPosition, 0) { RET(0); }

// clipboard: original returns a constant empty string. Caller Z_Free()s the result (= guest free),
// so hand back a guest-malloc'd copy of the first line, non-ASCII dropped.
GHOOK(sys_clip, "__Z20Sys_GetClipboardDatav", 0) {
    NSString *t = [[NSPasteboard generalPasteboard] stringForType:NSPasteboardTypeString];
    if (!t) RET(0);
    const char *u = [t UTF8String];
    size_t n = strcspn(u, "\r\n");
    char *b = malloc(n + 1), *o = b;
    for (size_t i = 0; i < n; i++) {
        unsigned char ch = (unsigned char)u[i];
        if (ch == '\t') ch = ' ';
        if (ch >= 0x20 && ch < 0x7f) *o++ = (char)ch;
    }
    *o = 0;
    uint32_t g = *b ? gstrdup(b) : 0;
    free(b);
    RET(g);
}

// builder dialogs (CD key etc.) are skipped
GHOOK(mb_build, "__ZN10MacBuilder11BuildWindowEPK10__CFStringS2_hPFhP15OpaqueWindowPtrmE", 0) { RET(0); }

// ---------------------------------------------------------------------------
// MacDisplay (all static)
// ---------------------------------------------------------------------------
GHOOK(md_init, "__ZN10MacDisplay10InitializeEv", 0) {
    app_init();
    ctx_init();
    g_dummy_window = gcalloc(1, 256);
    g_dummy_ctx = gcalloc(1, 16);
    RET(0);
}
GHOOK(md_setup, "__ZN10MacDisplay12SetupDisplayEii", 0) {
    int w = AS(0), h = AS(1);
    const char *e = getenv("COD2_WINDOW");   // WxH override
    if (e) sscanf(e, "%dx%d", &w, &h);
    window_init(w, h);
    RET(0);
}
GHOOK(md_setmode, "__ZN10MacDisplay7SetModeEiiii", 0) {
    LOG("platform: SetMode %dx%d %d bpp %d Hz\n", AS(0), AS(1), AS(2), AS(3));
    window_init(AS(0), AS(1));
    RET(0);
}
GHOOK(md_create, "__ZN10MacDisplay19CreateScreenContextEihiiiRh", 0) {
    LOG("platform: CreateScreenContext bits=%d windowed=%d ms=%d/%d interval=%d\n", AS(0), A(1) & 0xff, AS(2), AS(3), AS(4));
    if (!g_win) window_init(g_w, g_h);
    int want_fs = !(A(1) & 0xff);                    // r_fullscreen
    if (getenv("COD2_FULLSCREEN")) want_fs = atoi(getenv("COD2_FULLSCREEN"));
    set_fullscreen(want_fs);
    [g_ctx setView:g_view];
    [g_ctx makeCurrentContext];
    // Options > Graphics > "Sync Every Frame" (r_swapInterval) -> presentInterval: 0x80000000 = immediate.
    // Applied on vid_restart. Syncs to the display refresh (120 Hz on ProMotion). COD2_VSYNC=n overrides.
    GLint si = (AS(4) == (int)0x80000000 || AS(4) == 0) ? 0 : 1;
    if (getenv("COD2_VSYNC")) si = atoi(getenv("COD2_VSYNC"));
    [g_ctx setValues:&si forParameter:NSOpenGLContextParameterSwapInterval];
    if (A(5)) wr8(A(5), 1);
    RET(g_dummy_ctx);
}
GHOOK(md_release_ctx, "__ZN10MacDisplay14ReleaseContextERP16OpaqueContextRef", 0) { if (A(0)) wr32(A(0), 0); RET(0); }
// ---- profiling (Cmd-P): 20 s native `sample` + per-frame import counts + frame-time stats -> port/prof/
static int prof_on, prof_frames, prof_hist[8]; static double prof_t0, prof_last, prof_worst, prof_present;
static uint32_t prof_snap[2048]; static char prof_base[512];
static void prof_frame(double t, double present);
static void prof_flush(void) { if (prof_on) { prof_last = 0; prof_frame(-1, 0); } }   // quit before 20 s
static void prof_start(void) {
    if (prof_on) return;
    // next to the executable (the game chdir()s into its data folder)
    NSString *dir = [[[[NSBundle mainBundle] executablePath] stringByDeletingLastPathComponent] stringByAppendingPathComponent:@"prof"];
    mkdir(dir.fileSystemRepresentation, 0755);
    time_t now = time(NULL); char ts[32]; strftime(ts, sizeof ts, "%Y%m%d-%H%M%S", localtime(&now));
    snprintf(prof_base, sizeof prof_base, "%s/%s", dir.fileSystemRepresentation, ts);
    char pid[16], file[600]; snprintf(pid, sizeof pid, "%d", getpid()); snprintf(file, sizeof file, "%s-sample.txt", prof_base);
    char *argv[] = {"/usr/bin/sample", pid, "20", "1", "-mayDie", "-file", file, NULL};
    pid_t sp; extern char **environ;
    int fd = open("/dev/null", O_WRONLY); posix_spawn_file_actions_t fa; posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, fd, 1); posix_spawn_file_actions_adddup2(&fa, fd, 2);
    if (posix_spawn(&sp, argv[0], &fa, NULL, argv, environ)) LOG("prof: sample spawn failed\n");
    posix_spawn_file_actions_destroy(&fa); close(fd);
    import_snapshot(prof_snap);
    static int ae; if (!ae++) atexit(prof_flush);
    prof_on = 1; prof_frames = 0; prof_worst = prof_present = 0; memset(prof_hist, 0, sizeof prof_hist);
    prof_t0 = prof_last = CFAbsoluteTimeGetCurrent();
    LOG("prof: capturing 20 s -> %s-*\n", prof_base);
}
static void prof_frame(double t, double present) {
    if (!prof_on) return;
    if (t < 0) { t = CFAbsoluteTimeGetCurrent(); goto report; }
    double dt = t - prof_last; prof_last = t; prof_frames++; prof_present += present;
    if (dt > prof_worst) prof_worst = dt;
    static const double lim[7] = {1/240., 1/120., 1/90., 1/60., 1/45., 1/30., 1/15.};
    int b = 0; while (b < 7 && dt > lim[b]) b++; prof_hist[b]++;
    if (t - prof_t0 < 20.0 && t > 0) return;
report:
    prof_on = 0;
    char file[600]; snprintf(file, sizeof file, "%s-frames.txt", prof_base);
    FILE *f = fopen(file, "w"); if (!f) return;
    fprintf(f, "frames %d in %.2f s = %.1f fps avg; worst frame %.1f ms; flushBuffer avg %.2f ms/frame\nlifted: %s\n",
            prof_frames, t - prof_t0, prof_frames / (t - prof_t0), prof_worst * 1000, prof_present * 1000 / prof_frames,
            getenv("COD2_LIFT") ? getenv("COD2_LIFT") : "all (default)");
    static const char *bn[8] = {"<4.2ms", "<8.3ms", "<11.1ms", "<16.7ms", "<22.2ms", "<33.3ms", "<66.7ms", ">=66.7ms"};
    for (int i = 0; i < 8; i++) fprintf(f, "  %-9s %d\n", bn[i], prof_hist[i]);
    import_report(f, prof_snap, prof_frames);
    fclose(f);
    LOG("prof: done -> %s\n", file);
}

GHOOK(md_swap, "__ZN10MacDisplay11SwapContextEP16OpaqueContextRef", 0) {
    double tp = CFAbsoluteTimeGetCurrent();
    [g_ctx flushBuffer];
    double tn = CFAbsoluteTimeGetCurrent();
    prof_frame(tn, tn - tp);
    static int fpslog = -1, frames; static double t0;
    if (fpslog < 0) fpslog = getenv("COD2_FPSLOG") != NULL;
    if (fpslog) {                                   // COD2_FPSLOG=1: average fps every 2 s on stderr
        double t = CFAbsoluteTimeGetCurrent();
        if (!t0) t0 = t;
        if (++frames, t - t0 >= 2.0) { LOG("fps: %.1f\n", frames / (t - t0)); frames = 0; t0 = t; }
    }
    RET(0);
}
GHOOK(md_release, "__ZN10MacDisplay14ReleaseDisplayEv", 0) { release_mouse(); RET(0); }
GHOOK(md_stopcap, "__ZN10MacDisplay11StopCaptureEv", 0) { release_mouse(); RET(0); }
GHOOK(md_fadein, "__ZN10MacDisplay6FadeInEf", 0) { RET(0); }
GHOOK(md_fadeout, "__ZN10MacDisplay7FadeOutEf", 0) { RET(0); }
GHOOK(md_gamma, "__ZN10MacDisplay12SetGammaRampEPK13_D3DGAMMARAMP", 0) { RET(0); }
GHOOK(md_dims, "__ZN10MacDisplay20GetCurrentDimensionsERiS0_", 0) {
    if (A(0)) wr32(A(0), g_w);
    if (A(1)) wr32(A(1), g_h);
    RET(0);
}
GHOOK(md_cardtype, "__ZN10MacDisplay11GetCardTypeEv", 0) { RET(3); }
GHOOK(md_vendor, "__ZN10MacDisplay11GetGLVendorEv", 0) { RET(g_vendor); }
GHOOK(md_renderer, "__ZN10MacDisplay13GetGLRendererEv", 0) { RET(g_renderer); }
GHOOK(md_ext, "__ZN10MacDisplay15GetGLExtensionsEv", 0) { RET(g_ext); }
static int has_ext(const char *name) {
    const char *all = GPn(g_ext);
    size_t n = strlen(name);
    for (const char *p = all; p && (p = strstr(p, name)); p += n)
        if ((p == all || p[-1] == ' ') && (p[n] == ' ' || p[n] == 0)) return 1;
    return 0;
}
GHOOK(md_hasext, "__ZN10MacDisplay22IsGLExtensionSupportedEPKc", 0) { RET(S(0) ? has_ext(S(0)) : 0); }
GHOOK(md_texunits, "__ZN10MacDisplay18GetMaxTextureUnitsEv", 0) { GLint v = 0; glGetIntegerv(GL_MAX_TEXTURE_UNITS, &v); RET(v); }
GHOOK(md_imgunits, "__ZN10MacDisplay23GetMaxTextureImageUnitsEv", 0) { GLint v = 0; glGetIntegerv(0x8872, &v); RET(v); }
GHOOK(md_psver, "__ZN10MacDisplay23GetPCPixelShaderVersionEv", 0) { RET(0xffff0200); }
GHOOK(md_sepblend, "__ZN10MacDisplay28GetSupportsSeparateBlendFuncEv", 0) { RET(1); }
GHOOK(md_aniso, "__ZN10MacDisplay31GetSupportsAnisotropicFilteringEv", 0) { RET(has_ext("GL_EXT_texture_filter_anisotropic")); }
GHOOK(md_maxaniso, "__ZN10MacDisplay25GetMaxSupportedAnisotropyEv", IMP_FPRET) {
    GLfloat v = 1; glGetFloatv(0x84FF, &v); RETF(v);
}
GHOOK(md_vram, "__ZN10MacDisplay18GetVideoMemoryInfoERlS0_", 0) {
    if (A(0)) wr32(A(0), 0x20000000);
    if (A(1)) wr32(A(1), 0x20000000);
    RET(0);
}
GHOOK(md_aa, "__ZN10MacDisplay30GetAntiAliasingMultiSampleInfoERiS0_RhS1_S1_", 0) {
    if (A(0)) wr32(A(0), 0);
    if (A(1)) wr32(A(1), 0);
    for (int i = 2; i < 5; i++) if (A(i)) wr8(A(i), 0);
    RET(0);
}
static const int modes[][2] = {{640, 480}, {800, 600}, {1024, 768}, {1152, 864}, {1280, 720}, {1280, 800},
                               {1280, 960}, {1280, 1024}, {1440, 900}, {1600, 900}, {1600, 1200}, {1680, 1050},
                               {1920, 1080}, {1920, 1200}, {2560, 1440}};
#define NMODES (int)(sizeof modes / sizeof modes[0])
static int display_hz(void) {                    // ProMotion MacBook Pro: 120
    static int hz;
    if (!hz) {
        NSScreen *sc = g_win.screen ?: [NSScreen mainScreen];
        hz = sc ? (int)sc.maximumFramesPerSecond : 60;
        if (hz < 30) hz = 60;
        if (getenv("COD2_HZ")) hz = atoi(getenv("COD2_HZ"));
    }
    return hz;
}
GHOOK(md_nummodes, "__ZN10MacDisplay11GetNumModesEv", 0) { RET(NMODES); }
GHOOK(md_nthmode, "__ZN10MacDisplay10GetNthModeEiRiS0_S0_S0_", 0) {
    int i = AS(0);
    if (i < 0 || i >= NMODES) i = 0;
    if (A(1)) wr32(A(1), modes[i][0]);
    if (A(2)) wr32(A(2), modes[i][1]);
    if (A(3)) wr32(A(3), 32);
    if (A(4)) wr32(A(4), display_hz());
    RET(0);
}
GHOOK(md_curmode, "__ZN10MacDisplay14GetCurrentModeERiS0_S0_S0_", 0) {
    if (A(0)) wr32(A(0), g_w);
    if (A(1)) wr32(A(1), g_h);
    if (A(2)) wr32(A(2), 32);
    if (A(3)) wr32(A(3), display_hz());
    RET(0);
}
GHOOK(md_depth, "__ZN10MacDisplay15GetCurrentDepthEv", 0) { RET(32); }
GHOOK(md_isfull, "__ZN10MacDisplay12IsFullscreenEv", 0) { RET(0); }
GHOOK(md_iswin, "__ZN10MacDisplay12IsWindowModeEv", 0) { RET(1); }
GHOOK(md_inwin, "__ZN10MacDisplay12InWindowModeEv", 0) { RET(1); }
GHOOK(md_mainwin, "__ZN10MacDisplay13GetMainWindowEv", 0) { RET(g_dummy_window); }
GHOOK(md_mainport, "__ZN10MacDisplay11GetMainPortEv", 0) { RET(g_dummy_window); }
GHOOK(md_devhandle, "__ZN10MacDisplay15GetDeviceHandleEv", 0) { RET(g_dummy_window); }
GHOOK(md_g2l, "__ZN10MacDisplay13GlobalToLocalER5Point", 0) { RET(0); }
GHOOK(md_l2g, "__ZN10MacDisplay13LocalToGlobalER5Point", 0) { RET(0); }
GHOOK(md_ptin, "__ZN10MacDisplay13PointInWindowE5Point", 0) {
    int v = (int16_t)(A(0) & 0xffff), h = (int16_t)(A(0) >> 16);
    RET(h >= 0 && v >= 0 && h < g_w && v < g_h);
}
GHOOK(md_center, "__ZN10MacDisplay19CenterRectInDisplayER7MacRect", 0) { RET(0); }

// ---------------------------------------------------------------------------
// GL strings (pointer into guest memory)
// ---------------------------------------------------------------------------
HOOK(glGetString, 0) {
    switch (A(0)) {
    case GL_VENDOR: RET(g_vendor);
    case GL_RENDERER: RET(g_renderer);
    case GL_EXTENSIONS: RET(g_ext);
    }
    static uint32_t ver, sl;
    if (A(0) == GL_VERSION) { if (!ver) ver = gstrdup((const char *)glGetString(GL_VERSION)); RET(ver); }
    if (A(0) == 0x8B8C) { if (!sl) sl = gstrdup((const char *)glGetString(0x8B8C)); RET(sl); }
    RET(0);
}

// ---------------------------------------------------------------------------
// MacTools: cursor + alerts
// ---------------------------------------------------------------------------
GHOOK(mt_hide, "__ZN8MacTools10HideCursorEh", 0) { g_want_hidden = 1; capture_mouse(); RET(0); }
GHOOK(mt_show, "__ZN8MacTools10ShowCursorEhPK5Point", 0) { g_want_hidden = 0; release_mouse(); show_cursor(1); RET(0); }
GHOOK(mt_cursid, "__ZN8MacTools11SetCursorIDEs", 0) { RET(0); }
GHOOK(mt_visible, "__ZN8MacTools15IsCursorVisibleEv", 0) { RET(!g_cursor_hidden); }

static void alert(const char *title, const char *msg) {
    LOG("ALERT: %s: %s\n", title ? title : "", msg ? msg : "");
}
static void alert_cf(uint32_t a, uint32_t b) {
    char *s1 = a ? cf_cstr((CFStringRef)cf_get(a)) : NULL;
    char *s2 = b ? cf_cstr((CFStringRef)cf_get(b)) : NULL;
    alert(s1, s2);
    free(s1); free(s2);
}
GHOOK(mt_alert1, "__ZN8MacTools12MessageAlertEPK10__CFStringS2_h", 0) { alert_cf(A(0), A(1)); RET(0); }
GHOOK(mt_alert2, "__ZN8MacTools12MessageAlertEPK10__CFStringh", 0) { alert_cf(A(0), 0); RET(0); }
GHOOK(mt_alert3, "__ZN8MacTools12MessageAlertEPKcS1_h", 0) { alert(S(0), S(1)); RET(0); }
GHOOK(mt_alertkey, "__ZN8MacTools19MessageAlertFromKeyEPK10__CFStringh", 0) { alert_cf(A(0), 0); RET(0); }
GHOOK(mt_q1, "__ZN8MacTools13QuestionAlertEPK10__CFStringS2_", 0) { alert_cf(A(0), A(1)); RET(0); }
GHOOK(mt_q2, "__ZN8MacTools13QuestionAlertEPKcS1_", 0) { alert(S(0), S(1)); RET(0); }

// ---------------------------------------------------------------------------
// console window -> stdout
// ---------------------------------------------------------------------------
GHOOK(con_create_win, "__Z19CreateConsoleWindowv", 0) { RET(0); }
GHOOK(con_create, "__Z17Sys_CreateConsoleP11HINSTANCE__", 0) { RET(0); }
GHOOK(con_show, "__Z15Sys_ShowConsoleii", 0) { RET(0); }
GHOOK(con_destroy, "__Z18Sys_DestroyConsolev", 0) { RET(0); }
GHOOK(con_input, "__Z16Sys_ConsoleInputv", 0) { RET(0); }
GHOOK(con_append, "__Z17Conbuf_AppendTextPKc", 0) { if (S(0)) { fputs(S(0), stdout); fflush(stdout); } RET(0); }

// ---------------------------------------------------------------------------
// sound: temporarily disabled (AIL_startup failure is a supported path: "Miles sound system
// initialization failed" and the game runs silent). TODO real CoreAudio bridge.
// ---------------------------------------------------------------------------
//GHOOK(ail_startup, "__Z11AIL_startupm", 0) { RET(0); }
HOOK(UpdateSystemActivity, 0) { RET(0); }
