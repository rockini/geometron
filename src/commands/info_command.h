#pragma once

#include "../core/command.h"

namespace geometron {

// geometron info LAYER [--check-valid]
// Stampa tipo, numero di feature, estensione, campi e (opzionalmente) validita' GEOS.
class InfoCommand : public Command {
public:
    std::string name() const override { return "info"; }
    std::string title() const override { return "Informazioni su un layer"; }
    std::string summary() const override { return "mostra informazioni su un layer (shapefile o FileGDB)"; }
    std::string description() const override;
    std::vector<ParamSpec> params() const override;
    int execute(const ParamValues& values, RunContext& rc) override;
};

} // namespace geometron
