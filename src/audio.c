// CoreAudio bridge: Component Manager, AUGraph, AudioUnit, AudioConverter, AudioDevice/Hardware.
//
// The game's Miles replacement (CSoundEngine / CSampleSound) builds a 3D Mixer -> DefaultOutput
// AUGraph and feeds each mixer input from a guest render callback that pulls PCM through an
// AudioConverter (whose input proc is guest code too). The legacy AU3DMixer and AUGraph still
// exist on current macOS, so we drive the real host objects and translate only:
//   - opaque refs (Component, AudioUnit, AUGraph, AudioConverterRef) -> guest handles
//   - callbacks (render callback, render notify, converter input proc) -> host trampolines that
//     run the guest function on a per-host-thread guest Cpu (CoreAudio's IO thread)
//   - AudioBufferList (u32 count + {u32 ch, u32 size, ptr data}[]) whose data pointer is 32-bit
// Everything else (ASBD, AudioTimeStamp, scalar/float properties) is byte-identical.
#include "emu.h"
#include <AudioToolbox/AudioToolbox.h>
#include <CoreAudio/CoreAudio.h>
#include <pthread.h>
#include <dispatch/dispatch.h>

#pragma clang diagnostic ignored "-Wdeprecated-declarations"

void guest_thread_attach(void);

#define HT_COMP  0x41430000   // AudioComponent
#define HT_AU    0x41550000   // AudioComponentInstance / AudioUnit
#define HT_GRAPH 0x41470000
#define HT_CONV  0x41430100

static int audio_log = -1;
#define ALOG(...) do { if (audio_log < 0) audio_log = getenv("COD2_AUDIO_LOG") != NULL; \
                       if (audio_log) LOG("[audio] " __VA_ARGS__); } while (0)

// ---------------------------------------------------------------------------
// handle <-> host object maps (stable: the same host object always maps to the same handle)
// ---------------------------------------------------------------------------
#define MAXOBJ 512
static struct { void *host; uint32_t h; int type; } objs[MAXOBJ];
static int nobjs;
static pthread_mutex_t obj_lock = PTHREAD_MUTEX_INITIALIZER;

static uint32_t to_guest(void *host, int type) {
    if (!host) return 0;
    pthread_mutex_lock(&obj_lock);
    for (int i = 0; i < nobjs; i++)
        if (objs[i].host == host && objs[i].type == type) { uint32_t h = objs[i].h; pthread_mutex_unlock(&obj_lock); return h; }
    if (nobjs == MAXOBJ) { pthread_mutex_unlock(&obj_lock); LOG("audio: too many objects\n"); abort(); }
    uint32_t h = handle_new(host, type);
    objs[nobjs].host = host; objs[nobjs].h = h; objs[nobjs].type = type; nobjs++;
    pthread_mutex_unlock(&obj_lock);
    return h;
}
static void forget(uint32_t h) {
    pthread_mutex_lock(&obj_lock);
    for (int i = 0; i < nobjs; i++)
        if (objs[i].h == h) { objs[i] = objs[--nobjs]; break; }
    pthread_mutex_unlock(&obj_lock);
    handle_free(h);
}
static void *obj(Cpu *c, uint32_t h, int type) {
    if (!h) return NULL;
    void *p = handle_get(h, type);
    if (!p) emu_fatal(c, "audio: bad handle %08x (type %08x)", h, type);
    return p;
}
#define AU(i)    ((AudioUnit)obj(c, A(i), HT_AU))
#define GRAPH(i) ((AUGraph)obj(c, A(i), HT_GRAPH))
#define CONV(i)  ((AudioConverterRef)obj(c, A(i), HT_CONV))

static float argfloat(Cpu *c, int i) { uint32_t v = A(i); float f; memcpy(&f, &v, 4); return f; }
static void wrfloat(uint32_t g, float f) { uint32_t v; memcpy(&v, &f, 4); wr32(g, v); }
static const char *fcc(uint32_t v, char *b) { for (int i = 0; i < 4; i++) { char ch = (char)(v >> (24 - 8 * i)); b[i] = ch >= 32 && ch < 127 ? ch : '?'; } b[4] = 0; return b; }

