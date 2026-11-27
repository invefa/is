#include "frontend.hpp"
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string_view>

int main(int argc, char** argv) {
    const bool escaped = argc == 3 && std::string_view(argv[1]) == "--";
    if (argc != 2 && !escaped) {
        std::cerr << "Usage: islang [--] FILE|-\n";
        return 2;
    }
    std::string_view path = argv[argc - 1];
    if (!escaped && path == "--help") {
        std::cout << "Usage: islang [--] FILE|-\nCheck primitive declarations and list their bindings. Use - for stdin.\n";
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
    std::ostringstream source;
    source << input->rdbuf();
    try {
        islang::inspect(source.str(), std::cout);
    } catch (const std::runtime_error& error) {
        std::cerr << path << ':' << error.what() << '\n';
        return 1;
    }
}
