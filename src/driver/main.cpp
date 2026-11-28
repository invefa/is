#include "compiler/compiler.hpp"
#include "compiler/analysis/analysis.hpp"
#ifdef _WIN32
#include <cstdio>
#include <fcntl.h>
#include <io.h>
#endif
#include <fstream>
#include <iostream>
#include <sstream>
#include <string_view>

int main(int argc, char** argv) {
    int              index = 1;
    std::string_view mode;
    if (argc > index) {
        auto option = std::string_view(argv[index]);
        if (option == "--run" || option == "--emit-vm" || option == "--analyze")
            mode = argv[index++];
    }
    bool escaped = index < argc && std::string_view(argv[index]) == "--";
    if (escaped)
        ++index;
    if (index + 1 != argc) {
        std::cerr << "Usage: isc [--run|--emit-vm|--analyze] [--] FILE|-\n";
        return 2;
    }
    std::string_view path = argv[index];
    if (!escaped && path == "--help") {
        std::cout << "Usage: isc [--run|--emit-vm|--analyze] [--] FILE|-\n"
                     "Inspect declarations, run an entry block, print VM instructions, "
                     "or emit a JSON analysis report. Use - for stdin.\n";
        return 0;
    }
    if (!escaped && path == "--version") {
        std::cout << "isc development\n";
        return 0;
    }
    if (!escaped && path != "-" && path.starts_with('-')) {
        std::cerr << "Unknown option: " << path << '\n';
        return 2;
    }
    std::ifstream file;
    std::istream* input = &std::cin;
    if (escaped || path != "-") {
        file.open(argv[argc - 1], std::ios::binary);
        if (!file) {
            std::cerr << "Cannot open " << path << '\n';
            return 1;
        }
        input = &file;
    }
#ifdef _WIN32
    // Preserve original bytes and CRLF spans when reading a redirected source file.
    else if (_setmode(_fileno(stdin), _O_BINARY) == -1)
    {
        std::cerr << "Cannot set stdin to binary mode\n";
        return 1;
    }
#endif
    std::ostringstream source;
    source << input->rdbuf();
    const auto text = source.str();
    if (mode == "--analyze") {
        islang::analyze(text, std::cout);
        return 0;
    }
    if (!mode.empty()) {
        auto artifact = islang::compile(text);
        if (!artifact) {
            islang::render_diag(artifact.error(), path, text, std::cerr);
            return 1;
        }
        if (mode == "--emit-vm") {
            islang::disassemble(*artifact, std::cout);
            return 0;
        }
        auto result = islang::execute(*artifact);
        if (auto error = std::get_if<islang::Diag>(&result)) {
            islang::render_diag(*error, path, text, std::cerr);
            return 1;
        }
        if (auto value = std::get_if<std::int32_t>(&result))
            std::cout << *value << '\n';
        else if (auto value = std::get_if<std::int64_t>(&result))
            std::cout << *value << '\n';
        else if (auto value = std::get_if<std::string>(&result))
            std::cout << *value << '\n';
        else if (auto truth = std::get_if<bool>(&result))
            std::cout << std::boolalpha << *truth << '\n';
        else
            std::cout << "()\n";
        return 0;
    }
    if (auto diagnostic = islang::inspect(text, std::cout)) {
        islang::render_diag(*diagnostic, path, text, std::cerr);
        return 1;
    }
}
