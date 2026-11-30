#pragma once

// Lettura/scrittura di file dBASE III (.dbf) per gli attributi degli shapefile.
//
// Ispirato a rc_dbf di Claudio Rocchini, con queste correzioni:
//  - i campi sono letti fino al terminatore 0x0D e i dati partono da header_size
//    (gestisce header con byte extra, es. Visual FoxPro);
//  - numeri scritti allineati a destra, senza overflow del buffer (my_ftoa scriveva
//    con sprintf anche il terminatore oltre la fine del campo) e riducendo i decimali
//    se il valore non entra nel campo;
//  - i nomi dei campi mantengono maiuscole/minuscole; la ricerca e' case-insensitive;
//  - codifica dei testi gestita (.cpg / byte LDID): in memoria i testi sono UTF-8;
//  - controllo degli errori di I/O.
//
// In memoria gli attributi sono una AttributeTable generica (vedi attribute_table.h):
//   C -> testo, N/F -> intero (N senza decimali, fino a 18 cifre) o reale,
//   L -> booleano, D -> data "AAAA-MM-GG", altri tipi -> testo.

#include "attribute_table.h"

#include <cstdint>
#include <string>

namespace geometron::io {

struct DbfReadResult {
    AttributeTable table;
    Codepage codepage = Codepage::Windows1252;
};

// codepage_hint: codifica indicata dal .cpg (se presente); altrimenti si usa il byte LDID.
DbfReadResult read_dbf(const std::string& path, const Codepage* codepage_hint = nullptr);

// Scrive la tabella. Una tabella senza campi viene scritta con un campo "ID" (N 10),
// perche' molti software non accettano dbf senza campi. Lancia std::runtime_error.
void write_dbf(const std::string& path, const AttributeTable& table, Codepage codepage = Codepage::Utf8);

// Nomi dei campi come verranno scritti nel dbf (max 10 caratteri, univoci).
std::vector<std::string> dbf_field_names(const AttributeTable& table);

} // namespace geometron::io