// ---------------------------------------------------------------------------
// guest execution on CoreAudio threads
// ---------------------------------------------------------------------------
// CoreAudio invokes callbacks on a changing set of realtime threads (HAL IO thread, AudioDSP
// workers). Running Unicorn on arbitrary new threads breaks its cached Apple-Silicon JIT
// write-protect state (SIGBUS writing the code buffer), so guest code never runs on a foreign
// thread: a call from a thread without a guest Cpu is handed to one dedicated audio worker thread
// (which owns a single Cpu) and the caller waits. Calls on a thread that already has a Cpu (the
// worker itself, nested converter callbacks, the game's own threads) run directly.
typedef struct { uint32_t fn; int n; uint32_t a[8]; uint64_t r; } GuestReq;
static pthread_mutex_t req_lock = PTHREAD_MUTEX_INITIALIZER;
static dispatch_semaphore_t req_go, req_done;
static GuestReq *req_cur;

static void *audio_worker(void *arg) {
    (void)arg;
    pthread_setname_np("cod2 audio guest");
    const uint32_t ssz = 1u << 20;
    uint32_t lo = gmalloc(ssz);
    cur_cpu = cpu_new(lo, (lo + ssz) & ~15u);
    guest_thread_attach();
    ALOG("audio worker thread is guest cpu %d\n", cur_cpu->tid);
    for (;;) {
        dispatch_semaphore_wait(req_go, DISPATCH_TIME_FOREVER);
        req_cur->r = guest_call64(cur_cpu, req_cur->fn, req_cur->n, req_cur->a);
        dispatch_semaphore_signal(req_done);
    }
    return NULL;
}
static void audio_worker_start(void) {
    req_go = dispatch_semaphore_create(0);
    req_done = dispatch_semaphore_create(0);
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_set_qos_class_np(&at, QOS_CLASS_USER_INTERACTIVE, 0);
    pthread_t t;
    pthread_create(&t, &at, audio_worker, NULL);
    pthread_attr_destroy(&at);
}
static uint32_t audio_call(uint32_t fn, int n, const uint32_t *a) {
    if (cur_cpu) return (uint32_t)guest_call(cur_cpu, fn, n, a);
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, audio_worker_start);
    GuestReq q = { fn, n, { 0 }, 0 };
    memcpy(q.a, a, sizeof(uint32_t) * (size_t)n);
    pthread_mutex_lock(&req_lock);
    req_cur = &q;
    dispatch_semaphore_signal(req_go);
    dispatch_semaphore_wait(req_done, DISPATCH_TIME_FOREVER);
    pthread_mutex_unlock(&req_lock);
    return (uint32_t)q.r;
}

// per-thread guest scratch for callback arguments, grown on demand (guest heap)
typedef struct { uint32_t g, size; } Scratch;
static __thread Scratch scr[4];
static uint32_t scratch(int slot, uint32_t n) {
    Scratch *s = &scr[slot];
    if (s->size < n) {
        uint32_t sz = n < 256 ? 256 : n;
        uint32_t g = gmalloc(sz);
        if (!g) { LOG("audio: guest scratch alloc %u failed\n", sz); abort(); }
        s->g = g; s->size = sz;   // the old block is leaked deliberately: a guest may still point into it
    }
    return s->g;
}

// guest AudioBufferList: u32 mNumberBuffers; { u32 mNumberChannels; u32 mDataByteSize; u32 mData; }[]
static uint32_t abl_size(uint32_t n) { return 4 + 12 * n; }

