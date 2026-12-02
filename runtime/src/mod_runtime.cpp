/* Adapted from snesrecomp runner/src/mod_runtime.cpp, Copyright 2026 Matthew Stan.
 * This file remains under PolyForm Noncommercial 1.0.0; see ../licenses/snes-mod-runtime.txt.
 * VB adaptation: exact ROM hashing; no SNES APU/SRAM/MSU policy. */
#include "mod_runtime.h"
#include <recomp_mod/archive.hpp>
#include "recomp_mod.h"
#include "diagnostics_service.h"
#if VB_RUNTIME_HAVE_NETPLAY && defined(RECOMP_LAUNCHER)
#include "recomp_netplay_host.h"
#endif

#include "vb_crc32.h"
#include "vb_sha256.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace fs = std::filesystem;

namespace VBRecomp {
namespace {

constexpr uint64_t kMaxArchiveBytes = 256ull * 1024ull * 1024ull;
constexpr uint32_t kMaxArchiveFiles = 4096;

enum class OptionType {
    Boolean,
    Choice,
    Integer,
};

struct Choice {
    std::string value;
    std::string label;
};

struct Option {
    std::string feature_id;
    std::string id;
    std::string label;
    std::string description;
    std::string group;
    OptionType type = OptionType::Boolean;
    std::string default_value = "false";
    int64_t min_value = 0;
    int64_t max_value = 1;
    int64_t step = 1;
    std::vector<Choice> choices;
};

struct Feature {
    std::string id;
    std::string name;
    std::string description;
    std::string group = "General";
    bool default_enabled = false;
    std::string channel = "stable";
    std::vector<std::string> plugins;
};

struct Target {
    std::string game_id;
    std::string rom_sha256;
};

struct Resource {
    std::string feature_id;
    std::string id;
    std::string label;
    std::string description;
    std::string format;
    std::string sha256;
    std::string file_patterns;
    std::string file_description;
    uint64_t size = 0;
    bool required = true;
};

struct Package {
    uint32_t format_version = 0;
    std::string id;
    std::string version;
    std::string name;
    std::string author;
    std::string description;
    std::string license;
    fs::path root;
    std::vector<Target> targets;
    std::vector<Feature> features;
    std::vector<Option> options;
    std::vector<Resource> resources;
};

struct FeatureSelection {
    bool enabled = false;
    bool has_enabled = false;
    std::map<std::string, std::string> values;
    std::map<std::string, std::string> resources;
};

struct PackageSelection {
    std::string version;
    std::map<std::string, FeatureSelection> features;
};

struct Diagnostic {
    std::string package_id;
    std::string feature_id;
    std::string related_package_id;
    std::string related_feature_id;
    std::string resource;
    std::string message;
};

struct ResolvedPlugin {
    std::string id;
    std::string package_id;
    std::string feature_id;
    VBModActivationCallback callback = nullptr;
    std::map<std::string, std::string> options;
    fs::path root;
    std::map<std::string, std::string> resources;
};

struct Validation {
    bool ok = true;
    std::vector<Diagnostic> diagnostics;
    std::vector<ResolvedPlugin> plugins;
};

struct RegisteredPlugin {
    VBModActivationCallback activation = nullptr;
    std::string resource;
};

std::map<std::string, RegisteredPlugin>& registered_plugins() {
    static std::map<std::string, RegisteredPlugin> value;
    return value;
}

std::vector<VBModActivationCallback>& reset_callbacks() {
    static std::vector<VBModActivationCallback> value;
    return value;
}

std::vector<VBModCatalogCallback>& catalog_callbacks() {
    static std::vector<VBModCatalogCallback> value;
    return value;
}

std::vector<VBModFrameCallback>& frame_callbacks() {
    static std::vector<VBModFrameCallback> value;
    return value;
}

struct Runtime {
    fs::path root;
    std::string game_id;
    std::string rom_sha256;
    std::map<std::string, std::map<std::string, Package>> packages;
    std::map<std::string, PackageSelection> selections;
    std::map<std::string, PackageSelection> offline_selections;
    bool netplay_selection = false;
    Validation validation;
    Validation committed;
    std::string error;
    bool initialized = false;
    bool committed_ready = false;
    std::array<uint8_t,32> committed_identity{};
    const ResolvedPlugin* activating = nullptr;
};

Runtime& state() {
    static Runtime value;
    return value;
}

void set_error(std::string* out, const std::string& value) {
    if (out) *out = value;
}

std::string trim(std::string value) {
    auto not_space = [](unsigned char c) { return !std::isspace(c); };
    value.erase(value.begin(),
                std::find_if(value.begin(), value.end(), not_space));
    value.erase(std::find_if(value.rbegin(), value.rend(), not_space).base(),
                value.end());
    return value;
}

std::string strip_comment(const std::string& line) {
    bool quoted = false;
    bool escape = false;
    for (size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (escape) {
            escape = false;
            continue;
        }
        if (quoted && c == '\\') {
            escape = true;
            continue;
        }
        if (c == '"') quoted = !quoted;
        if (c == '#' && !quoted) return line.substr(0, i);
    }
    return line;
}

bool parse_string(const std::string& text, std::string& out) {
    const std::string value = trim(text);
    if (value.size() < 2 || value.front() != '"' || value.back() != '"')
        return false;
    out.clear();
    for (size_t i = 1; i + 1 < value.size(); ++i) {
        char c = value[i];
        if (c != '\\') {
            out.push_back(c);
            continue;
        }
        if (++i + 1 >= value.size()) return false;
        switch (value[i]) {
            case '\\': out.push_back('\\'); break;
            case '"': out.push_back('"'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            default: return false;
        }
    }
    return true;
}

bool parse_bool(const std::string& text, bool& out) {
    const std::string value = trim(text);
    if (value == "true") {
        out = true;
        return true;
    }
    if (value == "false") {
        out = false;
        return true;
    }
    return false;
}

bool parse_int(const std::string& text, int64_t& out) {
    const std::string value = trim(text);
    if (value.empty()) return false;
    char* end = nullptr;
    errno = 0;
    const long long parsed = std::strtoll(value.c_str(), &end, 10);
    if (errno || !end || *end != '\0') return false;
    out = static_cast<int64_t>(parsed);
    return true;
}

bool valid_id(const std::string& value) {
    if (value.empty() || value.size() > 96 ||
        value.front() == '.' || value.back() == '.')
        return false;
    for (unsigned char c : value) {
        if (!(std::islower(c) || std::isdigit(c) ||
              c == '.' || c == '-' || c == '_'))
            return false;
    }
    const auto stem = value.substr(0, value.find('.'));
    if (stem == "con" || stem == "prn" || stem == "aux" || stem == "nul") return false;
    if (stem.size() == 4 && (stem.rfind("com", 0) == 0 || stem.rfind("lpt", 0) == 0)
        && stem[3] >= '1' && stem[3] <= '9') return false;
    return true;
}

bool valid_sha256(const std::string& value) {
    return value.size() == 64 &&
        std::all_of(value.begin(), value.end(), [](unsigned char c) {
            return std::isdigit(c) || (c >= 'a' && c <= 'f');
        });
}


const Feature* find_feature(const Package& package,
                            const std::string& feature_id) {
    const auto it = std::find_if(
        package.features.begin(), package.features.end(),
        [&](const Feature& feature) { return feature.id == feature_id; });
    return it == package.features.end() ? nullptr : &*it;
}

const Option* find_option(const Package& package,
                          const std::string& feature_id,
                          const std::string& option_id) {
    const auto it = std::find_if(
        package.options.begin(), package.options.end(),
        [&](const Option& option) {
            return option.feature_id == feature_id && option.id == option_id;
        });
    return it == package.options.end() ? nullptr : &*it;
}

const Resource* find_resource(const Package& package,
                              const std::string& feature_id,
                              const std::string& resource_id) {
    const auto it = std::find_if(
        package.resources.begin(), package.resources.end(),
        [&](const Resource& resource) {
            return resource.feature_id == feature_id &&
                   resource.id == resource_id;
        });
    return it == package.resources.end() ? nullptr : &*it;
}

bool validate_option_value(const Option& option, const std::string& value,
                           std::string* error) {
    if (option.type == OptionType::Boolean) {
        if (value == "true" || value == "false") return true;
        set_error(error, option.label + " must be true or false");
        return false;
    }
    if (option.type == OptionType::Choice) {
        const bool found = std::any_of(
            option.choices.begin(), option.choices.end(),
            [&](const Choice& choice) { return choice.value == value; });
        if (found) return true;
        set_error(error, option.label + " has an unknown choice");
        return false;
    }
    int64_t parsed = 0;
    if (!parse_int(value, parsed) ||
        parsed < option.min_value || parsed > option.max_value ||
        option.step <= 0 ||
        (uint64_t(parsed) - uint64_t(option.min_value)) % uint64_t(option.step) != 0) {
        set_error(error, option.label + " is outside its allowed range");
        return false;
    }
    return true;
}

bool resource_is_directory(const Resource& resource) {
    return resource.format == "directory" || resource.format == "folder";
}

bool read_manifest(const fs::path& path, Package& out, std::string* error) {
    std::ifstream file(path);
    if (!file) {
        set_error(error, "cannot open manifest: " + path.string());
        return false;
    }

    enum class Section {
        Package,
        Target,
        Feature,
        Option,
        Choice,
        Plugin,
        Resource,
    };
    Section section = Section::Package;
    Target* target = nullptr;
    Feature* feature = nullptr;
    Option* option = nullptr;
    Choice* choice = nullptr;
    Resource* resource = nullptr;
    std::string plugin_feature;
    std::string plugin_id;

    auto finish_plugin = [&]() -> bool {
        if (plugin_feature.empty() && plugin_id.empty()) return true;
        Feature* owner = nullptr;
        for (Feature& candidate : out.features) {
            if (candidate.id == plugin_feature) {
                owner = &candidate;
                break;
            }
        }
        if (!owner || !valid_id(plugin_id)) {
            set_error(error, "plugin has an invalid feature or id");
            return false;
        }
        owner->plugins.push_back(plugin_id);
        plugin_feature.clear();
        plugin_id.clear();
        return true;
    };

    std::string raw;
    size_t line_number = 0;
    while (std::getline(file, raw)) {
        ++line_number;
        std::string line = trim(strip_comment(raw));
        if (line.empty()) continue;
        if (line.rfind("[[", 0) == 0 &&
            line.size() >= 4 &&
            line.substr(line.size() - 2) == "]]") {
            if (section == Section::Plugin && !finish_plugin()) return false;
            const std::string name = trim(line.substr(2, line.size() - 4));
            target = nullptr;
            feature = nullptr;
            option = nullptr;
            choice = nullptr;
            resource = nullptr;
            if (name == "target") {
                section = Section::Target;
                out.targets.emplace_back();
                target = &out.targets.back();
            } else if (name == "feature") {
                section = Section::Feature;
                out.features.emplace_back();
                feature = &out.features.back();
            } else if (name == "option") {
                section = Section::Option;
                out.options.emplace_back();
                option = &out.options.back();
            } else if (name == "option.choice") {
                if (out.options.empty()) {
                    set_error(error, "option.choice appears before option");
                    return false;
                }
                section = Section::Choice;
                out.options.back().choices.emplace_back();
                option = &out.options.back();
                choice = &option->choices.back();
            } else if (name == "plugin") {
                section = Section::Plugin;
            } else if (name == "resource" || name == "external_rom") {
                section = Section::Resource;
                out.resources.emplace_back();
                resource = &out.resources.back();
            } else {
                set_error(error, "unsupported manifest section [[" + name + "]]");
                return false;
            }
            continue;
        }

        const size_t equals = line.find('=');
        if (equals == std::string::npos) {
            set_error(error, "invalid manifest line " +
                             std::to_string(line_number));
            return false;
        }
        const std::string key = trim(line.substr(0, equals));
        const std::string value = trim(line.substr(equals + 1));
        std::string string_value;
        int64_t int_value = 0;
        bool bool_value = false;

        auto string_field = [&](std::string& field) -> bool {
            if (!parse_string(value, string_value)) return false;
            field = string_value;
            return true;
        };

        bool known = true;
        bool parsed = true;
        switch (section) {
            case Section::Package:
                if (key == "format_version") {
                    parsed = parse_int(value, int_value) &&
                             int_value >= 1 && int_value <= 1;
                    if (parsed) out.format_version = (uint32_t)int_value;
                } else if (key == "id") parsed = string_field(out.id);
                else if (key == "version") parsed = string_field(out.version);
                else if (key == "name") parsed = string_field(out.name);
                else if (key == "author") parsed = string_field(out.author);
                else if (key == "description") parsed = string_field(out.description);
                else if (key == "license") parsed = string_field(out.license);
                else if (key == "resolver") {
                    parsed = parse_string(value, string_value) &&
                             string_value == "declarative";
                } else if (key == "save_compatibility") {
                    parsed = parse_string(value, string_value);
                } else known = false;
                break;
            case Section::Target:
                if (!target) parsed = false;
                else if (key == "game_id") parsed = string_field(target->game_id);
                else if (key == "rom_sha256") parsed = string_field(target->rom_sha256);
                else known = false;
                break;
            case Section::Feature:
                feature = out.features.empty() ? nullptr : &out.features.back();
                if (!feature) parsed = false;
                else if (key == "id") parsed = string_field(feature->id);
                else if (key == "name") parsed = string_field(feature->name);
                else if (key == "description") parsed = string_field(feature->description);
                else if (key == "group") parsed = string_field(feature->group);
                else if (key == "channel") {
                    parsed = string_field(feature->channel) &&
                        (feature->channel == "stable" || feature->channel == "experimental" || feature->channel == "developer");
                }
                else if (key == "default_enabled") {
                    parsed = parse_bool(value, bool_value);
                    if (parsed) feature->default_enabled = bool_value;
                } else known = false;
                break;
            case Section::Option:
                option = out.options.empty() ? nullptr : &out.options.back();
                if (!option) parsed = false;
                else if (key == "feature") parsed = string_field(option->feature_id);
                else if (key == "id") parsed = string_field(option->id);
                else if (key == "label") parsed = string_field(option->label);
                else if (key == "description") parsed = string_field(option->description);
                else if (key == "group") parsed = string_field(option->group);
                else if (key == "type") {
                    parsed = parse_string(value, string_value);
                    if (parsed && string_value == "boolean")
                        option->type = OptionType::Boolean;
                    else if (parsed && string_value == "choice")
                        option->type = OptionType::Choice;
                    else if (parsed && string_value == "integer")
                        option->type = OptionType::Integer;
                    else parsed = false;
                } else if (key == "default") {
                    if (parse_string(value, string_value))
                        option->default_value = string_value;
                    else if (parse_bool(value, bool_value))
                        option->default_value = bool_value ? "true" : "false";
                    else if (parse_int(value, int_value))
                        option->default_value = std::to_string(int_value);
                    else parsed = false;
                } else if (key == "min") {
                    parsed = parse_int(value, option->min_value);
                } else if (key == "max") {
                    parsed = parse_int(value, option->max_value);
                } else if (key == "step") {
                    parsed = parse_int(value, option->step);
                } else known = false;
                break;
            case Section::Choice:
                option = out.options.empty() ? nullptr : &out.options.back();
                choice = (!option || option->choices.empty())
                    ? nullptr : &option->choices.back();
                if (!choice) parsed = false;
                else if (key == "value") parsed = string_field(choice->value);
                else if (key == "label") parsed = string_field(choice->label);
                else known = false;
                break;
            case Section::Plugin:
                if (key == "feature") parsed = string_field(plugin_feature);
                else if (key == "id") parsed = string_field(plugin_id);
                else known = false;
                break;
            case Section::Resource:
                resource = out.resources.empty() ? nullptr : &out.resources.back();
                if (!resource) parsed = false;
                else if (key == "feature") parsed = string_field(resource->feature_id);
                else if (key == "id") parsed = string_field(resource->id);
                else if (key == "label") parsed = string_field(resource->label);
                else if (key == "description") parsed = string_field(resource->description);
                else if (key == "format") parsed = string_field(resource->format);
                else if (key == "sha256") parsed = string_field(resource->sha256);
                else if (key == "file_patterns") parsed = string_field(resource->file_patterns);
                else if (key == "file_description") parsed = string_field(resource->file_description);
                else if (key == "size") {
                    parsed = parse_int(value, int_value) && int_value > 0;
                    if (parsed) resource->size = (uint64_t)int_value;
                } else if (key == "required") {
                    parsed = parse_bool(value, bool_value);
                    if (parsed) resource->required = bool_value;
                } else known = false;
                break;
        }
        if (!known || !parsed) {
            set_error(error, "invalid or unsupported manifest field '" + key +
                             "' on line " + std::to_string(line_number));
            return false;
        }
    }
    if (section == Section::Plugin && !finish_plugin()) return false;

    if (out.format_version != 1 || !valid_id(out.id) ||
        !valid_id(out.version) || out.name.empty() || out.targets.empty() ||
        out.features.empty()) {
        set_error(error, "manifest is missing required package fields");
        return false;
    }
    std::set<std::string> feature_ids;
    for (const Target& item : out.targets) {
        if (item.game_id.empty() || !valid_sha256(item.rom_sha256)) {
            set_error(error, "manifest has an invalid target");
            return false;
        }
    }
    for (const Feature& item : out.features) {
        if (!valid_id(item.id) || item.name.empty() ||
            !feature_ids.insert(item.id).second) {
            set_error(error, "manifest has an invalid or duplicate feature");
            return false;
        }
    }
    std::set<std::pair<std::string, std::string>> option_ids;
    for (const Option& item : out.options) {
        if (!find_feature(out, item.feature_id) || !valid_id(item.id) ||
            item.label.empty() ||
            !option_ids.insert({item.feature_id, item.id}).second ||
            !validate_option_value(item, item.default_value, error)) {
            if (error && error->empty())
                *error = "manifest has an invalid option";
            return false;
        }
        if (item.type == OptionType::Choice &&
            (item.choices.empty() ||
             std::any_of(item.choices.begin(), item.choices.end(),
                         [](const Choice& c) {
                             return c.value.empty() || c.label.empty();
                         }))) {
            set_error(error, "choice option has no valid choices");
            return false;
        }
    }
    std::set<std::pair<std::string, std::string>> resource_ids;
    for (Resource& item : out.resources) {
        if (!find_feature(out, item.feature_id) || !valid_id(item.id) ||
            item.label.empty() ||
            !resource_ids.insert({item.feature_id, item.id}).second) {
            set_error(error, "manifest has an invalid resource");
            return false;
        }
        if (!item.sha256.empty() &&
            !valid_sha256(item.sha256)) {
            set_error(error, "manifest has an invalid resource sha256");
            return false;
        }
        if (!item.format.empty() && item.format != "file" && !resource_is_directory(item)) {
            set_error(error, "resource format must be file or directory"); return false;
        }
        if (resource_is_directory(item) && !item.sha256.empty()) {
            set_error(error, "directory resources cannot declare a file hash"); return false;
        }
        if (item.file_patterns.empty() && !resource_is_directory(item))
            item.file_patterns = "*";
        if (item.file_description.empty() && !resource_is_directory(item))
            item.file_description = "Owner resource";
    }
    return true;
}

const Package* selected_package(const Runtime& runtime,
                                const std::string& id) {
    const auto packages = runtime.packages.find(id);
    if (packages == runtime.packages.end() || packages->second.empty())
        return nullptr;
    const auto selection = runtime.selections.find(id);
    if (selection != runtime.selections.end() &&
        !selection->second.version.empty()) {
        const auto version =
            packages->second.find(selection->second.version);
        if (version != packages->second.end()) return &version->second;
    }
    return &packages->second.rbegin()->second;
}

PackageSelection& package_selection(Runtime& runtime,
                                    const Package& package) {
    PackageSelection& selection = runtime.selections[package.id];
    if (selection.version.empty()) selection.version = package.version;
    return selection;
}

bool feature_enabled(Runtime& runtime, const Package& package,
                     const Feature& feature) {
    PackageSelection& package_state = package_selection(runtime, package);
    FeatureSelection& selection = package_state.features[feature.id];
    if (!selection.has_enabled)
        selection.enabled = feature.default_enabled;
    return selection.enabled;
}

std::string option_value(Runtime& runtime, const Package& package,
                         const Feature& feature, const Option& option) {
    PackageSelection& package_state = package_selection(runtime, package);
    FeatureSelection& selection = package_state.features[feature.id];
    const auto value = selection.values.find(option.id);
    return value == selection.values.end() ? option.default_value :
                                             value->second;
}

std::string resource_path(Runtime& runtime, const Package& package,
                          const Feature& feature,
                          const Resource& resource) {
    PackageSelection& package_state = package_selection(runtime, package);
    FeatureSelection& selection = package_state.features[feature.id];
    const auto value = selection.resources.find(resource.id);
    return value == selection.resources.end() ? std::string() :
                                                value->second;
}

bool sha256_file(const fs::path& path, std::string& out, std::string* error);

bool validate_resource_file(const Resource& resource,
                            const std::string& path_text,
                            std::string* status) {
    if (path_text.empty()) {
        if (status) {
            *status = resource.required
                ? (resource_is_directory(resource) ? "Required: select a folder"
                                                   : "Required: select a file")
                : "Not selected";
        }
        return !resource.required;
    }
    const fs::path path(path_text);
    std::error_code ec;
    if (resource_is_directory(resource)) {
        if (!fs::is_directory(path, ec)) {
            if (status) *status = "Folder not found";
            return false;
        }
    } else if (!fs::is_regular_file(path, ec)) {
        if (status) *status = "File not found";
        return false;
    }
    if (resource.size != 0 && !resource_is_directory(resource)) {
        const uint64_t actual = (uint64_t)fs::file_size(path, ec);
        if (ec || actual != resource.size) {
            if (status) *status = "File size does not match";
            return false;
        }
    }
    if (!resource.sha256.empty()) {
        std::string digest;
        if (!sha256_file(path, digest, status) || digest != resource.sha256) {
            if (status) *status = "Resource SHA-256 does not match";
            return false;
        }
    }
    if (status) *status = resource.sha256.empty() ? "Selected" : "SHA-256 verified";
    return true;
}

bool target_matches(const Package& package, const Runtime& runtime) {
    return std::any_of(
        package.targets.begin(), package.targets.end(),
        [&](const Target& target) {
            return target.game_id == runtime.game_id &&
                   target.rom_sha256 == runtime.rom_sha256;
        });
}

Validation validate(Runtime& runtime) {
    Validation result;
    std::map<std::string, ResolvedPlugin> claimed;
    for (const auto& [id, versions] : runtime.packages) {
        (void)versions;
        const Package* package = selected_package(runtime, id);
        if (!package) continue;
        for (const Feature& feature : package->features) {
            if (!feature_enabled(runtime, *package, feature)) continue;
            if (!target_matches(*package, runtime)) {
                result.ok = false;
                result.diagnostics.push_back({
                    package->id, feature.id, {}, {},
                    "target:" + runtime.game_id,
                    "This feature does not support the selected stock ROM."
                });
                continue;
            }
            for (const Resource& resource : package->resources) {
                if (resource.feature_id != feature.id) continue;
                std::string status;
                const std::string path =
                    resource_path(runtime, *package, feature, resource);
                if (!validate_resource_file(resource, path, &status)) {
                    result.ok = false;
                    result.diagnostics.push_back({
                        package->id, feature.id, {}, {},
                        "resource:" + resource.id,
                        status
                    });
                }
            }
            for (const std::string& plugin_id : feature.plugins) {
                const auto registered = registered_plugins().find(plugin_id);
                if (registered == registered_plugins().end() ||
                    !registered->second.activation) {
                    result.ok = false;
                    result.diagnostics.push_back({
                        package->id, feature.id, {}, {},
                        "plugin:" + plugin_id,
                        "The executable does not provide this trusted plugin."
                    });
                    continue;
                }
                ResolvedPlugin candidate{
                    plugin_id, package->id, feature.id,
                    registered->second.activation, {}, {}, {}
                };
                candidate.root = package->root;
                for (const Resource& resource : package->resources)
                    if (resource.feature_id == feature.id)
                        candidate.resources[resource.id] = resource_path(runtime, *package, feature, resource);
                for (const Option& option : package->options)
                    if (option.feature_id == feature.id)
                        candidate.options[option.id] = option_value(runtime, *package, feature, option);
                const std::string claim = registered->second.resource.empty()
                    ? "plugin:" + plugin_id : "exclusive:" + registered->second.resource;
                const auto prior = claimed.find(claim);
                if (prior != claimed.end()) {
                    result.ok = false;
                    result.diagnostics.push_back({
                        package->id, feature.id,
                        prior->second.package_id, prior->second.feature_id,
                        claim,
                        "Two enabled features claim the same plugin or exclusive resource."
                    });
                    result.diagnostics.push_back({
                        prior->second.package_id, prior->second.feature_id,
                        package->id, feature.id,
                        claim,
                        "Two enabled features claim the same plugin or exclusive resource."
                    });
                    continue;
                }
                claimed.emplace(claim, candidate);
            }
        }
    }
    for (const auto& [id, plugin] : claimed) {
        (void)id;
        result.plugins.push_back(plugin);
    }
    return result;
}

bool is_link(const fs::path& path) {
#ifdef _WIN32
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT);
#else
    std::error_code ec;
    return fs::is_symlink(fs::symlink_status(path, ec));
#endif
}

bool inside(const fs::path& parent, const fs::path& child) {
    std::error_code ec;
    const auto root = fs::canonical(parent, ec);
    if (ec) return false;
    const auto target = fs::weakly_canonical(child, ec);
    if (ec) return false;
    const auto relative = target.lexically_relative(root);
    return !relative.empty() && relative != "." && *relative.begin() != "..";
}

bool scan(Runtime& runtime, std::string* error) {
    runtime.packages.clear();
    const fs::path packages_root = runtime.root / "packages";
    std::error_code ec;
    fs::create_directories(runtime.root, ec);
    if (ec) { set_error(error, "cannot create mods root: " + ec.message()); return false; }
    if (is_link(packages_root) || !inside(runtime.root, packages_root)) {
        set_error(error, "package catalog must be inside the mods directory"); return false;
    }
    fs::create_directories(packages_root, ec);
    if (ec) {
        set_error(error, "cannot create mods directory: " + ec.message());
        return false;
    }
    for (const fs::directory_entry& package_dir :
         fs::directory_iterator(packages_root, ec)) {
        if (ec) break;
        if (is_link(package_dir.path())) {
            set_error(error, "package directories cannot be links"); return false;
        }
        if (!package_dir.is_directory()) continue;
        for (const fs::directory_entry& version_dir :
             fs::directory_iterator(package_dir.path(), ec)) {
            if (ec) break;
            if (is_link(version_dir.path())) {
                set_error(error, "package versions cannot be links"); return false;
            }
            if (!version_dir.is_directory()) continue;
            const fs::path manifest = version_dir.path() / "manifest.toml";
            if (is_link(manifest)) { set_error(error, "manifest cannot be a link"); return false; }
            if (!fs::is_regular_file(manifest)) continue;
            Package package;
            if (!read_manifest(manifest, package, error)) return false;
            if (package.id != package_dir.path().filename().string() ||
                package.version != version_dir.path().filename().string()) {
                set_error(error, "package directory does not match manifest: " +
                                 manifest.string());
                return false;
            }
            package.root = version_dir.path();
            runtime.packages[package.id][package.version] = std::move(package);
        }
        if (ec) break;
    }
    if (ec) {
        set_error(error, "cannot scan mods directory: " + ec.message());
        return false;
    }
    return true;
}

bool load_state(Runtime& runtime, std::string* error) {
    runtime.selections.clear();
    const fs::path path = runtime.root / "state.toml";
    if (!fs::exists(path)) return true;
    std::ifstream file(path);
    if (!file) {
        set_error(error, "cannot read mod state");
        return false;
    }
    enum class Section { Root, Package, Feature, Values, Resource };
    Section section = Section::Root;
    std::string current_package;
    std::string current_feature;
    std::string current_resource;
    std::string raw;
    while (std::getline(file, raw)) {
        const std::string line = trim(strip_comment(raw));
        if (line.empty()) continue;
        if (line == "[[package]]") {
            section = Section::Package;
            current_package.clear();
            current_feature.clear();
            current_resource.clear();
            continue;
        }
        if (line == "[[feature]]") {
            section = Section::Feature;
            current_package.clear();
            current_feature.clear();
            current_resource.clear();
            continue;
        }
        if (line == "[[resource]]") {
            section = Section::Resource;
            current_package.clear();
            current_feature.clear();
            current_resource.clear();
            continue;
        }
        if (line == "[feature.values]") {
            section = Section::Values;
            continue;
        }
        const size_t equals = line.find('=');
        if (equals == std::string::npos) continue;
        const std::string key = trim(line.substr(0, equals));
        const std::string value = trim(line.substr(equals + 1));
        std::string parsed;
        bool enabled = false;
        if (section == Section::Root) continue;
        if (section == Section::Package) {
            if (key == "id" && parse_string(value, current_package)) {
                runtime.selections[current_package];
            } else if (key == "version" && !current_package.empty() &&
                       parse_string(value, parsed)) {
                runtime.selections[current_package].version = parsed;
            }
            continue;
        }
        if (section == Section::Feature) {
            if (key == "package_id" && parse_string(value, current_package)) {
                runtime.selections[current_package];
            } else if (key == "id" && parse_string(value, current_feature)) {
                if (!current_package.empty())
                    runtime.selections[current_package].features[current_feature];
            } else if (key == "enabled" && !current_package.empty() &&
                       !current_feature.empty() &&
                       parse_bool(value, enabled)) {
                FeatureSelection& selection =
                    runtime.selections[current_package].features[current_feature];
                selection.enabled = enabled;
                selection.has_enabled = true;
            }
            continue;
        }
        if (section == Section::Values && !current_package.empty() &&
            !current_feature.empty() && parse_string(value, parsed)) {
            runtime.selections[current_package]
                .features[current_feature].values[key] = parsed;
            continue;
        }
        if (section == Section::Resource) {
            if (key == "package_id" && parse_string(value, current_package)) {
                runtime.selections[current_package];
            } else if (key == "feature_id" &&
                       parse_string(value, current_feature)) {
                if (!current_package.empty())
                    runtime.selections[current_package].features[current_feature];
            } else if (key == "id" && parse_string(value, parsed)) {
                current_resource = parsed;
                if (!current_package.empty() && current_feature.empty()) {
                    const Package* package =
                        selected_package(runtime, current_package);
                    if (package) {
                        for (const Feature& feature : package->features) {
                            if (find_resource(*package, feature.id, parsed)) {
                                current_feature = feature.id;
                                runtime.selections[current_package]
                                    .features[current_feature];
                                break;
                            }
                        }
                    }
                }
                if (!current_package.empty() && !current_feature.empty())
                    runtime.selections[current_package]
                        .features[current_feature].resources[current_resource];
            } else if (key == "path" && parse_string(value, parsed) &&
                       !current_package.empty() && !current_feature.empty() &&
                       !current_resource.empty()) {
                    runtime.selections[current_package]
                        .features[current_feature]
                        .resources[current_resource] = parsed;
            }
        }
    }
    return true;
}

std::string quote_toml(const std::string& value) {
    std::string out = "\"";
    for (char c : value) {
        if (c == '\\' || c == '"') out.push_back('\\');
        if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t";
        else out.push_back(c);
    }
    out.push_back('"');
    return out;
}

bool save_state(Runtime& runtime, std::string* error) {
    std::error_code ec;
    fs::create_directories(runtime.root, ec);
    const fs::path temp = runtime.root / "state.toml.tmp";
    const fs::path output = runtime.root / "state.toml";
    std::ofstream file(temp, std::ios::trunc);
    if (!file) {
        set_error(error, "cannot write mod state");
        return false;
    }
    file << "format_version = 1\n";
    for (const auto& [package_id, selection] : runtime.selections) {
        file << "\n[[package]]\nid = " << quote_toml(package_id)
             << "\nversion = " << quote_toml(selection.version) << "\n";
    }
    for (const auto& [package_id, selection] : runtime.selections) {
        for (const auto& [feature_id, feature] : selection.features) {
            file << "\n[[feature]]\npackage_id = " << quote_toml(package_id)
                 << "\nid = " << quote_toml(feature_id)
                 << "\nenabled = " << (feature.enabled ? "true" : "false")
                 << "\n";
            if (!feature.values.empty()) {
                file << "\n[feature.values]\n";
                for (const auto& [key, value] : feature.values)
                    file << key << " = " << quote_toml(value) << "\n";
            }
            for (const auto& [resource_id, path] : feature.resources) {
                if (path.empty()) continue;
                file << "\n[[resource]]\npackage_id = "
                     << quote_toml(package_id)
                     << "\nfeature_id = " << quote_toml(feature_id)
                     << "\nid = " << quote_toml(resource_id)
                     << "\npath = " << quote_toml(path) << "\n";
            }
        }
    }
    file.close();
    if (!file) {
        set_error(error, "cannot finish writing mod state");
        return false;
    }
#ifdef _WIN32
    if (!MoveFileExW(temp.c_str(), output.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        ec = std::error_code((int)GetLastError(), std::system_category());
#else
    fs::rename(temp, output, ec);
#endif
    if (ec) {
        set_error(error, "cannot publish mod state: " + ec.message());
        return false;
    }
    return true;
}

bool read_file(const fs::path& path, std::vector<uint8_t>& out,
               std::string* error) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        set_error(error, "cannot open " + path.string());
        return false;
    }
    in.seekg(0, std::ios::end);
    const std::streamoff size = in.tellg();
    if (size < 0 || (uint64_t)size > kMaxArchiveBytes) {
        set_error(error, "archive is too large");
        return false;
    }
    in.seekg(0);
    out.resize((size_t)size);
    if (!out.empty() && !in.read((char*)out.data(), size)) {
        set_error(error, "cannot read " + path.string());
        return false;
    }
    return true;
}

uint16_t le16(const uint8_t* p) {
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

uint32_t le32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

// Asset lookup retains the consumer path policy; archive mechanics are shared.
bool safe_archive_name(const std::string& name) {
    if (name.empty() || name.size() > 512 ||
        name[0] == '/' || name[0] == '\\')
        return false;
    if (name.size() >= 2 &&
        std::isalpha((unsigned char)name[0]) && name[1] == ':')
        return false;
    for (unsigned char c : name)
        if (c < 32 || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') return false;
    const std::string trimmed = name.back() == '/' ? name.substr(0, name.size() - 1) : name;
    if (trimmed.empty()) return false;
    const fs::path path(trimmed);
    for (const auto& part : path) {
        const std::string text = part.string();
        if (text == ".." || text == "." || text.empty()) return false;
        if (text.back() == '.' || text.back() == ' ') return false;
        auto stem = text.substr(0, text.find('.'));
        std::transform(stem.begin(), stem.end(), stem.begin(), [](unsigned char c) { return (char)std::tolower(c); });
        if (stem == "con" || stem == "prn" || stem == "aux" || stem == "nul") return false;
        if (stem.size() == 4 && (stem.rfind("com", 0) == 0 || stem.rfind("lpt", 0) == 0)
            && stem[3] >= '1' && stem[3] <= '9') return false;
    }
    return true;
}

using ZipEntry = recomp::mods::ZipEntry;
using recomp::mods::parse_zip;
using recomp::mods::extract_zip;

bool install_archive(Runtime& runtime, const fs::path& archive,
                     std::string* installed_id,
                     std::string* installed_version,
                     std::string* error) {
    if (archive.extension() != ".vbmod") {
        set_error(error, "Virtual Boy mod archives must use the .vbmod extension");
        return false;
    }
    std::vector<uint8_t> bytes;
    std::vector<ZipEntry> entries;
    if (!read_file(archive, bytes, error) ||
        !parse_zip(bytes, entries, error))
        return false;
    const bool has_manifest = std::any_of(
        entries.begin(), entries.end(),
        [](const ZipEntry& entry) {
            return entry.name == "manifest.toml" && !entry.directory;
        });
    if (!has_manifest) {
        set_error(error, "archive has no root manifest.toml");
        return false;
    }
    const uint64_t nonce = (uint64_t)
        std::chrono::high_resolution_clock::now().time_since_epoch().count();
    const fs::path staging =
        runtime.root / (".staging-" + std::to_string(nonce));
    std::error_code ec;
    if (!inside(runtime.root, staging) || !fs::create_directory(staging, ec) || ec) {
        set_error(error, "cannot create a private staging directory"); return false;
    }
    auto cleanup = [&]() {
        std::error_code ignored;
        if (!is_link(staging) && inside(runtime.root, staging)) fs::remove_all(staging, ignored);
    };
    if (!extract_zip(bytes, entries, staging, error)) {
        cleanup();
        return false;
    }
    Package package;
    if (!read_manifest(staging / "manifest.toml", package, error)) {
        cleanup();
        return false;
    }
    const fs::path destination =
        runtime.root / "packages" / package.id / package.version;
    if (is_link(runtime.root / "packages") || is_link(destination.parent_path()) ||
        !inside(runtime.root / "packages", destination)) {
        cleanup(); set_error(error, "package destination escapes the catalog"); return false;
    }
    if (fs::exists(destination)) {
        cleanup();
        set_error(error, package.id + " " + package.version +
                         " is already installed");
        return false;
    }
    fs::create_directories(destination.parent_path(), ec);
    if (!ec) fs::rename(staging, destination, ec);
    if (ec) {
        cleanup();
        set_error(error, "cannot publish installed package: " + ec.message());
        return false;
    }
    if (installed_id) *installed_id = package.id;
    if (installed_version) *installed_version = package.version;
    return true;
}

bool sha256_file(const fs::path& path, std::string& out,
                 std::string* error) {
    std::vector<uint8_t> bytes;
    if (!read_file(path, bytes, error)) return false;
    const size_t offset = 0; // Hash the exact VB image; no SNES copier-header normalization.
    uint8_t digest[32];
    vb_sha256_compute(bytes.data() + offset, bytes.size() - offset, digest);
    static const char hex[] = "0123456789abcdef";
    out.resize(64);
    for (size_t i = 0; i < 32; ++i) {
        out[i * 2] = hex[digest[i] >> 4];
        out[i * 2 + 1] = hex[digest[i] & 15];
    }
    return true;
}

#if defined(RECOMP_LAUNCHER)
template <size_t N>
void copy_text(char (&out)[N], const std::string& value) {
    std::snprintf(out, N, "%s", value.c_str());
}

std::vector<const Package*> selected_packages(Runtime& runtime) {
    std::vector<const Package*> result;
    for (const auto& [id, versions] : runtime.packages) {
        (void)versions;
        const Package* package = selected_package(runtime, id);
        if (package) result.push_back(package);
    }
    return result;
}

struct FeatureRef {
    const Package* package = nullptr;
    const Feature* feature = nullptr;
};

std::vector<FeatureRef> selected_features(Runtime& runtime) {
    std::vector<FeatureRef> result;
    for (const Package* package : selected_packages(runtime))
        for (const Feature& feature : package->features)
            result.push_back({package, &feature});
    return result;
}

void refresh_validation() {
    state().validation = validate(state());
}

int provider_package_count(void*) {
    return (int)selected_packages(state()).size();
}

int provider_package_get(void*, int index,
                         RecompLauncherCModPackage* out) {
    if (!out || index < 0) return 0;
    const auto packages = selected_packages(state());
    if ((size_t)index >= packages.size()) return 0;
    const Package& package = *packages[(size_t)index];
    std::memset(out, 0, sizeof(*out));
    copy_text(out->id, package.id);
    copy_text(out->version, package.version);
    copy_text(out->name, package.name);
    copy_text(out->author, package.author);
    copy_text(out->description, package.description);
    copy_text(out->license, package.license);
    out->removable = 1;
    out->option_count = 0;
    for (const Feature& feature : package.features) {
        if (feature_enabled(state(), package, feature)) out->enabled = 1;
        out->option_count += (int)std::count_if(
            package.options.begin(), package.options.end(),
            [&](const Option& option) {
                return option.feature_id == feature.id;
            });
    }
    out->has_error = std::any_of(
        state().validation.diagnostics.begin(),
        state().validation.diagnostics.end(),
        [&](const Diagnostic& diagnostic) {
            return diagnostic.package_id == package.id;
        });
    copy_text(out->status, out->has_error ? "Needs attention" :
                   (out->enabled ? "Enabled" : "Installed"));
    return 1;
}

int provider_option_get(void*, const char*, int,
                        RecompLauncherCModOption*) {
    return 0;
}

int provider_choice_get(void*, const char*, const char*, int,
                        RecompLauncherCModChoice*) {
    return 0;
}

int provider_version_count(void*, const char* package_id) {
    if (!package_id) return 0;
    const auto package = state().packages.find(package_id);
    return package == state().packages.end() ? 0 :
                                              (int)package->second.size();
}

int provider_version_get(void*, const char* package_id, int index,
                         RecompLauncherCModVersion* out) {
    if (!package_id || !out || index < 0) return 0;
    const auto package = state().packages.find(package_id);
    if (package == state().packages.end() ||
        (size_t)index >= package->second.size())
        return 0;
    auto version = package->second.begin();
    std::advance(version, index);
    std::memset(out, 0, sizeof(*out));
    copy_text(out->version, version->first);
    const Package* selected = selected_package(state(), package_id);
    out->selected = selected && selected->version == version->first;
    out->removable = !out->selected;
    if (out->selected) {
        out->removable = std::none_of(
            selected->features.begin(), selected->features.end(),
            [&](const Feature& feature) {
                return feature_enabled(state(), *selected, feature);
            });
    }
    return 1;
}

int provider_install(void*, const char* archive_path) {
    return vb_mod_install_archive(archive_path);
}

int provider_remove(void*, const char* package_id,
                    const char* version) {
    if (!package_id || !version) return 0;
    const auto catalog = state().packages.find(package_id);
    if (catalog == state().packages.end() ||
        catalog->second.find(version) == catalog->second.end()) {
        state().error = "Unknown package version.";
        return 0;
    }
    const Package* selected = selected_package(state(), package_id);
    if (selected && selected->version == version &&
        std::any_of(selected->features.begin(), selected->features.end(),
                    [&](const Feature& feature) {
                        return feature_enabled(state(), *selected, feature);
                    })) {
        state().error = "Disable this package's features before removing it.";
        return 0;
    }
    std::error_code ec;
    const fs::path path = catalog->second.at(version).root;
    if (is_link(path) || is_link(path.parent_path()) || is_link(state().root / "packages") ||
        !inside(state().root / "packages", path)) {
        state().error = "Package removal path escapes the catalog."; return 0;
    }
    if (!fs::exists(path) || !fs::remove_all(path, ec) || ec) {
        state().error = "Cannot remove package version.";
        return 0;
    }
    std::string error;
    if (!scan(state(), &error)) {
        state().error = error;
        return 0;
    }
    refresh_validation();
    state().error.clear();
    return 1;
}

int provider_enable(void*, const char* package_id, int enabled) {
    if (!package_id) return 0;
    const Package* package = selected_package(state(), package_id);
    if (!package) return 0;
    for (const Feature& feature : package->features) {
        FeatureSelection& selection =
            package_selection(state(), *package).features[feature.id];
        selection.enabled = enabled != 0;
        selection.has_enabled = true;
    }
    refresh_validation();
    state().error.clear();
    return 1;
}

int provider_select(void*, const char* package_id,
                    const char* version) {
    if (!package_id || !version) return 0;
    const auto package = state().packages.find(package_id);
    if (package == state().packages.end() ||
        package->second.find(version) == package->second.end()) {
        state().error = "Unknown package version.";
        return 0;
    }
    state().selections[package_id].version = version;
    refresh_validation();
    state().error.clear();
    return 1;
}

int provider_set_option(void*, const char*, const char*,
                        const char*) {
    state().error = "Package-level options are not used; edit the feature.";
    return 0;
}

int provider_commit(void*, const char* image_path) {
    vb_mod_runtime_end_netplay_c();
    std::string error;
    if (!mod_runtime_commit(
            image_path ? fs::path(image_path) : fs::path(), &error)) {
        state().error = error;
        return 0;
    }
    state().error.clear();
    return 1;
}

int provider_commit_netplay(void*, const char* image_path) {
    vb_mod_runtime_begin_netplay_c();
    return mod_runtime_commit(image_path ? fs::u8path(image_path) : fs::path(),
                              &state().error) ? 1 : 0;
}

const char* provider_error(void*) {
    return state().error.c_str();
}

int provider_feature_count(void*) {
    return (int)selected_features(state()).size();
}

int provider_feature_get(void*, int index,
                         RecompLauncherCModFeature* out) {
    if (!out || index < 0) return 0;
    const auto features = selected_features(state());
    if ((size_t)index >= features.size()) return 0;
    const Package& package = *features[(size_t)index].package;
    const Feature& feature = *features[(size_t)index].feature;
    std::memset(out, 0, sizeof(*out));
    copy_text(out->id, feature.id);
    copy_text(out->package_id, package.id);
    copy_text(out->package_version, package.version);
    copy_text(out->package_name, package.name);
    copy_text(out->name, feature.name);
    copy_text(out->author, package.author);
    copy_text(out->description, feature.description);
    copy_text(out->group, feature.group);
    out->channel = feature.channel == "experimental" ? RECOMP_MOD_CHANNEL_EXPERIMENTAL :
        feature.channel == "developer" ? RECOMP_MOD_CHANNEL_DEVELOPER : RECOMP_MOD_CHANNEL_STABLE;
    out->enabled = feature_enabled(state(), package, feature);
    out->option_count = (int)std::count_if(
        package.options.begin(), package.options.end(),
        [&](const Option& option) {
            return option.feature_id == feature.id;
        });
    out->has_error = std::any_of(
        state().validation.diagnostics.begin(),
        state().validation.diagnostics.end(),
        [&](const Diagnostic& diagnostic) {
            return diagnostic.package_id == package.id &&
                   diagnostic.feature_id == feature.id;
        });
    copy_text(out->status, out->has_error ? "Needs attention" :
                   (out->enabled ? "Enabled" : "Disabled"));
    return 1;
}

int provider_feature_option_get(
    void*, const char* package_id, const char* feature_id, int index,
    RecompLauncherCModOption* out) {
    if (!package_id || !feature_id || !out || index < 0) return 0;
    const Package* package = selected_package(state(), package_id);
    if (!package || !find_feature(*package, feature_id)) return 0;
    std::vector<const Option*> options;
    for (const Option& option : package->options)
        if (option.feature_id == feature_id) options.push_back(&option);
    if ((size_t)index >= options.size()) return 0;
    const Option& option = *options[(size_t)index];
    const Feature& feature = *find_feature(*package, feature_id);
    std::memset(out, 0, sizeof(*out));
    copy_text(out->id, option.id);
    copy_text(out->label, option.label);
    copy_text(out->description, option.description);
    copy_text(out->group, option.group);
    copy_text(out->value, option_value(state(), *package, feature, option));
    copy_text(out->default_value, option.default_value);
    out->type = option.type == OptionType::Boolean
        ? RECOMP_MOD_OPTION_BOOLEAN
        : option.type == OptionType::Choice
            ? RECOMP_MOD_OPTION_CHOICE : RECOMP_MOD_OPTION_INTEGER;
    out->min_value = option.min_value;
    out->max_value = option.max_value;
    out->step = option.step;
    out->choice_count = (int)option.choices.size();
    return 1;
}

int provider_feature_choice_get(
    void*, const char* package_id, const char* feature_id,
    const char* option_id, int index, RecompLauncherCModChoice* out) {
    if (!package_id || !feature_id || !option_id ||
        !out || index < 0)
        return 0;
    const Package* package = selected_package(state(), package_id);
    if (!package) return 0;
    const Option* option =
        find_option(*package, feature_id, option_id);
    if (!option || (size_t)index >= option->choices.size()) return 0;
    std::memset(out, 0, sizeof(*out));
    copy_text(out->value, option->choices[(size_t)index].value);
    copy_text(out->label, option->choices[(size_t)index].label);
    return 1;
}

int provider_feature_enable(void*, const char* package_id,
                            const char* feature_id, int enabled) {
    return vb_mod_enable(package_id, feature_id, enabled);
}
int provider_feature_set_option(void*, const char* package_id,
    const char* feature_id, const char* option_id, const char* value) {
    return vb_mod_set_option(package_id, feature_id, option_id, value);
}

int provider_diagnostic_count(void*, const char* package_id,
                              const char* feature_id) {
    if (!package_id || !feature_id) return 0;
    return (int)std::count_if(
        state().validation.diagnostics.begin(),
        state().validation.diagnostics.end(),
        [&](const Diagnostic& diagnostic) {
            return diagnostic.package_id == package_id &&
                   diagnostic.feature_id == feature_id;
        });
}

int provider_diagnostic_get(
    void*, const char* package_id, const char* feature_id,
    int index, RecompLauncherCModDiagnostic* out) {
    if (!package_id || !feature_id || !out || index < 0) return 0;
    for (const Diagnostic& diagnostic : state().validation.diagnostics) {
        if (diagnostic.package_id != package_id ||
            diagnostic.feature_id != feature_id)
            continue;
        if (index-- != 0) continue;
        std::memset(out, 0, sizeof(*out));
        out->severity = RECOMP_MOD_DIAGNOSTIC_ERROR;
        copy_text(out->resource, diagnostic.resource);
        copy_text(out->message, diagnostic.message);
        copy_text(out->related_package_id,
                  diagnostic.related_package_id);
        copy_text(out->related_feature_id,
                  diagnostic.related_feature_id);
        return 1;
    }
    return 0;
}

int provider_feature_resource_count(void*, const char* package_id,
                                    const char* feature_id) {
    if (!package_id || !feature_id) return 0;
    const Package* package = selected_package(state(), package_id);
    if (!package || !find_feature(*package, feature_id)) return 0;
    return (int)std::count_if(
        package->resources.begin(), package->resources.end(),
        [&](const Resource& resource) {
            return resource.feature_id == feature_id;
        });
}

int provider_feature_resource_get(void*, const char* package_id,
                                  const char* feature_id, int index,
                                  RecompLauncherCModResource* out) {
    if (!package_id || !feature_id || !out || index < 0) return 0;
    const Package* package = selected_package(state(), package_id);
    if (!package) return 0;
    const Feature* feature = find_feature(*package, feature_id);
    if (!feature) return 0;
    std::vector<const Resource*> resources;
    for (const Resource& resource : package->resources)
        if (resource.feature_id == feature_id) resources.push_back(&resource);
    if ((size_t)index >= resources.size()) return 0;
    const Resource& resource = *resources[(size_t)index];
    const std::string path = resource_path(state(), *package, *feature, resource);
    std::string status;
    const bool verified = validate_resource_file(resource, path, &status);
    std::memset(out, 0, sizeof(*out));
    copy_text(out->id, resource.id);
    copy_text(out->label, resource.label);
    copy_text(out->description, resource.description);
    copy_text(out->path, path);
    copy_text(out->status, status);
    copy_text(out->format, resource.format);
    copy_text(out->file_patterns, resource.file_patterns);
    copy_text(out->file_description, resource.file_description);
    out->required = resource.required ? 1 : 0;
    out->verified = verified ? 1 : 0;
    return 1;
}

int provider_feature_resource_set_path(void*, const char* package_id,
                                       const char* feature_id,
                                       const char* resource_id,
                                       const char* path) {
    if (!package_id || !feature_id || !resource_id || !path) return 0;
    const Package* package = selected_package(state(), package_id);
    if (!package || !find_feature(*package, feature_id) ||
        !find_resource(*package, feature_id, resource_id))
        return 0;
    package_selection(state(), *package)
        .features[feature_id]
        .resources[resource_id] = path;
    refresh_validation();
    state().error.clear();
    return 1;
}

RecompLauncherCModProvider provider = {
    nullptr,
    provider_package_count,
    provider_package_get,
    provider_option_get,
    provider_choice_get,
    provider_version_count,
    provider_version_get,
    provider_install,
    provider_remove,
    provider_enable,
    provider_select,
    provider_set_option,
    provider_commit,
    provider_error,
    provider_feature_count,
    provider_feature_get,
    provider_feature_option_get,
    provider_feature_choice_get,
    provider_feature_enable,
    provider_feature_set_option,
    provider_diagnostic_count,
    provider_diagnostic_get,
    ".vbmod",
    "VBRecomp mod package (.vbmod)",
    provider_commit_netplay,
    provider_feature_resource_count,
    provider_feature_resource_get,
    provider_feature_resource_set_path,
    nullptr,
    nullptr,
};

#if VB_RUNTIME_HAVE_NETPLAY
/* The lobby carries feature/options only. Resource paths remain local and the
 * normal validator and committed content identity still verify their bytes. */
std::string netplay_option_encode(const std::string& value) {
    static const char hex[] = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : value) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.') out += char(c);
        else { out += '%'; out += hex[c >> 4]; out += hex[c & 15]; }
    }
    return out;
}

bool netplay_option_decode(const std::string& value, std::string& out) {
    out.clear();
    for (size_t i = 0; i < value.size(); ++i) {
        if (value[i] != '%') { out += value[i]; continue; }
        if (i + 2 >= value.size()) return false;
        const auto digit = [](char c) {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            return -1;
        };
        const int a = digit(value[i + 1]), b = digit(value[i + 2]);
        if (a < 0 || b < 0 || !(a || b)) return false;
        out += char(a * 16 + b); i += 2;
    }
    return true;
}

std::string netplay_effective_set(Runtime& runtime) {
    std::string text;
    for (const Package* package : selected_packages(runtime)) {
        std::map<std::string, const Feature*> features;
        for (const Feature& feature : package->features)
            if (feature_enabled(runtime, *package, feature)) features[feature.id] = &feature;
        for (const auto& [id, feature] : features) {
            text += package->id + "@" + package->version + "/" + id;
            std::map<std::string, std::string> options;
            for (const Option& option : package->options)
                if (option.feature_id == id)
                    options[option.id] = option_value(runtime, *package, *feature, option);
            for (const auto& [key, value] : options)
                text += " " + key + "=" + netplay_option_encode(value);
            text += '\n';
        }
    }
    return text.empty() ? "(none)\n" : text;
}

int netplay_effective(void*, char* out, uint32_t cap) {
    const auto text = netplay_effective_set(state());
    if (out && cap) std::snprintf(out, cap, "%s", text.c_str());
    return int(text.size());
}

int netplay_rows(void*, RNetLobbyModPkg* out, int max, bool plan) {
    if (!out || max <= 0) return 0;
    int n = 0;
    for (const auto& [id, versions] : state().packages) {
        const Package* selected = selected_package(state(), id);
        for (const auto& [version, package] : versions) {
            if (plan && &package != selected) continue;
            std::string features;
            if (plan) for (const auto& feature : package.features) {
                if (!feature_enabled(state(), package, feature)) continue;
                if (!features.empty()) features += ',';
                features += feature.id;
            }
            if (plan && features.empty()) continue;
            if (n == max) return n;
            auto& row = out[n++]; row = {};
            copy_text(row.id, id); copy_text(row.ver, version);
            copy_text(row.name, package.name); copy_text(row.feats, features);
        }
    }
    return n;
}
int netplay_plan_rows(void* ctx, RNetLobbyModPkg* out, int max) {
    return netplay_rows(ctx, out, max, true);
}
int netplay_installed_rows(void* ctx, RNetLobbyModPkg* out, int max) {
    return netplay_rows(ctx, out, max, false);
}

int netplay_have_package(void*, const char* id, const char* version,
                         char* name, uint32_t cap) {
    if (!id) return 0;
    const auto found = state().packages.find(id);
    if (found == state().packages.end() || found->second.empty()) return 0;
    const auto package = version ? found->second.find(version) : std::prev(found->second.end());
    if (package == found->second.end()) return 0;
    if (name && cap) std::snprintf(name, cap, "%s", package->second.name.c_str());
    return 1;
}

int netplay_missing_files(void*, const char* id, char* out, uint32_t cap) {
    const Package* package = id ? selected_package(state(), id) : nullptr;
    std::string missing; int count = 0;
    if (package) for (const Feature& feature : package->features) {
        bool bad = false;
        for (const Resource& resource : package->resources)
            if (resource.feature_id == feature.id)
                bad |= !validate_resource_file(resource,
                    resource_path(state(), *package, feature, resource), nullptr);
        if (bad) { if (!missing.empty()) missing += ','; missing += feature.id; ++count; }
    }
    if (out && cap) std::snprintf(out, cap, "%s", missing.c_str());
    return count;
}

int netplay_check_set(void*, const char* want, char* reason, uint32_t cap) {
    std::string problem;
    const auto validation = validate(state());
    if (!validation.ok) problem = validation.diagnostics.front().message;
    else if (!want || netplay_effective_set(state()) != want)
        problem = "The enabled features or options differ from the host.";
    if (reason && cap) std::snprintf(reason, cap, "%s", problem.c_str());
    return problem.empty() ? 0 : -1;
}

int netplay_adopt_set(void*, const char* want, char* reason, uint32_t cap) {
    Runtime candidate = state();
    std::string problem;
    for (const auto& [id, versions] : candidate.packages)
        for (const auto& [version, package] : versions)
            for (const Feature& feature : package.features) {
                auto& selection = candidate.selections[id].features[feature.id];
                selection.enabled = false; selection.has_enabled = true;
            }
    std::set<std::string> seen;
    std::istringstream lines(want ? want : ""); std::string line;
    while (std::getline(lines, line)) {
        if (line == "(none)") continue;
        std::istringstream fields(line); std::string key;
        if (!(fields >> key)) { problem = "Malformed host mod selection."; break; }
        const auto at = key.find('@'), slash = key.find('/', at == std::string::npos ? 0 : at);
        if (at == std::string::npos || slash == std::string::npos || !seen.insert(key).second) {
            problem = "Malformed or duplicate host feature."; break;
        }
        const auto id = key.substr(0, at), version = key.substr(at + 1, slash - at - 1), feature_id = key.substr(slash + 1);
        const auto installed = candidate.packages.find(id);
        if (installed == candidate.packages.end() || !installed->second.count(version)) {
            problem = "Install the host's mod package: " + id + "@" + version; break;
        }
        auto& selection = candidate.selections[id];
        if (std::any_of(seen.begin(), seen.end(), [&](const std::string& entry) {
                return entry.compare(0, id.size() + 1, id + "@") == 0 && entry.substr(0, entry.find('/')) != id + "@" + version;
            })) { problem = "The host selected two versions of one package."; break; }
        selection.version = version;
        const Package& package = installed->second.at(version);
        const Feature* feature = find_feature(package, feature_id);
        if (!feature) { problem = "Unknown host feature: " + key; break; }
        auto& selected = selection.features[feature_id];
        selected.enabled = selected.has_enabled = true; selected.values.clear();
        std::set<std::string> options;
        while (fields >> key) {
            const auto equal = key.find('='); std::string value;
            const auto option_id = key.substr(0, equal);
            const Option* option = find_option(package, feature_id, option_id);
            if (equal == std::string::npos || !option || !options.insert(option_id).second ||
                !netplay_option_decode(key.substr(equal + 1), value) || !validate_option_value(*option, value, &problem)) {
                if (problem.empty()) problem = "Invalid host feature option.";
                break;
            }
            selected.values[option_id] = value;
        }
        if (!problem.empty()) break;
    }
    if (problem.empty() && (!want || netplay_effective_set(candidate) != want))
        problem = "The host mod selection is incomplete or noncanonical.";
    candidate.validation = validate(candidate);
    if (problem.empty() && !candidate.validation.ok)
        problem = candidate.validation.diagnostics.front().message;
    if (!problem.empty()) {
        state().error = problem;
        if (reason && cap) std::snprintf(reason, cap, "%s", problem.c_str());
        return -1;
    }
    vb_mod_runtime_begin_netplay_c();
    state().selections = std::move(candidate.selections);
    state().validation = std::move(candidate.validation); state().error.clear();
    if (reason && cap) reason[0] = 0;
    return 0;
}

const RecompNetplayModHooks netplay_mod_hooks = {
    netplay_plan_rows, netplay_installed_rows, netplay_effective, nullptr,
    netplay_check_set, netplay_adopt_set, netplay_have_package,
    nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, netplay_missing_files
};
#endif
#endif

}  // namespace

bool mod_runtime_initialize(const fs::path& root,
                            const std::string& game_id,
                            const std::string& rom_sha256,
                            std::string* error) {
    Runtime& runtime = state();
    vb_mod_runtime_deactivate();
    runtime = {};
    runtime.root = root;
    runtime.game_id = game_id;
    runtime.rom_sha256 = rom_sha256;
    if (game_id.empty() || !valid_sha256(rom_sha256)) {
        set_error(error, "invalid Virtual Boy mod target identity");
        return false;
    }
    if (!vb_diagnostics_install(root.u8string().c_str(),game_id.c_str(),rom_sha256.c_str())) {
        set_error(error,"Cannot prepare gameplay diagnostics catalog");return false;
    }
    for (const auto prepare : catalog_callbacks()) {
        if (!prepare(root.u8string().c_str(),game_id.c_str(),rom_sha256.c_str())) {
            set_error(error,"Cannot prepare engine mod catalog or title projection");return false;
        }
    }
    if (!scan(runtime, &runtime.error) ||
        !load_state(runtime, &runtime.error)) {
        set_error(error, runtime.error);
        return false;
    }
    /* Preserve a saved choice of the older, single-purpose anaglyph feature
     * when introducing the shared display selector. This moves settings only;
     * execution snapshots remain specific to their build. */
    if (!runtime.selections.count("vb-display")) {
        bool anaglyph = false;
        for (const auto& item : runtime.packages) {
            const Package* package = selected_package(runtime, item.first);
            if (!package) continue;
            for (const Feature& feature : package->features) {
                if (std::find(feature.plugins.begin(), feature.plugins.end(),
                              "vb.display.anaglyph") == feature.plugins.end()) continue;
                if (!feature_enabled(runtime, *package, feature)) continue;
                auto& old = runtime.selections[package->id].features[feature.id];
                old.enabled = false; old.has_enabled = true;
                anaglyph = true;
            }
        }
        if (anaglyph) {
            auto& selection = runtime.selections["vb-display"];
            selection.version = "1.0.0";
            auto& feature = selection.features["stereo"];
            feature.enabled = true; feature.has_enabled = true;
            feature.values["mode"] = "anaglyph";
        }
    }
    runtime.validation = validate(runtime);
    runtime.initialized = true;
    runtime.error.clear();
    return true;
}

#include "mod_identity.inc"

bool mod_runtime_commit(const fs::path& rom_path, std::string* error) {
    Runtime& runtime = state();
    if (!runtime.initialized || rom_path.empty()) {
        runtime.error = "A verified original ROM is required before activating mods.";
        set_error(error, runtime.error);
        return false;
    }
    if (!rom_path.empty()) {
        std::string digest;
        if (!sha256_file(rom_path, digest, &runtime.error)) {
            set_error(error, runtime.error);
            return false;
        }
        if (digest != runtime.rom_sha256) {
            runtime.error =
                "The selected ROM does not match this mod catalog target.";
            set_error(error, runtime.error);
            return false;
        }
    }
    runtime.validation = validate(runtime);
    if (!runtime.validation.ok) {
        runtime.error = "Resolve the highlighted mod conflicts before Play.";
        set_error(error, runtime.error);
        return false;
    }
    std::array<uint8_t,32> identity{};
    if(!committed_mod_identity(runtime,identity,&runtime.error)) {
        set_error(error,runtime.error);return false;
    }
    if (!runtime.netplay_selection && !save_state(runtime, &runtime.error)) {
        set_error(error, runtime.error);
        return false;
    }
    runtime.committed = runtime.validation;
    runtime.committed_identity=identity;
    runtime.committed_ready = true;
    runtime.error.clear();
    return true;
}

void mod_runtime_activate_plugins() {
    Runtime& runtime = state();
    if (!runtime.initialized || !runtime.committed_ready) return;
    frame_callbacks().clear();
    for (VBModActivationCallback callback : reset_callbacks())
        if (callback) callback();
    for (const ResolvedPlugin& plugin : runtime.committed.plugins) {
        runtime.activating = &plugin;
        if (plugin.callback) plugin.callback();
    }
    runtime.activating = nullptr;
}

#if defined(RECOMP_LAUNCHER)
const RecompLauncherCModProvider* mod_runtime_launcher_provider() {
    return &provider;
}
#endif

}  // namespace VBRecomp

