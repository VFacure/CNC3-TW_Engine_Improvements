/* D3DThread (docs/D3D9_THREAD.md), the hook layer (phases 1 and 2a).
   After CreateDevice, the device object's vtable pointer is replaced by a private copy whose slots point to
   typed hooks (src/d3dthread_gen.h, generated from d3d9.h). Resource objects (surfaces, textures, buffers,
   shaders, queries, state blocks, swap chains) share vtables inside the runtime; each such vtable is learned
   the first time an object of its class passes through a hooked call (in or out) and its public slots are
   redirected to typed hooks, with the originals kept per vtable. So far every hook counts the call and
   forwards it on the calling thread: behaviour is unchanged, and the profiler report gets a census of the
   game's Direct3D calls ([d3d_calls], [d3d_res_calls]). Toggle [Engine] D3DThread (OFF). */
#define COBJMACROS
#include "twe.h"
#include <d3d9.h>
#include <string.h>
#include <malloc.h>

static void *dev_orig[119];
static unsigned long long dev_calls[119];   /* statistics; the engine's own D3D mutex serialises its callers */

/* Learned resource vtables: append-only, published by incrementing nvts after the record is complete. */
enum { MAX_VTS = 96 };
typedef struct { void **vt; int kind; void *orig[24]; } VtRec;
static VtRec vts[MAX_VTS];
static volatile LONG nvts;
static SRWLOCK learn_lock = SRWLOCK_INIT;
static unsigned long long res_calls[13][24];
static _Thread_local int inside;             /* > 0 while an original runs on this thread (nested runtime calls) */

static void *res_orig(void *self, int slot) {
    void **vt = *(void ***)self;
    LONG n = nvts;
    for (LONG k = 0; k < n; k++) if (vts[k].vt == vt) return vts[k].orig[slot];
    return NULL;   /* unreachable: only patched vtables point to these hooks */
}
static void learn(void *obj, int kind);
static void dt_drain(void);
static void *buf_hook(int kind, unsigned slot);   /* phase 2c: renamed dynamic buffer locks */
/* A top-level call that is not queued first waits until the worker has executed everything queued before it,
   then runs on the calling thread: the runtime sees exactly the original order of calls. */
/* One recursive lock serialises top-level Direct3D calls of all threads (the game's loader thread also calls
   Direct3D): a direct call runs with the queue drained and nobody able to enqueue, so the runtime is never
   entered by two threads at once, as without TWEngine. The worker never takes it. */
static volatile LONG g_owner; static int g_depth;
static void g_acquire(void) {
    LONG me = (LONG)GetCurrentThreadId();
    if (g_owner == me) { g_depth++; return; }
    for (unsigned spin = 0; InterlockedCompareExchange(&g_owner, me, 0) != 0; spin++) { if (spin < 4000) YieldProcessor(); else SwitchToThread(); }
    g_depth = 1;
}
static void g_release(void) { if (--g_depth == 0) InterlockedExchange(&g_owner, 0); }
static int async_on;
#define TOP_ENTER() (async_on ? g_acquire() : (void)0, dt_drain())
#define TOP_LEAVE() (async_on ? g_release() : (void)0)
#define DH_ENTER(i) (inside ? 0 : (dev_calls[i]++, TOP_ENTER(), 0), inside++)   /* the census counts top-level calls only */
#define DH_LEAVE(i) (--inside ? 0 : (TOP_LEAVE(), 0))
#define DH_IN(p, k) do { if (p) learn((void *)(p), (k)); } while (0)
#define DH_OUT(ok, pp, k) do { if ((ok) && (pp) && *(pp)) learn((void *)*(pp), (k)); } while (0)
#define RH_ORIG(self, i) res_orig((void *)(self), (i))
#define RH_ENTER(k, i) (inside ? 0 : (res_calls[k][i]++, TOP_ENTER(), 0), inside++)
#define RH_LEAVE(k, i) (--inside ? 0 : (TOP_LEAVE(), 0))
#define RH_IN DH_IN
#define RH_OUT DH_OUT
#include "d3dthread_gen.h"
_Static_assert(RES_NKINDS == 13 && RES_MAXSLOTS <= 24, "resource tables");

