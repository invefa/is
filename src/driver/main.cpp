#include "compiler/compiler.hpp"
#include "base/arithmetic.hpp"
#include "compiler/analysis/analysis.hpp"
#include "compiler/source/sources.hpp"
#ifdef _WIN32
#include <cstdio>
#include <fcntl.h>
#include <io.h>
#endif
#include <charconv>
#include <fstream>
#include <iostream>
#include <sstream>
#include <span>
#include <string_view>

namespace {
constexpr auto usage = "Usage: isc [--run|--emit-vm|--emit-c|--emit-c-stack|--emit-prim|--analyze] "
                       "[-o FILE] [--sugar PRESET|NAME,...] [--source-path PATH] [--comptime-loop-limit N] [--] FILE|-\n"
                       "       isc --analysis-server\n";

std::optional<islang::parser::Sugars> select_sugars(std::string_view option) {
    using namespace islang::parser;
    if (option == "strict")
        return Sugars{};
    if (option == "readable")
        return Sugars{Sugar::field_owner_omission, Sugar::let_type_omission,
                      Sugar::use_constraint_omission};

    Sugars result;
    for (;;) {
        const auto comma = option.find(',');
        const auto name = option.substr(0, comma);
        const auto sugar = find_sugar(name);
        if (!sugar || !result.insert(*sugar).second) {
            std::cerr << "Unknown or duplicate syntax sugar: " << name << '\n';
            return std::nullopt;
        }
        if (comma == std::string_view::npos)
            return result;
        option.remove_prefix(comma + 1);
    }
}

bool read_count(std::string_view text, std::size_t& value) {
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    return error == std::errc{} && end == text.data() + text.size();
}

bool read_overlays(std::string_view& input, islang::SourceOverlays& overlays) {
    for (;;) {
        const auto line = input.find('\n');
        if (line == std::string_view::npos)
            return false;
        const auto header = input.substr(0, line);
        input.remove_prefix(line + 1);
        if (header.empty())
            return true;
        const auto separator = header.find(' ');
        std::size_t name_size{}, content_size{};
        if (separator == std::string_view::npos ||
            !read_count(header.substr(0, separator), name_size) ||
            !read_count(header.substr(separator + 1), content_size) ||
            !name_size || name_size > input.size() || content_size > input.size() - name_size)
            return false;
        const auto name = input.substr(0, name_size);
        if (name.find('\0') != std::string_view::npos)
            return false;
        const auto path = islang::source_path(name);
        if (!path.is_absolute())
            return false;
        overlays.insert_or_assign(path, std::string(input.substr(name_size, content_size)));
        input.remove_prefix(name_size + content_size);
    }
}

int serve_analysis() {
#ifdef _WIN32
    if (_setmode(_fileno(stdin), _O_BINARY) == -1 || _setmode(_fileno(stdout), _O_BINARY) == -1)
        return 1;
#endif
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);
    islang::AnalysisSession session;
    std::cout << "islang-analysis 1\n" << std::flush;
    std::string line;
    while (std::getline(std::cin, line)) {
        const auto separator = line.find(' ');
        const auto operation = std::string_view(line).substr(0, separator);
        if (separator == std::string::npos)
            break;
        const auto sizes = std::string_view(line).substr(separator + 1);
        if (operation == "inspect") {
            std::size_t snapshot{};
            if (!read_count(sizes, snapshot))
                break;
            session.inspect(snapshot, std::cout);
        } else if (operation == "edit" || operation == "probe") {
            const auto split = sizes.find(' ');
            std::size_t path_size{}, payload_size{};
            if (split == std::string_view::npos || !read_count(sizes.substr(0, split), path_size) ||
                !read_count(sizes.substr(split + 1), payload_size) ||
                path_size > 32768 || payload_size > 32 * 1024 * 1024)
                break;
            std::string path_bytes(path_size, '\0'), payload(payload_size, '\0');
            if (!std::cin.read(path_bytes.data(), path_bytes.size()) ||
                !std::cin.read(payload.data(), payload.size()) || path_bytes.find('\0') != std::string::npos)
                break;
            auto path = islang::source_path(path_bytes);
            std::string_view source = payload;
            islang::SourceOverlays overlays;
            if (!read_overlays(source, overlays))
                break;
            if (operation == "edit")
                session.edit(source, std::move(path), std::move(overlays), std::cout);
            else
                session.probe(source, std::move(path), std::move(overlays), std::cout);
        } else {
            break;
        }
        if (!(std::cout << std::flush))
            return 1;
    }
    if (std::cin.eof() && line.empty())
        return 0;
    std::cerr << "Invalid analysis request frame\n";
    return 2;
}

