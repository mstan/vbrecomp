// Visual Remix adapter against a real recomp-remix-api implementation.
//   RRMX_TEST_CORE=0  public stub (what a default opted-in build links)
//   RRMX_TEST_CORE=1  public sample core, plus the real mod runtime end to end
//   RRMX_TEST_CORE=2  a core supplied through RECOMP_REMIX_CORE_DIR
#include "vb_remix.h"

#include "recomp_remix_api.h"
#include "remix_test_support.h"

#if RRMX_TEST_CORE == 1
#include "mod_runtime.h"
#include "vb_sha256.h"

extern int g_test_netplay;  // remix_mod_fixture.cpp
#endif

#include <cstring>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace remix_test;

namespace {

const std::string kExamples = RRMX_TEST_EXAMPLES_DIR;
const std::string kSamplePack = kExamples + "/sample-remix-pack";
constexpr char kGameId[] = "example-game-us";
constexpr int kW = 384, kH = 224;  // one Virtual Boy eye

#if RRMX_TEST_CORE == 1
// The whole route a player takes: a data-only package installed in the mod
// catalog, its feature switched on, then the runtime's own mod runtime commits
// the catalog and activates the plugin that vb_remix_mod.cpp registered.
void test_mod_runtime() {
    const fs::path mods = sandbox() / "mods";
    const fs::path package = mods / "packages" / "example.remix" / "1.0.0";
    const fs::path rom_path = sandbox() / "test.vb";
    std::error_code ec;
    fs::create_directories(package, ec);
    CHECK(!ec);
    std::vector<uint8_t> rom(0x400);
    for (std::size_t i = 0; i < rom.size(); ++i) rom[i] = uint8_t(i * 13u + 5u);
    {
        std::ofstream file(rom_path, std::ios::binary | std::ios::trunc);
        file.write(reinterpret_cast<const char*>(rom.data()), std::streamsize(rom.size()));
    }
    uint8_t digest[32] = {0};
    vb_sha256_compute(rom.data(), rom.size(), digest);
    std::string sha256;
    for (uint8_t byte : digest) {
        constexpr char digits[] = "0123456789abcdef";
        sha256 += digits[byte >> 4];
        sha256 += digits[byte & 15];
    }
    CHECK(write_text(package / "manifest.toml", remix_manifest(kGameId, sha256, vb_remix::kPluginId)));
    fs::copy_file(fs::path(kSamplePack) / "remix.json", package / "remix.json", ec);
    CHECK(!ec);

    const std::string mods_text = mods.string(), rom_text = rom_path.string();
    const auto start = [&] {
        return vb_mod_runtime_initialize_c(mods_text.c_str(), kGameId, sha256.c_str()) != 0;
    };
    const auto select = [&](bool enabled) {
        return vb_mod_enable("example.remix", "visual-remix", enabled ? 1 : 0) != 0;
    };
    const auto commit = [&] {
        const bool ok = vb_mod_runtime_commit_c(rom_text.c_str()) != 0;
        if (!ok) std::cout << "commit: " << vb_mod_runtime_last_error_c() << std::endl;
        return ok;
    };
    const std::string log_before = stderr_text();
    const auto left = test_picture(kW, kH, 5), right = test_picture(kW, kH, 6);
    const vb_remix::Picture eyes[2]{{left.data(), kW, kH}, {right.data(), kW, kH}};
    int w = 0, h = 0;
    char path[1024] = "";

    // Installed but not enabled (the default): nothing happens at all.
    CHECK(start());
    CHECK(commit());
    vb_mod_runtime_activate_plugins_c();
    CHECK(!vb_remix::active());
    CHECK(vb_remix::process_eyes(eyes, 2, &w, &h) == nullptr);
    CHECK(!vb_mod_asset("manifest.toml", path, sizeof(path)));  // only inside a callback
    CHECK(stderr_text() == log_before);

    // Enabled: both eyes activate from the committed package's own root.
    CHECK(select(true));
    CHECK(!vb_remix::active());  // staged only, nothing is committed yet
    CHECK(commit());
    vb_mod_runtime_activate_plugins_c();
    CHECK(vb_remix::active());
    CHECK(vb_remix::process_eyes(eyes, 2, &w, &h) != nullptr);
    CHECK(w == kW * 2 && h == kH * 2);  // the sample pack asks for hd_scale 2
    CHECK(vb_remix::process_eyes(eyes, 1, &w, &h) != nullptr);
    CHECK(w == kW * 2 && h == kH * 2);
    // Another activation round of the same plan keeps the remix on.
    vb_mod_runtime_activate_plugins_c();
    CHECK(vb_remix::active());
    // A new process finds the saved choice and activates again.
    CHECK(start());
    CHECK(commit());
    vb_mod_runtime_activate_plugins_c();
    CHECK(vb_remix::active());
    // Leaving the game deactivates mods, and the remix with them.
    vb_mod_runtime_deactivate();
    CHECK(!vb_remix::active());
    vb_mod_runtime_activate_plugins_c();
    CHECK(vb_remix::active());
    CHECK(stderr_text() == log_before);

    // Disabled again: the next activation round clears it.
    CHECK(select(false));
    CHECK(commit());
    vb_mod_runtime_activate_plugins_c();
    CHECK(!vb_remix::active());
    CHECK(vb_remix::process_eyes(eyes, 2, &w, &h) == nullptr);
    CHECK(stderr_text() == log_before);

    // A network match: the package is still accepted, the remix never runs.
    g_test_netplay = 1;
    CHECK(select(true));
    CHECK(commit());
    vb_mod_runtime_activate_plugins_c();
    CHECK(!vb_remix::active());
    CHECK(vb_remix::process_eyes(eyes, 2, &w, &h) == nullptr);
    std::string log = stderr_text();
    CHECK(line_count(log) == line_count(log_before) + 1);
    CHECK(count_of(log, "[vb_remix] Visual Remix is off in network matches. Running normally.\n") == 1);
    g_test_netplay = 0;

    // A package whose remix.json names another game passes the mod runtime's
    // own target check and is then refused by the remix core.
    CHECK(write_text(package / "remix.json",
        "{\"schema_version\": 1, \"name\": \"Wrong\", \"game_id\": \"another-game\", \"overrides\": []}\n"));
    CHECK(commit());
    vb_mod_runtime_activate_plugins_c();
    CHECK(!vb_remix::active());
    log = stderr_text();
    CHECK(line_count(log) == line_count(log_before) + 2);
    CHECK(count_of(log, "[vb_remix] package disabled: ") ==
          count_of(log_before, "[vb_remix] package disabled: ") + 1);

    // A package with no remix.json at all fails closed the same way.
    fs::remove(package / "remix.json", ec);
    CHECK(!ec);
    CHECK(commit());
    vb_mod_runtime_activate_plugins_c();
    CHECK(!vb_remix::active());
    log = stderr_text();
    CHECK(line_count(log) == line_count(log_before) + 3);
    CHECK(count_of(log, "[vb_remix] ") == count_of(log_before, "[vb_remix] ") + 3);
    vb_mod_runtime_deactivate();
}
#endif

}  // namespace

