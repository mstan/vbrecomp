/* vb_remix.h - optional Visual Remix presentation adapter.
 *
 * Compile-time adapter for recomp-remix-api (recomp_remix_api.h). Built only
 * when VBRECOMP_VISUAL_REMIX is ON; a build without it contains none of this
 * code and does not need the recomp-remix-api submodule.
 *
 * Presentation only, read-only inputs. The adapter is switched on strictly by
 * an enabled data-only mod package that names the trusted plugin
 * "vbrecomp.visual_remix" (vb_remix_mod.cpp). There is no runtime library
 * loading, no environment variable, no settings key, no command-line switch
 * and no startup probe. With no remix package enabled nothing is logged or
 * allocated and the present-time hook is one check.
 *
 * The Virtual Boy shows a left and a right eye picture. The host renders each
 * eye on its own and only then joins them (stacked, side by side or red/cyan),
 * so each eye is remixed on its own: one remix context per eye, both created
 * from the same package. Each context receives the finished picture of its
 * eye as a plain frame. No sprite or layer list is submitted; see
 * docs/VISUAL_REMIX.md.
 *
 * Every function here runs on the runtime's main thread, the one that
 * activates mods and presents. */
#pragma once

#include <cstddef>
#include <cstdint>

namespace vb_remix {

inline constexpr char kPluginId[] = "vbrecomp.visual_remix";
inline constexpr int kEyes = 2; /* 0 = left eye, 1 = right eye */

/* Activate from a package root (used by the plugin callback and by tests).
 * Fails closed for both eyes. Returns the RrmxStatus value; 0 is success. */
int activate_package(const char* game_id, const char* display_name,
                     const char* package_root, char* error, std::size_t error_cap);

bool active() noexcept;

/* One eye's finished picture: ARGB8888, row stride = width. */
struct Picture {
    const std::uint32_t* pixels = nullptr;
    int width = 0;
    int height = 0;
};

/* Remix the eye pictures of one present: `eyes` is 1 (left only) or 2. The
 * inputs are never modified.
 *
 * On success returns a buffer that holds the `eyes` remixed pictures one after
 * the other, left first, each *out_width x *out_height, every pixel opaque.
 * The host may write to it, so it can join the eyes and draw its menu in
 * place. It stays valid until the next call.
 *
 * Returns nullptr when inactive, when the core produced nothing for an eye,
 * or when the two eyes came back with different sizes. The host then presents
 * its own pictures, both eyes alike. */
std::uint32_t* process_eyes(const Picture* source, int eyes, int* out_width, int* out_height);

/* Build version text. With no core linked this returns `base` itself (the
 * same pointer, null included) and leaves `out` untouched. */
const char* format_build_version(const char* base, char* out, std::size_t cap);

/* Destroy the remix contexts first, then release every host buffer. */
void shutdown();

}  // namespace vb_remix
