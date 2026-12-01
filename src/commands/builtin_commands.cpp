// Registro dei comandi disponibili. Per aggiungere una funzionalita':
//  1. creare src/commands/<nome>_command.{h,cpp} derivando da geometron::Command;
//  2. aggiungere i file al progetto (vs/geometron_lib.vcxproj e CMakeLists.txt);
//  3. registrarlo qui sotto.

#include "../core/command.h"
#include "flow_command.h"
#include "info_command.h"
#include "snap_command.h"

namespace geometron {

void register_builtin_commands(CommandRegistry& registry) {
    registry.add(std::make_unique<InfoCommand>());
    registry.add(std::make_unique<SnapCommand>());
    registry.add(std::make_unique<FlowCommand>());
}

} // namespace geometron
