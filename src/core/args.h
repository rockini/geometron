#pragma once

// Parser minimale degli argomenti di un comando:
//   --nome valore | --nome=valore | -n valore | --flag | argomenti posizionali

#include <map>
#include <string>
#include <vector>

namespace geometron {

struct OptionSpec {
    std::string long_name;      // senza "--", es. "tolerance"
    char short_name = 0;        // es. 't' (0 = nessuno)
    bool takes_value = true;    // false = flag booleano
    std::string value_name;     // per l'help, es. "DIST"
    std::string help;
    bool required = false;
};

class ParsedArgs {
public:
    bool has(const std::string& name) const { return values_.count(name) != 0; }
    std::string get(const std::string& name, const std::string& def = std::string()) const;
    double get_double(const std::string& name, double def) const;
    int get_int(const std::string& name, int def) const;
    const std::vector<std::string>& positionals() const { return positionals_; }

private:
    friend class ArgParser;
    std::map<std::string, std::string> values_;
    std::vector<std::string> positionals_;
};

class ArgParser {
public:
    ArgParser& add(const OptionSpec& spec) { specs_.push_back(spec); return *this; }
    const std::vector<OptionSpec>& specs() const { return specs_; }

    // Lancia std::invalid_argument con un messaggio leggibile in caso di errore.
    ParsedArgs parse(const std::vector<std::string>& args) const;

    // Testo di help delle opzioni (una riga per opzione).
    std::string options_help() const;

private:
    const OptionSpec* find_long(const std::string& name) const;
    const OptionSpec* find_short(char c) const;
    std::vector<OptionSpec> specs_;
};

} // namespace geometron