static void learn(void *obj, int kind) {
    void **vt = *(void ***)obj;
    LONG n = nvts;
    for (LONG k = 0; k < n; k++) if (vts[k].vt == vt) return;          /* known (the common case) */
    if (kind == RES_BASETEX) {                                         /* IDirect3DResource9::GetType, slot 10 */
        D3DRESOURCETYPE t = ((D3DRESOURCETYPE (WINAPI *)(void *))vt[10])(obj);
        kind = t == D3DRTYPE_TEXTURE ? 3 : t == D3DRTYPE_CUBETEXTURE ? 4 : t == D3DRTYPE_VOLUMETEXTURE ? 5 : -1;
        if (kind < 0) return;
    }
    AcquireSRWLockExclusive(&learn_lock);
    n = nvts;
    int known = 0; for (LONG k = 0; k < n; k++) if (vts[k].vt == vt) known = 1;
    if (!known && n < MAX_VTS) {
        unsigned ns = res_nslots[kind];
        VtRec *r = &vts[n]; r->vt = vt; r->kind = kind;
        memcpy(r->orig, vt, ns * sizeof(void *));
        InterlockedExchange(&nvts, n + 1);                             /* publish before the slots point to hooks */
        DWORD old;
        if (VirtualProtect(vt, ns * sizeof(void *), PAGE_READWRITE, &old)) {
            for (unsigned i = 0; i < ns; i++) { void *h = buf_hook(kind, i); InterlockedExchangePointer(&vt[i], h ? h : res_hook[kind][i]); }
            VirtualProtect(vt, ns * sizeof(void *), old, &old);
            twe_log("D3DThread: learned vtable %p (%s, %u slots)", (void *)vt, res_name[kind][0], ns);
        } else twe_log("D3DThread: cannot unprotect vtable %p", (void *)vt);
    }
    ReleaseSRWLockExclusive(&learn_lock);
}

/* The runtime's vtable is longer than the 119 public slots (IDirect3DDevice9Ex methods and private virtual
   functions the runtime calls on itself), so the copy takes every consecutive slot that points into
   executable memory of the module that owns slot 0; only the public slots are redirected. */
enum { VT_MAX = 2048 };
static void *dev_vt_copy[VT_MAX];
static unsigned dev_vt_len;
static int attached;

