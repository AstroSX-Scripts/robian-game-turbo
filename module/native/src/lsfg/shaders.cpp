#include "shaders.h"
#include "files.h"
#include "../log.h"
#include <dxbc_modinfo.h>
#include <dxbc_module.h>
#include <dxbc_reader.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <mutex>
#include <stdexcept>
#include <unistd.h>

namespace rtx::lsfg {
namespace {
std::shared_ptr<const Shaders> active;
std::mutex cacheMutex;
std::string cacheKey, cacheBundle;
uint32_t word(const std::vector<uint8_t> &data, size_t offset, unsigned bytes = 4) {
    if (offset > data.size() || bytes > data.size() - offset) throw std::runtime_error("truncated PE resource");
    uint32_t out = 0;
    for (unsigned i = 0; i < bytes; ++i) out |= uint32_t(data[offset + i]) << (8 * i);
    return out;
}
struct Section { uint32_t rva, raw, bytes; };
std::map<uint32_t, std::vector<uint8_t>> resources(const std::vector<uint8_t> &data) {
    if (word(data, 0, 2) != 0x5a4d) throw std::runtime_error("DLL is not a PE file");
    size_t pe = word(data, 60);
    if (word(data, pe) != 0x4550) throw std::runtime_error("invalid PE signature");
    uint32_t count = word(data, pe + 6, 2), optionalSize = word(data, pe + 20, 2);
    size_t optional = pe + 24, directory;
    auto magic = word(data, optional, 2);
    if (magic == 0x20b) directory = 112;
    else if (magic == 0x10b) directory = 96;
    else throw std::runtime_error("unsupported PE optional header");
    if (!count || count > 96 || optionalSize < directory + 24) throw std::runtime_error("invalid PE section table");
    std::vector<Section> sections;
    for (unsigned i = 0; i < count; ++i) {
        size_t offset = optional + optionalSize + 40 * i;
        sections.push_back({word(data, offset + 12), word(data, offset + 20), word(data, offset + 16)});
    }
    auto map = [&](uint32_t rva, uint32_t size) -> size_t {
        for (auto section : sections) if (rva >= section.rva && uint64_t(rva) - section.rva <= section.bytes) {
            uint64_t delta = uint64_t(rva) - section.rva;
            uint64_t offset = uint64_t(section.raw) + delta;
            if (size <= section.bytes - delta && offset <= data.size() && size <= data.size() - offset) return size_t(offset);
        }
        throw std::runtime_error("invalid resource RVA");
    };
    uint32_t rootRva = word(data, optional + directory + 16), rootBytes = word(data, optional + directory + 20);
    size_t root = map(rootRva, rootBytes);
    auto directoryWord = [&](uint32_t relative, unsigned size = 4) {
        if (relative > rootBytes || size > rootBytes - relative) throw std::runtime_error("resource directory overflow");
        return word(data, root + relative, size);
    };
    std::map<uint32_t, std::vector<uint8_t>> out;
    uint32_t remainingEntries = 8192;
    auto walk = [&](auto &&self, uint32_t offset, unsigned depth, uint32_t id) -> void {
        if (depth > 2) throw std::runtime_error("resource directory cycle");
        uint32_t entries = directoryWord(offset + 12, 2) + directoryWord(offset + 14, 2);
        if (entries > 4096 || entries > remainingEntries) throw std::runtime_error("too many PE resources");
        remainingEntries -= entries;
        for (uint32_t i = 0; i < entries; ++i) {
            uint32_t name = directoryWord(offset + 16 + 8 * i);
            uint32_t target = directoryWord(offset + 20 + 8 * i);
            if ((name & 0x80000000u) || (depth == 0 && name != 10)) continue;
            uint32_t resourceId = depth == 1 ? name : id;
            if (target & 0x80000000u) self(self, target & 0x7fffffffu, depth + 1, resourceId);
            else if (depth == 2 && !out.count(resourceId)) {
                uint32_t rva = directoryWord(target), length = directoryWord(target + 4);
                if (length > 4 * 1024 * 1024) throw std::runtime_error("oversized shader resource");
                size_t raw = map(rva, length);
                out[resourceId] = std::vector<uint8_t>(data.begin() + raw, data.begin() + raw + length);
            }
        }
    };
    walk(walk, 0, 0, 0);
    return out;
}
std::vector<uint8_t> translate(const std::vector<uint8_t> &input) {
    if (word(input, 0) == 0x07230203) return input;
    if (word(input, 0) != 0x43425844 || input.size() < 32 || word(input, 24) != input.size())
        throw std::runtime_error("invalid DXBC container");
    uint32_t count = word(input, 28);
    if (count > 128 || uint64_t(count) * 4 + 32 > input.size()) throw std::runtime_error("invalid DXBC chunks");
    for (uint32_t i = 0; i < count; ++i) {
        size_t offset = word(input, 32 + 4 * i);
        uint32_t length = word(input, offset + 4);
        if (offset + 8 > input.size() || length > input.size() - offset - 8) throw std::runtime_error("truncated DXBC chunk");
        uint32_t tag = word(input, offset);
        if (tag == 0x52444853 || tag == 0x58454853) {
            if (length < 8 || length % 4 || word(input, offset + 12) < 2 || word(input, offset + 12) > length / 4 ||
                (word(input, offset + 8) >> 16) != 5) throw std::runtime_error("invalid DXBC compute program");
        }
    }
    dxvk::DxbcReader reader(reinterpret_cast<const char *>(input.data()), input.size());
    dxvk::DxbcModule module(reader);
    dxvk::DxbcModuleInfo info{};
    auto code = module.compile(info, "RootGameTurbo_LSFG");
    std::vector<uint8_t> out(code.size());
    std::memcpy(out.data(), code.data(), out.size());
    return out;
}
bool normalize(std::vector<uint8_t> &bytes) {
    if (bytes.size() < 20 || bytes.size() % 4 || word(bytes, 0) != 0x07230203) throw std::runtime_error("invalid SPIR-V module");
    std::vector<uint32_t> words(bytes.size() / 4);
    std::memcpy(words.data(), bytes.data(), bytes.size());
    struct Type { uint32_t kind = 4, next = 0; };
    struct Binding { uint32_t id, value, set = 0; size_t binding, setWord = 0; };
    std::map<uint32_t, Type> types;
    std::map<uint32_t, uint32_t> variables;
    std::map<uint32_t, Binding> bindings;
    std::map<uint32_t, std::pair<uint32_t, size_t>> sets;
    bool memoryModel = false;
    for (size_t offset = 5; offset < words.size();) {
        uint32_t length = words[offset] >> 16, op = words[offset] & 65535;
        if (!length || length > words.size() - offset) throw std::runtime_error("invalid SPIR-V instruction");
        auto at = [&](unsigned i) { if (i >= length) throw std::runtime_error("short SPIR-V instruction"); return words[offset + i]; };
        if (op == 14) memoryModel = at(2) == 3;
        if (op == 26) types[at(1)] = {1, 0};
        if (op == 25) types[at(1)] = {at(7) == 2 ? 3u : 2u, 0};
        if (op == 30) types[at(1)] = {0, 0};
        if (op == 32) types[at(1)] = {4, at(3)};
        if (op == 28 || op == 29) types[at(1)] = {4, at(2)};
        if (op == 59) variables[at(2)] = at(1);
        if (op == 71 && at(2) == 33) bindings[at(1)] = {at(1), at(3), 0, offset + 3};
        if (op == 71 && at(2) == 34) sets[at(1)] = {at(3), offset + 3};
        offset += length;
    }
    auto kind = [&](uint32_t id) {
        uint32_t type = variables.at(id);
        for (unsigned depth = 0; depth < 16; ++depth) {
            auto found = types.find(type);
            if (found == types.end()) break;
            if (found->second.kind != 4) return found->second.kind;
            type = found->second.next;
        }
        throw std::runtime_error("unsupported shader descriptor type");
    };
    std::vector<Binding> ordered;
    for (auto [id, binding] : bindings) {
        if (!sets.count(id)) throw std::runtime_error("shader binding has no set");
        binding.set = sets[id].first; binding.setWord = sets[id].second;
        ordered.push_back(binding);
    }
    std::sort(ordered.begin(), ordered.end(), [&](const Binding &a, const Binding &b) {
        auto ka = kind(a.id), kb = kind(b.id);
        return ka != kb ? ka < kb : a.set != b.set ? a.set < b.set : a.value < b.value;
    });
    for (uint32_t i = 0; i < ordered.size(); ++i) {
        words[ordered[i].binding] = i; words[ordered[i].setWord] = 0;
    }
    std::memcpy(bytes.data(), words.data(), bytes.size());
    return memoryModel;
}
void append(std::string &out, uint32_t value) { out.append(reinterpret_cast<const char *>(&value), 4); }
uint32_t take(const std::string &input, size_t &offset) {
    if (offset > input.size() || input.size() - offset < 4) throw std::runtime_error("truncated shader bundle");
    uint32_t value; std::memcpy(&value, input.data() + offset, 4); offset += 4; return value;
}
}
bool loadShaderBundle(const Config &s, uint32_t user, std::string &bundle) {
    bundle.clear();
    try {
        std::lock_guard<std::mutex> lock(cacheMutex);
        DllFile file;
        if (!openDll(s, user, file)) throw std::runtime_error("all DLL source paths failed; see LSFGFile errors");
        if (file.key == cacheKey && !cacheBundle.empty()) {
            RTX_INFO("[LSFG] using cached DLL shaders path=%s", file.path.c_str());
            bundle = cacheBundle; return true;
        }
        std::vector<uint8_t> data;
        if (!readDll(file, data)) throw std::runtime_error("DLL read failed; see LSFGFile errors");
        RTX_INFO("[LSFGFile] opened path=%s configured=%s bytes=%zu user=%u euid=%u",
            file.path.c_str(), s.dllPath, data.size(), user, unsigned(geteuid()));
        RTX_INFO("[LSFG] preparing DLL shaders; cold DXBC translation can delay app startup");
        auto blobs = resources(data);
        uint32_t offset = 0;
        auto complete = [&](uint32_t shift) {
            for (uint32_t id = 255; id <= 302; ++id)
                if (!blobs.count(id + shift) || blobs.at(id + shift).size() < 20 || word(blobs.at(id + shift), 0) != 0x07230203) return false;
            return true;
        };
        if (s.fp16 && complete(49)) offset = 49;
        else if (complete(98)) offset = 98;
        if (s.fp16 && offset != 49) RTX_WARN("[LSFG] DLL has no complete FP16 set; using FP32");
        std::array<std::vector<uint8_t>, 48> shaders;
        bool model = false;
        for (uint32_t id = 255; id <= 302; ++id) {
            auto source = blobs.find(id + offset);
            if (source == blobs.end()) throw std::runtime_error("DLL lacks LSFG 3.1 resources");
            shaders[id - 255] = translate(source->second);
            model = normalize(shaders[id - 255]) || model;
        }
        append(bundle, 0x4c534647); append(bundle, 1); append(bundle, offset == 49); append(bundle, model);
        for (const auto &code : shaders) {
            append(bundle, uint32_t(code.size())); bundle.append(reinterpret_cast<const char *>(code.data()), code.size());
        }
        if (bundle.size() > maxShaderBytes) throw std::runtime_error("shader bundle exceeds budget");
        cacheKey = file.key; cacheBundle = bundle;
        RTX_INFO("[LSFG] extracted 48 shaders: source=%s precision=%s bundleBytes=%zu; DLL is not executed",
            offset ? "SPIR-V" : "DXBC translated", offset == 49 ? "FP16" : "FP32", bundle.size());
        return true;
    } catch (const std::exception &error) {
        bundle.clear(); RTX_WARN("[LSFG] DLL shader preparation failed: %s; native frames retained", error.what()); return false;
    }
}
bool acceptShaderBundle(const std::string &bundle) {
    try {
        if (bundle.empty() || bundle.size() > maxShaderBytes) return false;
        size_t offset = 0;
        if (take(bundle, offset) != 0x4c534647 || take(bundle, offset) != 1) return false;
        uint32_t fp16 = take(bundle, offset), model = take(bundle, offset);
        if (fp16 > 1 || model > 1) return false;
        auto result = std::make_shared<Shaders>(); result->fp16 = fp16; result->memoryModel = model;
        for (unsigned i = 0; i < 48; ++i) {
            uint32_t size = take(bundle, offset);
            if (size < 20 || size % 4 || size > 4 * 1024 * 1024 || size > bundle.size() - offset) return false;
            result->code.emplace_back(bundle.begin() + offset, bundle.begin() + offset + size);
            if (word(result->code.back(), 0) != 0x07230203) return false;
            const auto &code = result->code.back();
            result->version = std::max(result->version, word(code, 4));
            for (size_t at = 20; at < code.size();) {
                uint32_t instruction = word(code, at), sizeWords = instruction >> 16;
                if (!sizeWords || sizeWords > (code.size() - at) / 4) return false;
                if ((instruction & 65535) == 17) {
                    if (sizeWords != 2) return false;
                    uint32_t cap = word(code, at + 4);
                    result->requirements |= cap == 56 ? WriteImage : cap == 55 ? ReadImage : cap == 49 ? ExtendedImage :
                        cap == 25 ? Gather : cap == 22 ? Int16 : cap == 11 ? Int64 : cap == 9 ? Float16 :
                        cap == 5346 ? MemoryDeviceScope : cap == 4433 ? Storage16 : cap == 4434 ? Uniform16 :
                        cap == 4435 ? Push16 : cap == 4436 ? Input16 : 0;
                }
                at += sizeWords * 4;
            }
            offset += size;
        }
        if (offset != bundle.size()) return false;
        active = std::move(result); return true;
    } catch (const std::exception &) { return false; }
}
std::shared_ptr<const Shaders> shaders() { return active; }
void clearShaders() { active.reset(); }
std::vector<uint8_t> Shaders::load(const std::string &name) const {
    static const std::map<std::string, uint32_t> names{
        {"mipmaps", 255},
        {"alpha[0]", 267},
        {"alpha[1]", 268},
        {"alpha[2]", 269},
        {"alpha[3]", 270},
        {"beta[0]", 275},
        {"beta[1]", 276},
        {"beta[2]", 277},
        {"beta[3]", 278},
        {"beta[4]", 279},
        {"gamma[0]", 257},
        {"gamma[1]", 259},
        {"gamma[2]", 260},
        {"gamma[3]", 261},
        {"gamma[4]", 262},
        {"delta[0]", 257},
        {"delta[1]", 263},
        {"delta[2]", 264},
        {"delta[3]", 265},
        {"delta[4]", 266},
        {"delta[5]", 258},
        {"delta[6]", 271},
        {"delta[7]", 272},
        {"delta[8]", 273},
        {"delta[9]", 274},
        {"generate", 256},
        {"p_mipmaps", 255},
        {"p_alpha[0]", 290},
        {"p_alpha[1]", 291},
        {"p_alpha[2]", 292},
        {"p_alpha[3]", 293},
        {"p_beta[0]", 298},
        {"p_beta[1]", 299},
        {"p_beta[2]", 300},
        {"p_beta[3]", 301},
        {"p_beta[4]", 302},
        {"p_gamma[0]", 280},
        {"p_gamma[1]", 282},
        {"p_gamma[2]", 283},
        {"p_gamma[3]", 284},
        {"p_gamma[4]", 285},
        {"p_delta[0]", 280},
        {"p_delta[1]", 286},
        {"p_delta[2]", 287},
        {"p_delta[3]", 288},
        {"p_delta[4]", 289},
        {"p_delta[5]", 281},
        {"p_delta[6]", 294},
        {"p_delta[7]", 295},
        {"p_delta[8]", 296},
        {"p_delta[9]", 297},
        {"p_generate", 256},
    };
    auto found = names.find(name);
    if (found == names.end() || code.size() != 48) throw std::runtime_error("unknown LSFG shader name");
    return code.at(found->second - 255);
}
}
