// geometron: tool a riga di comando per l'elaborazione geometrica di dati spaziali
// basato su GEOS (solo API C).
//
// uso: geometron [opzioni globali] <comando> [opzioni del comando]

#include "../core/command.h"
#include "../core/geos_context.h"
#include "../core/version.h"

#include <cstdio>
#include <cstdlib>
#include <exception>
#include <stdexcept>
#include <string>
#include <vector>

using namespace geometron;

static void print_usage(const CommandRegistry& reg) {
    std::printf("geometron %s (GEOS %s)\n\n", GEOMETRON_VERSION, GeosContext::geos_version());
    std::printf("uso: geometron [opzioni globali] <comando> [opzioni]\n\n");
    std::printf("comandi:\n");
    for (const auto& c : reg.commands()) std::printf("  %-10s %s\n", c->name().c_str(), c->summary().c_str());
    std::printf("  %-10s %s\n", "help", "mostra l'help generale o di un comando (help <comando>)");
    std::printf("  %-10s %s\n", "version", "mostra la versione");
    std::printf("\nopzioni globali (valide in qualunque posizione):\n");
    std::printf("  -j, --threads N   numero di thread OpenMP (default: tutti i core)\n");
    std::printf("  -v, --verbose     output dettagliato\n");
    std::printf("  -q, --quiet       nessun output se non gli errori\n");
    std::printf("  -h, --help        help\n");
}

int main(int argc, char** argv) {
    CommandRegistry registry;
    try {
        register_builtin_commands(registry);

        // Estrazione delle opzioni globali (riservate: -j/--threads, -v/--verbose, -q/--quiet, -h/--help)
        GlobalOptions global;
        bool want_help = false;
        std::vector<std::string> rest;
        for (int i = 1; i < argc; ++i) {
            std::string a = argv[i];
            if (a == "-j" || a == "--threads") {
                if (i + 1 >= argc) throw std::invalid_argument("manca il valore per --threads");
                global.threads = std::atoi(argv[++i]);
                if (global.threads < 1) throw std::invalid_argument("--threads deve essere >= 1");
            }
            else if (a.rfind("--threads=", 0) == 0) {
                global.threads = std::atoi(a.c_str() + 10);
                if (global.threads < 1) throw std::invalid_argument("--threads deve essere >= 1");
            }
            else if (a == "-v" || a == "--verbose") global.verbose = true;
            else if (a == "-q" || a == "--quiet") global.quiet = true;
            else if (a == "-h" || a == "--help") want_help = true;
            else rest.push_back(a);
        }

        if (rest.empty()) {
            print_usage(registry);
            return want_help ? 0 : 1;
        }

        const std::string cmd_name = rest[0];
        rest.erase(rest.begin());

        if (cmd_name == "version" || cmd_name == "--version") {
            std::printf("geometron %s\nGEOS %s\n", GEOMETRON_VERSION, GeosContext::geos_version());
            return 0;
        }
        if (cmd_name == "help") {
            if (rest.empty()) { print_usage(registry); return 0; }
            Command* c = registry.find(rest[0]);
            if (!c) { std::fprintf(stderr, "comando sconosciuto: %s\n", rest[0].c_str()); return 1; }
            std::printf("%s", c->help().c_str());
            return 0;
        }

        Command* cmd = registry.find(cmd_name);
        if (!cmd) {
            std::fprintf(stderr, "comando sconosciuto: %s\n\n", cmd_name.c_str());
            print_usage(registry);
            return 1;
        }
        if (want_help) {
            std::printf("%s", cmd->help().c_str());
            return 0;
        }

        try {
            return cmd->run(rest, global);
        }
        catch (const std::invalid_argument& e) {
            std::fprintf(stderr, "errore: %s\n\n%s", e.what(), cmd->help().c_str());
            return 1;
        }
    }
    catch (const std::exception& e) {
        std::fprintf(stderr, "errore: %s\n", e.what());
        return 1;
    }
}