static int is_code_of(const void *p, HMODULE mod) {
    MEMORY_BASIC_INFORMATION mi;
    if (!VirtualQuery(p, &mi, sizeof mi) || mi.State != MEM_COMMIT) return 0;
    if (!(mi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))) return 0;
    return (HMODULE)mi.AllocationBase == mod;
}
static unsigned vt_length(void **vt) {
    MEMORY_BASIC_INFORMATION mi; HMODULE mod;
    if (!VirtualQuery(vt[0], &mi, sizeof mi)) return 0;
    mod = (HMODULE)mi.AllocationBase;
    unsigned n = 0;
    while (n < VT_MAX) {
        if (!VirtualQuery(&vt[n], &mi, sizeof mi) || mi.State != MEM_COMMIT || (mi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) break;
        if (!is_code_of(vt[n], mod)) break;
        n++;
    }
    return n;
}

/* ---- Phase 2b: the command queue and the worker ------------------------------------------------------------
   A ring of 4-byte words. A command is: header (slot | nargs << 8 | ptr-arg index << 16, 0xFF = none), total
   length in words, the device, nargs argument words, then the copied payload (if any) that replaces the pointer
   argument. Producers (any thread) serialise on a spinlock; one worker executes in order. head/tail are word
   counts that only grow (positions modulo RING_WORDS); a command never wraps: a skip marker fills the rest. */
enum { RING_WORDS = 1 << 21, SKIP = 0xFFFFFFFFu, SLOT_BUFCOPY = 250 };   /* 8 MB */
static uint32_t *ring;
static volatile LONG q_head, q_tail, q_sleeping, q_stop;
static HANDLE q_event, q_thread;
static DWORD q_tid;
static unsigned long long stat_queued, stat_drains_waited;

static inline uint32_t used_words(void) { return (uint32_t)q_head - (uint32_t)q_tail; }   /* counters wrap; unsigned difference */

static void dt_drain(void) {
    if (!async_on || GetCurrentThreadId() == q_tid) return;
    if (q_tail == q_head) return;
    stat_drains_waited++;
    for (unsigned spin = 0; q_tail != q_head; spin++) { if (spin < 4000) YieldProcessor(); else SwitchToThread(); }
}

typedef HRESULT (WINAPI *F0)(void *);
typedef HRESULT (WINAPI *F1)(void *, DWORD);
typedef HRESULT (WINAPI *F2)(void *, DWORD, DWORD);
typedef HRESULT (WINAPI *F3)(void *, DWORD, DWORD, DWORD);
typedef HRESULT (WINAPI *F4)(void *, DWORD, DWORD, DWORD, DWORD);
typedef HRESULT (WINAPI *F5)(void *, DWORD, DWORD, DWORD, DWORD, DWORD);
typedef HRESULT (WINAPI *F6)(void *, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD);

static void execute(const uint32_t *c) {
    unsigned slot = c[0] & 0xFF, n = (c[0] >> 8) & 0xFF, pa = (c[0] >> 16) & 0xFF;
    void *dev = (void *)(uintptr_t)c[2];
    if (slot == SLOT_BUFCOPY) {                                 /* a renamed dynamic VB/IB lock: lock, copy, unlock */
        void *p = NULL;
        typedef HRESULT (WINAPI *LockFn)(void *, UINT, UINT, void **, DWORD);
        typedef HRESULT (WINAPI *UnlockFn)(void *);
        if (SUCCEEDED(((LockFn)res_orig(dev, 11))(dev, c[3], c[4], &p, c[5])) && p) {
            memcpy(p, c + 3 + n, c[4]);
            ((UnlockFn)res_orig(dev, 12))(dev);
        }
        return;
    }
    DWORD a[6] = { 0 };
    for (unsigned k = 0; k < n && k < 6; k++) a[k] = c[3 + k];
    if (pa != 0xFF && pa < n) a[pa] = (DWORD)(uintptr_t)(c + 3 + n);   /* the copied payload */
    void *f = dev_orig[slot];
    switch (n) {
    case 0: ((F0)f)(dev); break;
    case 1: ((F1)f)(dev, a[0]); break;
    case 2: ((F2)f)(dev, a[0], a[1]); break;
    case 3: ((F3)f)(dev, a[0], a[1], a[2]); break;
    case 4: ((F4)f)(dev, a[0], a[1], a[2], a[3]); break;
    case 5: ((F5)f)(dev, a[0], a[1], a[2], a[3], a[4]); break;
    default: ((F6)f)(dev, a[0], a[1], a[2], a[3], a[4], a[5]); break;
    }
}

static DWORD WINAPI worker(void *arg) {
    (void)arg;
    unsigned short cw = 0x007F; unsigned mx = 0x1F80;           /* the main thread's state during rendering (SetFPMode) */
    __asm__ volatile("fldcw %0\n\tldmxcsr %1" : : "m"(cw), "m"(mx));
    inside = 1;                                                 /* runtime-internal calls on this thread pass straight through */
    for (;;) {
        unsigned spin = 0;
        while (q_tail == q_head) {
            if (q_stop) return 0;
            if (++spin < 20000) { YieldProcessor(); continue; }
            InterlockedExchange(&q_sleeping, 1);
            if (q_tail == q_head && !q_stop) WaitForSingleObject(q_event, 50);
            InterlockedExchange(&q_sleeping, 0);
            spin = 0;
        }
        uint32_t pos = (uint32_t)q_tail & (RING_WORDS - 1);
        if (ring[pos] == SKIP) { InterlockedExchangeAdd(&q_tail, (LONG)(RING_WORDS - pos)); continue; }
        uint32_t len = ring[pos + 1];
        execute(ring + pos);
        InterlockedExchangeAdd(&q_tail, (LONG)len);
    }
}

/* Enqueue one call. Returns 0 when the queue is not running (the caller then calls the original itself). */
static int enq(unsigned slot, void *dev, unsigned n, const DWORD *a, int pa, const void *payload, unsigned bytes) {
    if (!async_on || inside) return 0;
    uint32_t words = 3 + n + (payload ? (bytes + 3) / 4 : 0);
    g_acquire();
    uint32_t pos = (uint32_t)q_head & (RING_WORDS - 1);
    uint32_t need = words + (pos + words > RING_WORDS ? RING_WORDS - pos : 0);
    for (unsigned spin = 0; RING_WORDS - used_words() <= need; spin++) { if (spin < 4000) YieldProcessor(); else SwitchToThread(); }
    if (pos + words > RING_WORDS) {                             /* skip to the start of the ring */
        ring[pos] = SKIP;
        InterlockedExchangeAdd(&q_head, (LONG)(RING_WORDS - pos));
        pos = 0;
    }
    uint32_t *c = ring + pos;
    c[0] = slot | n << 8 | (uint32_t)(pa < 0 ? 0xFF : pa) << 16; c[1] = words; c[2] = (uint32_t)(uintptr_t)dev;
    for (unsigned k = 0; k < n; k++) c[3 + k] = a[k];
    if (payload) memcpy(c + 3 + n, payload, bytes);
    stat_queued++;
    InterlockedExchangeAdd(&q_head, (LONG)words);               /* publishes the command (full barrier) */
    g_release();
    if (q_sleeping) SetEvent(q_event);
    return 1;
}

/* Queued methods: same arguments, D3D_OK at once (the runtime returns D3D_OK for valid calls; errors would be
   invalid calls, which the game does not rely on). Payload sizes follow the D3D9 documentation. */
#define Q(slot, n, pa, pl, bytes, ...) do { DWORD a_[] = { __VA_ARGS__ }; dev_calls[slot] += !inside; \
        if (enq(slot, self, n, a_, pa, pl, bytes)) return D3D_OK; } while (0)