// host ABL -> guest ABL (copying sample data into guest buffers at `gdata`, if host data present)
static void abl_to_guest(const AudioBufferList *h, uint32_t g, uint32_t gdata) {
    wr32(g, h->mNumberBuffers);
    for (uint32_t i = 0; i < h->mNumberBuffers; i++) {
        const AudioBuffer *b = &h->mBuffers[i];
        uint32_t e = g + 4 + 12 * i;
        wr32(e, b->mNumberChannels);
        wr32(e + 4, b->mDataByteSize);
        if (b->mData) {
            memcpy(GP(gdata), b->mData, b->mDataByteSize);
            wr32(e + 8, gdata);
            gdata += (b->mDataByteSize + 15) & ~15u;
        } else {
            wr32(e + 8, 0);
        }
    }
}
// guest ABL -> host ABL after a callback. If the host supplied a buffer, copy the guest's
// output into it (unless the guest wrote in place); else point at the guest's buffer.
static void abl_from_guest(AudioBufferList *h, uint32_t g) {
    uint32_t n = rd32(g);
    if (n > h->mNumberBuffers) n = h->mNumberBuffers;
    for (uint32_t i = 0; i < n; i++) {
        AudioBuffer *b = &h->mBuffers[i];
        uint32_t e = g + 4 + 12 * i;
        uint32_t size = rd32(e + 4), data = rd32(e + 8);
        b->mNumberChannels = rd32(e);
        if (b->mData) {
            if (data && GP(data) != b->mData) memcpy(b->mData, GP(data), size < b->mDataByteSize ? size : b->mDataByteSize);
            if (size < b->mDataByteSize) b->mDataByteSize = size;
        } else {
            b->mData = data ? GP(data) : NULL;
            b->mDataByteSize = size;
        }
    }
}
static uint32_t abl_data_bytes(const AudioBufferList *h) {
    uint32_t t = 0;
    for (uint32_t i = 0; i < h->mNumberBuffers; i++) if (h->mBuffers[i].mData) t += (h->mBuffers[i].mDataByteSize + 15) & ~15u;
    return t;
}
// guest ABL (guest data pointers) -> freshly allocated host ABL pointing into guest memory
static AudioBufferList *abl_guest_view(uint32_t g) {
    uint32_t n = rd32(g);
    AudioBufferList *h = malloc(offsetof(AudioBufferList, mBuffers) + sizeof(AudioBuffer) * (n ? n : 1));
    h->mNumberBuffers = n;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t e = g + 4 + 12 * i;
        h->mBuffers[i].mNumberChannels = rd32(e);
        h->mBuffers[i].mDataByteSize = rd32(e + 4);
        h->mBuffers[i].mData = rd32(e + 8) ? GP(rd32(e + 8)) : NULL;
    }
    return h;
}
static void abl_guest_writeback(const AudioBufferList *h, uint32_t g) {
    for (uint32_t i = 0; i < h->mNumberBuffers; i++) {
        uint32_t e = g + 4 + 12 * i;
        wr32(e, h->mBuffers[i].mNumberChannels);
        wr32(e + 4, h->mBuffers[i].mDataByteSize);
        // mData stays a guest pointer (a converter writing elsewhere would be a host pointer we can't express)
    }
}

// render callback / render notify: OSStatus fn(refCon, flags*, ts*, bus, frames, ABL*)
typedef struct Tramp { uint32_t fn, refcon; void *unit; struct Tramp *next; } Tramp;
static Tramp *notifies;
static pthread_mutex_t tramp_lock = PTHREAD_MUTEX_INITIALIZER;

static OSStatus render_tramp(void *ref, AudioUnitRenderActionFlags *flags, const AudioTimeStamp *ts,
                             UInt32 bus, UInt32 frames, AudioBufferList *io) {
    Tramp *t = ref;
    Cpu *c = cur_cpu; (void)c;   // NULL on a foreign CoreAudio thread
    uint32_t nb = io ? io->mNumberBuffers : 0;
    uint32_t base = scratch(0, 16 + sizeof(AudioTimeStamp) + abl_size(nb) + (io ? abl_data_bytes(io) : 0) + 64);
    uint32_t gflags = base, gts = base + 16, gabl = gts + sizeof(AudioTimeStamp);
    uint32_t gdata = (gabl + abl_size(nb) + 15) & ~15u;
    wr32(gflags, *flags);
    memcpy(GP(gts), ts, sizeof *ts);
    if (io) abl_to_guest(io, gabl, gdata);
    uint32_t a[6] = { t->refcon, gflags, gts, bus, frames, io ? gabl : 0 };
    OSStatus r = (OSStatus)audio_call(t->fn, 6, a);
    *flags = rd32(gflags);
    if (io) abl_from_guest(io, gabl);
    return r;
}