int run(std::span<const std::string> args) {
    const auto argc = args.size();
    if (argc == 2 && args[1] == "--analysis-server")
        return serve_analysis();
    std::size_t      index = 1;
    std::string_view mode;
    if (argc > index) {
        auto option = std::string_view(args[index]);
        if (option == "--run" || option == "--emit-vm" || option == "--emit-prim" || option == "--emit-c" ||
            option == "--emit-c-stack" || option == "--analyze")
            mode = args[index++];
    }
    std::filesystem::path output_path;
    islang::parser::Sugars sugars;
    bool selected_sugars = false;
    const bool c_output = mode == "--emit-c" || mode == "--emit-c-stack";
    while ((mode == "--emit-prim" || c_output) && index + 1 < argc) {
        if (args[index] == "-o" && output_path.empty())
            output_path = islang::source_path(args[index + 1]);
        else if (mode == "--emit-prim" && args[index] == "--sugar" && !selected_sugars) {
            auto selection = select_sugars(args[index + 1]);
            if (!selection)
                return 2;
            sugars = std::move(*selection);
            selected_sugars = true;
        } else
            break;
        index += 2;
    }
    std::filesystem::path source_path;
    if (index + 1 < argc && args[index] == "--source-path") {
        source_path = islang::source_path(args[index + 1]);
        index += 2;
    }
    const bool overlays_on_stdin = mode == "--analyze" && index < argc && args[index] == "--overlay-stdin";
    if (overlays_on_stdin)
        ++index;
    auto loop_limit = islang::default_comptime_loop_limit;
    if (index + 1 < argc && args[index] == "--comptime-loop-limit") {
        if (!read_count(args[index + 1], loop_limit)) {
            std::cerr << "Expected a nonnegative decimal compile-time loop limit\n";
            return 2;
        }
        index += 2;
    }
    bool escaped = index < argc && args[index] == "--";
    if (escaped)
        ++index;
    if (index + 1 != argc) {
        std::cerr << usage;
        return 2;
    }
    std::string_view path = args[index];
    if (!escaped && path == "--help") {
        std::cout << usage <<
                     "Inspect declarations, run an entry block, print VM instructions, "
                     "emit C or primitive source, or emit a JSON analysis report. Use - for stdin.\n"
                     "--emit-c-stack selects the stack-based C backend.\n"
                     "--source-path sets the base file for modules imported from stdin.\n"
                     "--sugar selects strict (default), readable, or a comma-separated list "
                     "of syntax sugar names for --emit-prim.\n";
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
    const bool stdin_source = !escaped && path == "-";
    if (overlays_on_stdin && (!stdin_source || source_path.empty())) {
        std::cerr << "--overlay-stdin requires stdin and --source-path\n";
        return 2;
    }
    if (!source_path.empty() && !stdin_source) {
        std::cerr << "--source-path requires stdin\n";
        return 2;
    }
    std::ifstream file;
    std::istream* input = &std::cin;
    if (!stdin_source) {
        source_path = islang::source_path(path);
        file.open(source_path, std::ios::binary);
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
    const auto contents = std::move(source).str();
    std::string_view input_source = contents;
    islang::SourceOverlays overlays;
    if (overlays_on_stdin && !read_overlays(input_source, overlays)) {
        std::cerr << "Invalid analysis overlay frame\n";
        return 2;
    }
    const islang::Sources text(input_source, std::move(source_path), mode == "--analyze",
                               std::move(overlays), nullptr, loop_limit);
    if (mode == "--analyze") {
        islang::analyze(text, std::cout);
        return 0;
    }
    std::vector<islang::Diag> warnings;
    auto render_warnings = [&] {
        for (const auto& warning : warnings)
            text.render(warning, std::cerr);
    };
    if (mode == "--emit-prim" || c_output) {
        std::ostringstream generated;
        const auto c_mode = mode == "--emit-c-stack" ? islang::COutput::stack : islang::COutput::native;
        auto diagnostic = c_output ? islang::emit_c(text, generated, &warnings, c_mode)
                                   : islang::emit_prim(text, generated, &warnings, sugars);
        render_warnings();
        if (diagnostic) {
            text.render(*diagnostic, std::cerr);
            return 1;
        }
        if (output_path.empty()) {
            std::cout << std::move(generated).str();
            return std::cout ? 0 : 1;
        }
        std::error_code error;
        if (!text.entry().path.empty() && std::filesystem::equivalent(text.entry().path, output_path, error)) {
            std::cerr << "Generated output must use a different file\n";
            return 1;
        }
        std::ofstream output(output_path, std::ios::binary);
        output << std::move(generated).str();
        output.close();
        if (!output) {
            std::cerr << "Cannot write " << islang::path_text(output_path) << '\n';
            return 1;
        }
        return 0;
    }
    if (!mode.empty()) {
        const auto target = mode == "--emit-vm" ? islang::CompileMode::emit : islang::CompileMode::run;
        auto artifact = islang::compile(text, &warnings, target);
        render_warnings();
        if (!artifact) {
            text.render(artifact.error(), std::cerr);
            return 1;
        }
        if (mode == "--emit-vm") {
            islang::disassemble(*artifact, std::cout);
            return 0;
        }
        auto result = islang::execute(*artifact);
        if (auto error = std::get_if<islang::Diag>(&result)) {
            text.render(*error, std::cerr);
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
        else if (auto number = std::get_if<islang::Number>(&result))
            std::cout << islang::number_text(*number) << '\n';
        else if (auto array = std::get_if<islang::VmArrayRef>(&result)) {
            islang::render_array(**array, *artifact, std::cout);
            std::cout << '\n';
        }
        else if (auto storage = std::get_if<islang::VmUnion>(&result)) {
            islang::render_union(*storage, std::cout);
            std::cout << '\n';
        }
        else if (auto fn = std::get_if<islang::VmFnRef>(&result))
            std::cout << "<fn " << fn->index << ">\n";
        else if (std::holds_alternative<islang::VmPointerRef>(result))
            std::cout << "<pointer>\n";
        else
            std::cout << "()\n";
        return 0;
    }
    auto diagnostic = islang::inspect(text, std::cout, &warnings);
    render_warnings();
    if (diagnostic) {
        text.render(*diagnostic, std::cerr);
        return 1;
    }
    return 0;
}
} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
    std::vector<std::string> args;
    for (int i = 0; i < argc; ++i)
        args.push_back(islang::path_text(std::filesystem::path(argv[i])));
    return run(args);
}
#else
int main(int argc, char** argv) {
    return run(std::vector<std::string>(argv, argv + argc));
}
#endif
