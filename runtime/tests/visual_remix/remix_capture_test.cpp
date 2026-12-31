// What the Visual Remix adapter hands to a core, checked with a recording core
// defined here. The test links the adapter and nothing else of the runtime: no
// VIP rasterizer, no bus, no CPU. That it links at all shows the adapter reads
// no emulator state and installs no observer.
#include "vb_remix.h"

#include "recomp_remix_api.h"
#include "remix_test_support.h"

#include <cstring>
#include <string>
#include <vector>

using namespace remix_test;

// ---- recording core -------------------------------------------------------
struct RrmxContext {
    int id = 0;
    int scenes = 0;            // 3D frames since the last picture
    int depth_w = 0, depth_h = 0;
    std::vector<float> depth;
    const std::uint32_t* mask = nullptr;
    std::vector<std::uint32_t> output;
    int out_w = 0, out_h = 0;
};

namespace {

struct Frame {
    int context = 0;
    int width = 0, height = 0;
    std::size_t stride = 0;
    bool described = false;  // exactly one depth of this size since the last frame
    std::vector<float> depth;
    const std::uint32_t* mask = nullptr;  // as submitted, not followed
    std::vector<std::uint32_t> pixels;
};

struct Spy {
    int created = 0, destroyed = 0, live = 0;
    int fail_create_at = 0;        // 1-based create call that fails; 0 = never
    int lose_device_context = 0;   // context id whose next frame reports loss
    bool device_lost = false;
    int decline_context = 0;       // context id whose frames are declined; -1 = all
    int scale = 1;                 // 1 = change the base frame in place
    int odd_scale_context = 0;     // context id that returns one more scale step
    bool translucent_output = false;
    int lists = 0, extras_3d = 0;
    std::vector<RrmxCreateDesc> descs;
    std::vector<std::string> roots;
    std::vector<Frame> frames;
    std::vector<int> destroy_order;
    int calls_after_destroy = 0;
    std::vector<int> dead;
};
Spy g_spy;

bool is_dead(const RrmxContext* ctx) {
    for (int id : g_spy.dead)
        if (ctx && id == ctx->id) return true;
    return false;
}

}  // namespace