// converter input proc: OSStatus fn(conv, u32 *ioPackets, ABL *io, ASPD **outDesc, userData)
typedef struct { uint32_t conv, fn, user; } ConvCtx;
static OSStatus conv_input_tramp(AudioConverterRef conv, UInt32 *packets, AudioBufferList *io,
                                 AudioStreamPacketDescription **desc, void *ref) {
    (void)conv;
    ConvCtx *x = ref;
    Cpu *c = cur_cpu; (void)c;   // NULL on a foreign CoreAudio thread
    uint32_t nb = io->mNumberBuffers;
    uint32_t base = scratch(1, 16 + abl_size(nb));
    uint32_t gpk = base, gdesc = base + 4, gabl = base + 8;
    wr32(gpk, *packets);
    wr32(gdesc, 0);
    wr32(gabl, nb);
    for (uint32_t i = 0; i < nb; i++) {     // input buffers are supplied by the proc
        wr32(gabl + 4 + 12 * i, io->mBuffers[i].mNumberChannels);
        wr32(gabl + 8 + 12 * i, 0);
        wr32(gabl + 12 + 12 * i, 0);
    }
    uint32_t a[5] = { x->conv, gpk, gabl, desc ? gdesc : 0, x->user };
    OSStatus r = (OSStatus)audio_call(x->fn, 5, a);
    *packets = rd32(gpk);
    for (uint32_t i = 0; i < nb && i < rd32(gabl); i++) {
        uint32_t e = gabl + 4 + 12 * i;
        io->mBuffers[i].mNumberChannels = rd32(e);
        io->mBuffers[i].mDataByteSize = rd32(e + 4);
        io->mBuffers[i].mData = rd32(e + 8) ? GP(rd32(e + 8)) : NULL;
    }
    if (desc) {
        *desc = NULL;
        if (rd32(gdesc)) emu_fatal(c, "audio: converter input proc returned packet descriptions (VBR input unsupported)");
    }
    return r;
}

// ---------------------------------------------------------------------------
// Component Manager (Carbon) -> AudioComponent
// ---------------------------------------------------------------------------
// ComponentDescription == AudioComponentDescription (5 x u32)
HOOK(FindNextComponent, 0) {
    AudioComponentDescription d;
    memcpy(&d, P(1), sizeof d);
    AudioComponent prev = A(0) ? obj(c, A(0), HT_COMP) : NULL;
    AudioComponent comp = AudioComponentFindNext(prev, &d);
    char b1[5], b2[5];
    ALOG("FindNextComponent %s/%s -> %p\n", fcc(d.componentType, b1), fcc(d.componentSubType, b2), (void *)comp);
    RET(to_guest(comp, HT_COMP));
}
HOOK(OpenComponent, 0) {
    AudioComponentInstance u = NULL;
    OSStatus r = AudioComponentInstanceNew(obj(c, A(0), HT_COMP), &u);
    RET(r ? 0 : to_guest(u, HT_AU));
}
// OSErr OpenAComponent(Component, ComponentInstance *out)
HOOK(OpenAComponent, 0) {
    AudioComponentInstance u = NULL;
    OSStatus r = AudioComponentInstanceNew(obj(c, A(0), HT_COMP), &u);
    wr32(A(1), r ? 0 : to_guest(u, HT_AU));
    ALOG("OpenAComponent -> %d\n", (int)r);
    RET(r);
}
HOOK(GetComponentVersion, 0) {
    AudioComponentInstance u = AU(0);
    UInt32 v = 0;
    AudioComponentGetVersion(AudioComponentInstanceGetComponent(u), &v);
    RET(v);
}
HOOK(CloseComponent, 0) {
    AudioComponentInstance u = AU(0);
    forget(A(0));
    RET(AudioComponentInstanceDispose(u));
}

