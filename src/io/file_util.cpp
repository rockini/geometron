#include "file_util.h"
#include "byte_order.h"

#include "attribute_table.h"

#include <cctype>
#include <cstring>
#include <filesystem>
#include <system_error>
#include <stdexcept>

namespace geometron::io {

void ByteReader::need(size_t n) const {
    if (pos_ + n > size_)
        throw std::runtime_error("record troncato o corrotto (lettura oltre la fine)");
}

bool File::open(const std::string& path, const char* mode) {
    close();
    path_ = path;
#ifdef _WIN32
    // Percorsi UTF-8 -> API wide: funzionano anche nomi con caratteri non ANSI.
    const std::wstring wpath = utf8_to_wide(path);
    const std::wstring wmode(mode, mode + std::strlen(mode));
    if (_wfopen_s(&fp_, wpath.c_str(), wmode.c_str()) != 0) fp_ = nullptr;
#else
    fp_ = std::fopen(path.c_str(), mode);
#endif
    if (fp_) std::setvbuf(fp_, nullptr, _IOFBF, 1 << 20);     // buffer da 1 MB: meno chiamate di sistema
    return fp_ != nullptr;
}

void File::close() {
    if (fp_) { std::fclose(fp_); fp_ = nullptr; }
}

void File::write(const void* p, size_t n) {
    if (!fp_) throw std::runtime_error("file non aperto: " + path_);
    if (n && std::fwrite(p, 1, n, fp_) != n)
        throw std::runtime_error("errore di scrittura su " + path_);
}

void File::read_exact(void* p, size_t n) {
    if (!fp_) throw std::runtime_error("file non aperto: " + path_);
    if (n && std::fread(p, 1, n, fp_) != n)
        throw std::runtime_error("file troppo corto o errore di lettura: " + path_);
}

void File::seek(int64_t pos) {
#ifdef _WIN32
    if (_fseeki64(fp_, pos, SEEK_SET) != 0)
#else
    if (fseeko(fp_, static_cast<off_t>(pos), SEEK_SET) != 0)
#endif
        throw std::runtime_error("errore di posizionamento in " + path_);
}

int64_t File::tell() const {
#ifdef _WIN32
    return _ftelli64(fp_);
#else
    return static_cast<int64_t>(ftello(fp_));
#endif
}

int64_t File::size() {
    int64_t cur = tell();
#ifdef _WIN32
    _fseeki64(fp_, 0, SEEK_END);
#else
    fseeko(fp_, 0, SEEK_END);
#endif
    int64_t s = tell();
    seek(cur);
    return s;
}

static size_t ext_dot_pos(const std::string& path) {
    size_t slash = path.find_last_of("/\\");
    size_t dot = path.find_last_of('.');
    if (dot == std::string::npos) return std::string::npos;
    if (slash != std::string::npos && dot < slash) return std::string::npos;
    return dot;
}

std::string change_extension(const std::string& path, const std::string& new_ext) {
    size_t dot = ext_dot_pos(path);
    std::string base = dot == std::string::npos ? path : path.substr(0, dot);
    return base + "." + new_ext;
}

std::string extension_lower(const std::string& path) {
    size_t dot = ext_dot_pos(path);
    if (dot == std::string::npos) return std::string();
    std::string e = path.substr(dot + 1);
    for (auto& c : e) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return e;
}

bool file_exists(const std::string& path) {
    File f;
    return f.open(path, "rb");
}

static std::filesystem::path fs_path(const std::string& utf8) {
#ifdef _WIN32
    return std::filesystem::path(utf8_to_wide(utf8));
#else
    return std::filesystem::path(utf8);
#endif
}

bool directory_exists(const std::string& path) {
    std::error_code ec;
    return std::filesystem::is_directory(fs_path(path), ec);
}

std::string find_sibling(const std::string& path, const std::string& ext) {
    std::string lower = ext, upper = ext;
    for (auto& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    for (auto& c : upper) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    std::string p = change_extension(path, lower);
    if (file_exists(p)) return p;
    p = change_extension(path, upper);
    if (file_exists(p)) return p;
    return std::string();
}

bool read_text_file(const std::string& path, std::string& out) {
    File f;
    if (!f.open(path, "rb")) return false;
    int64_t n = f.size();
    out.assign(static_cast<size_t>(n), '\0');
    if (n > 0) f.read_exact(&out[0], static_cast<size_t>(n));
    return true;
}

void write_text_file(const std::string& path, const std::string& text) {
    File f;
    if (!f.open(path, "wb")) throw std::runtime_error("impossibile creare " + path);
    f.write(text.data(), text.size());
}

} // namespace geometron::io
