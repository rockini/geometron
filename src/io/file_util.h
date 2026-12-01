#pragma once

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace geometron::io {

// FILE* con chiusura automatica.
class File {
public:
    File() = default;
    File(const std::string& path, const char* mode) { open(path, mode); }
    ~File() { close(); }
    File(const File&) = delete;
    File& operator=(const File&) = delete;

    bool open(const std::string& path, const char* mode);
    void close();
    bool is_open() const { return fp_ != nullptr; }
    FILE* get() const { return fp_; }

    // Lanciano std::runtime_error in caso di errore.
    void write(const void* p, size_t n);
    void read_exact(void* p, size_t n);
    void seek(int64_t pos);
    int64_t tell() const;
    int64_t size();

private:
    FILE* fp_ = nullptr;
    std::string path_;
};

// Sostituisce l'estensione (es. "a/b.shp" -> "a/b.dbf"). new_ext senza punto.
// Se il percorso non ha estensione, la aggiunge. Corregge il bug dell'originale
// che usava strrchr('.') anche su punti presenti nelle directory.
std::string change_extension(const std::string& path, const std::string& new_ext);

// Restituisce l'estensione (senza punto, minuscola) o stringa vuota.
std::string extension_lower(const std::string& path);

bool file_exists(const std::string& path);
bool directory_exists(const std::string& path);   // percorso UTF-8

// Cerca un file "fratello" con estensione ext, provando minuscolo e maiuscolo.
std::string find_sibling(const std::string& path, const std::string& ext);

bool read_text_file(const std::string& path, std::string& out);
void write_text_file(const std::string& path, const std::string& text);

} // namespace geometron::io