// ---------------------------------------------------------------------------
// AUGraph (old 10.4-era signatures)
// ---------------------------------------------------------------------------
HOOK(NewAUGraph, 0) {
    AUGraph g = NULL;
    OSStatus r = NewAUGraph(&g);
    wr32(A(0), r ? 0 : to_guest(g, HT_GRAPH));
    RET(r);
}
HOOK(DisposeAUGraph, 0) { AUGraph g = GRAPH(0); forget(A(0)); RET(DisposeAUGraph(g)); }
// AUGraphNewNode(graph, const ComponentDescription*, UInt32 classDataSize, const void *classData, AUNode *out)
HOOK(AUGraphNewNode, 0) {
    AudioComponentDescription d;
    memcpy(&d, P(1), sizeof d);
    AUNode n = 0;
    OSStatus r = AUGraphAddNode(GRAPH(0), &d, &n);
    if (A(4)) wr32(A(4), (uint32_t)n);
    RET(r);
}
// AUGraphGetNodeInfo(graph, node, ComponentDescription *outDesc, UInt32 *outClassDataSize, void **outClassData, AudioUnit *outAU)
HOOK(AUGraphGetNodeInfo, 0) {
    AudioComponentDescription d;
    AudioUnit u = NULL;
    OSStatus r = AUGraphNodeInfo(GRAPH(0), (AUNode)A(1), &d, &u);
    if (!r) {
        if (A(2)) memcpy(P(2), &d, sizeof d);
        if (A(3)) wr32(A(3), 0);
        if (A(4)) wr32(A(4), 0);
        if (A(5)) wr32(A(5), to_guest(u, HT_AU));
    }
    RET(r);
}
HOOK(AUGraphOpen, 0) { RET(AUGraphOpen(GRAPH(0))); }
HOOK(AUGraphInitialize, 0) { RET(AUGraphInitialize(GRAPH(0))); }
HOOK(AUGraphUpdate, 0) {
    Boolean upd = 0;
    OSStatus r = AUGraphUpdate(GRAPH(0), A(1) ? &upd : NULL);
    if (A(1)) *(uint8_t *)P(1) = upd;
    RET(r);
}
HOOK(AUGraphStart, 0) { RET(AUGraphStart(GRAPH(0))); }
HOOK(AUGraphStop, 0) { RET(AUGraphStop(GRAPH(0))); }
HOOK(AUGraphConnectNodeInput, 0) { RET(AUGraphConnectNodeInput(GRAPH(0), (AUNode)A(1), A(2), (AUNode)A(3), A(4))); }
HOOK(AUGraphGetCPULoad, 0) {
    Float32 f = 0;
    OSStatus r = AUGraphGetCPULoad(GRAPH(0), &f);
    if (A(1)) wrfloat(A(1), f);
    RET(r);
}

// ---------------------------------------------------------------------------
// AudioUnit
// ---------------------------------------------------------------------------
static int prop_has_pointers(uint32_t id) {
    switch (id) {
    case kAudioUnitProperty_ClassInfo: case kAudioUnitProperty_MakeConnection: case kAudioUnitProperty_SetRenderCallback:
    case kAudioUnitProperty_FactoryPresets: case kAudioUnitProperty_HostCallbacks: case kAudioUnitProperty_ContextName:
    case kAudioUnitProperty_ParameterInfo: case kAudioUnitProperty_ParameterValueStrings: case kAudioUnitProperty_CocoaUI:
    case kAudioUnitProperty_PresentPreset: case kAudioUnitProperty_ElementName:
    case kAudioOutputUnitProperty_SetInputCallback:
        return 1;
    }
    return 0;
}

