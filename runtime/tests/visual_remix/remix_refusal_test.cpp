// An executable built without the Visual Remix adapter must refuse an enabled
// remix package, not ignore it. This test is that executable in small: the
// real mod runtime with no remix code linked, so nothing registers the plugin.
#include "mod_runtime.h"
#include "vb_sha256.h"

#include "remix_test_support.h"

#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace remix_test;

int main() {
    constexpr char kGameId[] = "example-game-us";
    const fs::path mods = sandbox() / "mods";
    const fs::path package = mods / "packages" / "example.remix" / "1.0.0";
    const fs::path rom_path = sandbox() / "test.vb";
    std::error_code ec;
    fs::create_directories(package, ec);
    CHECK(!ec);
    const std::vector<uint8_t> rom(0x400, 0x5a);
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
    CHECK(write_text(package / "manifest.toml",
                     remix_manifest(kGameId, sha256, "vbrecomp.visual_remix")));
    CHECK(write_text(package / "remix.json",
        "{\"schema_version\": 1, \"name\": \"Example\", \"game_id\": \"example-game-us\", \"overrides\": []}\n"));

    const std::string mods_text = mods.string(), rom_text = rom_path.string();
    CHECK(vb_mod_runtime_initialize_c(mods_text.c_str(), kGameId, sha256.c_str()));
    // Installed and left off: the game starts.
    CHECK(vb_mod_runtime_commit_c(rom_text.c_str()));
    // Switched on: the plan cannot be committed, so the game does not start
    // with a remix package it would silently not apply.
    CHECK(vb_mod_enable("example.remix", "visual-remix", 1));
    CHECK(!vb_mod_runtime_commit_c(rom_text.c_str()));
    CHECK(std::string(vb_mod_runtime_last_error_c()).find("conflicts") != std::string::npos);
    vb_mod_runtime_activate_plugins_c();
    // Switched off again: the game starts.
    CHECK(vb_mod_enable("example.remix", "visual-remix", 0));
    CHECK(vb_mod_runtime_commit_c(rom_text.c_str()));
    vb_mod_runtime_deactivate();
    return finish("vb-visual-remix-refusal-test");
}
