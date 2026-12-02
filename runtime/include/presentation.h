#ifndef VB_PRESENTATION_H
#define VB_PRESENTATION_H
#include "viewport.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Titles supply only their projection and game-specific activation hook.
 * The engine owns the Widescreen feature, aspect choices and viewport policy. */
typedef struct VbWidescreenProjection {
    VbViewportClassify classify;
    VbViewportArrange arrange;
    void* context;
    int row_local;
    void (*activate)(unsigned simulation_width);
} VbWidescreenProjection;

int vb_presentation_register_widescreen(const VbWidescreenProjection* projection,
                                        const char* legacy_plugin_id);
/* Prepare engine-owned catalogs inside the player's writable mods directory. */
int vb_presentation_install(const char* root, const char* game_id, const char* sha256);

#ifdef __cplusplus
}
#endif
#endif
