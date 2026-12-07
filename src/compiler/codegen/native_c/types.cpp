#include "types.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <iomanip>
#include <locale>
#include <ostream>
#include <sstream>

namespace islang::native_c {
std::string scalar_type(ValueType type) {
    switch (type) {
        case ValueType::boolean: return "bool";
        case ValueType::character: return "uint32_t";
        case ValueType::str: return "IscStr";
        case ValueType::i8: return "int8_t";
        case ValueType::i16: return "int16_t";
        case ValueType::i32: return "int32_t";
        case ValueType::i64: case ValueType::isize: return "int64_t";
        case ValueType::u8: return "uint8_t";
        case ValueType::u16: return "uint16_t";
        case ValueType::u32: return "uint32_t";
        case ValueType::u64: case ValueType::usize: return "uint64_t";
        case ValueType::f32: return "float";
        case ValueType::f64: return "double";
        default: return "void";
    }
}

std::string numbered(std::string_view prefix, std::size_t index, std::string_view binding) {
    auto result = std::string(prefix) + std::to_string(index);
    if (!binding.empty()) {
        result += '_';
        result += binding;
    }
    return result;
}

namespace {
std::string id_text(CompentRef id) {
    return std::to_string(static_cast<std::size_t>(id));
}

template<class Float>
std::string float_literal(Runtime& runtime, Float value) {
    if (!std::isfinite(value))
        runtime.require(Support::math);
    if (std::isnan(value))
        return std::signbit(value) ? "(-NAN)" : "NAN";
    if (std::isinf(value))
        return value < 0 ? "(-INFINITY)" : "INFINITY";
    std::ostringstream output;
    output.imbue(std::locale::classic());
    output << std::hexfloat << value;
    if constexpr (std::is_same_v<Float, float>)
        output << 'f';
    return output.str();
}
} // namespace

std::string identifier(std::string_view spelling) {
    std::string result;
    for (unsigned char ch : spelling) {
        if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
            (ch >= '0' && ch <= '9') || ch == '_') {
            result += static_cast<char>(ch);
        } else {
            constexpr std::string_view hex = "0123456789abcdef";
            result += '_';
            result += hex[ch >> 4];
            result += hex[ch & 15];
        }
    }
    return result;
}

std::string c_string(std::string_view value, bool octal) {
    std::string text = "\"";
    for (unsigned char ch : value) {
        if (!octal && ch >= 32 && ch < 127 && ch != '"' && ch != '\\' && ch != '?') {
            text += static_cast<char>(ch);
        } else {
            text += '\\';
            text += static_cast<char>('0' + (ch >> 6));
            text += static_cast<char>('0' + ((ch >> 3) & 7));
            text += static_cast<char>('0' + (ch & 7));
        }
    }
    return text + '"';
}

std::string scalar(Runtime& runtime, const Scalar& value) {
    if (const auto* text = std::get_if<std::string>(&value)) {
        runtime.require(Support::string);
        return "(IscStr){(const unsigned char *)" + c_string(*text) + ", " +
               std::to_string(text->size()) + "}";
    }
    if (const auto* truth = std::get_if<bool>(&value))
        return *truth ? "true" : "false";

    auto number = std::get<Number>(value);
    if (number.type == ValueType::f32)
        return float_literal(runtime, std::bit_cast<float>(static_cast<std::uint32_t>(number.bits)));
    if (number.type == ValueType::f64)
        return float_literal(runtime, std::bit_cast<double>(number.bits));
    auto ctype = scalar_type(number.type);
    if (auto signed_value = integer_value(number); signed_value && *signed_value < 0) {
        if (*signed_value == INT64_MIN)
            return "INT64_MIN";
        return "((" + ctype + ")" + std::to_string(*signed_value) + ")";
    }
    return "((" + ctype + ")UINT64_C(" + std::to_string(number.bits) + "))";
}

std::string arithmetic(Runtime& runtime, BinaryOp op, ValueType type, std::string_view left, std::string_view right) {
    constexpr std::array symbols{"+", "-", "*", "/", "%", "&", "|", "^", "<<", ">>"};
    const auto index = static_cast<std::size_t>(op);
    if (is_float(type) && op == BinaryOp::remainder) {
        runtime.require(Support::math);
        return std::string(type == ValueType::f32 ? "fmodf(" : "fmod(") +
               std::string(left) + ", " + std::string(right) + ")";
    }
    if (is_float(type) || op == BinaryOp::bit_and || op == BinaryOp::bit_or || op == BinaryOp::bit_xor)
        return "((" + scalar_type(type) + ")(" + std::string(left) + " " + symbols[index] +
               " " + std::string(right) + "))";
    return runtime.checked(type, op) + "(" +
           std::string(left) + ", " + std::string(right) + ")";
}