int main() {
    if (!capture_stderr()) return 2;
    const auto left = test_picture(kW, kH, 9), right = test_picture(kW, kH, 10);
    const std::vector<std::uint32_t> left_original = left, right_original = right;
    const vb_remix::Picture eyes[2]{{left.data(), kW, kH}, {right.data(), kW, kH}};
    int w = 9, h = 9;

    // Nothing enabled: one check, no output, no log line, no core call.
    CHECK(!vb_remix::active());
    CHECK(vb_remix::process_eyes(eyes, 1, &w, &h) == nullptr);
    CHECK(vb_remix::process_eyes(eyes, 2, &w, &h) == nullptr);
    CHECK(w == 9 && h == 9);
    vb_remix::shutdown();  // harmless when idle
    CHECK(stderr_text().empty());

    char version[64] = "untouched";
    char error[256] = "";

#if RRMX_TEST_CORE == 0
    // No core: the caller's version string comes back as the same pointer.
    const char* base = "1.2.3";
    CHECK(vb_remix::format_build_version(base, version, sizeof(version)) == base);
    CHECK(vb_remix::format_build_version(nullptr, version, sizeof(version)) == nullptr);
    CHECK(std::string(version) == "untouched");

    // A player enabled a remix package on a build without a core: one plain
    // notice, then the game runs normally.
    CHECK(vb_remix::activate_package(kGameId, "Example Game", kSamplePack.c_str(),
                                     error, sizeof(error)) == RRMX_STATUS_CORE_ABSENT);
    CHECK(error[0] != '\0');
    CHECK(!vb_remix::active());
    CHECK(vb_remix::process_eyes(eyes, 2, &w, &h) == nullptr);
    const std::string log = stderr_text();
    CHECK(count_of(log, "[vb_remix] ") == 1 && line_count(log) == 1);
    CHECK(count_of(log, "Running normally.") == 1);
#else
    RrmxBuildInfo info{};
    rrmx_api_get_build_info(&info);
    CHECK(info.core_present && info.version_tag && info.version_tag[0]);
    CHECK(std::string(vb_remix::format_build_version("1.2.3", version, sizeof(version))) ==
          std::string("1.2.3+") + info.version_tag);

    // Packages that must fail closed, each with exactly one log line.
    struct Bad {
        const char* game;
        std::string root;
    };
    const Bad bad[] = {
        {kGameId, kExamples + "/malformed-remix-pack/bad_json"},
        {kGameId, kExamples + "/malformed-remix-pack/bad_path"},
        {kGameId, kExamples + "/malformed-remix-pack/bad_version"},
        {kGameId, kExamples + "/no-such-pack"},
        {"another-game", kSamplePack},
    };
    std::size_t expected_lines = 0;
    for (const Bad& item : bad) {
        error[0] = '\0';
        const int status = vb_remix::activate_package(item.game, "Example Game", item.root.c_str(),
                                                      error, sizeof(error));
        CHECK(status != RRMX_STATUS_OK);
        CHECK(error[0] != '\0');
        CHECK(!vb_remix::active());
        CHECK(vb_remix::process_eyes(eyes, 2, &w, &h) == nullptr);
        ++expected_lines;
        CHECK(line_count(stderr_text()) == expected_lines);
    }
    CHECK(vb_remix::activate_package(kGameId, "Example Game", nullptr, error, sizeof(error)) ==
          RRMX_STATUS_INVALID_ARGUMENT);
    CHECK(count_of(stderr_text(), "[vb_remix] ") == expected_lines);

    const int status = vb_remix::activate_package(kGameId, "Example Game", kSamplePack.c_str(),
                                                  error, sizeof(error));
#if RRMX_TEST_CORE == 2
    // A GPU core may find no usable device on a headless machine. That is a
    // plain notice, never a failure to run.
    if (status == RRMX_STATUS_PLATFORM_UNSUPPORTED) {
        CHECK(!vb_remix::active());
        CHECK(count_of(stderr_text(), "Running normally.") == 1);
        std::cout << "vb-visual-remix-core-test: platform unsupported here, notice path checked"
                  << std::endl;
        return finish("vb-visual-remix-core-test");
    }
#endif
    CHECK(status == RRMX_STATUS_OK);
    CHECK(vb_remix::active());
    if (vb_remix::active()) {
        for (int count = 1; count <= vb_remix::kEyes; ++count) {
            const std::uint32_t* out = vb_remix::process_eyes(eyes, count, &w, &h);
            CHECK(out != nullptr);
            CHECK(w >= kW && h >= kH && w % kW == 0 && h % kH == 0 && w / kW == h / kH);
            // The input pictures are read-only.
            CHECK(left == left_original && right == right_original);
            const std::size_t total = std::size_t(w) * std::size_t(h) * std::size_t(count);
            bool opaque = out != nullptr;
            for (std::size_t i = 0; opaque && i < total; ++i) opaque = (out[i] >> 24) == 0xffu;
            CHECK(opaque);
            // Same input, same output: presentation is repeatable.
            std::vector<std::uint32_t> first;
            if (out) first.assign(out, out + total);
            int w2 = 0, h2 = 0;
            const std::uint32_t* again = vb_remix::process_eyes(eyes, count, &w2, &h2);
            CHECK(again && w2 == w && h2 == h &&
                  std::memcmp(again, first.data(), first.size() * sizeof(std::uint32_t)) == 0);
        }
        // Other picture sizes (a widened view) pass through too.
        int w2 = 0, h2 = 0;
        const auto wide = test_picture(512, kH, 3);
        const vb_remix::Picture wide_eyes[2]{{wide.data(), 512, kH}, {wide.data(), 512, kH}};
        CHECK(vb_remix::process_eyes(wide_eyes, 2, &w2, &h2) != nullptr);
        CHECK(w2 >= 512 && h2 >= kH);
        // Refused input never reaches the core.
        const vb_remix::Picture no_pixels[2]{{nullptr, kW, kH}, {right.data(), kW, kH}};
        CHECK(vb_remix::process_eyes(no_pixels, 2, &w2, &h2) == nullptr);
        CHECK(vb_remix::process_eyes(eyes, 3, &w2, &h2) == nullptr);
        CHECK(vb_remix::process_eyes(eyes, 2, nullptr, &h2) == nullptr);
    }
    // Activating again replaces the previous contexts; shutdown is repeatable.
    CHECK(vb_remix::activate_package(kGameId, "Example Game", kSamplePack.c_str(), nullptr, 0) ==
          RRMX_STATUS_OK);
    vb_remix::shutdown();
    vb_remix::shutdown();
    CHECK(!vb_remix::active());
    CHECK(vb_remix::process_eyes(eyes, 2, &w, &h) == nullptr);
    CHECK(line_count(stderr_text()) == expected_lines);
#endif

#if RRMX_TEST_CORE == 1
    test_mod_runtime();
#endif

#if RRMX_TEST_CORE == 0
    return finish("vb-visual-remix-stub-test");
#elif RRMX_TEST_CORE == 1
    return finish("vb-visual-remix-sample-test");
#else
    return finish("vb-visual-remix-core-test");
#endif
}