// AudioUnitSetProperty(unit, id, scope, element, const void *data, UInt32 size)
HOOK(AudioUnitSetProperty, 0) {
    AudioUnit u = AU(0);
    uint32_t id = A(1), scope = A(2), el = A(3), gdata = A(4), size = A(5);
    ALOG("SetProperty %u scope %u el %u size %u\n", id, scope, el, size);
    if (id == kAudioUnitProperty_SetRenderCallback || id == kAudioOutputUnitProperty_SetInputCallback) {
        // guest AURenderCallbackStruct { u32 proc; u32 refcon; }
        AURenderCallbackStruct cb = { NULL, NULL };
        if (gdata && rd32(gdata)) {
            Tramp *t = calloc(1, sizeof *t);       // small leak per (re)assignment; fine
            t->fn = rd32(gdata); t->refcon = rd32(gdata + 4); t->unit = u;
            cb.inputProc = render_tramp;
            cb.inputProcRefCon = t;
        }
        RET(AudioUnitSetProperty(u, id, scope, el, &cb, sizeof cb));
    }
    if (prop_has_pointers(id)) emu_fatal(c, "audio: AudioUnitSetProperty %u carries pointers", id);
    OSStatus r = AudioUnitSetProperty(u, id, scope, el, gdata ? GP(gdata) : NULL, size);
    if (r && id == kAudioUnitProperty_AudioChannelLayout && gdata) {
        // The modern 3D mixer rejects some layouts the 10.4 one accepted (e.g. the device's
        // preferred layout given as channel descriptions). The mixer's output layout only steers
        // its panning; fall back to a layout tag matching the stream's channel count.
        AudioChannelLayout *l = GP(gdata);
        AudioStreamBasicDescription f; UInt32 fs = sizeof f;
        AudioUnitGetProperty(u, kAudioUnitProperty_StreamFormat, scope, el, &f, &fs);
        ALOG("  layout tag %08x bitmap %08x ndesc %u rejected (%d); stream has %u ch\n",
             (unsigned)l->mChannelLayoutTag, (unsigned)l->mChannelBitmap, (unsigned)l->mNumberChannelDescriptions, (int)r,
             (unsigned)f.mChannelsPerFrame);
        AudioChannelLayout fb = { 0 };
        switch (f.mChannelsPerFrame) {
        case 4: fb.mChannelLayoutTag = kAudioChannelLayoutTag_AudioUnit_4; break;
        case 5: fb.mChannelLayoutTag = kAudioChannelLayoutTag_AudioUnit_5_0; break;
        case 6: fb.mChannelLayoutTag = kAudioChannelLayoutTag_AudioUnit_5_1; break;
        default: fb.mChannelLayoutTag = kAudioChannelLayoutTag_Stereo; break;
        }
        r = AudioUnitSetProperty(u, id, scope, el, &fb, sizeof fb);
        ALOG("  fallback tag %08x -> %d\n", (unsigned)fb.mChannelLayoutTag, (int)r);
        if (r) r = 0;   // keep the default layout rather than abort sound init
    }
    RET(r);
}
// AudioUnitGetProperty(unit, id, scope, element, void *outData, UInt32 *ioSize)
HOOK(AudioUnitGetProperty, 0) {
    AudioUnit u = AU(0);
    uint32_t id = A(1), scope = A(2), el = A(3);
    if (prop_has_pointers(id)) emu_fatal(c, "audio: AudioUnitGetProperty %u carries pointers", id);
    UInt32 size = A(5) ? rd32(A(5)) : 0;
    OSStatus r = AudioUnitGetProperty(u, id, scope, el, A(4) ? P(4) : NULL, &size);
    if (A(5)) wr32(A(5), size);
    ALOG("GetProperty %u scope %u el %u -> %d size %u\n", id, scope, el, (int)r, size);
    RET(r);
}
// AudioUnitSetParameter(unit, id, scope, element, Float32 value, UInt32 bufferOffset)
HOOK(AudioUnitSetParameter, 0) { RET(AudioUnitSetParameter(AU(0), A(1), A(2), A(3), argfloat(c, 4), A(5))); }
HOOK(AudioUnitInitialize, 0) { RET(AudioUnitInitialize(AU(0))); }
HOOK(AudioUnitUninitialize, 0) { RET(AudioUnitUninitialize(AU(0))); }
HOOK(AudioOutputUnitStart, 0) { RET(AudioOutputUnitStart(AU(0))); }
HOOK(AudioOutputUnitStop, 0) { RET(AudioOutputUnitStop(AU(0))); }

HOOK(AudioUnitAddRenderNotify, 0) {
    AudioUnit u = AU(0);
    Tramp *t = calloc(1, sizeof *t);
    t->fn = A(1); t->refcon = A(2); t->unit = u;
    pthread_mutex_lock(&tramp_lock);
    t->next = notifies; notifies = t;
    pthread_mutex_unlock(&tramp_lock);
    RET(AudioUnitAddRenderNotify(u, render_tramp, t));
}
HOOK(AudioUnitRemoveRenderNotify, 0) {
    AudioUnit u = AU(0);
    pthread_mutex_lock(&tramp_lock);
    Tramp **pp = &notifies, *t = NULL;
    for (; *pp; pp = &(*pp)->next)
        if ((*pp)->unit == u && (*pp)->fn == A(1) && (*pp)->refcon == A(2)) { t = *pp; *pp = t->next; break; }
    pthread_mutex_unlock(&tramp_lock);
    if (!t) RET(kAudio_ParamError);
    // RemoveRenderNotify is called from inside the notify itself (CSampleSound::RenderNotifyProc),
    // so the trampoline context is never freed: CoreAudio may still be iterating its notify list.
    RET(AudioUnitRemoveRenderNotify(u, render_tramp, t));
}
// AudioUnitRender(unit, flags*, ts*, bus, frames, ABL*) — guest buffers are guest memory
HOOK(AudioUnitRender, 0) {
    AudioUnitRenderActionFlags fl = A(1) ? rd32(A(1)) : 0;
    AudioBufferList *h = abl_guest_view(A(5));
    OSStatus r = AudioUnitRender(AU(0), &fl, (const AudioTimeStamp *)P(2), A(3), A(4), h);
    if (A(1)) wr32(A(1), fl);
    abl_guest_writeback(h, A(5));
    free(h);
    RET(r);
}