std::string comparison(Runtime& runtime, Relation op, ValueType type, std::string_view left, std::string_view right) {
    constexpr std::array symbols{"==", "!=", "<", ">", "<=", ">="};
    if (type == ValueType::str) {
        runtime.require(Support::compare_string);
        return std::string(op == Relation::unequal ? "!" : "") +
               "isc_same_string(" + std::string(left) + ", " + std::string(right) + ")";
    }
    return "(" + std::string(left) + " " + symbols[static_cast<std::size_t>(op)] +
           " " + std::string(right) + ")";
}

Types::Types(const Compctx& ctx, const Bindings& bindings, Runtime& runtime)
    : ctx(ctx), runtime(runtime) {
    for (const auto& binding : bindings)
        if (ctx.is_type(binding.target))
            names.try_emplace(binding.target, identifier(binding.name));
    for (std::size_t i = 0; i < ctx.size(); ++i)
        if (const auto* slice = type_if<Slice>(&ctx[CompentRef{i}]))
            slices.try_emplace(slice->element, CompentRef{i});
}

CompentRef Types::parameter(const FnType& fn, std::size_t position) const {
    const auto type = fn.parameters[position];
    return fn.repeated == position ? slices.at(type) : type;
}

CompentRef Types::underlying(CompentRef id) const {
    if (const auto* nominal = type_if<Nominal>(&ctx[id]))
        return underlying(nominal->underlying);
    return id;
}

std::string Types::name(CompentRef id) const {
    auto named_type = [&](std::string_view prefix) {
        const auto named = names.find(id);
        return numbered(prefix, static_cast<std::size_t>(id),
                        named == names.end() ? std::string_view{} : named->second);
    };
    return std::visit([&]<class T>(const T& type) -> std::string {
        if constexpr (std::is_same_v<T, BaseType>) return scalar_type(type.type);
        else if constexpr (std::is_same_v<T, Unit>) return "void";
        else if constexpr (std::is_same_v<T, Struct>) return named_type("IscStruct");
        else if constexpr (std::is_same_v<T, Tuple>) return named_type("IscTuple");
        else if constexpr (std::is_same_v<T, Array>) return named_type("IscArray");
        else if constexpr (std::is_same_v<T, Slice>) return named_type("IscSlice");
        else if constexpr (std::is_same_v<T, Pointer>) return named_type("IscPointer");
        else if constexpr (std::is_same_v<T, Enum>) return named_type("IscEnum");
        else if constexpr (std::is_same_v<T, Union>) return named_type("IscUnion");
        else if constexpr (std::is_same_v<T, SumType>) return named_type("IscSumType");
        else if constexpr (std::is_same_v<T, FnType>) return named_type("IscClosure");
        else {
            static_assert(std::is_same_v<T, Nominal>);
            return name(type.underlying);
        }
    }, std::get<Type>(ctx[id]).as);
}

void Types::use(CompentRef id) {
    id = underlying(id);
    if (!used.insert(id).second)
        return;
    const auto& type = std::get<Type>(ctx[id]).as;
    if (const auto* base = std::get_if<BaseType>(&type); base && base->type == ValueType::str)
        runtime.require(Support::string);
    if (const auto* array = std::get_if<Array>(&type))
        use(array->element);
    else if (const auto* slice = std::get_if<Slice>(&type))
        use(slice->element);
    else if (const auto* pointer = std::get_if<Pointer>(&type))
        use(pointer->target);
    else if (const auto* tuple = std::get_if<Tuple>(&type))
        for (auto part : tuple->parts) use(part);
    else if (const auto* structure = std::get_if<Struct>(&type))
        for (auto field : structure->fields) use(ctx.region_of(field)->type);
    else if (const auto* storage = std::get_if<Union>(&type))
        for (auto field : storage->regions) use(ctx.region_of(field)->type);
    else if (const auto* fn = std::get_if<FnType>(&type)) {
        use(fn->result);
        for (std::size_t i = 0; i < fn->parameters.size(); ++i) use(parameter(*fn, i));
    } else
        for (auto variant : variants(id)) use(std::get<EnumVariant>(ctx[variant]).payload);
}

