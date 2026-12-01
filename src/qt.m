// QuickTime Movie Toolbox (32-bit only, gone on arm64) -> AVAudioPlayer, for CStreamSound
// (music / streamed sounds: main/sound/music/*.mp3). Also the minimal Memory Manager handles and
// QuickDraw port calls that open_stream touches.
//
// A "movie" is one AVAudioPlayer. Movie, Track, Media and MediaHandler are all the same guest
// handle (the game only ever uses track 1 / its media). Time base is milliseconds (timescale 1000).
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#import <AVFoundation/AVFoundation.h>
#include "emu.h"
#include "macglue.h"

#define HT_MOVIE 0x514d0000

static int qt_log = -1;
#define QLOG(...) do { if (qt_log < 0) qt_log = getenv("COD2_AUDIO_LOG") != NULL; \
                       if (qt_log) LOG("[qt] " __VA_ARGS__); } while (0)

@interface QTMovie : NSObject
@property(strong) AVAudioPlayer *player;
@property float rate;         // 0 = stopped
@property BOOL started;       // StartMovie / SetMovieRate(!=0) since last stop
@property float volume, pan;
@end
@implementation QTMovie
@end

static QTMovie *movie(Cpu *c, uint32_t h) {
    void *p = handle_get(h, HT_MOVIE);
    if (!p) emu_fatal(c, "qt: bad movie handle %08x", h);
    return (__bridge QTMovie *)p;
}
#define MOV(i) movie(c, A(i))

static void apply(QTMovie *m) {
    m.player.volume = m.volume;
    m.player.pan = m.pan;
}

// ---------------------------------------------------------------------------
// movie files: resRefNum -> path
// ---------------------------------------------------------------------------
#define MAXFILES 64
static char *files[MAXFILES];

HOOK(EnterMovies, 0) { RET(0); }
HOOK(ExitMovies, 0) { RET(0); }

// OSErr OpenMovieFile(const FSSpec *spec, short *resRefNum, SInt8 perm)
HOOK(OpenMovieFile, 0) {
    const char *path = fsspec_path(A(0));
    if (!path || access(path, R_OK) != 0) { QLOG("OpenMovieFile %s: not found\n", path ? path : "?"); RET(-43); }  // fnfErr
    for (int i = 1; i < MAXFILES; i++)
        if (!files[i]) {
            files[i] = strdup(path);
            wr16(A(1), (uint16_t)i);
            RET(0);
        }
    RET(-42);   // tmfoErr
}
HOOK(CloseMovieFile, 0) {
    int i = (int16_t)A(0);
    if (i > 0 && i < MAXFILES && files[i]) { free(files[i]); files[i] = NULL; }
    RET(0);
}
// OSErr NewMovieFromFile(Movie *out, short resRefNum, short *resId, StringPtr name, short flags, Boolean *changed)
HOOK(NewMovieFromFile, 0) {
    int i = (int16_t)A(1);
    wr32(A(0), 0);
    if (A(5)) wr8(A(5), 0);
    if (i <= 0 || i >= MAXFILES || !files[i]) RET(-43);
    NSURL *url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:files[i]]];
    NSError *err = nil;
    AVAudioPlayer *p = [[AVAudioPlayer alloc] initWithContentsOfURL:url error:&err];
    if (!p) {
        QLOG("NewMovieFromFile %s: %s\n", files[i], err.localizedDescription.UTF8String);
        RET(-2048);   // noMovieFound
    }
    [p prepareToPlay];
    QTMovie *m = [QTMovie new];
    m.player = p; m.volume = 1; m.pan = 0;
    uint32_t h = handle_new((__bridge_retained void *)m, HT_MOVIE);
    QLOG("NewMovieFromFile %s -> %08x (%.1fs, %lu ch, %.0f Hz)\n", files[i], h, p.duration,
         (unsigned long)p.format.channelCount, p.format.sampleRate);
    wr32(A(0), h);
    RET(0);
}
HOOK(DisposeMovie, 0) {
    if (!A(0)) RET(0);
    void *p = handle_get(A(0), HT_MOVIE);
    if (!p) RET(0);
    QTMovie *m = (__bridge_transfer QTMovie *)p;
    [m.player stop];
    handle_free(A(0));
    QLOG("DisposeMovie %08x\n", A(0));
    (void)m;
    RET(0);
}

// --- time (timescale 1000 = ms) ---
HOOK(GetMovieTimeScale, 0) { (void)MOV(0); RET(1000); }
HOOK(GetMovieDuration, 0) { RET((int32_t)(MOV(0).player.duration * 1000.0)); }
// TimeValue GetMovieTime(Movie, TimeRecord *out)  — TimeRecord { i64 value; i32 scale; ptr base; }
HOOK(GetMovieTime, 0) {
    int32_t t = (int32_t)(MOV(0).player.currentTime * 1000.0);
    if (A(1)) { wr32(A(1), (uint32_t)t); wr32(A(1) + 4, t < 0 ? ~0u : 0); wr32(A(1) + 8, 1000); wr32(A(1) + 12, 0); }
    RET(t);
}
HOOK(SetMovieTimeValue, 0) { MOV(0).player.currentTime = (int32_t)A(1) / 1000.0; RET(0); }
HOOK(GoToBeginningOfMovie, 0) { MOV(0).player.currentTime = 0; RET(0); }
HOOK(GetMoviePreferredRate, 0) { (void)MOV(0); RET(0x10000); }
HOOK(PrerollMovie, 0) { [MOV(0).player prepareToPlay]; RET(0); }

