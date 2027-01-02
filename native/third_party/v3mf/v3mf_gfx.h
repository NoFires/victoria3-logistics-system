/* SPDX-License-Identifier: MIT
 * Optional shared graphics host service (v3mf.gfx.v1).
 *
 * Strictly on-demand: zero DXGI hooks and zero D3D11 resources until at least
 * one plugin with V3MF_CAP_GFX subscribes. Never requires sharing a C++
 * ImGuiContext* across DLL boundaries; plugins maintain their own UI state and
 * coordinate input capture via the C-ABI WndProc router and hotkey dispatcher.
 */
#ifndef V3MF_GFX_H
#define V3MF_GFX_H

#ifndef V3MF_H
#include "v3mf.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define V3MF_GFX_SERVICE    "v3mf.gfx.v1"
#define V3MF_GFX_VERSION    1u

#define V3MF_GFX_PHASE_PRE  0u
#define V3MF_GFX_PHASE_POST 1u

/* Hotkey modifier flags */
#define V3MF_GFX_MOD_NONE   0u
#define V3MF_GFX_MOD_ALT    (1u << 0)
#define V3MF_GFX_MOD_CTRL   (1u << 1)
#define V3MF_GFX_MOD_SHIFT  (1u << 2)
#define V3MF_GFX_MOD_WIN    (1u << 3)

/* Borrowed frame snapshot delivered to Present Pre/Post subscribers.
 * Valid only for the duration of the callback; never release borrowed COM pointers. */
typedef struct V3MF_GfxFrame {
    uint32_t struct_size;
    uint32_t width;
    uint32_t height;
    uint32_t present_flags;   /* DXGI_PRESENT_* flags (e.g. 0x1 = DXGI_PRESENT_TEST) */
    void    *hwnd;            /* Output HWND (borrowed, may be NULL) */
    void    *swap_chain;      /* IDXGISwapChain* (borrowed) */
    void    *device;          /* ID3D11Device* (borrowed) */
    void    *device_context;  /* ID3D11DeviceContext* (borrowed) */
    int32_t  last_hresult;    /* S_OK (0) in PRE; actual Present HRESULT in POST */
    uint32_t phase;           /* V3MF_GFX_PHASE_PRE (0) or V3MF_GFX_PHASE_POST (1) */
    uint64_t frame_index;     /* Monotonic host frame counter */
} V3MF_GfxFrame;

V3MF_STATIC_ASSERT(offsetof(V3MF_GfxFrame, struct_size) == 0, "V3MF_GfxFrame.struct_size");
V3MF_STATIC_ASSERT(offsetof(V3MF_GfxFrame, width) == 4, "V3MF_GfxFrame.width");
V3MF_STATIC_ASSERT(offsetof(V3MF_GfxFrame, height) == 8, "V3MF_GfxFrame.height");
V3MF_STATIC_ASSERT(offsetof(V3MF_GfxFrame, present_flags) == 12, "V3MF_GfxFrame.present_flags");
V3MF_STATIC_ASSERT(offsetof(V3MF_GfxFrame, hwnd) == 16, "V3MF_GfxFrame.hwnd");
V3MF_STATIC_ASSERT(offsetof(V3MF_GfxFrame, swap_chain) == 24, "V3MF_GfxFrame.swap_chain");
V3MF_STATIC_ASSERT(offsetof(V3MF_GfxFrame, device) == 32, "V3MF_GfxFrame.device");
V3MF_STATIC_ASSERT(offsetof(V3MF_GfxFrame, device_context) == 40, "V3MF_GfxFrame.device_context");
V3MF_STATIC_ASSERT(offsetof(V3MF_GfxFrame, last_hresult) == 48, "V3MF_GfxFrame.last_hresult");
V3MF_STATIC_ASSERT(offsetof(V3MF_GfxFrame, phase) == 52, "V3MF_GfxFrame.phase");
V3MF_STATIC_ASSERT(offsetof(V3MF_GfxFrame, frame_index) == 56, "V3MF_GfxFrame.frame_index");
V3MF_STATIC_ASSERT(sizeof(V3MF_GfxFrame) == 64, "V3MF_GfxFrame size");

/* Input capture arbitration result shared across WndProc subscribers.
 * Subscribers may set any field to non-zero; setting `consumed` stops
 * propagation to lower-priority subscribers and to the game's original WndProc. */