std::string Types::type(CompentRef id) {
    use(id);
    return name(id);
}

std::string Types::result(CompentRef id) {
    return id == Compctx::unit || id == Compctx::never_type ? "void" : type(id);
}

std::vector<CompentRef> Types::variants(CompentRef id) const {
    if (const auto* enumeration = type_if<Enum>(&ctx[underlying(id)])) {
        std::vector<CompentRef> variants;
        for (const auto& binding : enumeration->variants)
            variants.push_back(binding.target);
        return variants;
    }
    if (const auto* sum = type_if<SumType>(&ctx[underlying(id)]))
        return sum->variants;
    return {};
}

bool Types::tag_only(CompentRef id) const {
    const auto* enumeration = type_if<Enum>(&ctx[underlying(id)]);
    return enumeration && !enumeration->variants.empty() &&
        std::ranges::all_of(enumeration->variants, [&](const Binding& binding) {
            return std::get<EnumVariant>(ctx[binding.target]).payload == Compctx::unit;
        });
}

std::string_view Types::tag_type(std::size_t max_tag) {
    if (max_tag <= 0xffu) return "uint8_t";
    if (max_tag <= 0xffffu) return "uint16_t";
    if (max_tag <= 0xffffffffu) return "uint32_t";
    return "uint64_t";
}

std::string Types::enumerator(CompentRef id, std::size_t index) const {
    id = underlying(id);
    const auto& enumeration = type_as<Enum>(ctx[id]);
    return "isc_variant" + id_text(id) + "_" +
           numbered("", index, identifier(enumeration.variants[index].name));
}

std::string Types::field(CompentRef id, std::size_t index) const {
    id = underlying(id);
    const auto* structure = type_if<Struct>(&ctx[id]);
    const auto* storage = type_if<Union>(&ctx[id]);
    if (structure || storage) {
        const auto& members = structure ? structure->members : storage->members;
        const auto region = structure ? structure->fields[index] : storage->regions[index];
        const auto selected = std::ranges::find(members, region, &Binding::target);
        if (selected != members.end() && !selected->name.empty())
            return numbered("field", index, identifier(selected->name));
    }
    return numbered("field", index);
}

std::string Types::payload(CompentRef id) const {
    return "value" + id_text(id);
}

bool Types::managed(CompentRef id) const {
    id = underlying(id);
    if (has_type<FnType>(ctx[id]) || has_type<Slice>(ctx[id]) || has_type<Pointer>(ctx[id]))
        return true;
    if (const auto* array = type_if<Array>(&ctx[id]))
        return managed(array->element);
    if (const auto* tuple = type_if<Tuple>(&ctx[id]))
        return std::ranges::any_of(tuple->parts, [&](auto part) { return managed(part); });
    if (const auto* structure = type_if<Struct>(&ctx[id]))
        return std::ranges::any_of(structure->fields, [&](auto field) {
            return managed(ctx.region_of(field)->type);
        });
    return std::ranges::any_of(variants(id), [&](auto variant) {
        return managed(std::get<EnumVariant>(ctx[variant]).payload);
    });
}

std::string Types::cell(CompentRef id) {
    runtime.require(Support::allocation);
    use(id);
    cells.insert(id);
    return "IscCell" + id_text(id);
}

std::string Types::snapshot(CompentRef id) {
    runtime.require(Support::allocation);
    use(id);
    snapshots.insert(id);
    return "IscSnapshot" + id_text(id);
}

void Types::use_printer(CompentRef id) {
    id = underlying(id);
    use(id);
    if (print_types.insert(id).second) {
        if (const auto* array = type_if<Array>(&ctx[id]))
            use_printer(array->element);
        if (const auto* slice = type_if<Slice>(&ctx[id]))
            use_printer(slice->element);
        if (const auto* tuple = type_if<Tuple>(&ctx[id]))
            for (auto part : tuple->parts) use_printer(part);
        if (const auto* structure = type_if<Struct>(&ctx[id]))
            for (auto field : structure->fields) use_printer(ctx.region_of(field)->type);
        for (auto variant : variants(id))
            if (const auto part = std::get<EnumVariant>(ctx[variant]).payload; part != Compctx::unit)
                use_printer(part);
    }
}

std::string Types::print_value(CompentRef id, std::string_view expression) {
    use_printer(id);
    return underlying(id) == Compctx::unit ? "isc_print" + id_text(Compctx::unit) + "();" :
        "isc_print" + id_text(underlying(id)) + "(" + std::string(expression) + ", false);";
}