#define D(x) ((DWORD)(uintptr_t)(x))
static DWORD fbits(float f) { DWORD d; memcpy(&d, &f, 4); return d; }
#define PASS(slot, ...) do { dev_calls[slot] -= !inside; } while (0)   /* the generated stub counts again */

static HRESULT WINAPI ah_SetRenderState(IDirect3DDevice9 *self, D3DRENDERSTATETYPE s, DWORD v) { Q(57, 2, -1, NULL, 0, s, v); PASS(57); return dh_SetRenderState(self, s, v); }
static HRESULT WINAPI ah_SetSamplerState(IDirect3DDevice9 *self, DWORD n, D3DSAMPLERSTATETYPE t, DWORD v) { Q(69, 3, -1, NULL, 0, n, t, v); PASS(69); return dh_SetSamplerState(self, n, t, v); }
static HRESULT WINAPI ah_SetTextureStageState(IDirect3DDevice9 *self, DWORD n, D3DTEXTURESTAGESTATETYPE t, DWORD v) { Q(67, 3, -1, NULL, 0, n, t, v); PASS(67); return dh_SetTextureStageState(self, n, t, v); }
static HRESULT WINAPI ah_SetTexture(IDirect3DDevice9 *self, DWORD n, IDirect3DBaseTexture9 *t) { if (t) learn(t, RES_BASETEX); Q(65, 2, -1, NULL, 0, n, D(t)); PASS(65); return dh_SetTexture(self, n, t); }
static HRESULT WINAPI ah_SetStreamSource(IDirect3DDevice9 *self, UINT n, IDirect3DVertexBuffer9 *vb, UINT off, UINT stride) { if (vb) learn(vb, 6); Q(100, 4, -1, NULL, 0, n, D(vb), off, stride); PASS(100); return dh_SetStreamSource(self, n, vb, off, stride); }
static HRESULT WINAPI ah_SetStreamSourceFreq(IDirect3DDevice9 *self, UINT n, UINT d) { Q(102, 2, -1, NULL, 0, n, d); PASS(102); return dh_SetStreamSourceFreq(self, n, d); }
static HRESULT WINAPI ah_SetIndices(IDirect3DDevice9 *self, IDirect3DIndexBuffer9 *ib) { if (ib) learn(ib, 7); Q(104, 1, -1, NULL, 0, D(ib)); PASS(104); return dh_SetIndices(self, ib); }
static HRESULT WINAPI ah_SetVertexDeclaration(IDirect3DDevice9 *self, IDirect3DVertexDeclaration9 *d) { if (d) learn(d, 8); Q(87, 1, -1, NULL, 0, D(d)); PASS(87); return dh_SetVertexDeclaration(self, d); }
static HRESULT WINAPI ah_SetFVF(IDirect3DDevice9 *self, DWORD f) { Q(89, 1, -1, NULL, 0, f); PASS(89); return dh_SetFVF(self, f); }
static HRESULT WINAPI ah_SetVertexShader(IDirect3DDevice9 *self, IDirect3DVertexShader9 *s) { if (s) learn(s, 9); Q(92, 1, -1, NULL, 0, D(s)); PASS(92); return dh_SetVertexShader(self, s); }
static HRESULT WINAPI ah_SetPixelShader(IDirect3DDevice9 *self, IDirect3DPixelShader9 *s) { if (s) learn(s, 10); Q(107, 1, -1, NULL, 0, D(s)); PASS(107); return dh_SetPixelShader(self, s); }
static HRESULT WINAPI ah_SetVertexShaderConstantF(IDirect3DDevice9 *self, UINT r, const float *p, UINT c) { if (p) Q(94, 3, 1, p, c * 16, r, D(p), c); PASS(94); return dh_SetVertexShaderConstantF(self, r, p, c); }
static HRESULT WINAPI ah_SetVertexShaderConstantI(IDirect3DDevice9 *self, UINT r, const int *p, UINT c) { if (p) Q(96, 3, 1, p, c * 16, r, D(p), c); PASS(96); return dh_SetVertexShaderConstantI(self, r, p, c); }
static HRESULT WINAPI ah_SetVertexShaderConstantB(IDirect3DDevice9 *self, UINT r, const WINBOOL *p, UINT c) { if (p) Q(98, 3, 1, p, c * 4, r, D(p), c); PASS(98); return dh_SetVertexShaderConstantB(self, r, p, c); }
static HRESULT WINAPI ah_SetPixelShaderConstantF(IDirect3DDevice9 *self, UINT r, const float *p, UINT c) { if (p) Q(109, 3, 1, p, c * 16, r, D(p), c); PASS(109); return dh_SetPixelShaderConstantF(self, r, p, c); }
static HRESULT WINAPI ah_SetPixelShaderConstantI(IDirect3DDevice9 *self, UINT r, const int *p, UINT c) { if (p) Q(111, 3, 1, p, c * 16, r, D(p), c); PASS(111); return dh_SetPixelShaderConstantI(self, r, p, c); }
static HRESULT WINAPI ah_SetPixelShaderConstantB(IDirect3DDevice9 *self, UINT r, const WINBOOL *p, UINT c) { if (p) Q(113, 3, 1, p, c * 4, r, D(p), c); PASS(113); return dh_SetPixelShaderConstantB(self, r, p, c); }
static HRESULT WINAPI ah_SetTransform(IDirect3DDevice9 *self, D3DTRANSFORMSTATETYPE t, const D3DMATRIX *m) { if (m) Q(44, 2, 1, m, 64, t, D(m)); PASS(44); return dh_SetTransform(self, t, m); }
static HRESULT WINAPI ah_SetViewport(IDirect3DDevice9 *self, const D3DVIEWPORT9 *v) { if (v) Q(47, 1, 0, v, sizeof *v, D(v)); PASS(47); return dh_SetViewport(self, v); }
static HRESULT WINAPI ah_SetScissorRect(IDirect3DDevice9 *self, const RECT *r) { if (r) Q(75, 1, 0, r, sizeof *r, D(r)); PASS(75); return dh_SetScissorRect(self, r); }
static HRESULT WINAPI ah_SetMaterial(IDirect3DDevice9 *self, const D3DMATERIAL9 *m) { if (m) Q(49, 1, 0, m, sizeof *m, D(m)); PASS(49); return dh_SetMaterial(self, m); }
static HRESULT WINAPI ah_SetLight(IDirect3DDevice9 *self, DWORD i, const D3DLIGHT9 *l) { if (l) Q(51, 2, 1, l, sizeof *l, i, D(l)); PASS(51); return dh_SetLight(self, i, l); }
static HRESULT WINAPI ah_LightEnable(IDirect3DDevice9 *self, DWORD i, WINBOOL e) { Q(53, 2, -1, NULL, 0, i, (DWORD)e); PASS(53); return dh_LightEnable(self, i, e); }
static HRESULT WINAPI ah_SetClipPlane(IDirect3DDevice9 *self, DWORD i, const float *p) { if (p) Q(55, 2, 1, p, 16, i, D(p)); PASS(55); return dh_SetClipPlane(self, i, p); }
static HRESULT WINAPI ah_SetRenderTarget(IDirect3DDevice9 *self, DWORD i, IDirect3DSurface9 *s) { if (s) learn(s, 1); Q(37, 2, -1, NULL, 0, i, D(s)); PASS(37); return dh_SetRenderTarget(self, i, s); }
static HRESULT WINAPI ah_SetDepthStencilSurface(IDirect3DDevice9 *self, IDirect3DSurface9 *s) { if (s) learn(s, 1); Q(39, 1, -1, NULL, 0, D(s)); PASS(39); return dh_SetDepthStencilSurface(self, s); }
static HRESULT WINAPI ah_BeginScene(IDirect3DDevice9 *self) { DWORD z = 0; (void)z; dev_calls[41] += !inside; if (enq(41, self, 0, &z, -1, NULL, 0)) return D3D_OK; PASS(41); return dh_BeginScene(self); }
static HRESULT WINAPI ah_EndScene(IDirect3DDevice9 *self) { DWORD z = 0; (void)z; dev_calls[42] += !inside; if (enq(42, self, 0, &z, -1, NULL, 0)) return D3D_OK; PASS(42); return dh_EndScene(self); }
static HRESULT WINAPI ah_Clear(IDirect3DDevice9 *self, DWORD n, const D3DRECT *r, DWORD f, D3DCOLOR c, float z, DWORD s) {
    if (!r || !n) Q(43, 6, -1, NULL, 0, n, D(r), f, c, fbits(z), s);
    else Q(43, 6, 1, r, n * sizeof *r, n, D(r), f, c, fbits(z), s);
    PASS(43); return dh_Clear(self, n, r, f, c, z, s);
}
static HRESULT WINAPI ah_DrawPrimitive(IDirect3DDevice9 *self, D3DPRIMITIVETYPE t, UINT start, UINT count) { Q(81, 3, -1, NULL, 0, t, start, count); PASS(81); return dh_DrawPrimitive(self, t, start, count); }
static HRESULT WINAPI ah_DrawIndexedPrimitive(IDirect3DDevice9 *self, D3DPRIMITIVETYPE t, INT base, UINT mn, UINT nv, UINT start, UINT count) { Q(82, 6, -1, NULL, 0, t, (DWORD)base, mn, nv, start, count); PASS(82); return dh_DrawIndexedPrimitive(self, t, base, mn, nv, start, count); }