typedef struct V3MF_GfxInputResult {
    int want_capture_mouse;
    int want_capture_keyboard;
    int consumed;
} V3MF_GfxInputResult;

V3MF_STATIC_ASSERT(sizeof(V3MF_GfxInputResult) == 12, "V3MF_GfxInputResult size");

typedef void (*v3mf_gfx_present_fn)(const V3MF_GfxFrame *frame, void *user);
typedef void (*v3mf_gfx_resize_fn)(uint32_t width, uint32_t height, int is_before, void *user);
typedef void (*v3mf_gfx_device_fn)(int is_lost, void *user);
typedef void (*v3mf_gfx_wndproc_fn)(void *hwnd, uint32_t msg, uintptr_t wparam, intptr_t lparam,
                                    V3MF_GfxInputResult *result, void *user);
typedef int  (*v3mf_gfx_hotkey_fn)(uint32_t vk, uint32_t modifiers, int is_down, void *user);

typedef struct V3MF_Gfx {
    uint32_t struct_size;
    uint32_t abi_version; /* V3MF_GFX_VERSION (1u) */

    /* All registration/unregistration calls require V3MF_CAP_GFX.
     * `order` runs ascending (smaller first); ties preserve registration order.
     * `phase` must be V3MF_GFX_PHASE_PRE or V3MF_GFX_PHASE_POST. */
    int (*subscribe_present)(v3mf_gfx_present_fn fn, void *user, int32_t order, uint32_t phase);
    int (*unsubscribe_present)(v3mf_gfx_present_fn fn, void *user);

    int (*subscribe_resize)(v3mf_gfx_resize_fn fn, void *user);
    int (*unsubscribe_resize)(v3mf_gfx_resize_fn fn, void *user);

    /* is_lost=1 before releasing/resetting device resources; is_lost=0 after rebuild. */
    int (*subscribe_device_reset)(v3mf_gfx_device_fn fn, void *user);
    int (*unsubscribe_device_reset)(v3mf_gfx_device_fn fn, void *user);

    /* Shared WndProc message router with mouse/keyboard capture arbitration. */
    int (*subscribe_wndproc)(v3mf_gfx_wndproc_fn fn, void *user, int32_t order);
    int (*unsubscribe_wndproc)(v3mf_gfx_wndproc_fn fn, void *user);

    /* Hotkey callback returns non-zero to consume the key event. */
    int (*register_hotkey)(uint32_t vk, uint32_t modifiers, v3mf_gfx_hotkey_fn fn, void *user);
    int (*unregister_hotkey)(uint32_t vk, uint32_t modifiers, v3mf_gfx_hotkey_fn fn, void *user);

    /* Returns 1 when at least one subscription exists and the backend is live, 0 otherwise. */
    int (*is_active)(void);
} V3MF_Gfx;

V3MF_STATIC_ASSERT(offsetof(V3MF_Gfx, struct_size) == 0, "V3MF_Gfx.struct_size");
V3MF_STATIC_ASSERT(offsetof(V3MF_Gfx, abi_version) == 4, "V3MF_Gfx.abi_version");
V3MF_STATIC_ASSERT(offsetof(V3MF_Gfx, subscribe_present) == 8, "V3MF_Gfx.subscribe_present");
V3MF_STATIC_ASSERT(offsetof(V3MF_Gfx, is_active) == 88, "V3MF_Gfx.is_active");
V3MF_STATIC_ASSERT(sizeof(V3MF_Gfx) == 96, "V3MF_Gfx size");

static inline int v3mf_gfx_valid(const V3MF_Gfx *g) {
    return g && g->struct_size >= sizeof(*g) && g->abi_version == V3MF_GFX_VERSION &&
           g->subscribe_present && g->unsubscribe_present &&
           g->subscribe_resize && g->unsubscribe_resize &&
           g->subscribe_device_reset && g->unsubscribe_device_reset &&
           g->subscribe_wndproc && g->unsubscribe_wndproc &&
           g->register_hotkey && g->unregister_hotkey &&
           g->is_active;
}

static inline const V3MF_Gfx *v3mf_gfx_get(const V3MF_API *api) {
    if (!V3MF_HAS(api, get_service)) return NULL;
    const V3MF_Gfx *g = (const V3MF_Gfx *)api->get_service(V3MF_GFX_SERVICE);
    return v3mf_gfx_valid(g) ? g : NULL;
}

#ifdef __cplusplus
}
#endif

#endif /* V3MF_GFX_H */