void Types::definition(CompentRef id, std::ostream& out, std::set<CompentRef>& emitted) const {
    id = underlying(id);
    if (!emitted.insert(id).second || has_type<BaseType>(ctx[id]) || id == Compctx::unit || tag_only(id))
        return;
    const auto& type = std::get<Type>(ctx[id]).as;
    std::vector<CompentRef> parts;
    if (const auto* array = std::get_if<Array>(&type))
        parts.push_back(array->element);
    else if (const auto* tuple = std::get_if<Tuple>(&type))
        parts = tuple->parts;
    else if (const auto* structure = std::get_if<Struct>(&type))
        for (auto field : structure->fields) parts.push_back(ctx.region_of(field)->type);
    else if (const auto* storage = std::get_if<Union>(&type))
        for (auto field : storage->regions) parts.push_back(ctx.region_of(field)->type);
    else
        for (auto variant : variants(id)) parts.push_back(std::get<EnumVariant>(ctx[variant]).payload);
    for (auto part : parts)
        definition(part, out, emitted);

    out << "struct " << name(id) << " {\n";
    if (const auto* array = std::get_if<Array>(&type)) {
        out << "    " << name(array->element) << " data[" << std::max<std::int64_t>(array->extent, 1) << "];\n";
    } else if (const auto* slice = std::get_if<Slice>(&type)) {
        out << "    const " << name(slice->element) << " *data;\n"
            << "    uint64_t length;\n    IscOwner *owner;\n";
    } else if (const auto* pointer = std::get_if<Pointer>(&type)) {
        const std::string_view readonly = pointer->writable ? "" : "const ";
        out << "    " << readonly << name(pointer->target) << " *address;\n"
            << "    IscOwner *owner;\n    const bool *initialized;\n    "
            << readonly << "uint8_t *union_size;\n";
    } else if (const auto* fn = std::get_if<FnType>(&type)) {
        out << "    " << (fn->result == Compctx::unit || fn->result == Compctx::never_type
                              ? "void" : name(fn->result))
            << " (*call)(IscOwner *";
        for (std::size_t i = 0; i < fn->parameters.size(); ++i)
            out << ", " << name(parameter(*fn, i));
        out << ");\n    IscOwner *env;\n";
    } else if (std::holds_alternative<Enum>(type) || std::holds_alternative<SumType>(type)) {
        out << "    " << tag_type(parts.size()) << " tag;\n";
        const std::set<CompentRef> unique(parts.begin(), parts.end());
        if (std::ranges::any_of(unique, [](auto part) { return part != Compctx::unit; })) {
            out << "    union {\n";
            for (auto part : unique) {
                if (part == Compctx::unit)
                    continue;
                out << "        " << name(part) << ' ' << payload(part) << ";\n";
            }
            out << "    } payload;\n";
        }
    } else {
        const bool storage = std::holds_alternative<Union>(type);
        if (storage)
            out << "    uint8_t initialized;\n    union {\n";
        if (std::ranges::all_of(parts, [](auto part) { return part == Compctx::unit; }))
            out << (storage ? "        " : "    ") << "unsigned char empty;\n";
        for (std::size_t i = 0; i < parts.size(); ++i)
            if (parts[i] != Compctx::unit)
                out << (storage ? "        " : "    ") << name(parts[i]) << ' ' << field(id, i) << ";\n";
        if (storage)
            out << "    } data;\n";
    }
    out << "};\n\n";
}

std::string Types::ownership_name(CompentRef id, Ownership op) const {
    return name(id) + (op == Ownership::retain ? "_retain" : "_release");
}

