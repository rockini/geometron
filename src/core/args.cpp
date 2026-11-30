#include "args.h"

#include <cstdlib>
#include <sstream>
#include <stdexcept>

namespace geometron {

std::string ParsedArgs::get(const std::string& name, const std::string& def) const {
    auto it = values_.find(name);
    return it == values_.end() ? def : it->second;
}

double ParsedArgs::get_double(const std::string& name, double def) const {
    auto it = values_.find(name);
    if (it == values_.end()) return def;
    const char* s = it->second.c_str();
    char* end = nullptr;
    double v = std::strtod(s, &end);
    if (end == s || *end != 0)
        throw std::invalid_argument("valore numerico non valido per --" + name + ": '" + it->second + "'");
    return v;
}

int ParsedArgs::get_int(const std::string& name, int def) const {
    auto it = values_.find(name);
    if (it == values_.end()) return def;
    const char* s = it->second.c_str();
    char* end = nullptr;
    long v = std::strtol(s, &end, 10);
    if (end == s || *end != 0)
        throw std::invalid_argument("valore intero non valido per --" + name + ": '" + it->second + "'");
    return static_cast<int>(v);
}

const OptionSpec* ArgParser::find_long(const std::string& name) const {
    for (const auto& s : specs_) if (s.long_name == name) return &s;
    return nullptr;
}

const OptionSpec* ArgParser::find_short(char c) const {
    for (const auto& s : specs_) if (s.short_name && s.short_name == c) return &s;
    return nullptr;
}

ParsedArgs ArgParser::parse(const std::vector<std::string>& args) const {
    ParsedArgs out;
    for (size_t i = 0; i < args.size(); ++i) {
        const std::string& a = args[i];
        const OptionSpec* spec = nullptr;
        std::string inline_value;
        bool has_inline = false;

        if (a.size() > 2 && a[0] == '-' && a[1] == '-') {
            std::string name = a.substr(2);
            size_t eq = name.find('=');
            if (eq != std::string::npos) {
                inline_value = name.substr(eq + 1);
                name = name.substr(0, eq);
                has_inline = true;
            }
            spec = find_long(name);
            if (!spec) throw std::invalid_argument("opzione sconosciuta: --" + name);
        }
        else if (a.size() == 2 && a[0] == '-' && a[1] != '-' && !(a[1] >= '0' && a[1] <= '9')) {
            spec = find_short(a[1]);
            if (!spec) throw std::invalid_argument("opzione sconosciuta: " + a);
        }
        else {
            out.positionals_.push_back(a);
            continue;
        }

        if (spec->takes_value) {
            if (!has_inline) {
                if (i + 1 >= args.size())
                    throw std::invalid_argument("manca il valore per --" + spec->long_name);
                inline_value = args[++i];
            }
            out.values_[spec->long_name] = inline_value;
        }
        else {
            if (has_inline) throw std::invalid_argument("l'opzione --" + spec->long_name + " non accetta valori");
            out.values_[spec->long_name] = "1";
        }
    }

    for (const auto& s : specs_)
        if (s.required && !out.has(s.long_name))
            throw std::invalid_argument("opzione obbligatoria mancante: --" + s.long_name);
    return out;
}

std::string ArgParser::options_help() const {
    std::ostringstream os;
    for (const auto& s : specs_) {
        std::string left = "  ";
        left += s.short_name ? std::string("-") + s.short_name + ", " : std::string("    ");
        left += "--" + s.long_name;
        if (s.takes_value) left += " " + (s.value_name.empty() ? std::string("VAL") : s.value_name);
        if (left.size() < 32) left.append(32 - left.size(), ' ');
        else left += "  ";
        os << left << s.help << (s.required ? " (obbligatoria)" : "") << "\n";
    }
    return os.str();
}

} // namespace geometron
