#pragma once

// Architettura comandi/sottocomandi.
//
// Ogni funzionalita' del tool e' un Command registrato nel CommandRegistry.
// Un comando DESCRIVE i propri parametri (ParamSpec): dalla stessa descrizione
// vengono generati sia il parser della riga di comando e il suo help, sia i
// controlli dell'interfaccia grafica. Per aggiungere una funzionalita' quindi
// basta implementare un nuovo Command: CLI e GUI si adeguano da sole.
//
// Lo schema tipico di execute() e': carica uno o piu' layer, elabora con GEOS
// (solo API C), salva il risultato. Messaggi, avanzamento e annullamento passano
// per RunContext, cosi' lo stesso codice funziona in console e nella GUI.

#include <atomic>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace geometron {

// Opzioni globali, valide per tutti i comandi.
struct GlobalOptions {
    int threads = 0;            // 0 = default di OpenMP
    bool verbose = false;
    bool quiet = false;
    bool overwrite = false;     // sovrascrive l'output se esiste gia'
};

// ------------------------------------------------------------------ parametri

enum class ParamKind {
    InputLayer,     // layer in ingresso (shapefile o tabella FileGDB)
    OutputLayer,    // layer in uscita
    Real,           // numero reale
    Integer,        // numero intero
    Text,           // testo libero
    Choice,         // una tra 'choices'
    Flag            // si'/no
};

// Tipo geometrico atteso per un layer (per i filtri dei dialoghi e per i messaggi).
enum class GeomHint { Any, Point, Line, Polygon };

struct ParamSpec {
    std::string name;                   // nome lungo per la CLI, es. "tolerance" (--tolerance)
    char short_name = 0;                // es. 't' (-t), 0 = nessuno
    ParamKind kind = ParamKind::Text;
    std::string label;                  // etichetta per la GUI, es. "Tolleranza"
    std::string help;                   // descrizione (help CLI e tooltip GUI)
    bool required = false;
    std::string default_value;          // valore di default (testo), vuoto = nessuno
    std::vector<std::string> choices;   // per Choice
    GeomHint geom = GeomHint::Any;      // per InputLayer/OutputLayer
    std::string value_name;             // per l'help CLI, es. "DIST"
};

// Valori dei parametri (sempre come testo, convertiti e validati dai getter).
class ParamValues {
public:
    void set(const std::string& name, const std::string& value) { values_[name] = value; }
    bool has(const std::string& name) const { return values_.count(name) != 0; }
    std::string get(const std::string& name, const std::string& def = std::string()) const;
    double get_real(const std::string& name) const;     // lancia std::invalid_argument
    long long get_integer(const std::string& name) const;
    bool get_flag(const std::string& name) const;
    const std::map<std::string, std::string>& all() const { return values_; }

private:
    std::map<std::string, std::string> values_;
};

// ----------------------------------------------------------------- esecuzione

// Canale tra un comando in esecuzione e chi lo ha lanciato (console o GUI).
// Le funzioni possono essere chiamate da qualunque thread, ma progress() va
// chiamata da un solo thread alla volta per ogni etichetta.
class RunContext {
public:
    explicit RunContext(const GlobalOptions& g) : options(g) {}
    virtual ~RunContext() = default;

    virtual void info(const std::string& msg) = 0;      // messaggi normali (risultati)
    virtual void warning(const std::string& msg) = 0;
    virtual void detail(const std::string& msg) = 0;    // solo in modalita' verbose
    // Avanzamento di una fase: total = 0 se ignoto. final = true alla fine della fase.
    virtual void progress(const std::string& phase, size_t done, size_t total, bool final_update) = 0;

    // Annullamento cooperativo (GUI): i comandi lo controllano nei cicli lunghi.
    bool cancelled() const { return cancel_ != nullptr && cancel_->load(); }
    void set_cancel_flag(const std::atomic<bool>* f) { cancel_ = f; }
    // Lancia std::runtime_error("operazione annullata") se richiesto.
    void check_cancelled() const;

    GlobalOptions options;

private:
    const std::atomic<bool>* cancel_ = nullptr;
};

// ------------------------------------------------------------------- comandi

class Command {
public:
    virtual ~Command() = default;

    virtual std::string name() const = 0;           // nome CLI, es. "snap"
    virtual std::string title() const = 0;          // nome per la GUI, es. "Snap poligoni su linee"
    virtual std::string summary() const = 0;        // descrizione su una riga
    virtual std::string description() const = 0;    // descrizione estesa (help)
    virtual std::vector<ParamSpec> params() const = 0;

    // Esegue con parametri gia' validati. Ritorna il codice di uscita (0 = ok).
    virtual int execute(const ParamValues& values, RunContext& ctx) = 0;

    // ---- generati dalla descrizione dei parametri
    std::string help() const;
    // Converte gli argomenti CLI in valori; applica i default; lancia std::invalid_argument.
    ParamValues parse_args(const std::vector<std::string>& args) const;
    // Controlla obbligatori, numeri e scelte; applica i default. Lancia std::invalid_argument.
    void validate(ParamValues& values) const;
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