static const struct { unsigned slot; void *fn; } async_hooks[] = {
    { 57, (void *)ah_SetRenderState }, { 69, (void *)ah_SetSamplerState }, { 67, (void *)ah_SetTextureStageState },
    { 65, (void *)ah_SetTexture }, { 100, (void *)ah_SetStreamSource }, { 102, (void *)ah_SetStreamSourceFreq },
    { 104, (void *)ah_SetIndices }, { 87, (void *)ah_SetVertexDeclaration }, { 89, (void *)ah_SetFVF },
    { 92, (void *)ah_SetVertexShader }, { 107, (void *)ah_SetPixelShader },
    { 94, (void *)ah_SetVertexShaderConstantF }, { 96, (void *)ah_SetVertexShaderConstantI }, { 98, (void *)ah_SetVertexShaderConstantB },
    { 109, (void *)ah_SetPixelShaderConstantF }, { 111, (void *)ah_SetPixelShaderConstantI }, { 113, (void *)ah_SetPixelShaderConstantB },
    { 44, (void *)ah_SetTransform }, { 47, (void *)ah_SetViewport }, { 75, (void *)ah_SetScissorRect }, { 49, (void *)ah_SetMaterial },
    { 51, (void *)ah_SetLight }, { 53, (void *)ah_LightEnable }, { 55, (void *)ah_SetClipPlane },
    { 37, (void *)ah_SetRenderTarget }, { 39, (void *)ah_SetDepthStencilSurface },
    { 41, (void *)ah_BeginScene }, { 42, (void *)ah_EndScene }, { 43, (void *)ah_Clear },
    { 81, (void *)ah_DrawPrimitive }, { 82, (void *)ah_DrawIndexedPrimitive },
};

