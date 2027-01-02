/* SPDX-License-Identifier: MIT
 * Optional framework background worker task service (v3mf.task.v1).
 *
 * Strictly lazy: zero worker threads are spawned until the first valid
 * submit_parallel() call. Main-thread work continues to use api->run_on_main.
 * All plugin callbacks execute under SEH isolation; faulting or unloading a
 * plugin cancels its pending work and blocks further execution.
 */
#ifndef V3MF_TASK_H
#define V3MF_TASK_H

#ifndef V3MF_H
#include "v3mf.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define V3MF_TASK_SERVICE "v3mf.task.v1"
#define V3MF_TASK_VERSION 1u

typedef void (*v3mf_task_fn)(void *user);

typedef struct V3MF_Task {
    uint32_t struct_size;
    uint32_t abi_version; /* V3MF_TASK_VERSION (1u) */

    /* Submits a background task preserving FIFO dispatch order.
     * Lazily initializes worker threads on first call.
     * `out_id` is optional; when non-NULL it receives a unique non-zero task ID. */
    int (*submit_parallel)(v3mf_task_fn fn, void *user, uint64_t *out_id);

    /* Waits up to `timeout_ms` (0 = poll, UINT32_MAX = infinite).
     * Returns V3MF_OK if completed, V3MF_EBUSY on timeout or self-wait,
     * V3MF_ENOTFOUND if unknown/cancelled, V3MF_EFAIL if faulted/aborted. */
    int (*wait_task)(uint64_t id, uint32_t timeout_ms);

    /* Cancels a queued (not-yet-started) task owned by the calling plugin.
     * Returns V3MF_OK if cancelled, V3MF_EBUSY if already running/completed,
     * V3MF_ENOTFOUND if unknown, V3MF_EPERM if owned by another plugin. */
    int (*cancel_task)(uint64_t id);

    /* Returns the number of live worker threads (0 before first submission). */
    uint32_t (*worker_count)(void);
} V3MF_Task;

V3MF_STATIC_ASSERT(offsetof(V3MF_Task, struct_size) == 0, "V3MF_Task.struct_size");
V3MF_STATIC_ASSERT(offsetof(V3MF_Task, abi_version) == 4, "V3MF_Task.abi_version");
V3MF_STATIC_ASSERT(offsetof(V3MF_Task, submit_parallel) == 8, "V3MF_Task.submit_parallel");
V3MF_STATIC_ASSERT(offsetof(V3MF_Task, wait_task) == 16, "V3MF_Task.wait_task");
V3MF_STATIC_ASSERT(offsetof(V3MF_Task, cancel_task) == 24, "V3MF_Task.cancel_task");
V3MF_STATIC_ASSERT(offsetof(V3MF_Task, worker_count) == 32, "V3MF_Task.worker_count");
V3MF_STATIC_ASSERT(sizeof(V3MF_Task) == 40, "V3MF_Task size");

static inline int v3mf_task_valid(const V3MF_Task *t) {
    return t && t->struct_size >= sizeof(*t) && t->abi_version == V3MF_TASK_VERSION &&
           t->submit_parallel && t->wait_task && t->cancel_task && t->worker_count;
}

static inline const V3MF_Task *v3mf_task_get(const V3MF_API *api) {
    if (!V3MF_HAS(api, get_service)) return NULL;
    const V3MF_Task *t = (const V3MF_Task *)api->get_service(V3MF_TASK_SERVICE);
    return v3mf_task_valid(t) ? t : NULL;
}

#ifdef __cplusplus
}
#endif

#endif /* V3MF_TASK_H */
