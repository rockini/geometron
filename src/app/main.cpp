// geometron: tool a riga di comando per l'elaborazione geometrica di dati spaziali
// basato su GEOS (solo API C).
//
// uso: geometron [opzioni globali] <comando> [parametri del comando]

#include "../commands/common.h"
#include "../core/command.h"
#include "../core/geos_context.h"
#include "../core/version.h"
#include "../io/attribute_table.h"
#include "../io/datasource.h"

#include <cstdio>
#include <cstdlib>
#include <exception>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#endif

using namespace geometron;

static void print_usage(const CommandRegistry& reg) {
    std::printf("geometron %s (GEOS %s, FileGDB %s)\n\n", GEOMETRON_VERSION, GeosContext::geos_version(),
                io::filegdb_supported() ? "si'" : "no");
    std::printf("uso: geometron [opzioni globali] <comando> [parametri]\n\n");
    std::printf("comandi:\n");
    for (const auto& c : reg.commands()) std::printf("  %-10s %s\n", c->name().c_str(), c->summary().c_str());
    std::printf("  %-10s %s\n", "help", "mostra l'help generale o di un comando (help <comando>)");
    std::printf("  %-10s %s\n", "version", "mostra la versione");
    std::printf("\nopzioni globali (valide in qualunque posizione):\n");
    std::printf("  -j, --threads N   numero di thread OpenMP (default: tutti i core)\n");
    std::printf("  -v, --verbose     output dettagliato e avanzamento\n");
    std::printf("  -q, --quiet       nessun output se non gli errori\n");
    std::printf("  -y, --overwrite   sovrascrive il layer di output se esiste gia'\n");
    std::printf("  -h, --help        help\n");
    std::printf("\nlayer: file .shp oppure tabella di una file geodatabase, es. C:\\dati\\catasto.gdb\\particelle\n");
}

// Argomenti in UTF-8 (su Windows argv usa la codepage ANSI: si rilegge la riga di comando wide).
static std::vector<std::string> utf8_args(int argc, char** argv) {
    std::vector<std::string> out;
#ifdef _WIN32
    (void)argc; (void)argv;
    int n = 0;
    LPWSTR* w = CommandLineToArgvW(GetCommandLineW(), &n);
    if (w) {
        for (int i = 1; i < n; ++i) out.push_back(io::wide_to_utf8(w[i]));
        LocalFree(w);
        return out;
    }
#endif
    for (int i = 1; i < argc; ++i) out.push_back(argv[i]);
    return out;
}

int main(int argc, char** argv) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);        // i messaggi sono in UTF-8
#endif
    CommandRegistry registry;
    try {
        register_builtin_commands(registry);
        const std::vector<std::string> args = utf8_args(argc, argv);

        // Estrazione delle opzioni globali (riservate: -j -v -q -y -h)
        GlobalOptions global;
        bool want_help = false;
        std::vector<std::string> rest;
        for (size_t i = 0; i < args.size(); ++i) {
            const std::string& a = args[i];
            if (a == "-j" || a == "--threads") {
                if (i + 1 >= args.size()) throw std::invalid_argument("manca il valore per --threads");
                global.threads = std::atoi(args[++i].c_str());
                if (global.threads < 1) throw std::invalid_argument("--threads deve essere >= 1");
            }
            else if (a.rfind("--threads=", 0) == 0) {
                global.threads = std::atoi(a.c_str() + 10);
                if (global.threads < 1) throw std::invalid_argument("--threads deve essere >= 1");
            }
            else if (a == "-v" || a == "--verbose") global.verbose = true;
            else if (a == "-q" || a == "--quiet") global.quiet = true;
            else if (a == "-y" || a == "--overwrite") global.overwrite = true;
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
            std::printf("geometron %s\nGEOS %s\nFileGDB: %s\n", GEOMETRON_VERSION, GeosContext::geos_version(),
                        io::filegdb_supported() ? "si'" : "non disponibile");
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

        ParamValues values;
        try {
            values = cmd->parse_args(rest);
        }
        catch (const std::invalid_argument& e) {
            std::fprintf(stderr, "errore: %s\n\n%s", e.what(), cmd->help().c_str());
            return 1;
        }
        ConsoleRunContext rc(global);
        return cmd->execute(values, rc);
    }
    catch (const std::exception& e) {
        std::fprintf(stderr, "errore: %s\n", e.what());
        return 1;
    }
}