extern "C" int vb_mod_runtime_save_choices_c(void) {
    auto& runtime = VBRecomp::state();
    if (!runtime.initialized) {
        runtime.error = "The mod catalog is not ready.";
        return 0;
    }
    if (!runtime.netplay_selection)
        return VBRecomp::save_state(runtime, &runtime.error) ? 1 : 0;
    auto offline = runtime;
    offline.selections = runtime.offline_selections;
    return VBRecomp::save_state(offline, &runtime.error) ? 1 : 0;
}

extern "C" int vb_mod_register_catalog_provider(VBModCatalogCallback callback) {
    if (!callback) return 0;
    auto& callbacks = VBRecomp::catalog_callbacks();
    if (std::find(callbacks.begin(), callbacks.end(), callback) == callbacks.end())
        callbacks.push_back(callback);
    return 1;
}

extern "C" void vb_mod_runtime_begin_netplay_c(void) {
    auto& runtime = VBRecomp::state();
    if (!runtime.netplay_selection) {
        runtime.offline_selections = runtime.selections;
        runtime.netplay_selection = true;
    }
}
extern "C" void vb_mod_runtime_end_netplay_c(void) {
    auto& runtime = VBRecomp::state();
    if (!runtime.netplay_selection) return;
    runtime.selections = std::move(runtime.offline_selections);
    runtime.netplay_selection = false;
    runtime.validation = VBRecomp::validate(runtime);
}
extern "C" const RecompNetplayModHooks* vb_mod_runtime_netplay_hooks_c(void) {
#if VB_RUNTIME_HAVE_NETPLAY && defined(RECOMP_LAUNCHER)
    return &VBRecomp::netplay_mod_hooks;
#else
    return nullptr;
#endif
}

