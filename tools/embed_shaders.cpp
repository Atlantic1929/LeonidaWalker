// Puts src/shaders/*.hlsl into the program: embed_shaders <folder> <out folder> writes shaders.h and shaders.cpp there (run by CMake).
// x.hlsl becomes shaders::x. #include "y.hlsl" is replaced by that file; #line keeps the compiler's messages pointing at the real place.
// Files in sub folders are parts: only what includes them gets them.
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>
namespace fs = std::filesystem;

static std::string Text(const fs::path& dir, const std::string& name, int depth) {
    std::ifstream f(dir / name); if (!f || depth > 8) throw std::runtime_error("cannot include " + name);
    std::string out = "#line 1 \"" + name + "\"\n", line; int n = 0;
    while (std::getline(f, line)) {
        n++; if (!line.empty() && line.back() == '\r') line.pop_back();
        const std::string key = "#include \"";
        if (line.compare(0, key.size(), key) == 0) out += Text(dir, line.substr(key.size(), line.rfind('"') - key.size()), depth + 1) + "#line " + std::to_string(n + 1) + " \"" + name + "\"\n";
        else out += line + "\n";
    }
    return out;
}

static void Write(const fs::path& to, const std::string& text) {       // only if it changed: else everything would be built again
    std::ifstream f(to, std::ios::binary); std::stringstream was; was << f.rdbuf(); f.close();
    if (was.str() != text) std::ofstream(to, std::ios::binary) << text;
}

int main(int argc, char** argv) {
    if (argc < 3) return 2;
    try {
        std::vector<std::string> names; for (auto& e : fs::directory_iterator(argv[1])) if (e.path().extension() == ".hlsl") names.push_back(e.path().stem().string());
        std::sort(names.begin(), names.end());
        std::string h = "// made by tools/embed_shaders.cpp from src/shaders\n#pragma once\nnamespace shaders {\n", c = "#include \"shaders.h\"\nnamespace shaders {\n";
        for (auto& n : names) {
            const std::string t = Text(argv[1], n + ".hlsl", 0); h += "extern const char* const " + n + ";\n"; c += "const char* const " + n + " =\n";
            for (size_t i = 0; i < t.size();) {                         // the compiler takes 16 KB in one piece at most
                size_t e = std::min(i + 12000, t.size()); if (e < t.size()) e = t.rfind('\n', e) + 1;
                c += "R\"hlsl(" + t.substr(i, e - i) + ")hlsl\"\n"; i = e;
            }
            c += ";\n";
        }
        Write(fs::path(argv[2]) / "shaders.h", h + "}\n"); Write(fs::path(argv[2]) / "shaders.cpp", c + "}\n"); return 0;
    } catch (std::exception& e) { std::cerr << "embed_shaders: " << e.what() << "\n"; return 1; }
}
