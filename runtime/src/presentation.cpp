#include "presentation.h"
#include "mod_runtime.h"
#include "stub_abort.h"
#include "recomp_persistence/atomic_file.h"
#include <cstring>
#include <filesystem>
#include <string>

#ifndef VB_GAME_WIDESCREEN_PACKAGE
#define VB_GAME_WIDESCREEN_PACKAGE ""
#define VB_GAME_WIDESCREEN_VERSION ""
#endif
#ifndef VB_GAME_WIDESCREEN_DESCRIPTION
#define VB_GAME_WIDESCREEN_DESCRIPTION "Reveal more of gameplay while keeping menus at their original framing."
#endif

namespace {
VbWidescreenProjection projection{};
bool has_projection;

std::string quoted(const char* value) {
    std::string text = "\"";
    for (const unsigned char c : std::string(value ? value : "")) {
        if (c == '\\' || c == '"') text += '\\';
        if (c == '\n') text += "\\n";
        else if (c == '\r') text += "\\r";
        else text += char(c);
    }
    return text + "\"";
}

bool install(const std::filesystem::path& root, const char* package,
             const char* version, const std::string& text) {
    auto path = root / "packages" / package / version / "manifest.toml";
    std::filesystem::create_directories(path.parent_path());
    return recomp_atomic_file_store(path.u8string().c_str(), text.data(), text.size()) != 0;
}

void activate_widescreen() {
    char aspect[32]{};
    if (!has_projection || !vb_mod_option("aspect", aspect, sizeof(aspect)))
        vb_stub_abort_simple("Widescreen projection or aspect unavailable", 0);
    unsigned numerator = 16;
    if (!std::strcmp(aspect, "21:9")) numerator = 21;
    else if (!std::strcmp(aspect, "32:9")) numerator = 32;
    const bool adaptive = !std::strcmp(aspect, "adaptive");
    /* Simulation bounds cannot depend on a local window during netplay. */
    if (projection.activate)
        projection.activate(adaptive ? VB_VIEWPORT_MAX_WIDTH : ((224 * numerator / 9) & ~1u));
    const int ok = projection.row_local
        ? vb_viewport_register_row_local("vb.presentation.widescreen", numerator, 9, adaptive,
              projection.classify, projection.arrange, projection.context)
        : vb_viewport_register("vb.presentation.widescreen", numerator, 9, adaptive,
              projection.classify, projection.arrange, projection.context);
    if (!ok) vb_stub_abort_simple("Widescreen viewport registration failed", 0);
}

VB_MOD_CONSTRUCTOR(register_presentation) {
    if (!vb_mod_register_catalog_provider(vb_presentation_install))
        vb_stub_abort_simple("Presentation catalog registration failed", 0);
    vb_mod_register_exclusive_plugin("vb.presentation.widescreen", "video.viewport", activate_widescreen);
}
}

extern "C" int vb_presentation_register_widescreen(const VbWidescreenProjection* value,
                                                   const char* legacy_plugin_id) {
    if (!value || !value->classify || !value->arrange || has_projection) return 0;
    /* Published mod packages may retain their title-owned trusted plugin ID. */
    if (legacy_plugin_id && legacy_plugin_id[0]
        && std::strcmp(legacy_plugin_id, "vb.presentation.widescreen")
        && !vb_mod_register_exclusive_plugin(legacy_plugin_id, "video.viewport", activate_widescreen)) return 0;
    projection = *value;
    has_projection = true;
    return 1;
}

extern "C" int vb_presentation_install(const char* root, const char* game, const char* sha) {
    try {
        const auto base = std::filesystem::u8path(root);
        const auto target = "\n[[target]]\ngame_id = " + quoted(game)
            + "\nrom_sha256 = " + quoted(sha) + "\n";
        const std::string display = R"VBMOD(format_version = 1
id = "vb-display"
version = "1.0.0"
name = "Display"
author = "Recomp contributors"
description = "Choose how the two Virtual Boy eye images appear."
)VBMOD" + target + R"VBMOD(
[[feature]]
id = "stereo"
name = "Display mode"
description = "Choose one eye, stacked stereo, red/cyan glasses or side-by-side stereo. Turning this feature off uses the single left eye."
group = "Video"
default_enabled = true

[[option]]
feature = "stereo"
id = "mode"
label = "Display mode"
type = "choice"
default = "single"
[[option.choice]]
value = "single"
label = "Single eye"
[[option.choice]]
value = "stacked"
label = "Stacked (left above right)"
[[option.choice]]
value = "anaglyph"
label = "Red/cyan anaglyph"
[[option.choice]]
value = "side-by-side"
label = "Side by side (left then right)"

[[plugin]]
feature = "stereo"
id = "vb.display.mode"
)VBMOD";
        if (!install(base, "vb-display", "1.0.0", display)) return 0;
        const bool declared = VB_GAME_WIDESCREEN_PACKAGE[0] != 0;
        if (declared != has_projection) return 0;
        if (!declared) return 1;
        const std::string wide = "format_version = 1\nid = " + quoted(VB_GAME_WIDESCREEN_PACKAGE)
            + "\nversion = " + quoted(VB_GAME_WIDESCREEN_VERSION)
            + "\nname = \"Widescreen\"\nauthor = \"Recomp contributors\"\ndescription = "
            + quoted(VB_GAME_WIDESCREEN_DESCRIPTION) + "\n" + target + R"VBMOD(
[[feature]]
id = "widescreen"
name = "Widescreen"
description = "Show more gameplay. Menus keep their original framing. Off restores the native 384x224 picture."
group = "Video"
default_enabled = true

[[option]]
feature = "widescreen"
id = "aspect"
label = "Aspect ratio"
description = "Fit to screen follows the window while retaining the full original view in narrower windows."
type = "choice"
default = "adaptive"
[[option.choice]]
value = "adaptive"
label = "Fit to screen"
[[option.choice]]
value = "16:9"
label = "16:9"
[[option.choice]]
value = "21:9"
label = "21:9"
[[option.choice]]
value = "32:9"
label = "32:9"

[[plugin]]
feature = "widescreen"
id = "vb.presentation.widescreen"
)VBMOD";
        return install(base, VB_GAME_WIDESCREEN_PACKAGE, VB_GAME_WIDESCREEN_VERSION, wide);
    } catch (...) { return 0; }
}