extern "C" int vb_mod_register_activation_plugin(
    const char* id, VBModActivationCallback callback) {
    if (!id || !callback || !VBRecomp::valid_id(id)) return 0;
    auto& plugins = VBRecomp::registered_plugins();
    const auto prior = plugins.find(id);
    if (prior != plugins.end() && prior->second.activation != callback)
        return 0;
    plugins[id].activation = callback;
    return 1;
}

extern "C" int vb_mod_register_exclusive_plugin(const char* id, const char* resource,
                                                 VBModActivationCallback callback) {
    if (!resource || !VBRecomp::valid_id(resource)) return 0;
    if (!vb_mod_register_activation_plugin(id, callback)) return 0;
    auto& plugin = VBRecomp::registered_plugins()[id];
    if (!plugin.resource.empty() && plugin.resource != resource) return 0;
    plugin.resource = resource;
    return 1;
}

extern "C" int vb_mod_register_reset_callback(
    VBModActivationCallback callback) {
    if (!callback) return 0;
    auto& callbacks = VBRecomp::reset_callbacks();
    if (std::find(callbacks.begin(), callbacks.end(), callback) ==
        callbacks.end())
        callbacks.push_back(callback);
    return 1;
}

extern "C" int vb_mod_register_frame_callback(VBModFrameCallback callback) {
    if (!callback) return 0;
    auto& callbacks = VBRecomp::frame_callbacks();
    if (std::find(callbacks.begin(), callbacks.end(), callback) ==
        callbacks.end())
        callbacks.push_back(callback);
    return 1;
}