/* ---- Phase 2c: renamed dynamic buffer locks ----------------------------------------------------------------
   Lock(DISCARD or NOOVERWRITE) on a D3DUSAGE_DYNAMIC vertex/index buffer returns staging memory with the same
   alignment modulo 64 as the runtime's pointer would have; Unlock queues "lock with the same flags, copy, unlock"
   for the worker, in order with the draws. Both flags promise the game does not read the buffer and does not
   touch data in use by queued draws, so the worker applying the bytes at that point of the order gives the
   runtime exactly the sequence it would have seen. Anything else (static buffers, READONLY, no flags, nested
   locks, more than 1 MB) drains and locks directly. Slots: Lock 11, Unlock 12, GetDesc 13 for both kinds. */
enum { MAX_STAGED = 64, STAGE_MAX = 1u << 20 };
typedef struct { void *buf; uint8_t *base; UINT off, size; DWORD flags; } Staged;
static Staged staged[MAX_STAGED];
static volatile LONG st_lock;
static unsigned long long stat_renamed;

static HRESULT buf_lock_staged(int kind, void *self, UINT off, UINT size, void **pp, DWORD flags);
static HRESULT buf_lock(int kind, void *self, UINT off, UINT size, void **pp, DWORD flags) {
    if (async_on && !inside && pp && (flags & (D3DLOCK_DISCARD | D3DLOCK_NOOVERWRITE)) && !(flags & D3DLOCK_READONLY)) {
        g_acquire();
        HRESULT hr = buf_lock_staged(kind, self, off, size, pp, flags);
        g_release();
        if (hr == D3D_OK) return hr;
    }
    return kind == 6 ? rh6_Lock(self, off, size, pp, flags) : rh7_Lock(self, off, size, pp, flags);
}
static HRESULT buf_lock_staged(int kind, void *self, UINT off, UINT size, void **pp, DWORD flags) {
    {
        DWORD d[6] = { 0 };                                     /* VB/IB desc: Usage at [2], Size at [4] */
        if (SUCCEEDED(((HRESULT (WINAPI *)(void *, void *))res_orig(self, 13))(self, d)) && (d[2] & D3DUSAGE_DYNAMIC) && off < d[4]) {
            UINT n = size ? size : d[4] - off;
            if (n && n <= STAGE_MAX && off + n <= d[4]) {
                while (InterlockedCompareExchange(&st_lock, 1, 0)) YieldProcessor();
                int free_i = -1, busy = 0;
                for (int k = 0; k < MAX_STAGED; k++) { if (staged[k].buf == self) busy = 1; else if (!staged[k].buf && free_i < 0) free_i = k; }
                uint8_t *base = (!busy && free_i >= 0) ? _aligned_malloc(n + 64, 64) : NULL;
                if (base) { staged[free_i] = (Staged){ self, base, off, n, flags }; }
                InterlockedExchange(&st_lock, 0);
                if (base) { res_calls[kind][11]++; stat_renamed++; *pp = base + (off & 63); return D3D_OK; }
            }
        }
    }
    return S_FALSE;   /* not staged: the caller locks directly */
}
static HRESULT buf_unlock(int kind, void *self) {
    if (!inside && async_on) {
        Staged s = { 0 };
        while (InterlockedCompareExchange(&st_lock, 1, 0)) YieldProcessor();
        for (int k = 0; k < MAX_STAGED; k++) if (staged[k].buf == self) { s = staged[k]; staged[k].buf = NULL; break; }
        InterlockedExchange(&st_lock, 0);
        if (s.buf) {
            DWORD a[3] = { s.off, s.size, s.flags };
            res_calls[kind][12]++;
            if (!enq(SLOT_BUFCOPY, self, 3, a, -1, s.base + (s.off & 63), s.size)) {   /* queue stopped: apply directly */
                void *p = NULL;
                HRESULT h = kind == 6 ? rh6_Lock(self, s.off, s.size, &p, s.flags) : rh7_Lock(self, s.off, s.size, &p, s.flags);
                if (SUCCEEDED(h) && p) { memcpy(p, s.base + (s.off & 63), s.size); if (kind == 6) rh6_Unlock(self); else rh7_Unlock(self); }
            }
            _aligned_free(s.base);
            return D3D_OK;
        }
    }
    return kind == 6 ? rh6_Unlock(self) : rh7_Unlock(self);
}
static HRESULT WINAPI qb_VBLock(IDirect3DVertexBuffer9 *self, UINT off, UINT size, void **pp, DWORD flags) { return buf_lock(6, self, off, size, pp, flags); }
static HRESULT WINAPI qb_VBUnlock(IDirect3DVertexBuffer9 *self) { return buf_unlock(6, self); }
static HRESULT WINAPI qb_IBLock(IDirect3DIndexBuffer9 *self, UINT off, UINT size, void **pp, DWORD flags) { return buf_lock(7, self, off, size, pp, flags); }
static HRESULT WINAPI qb_IBUnlock(IDirect3DIndexBuffer9 *self) { return buf_unlock(7, self); }
static void *buf_hook(int kind, unsigned slot) {
    if (!async_on || (kind != 6 && kind != 7)) return NULL;
    if (slot == 11) return kind == 6 ? (void *)qb_VBLock : (void *)qb_IBLock;
    if (slot == 12) return kind == 6 ? (void *)qb_VBUnlock : (void *)qb_IBUnlock;
    return NULL;
}

