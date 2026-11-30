#pragma once

#include "../core/command.h"

namespace geometron {

// geometron info <file.shp> [--check-valid]
// Stampa tipo, numero di feature, bounding box, campi e (opzionalmente) validita' GEOS.
class InfoCommand : public Command {
public:
    std::string name() const override { return "info"; }
    std::string summary() const override { return "mostra informazioni su uno shapefile"; }
    std::string help() const override;
    int run(const std::vector<std::string>& args, const GlobalOptions& global) override;
};

} // namespace geometron