extern "C" void vb_mod_runtime_frame_tick_c(void) {
    for (VBModFrameCallback callback : VBRecomp::frame_callbacks())
        if (callback) callback();
}

extern "C" int vb_mod_runtime_initialize_c(
    const char* root, const char* game_id, const char* rom_sha256) {
    std::string error;
    return VBRecomp::mod_runtime_initialize(
        root ? fs::u8path(root) : fs::path("mods"),
        game_id ? game_id : "",
        rom_sha256 ? rom_sha256 : "", &error) ? 1 : 0;
}

extern "C" int vb_mod_runtime_commit_c(const char* rom_path) {
    std::string error;
    return VBRecomp::mod_runtime_commit(
        rom_path ? fs::u8path(rom_path) : fs::path(), &error) ? 1 : 0;
}
extern "C" void vb_mod_runtime_publish_transaction_identity(const uint8_t value[32]) {
    if(value)std::memcpy(VBRecomp::state().committed_identity.data(),value,32);
}
extern "C" void vb_mod_runtime_identity_c(uint8_t out[32]) {
    if(out)std::memcpy(out,VBRecomp::state().committed_identity.data(),32);
}

extern "C" void vb_mod_runtime_activate_plugins_c(void) {
    VBRecomp::mod_runtime_activate_plugins();
}

