#pragma once

// Tabella attributi generica, indipendente dal formato (dbf, FileGDB, ...).
//
// I testi sono sempre in UTF-8; le date sono testi ISO "AAAA-MM-GG" oppure
// "AAAA-MM-GGThh:mm:ss". Ogni valore puo' essere nullo.
// width/precision sono indicazioni per i formati a larghezza fissa (dbf):
// 0 = non specificato (il writer sceglie un default).

#include <cstdint>
#include <string>
#include <variant>
#include <vector>

namespace geometron::io {

enum class FieldType { Integer, Real, String, Date, Boolean };

const char* field_type_name(FieldType t);

struct FieldDef {
    std::string name;
    FieldType type = FieldType::String;
    int width = 0;          // caratteri (testi) o cifre totali (numeri)
    int precision = 0;      // decimali (Real)
};

class Value {
public:
    Value() = default;
    static Value null() { return Value(); }
    static Value integer(int64_t v) { Value x; x.v_ = v; return x; }
    static Value real(double v) { Value x; x.v_ = v; return x; }
    static Value text(std::string v) { Value x; x.v_ = std::move(v); return x; }
    static Value boolean(bool v) { Value x; x.v_ = v; return x; }

    bool is_null() const { return std::holds_alternative<std::monostate>(v_); }
    bool is_integer() const { return std::holds_alternative<int64_t>(v_); }
    bool is_real() const { return std::holds_alternative<double>(v_); }
    bool is_text() const { return std::holds_alternative<std::string>(v_); }
    bool is_boolean() const { return std::holds_alternative<bool>(v_); }

    // Conversioni tolleranti (testo numerico -> numero, ecc.).
    int64_t as_integer() const;
    double as_real() const;
    std::string as_text() const;
    bool as_boolean() const;

    bool operator==(const Value& o) const { return v_ == o.v_; }
    bool operator!=(const Value& o) const { return !(*this == o); }

private:
    std::variant<std::monostate, int64_t, double, std::string, bool> v_;
};

class AttributeTable {
public:
    const std::vector<FieldDef>& fields() const { return fields_; }
    // Aggiunge un campo; le righe esistenti ricevono un valore nullo. Ritorna l'indice.
    size_t add_field(const FieldDef& f);
    int field_index(const std::string& name) const;     // -1 se assente (case-insensitive)

    size_t row_count() const { return rows_.size(); }
    size_t add_row();                                   // riga di valori nulli
    void resize_rows(size_t n);

    const Value& get(size_t row, size_t field) const { return rows_[row][field]; }
    void set(size_t row, size_t field, Value v) { rows_[row][field] = std::move(v); }
    const std::vector<Value>& row(size_t r) const { return rows_[r]; }

private:
    std::vector<FieldDef> fields_;
    std::vector<std::vector<Value>> rows_;
};

// ---- conversioni di codifica dei testi (UTF-8 <-> codepage a un byte)

enum class Codepage { Utf8, Windows1252, Latin1 };

// Interpreta il contenuto di un .cpg o il byte LDID del dbf.
Codepage codepage_from_cpg(const std::string& cpg);
Codepage codepage_from_ldid(uint8_t ldid);
const char* codepage_cpg_name(Codepage cp);
uint8_t codepage_ldid(Codepage cp);

std::string to_utf8(const std::string& bytes, Codepage cp);
// Caratteri non rappresentabili -> '?'.
std::string from_utf8(const std::string& utf8, Codepage cp);
// Tronca un testo UTF-8 ad al massimo max_bytes senza spezzare un carattere.
std::string utf8_truncate(const std::string& s, size_t max_bytes);

std::wstring utf8_to_wide(const std::string& s);
std::string wide_to_utf8(const std::wstring& w);

} // namespace geometron::io
