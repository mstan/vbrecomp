// The stereo depth of the displayed picture, against the pictures themselves:
// each world draws one marker, and the recorded distance has to be the distance
// between the marker in the left and in the right eye picture. Uses the real
// viewport replay; the VIP side is a small stand-in below.
#include "vb_remix.h"

#include "remix_test_support.h"
#include "renderer.h"
#include "savestate.h"
#include "viewport.h"

#include <algorithm>
#include <cstring>
#include <vector>

using namespace remix_test;

namespace {

constexpr int kW = VB_RENDER_WIDTH, kH = VB_RENDER_HEIGHT;
constexpr std::size_t kCount = VB_RENDER_PIXELS;

int g_slot = 0;
int g_settled = 0;
std::vector<std::uint8_t> g_shown[2][2];  // [slot][eye]: the VIP framebuffer

}  // namespace

extern "C" {
int vb_vip_display_fb(void) { return g_slot; }
uint32_t vb_vip_frame_seq(void) { return 1; }
void vb_vip_column_argb(int, uint32_t colors[96][4]) {
    for (int g = 0; g < 96; ++g)
        for (int i = 0; i < 4; ++i) colors[g][i] = 0xff000000u | unsigned(i * 80) << 16;
}
void vb_vip_copy_levels(int eye, uint8_t* levels) {
    std::copy(g_shown[g_slot][eye].begin(), g_shown[g_slot][eye].end(), levels);
}
const uint8_t* vb_vip_shadow(void) {
    ++g_settled;
    return nullptr;
}
}