// ---------------------------------------------------------------------------
// AudioConverter
// ---------------------------------------------------------------------------
HOOK(AudioConverterNew, 0) {
    AudioConverterRef conv = NULL;
    OSStatus r = AudioConverterNew((const AudioStreamBasicDescription *)P(0), (const AudioStreamBasicDescription *)P(1), &conv);
    wr32(A(2), r ? 0 : to_guest(conv, HT_CONV));
    RET(r);
}
HOOK(AudioConverterDispose, 0) { AudioConverterRef conv = CONV(0); forget(A(0)); RET(AudioConverterDispose(conv)); }
HOOK(AudioConverterReset, 0) { RET(AudioConverterReset(CONV(0))); }
// The legacy AudioConverterFillBuffer std::terminate()s inside current AudioToolbox, so it is
// emulated with FillComplexBuffer for interleaved (single-buffer) PCM. The legacy input proc,
// OSStatus fn(conv, UInt32 *ioDataSize, void **outData, void *userData), supplies raw bytes.
typedef struct { uint32_t conv, fn, user, in_bpp, in_ch; } FillCtx;
static OSStatus conv_fill_tramp(AudioConverterRef conv, UInt32 *packets, AudioBufferList *io,
                                AudioStreamPacketDescription **desc, void *ref) {
    (void)conv;
    FillCtx *x = ref;
    Cpu *c = cur_cpu; (void)c;   // NULL on a foreign CoreAudio thread
    uint32_t base = scratch(2, 16);
    wr32(base, *packets * x->in_bpp);
    wr32(base + 4, 0);
    uint32_t a[4] = { x->conv, base, base + 4, x->user };
    OSStatus r = (OSStatus)audio_call(x->fn, 4, a);
    uint32_t size = rd32(base), data = rd32(base + 4);
    if (!data) size = 0;
    io->mNumberBuffers = 1;
    io->mBuffers[0].mNumberChannels = x->in_ch;
    io->mBuffers[0].mDataByteSize = size;
    io->mBuffers[0].mData = data ? GP(data) : NULL;
    *packets = size / x->in_bpp;
    if (desc) *desc = NULL;
    return r;
}
// AudioConverterFillBuffer(conv, proc, userData, UInt32 *ioOutputDataSize, void *outData)
HOOK(AudioConverterFillBuffer, 0) {
    AudioConverterRef conv = CONV(0);
    AudioStreamBasicDescription in, out;
    UInt32 s1 = sizeof in, s2 = sizeof out;
    AudioConverterGetProperty(conv, kAudioConverterCurrentInputStreamDescription, &s1, &in);
    AudioConverterGetProperty(conv, kAudioConverterCurrentOutputStreamDescription, &s2, &out);
    if (in.mFormatID != kAudioFormatLinearPCM || out.mFormatID != kAudioFormatLinearPCM ||
        (in.mFormatFlags & kAudioFormatFlagIsNonInterleaved) || (out.mFormatFlags & kAudioFormatFlagIsNonInterleaved) ||
        !in.mBytesPerPacket || !out.mBytesPerPacket)
        emu_fatal(c, "audio: AudioConverterFillBuffer on non-interleaved-PCM converter");
    FillCtx x = { A(0), A(1), A(2), in.mBytesPerPacket, in.mChannelsPerFrame };
    UInt32 sz = rd32(A(3));
    UInt32 pk = sz / out.mBytesPerPacket;
    AudioBufferList abl = { 1, { { out.mChannelsPerFrame, pk * out.mBytesPerPacket, P(4) } } };
    OSStatus r = AudioConverterFillComplexBuffer(conv, conv_fill_tramp, &x, &pk, &abl, NULL);
    wr32(A(3), pk * out.mBytesPerPacket);
    RET(r);
}
// AudioConverterFillComplexBuffer(conv, proc, userData, u32 *ioPackets, ABL *out, ASPD *outDesc)
HOOK(AudioConverterFillComplexBuffer, 0) {
    if (A(5)) emu_fatal(c, "audio: FillComplexBuffer with packet descriptions");
    ConvCtx x = { A(0), A(1), A(2) };
    UInt32 pk = rd32(A(3));
    AudioBufferList *h = abl_guest_view(A(4));
    OSStatus r = AudioConverterFillComplexBuffer(CONV(0), conv_input_tramp, &x, &pk, h, NULL);
    wr32(A(3), pk);
    abl_guest_writeback(h, A(4));
    free(h);
    RET(r);
}