// --- transport ---
static void play(QTMovie *m, float rate) {
    m.rate = rate;
    if (rate <= 0) { [m.player pause]; m.started = NO; return; }
    if (rate != 1.0f) { m.player.enableRate = YES; m.player.rate = rate; }
    apply(m);
    [m.player play];
    m.started = YES;
}
HOOK(StartMovie, 0) { QTMovie *m = MOV(0); play(m, m.rate > 0 ? m.rate : 1.0f); RET(0); }
HOOK(StopMovie, 0) { QTMovie *m = MOV(0); [m.player pause]; m.started = NO; RET(0); }
// void SetMovieRate(Movie, Fixed rate)
HOOK(SetMovieRate, 0) { play(MOV(0), (int32_t)A(1) / 65536.0f); RET(0); }
// Boolean IsMovieDone(Movie): AVAudioPlayer stops by itself at the end
HOOK(IsMovieDone, 0) {
    QTMovie *m = MOV(0);
    BOOL done = !m.player.playing && (m.started || m.player.currentTime >= m.player.duration - 0.001);
    RET(done ? 1 : 0);
}
HOOK(MoviesTask, 0) { RET(0); }

// --- track / media (all alias the movie) ---
// Track GetMovieIndTrackType(Movie, long index, OSType type, long flags)
HOOK(GetMovieIndTrackType, 0) { (void)MOV(0); RET(A(1) == 1 ? A(0) : 0); }
HOOK(GetTrackMedia, 0) { RET(A(0)); }
HOOK(GetMediaHandler, 0) { RET(A(0)); }
// void SetTrackVolume(Track, short volume)  8.8 fixed, 0x100 = full
HOOK(SetTrackVolume, 0) { if (!A(0)) RET(0); QTMovie *m = MOV(0); m.volume = (int16_t)A(1) / 256.0f; apply(m); RET(0); }
// ComponentResult MediaSetSoundBalance(MediaHandler, short balance)  -128 (left) .. 128 (right)
HOOK(MediaSetSoundBalance, 0) { if (!A(0)) RET(0); QTMovie *m = MOV(0); m.pan = (int16_t)A(1) / 128.0f; apply(m); RET(0); }
HOOK(SetMovieVolume, 0) { QTMovie *m = MOV(0); m.volume = (int16_t)A(1) / 256.0f; apply(m); RET(0); }

// ---------------------------------------------------------------------------
// Memory Manager handles: Handle -> [u32 masterPtr] [u32 size] ; data block separate
// ---------------------------------------------------------------------------
static uint32_t data_alloc(uint32_t n) { return gmalloc(n ? n : 1); }
HOOK(NewHandle, 0) {
    uint32_t h = gmalloc(8);
    if (!h) RET(0);
    wr32(h, data_alloc(A(0)));
    wr32(h + 4, A(0));
    RET(h);
}
HOOK(NewHandleClear, 0) {
    uint32_t h = gmalloc(8);
    if (!h) RET(0);
    uint32_t d = data_alloc(A(0));
    memset(GP(d), 0, A(0));
    wr32(h, d);
    wr32(h + 4, A(0));
    RET(h);
}
HOOK(GetHandleSize, 0) { RET(A(0) ? rd32(A(0) + 4) : 0); }
HOOK(SetHandleSize, 0) {
    uint32_t h = A(0), n = A(1), old = rd32(h + 4);
    uint32_t d = data_alloc(n);
    memcpy(GP(d), GP(rd32(h)), old < n ? old : n);
    gfree(rd32(h));
    wr32(h, d);
    wr32(h + 4, n);
    RET(0);
}
HOOK(DisposeHandle, 0) {
    if (A(0)) { gfree(rd32(A(0))); gfree(A(0)); }
    RET(0);
}
HOOK(HLock, 0) { RET(0); }
HOOK(HUnlock, 0) { RET(0); }

// OSErr GetMediaSampleDescription(Media, long index, SampleDescriptionHandle h)
// SoundDescription (native-endian as returned by the API): descSize@0 dataFormat@4 ... version@16
// numChannels@0x18 sampleSize@0x1a compressionID@0x1c packetSize@0x1e sampleRate(Fixed)@0x20
HOOK(GetMediaSampleDescription, 0) {
    QTMovie *m = MOV(0);
    uint32_t h = A(2);
    if (!h) RET(0);
    const uint32_t sz = 36;
    if (rd32(h + 4) < sz) {
        uint32_t d = data_alloc(sz);
        gfree(rd32(h));
        wr32(h, d);
        wr32(h + 4, sz);
    }
    uint32_t d = rd32(h);
    memset(GP(d), 0, sz);
    wr32(d, sz);
    wr32(d + 4, 0x2e6d7033);   // '.mp3'
    wr16(d + 0x18, (uint16_t)m.player.format.channelCount);
    wr16(d + 0x1a, 16);
    uint32_t rate = (uint32_t)m.player.format.sampleRate;
    wr32(d + 0x20, rate > 0xffff ? 0xffff0000u : rate << 16);
    RET(0);
}

// ---------------------------------------------------------------------------
// QuickDraw ports: the movie is never drawn; keep StPortState happy
// ---------------------------------------------------------------------------
static uint32_t g_port = 0x7f00;   // opaque nonzero token
HOOK(GetPort, 0) { if (A(0)) wr32(A(0), g_port); RET(0); }
HOOK(SetPort, 0) { if (A(0)) g_port = A(0); RET(0); }
HOOK(SetPortWindowPort, 0) { RET(0); }