extern "C" const char* vb_mod_runtime_last_error_c(void) {
    return VBRecomp::state().error.c_str();
}

extern "C" const RecompLauncherCModProvider*
vb_mod_runtime_launcher_provider_c(void) {
#if defined(RECOMP_LAUNCHER)
    return VBRecomp::state().initialized
        ? VBRecomp::mod_runtime_launcher_provider() : nullptr;
#else
    return nullptr;
#endif
}


extern "C" int vb_mod_install_archive(const char* path) {
    using namespace VBRecomp;
    if (!state().initialized || !path) return 0;
    std::string id, version;
    if (!install_archive(state(), path, &id, &version, &state().error) ||
        !scan(state(), &state().error)) return 0;
    state().selections[id].version = version;
    state().validation = validate(state());
    state().error.clear();
    return 1;
}

extern "C" int vb_mod_enable(const char* package_id, const char* feature_id, int enabled) {
    using namespace VBRecomp;
    if (!package_id || !feature_id) return 0;
    const Package* p = selected_package(state(), package_id);
    if (!p || !find_feature(*p, feature_id)) {
        state().error = "Unknown package feature.";
        return 0;
    }
    auto& selection = package_selection(state(), *p).features[feature_id];
    selection.enabled = enabled != 0;
    selection.has_enabled = true;
    state().validation = validate(state());
    state().error.clear();
    return 1;
}

