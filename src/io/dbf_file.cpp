#include "dbf_file.h"
#include "byte_order.h"
#include "file_util.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <stdexcept>

namespace geometron::io {

namespace {

std::string trim(const std::string& s) {
    size_t b = 0, e = s.size();
    while (b < e && (s[b] == ' ' || s[b] == '\0')) ++b;
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\0')) --e;
    return s.substr(b, e - b);
}

std::string rtrim(const std::string& s) {
    size_t e = s.size();
    while (e > 0 && (s[e - 1] == ' ' || s[e - 1] == '\0')) --e;
    return s.substr(0, e);
}

std::string upper(const std::string& s) {
    std::string r = s;
    for (auto& c : r) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return r;
}

struct DbfField {
    std::string name;
    char type = 'C';
    int length = 0;
    int decimals = 0;
    size_t offset = 0;
};

Value parse_value(const DbfField& f, const std::string& raw, Codepage cp, FieldType ft) {
    switch (ft) {
    case FieldType::String:
        return Value::text(to_utf8(rtrim(raw), cp));
    case FieldType::Integer: {
        std::string s = trim(raw);
        if (s.empty() || s[0] == '*') return Value::null();
        if (s.find_first_of(".eE") != std::string::npos) return Value::real(std::strtod(s.c_str(), nullptr));
        return Value::integer(std::strtoll(s.c_str(), nullptr, 10));
    }
    case FieldType::Real: {
        std::string s = trim(raw);
        if (s.empty() || s[0] == '*') return Value::null();
        for (auto& c : s) if (c == ',') c = '.';
        return Value::real(std::strtod(s.c_str(), nullptr));
    }
    case FieldType::Boolean: {
        std::string s = trim(raw);
        if (s.empty()) return Value::null();
        const char c = s[0];
        if (c == 'T' || c == 't' || c == 'Y' || c == 'y') return Value::boolean(true);
        if (c == 'F' || c == 'f' || c == 'N' || c == 'n') return Value::boolean(false);
        return Value::null();
    }
    case FieldType::Date: {
        std::string s = trim(raw);
        if (s.size() != 8 || s.find_first_not_of("0123456789") != std::string::npos) return s.empty() ? Value::null() : Value::text(s);
        return Value::text(s.substr(0, 4) + "-" + s.substr(4, 2) + "-" + s.substr(6, 2));
    }
    }
    (void)f;
    return Value::null();
}

// Testo numerico che entra in 'width' caratteri, riducendo i decimali se serve. Vuoto = non entra.
std::string format_number(double v, int width, int decimals) {
    char buf[512];
    for (int d = decimals; d >= 0; --d) {
        std::snprintf(buf, sizeof buf, "%.*f", d, v);
        if (static_cast<int>(std::strlen(buf)) <= width) return buf;
    }
    return std::string();
}

} // namespace

std::vector<std::string> dbf_field_names(const AttributeTable& table) {
    std::vector<std::string> names;
    for (const auto& f : table.fields()) {
        std::string n = utf8_truncate(f.name, 10);
        std::string candidate = n;
        for (int k = 1; ; ++k) {
            bool dup = false;
            for (const auto& x : names) if (upper(x) == upper(candidate)) { dup = true; break; }
            if (!dup) break;
            const std::string suffix = "_" + std::to_string(k);
            candidate = utf8_truncate(n, 10 - suffix.size()) + suffix;
        }
        names.push_back(candidate);
    }
    return names;
}

DbfReadResult read_dbf(const std::string& path, const Codepage* codepage_hint) {
    File f;
    if (!f.open(path, "rb")) throw std::runtime_error("impossibile aprire " + path);
    const int64_t file_size = f.size();
    if (file_size < 33) throw std::runtime_error("file dbf troppo corto: " + path);

    uint8_t h[32];
    f.read_exact(h, 32);
    uint32_t num_rec = read_u32_le(h + 4);
    const uint16_t header_size = read_u16_le(h + 8);
    const uint16_t record_size = read_u16_le(h + 10);
    if (header_size < 33 || header_size > file_size || record_size < 1)
        throw std::runtime_error("header dbf non valido: " + path);

    DbfReadResult res;
    res.codepage = codepage_hint ? *codepage_hint : codepage_from_ldid(h[29]);

    // Descrittori dei campi fino al terminatore 0x0D
    std::vector<uint8_t> desc(header_size - 32u);
    f.read_exact(desc.data(), desc.size());
    std::vector<DbfField> fields;
    std::vector<FieldType> types;
    size_t pos = 0, offset = 1;
    while (pos < desc.size() && desc[pos] != 0x0D) {
        if (pos + 32 > desc.size()) throw std::runtime_error("descrittori di campo troncati: " + path);
        const uint8_t* d = &desc[pos];
        char name[12] = {};
        for (int k = 0; k < 11 && d[k]; ++k) name[k] = static_cast<char>(d[k]);
        DbfField df;
        df.name = to_utf8(trim(name), res.codepage);
        if (df.name.empty()) df.name = "FIELD" + std::to_string(fields.size() + 1);
        df.type = static_cast<char>(std::toupper(d[11]));
        df.length = d[16];
        df.decimals = d[17];
        if (df.decimals >= df.length) df.decimals = 0;
        df.offset = offset;
        offset += static_cast<size_t>(df.length);

        FieldDef fd;
        fd.width = df.length;
        fd.precision = df.decimals;
        switch (df.type) {
        case 'N': fd.type = (df.decimals == 0 && df.length <= 18) ? FieldType::Integer : FieldType::Real; break;
        case 'F': fd.type = FieldType::Real; break;
        case 'L': fd.type = FieldType::Boolean; break;
        case 'D': fd.type = FieldType::Date; break;
        default: fd.type = FieldType::String; break;
        }
        // Nomi duplicati (dbf prodotti male): si rinominano per non perdere dati.
        std::string unique = df.name;
        for (int k = 1; res.table.field_index(unique) >= 0; ++k) unique = utf8_truncate(df.name, 8) + "_" + std::to_string(k);
        fd.name = unique;
        res.table.add_field(fd);
        fields.push_back(df);
        types.push_back(fd.type);
        pos += 32;
    }
    if (offset != record_size)
        throw std::runtime_error("record_size incoerente con i campi in " + path);

    // Dati
    f.seek(header_size);
    const int64_t available = (file_size - header_size) / record_size;
    if (int64_t(num_rec) > available) num_rec = static_cast<uint32_t>(available);
    std::string raw(record_size, ' ');
    res.table.resize_rows(num_rec);
    for (uint32_t i = 0; i < num_rec; ++i) {
        f.read_exact(&raw[0], record_size);
        for (size_t k = 0; k < fields.size(); ++k)
            res.table.set(i, k, parse_value(fields[k], raw.substr(fields[k].offset, static_cast<size_t>(fields[k].length)), res.codepage, types[k]));
    }
    return res;
}

void write_dbf(const std::string& path, const AttributeTable& table_in, Codepage cp) {
    const AttributeTable* tp = &table_in;
    AttributeTable placeholder;
    if (table_in.fields().empty()) {
        placeholder.add_field(FieldDef{ "ID", FieldType::Integer, 10, 0 });
        placeholder.resize_rows(table_in.row_count());
        for (size_t i = 0; i < table_in.row_count(); ++i) placeholder.set(i, 0, Value::integer(static_cast<int64_t>(i)));
        tp = &placeholder;
    }
    const AttributeTable& t = *tp;
    const std::vector<std::string> names = dbf_field_names(t);

    // Definizione dei campi dbf
    std::vector<DbfField> fields;
    size_t offset = 1;
    for (size_t k = 0; k < t.fields().size(); ++k) {
        const FieldDef& fd = t.fields()[k];
        DbfField df;
        df.name = from_utf8(names[k], cp);
        switch (fd.type) {
        case FieldType::String: {
            int w = fd.width;
            if (w <= 0) {                       // larghezza non nota: la si ricava dai dati
                size_t mx = 1;
                for (size_t r = 0; r < t.row_count(); ++r)
                    if (!t.get(r, k).is_null()) mx = std::max(mx, from_utf8(t.get(r, k).as_text(), cp).size());
                w = static_cast<int>(mx);
            }
            df.type = 'C'; df.length = std::clamp(w, 1, 254); df.decimals = 0;
            break;
        }
        case FieldType::Integer:
            df.type = 'N'; df.length = fd.width > 0 ? std::min(fd.width, 20) : 18; df.decimals = 0;
            break;
        case FieldType::Real:
            df.type = 'N';
            df.length = fd.width > 0 ? std::min(fd.width, 33) : 24;
            df.decimals = fd.width > 0 ? std::min(fd.precision, std::max(0, df.length - 2)) : 15;
            break;
        case FieldType::Date: df.type = 'D'; df.length = 8; df.decimals = 0; break;
        case FieldType::Boolean: df.type = 'L'; df.length = 1; df.decimals = 0; break;
        }
        df.offset = offset;
        offset += static_cast<size_t>(df.length);
        if (offset > 65535) throw std::runtime_error("record dbf troppo grande: " + path);
        fields.push_back(df);
    }
    const uint16_t record_size = static_cast<uint16_t>(offset);

    File f;
    if (!f.open(path, "wb")) throw std::runtime_error("impossibile creare " + path);

    const uint16_t header_size = static_cast<uint16_t>(32 + 32 * fields.size() + 1);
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
    write_u16_le(h + 10, record_size);
    h[29] = codepage_ldid(cp);
    f.write(h, 32);

    for (const auto& df : fields) {
        uint8_t d[32] = {};
        for (size_t k = 0; k < df.name.size() && k < 10; ++k) d[k] = static_cast<uint8_t>(df.name[k]);
        d[11] = static_cast<uint8_t>(df.type);
        d[16] = static_cast<uint8_t>(df.length);
        d[17] = static_cast<uint8_t>(df.decimals);
        f.write(d, 32);
    }
    const uint8_t term = 0x0D;
    f.write(&term, 1);

    std::string rec(record_size, ' ');
    for (size_t r = 0; r < t.row_count(); ++r) {
        std::fill(rec.begin(), rec.end(), ' ');
        for (size_t k = 0; k < fields.size(); ++k) {
            const DbfField& df = fields[k];
            const Value& v = t.get(r, k);
            if (v.is_null()) continue;
            const size_t len = static_cast<size_t>(df.length);
            std::string s;
            bool right = false;
            switch (df.type) {
            case 'C': {
                s = from_utf8(v.as_text(), cp);
                s = cp == Codepage::Utf8 ? utf8_truncate(s, len) : s.substr(0, std::min(len, s.size()));
                break;
            }
            case 'N':
                right = true;
                if (df.decimals == 0 && !v.is_real()) s = std::to_string(v.as_integer());
                else s = format_number(v.as_real(), df.length, df.decimals);
                if (s.empty() || s.size() > len) s = std::string(len, '*');      // non entra
                break;
            case 'D': {
                std::string d;
                for (char c : v.as_text()) if (c >= '0' && c <= '9') d += c;
                s = d.substr(0, 8);
                break;
            }
            case 'L':
                s = v.as_boolean() ? "T" : "F";
                break;
            }
            if (right) rec.replace(df.offset + (len - s.size()), s.size(), s);
            else rec.replace(df.offset, s.size(), s);
        }
        f.write(rec.data(), rec.size());
    }
    const uint8_t eof = 0x1A;
    f.write(&eof, 1);
}

} // namespace geometron::io
