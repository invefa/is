#include "compiler/compiler.hpp"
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
    if (argc > index &&
        (std::string_view(argv[index]) == "--run" || std::string_view(argv[index]) == "--emit-vm"))
        mode = argv[index++];
    bool escaped = index < argc && std::string_view(argv[index]) == "--";
    if (escaped)
        ++index;
    if (index + 1 != argc) {
        std::cerr << "Usage: islang [--run|--emit-vm] [--] FILE|-\n";
        return 2;
    }
    std::string_view path = argv[index];
    if (!escaped && path == "--help") {
        std::cout << "Usage: islang [--run|--emit-vm] [--] FILE|-\nInspect declarations (default), "
                     "run an entry block or print its VM instructions. Use - for stdin.\n";
        return 0;
    }
    if (!escaped && path == "--version") {
        std::cout << "islang development\n";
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
    if (!mode.empty()) {
        auto program = islang::compile(text);
        if (!program) {
            islang::render_diagnostic(program.error(), path, text, std::cerr);
            return 1;
        }
        if (mode == "--emit-vm") {
            islang::disassemble(*program, std::cout);
            return 0;
        }
        auto result = islang::execute(*program);
        if (auto error = std::get_if<islang::Diagnostic>(&result)) {
            islang::render_diagnostic(*error, path, text, std::cerr);
            return 1;
        }
        if (auto value = std::get_if<std::int32_t>(&result))
            std::cout << *value << '\n';
        else if (auto truth = std::get_if<bool>(&result))
            std::cout << std::boolalpha << *truth << '\n';
        else
            std::cout << "()\n";
        return 0;
    }
    if (auto diagnostic = islang::inspect(text, std::cout)) {
        islang::render_diagnostic(*diagnostic, path, text, std::cerr);
        return 1;
    }
}
