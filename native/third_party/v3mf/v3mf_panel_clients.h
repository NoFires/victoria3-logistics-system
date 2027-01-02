/* SPDX-License-Identifier: MIT
 * Host / overlay bridge. Panel consumers only include v3mf_panel.h.
 * A token identifies a process-lifetime plugin slot, never a module pointer.
 */
#ifndef V3MF_PANEL_CLIENTS_H
#define V3MF_PANEL_CLIENTS_H
#include "v3mf_panel.h"

#define V3MF_PANEL_CLIENTS_SERVICE "v3mf.panel.clients.v1"
typedef struct V3MF_PanelClients {
    uint32_t struct_size;
    uint32_t abi_version;
    uint32_t (*current)(void); /* 0 outside a gui-authorized main-thread invocation */
    int (*alive)(uint32_t token);
} V3MF_PanelClients;
#endif
