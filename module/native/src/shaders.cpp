#include "shaders.h"
#include "config.h"
#include "hooks.h"
#include "log.h"
#include <GLES3/gl3.h>
#include <algorithm>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace rtx {
namespace shader_detail {
Original<decltype(&glShaderSource)> source;
Original<decltype(&glGetShaderiv)> shaderInfo;
struct Token { size_t begin, end; std::string_view value; };
bool identifier(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_';
}
bool tokenize(const std::string &text, std::vector<Token> &tokens) {
    bool lineStart = true;
    for (size_t i = 0; i < text.size();) {
        char c = text[i];
        if (c == '\n') { lineStart = true; ++i; continue; }
        if (c == ' ' || c == '\t' || c == '\r') { ++i; continue; }
        if (lineStart && c == '#') {
            do { size_t end = text.find('\n', i);
                 if (end == std::string::npos) return true;
                 bool continuation = end && text[end - 1] == '\\';
                 i = end + 1;
                 if (!continuation) break;
            } while (i < text.size());
            lineStart = true;
            continue;
        }
        if (c == '/' && i + 1 < text.size() && text[i + 1] == '/') {
            size_t end = text.find('\n', i + 2);
            i = end == std::string::npos ? text.size() : end;
            continue;
        }
        if (c == '/' && i + 1 < text.size() && text[i + 1] == '*') {
            size_t end = text.find("*/", i + 2);
            if (end == std::string::npos) return false;
            if (text.find('\n', i) < end) lineStart = true;
            i = end + 2;
            continue;
        }
        lineStart = false;
        size_t begin = i++;
        if (identifier(c)) while (i < text.size() && identifier(text[i])) ++i;
        tokens.push_back({begin, i, std::string_view(text).substr(begin, i - begin)});
    }
    return true;
}
bool rewriteShader(std::string &text, GLenum type, bool mediump, bool vertexCull) {
    std::vector<Token> tokens;
    if (!tokenize(text, tokens)) return false;
    bool changed = false;
    if (type == GL_FRAGMENT_SHADER && mediump) {
        std::vector<size_t> edits;
        unsigned depth = 0;
        bool functionBody = false;
        for (size_t i = 0; i < tokens.size(); ++i) {
            auto value = tokens[i].value;
            if (value == "{") { if (!depth) functionBody = i && tokens[i - 1].value == ")"; ++depth; }
            if (value == "}") { if (depth) --depth; if (!depth) functionBody = false; }
            if (!functionBody || value != "highp" || i + 1 >= tokens.size()) continue;
            auto next = tokens[i + 1].value;
            // Keep integer/sampler precision, uniforms, interfaces and defaults.
            if (next == "float" || next == "vec2" || next == "vec3" || next == "vec4" ||
                next == "mat2" || next == "mat3" || next == "mat4") edits.push_back(tokens[i].begin);
        }
        for (auto edit = edits.rbegin(); edit != edits.rend(); ++edit) text.replace(*edit, 5, "mediump");
        changed = !edits.empty();
    }
    if (type != GL_VERTEX_SHADER || !vertexCull) return changed;
    tokens.clear();
    if (!tokenize(text, tokens)) return changed;
    size_t main = std::string::npos;
    bool position = false;
    for (size_t i = 0; i < tokens.size(); ++i) {
        if (tokens[i].value == "rtx_lod_original_main") return changed;
        if (tokens[i].value == "gl_Position") position = true;
        if (tokens[i].value != "void" || i + 4 >= tokens.size() ||
            tokens[i + 1].value != "main" || tokens[i + 2].value != "(") continue;
        size_t end = i + 3;
        if (tokens[end].value == "void") ++end;
        if (end + 1 >= tokens.size() || tokens[end].value != ")" || tokens[end + 1].value != "{") continue;
        if (main != std::string::npos) return changed; // conditional/ambiguous definitions
        main = tokens[i + 1].begin;
    }
    if (main == std::string::npos || !position) return changed;
    text.replace(main, 4, "rtx_lod_original_main");
    // Wrapper preserves main's early returns and never inserts into a helper's last brace.
    text += "\nvoid main() { rtx_lod_original_main(); if (gl_Position.w > " +
        std::to_string(config::vertexCullDistance) +
        ") gl_Position = vec4(2.0, 2.0, 2.0, 1.0); }\n";
    return true;
}
void shaderSource(GLuint shader, GLsizei count, const GLchar *const *strings, const GLint *lengths) {
    auto original = source.get();
    if (!original) return;
    auto passthrough = [&] { original(shader, count, strings, lengths); };
    constexpr size_t maxSource = 1024 * 1024;
    if (count <= 0 || count > 1024 || !strings) { passthrough(); return; }
    std::string text;
    for (GLsizei i = 0; i < count; ++i) {
        if (!strings[i]) { passthrough(); return; }
        size_t size = lengths && lengths[i] >= 0 ? size_t(lengths[i]) : strnlen(strings[i], maxSource + 1);
        if (size > maxSource - text.size() || memchr(strings[i], '\0', size)) { passthrough(); return; }
        text.append(strings[i], size);
    }
    GLint type = 0;
    if (auto query = shaderInfo.get()) query(shader, GL_SHADER_TYPE, &type);
    if (!rewriteShader(text, type, config::fragmentMediump, config::vertexDistanceCulling)) { passthrough(); return; }
    const char *pointer = text.data();
    GLint size = static_cast<GLint>(text.size());
    original(shader, 1, &pointer, &size);
    RTX_INFO("[ShaderLOD] shader=%u type=0x%x source rewritten", shader, type);
}
}
void registerShaderHooks() {
    if (!config::fragmentMediump && !config::vertexDistanceCulling) return;
    shader_detail::shaderInfo = reinterpret_cast<decltype(&glGetShaderiv)>(findSymbol("libGLESv2.so", "glGetShaderiv"));
    addHook(hook("libGLESv2.so", "glShaderSource", shader_detail::shaderSource, shader_detail::source));
}
}