// ---------------------------------------------------------------------------
// AudioHardware / AudioDevice (pre-10.5 API) -> AudioObject
// ---------------------------------------------------------------------------
static int devprop_ok(uint32_t id) {
    switch (id) {   // properties whose data is plain bytes (no CFStringRef / pointers)
    case kAudioHardwarePropertyDefaultOutputDevice: case kAudioHardwarePropertyDefaultInputDevice:
    case kAudioHardwarePropertyDevices: case kAudioDevicePropertyDeviceName: case kAudioDevicePropertyBufferFrameSize:
    case kAudioDevicePropertyBufferFrameSizeRange: case kAudioDevicePropertyNominalSampleRate:
    case kAudioDevicePropertyStreamFormat: case kAudioDevicePropertyVolumeScalar: case kAudioDevicePropertyMute:
    case kAudioDevicePropertyStreamConfiguration: case kAudioDevicePropertyDeviceIsAlive: case kAudioDevicePropertySafetyOffset:
    case kAudioDevicePropertyLatency: case kAudioDevicePropertyDeviceManufacturer: case kAudioDevicePropertyPreferredChannelsForStereo:
    case kAudioDevicePropertyPreferredChannelLayout:   // AudioChannelLayout: no pointers
        return 1;
    }
    return 0;
}
static AudioObjectPropertyAddress devaddr(uint32_t id, uint32_t ch, int input) {
    AudioObjectPropertyAddress a = { id, input ? kAudioDevicePropertyScopeInput : kAudioDevicePropertyScopeOutput, ch };
    return a;
}
// AudioHardwareGetProperty(id, UInt32 *ioSize, void *data)
HOOK(AudioHardwareGetProperty, 0) {
    uint32_t id = A(0);
    char b[5];
    if (!devprop_ok(id)) emu_fatal(c, "audio: AudioHardwareGetProperty '%s'", fcc(id, b));
    AudioObjectPropertyAddress a = { id, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain };
    UInt32 size = rd32(A(1));
    OSStatus r = AudioObjectGetPropertyData(kAudioObjectSystemObject, &a, 0, NULL, &size, P(2));
    wr32(A(1), size);
    RET(r);
}
// AudioDeviceGetProperty(dev, ch, Boolean isInput, id, UInt32 *ioSize, void *data)
HOOK(AudioDeviceGetProperty, 0) {
    uint32_t id = A(3);
    char b[5];
    if (!devprop_ok(id)) emu_fatal(c, "audio: AudioDeviceGetProperty '%s'", fcc(id, b));
    AudioObjectPropertyAddress a = devaddr(id, A(1), A(2) & 0xff);
    UInt32 size = rd32(A(4));
    OSStatus r = AudioObjectGetPropertyData(A(0), &a, 0, NULL, &size, P(5));
    wr32(A(4), size);
    ALOG("AudioDeviceGetProperty %s -> %d\n", fcc(id, b), (int)r);
    RET(r);
}
// AudioDeviceGetPropertyInfo(dev, ch, isInput, id, UInt32 *outSize, Boolean *outWritable)
HOOK(AudioDeviceGetPropertyInfo, 0) {
    AudioObjectPropertyAddress a = devaddr(A(3), A(1), A(2) & 0xff);
    UInt32 size = 0;
    OSStatus r = AudioObjectGetPropertyDataSize(A(0), &a, 0, NULL, &size);
    if (!r && A(4)) wr32(A(4), size);
    if (!r && A(5)) { Boolean w = 0; AudioObjectIsPropertySettable(A(0), &a, &w); *(uint8_t *)P(5) = w; }
    RET(r);
}
// AudioDeviceSetProperty(dev, const AudioTimeStamp *when, ch, isInput, id, UInt32 size, const void *data)
HOOK(AudioDeviceSetProperty, 0) {
    uint32_t id = A(4);
    char b[5];
    if (!devprop_ok(id)) emu_fatal(c, "audio: AudioDeviceSetProperty '%s'", fcc(id, b));
    AudioObjectPropertyAddress a = devaddr(id, A(2), A(3) & 0xff);
    RET(AudioObjectSetPropertyData(A(0), &a, 0, NULL, A(5), P(6)));
}
