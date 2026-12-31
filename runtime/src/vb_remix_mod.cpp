/* vb_remix_mod.cpp - the only way a Visual Remix is switched on: an enabled
 * mod package whose feature names the trusted plugin "vbrecomp.visual_remix".
 * Registration alone changes nothing. */
#include "vb_remix.h"

#include "mod_runtime.h"
#include "netplay.h"

#include <cstddef>
#include <cstdio>
#include <string>

#ifndef VB_GAME_ID
#define VB_GAME_ID ""
#endif
#ifndef VB_GAME_TITLE
#define VB_GAME_TITLE VB_GAME_ID
#endif

namespace {

/* Runs at the start of every activation round and when mods are deactivated,
 * so a package that is no longer selected leaves nothing behind. */
void mod_reset() {
    vb_remix::shutdown();
    vb_remix::stop_depth();
}

/* Invoked by the mod runtime only when an enabled feature of the committed
 * plan names vb_remix::kPluginId. */
void mod_activate() {
    if (vb_netplay_enabled()) {
        /* A network match negotiates its mod set, so the package is accepted,
         * but every racer must see the same machine: a remix never runs. */
        std::fprintf(stderr, "[vb_remix] Visual Remix is off in network matches. "
                             "Running normally.\n");
        return;
    }
    /* Every installed package has its manifest at the package root. */
    char manifest[4096] = {0};
    std::string root;
    if (vb_mod_asset("manifest.toml", manifest, sizeof(manifest))) root = manifest;
    const std::size_t slash = root.find_last_of("/\\");
    if (slash == std::string::npos) {
        std::fprintf(stderr, "[vb_remix] package disabled: cannot resolve the package root\n");
        return;
    }
    root.resize(slash);
    (void)vb_remix::activate_package(VB_GAME_ID, VB_GAME_TITLE, root.c_str(), nullptr, 0);
}

VB_MOD_CONSTRUCTOR(register_visual_remix) {
    vb_mod_register_reset_callback(mod_reset);
    vb_mod_register_activation_plugin(vb_remix::kPluginId, mod_activate);
}

}  // namespace