extern "C" {

uint32_t rrmx_api_version(void) { return RECOMP_REMIX_API_VERSION; }
void rrmx_api_get_build_info(RrmxBuildInfo* out) {
    if (!out) return;
    out->api_version = RECOMP_REMIX_API_VERSION;
    out->core_present = true;
    out->platform_supported = true;
    out->core_version = "spy";
    out->version_tag = "remix-spy-1";
    out->default_backend = "spy";
    out->compiled_backends_mask = RRMX_BACKEND_MASK_NONE;
}
bool rrmx_api_core_present(void) { return true; }
bool rrmx_api_platform_supported(char* notice, size_t cap) {
    if (notice && cap) notice[0] = '\0';
    return true;
}
RrmxStatus rrmx_api_create(const RrmxCreateDesc* desc, RrmxContext** out_ctx, char* err, size_t cap) {
    if (out_ctx) *out_ctx = nullptr;
    if (!desc || !out_ctx) return RRMX_STATUS_INVALID_ARGUMENT;
    ++g_spy.created;
    g_spy.descs.push_back(*desc);
    g_spy.roots.push_back(desc->package_root ? desc->package_root : "");
    if (g_spy.fail_create_at == g_spy.created) {
        if (err && cap) std::snprintf(err, cap, "spy refused this package");
        return RRMX_STATUS_PACKAGE_INVALID;
    }
    auto* ctx = new RrmxContext;
    ctx->id = g_spy.created;
    ++g_spy.live;
    *out_ctx = ctx;
    return RRMX_STATUS_OK;
}
void rrmx_api_destroy(RrmxContext* ctx) {
    if (!ctx) return;
    ++g_spy.destroyed;
    --g_spy.live;
    g_spy.destroy_order.push_back(ctx->id);
    g_spy.dead.push_back(ctx->id);
    // Leaked on purpose: a later call on it is counted, not a crash.
}
void rrmx_api_submit_layers_2d(RrmxContext* ctx, const RrmxLayer2D* layers, size_t count) {
    if (is_dead(ctx)) { ++g_spy.calls_after_destroy; return; }
    if (layers || count) ++g_spy.lists;
}
void rrmx_api_submit_sprites_2d(RrmxContext* ctx, const RrmxSprite2D* sprites, size_t count) {
    if (is_dead(ctx)) { ++g_spy.calls_after_destroy; return; }
    if (sprites || count) ++g_spy.lists;
}
void rrmx_api_submit_frame_3d(RrmxContext* ctx, const RrmxFrame3D* scene) {
    if (is_dead(ctx)) { ++g_spy.calls_after_destroy; return; }
    ++ctx->scenes;
    ctx->depth.clear();
    if (!scene || !scene->depth_01) return;
    // Nothing the Virtual Boy has no fact for.
    if (scene->draws || scene->draw_count || scene->view_matrix_4x4 ||
        scene->proj_matrix_4x4)
        ++g_spy.extras_3d;
    ctx->mask = scene->hud_mask_argb;
    ctx->depth_w = scene->width;
    ctx->depth_h = scene->height;
    for (int y = 0; y < scene->height; ++y) {
        const float* row = scene->depth_01 + std::size_t(y) * scene->depth_stride_floats;
        ctx->depth.insert(ctx->depth.end(), row, row + scene->width);
    }
}
bool rrmx_api_on_frame_argb(RrmxContext* ctx, uint32_t* pixels, size_t stride, int width, int height) {
    if (is_dead(ctx)) { ++g_spy.calls_after_destroy; return false; }
    Frame frame;
    frame.context = ctx->id;
    frame.width = width;
    frame.height = height;
    frame.stride = stride;
    frame.described = ctx->scenes == 1 && ctx->depth_w == width && ctx->depth_h == height &&
                      ctx->depth.size() == std::size_t(width) * std::size_t(height);
    frame.depth = ctx->depth;
    frame.mask = ctx->mask;
    ctx->scenes = 0;
    frame.pixels.assign(pixels, pixels + std::size_t(width) * std::size_t(height));
    g_spy.frames.push_back(std::move(frame));
    if (g_spy.lose_device_context == ctx->id) {
        g_spy.device_lost = true;
        return false;
    }
    if (g_spy.decline_context == ctx->id || g_spy.decline_context == -1) return false;
    const std::uint32_t alpha = g_spy.translucent_output ? 0x40000000u : 0xff000000u;
    const int scale = g_spy.scale + (g_spy.odd_scale_context == ctx->id ? 1 : 0);
    if (scale <= 1) {
        // In place: invert the colours.
        for (std::size_t i = 0; i < std::size_t(width) * std::size_t(height); ++i)
            pixels[i] = alpha | (~pixels[i] & 0x00ffffffu);
        ctx->out_w = ctx->out_h = 0;
        return true;
    }
    ctx->out_w = width * scale;
    ctx->out_h = height * scale;
    ctx->output.resize(std::size_t(ctx->out_w) * std::size_t(ctx->out_h));
    for (int y = 0; y < ctx->out_h; ++y)
        for (int x = 0; x < ctx->out_w; ++x)
            ctx->output[std::size_t(y) * ctx->out_w + x] =
                alpha | (pixels[std::size_t(y / scale) * stride + x / scale] & 0x00ffffffu);
    return true;
}
bool rrmx_api_get_output_frame_argb(const RrmxContext* ctx, const uint32_t** out_pixels,
                                    int* out_w, int* out_h, int* out_scale) {
    if (is_dead(ctx)) { ++g_spy.calls_after_destroy; return false; }
    if (!ctx || !ctx->out_w) return false;
    if (out_pixels) *out_pixels = ctx->output.data();
    if (out_w) *out_w = ctx->out_w;
    if (out_h) *out_h = ctx->out_h;
    if (out_scale) *out_scale = g_spy.scale;
    return true;
}
bool rrmx_api_has_active_overrides(const RrmxContext*) { return true; }
const char* rrmx_api_active_backend_name(const RrmxContext* ctx) {
    if (is_dead(ctx)) ++g_spy.calls_after_destroy;
    return g_spy.device_lost ? "none" : "spy";
}
const char* rrmx_api_status_message(RrmxStatus) { return "spy status"; }

}  // extern "C"

