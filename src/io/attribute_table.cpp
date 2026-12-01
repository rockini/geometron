#include "attribute_table.h"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>

namespace geometron::io {

const char* field_type_name(FieldType t) {
    switch (t) {
    case FieldType::Integer: return "intero";
    case FieldType::Real: return "reale";
    case FieldType::String: return "testo";
    case FieldType::Date: return "data";
    case FieldType::Boolean: return "booleano";
    }
    return "?";
}

// ------------------------------------------------------------------- Value

int64_t Value::as_integer() const {
    if (auto p = std::get_if<int64_t>(&v_)) return *p;
    if (auto p = std::get_if<double>(&v_)) return std::isfinite(*p) ? static_cast<int64_t>(std::llround(*p)) : 0;
    if (auto p = std::get_if<bool>(&v_)) return *p ? 1 : 0;
    if (auto p = std::get_if<std::string>(&v_)) return std::strtoll(p->c_str(), nullptr, 10);
    return 0;
}

double Value::as_real() const {
    if (auto p = std::get_if<double>(&v_)) return *p;
    if (auto p = std::get_if<int64_t>(&v_)) return static_cast<double>(*p);
    if (auto p = std::get_if<bool>(&v_)) return *p ? 1.0 : 0.0;
    if (auto p = std::get_if<std::string>(&v_)) return std::strtod(p->c_str(), nullptr);
    return 0.0;
}

std::string Value::as_text() const {
    if (auto p = std::get_if<std::string>(&v_)) return *p;
    if (auto p = std::get_if<int64_t>(&v_)) return std::to_string(*p);
    if (auto p = std::get_if<double>(&v_)) {
        char b[64];
        std::snprintf(b, sizeof b, "%.15g", *p);
        return b;
    }
    if (auto p = std::get_if<bool>(&v_)) return *p ? "T" : "F";
    return std::string();
}

bool Value::as_boolean() const {
    if (auto p = std::get_if<bool>(&v_)) return *p;
    if (auto p = std::get_if<int64_t>(&v_)) return *p != 0;
    if (auto p = std::get_if<double>(&v_)) return *p != 0.0;
    if (auto p = std::get_if<std::string>(&v_)) {
        if (p->empty()) return false;
        const char c = (*p)[0];
        return c == 'T' || c == 't' || c == 'Y' || c == 'y' || c == '1' || c == 'S' || c == 's';
    }
    return false;
}

// ---------------------------------------------------------- AttributeTable

static std::string upper(const std::string& s) {
    std::string r = s;
    for (auto& c : r) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return r;
}

size_t AttributeTable::add_field(const FieldDef& f) {
    if (f.name.empty()) throw std::invalid_argument("nome di campo vuoto");
    if (field_index(f.name) >= 0) throw std::invalid_argument("campo duplicato: " + f.name);
    fields_.push_back(f);
    for (auto& r : rows_) r.emplace_back();
    return fields_.size() - 1;
}

int AttributeTable::field_index(const std::string& name) const {
    const std::string u = upper(name);
    for (size_t i = 0; i < fields_.size(); ++i)
        if (upper(fields_[i].name) == u) return static_cast<int>(i);
    return -1;
}

size_t AttributeTable::add_row() {
    rows_.emplace_back(fields_.size());
    return rows_.size() - 1;
}

void AttributeTable::resize_rows(size_t n) { rows_.resize(n, std::vector<Value>(fields_.size())); }

// --------------------------------------------------------------- codifiche

// Windows-1252, byte 0x80..0x9F (0 = non definito)
static const char32_t kCp1252High[32] = {
    0x20AC, 0, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0, 0x017D, 0,
    0, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0, 0x017E, 0x0178
};

static void append_utf8(std::string& out, char32_t c) {
    if (c < 0x80) out += static_cast<char>(c);
    else if (c < 0x800) { out += static_cast<char>(0xC0 | (c >> 6)); out += static_cast<char>(0x80 | (c & 0x3F)); }
    else if (c < 0x10000) {
        out += static_cast<char>(0xE0 | (c >> 12)); out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (c & 0x3F));
    }
    else {
        out += static_cast<char>(0xF0 | (c >> 18)); out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((c >> 6) & 0x3F)); out += static_cast<char>(0x80 | (c & 0x3F));
    }
}