void Types::write_ownership(CompentRef id, std::ostream& out, Ownership op) const {
    const bool retain = op == Ownership::retain;
    const auto transfer = retain ? "isc_retain" : "isc_release";
    out << "static inline void " << ownership_name(id, op) << '(' << name(id) << " value) {\n";
    auto member = [&](CompentRef part, std::string field) {
        if (managed(part))
            out << "    " << ownership_name(part, op) << '(' << field << ");\n";
    };
    if (has_type<FnType>(ctx[id]))
        out << "    " << transfer << "(value.env);\n";
    else if (has_type<Slice>(ctx[id]))
        out << "    " << transfer << "(value.owner);\n";
    else if (has_type<Pointer>(ctx[id]))
        out << "    " << (retain ? "isc_weak_retain" : "isc_weak_release") << "(value.owner);\n";
    else if (const auto* array = type_if<Array>(&ctx[id])) {
        out << "    for (size_t i = 0; i < " << array->extent << "; ++i)\n";
        member(array->element, "value.data[i]");
    } else if (const auto* tuple = type_if<Tuple>(&ctx[id])) {
        for (std::size_t i = 0; i < tuple->parts.size(); ++i)
            member(tuple->parts[i], "value." + field(id, i));
    } else if (const auto* structure = type_if<Struct>(&ctx[id])) {
        for (std::size_t i = 0; i < structure->fields.size(); ++i)
            member(ctx.region_of(structure->fields[i])->type, "value." + field(id, i));
    } else {
        out << "    switch (value.tag) {\n";
        for (auto item : variants(id)) {
            const auto& variant = std::get<EnumVariant>(ctx[item]);
            if (!managed(variant.payload))
                continue;
            out << "        case " << stored_tag(variant.index) << ": "
                << ownership_name(variant.payload, op) << "(value.payload."
                << payload(variant.payload) << "); break;\n";
        }
        out << "        default: break;\n    }\n";
    }
    out << "}\n";
}

void Types::print(CompentRef id, std::ostream& out, const FnNumbers& functions) const {
    runtime.require(Support::stdio);
    if (id == Compctx::unit) {
        out << "static void isc_print" << id_text(id) << "(void) { fputs(\"()\", stdout); }\n";
        return;
    }
    if (const auto* base = type_if<BaseType>(&ctx[id])) {
        switch (base->type) {
        case ValueType::str: runtime.require(Support::print_string); break;
        case ValueType::character: runtime.require(Support::print_char); break;
        case ValueType::f32:
        case ValueType::f64: runtime.require(Support::print_real); break;
        case ValueType::boolean: break;
        default: runtime.require(Support::inttypes); break;
        }
    } else if (has_type<Union>(ctx[id])) {
        runtime.require(Support::memory);
        runtime.require(Support::inttypes);
    } else if (has_type<Enum>(ctx[id]) || has_type<SumType>(ctx[id])) {
        runtime.require(Support::inttypes);
    }
    auto nested = [&](CompentRef part, std::string_view expression) {
        out << "    isc_print" << id_text(underlying(part)) << '(';
        if (part != Compctx::unit)
            out << expression << ", true";
        out << ");\n";
    };
    out << "static void isc_print" << id_text(id) << '(' << name(id) << " value, bool nested) {\n"
        << "    (void)value; (void)nested;\n";
    if (const auto* base = type_if<BaseType>(&ctx[id])) {
        switch (base->type) {
            case ValueType::boolean: out << "    fputs(value ? \"true\" : \"false\", stdout);\n"; break;
            case ValueType::str: out << "    isc_print_str(value, nested);\n"; break;
            case ValueType::character: out << "    isc_print_char(value);\n"; break;
            case ValueType::f32: out << "    isc_print_real(value, true);\n"; break;
            case ValueType::f64: out << "    isc_print_real(value, false);\n"; break;
            case ValueType::i8: case ValueType::i16: case ValueType::i32:
            case ValueType::i64: case ValueType::isize:
                out << "    printf(\"%\" PRId64, (int64_t)value);\n"; break;
            default: out << "    printf(\"%\" PRIu64, (uint64_t)value);\n"; break;
        }
    } else if (const auto* array = type_if<Array>(&ctx[id])) {
        out << "    putchar('[');\n    for (size_t i = 0; i < " << array->extent
            << "; ++i) {\n        if (i) fputs(\", \", stdout);\n    ";
        nested(array->element, "value.data[i]");
        out << "    }\n    putchar(']');\n";
    } else if (const auto* slice = type_if<Slice>(&ctx[id])) {
        out << "    putchar('[');\n    for (uint64_t i = 0; i < value.length; ++i) {\n"
            << "        if (i) fputs(\", \", stdout);\n    ";
        nested(slice->element, "value.data[i]");
        out << "    }\n    putchar(']');\n";
    } else if (tag_only(id)) {
        out << "    printf(\"(%\" PRIu64 \",)\", (uint64_t)value);\n";
    } else if (has_type<Pointer>(ctx[id])) {
        out << "    fputs(nested && value.owner && !value.owner->refs ? \"<expired pointer>\" : "
            << "\"<pointer>\", stdout);\n";
    } else if (has_type<FnType>(ctx[id])) {
        if (auto found = functions.find(id); found != functions.end())
            for (const auto& [entry, number] : found->second)
                out << "    if (value.call == " << entry << ") { fputs(\"<fn " << number
                    << ">\", stdout); return; }\n";
        out << "    fputs(\"<fn>\", stdout);\n";
    } else if (has_type<Union>(ctx[id])) {
        out << "    uint64_t bits = 0;\n    memcpy(&bits, &value.data, value.initialized);\n"
            << "    printf(\"union(0x%\" PRIx64 \", %u initialized bytes)\", bits, (unsigned)value.initialized);\n";
    } else {
        out << "    putchar('(');\n";
        std::vector<CompentRef> parts;
        if (const auto* tuple = type_if<Tuple>(&ctx[id]))
            parts = tuple->parts;
        if (const auto* structure = type_if<Struct>(&ctx[id]))
            for (auto part : structure->fields) parts.push_back(ctx.region_of(part)->type);
        for (std::size_t i = 0; i < parts.size(); ++i) {
            if (i) out << "    fputs(\", \", stdout);\n";
            nested(parts[i], "value." + field(id, i));
        }
        if (parts.size() == 1)
            out << "    putchar(',');\n";
        auto alternatives = variants(id);
        if (!alternatives.empty()) {
            out << "    printf(\"%\" PRIu64, (uint64_t)value.tag - UINT64_C(1));\n    switch (value.tag) {\n";
            for (auto item : alternatives) {
                const auto& variant = std::get<EnumVariant>(ctx[item]);
                if (variant.payload == Compctx::unit) {
                    out << "        case " << stored_tag(variant.index) << ": putchar(','); break;\n";
                    continue;
                }
                out << "        case " << stored_tag(variant.index) << ":\n            fputs(\", \", stdout);\n        ";
                nested(variant.payload, "value.payload." + payload(variant.payload));
                out << "            break;\n";
            }
            out << "        default: break;\n    }\n";
        }
        out << "    putchar(')');\n";
    }
    out << "}\n";
}