namespace {

constexpr int kW = 384, kH = 224;  // one Virtual Boy eye
constexpr std::size_t kCount = std::size_t(kW) * kH;

bool activate() {
    return vb_remix::activate_package("test-game", "Test Game", "/packages/test", nullptr, 0) ==
           RRMX_STATUS_OK;
}

void test_inactive() {
    const auto picture = test_picture(kW, kH, 1);
    const auto before = picture;
    const vb_remix::Picture eyes[2]{{picture.data(), kW, kH}, {picture.data(), kW, kH}};
    int w = -1, h = -1;
    CHECK(!vb_remix::active());
    CHECK(vb_remix::process_eyes(eyes, 1, &w, &h) == nullptr);
    CHECK(vb_remix::process_eyes(eyes, 2, &w, &h) == nullptr);
    CHECK(w == -1 && h == -1);
    vb_remix::shutdown();
    CHECK(picture == before);
    CHECK(g_spy.created == 0 && g_spy.destroyed == 0 && g_spy.frames.empty());
    CHECK(stderr_text().empty());
}

void test_two_eyes() {
    char error[128] = "x";
    CHECK(vb_remix::activate_package("test-game", "Test Game", "/packages/test", error,
                                     sizeof(error)) == RRMX_STATUS_OK);
    CHECK(error[0] == '\0');
    CHECK(vb_remix::active());
    // One context per eye, both from the same package.
    CHECK(g_spy.created == 2 && g_spy.live == 2);
    for (std::size_t i = 0; i < g_spy.descs.size(); ++i) {
        const RrmxCreateDesc& desc = g_spy.descs[i];
        CHECK(desc.api_version == RECOMP_REMIX_API_VERSION);
        CHECK(desc.mode == RECOMP_REMIX_MODE_3D);
        CHECK(desc.preferred_backend == RRMX_BACKEND_AUTO);
        CHECK(desc.engine && std::string(desc.engine) == "vbrecomp");
        CHECK(desc.platform && std::string(desc.platform) == "vb");
        CHECK(desc.game_id && std::string(desc.game_id) == "test-game");
        CHECK(desc.display_name && std::string(desc.display_name) == "Test Game");
        CHECK(desc.entry_file && std::string(desc.entry_file) == "remix.json");
        CHECK(g_spy.roots[i] == "/packages/test");
    }

    const auto left = test_picture(kW, kH, 11), right = test_picture(kW, kH, 22);
    const auto left_before = left, right_before = right;
    const vb_remix::Picture eyes[2]{{left.data(), kW, kH}, {right.data(), kW, kH}};
    int w = 0, h = 0;
    const std::uint32_t* out = vb_remix::process_eyes(eyes, 2, &w, &h);
    CHECK(out && w == kW && h == kH);
    // The input pictures are never modified.
    CHECK(left == left_before && right == right_before);
    // Each eye went to its own context, as a plain opaque frame.
    CHECK(g_spy.frames.size() == 2);
    if (g_spy.frames.size() == 2) {
        CHECK(g_spy.frames[0].context == 1 && g_spy.frames[1].context == 2);
        for (int eye = 0; eye < 2; ++eye) {
            const Frame& frame = g_spy.frames[eye];
            const auto& source = eye ? right : left;
            CHECK(frame.width == kW && frame.height == kH && frame.stride == std::size_t(kW));
            CHECK(frame.described);
            bool same = frame.pixels.size() == source.size();
            for (std::size_t i = 0; same && i < source.size(); ++i)
                same = frame.pixels[i] == (0xff000000u | source[i]);
            CHECK(same);
        }
    }
    // The in-place results come back one after the other: left, then right.
    bool inverted = out != nullptr;
    for (std::size_t i = 0; inverted && i < kCount; ++i)
        inverted = out[i] == (0xff000000u | (~left[i] & 0x00ffffffu)) &&
                   out[kCount + i] == (0xff000000u | (~right[i] & 0x00ffffffu));
    CHECK(inverted);
    CHECK(g_spy.lists == 0 && g_spy.extras_3d == 0);

    // A single-eye present reaches the left context only.
    g_spy.frames.clear();
    out = vb_remix::process_eyes(eyes, 1, &w, &h);
    CHECK(out && w == kW && h == kH);
    CHECK(g_spy.frames.size() == 1 && g_spy.frames[0].context == 1 && g_spy.frames[0].described);
    CHECK(out && out[0] == (0xff000000u | (~left[0] & 0x00ffffffu)));

    // Bad arguments are refused before the core sees them.
    const vb_remix::Picture no_pixels[2]{{nullptr, kW, kH}, {right.data(), kW, kH}};
    const vb_remix::Picture no_width[2]{{left.data(), 0, kH}, {right.data(), kW, kH}};
    const vb_remix::Picture too_tall[2]{{left.data(), kW, RECOMP_REMIX_MAX_OUTPUT_DIM + 1},
                                        {right.data(), kW, kH}};
    const vb_remix::Picture bad_right[2]{{left.data(), kW, kH}, {nullptr, kW, kH}};
    CHECK(vb_remix::process_eyes(nullptr, 2, &w, &h) == nullptr);
    CHECK(vb_remix::process_eyes(eyes, 0, &w, &h) == nullptr);
    CHECK(vb_remix::process_eyes(eyes, 3, &w, &h) == nullptr);
    CHECK(vb_remix::process_eyes(eyes, 2, nullptr, &h) == nullptr);
    CHECK(vb_remix::process_eyes(eyes, 2, &w, nullptr) == nullptr);
    CHECK(vb_remix::process_eyes(no_pixels, 2, &w, &h) == nullptr);
    CHECK(vb_remix::process_eyes(no_width, 2, &w, &h) == nullptr);
    CHECK(vb_remix::process_eyes(too_tall, 2, &w, &h) == nullptr);
    CHECK(vb_remix::process_eyes(bad_right, 2, &w, &h) == nullptr);
    CHECK(g_spy.frames.size() == 1);
    CHECK(vb_remix::active());
    CHECK(stderr_text().empty());
}

// A widened view or any other size is a plain frame too, and the lists are
// cleared again so a core can never keep an old one.
void test_other_sizes_and_scaling() {
    g_spy.frames.clear();
    const int wide = 512;
    const auto left = test_picture(wide, kH, 33), right = test_picture(wide, kH, 44);
    const vb_remix::Picture eyes[2]{{left.data(), wide, kH}, {right.data(), wide, kH}};
    int w = 0, h = 0;
    g_spy.scale = 3;
    g_spy.translucent_output = true;
    const std::uint32_t* out = vb_remix::process_eyes(eyes, 2, &w, &h);
    CHECK(out && w == wide * 3 && h == kH * 3);
    CHECK(g_spy.frames.size() == 2);
    for (const Frame& frame : g_spy.frames)
        CHECK(frame.width == wide && frame.height == kH && frame.stride == std::size_t(wide) &&
              frame.described);
    // Same colours as the core produced, and opaque even though the core's
    // were not. The right picture starts where the left one ends.
    const std::size_t count = std::size_t(w) * std::size_t(h);
    bool scaled = out != nullptr;
    for (int y = 0; scaled && y < h; ++y)
        for (int x = 0; scaled && x < w; ++x) {
            const std::size_t from = std::size_t(y / 3) * wide + x / 3;
            const std::size_t to = std::size_t(y) * w + x;
            scaled = out[to] == (0xff000000u | left[from]) &&
                     out[count + to] == (0xff000000u | right[from]);
        }
    CHECK(scaled);
    // Back to the native size and to the in-place path: still opaque.
    g_spy.scale = 1;
    const auto small = test_picture(kW, kH, 55);
    const vb_remix::Picture native[2]{{small.data(), kW, kH}, {small.data(), kW, kH}};
    out = vb_remix::process_eyes(native, 2, &w, &h);
    CHECK(out && w == kW && h == kH);
    CHECK(out && (out[0] >> 24) == 0xffu && (out[kCount] >> 24) == 0xffu);
    g_spy.translucent_output = false;
    CHECK(g_spy.frames.size() == 4 && g_spy.frames[3].described);
    CHECK(g_spy.lists == 0 && g_spy.extras_3d == 0);
    CHECK(stderr_text().empty());
}

// The two eyes are a pair: if they come back with different sizes, or the
// core declines one of them, the host gets nothing and shows both unremixed.
void test_eyes_stay_a_pair() {
    const auto left = test_picture(kW, kH, 66), right = test_picture(kW, kH, 77);
    const vb_remix::Picture eyes[2]{{left.data(), kW, kH}, {right.data(), kW, kH}};
    int w = 0, h = 0;
    g_spy.scale = 2;
    g_spy.odd_scale_context = g_spy.created;  // the right eye's context
    CHECK(vb_remix::process_eyes(eyes, 2, &w, &h) == nullptr);
    g_spy.odd_scale_context = 0;
    CHECK(vb_remix::active() && g_spy.live == 2);
    CHECK(vb_remix::process_eyes(eyes, 2, &w, &h) != nullptr);
    CHECK(w == kW * 2 && h == kH * 2);
    g_spy.scale = 1;
    // A frame the core declines without losing the device is simply not remixed.
    g_spy.decline_context = g_spy.created;
    CHECK(vb_remix::process_eyes(eyes, 2, &w, &h) == nullptr);
    g_spy.decline_context = -1;
    CHECK(vb_remix::process_eyes(eyes, 1, &w, &h) == nullptr);
    g_spy.decline_context = 0;
    CHECK(vb_remix::active() && g_spy.live == 2);
    CHECK(vb_remix::process_eyes(eyes, 2, &w, &h) != nullptr);
    CHECK(stderr_text().empty());
}

void test_reactivation_and_version() {
    const int destroyed = g_spy.destroyed;
    CHECK(vb_remix::activate_package("test-game", nullptr, "/packages/other", nullptr, 0) ==
          RRMX_STATUS_OK);
    // The old pair is destroyed before the new pair exists.
    CHECK(g_spy.destroyed == destroyed + 2 && g_spy.created == 4 && g_spy.live == 2);
    CHECK(g_spy.roots.back() == "/packages/other");
    // With no display name the game id stands in.
    CHECK(std::string(g_spy.descs.back().display_name) == "test-game");
    char text[64] = {0};
    const char* version = vb_remix::format_build_version("1.2.3", text, sizeof(text));
    CHECK(version == text && std::string(text) == "1.2.3+remix-spy-1");
    CHECK(std::string(vb_remix::format_build_version(nullptr, text, sizeof(text))) == "dev+remix-spy-1");
    const char* base = "1.2.3";
    CHECK(vb_remix::format_build_version(base, nullptr, 0) == base);
}

// The right eye loses the GPU after the left eye was already remixed.
void test_device_loss() {
    const std::size_t lines = line_count(stderr_text());
    const int created = g_spy.created;
    g_spy.frames.clear();
    g_spy.destroy_order.clear();
    g_spy.lose_device_context = created;  // the right eye's context
    const auto left = test_picture(kW, kH, 88), right = test_picture(kW, kH, 99);
    const auto left_before = left, right_before = right;
    const vb_remix::Picture eyes[2]{{left.data(), kW, kH}, {right.data(), kW, kH}};
    int w = 0, h = 0;
    CHECK(vb_remix::process_eyes(eyes, 2, &w, &h) == nullptr);
    CHECK(left == left_before && right == right_before);
    // Both eyes drop together, and the contexts are really gone.
    CHECK(!vb_remix::active());
    CHECK(g_spy.live == 0 && g_spy.destroy_order.size() == 2);
    std::string log = stderr_text();
    CHECK(line_count(log) == lines + 1);
    CHECK(count_of(log, "[vb_remix] Visual Remix disabled after GPU device loss. Running normally.\n") == 1);
    // Play continues: later presents pass through untouched and reach no core.
    const std::size_t frames = g_spy.frames.size();
    for (int n = 0; n < 3; ++n) {
        CHECK(vb_remix::process_eyes(eyes, 2, &w, &h) == nullptr);
        CHECK(vb_remix::process_eyes(eyes, 1, &w, &h) == nullptr);
    }
    vb_remix::shutdown();
    CHECK(g_spy.frames.size() == frames);
    CHECK(g_spy.calls_after_destroy == 0);
    CHECK(g_spy.created == created);
    log = stderr_text();
    CHECK(line_count(log) == lines + 1);
    g_spy.lose_device_context = 0;
    g_spy.device_lost = false;

    // Loss on the left eye: the right context never sees that present.
    CHECK(activate());
    g_spy.frames.clear();
    g_spy.lose_device_context = g_spy.created - 1;
    CHECK(vb_remix::process_eyes(eyes, 2, &w, &h) == nullptr);
    g_spy.lose_device_context = 0;
    g_spy.device_lost = false;
    CHECK(!vb_remix::active() && g_spy.live == 0);
    CHECK(g_spy.frames.size() == 1);
    CHECK(line_count(stderr_text()) == lines + 2);
    CHECK(g_spy.calls_after_destroy == 0);
}

// Each eye gets the depth of its own picture; no depth is a flat zero, never
// the depth of an earlier picture. Its unlit pixels go along as the protected
// mask, also without a depth.
void test_depth() {
    vb_remix::shutdown();
    CHECK(activate());
    const auto left = test_picture(kW, kH, 131), right = test_picture(kW, kH, 132);
    std::vector<float> near(kCount), far(kCount);
    for (std::size_t i = 0; i < kCount; ++i) {
        near[i] = float(i % 97) / 97.0f;
        far[i] = float(i % 89) / 89.0f;
    }
    const auto near_before = near, far_before = far;
    const std::vector<std::uint32_t> dark_left(kCount, 0xffffffffu), dark_right(kCount);
    const vb_remix::Picture deep[2]{{left.data(), kW, kH, near.data(), dark_left.data()},
                                    {right.data(), kW, kH, far.data(), dark_right.data()}};
    const vb_remix::Picture flat[2]{{left.data(), kW, kH, nullptr, dark_left.data()},
                                    {right.data(), kW, kH}};
    int w = 0, h = 0;
    g_spy.frames.clear();
    CHECK(vb_remix::process_eyes(deep, 2, &w, &h) != nullptr);
    CHECK(vb_remix::process_eyes(flat, 2, &w, &h) != nullptr);
    CHECK(vb_remix::process_eyes(deep, 1, &w, &h) != nullptr);
    CHECK(g_spy.frames.size() == 5);
    if (g_spy.frames.size() != 5) return;
    for (const Frame& frame : g_spy.frames) CHECK(frame.described);
    CHECK(g_spy.frames[0].depth == near && g_spy.frames[1].depth == far);
    CHECK(g_spy.frames[2].depth == std::vector<float>(kCount, 0.0f));
    CHECK(g_spy.frames[3].depth == std::vector<float>(kCount, 0.0f));
    CHECK(g_spy.frames[4].depth == near);
    CHECK(g_spy.frames[0].mask == dark_left.data() && g_spy.frames[1].mask == dark_right.data());
    CHECK(g_spy.frames[2].mask == dark_left.data() && !g_spy.frames[3].mask);
    CHECK(g_spy.frames[4].mask == dark_left.data());
    CHECK(near == near_before && far == far_before);
    CHECK(g_spy.lists == 0 && g_spy.extras_3d == 0);
}

// The second context cannot be made: the first one must not stay behind.
void test_half_failure() {
    const std::size_t lines = line_count(stderr_text());
    vb_remix::shutdown();
    const int created = g_spy.created, destroyed = g_spy.destroyed;
    g_spy.fail_create_at = created + 2;
    char error[128] = {0};
    CHECK(vb_remix::activate_package("test-game", "Test Game", "/packages/test", error,
                                     sizeof(error)) == RRMX_STATUS_PACKAGE_INVALID);
    g_spy.fail_create_at = 0;
    CHECK(std::string(error) == "spy refused this package");
    CHECK(!vb_remix::active());
    CHECK(g_spy.created == created + 2 && g_spy.destroyed == destroyed + 1 && g_spy.live == 0);
    const std::string log = stderr_text();
    CHECK(line_count(log) == lines + 1);
    CHECK(count_of(log, "[vb_remix] package disabled: spy refused this package\n") == 1);
    const auto left = test_picture(kW, kH, 111);
    const vb_remix::Picture eyes[2]{{left.data(), kW, kH}, {left.data(), kW, kH}};
    int w = 0, h = 0;
    CHECK(vb_remix::process_eyes(eyes, 2, &w, &h) == nullptr);
    // No package root at all is refused without asking the core.
    CHECK(vb_remix::activate_package("test-game", "Test Game", "", error, sizeof(error)) ==
          RRMX_STATUS_INVALID_ARGUMENT);
    CHECK(vb_remix::activate_package("test-game", "Test Game", nullptr, error, sizeof(error)) ==
          RRMX_STATUS_INVALID_ARGUMENT);
    CHECK(g_spy.created == created + 2);
    CHECK(line_count(stderr_text()) == lines + 1);
}

void test_shutdown() {
    CHECK(activate());
    const auto left = test_picture(kW, kH, 122);
    const vb_remix::Picture eyes[2]{{left.data(), kW, kH}, {left.data(), kW, kH}};
    int w = 0, h = 0;
    CHECK(vb_remix::process_eyes(eyes, 2, &w, &h) != nullptr);
    const int destroyed = g_spy.destroyed;
    vb_remix::shutdown();
    CHECK(!vb_remix::active());
    CHECK(g_spy.destroyed == destroyed + 2 && g_spy.live == 0);
    vb_remix::shutdown();
    CHECK(g_spy.destroyed == destroyed + 2);
    CHECK(vb_remix::process_eyes(eyes, 2, &w, &h) == nullptr);
    CHECK(g_spy.calls_after_destroy == 0);
}

}  // namespace

int main() {
    if (!capture_stderr()) return 2;
    test_inactive();
    test_two_eyes();
    test_other_sizes_and_scaling();
    test_eyes_stay_a_pair();
    test_reactivation_and_version();
    test_device_loss();
    test_depth();
    test_half_failure();
    test_shutdown();
    return finish("vb-visual-remix-capture-test");
}
