#include "dbf_file.h"
#include "byte_order.h"
#include "file_util.h"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <stdexcept>

namespace geometron::io {

namespace {

std::string upper(const std::string& s) {
    std::string r = s;
    for (auto& c : r) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return r;
}

std::string trim(const std::string& s) {
    size_t b = 0, e = s.size();
    while (b < e && (s[b] == ' ' || s[b] == '\0')) ++b;
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\0')) --e;
    return s.substr(b, e - b);
}

bool is_numeric_type(char t) { return t == 'N' || t == 'F'; }

} // namespace

void DbfTable::add_field(const std::string& name, char type, int length, int decimals) {
    if (!rows_.empty()) throw std::invalid_argument("add_field: la tabella contiene gia' delle righe");
    if (name.empty() || name.size() > 10) throw std::invalid_argument("nome di campo non valido: '" + name + "'");
    if (length <= 0 || length > 255) throw std::invalid_argument("lunghezza di campo non valida per " + name);
    if (decimals < 0 || decimals > 15 || (decimals > 0 && decimals >= length))
        throw std::invalid_argument("decimali non validi per " + name);
    if (field_index(name) >= 0) throw std::invalid_argument("campo duplicato: " + name);
    if (int(record_size_) + length > 65535) throw std::invalid_argument("record dbf troppo grande");
    DbfField f;
    f.name = name;
    f.type = static_cast<char>(std::toupper(static_cast<unsigned char>(type)));
    f.length = static_cast<uint8_t>(length);
    f.decimals = static_cast<uint8_t>(decimals);
    f.offset = record_size_;
    record_size_ = static_cast<uint16_t>(record_size_ + length);
    fields_.push_back(f);
}

int DbfTable::field_index(const std::string& name) const {
    const std::string u = upper(name);
    for (size_t i = 0; i < fields_.size(); ++i)
        if (upper(fields_[i].name) == u) return static_cast<int>(i);
    return -1;
}

size_t DbfTable::add_row() {
    rows_.emplace_back(record_size_, ' ');
    return rows_.size() - 1;
}

void DbfTable::add_raw_row(const std::string& raw) {
    if (raw.size() != record_size_) throw std::invalid_argument("riga grezza di lunghezza errata");
    rows_.push_back(raw);
}

std::string DbfTable::get_raw(size_t row, int field) const {
    const DbfField& f = fields_.at(static_cast<size_t>(field));
    return rows_.at(row).substr(f.offset, f.length);
}

std::string DbfTable::get_string(size_t row, int field) const { return trim(get_raw(row, field)); }

double DbfTable::get_double(size_t row, int field) const {
    std::string s = get_string(row, field);
    if (s.empty()) return 0.0;
    for (auto& c : s) if (c == ',') c = '.';
    return std::strtod(s.c_str(), nullptr);
}

long long DbfTable::get_int(size_t row, int field) const {
    std::string s = get_string(row, field);
    if (s.empty()) return 0;
    return std::strtoll(s.c_str(), nullptr, 10);
}

bool DbfTable::get_bool(size_t row, int field) const {
    std::string s = get_string(row, field);
    if (s.empty()) return false;
    char c = s[0];
    return c == 'Y' || c == 'y' || c == 'T' || c == 't';
}

bool DbfTable::set_string(size_t row, int field, const std::string& value) {
    const DbfField& f = fields_.at(static_cast<size_t>(field));
    std::string& r = rows_.at(row);
    const size_t len = f.length;
    bool fits = value.size() <= len;
    std::string v = fits ? value : value.substr(0, len);
    if (is_numeric_type(f.type)) {
        if (!fits) { r.replace(f.offset, len, len, '*'); return false; }
        r.replace(f.offset, len, std::string(len - v.size(), ' ') + v);       // allineato a destra
    }
    else {
        r.replace(f.offset, len, v + std::string(len - v.size(), ' '));       // allineato a sinistra
    }
    return fits;
}

bool DbfTable::set_double(size_t row, int field, double value) {
    const DbfField& f = fields_.at(static_cast<size_t>(field));
    if (!std::isfinite(value)) return set_string(row, field, std::string());
    char buf[512];
    std::snprintf(buf, sizeof buf, "%.*f", int(f.decimals), value);
    return set_string(row, field, buf);
}

bool DbfTable::set_int(size_t row, int field, long long value) {
    return set_string(row, field, std::to_string(value));
}

void DbfTable::set_bool(size_t row, int field, bool value) {
    set_string(row, field, value ? "T" : "F");
}

// ------------------------------------------------------------------- I/O

DbfTable read_dbf(const std::string& path) {
    File f;
    if (!f.open(path, "rb")) throw std::runtime_error("impossibile aprire " + path);
    const int64_t file_size = f.size();
    if (file_size < 33) throw std::runtime_error("file dbf troppo corto: " + path);

    uint8_t h[32];
    f.read_exact(h, 32);
    uint32_t num_rec = read_u32_le(h + 4);
    uint16_t header_size = read_u16_le(h + 8);
    uint16_t record_size = read_u16_le(h + 10);
    if (header_size < 33 || header_size > file_size || record_size < 1)
        throw std::runtime_error("header dbf non valido: " + path);

    DbfTable t;
    t.language_driver = h[29];

    // Descrittori dei campi fino al terminatore 0x0D
    std::vector<uint8_t> desc(header_size - 32);
    f.read_exact(desc.data(), desc.size());
    size_t pos = 0;
    while (pos < desc.size() && desc[pos] != 0x0D) {
        if (pos + 32 > desc.size()) throw std::runtime_error("descrittori di campo troncati: " + path);
        const uint8_t* d = &desc[pos];
        char name[12] = {};
        for (int k = 0; k < 11 && d[k]; ++k) name[k] = static_cast<char>(d[k]);
        std::string n = trim(name);
        if (n.empty()) n = "FIELD" + std::to_string(t.fields().size() + 1);
        int length = d[16];
        int decimals = d[17];
        if (decimals >= length) decimals = 0;
        // Nomi duplicati (succede in file prodotti male): si rinominano per non perdere dati.
        std::string unique = n;
        for (int k = 1; t.field_index(unique) >= 0; ++k) unique = n.substr(0, 8) + "_" + std::to_string(k);
        t.add_field(unique, static_cast<char>(d[11]), length, decimals);
        pos += 32;
    }
    if (t.record_size() != record_size)
        throw std::runtime_error("record_size incoerente con i campi in " + path);

    // Dati
    f.seek(header_size);
    const int64_t available = (file_size - header_size) / record_size;
    if (int64_t(num_rec) > available) num_rec = static_cast<uint32_t>(available);
    std::string raw(record_size, ' ');
    for (uint32_t i = 0; i < num_rec; ++i) {
        f.read_exact(&raw[0], record_size);
        t.add_raw_row(raw);
    }
    return t;
}

void write_dbf(const std::string& path, const DbfTable& table_in) {
    const DbfTable* tp = &table_in;
    DbfTable placeholder;
    if (table_in.fields().empty()) {
        placeholder.add_field("ID", 'N', 10, 0);
        for (size_t i = 0; i < table_in.row_count(); ++i) {
            size_t r = placeholder.add_row();
            placeholder.set_int(r, 0, static_cast<long long>(i));
        }
        placeholder.language_driver = table_in.language_driver;
        tp = &placeholder;
    }
    const DbfTable& t = *tp;

    File f;
    if (!f.open(path, "wb")) throw std::runtime_error("impossibile creare " + path);

    const size_t nf = t.fields().size();
    const uint16_t header_size = static_cast<uint16_t>(32 + 32 * nf + 1);

    uint8_t h[32] = {};
    h[0] = 0x03;                                    // dBASE III senza memo
    std::time_t now = std::time(nullptr);
    std::tm lt{};
#ifdef _WIN32
    localtime_s(&lt, &now);
#else
    localtime_r(&now, &lt);
#endif
    h[1] = static_cast<uint8_t>(lt.tm_year);        // anni dal 1900
    h[2] = static_cast<uint8_t>(lt.tm_mon + 1);
    h[3] = static_cast<uint8_t>(lt.tm_mday);
    write_i32_le(h + 4, static_cast<int32_t>(t.row_count()));
    write_u16_le(h + 8, header_size);
    write_u16_le(h + 10, t.record_size());
    h[29] = t.language_driver;
    f.write(h, 32);

    for (const auto& fd : t.fields()) {
        uint8_t d[32] = {};
        for (size_t k = 0; k < fd.name.size() && k < 10; ++k) d[k] = static_cast<uint8_t>(fd.name[k]);
        d[11] = static_cast<uint8_t>(fd.type);
        d[16] = fd.length;
        d[17] = fd.decimals;
        f.write(d, 32);
    }
    const uint8_t term = 0x0D;
    f.write(&term, 1);

    for (size_t i = 0; i < t.row_count(); ++i) {
        const std::string& r = t.raw_row(i);
        f.write(r.data(), r.size());
    }
    const uint8_t eof = 0x1A;
    f.write(&eof, 1);
}

} // namespace geometron::io