namespace {

struct Scene {
    std::vector<std::uint16_t> dram = std::vector<std::uint16_t>(65536);
    std::vector<std::uint16_t> chars = std::vector<std::uint16_t>(16384);
    std::uint16_t spt[4] = {0, 0, 0, 3};
    std::uint16_t* world(int w) { return dram.data() + 0x1d800 / 2 + w * 16; }
    std::uint16_t* object(int o) { return dram.data() + 0x1e000 / 2 + o * 4; }
};

// World 31: background, gp. 30: background, gp and mp. 29: H-bias. 28: affine.
// 27: objects. Every marker is an 8x8 tile in rows of its own.
Scene make_scene(int step) {
    Scene s;
    for (int v = 0; v < 8; ++v) s.chars[8 + v] = 0xffff;  // tile 1: solid
    auto background = [&](int w, int mode, int gx, int gp, int gy, int mp) {
        std::uint16_t* p = s.world(w);
        p[0] = std::uint16_t(0xc000 | mode << 12 | (w - 24));
        p[1] = std::uint16_t(gx);
        p[2] = std::uint16_t(gp & 0x1ff);
        p[3] = std::uint16_t(gy);
        p[4] = 0;
        p[5] = std::uint16_t(mp & 0x1ff);
        p[6] = 0;
        p[7] = 300;
        p[8] = 7;
        p[10] = 0xffff;                               // a transparent cell
        s.dram[std::size_t(w - 24) << 12 | 16] = 1;   // the marker, 128 texels in
    };
    background(31, 0, 20, 9 + step, 16, 0);
    background(30, 0, 20, 4, 48, -3 + step);
    background(29, 1, 20, 1, 80, 2);
    s.world(29)[9] = 0x2000;
    for (int y = 0; y < 8; ++y) {
        s.dram[0x2000 + y * 2] = std::uint16_t(y);           // left
        s.dram[0x2000 + y * 2 + 1] = std::uint16_t(-2 * y);  // right
    }
    background(28, 2, 20, 2, 112, 0);
    s.world(28)[9] = 0x3000;
    for (int y = 0; y < 8; ++y) {
        std::uint16_t* p = s.dram.data() + 0x3000 + y * 8;
        p[0] = 0;
        p[1] = std::uint16_t(y < 4 ? 5 : -6);  // the distance changes inside the marker
        p[2] = std::uint16_t(y * 8);           // 13.3 fixed point
        p[3] = 512;
    }
    s.world(27)[0] = 0xf000;
    s.spt[3] = 1;
    s.spt[2] = 1023;
    const int jx[2] = {60, 200}, jp[2] = {-7, 12};
    for (int o = 0; o < 2; ++o) {
        s.object(o)[0] = std::uint16_t(jx[o]);
        s.object(o)[1] = std::uint16_t(0xc000 | (jp[o] & 0x3fff));
        s.object(o)[2] = std::uint16_t(144 + o * 16);
        s.object(o)[3] = 1;
    }
    s.world(26)[0] = 0x40;
    return s;
}

// What the VIP does with a drawn frame: capture the inputs row by row, and
// have the finished levels in its framebuffer.
void draw(const Scene& s, int slot) {
    static const std::uint8_t palette[4][4] = {{0, 1, 2, 3}, {0, 1, 2, 3}, {0, 1, 2, 3}, {0, 1, 2, 3}};
    static const std::uint16_t suppress[1024] = {};
    for (int row = 0; row < 28; ++row)
        vb_viewport_capture(slot, row, s.dram.data(), s.chars.data(), s.spt, palette, palette, 0, suppress);
    std::vector<std::uint32_t> argb(kCount);
    std::vector<std::uint16_t> worlds(kCount);
    std::vector<VbSourceTexel> sources(kCount);
    for (int eye = 0; eye < 2; ++eye) {
        g_shown[slot][eye].assign(kCount, 0);
        (void)vb_viewport_render(slot, eye, kW, argb.data(), g_shown[slot][eye].data(), worlds.data(),
                                 sources.data());
    }
}

struct Eyes {
    std::vector<std::uint32_t> pixels = std::vector<std::uint32_t>(kCount);
    vb_remix::Picture picture[2]{{pixels.data(), kW, kH}, {pixels.data(), kW, kH}};
};

// Exactly the pixels at level 0 of the displayed framebuffer.
void check_unlit(const Eyes& eyes, int count) {
    for (int eye = 0; eye < count; ++eye) {
        CHECK(eyes.picture[eye].unlit != nullptr);
        if (!eyes.picture[eye].unlit) return;
        std::size_t wrong = 0;
        for (std::size_t i = 0; i < kCount; ++i)
            wrong += (eyes.picture[eye].unlit[i] != 0) != (g_shown[g_slot][eye][i] == 0);
        CHECK(wrong == 0);
    }
}

int first_level(int slot, int eye, int y, int from, int to) {
    for (int x = from; x < to; ++x)
        if (g_shown[slot][eye][std::size_t(y) * kW + x]) return x;
    return -1;
}

void test_nothing_until_used() {
    std::uint64_t before = 0, after = 0;
    vb_viewport_capture_costs(&before, nullptr);
    draw(make_scene(0), 0);
    vb_viewport_capture_costs(&after, nullptr);
    CHECK(before == after);
    vb_remix::stop_depth();
    CHECK(g_settled == 0);
}

void test_depth_is_the_distance_between_the_eyes() {
    Eyes eyes;
    // The frame on screen was drawn before anyone listened: flat.
    CHECK(!vb_remix::describe_depth(eyes.picture, 2));
    CHECK(!eyes.picture[0].depth && !eyes.picture[1].depth);
    check_unlit(eyes, 2);  // the framebuffer is known all the same
    for (int step = 0; step < 3; ++step) {
        draw(make_scene(step), 0);
        CHECK(vb_remix::describe_depth(eyes.picture, 2));
        if (!eyes.picture[0].depth || !eyes.picture[1].depth) return;
        int rows = 0;
        std::vector<int> distances;
        for (int y = 0; y < kH; ++y) {
            const int left = first_level(0, 0, y, 0, kW), right = first_level(0, 1, y, 0, kW);
            CHECK((left < 0) == (right < 0));
            if (left < 0 || right < 0) continue;
            ++rows;
            distances.push_back(right - left);
            const float expected = vb_remix::parallax_depth(right - left);
            CHECK(eyes.picture[0].depth[std::size_t(y) * kW + left] == expected);
            CHECK(eyes.picture[1].depth[std::size_t(y) * kW + right] == expected);
        }
        CHECK(rows == 48);
        std::sort(distances.begin(), distances.end());
        CHECK(std::unique(distances.begin(), distances.end()) - distances.begin() >= 8);
        // Nothing drawn there: the far plane, except beside the art, which
        // must not get a far edge from a filter.
        for (int eye = 0; eye < 2; ++eye)
            for (int y = 0; y < kH; ++y)
                for (int x = 0; x < kW; ++x) {
                    const std::size_t at = std::size_t(y) * kW + x;
                    if (g_shown[0][eye][at]) continue;
                    float expected = 1.0f;
                    for (int ny = std::max(y - 1, 0); ny <= std::min(y + 1, kH - 1); ++ny)
                        for (int nx = std::max(x - 1, 0); nx <= std::min(x + 1, kW - 1); ++nx)
                            if (g_shown[0][eye][std::size_t(ny) * kW + nx])
                                expected = std::min(expected,
                                                    eyes.picture[eye].depth[std::size_t(ny) * kW + nx]);
                    CHECK(eyes.picture[eye].depth[at] == expected);
                }
        check_unlit(eyes, 2);
    }
}

void test_displayed_frame_not_the_next_one() {
    Eyes eyes;
    draw(make_scene(0), 0);
    draw(make_scene(2), 1);
    g_slot = 0;
    CHECK(vb_remix::describe_depth(eyes.picture, 2));
    const std::vector<float> first(eyes.picture[0].depth, eyes.picture[0].depth + kCount);
    draw(make_scene(1), 1);  // the VIP draws the hidden buffer
    CHECK(vb_remix::describe_depth(eyes.picture, 2));
    CHECK(std::equal(first.begin(), first.end(), eyes.picture[0].depth));
    g_slot = 1;
    CHECK(vb_remix::describe_depth(eyes.picture, 2));
    CHECK(!std::equal(first.begin(), first.end(), eyes.picture[0].depth));
    g_slot = 0;
}

void test_flat_when_not_certain() {
    Eyes eyes;
    draw(make_scene(0), 0);
    CHECK(vb_remix::describe_depth(eyes.picture, 1));
    // The program changed one pixel of the right eye itself: neither eye.
    g_shown[0][1][1234] ^= 1;
    CHECK(!vb_remix::describe_depth(eyes.picture, 2));
    CHECK(!eyes.picture[0].depth && !eyes.picture[1].depth);
    check_unlit(eyes, 2);
    // One distance everywhere: a flat picture.
    Scene menu = make_scene(0);
    menu.world(30)[0] = 0x40;
    draw(menu, 0);
    CHECK(!vb_remix::describe_depth(eyes.picture, 2));
    check_unlit(eyes, 2);
    // Nothing drawn at all.
    menu.world(31)[0] = 0x40;
    draw(menu, 0);
    CHECK(!vb_remix::describe_depth(eyes.picture, 2));
    // Not a picture of the VIP.
    draw(make_scene(0), 0);
    eyes.picture[0].height = eyes.picture[1].height = 100;
    CHECK(!vb_remix::describe_depth(eyes.picture, 2));
    CHECK(!eyes.picture[0].unlit && !eyes.picture[1].unlit);
    CHECK(!vb_remix::describe_depth(eyes.picture, 0));
    CHECK(!vb_remix::describe_depth(nullptr, 2));
}

std::uint16_t g_added_cell = 1;
std::uint16_t g_added_chars[16];
bool g_added_pair = true;

int classify(const VbViewportScene*, void*) { return 1; }
void arrange(const VbViewportScene*, int, int, VbViewportLayout* layout, void*) {
    // Move the picture margin, one object, and add a sprite of the title's own.
    layout->camera_shift_x = 3;
    layout->object_shift[0] = 10;
    layout->sprite_count = g_added_pair ? 2 : 1;
    for (int eye = 0; eye < 2; ++eye)
        layout->sprites[eye] = {27, eye, eye ? 91 : 100, 200, 1, 1, 2, &g_added_cell, g_added_chars};
}

void test_wide_picture() {
    constexpr int kWide = 512;
    std::fill(g_added_chars + 8, g_added_chars + 16, std::uint16_t(0xffff));
    vb_viewport_track();
    CHECK(vb_viewport_register("test", 16, 7, 0, classify, arrange, nullptr));
    draw(make_scene(0), 0);
    std::vector<std::uint32_t> pixels(std::size_t(kWide) * kH), argb(pixels.size());
    std::vector<std::uint8_t> levels(pixels.size());
    std::vector<std::uint16_t> worlds(pixels.size());
    std::vector<VbSourceTexel> sources(pixels.size());
    vb_remix::Picture eyes[2]{{pixels.data(), kWide, kH}, {pixels.data(), kWide, kH}};
    CHECK(vb_remix::describe_depth(eyes, 2));
    if (!eyes[0].depth || !eyes[1].depth) return;
    std::vector<int> found[2];
    for (int eye = 0; eye < 2; ++eye) {
        CHECK(vb_viewport_render(0, eye, kWide, argb.data(), levels.data(), worlds.data(), sources.data()));
        CHECK(eyes[eye].unlit != nullptr);
        if (!eyes[eye].unlit) return;
        std::size_t wrong = 0;
        for (std::size_t i = 0; i < levels.size(); ++i) wrong += (eyes[eye].unlit[i] != 0) != (levels[i] == 0);
        CHECK(wrong == 0);
        for (int y = 0; y < kH; ++y) {
            const auto row = levels.begin() + y * kWide;
            const auto at = std::find_if(row, row + kWide, [](std::uint8_t v) { return v != 0; });
            found[eye].push_back(at == row + kWide ? -1 : int(at - row));
        }
    }
    int rows = 0;
    for (int y = 0; y < kH; ++y) {
        if (found[0][y] < 0) continue;
        ++rows;
        const float expected = vb_remix::parallax_depth(found[1][y] - found[0][y]);
        CHECK(eyes[0].depth[std::size_t(y) * kWide + found[0][y]] == expected);
        CHECK(eyes[1].depth[std::size_t(y) * kWide + found[1][y]] == expected);
    }
    CHECK(rows == 56);
    // An added sprite with no partner in the other eye has no known distance.
    g_added_pair = false;
    CHECK(!vb_remix::describe_depth(eyes, 2));
    g_added_pair = true;
    vb_viewport_reset();
}

void test_stop() {
    vb_remix::stop_depth();
    CHECK(g_settled == 1);
    vb_remix::stop_depth();
    CHECK(g_settled == 1);
}

void test_range() {
    CHECK(vb_remix::parallax_depth(0) == vb_remix::kScreenDepth);
    CHECK(vb_remix::parallax_depth(-4096) == 0.0f && vb_remix::parallax_depth(4096) == 1.0f);
    for (int p = -40; p < 40; ++p) CHECK(vb_remix::parallax_depth(p) <= vb_remix::parallax_depth(p + 1));
    CHECK(vb_remix::parallax_depth(1) > vb_remix::parallax_depth(0));
    CHECK(vb_remix::parallax_depth(-1) < vb_remix::parallax_depth(0));
}

}  // namespace

int main() {
    vb_viewport_clear_frames();  // as vb_vip_init does
    test_range();
    test_nothing_until_used();
    test_depth_is_the_distance_between_the_eyes();
    test_displayed_frame_not_the_next_one();
    test_flat_when_not_certain();
    test_stop();
    test_wide_picture();
    return finish("vb-visual-remix-depth-test");
}
