#include "command.h"

#include <cstdlib>
#include <sstream>
#include <stdexcept>

namespace geometron {

// ----------------------------------------------------------------- ParamValues

std::string ParamValues::get(const std::string& name, const std::string& def) const {
    auto it = values_.find(name);
    return it == values_.end() ? def : it->second;
}

double ParamValues::get_real(const std::string& name) const {
    std::string s = get(name);
    for (auto& c : s) if (c == ',') c = '.';        // accetta anche la virgola decimale
    const char* p = s.c_str();
    char* end = nullptr;
    const double v = std::strtod(p, &end);
    if (s.empty() || end == p || *end != 0)
        throw std::invalid_argument("valore numerico non valido per '" + name + "': '" + get(name) + "'");
    return v;
}

long long ParamValues::get_integer(const std::string& name) const {
    const std::string s = get(name);
    const char* p = s.c_str();
    char* end = nullptr;
    const long long v = std::strtoll(p, &end, 10);
    if (s.empty() || end == p || *end != 0)
        throw std::invalid_argument("valore intero non valido per '" + name + "': '" + s + "'");
    return v;
}

bool ParamValues::get_flag(const std::string& name) const {
    const std::string s = get(name);
    return s == "1" || s == "true" || s == "si" || s == "yes";
}

void RunContext::check_cancelled() const {
    if (cancelled()) throw std::runtime_error("operazione annullata");
}

// --------------------------------------------------------------------- Command

static std::string kind_value_name(const ParamSpec& p) {
    if (!p.value_name.empty()) return p.value_name;
    switch (p.kind) {
    case ParamKind::InputLayer: case ParamKind::OutputLayer: return "LAYER";
    case ParamKind::Real: return "NUM";
    case ParamKind::Integer: return "N";
    case ParamKind::Choice: {
        std::string s;
        for (size_t i = 0; i < p.choices.size(); ++i) s += (i ? "|" : "") + p.choices[i];
        return s;
    }
    default: return "VAL";
    }
}

std::string Command::help() const {
    std::ostringstream os;
    os << "uso: geometron " << name();
    for (const auto& p : params())
        if (p.required) os << " --" << p.name << " " << kind_value_name(p);
    os << " [opzioni]\n\n" << description() << "\n\nparametri:\n";
    for (const auto& p : params()) {
        std::string left = "  ";
        left += p.short_name ? std::string("-") + p.short_name + ", " : std::string("    ");
        left += "--" + p.name;
        if (p.kind != ParamKind::Flag) left += " " + kind_value_name(p);
        if (left.size() < 34) left.append(34 - left.size(), ' ');
        else left += "  ";
        os << left << p.help;
        if (p.required) os << " (obbligatorio)";
        if (!p.default_value.empty()) os << " (default: " << p.default_value << ")";
        os << "\n";
    }
    os << "\nUn layer e' un file .shp oppure una tabella di una file geodatabase,\n"
          "es. C:\\dati\\catasto.gdb\\particelle (anche dentro un feature dataset: ...\\catasto.gdb\\fd\\particelle).\n"
          "\nopzioni globali: -j N (thread), -v (dettagli e avanzamento), -q (silenzioso), -y (sovrascrivi l'output)\n";
    return os.str();
}

ParamValues Command::parse_args(const std::vector<std::string>& args) const {
    const std::vector<ParamSpec> specs = params();
    auto find_long = [&](const std::string& n) -> const ParamSpec* {
        for (const auto& s : specs) if (s.name == n) return &s;
        return nullptr;
    };
    auto find_short = [&](char c) -> const ParamSpec* {
        for (const auto& s : specs) if (s.short_name && s.short_name == c) return &s;
        return nullptr;
    };

    ParamValues out;
    for (size_t i = 0; i < args.size(); ++i) {
        const std::string& a = args[i];
        const ParamSpec* spec = nullptr;
        std::string value;
        bool has_inline = false;
        if (a.size() > 2 && a[0] == '-' && a[1] == '-') {
            std::string n = a.substr(2);
            const size_t eq = n.find('=');
            if (eq != std::string::npos) { value = n.substr(eq + 1); n = n.substr(0, eq); has_inline = true; }
            spec = find_long(n);
            if (!spec) throw std::invalid_argument("opzione sconosciuta: --" + n);
        }
        else if (a.size() == 2 && a[0] == '-' && !(a[1] >= '0' && a[1] <= '9')) {
            spec = find_short(a[1]);
            if (!spec) throw std::invalid_argument("opzione sconosciuta: " + a);
        }
        else {
            // Argomento posizionale: riempie il primo layer in ingresso non ancora specificato.
            for (const auto& s : specs)
                if (s.kind == ParamKind::InputLayer && !out.has(s.name)) { spec = &s; break; }
            if (!spec) throw std::invalid_argument("argomento inatteso: " + a);
            out.set(spec->name, a);
            continue;
        }

        if (spec->kind == ParamKind::Flag) {
            if (has_inline) throw std::invalid_argument("l'opzione --" + spec->name + " non accetta valori");
            out.set(spec->name, "1");
        }
        else {
            if (!has_inline) {
                if (i + 1 >= args.size()) throw std::invalid_argument("manca il valore per --" + spec->name);
                value = args[++i];
            }
            out.set(spec->name, value);
        }
    }
    validate(out);
    return out;
}

void Command::validate(ParamValues& v) const {
    for (const auto& p : params()) {
        if (!v.has(p.name) || (p.kind != ParamKind::Flag && v.get(p.name).empty())) {
            if (!p.default_value.empty()) v.set(p.name, p.default_value);
            else if (p.required)
                throw std::invalid_argument("parametro obbligatorio mancante: " + (p.label.empty() ? p.name : p.label) + " (--" + p.name + ")");
            else continue;
        }
        switch (p.kind) {
        case ParamKind::Real: (void)v.get_real(p.name); break;
        case ParamKind::Integer: (void)v.get_integer(p.name); break;
        case ParamKind::Choice: {
            bool ok = false;
            for (const auto& c : p.choices) if (c == v.get(p.name)) ok = true;
            if (!ok) throw std::invalid_argument("valore non valido per --" + p.name + ": '" + v.get(p.name) + "'");
            break;
        }
        default: break;
        }
    }
}

// ------------------------------------------------------------- CommandRegistry

void CommandRegistry::add(std::unique_ptr<Command> cmd) {
    if (!cmd) return;
    if (find(cmd->name()))
        throw std::logic_error("comando registrato due volte: " + cmd->name());
    commands_.push_back(std::move(cmd));
}

Command* CommandRegistry::find(const std::string& name) const {
    for (const auto& c : commands_)
        if (c->name() == name) return c.get();
    return nullptr;
}

} // namespace geometron
