#pragma once

// Lettura/scrittura di file dBASE III (.dbf) per gli attributi degli shapefile.
//
// Ispirato a rc_dbf di Claudio Rocchini, con queste correzioni:
//  - i record sono conservati come byte grezzi: copiando una tabella gli attributi
//    restano identici bit a bit (nessuna perdita di precisione o di formato);
//  - i nomi dei campi mantengono il maiuscolo/minuscolo originale (l'originale li
//    convertiva in minuscolo anche in scrittura); la ricerca per nome e' case-insensitive;
//  - i campi sono letti fino al terminatore 0x0D e i dati partono da header_size
//    (gestisce header con byte extra, es. Visual FoxPro);
//  - scrittura dei numeri allineata a destra e senza overflow del buffer
//    (my_ftoa scriveva con sprintf anche il terminatore oltre la fine del campo);
//  - conservazione del byte "language driver" (codepage) e del flag di cancellazione;
//  - controllo degli errori di I/O.

#include <cstdint>
#include <string>
#include <vector>

namespace geometron::io {

struct DbfField {
    std::string name;           // max 10 caratteri
    char type = 'C';            // C, N, F, L, D, ...
    uint8_t length = 0;
    uint8_t decimals = 0;
    uint16_t offset = 0;        // offset nel record (il byte 0 e' il flag di cancellazione)
};

class DbfTable {
public:
    // ---- schema
    const std::vector<DbfField>& fields() const { return fields_; }
    // Aggiunge un campo (solo a tabella vuota). Lancia std::invalid_argument.
    void add_field(const std::string& name, char type, int length, int decimals = 0);
    int field_index(const std::string& name) const;     // -1 se assente (case-insensitive)
    uint16_t record_size() const { return record_size_; }

    // ---- righe
    size_t row_count() const { return rows_.size(); }
    size_t add_row();                                   // riga vuota (tutti spazi)
    void add_raw_row(const std::string& raw);           // riga grezza (lunghezza = record_size)
    const std::string& raw_row(size_t row) const { return rows_[row]; }
    bool is_deleted(size_t row) const { return !rows_[row].empty() && rows_[row][0] == '*'; }
    void set_deleted(size_t row, bool del) { rows_[row][0] = del ? '*' : ' '; }

    // ---- valori
    std::string get_raw(size_t row, int field) const;   // contenuto grezzo del campo
    std::string get_string(size_t row, int field) const;// senza spazi iniziali/finali
    double get_double(size_t row, int field) const;     // 0 se vuoto/non numerico
    long long get_int(size_t row, int field) const;
    bool get_bool(size_t row, int field) const;

    // Ritornano false se il valore non entra nel campo (in tal caso il campo e' riempito con '*').
    bool set_string(size_t row, int field, const std::string& value);
    bool set_double(size_t row, int field, double value);
    bool set_int(size_t row, int field, long long value);
    void set_bool(size_t row, int field, bool value);

    // ---- metadati
    uint8_t language_driver = 0;    // byte 29 dell'header (codepage)

private:
    std::vector<DbfField> fields_;
    std::vector<std::string> rows_;
    uint16_t record_size_ = 1;      // 1 = flag di cancellazione
};

// Legge un intero .dbf in memoria. Lancia std::runtime_error.
DbfTable read_dbf(const std::string& path);

// Scrive la tabella in un .dbf. Lancia std::runtime_error.
// Una tabella senza campi viene scritta con un campo fittizio "ID" (N 10),
// perche' molti software non accettano dbf senza campi.
void write_dbf(const std::string& path, const DbfTable& table);

} // namespace geometron::io
