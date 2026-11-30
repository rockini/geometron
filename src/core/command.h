#pragma once

// Architettura comandi/sottocomandi.
//
// Ogni funzionalita' del tool e' un Command registrato nel CommandRegistry.
// Lo schema tipico di un comando e': carica uno o piu' layer (shapefile),
// esegue un'elaborazione con GEOS (API C), salva il risultato.
// Per aggiungere un comando: derivare da Command, implementare i metodi,
// e registrarlo in register_builtin_commands() (src/commands/builtin_commands.cpp).

#include <memory>
#include <string>
#include <vector>

namespace geometron {

// Opzioni globali, valide per tutti i comandi.
struct GlobalOptions {
    int threads = 0;        // 0 = default di OpenMP
    bool verbose = false;
    bool quiet = false;
};

class Command {
public:
    virtual ~Command() = default;

    virtual std::string name() const = 0;
    virtual std::string summary() const = 0;     // descrizione su una riga
    virtual std::string help() const = 0;        // help completo (uso + opzioni)

    // Esegue il comando. args = argomenti dopo il nome del comando.
    // Ritorna il codice di uscita del processo (0 = ok).
    virtual int run(const std::vector<std::string>& args, const GlobalOptions& global) = 0;
};

class CommandRegistry {
public:
    void add(std::unique_ptr<Command> cmd);
    Command* find(const std::string& name) const;
    const std::vector<std::unique_ptr<Command>>& commands() const { return commands_; }

private:
    std::vector<std::unique_ptr<Command>> commands_;
};

// Registra tutti i comandi disponibili.
void register_builtin_commands(CommandRegistry& registry);

} // namespace geometron