static int start_worker(void) {
    if (async_on) return 1;
    ring = VirtualAlloc(NULL, RING_WORDS * 4u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    q_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!ring || !q_event) return 0;
    q_thread = CreateThread(NULL, 0, worker, NULL, 0, &q_tid);
    if (!q_thread) return 0;
    SetThreadPriority(q_thread, THREAD_PRIORITY_ABOVE_NORMAL);   /* the game's main thread runs above normal too */
    async_on = 1;
    return 1;
}

int d3dthread_attach(void *device) {
    IDirect3DDevice9 *d = device;
    void **vt = *(void ***)d;
    if (vt == dev_vt_copy) return 1;                       /* already ours */
    if (!attached) {
        unsigned n = vt_length(vt);
        if (n < DEV_NSLOTS) { twe_log("D3DThread: device vtable has only %u code slots; not hooked", n); return 0; }
        dev_vt_len = n;
        memcpy(dev_orig, vt, sizeof dev_orig);
        memcpy(dev_vt_copy, vt, n * sizeof(void *));
        memcpy(dev_vt_copy, dev_hook, sizeof dev_hook);
        if (twe_ini_int(L"Engine", L"D3DThread", 0) >= 2 ? 0 : start_worker()) {   /* 2 = census only */
            for (unsigned k = 0; k < sizeof async_hooks / sizeof *async_hooks; k++) dev_vt_copy[async_hooks[k].slot] = async_hooks[k].fn;
        }
    } else if (memcmp(dev_orig, vt, sizeof dev_orig) || memcmp(dev_vt_copy + DEV_NSLOTS, vt + DEV_NSLOTS, (dev_vt_len - DEV_NSLOTS) * sizeof(void *))) {
        twe_log("D3DThread: a second device with a different implementation; left alone");
        return 0;
    }
    *(void ***)d = dev_vt_copy;
    attached = 1;
    twe_log("D3DThread: device %p hooked (vtable of %u slots), %s", (void *)d, dev_vt_len, async_on ? "worker thread on" : "census only");
    return 1;
}

int d3dthread_census(const char *const **names, const unsigned long long **counts) {
    *names = dev_slot_name; *counts = dev_calls;
    return attached ? DEV_NSLOTS : 0;
}

int d3dthread_res_census(const char *const *const **names, const unsigned **nslots, const unsigned long long **counts) {
    *names = res_name; *nslots = res_nslots; *counts = &res_calls[0][0];
    return attached ? RES_NKINDS : 0;
}

void d3dthread_stats(unsigned long long *queued, unsigned long long *drains_waited, unsigned long long *renamed) {
    *queued = stat_queued; *drains_waited = stat_drains_waited; *renamed = stat_renamed;
}