void Types::write(std::ostream& out) const {
    std::set<CompentRef> emitted;
    for (auto id : used) {
        if (tag_only(id)) {
            const auto alternatives = variants(id);
            out << "typedef " << tag_type(alternatives.size() - 1) << ' ' << name(id) << ";\n";
            out << "enum {\n";
            for (auto item : alternatives) {
                const auto index = std::get<EnumVariant>(ctx[item]).index;
                out << "    " << enumerator(id, index) << " = " << index << ",\n";
            }
            out << "};\n";
        } else if (id != Compctx::unit && !has_type<BaseType>(ctx[id])) {
            out << "typedef struct " << name(id) << ' ' << name(id) << ";\n";
        }
    }
    out << '\n';
    for (auto id : used)
        definition(id, out, emitted);
    for (auto id : used)
        if (managed(id)) {
            runtime.require(Support::allocation);
            out << "static inline void " << ownership_name(id, Ownership::retain) << '(' << name(id) << ");\n"
                << "static inline void " << ownership_name(id, Ownership::release) << '(' << name(id) << ");\n";
        }
    for (auto id : used)
        if (managed(id)) {
            write_ownership(id, out, Ownership::retain);
            write_ownership(id, out, Ownership::release);
        }
    for (auto id : cells) {
        const auto ctype = "IscCell" + id_text(id);
        out << "typedef struct { IscOwner owner; bool initialized; " << name(id)
            << " value; } " << ctype << ";\n";
        if (managed(id))
            out << "static void isc_destroy_cell" << id_text(id)
                << "(IscOwner *owner) { " << ownership_name(id, Ownership::release)
                << "(((" << ctype << " *)owner)->value); }\n";
    }
    for (auto id : snapshots) {
        const auto ctype = "IscSnapshot" + id_text(id);
        out << "typedef struct { IscOwner owner; " << name(id) << " value; } " << ctype << ";\n";
        if (managed(id))
            out << "static void isc_destroy_snapshot" << id_text(id)
                << "(IscOwner *owner) { " << ownership_name(id, Ownership::release)
                << "(((" << ctype << " *)owner)->value); }\n";
    }
}

void Types::write_printers(std::ostream& out, const FnNumbers& functions) const {
    for (auto id : print_types)
        out << "static void isc_print" << id_text(id) << '(' << name(id)
            << (id == Compctx::unit ? ");\n" : ", bool);\n");
    for (auto id : print_types)
        print(id, out, functions);
}
} // namespace islang::native_c