extern "C" int vb_mod_set_option(const char* package_id, const char* feature_id,
                                  const char* option_id, const char* value) {
    using namespace VBRecomp;
    if (!package_id || !feature_id || !option_id || !value) return 0;
    const Package* p = selected_package(state(), package_id);
    const Option* o = p ? find_option(*p, feature_id, option_id) : nullptr;
    if (!o) { state().error = "Unknown feature option."; return 0; }
    if (!validate_option_value(*o, value, &state().error)) return 0;
    package_selection(state(), *p).features[feature_id].values[option_id] = value;
    state().validation = validate(state());
    state().error.clear();
    return 1;
}

extern "C" int vb_mod_option(const char* id, char* out, unsigned capacity) {
    using namespace VBRecomp;
    auto& rt = state();
    if (!rt.activating || !id || !out || !capacity) return 0;
    const auto found = rt.activating->options.find(id);
    if (found == rt.activating->options.end()) return 0;
    const auto& value = found->second;
    if (value.size() >= capacity) return 0;
    std::memcpy(out, value.c_str(), value.size() + 1);
    return 1;
}

extern "C" int vb_mod_asset(const char* relative, char* out, unsigned capacity) {
    using namespace VBRecomp;
    auto& rt = state();
    if (!rt.activating || !relative || !out || !capacity || !safe_archive_name(relative)) return 0;
    std::error_code ec;
    const auto root = fs::canonical(rt.activating->root, ec);
    if (ec) return 0;
    const auto path = fs::canonical(root / relative, ec);
    if (ec || !fs::is_regular_file(path, ec)) return 0;
    const auto rel = path.lexically_relative(root);
    if (rel.empty() || *rel.begin() == "..") return 0;
    const auto text = path.string();
    if (text.size() >= capacity) return 0;
    std::memcpy(out, text.c_str(), text.size() + 1);
    return 1;
}

extern "C" int vb_mod_resource(const char* id, char* out, unsigned capacity) {
    using namespace VBRecomp;
    const auto& rt = state();
    if (!rt.activating || !id || !out || !capacity) return 0;
    const auto value = rt.activating->resources.find(id);
    if (value == rt.activating->resources.end() || value->second.empty() || value->second.size() >= capacity) return 0;
    std::memcpy(out, value->second.c_str(), value->second.size() + 1);
    return 1;
}

extern "C" void vb_mod_runtime_deactivate(void) {
    using namespace VBRecomp;
    frame_callbacks().clear();
    for (auto reset : reset_callbacks()) if (reset) reset();
    state().activating = nullptr;
}