// Decodifica UTF-8; sequenze non valide -> U+FFFD. Ritorna i codepoint.
static std::u32string decode_utf8(const std::string& s) {
    std::u32string out;
    size_t i = 0;
    while (i < s.size()) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        int len = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
        if (len == 0 || i + size_t(len) > s.size()) { out += 0xFFFD; ++i; continue; }
        char32_t cp = len == 1 ? c : len == 2 ? (c & 0x1F) : len == 3 ? (c & 0x0F) : (c & 0x07);
        bool ok = true;
        for (int k = 1; k < len; ++k) {
            const unsigned char d = static_cast<unsigned char>(s[i + size_t(k)]);
            if ((d >> 6) != 2) { ok = false; break; }
            cp = (cp << 6) | (d & 0x3F);
        }
        if (!ok) { out += 0xFFFD; ++i; continue; }
        out += cp;
        i += size_t(len);
    }
    return out;
}

Codepage codepage_from_cpg(const std::string& cpg) {
    std::string u = upper(cpg);
    if (u.find("UTF") != std::string::npos && u.find('8') != std::string::npos) return Codepage::Utf8;
    if (u.find("1252") != std::string::npos) return Codepage::Windows1252;
    if (u.find("8859") != std::string::npos || u.find("LATIN") != std::string::npos) return Codepage::Latin1;
    return Codepage::Windows1252;
}

Codepage codepage_from_ldid(uint8_t ldid) {
    switch (ldid) {
    case 0x57: case 0x03: return Codepage::Windows1252;
    default: return Codepage::Windows1252;     // il caso piu' comune per dati europei
    }
}

const char* codepage_cpg_name(Codepage cp) {
    switch (cp) {
    case Codepage::Utf8: return "UTF-8";
    case Codepage::Windows1252: return "1252";
    case Codepage::Latin1: return "ISO-8859-1";
    }
    return "UTF-8";
}

uint8_t codepage_ldid(Codepage cp) {
    switch (cp) {
    case Codepage::Windows1252: return 0x57;
    default: return 0;
    }
}

std::string to_utf8(const std::string& bytes, Codepage cp) {
    if (cp == Codepage::Utf8) return bytes;
    std::string out;
    out.reserve(bytes.size());
    for (unsigned char c : bytes) {
        char32_t u = c;
        if (cp == Codepage::Windows1252 && c >= 0x80 && c <= 0x9F) u = kCp1252High[c - 0x80] ? kCp1252High[c - 0x80] : c;
        append_utf8(out, u);
    }
    return out;
}

std::string from_utf8(const std::string& utf8, Codepage cp) {
    if (cp == Codepage::Utf8) return utf8;
    std::string out;
    for (char32_t u : decode_utf8(utf8)) {
        if (u < 0x80 || (u >= 0xA0 && u <= 0xFF)) { out += static_cast<char>(u); continue; }
        char r = '?';
        if (cp == Codepage::Windows1252) {
            for (int k = 0; k < 32; ++k) if (kCp1252High[k] == u) { r = static_cast<char>(0x80 + k); break; }
        }
        else if (u >= 0x80 && u <= 0x9F) r = static_cast<char>(u);
        out += r;
    }
    return out;
}

std::string utf8_truncate(const std::string& s, size_t max_bytes) {
    if (s.size() <= max_bytes) return s;
    size_t n = max_bytes;
    while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) --n;     // non spezzare un carattere
    return s.substr(0, n);
}

std::wstring utf8_to_wide(const std::string& s) {
    std::wstring out;
    for (char32_t u : decode_utf8(s)) {
        if (sizeof(wchar_t) == 2 && u >= 0x10000) {
            u -= 0x10000;
            out += static_cast<wchar_t>(0xD800 + (u >> 10));
            out += static_cast<wchar_t>(0xDC00 + (u & 0x3FF));
        }
        else out += static_cast<wchar_t>(u);
    }
    return out;
}

std::string wide_to_utf8(const std::wstring& w) {
    std::string out;
    for (size_t i = 0; i < w.size(); ++i) {
        char32_t u = static_cast<char32_t>(w[i]);
        if (sizeof(wchar_t) == 2 && u >= 0xD800 && u <= 0xDBFF && i + 1 < w.size()) {
            const char32_t lo = static_cast<char32_t>(w[i + 1]);
            if (lo >= 0xDC00 && lo <= 0xDFFF) { u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00); ++i; }
        }
        append_utf8(out, u);
    }
    return out;
}

} // namespace geometron::io
