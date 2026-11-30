// geometron_gui: interfaccia Win32 minimale (una sola finestra, nessuna dipendenza).
//
// La finestra e' generata dalla descrizione dei comandi (Command::params()):
//   - un menu a tendina sceglie l'operazione;
//   - per ogni parametro viene creato il controllo adatto:
//       layer in ingresso/uscita -> casella di testo + pulsante "..." (shapefile o tabella FileGDB)
//       numero / testo           -> casella di testo
//       scelta                   -> menu a tendina
//       si'/no                   -> casella di spunta
//   - opzioni globali (thread, dettagli, sovrascrittura), pulsanti Esegui/Interrompi,
//     barra di avanzamento e registro dei messaggi.
// Un nuovo comando registrato in register_builtin_commands() compare quindi da solo.
//
// L'elaborazione gira in un thread separato; i messaggi arrivano alla finestra con
// PostMessage. L'interruzione e' cooperativa (RunContext::cancelled()).

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shobjidl.h>

#include "../commands/common.h"
#include "../core/command.h"
#include "../core/geos_context.h"
#include "../core/version.h"
#include "../io/attribute_table.h"
#include "../io/datasource.h"

#include <algorithm>
#include <atomic>
#include <cwctype>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#ifdef _MSC_VER
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "uuid.lib")
// Controlli comuni versione 6 (aspetto moderno, necessari per i tooltip)
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")
#endif

using namespace geometron;

namespace {

// ------------------------------------------------------------------ costanti

enum : UINT {
    WM_APP_LOG = WM_APP + 1,        // lParam = std::wstring* (testo), wParam = 0 info, 1 avviso, 2 dettaglio
    WM_APP_PROGRESS,                // lParam = ProgressMsg*
    WM_APP_DONE                     // wParam = codice di uscita, lParam = std::wstring* (errore) o nullptr
};

enum : int {
    IDC_COMMAND = 100,
    IDC_DESCRIPTION,
    IDC_THREADS,
    IDC_VERBOSE,
    IDC_OVERWRITE,
    IDC_RUN,
    IDC_STOP,
    IDC_PROGRESS,
    IDC_STATUS,
    IDC_LOG,
    IDC_CLEAR,
    IDC_PARAM_BASE = 1000           // controlli dei parametri: IDC_PARAM_BASE + 10*i + k
};

enum : int { MENU_SHAPEFILE = 1, MENU_GDB = 2 };

std::wstring W(const std::string& s) { return io::utf8_to_wide(s); }
std::string U(const std::wstring& s) { return io::wide_to_utf8(s); }

struct ProgressMsg {
    std::wstring phase;
    size_t done, total;
    bool final_update;
};

// ------------------------------------------------------------- RunContext GUI

class GuiRunContext : public RunContext {
public:
    GuiRunContext(const GlobalOptions& g, HWND hwnd) : RunContext(g), hwnd_(hwnd) {}
    void info(const std::string& m) override { post(m, 0); }
    void warning(const std::string& m) override { post("avviso: " + m, 1); }
    void detail(const std::string& m) override { if (options.verbose) post(m, 2); }
    void progress(const std::string& phase, size_t done, size_t total, bool final_update) override {
        auto* p = new ProgressMsg{ W(phase), done, total, final_update };
        if (!PostMessageW(hwnd_, WM_APP_PROGRESS, 0, reinterpret_cast<LPARAM>(p))) delete p;
    }

private:
    void post(const std::string& m, WPARAM kind) {
        auto* s = new std::wstring(W(m));
        if (!PostMessageW(hwnd_, WM_APP_LOG, kind, reinterpret_cast<LPARAM>(s))) delete s;
    }
    HWND hwnd_;
};

// ------------------------------------------------------------ controlli param

struct ParamRow {
    ParamSpec spec;
    HWND label = nullptr;
    HWND input = nullptr;       // edit, combo o checkbox
    HWND browse = nullptr;      // pulsante "..." per i layer
};

struct App {
    HINSTANCE hinst = nullptr;
    HWND hwnd = nullptr;
    HFONT font = nullptr;
    HWND tooltip = nullptr;
    int dpi = 96;

    CommandRegistry registry;
    Command* current = nullptr;
    std::vector<ParamRow> rows;
    // Valori inseriti, per comando: si conservano cambiando operazione.
    std::map<std::string, std::map<std::string, std::wstring>> saved;

    HWND cmd_label = nullptr, cmd_combo = nullptr, description = nullptr, group = nullptr;
    HWND threads_label = nullptr, threads = nullptr, verbose = nullptr, overwrite = nullptr;
    HWND run = nullptr, stop = nullptr, clear = nullptr, progress = nullptr, status = nullptr, log = nullptr;

    std::thread worker;
    std::atomic<bool> cancel{ false };
    bool running = false;
    ULONGLONG run_start = 0;

    int S(int v) const { return MulDiv(v, dpi, 96); }
};

App g_app;

HWND make(const wchar_t* cls, const wchar_t* text, DWORD style, int id, DWORD ex = 0) {
    HWND h = CreateWindowExW(ex, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, g_app.hwnd,
                             reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), g_app.hinst, nullptr);
    SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(g_app.font), TRUE);
    return h;
}

void add_tooltip(HWND ctrl, const std::string& text) {
    if (!g_app.tooltip || text.empty()) return;
    static std::vector<std::unique_ptr<std::wstring>> keep;     // i testi devono restare validi
    keep.push_back(std::make_unique<std::wstring>(W(text)));
    TOOLINFOW ti = {};
    ti.cbSize = sizeof ti;
    ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    ti.hwnd = g_app.hwnd;
    ti.uId = reinterpret_cast<UINT_PTR>(ctrl);
    ti.lpszText = const_cast<wchar_t*>(keep.back()->c_str());
    SendMessageW(g_app.tooltip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
}

void remove_tooltip(HWND ctrl) {
    if (!g_app.tooltip || !ctrl) return;
    TOOLINFOW ti = {};
    ti.cbSize = sizeof ti;
    ti.hwnd = g_app.hwnd;
    ti.uId = reinterpret_cast<UINT_PTR>(ctrl);
    SendMessageW(g_app.tooltip, TTM_DELTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
}

std::wstring get_text(HWND h) {
    const int n = GetWindowTextLengthW(h);
    std::wstring s(static_cast<size_t>(n) + 1, L'\0');
    GetWindowTextW(h, &s[0], n + 1);
    s.resize(static_cast<size_t>(n));
    return s;
}

std::wstring trim(const std::wstring& s) {
    size_t a = 0, b = s.size();
    while (a < b && iswspace(s[a])) ++a;
    while (b > a && iswspace(s[b - 1])) --b;
    return s.substr(a, b - a);
}

// ------------------------------------------------------------------- layout

void layout() {
    RECT rc;
    GetClientRect(g_app.hwnd, &rc);
    const int W_ = rc.right, H_ = rc.bottom;
    const int m = g_app.S(10), rh = g_app.S(23), gap = g_app.S(6);
    const int label_w = g_app.S(170), btn_w = g_app.S(30), run_w = g_app.S(100);
    int y = m;

    MoveWindow(g_app.cmd_label, m, y + g_app.S(4), label_w, rh, TRUE);
    MoveWindow(g_app.cmd_combo, m + label_w, y, W_ - 2 * m - label_w, g_app.S(300), TRUE);
    y += rh + gap;
    MoveWindow(g_app.description, m + label_w, y, W_ - 2 * m - label_w, g_app.S(48), TRUE);
    y += g_app.S(48) + gap;

    // Gruppo parametri
    const int group_top = y;
    y += g_app.S(22);
    const int inner_l = m + g_app.S(10), inner_r = W_ - m - g_app.S(10);
    for (auto& r : g_app.rows) {
        if (r.spec.kind == ParamKind::Flag) {
            MoveWindow(r.input, inner_l + label_w - g_app.S(10), y, inner_r - inner_l - label_w + g_app.S(10), rh, TRUE);
        }
        else {
            MoveWindow(r.label, inner_l, y + g_app.S(4), label_w - g_app.S(10), rh, TRUE);
            const int x0 = inner_l + label_w - g_app.S(10);
            int x1 = inner_r;
            if (r.browse) {
                MoveWindow(r.browse, inner_r - btn_w, y, btn_w, rh, TRUE);
                x1 = inner_r - btn_w - g_app.S(4);
            }
            const bool narrow = r.spec.kind == ParamKind::Real || r.spec.kind == ParamKind::Integer;
            const int w = narrow ? std::min(g_app.S(140), x1 - x0) : x1 - x0;
            MoveWindow(r.input, x0, y, w, r.spec.kind == ParamKind::Choice ? g_app.S(200) : rh, TRUE);
        }
        y += rh + gap;
    }
    y += g_app.S(4);
    MoveWindow(g_app.group, m, group_top, W_ - 2 * m, y - group_top, TRUE);
    y += gap;

    // Opzioni globali
    MoveWindow(g_app.threads_label, m, y + g_app.S(4), g_app.S(110), rh, TRUE);
    MoveWindow(g_app.threads, m + g_app.S(110), y, g_app.S(50), rh, TRUE);
    MoveWindow(g_app.verbose, m + g_app.S(180), y, g_app.S(200), rh, TRUE);
    MoveWindow(g_app.overwrite, m + g_app.S(390), y, g_app.S(220), rh, TRUE);
    y += rh + gap;

    // Pulsanti e avanzamento
    MoveWindow(g_app.run, m, y, run_w, g_app.S(28), TRUE);
    MoveWindow(g_app.stop, m + run_w + gap, y, run_w, g_app.S(28), TRUE);
    MoveWindow(g_app.clear, W_ - m - run_w, y, run_w, g_app.S(28), TRUE);
    y += g_app.S(28) + gap;
    MoveWindow(g_app.progress, m, y, W_ - 2 * m, g_app.S(18), TRUE);
    y += g_app.S(18) + g_app.S(3);
    MoveWindow(g_app.status, m, y, W_ - 2 * m, rh, TRUE);
    y += rh;

    MoveWindow(g_app.log, m, y, W_ - 2 * m, std::max(g_app.S(60), H_ - y - m), TRUE);
    InvalidateRect(g_app.hwnd, nullptr, TRUE);
}

// -------------------------------------------------------- creazione parametri

void save_current_values() {
    if (!g_app.current) return;
    auto& vals = g_app.saved[g_app.current->name()];
    for (auto& r : g_app.rows) {
        if (r.spec.kind == ParamKind::Flag)
            vals[r.spec.name] = SendMessageW(r.input, BM_GETCHECK, 0, 0) == BST_CHECKED ? L"1" : L"";
        else
            vals[r.spec.name] = get_text(r.input);
    }
}

void destroy_param_controls() {
    for (auto& r : g_app.rows) {
        for (HWND h : { r.label, r.input, r.browse }) {
            if (!h) continue;
            remove_tooltip(h);
            DestroyWindow(h);
        }
    }
    g_app.rows.clear();
}

void select_command(int index) {
    save_current_values();
    destroy_param_controls();
    if (index < 0 || index >= static_cast<int>(g_app.registry.commands().size())) return;
    Command* cmd = g_app.registry.commands()[static_cast<size_t>(index)].get();
    g_app.current = cmd;
    SetWindowTextW(g_app.description, W(cmd->description()).c_str());

    const auto& vals = g_app.saved[cmd->name()];
    const auto specs = cmd->params();
    for (size_t i = 0; i < specs.size(); ++i) {
        ParamRow r;
        r.spec = specs[i];
        const int id = IDC_PARAM_BASE + static_cast<int>(10 * i);
        std::wstring label = W(r.spec.label.empty() ? r.spec.name : r.spec.label);
        if (r.spec.required) label += L" *";
        auto it = vals.find(r.spec.name);
        const bool has_saved = it != vals.end();
        const std::wstring initial = has_saved ? it->second : W(r.spec.default_value);

        switch (r.spec.kind) {
        case ParamKind::Flag:
            r.input = make(L"BUTTON", label.c_str(), BS_AUTOCHECKBOX | WS_TABSTOP, id);
            SendMessageW(r.input, BM_SETCHECK, (initial == L"1" || initial == L"true") ? BST_CHECKED : BST_UNCHECKED, 0);
            break;
        case ParamKind::Choice: {
            r.label = make(L"STATIC", (label + L":").c_str(), 0, id + 1);
            r.input = make(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, id);
            int sel = 0;
            for (size_t k = 0; k < r.spec.choices.size(); ++k) {
                SendMessageW(r.input, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(W(r.spec.choices[k]).c_str()));
                if (W(r.spec.choices[k]) == initial) sel = static_cast<int>(k);
            }
            SendMessageW(r.input, CB_SETCURSEL, static_cast<WPARAM>(sel), 0);
            break;
        }
        default:
            r.label = make(L"STATIC", (label + L":").c_str(), 0, id + 1);
            r.input = make(L"EDIT", initial.c_str(), ES_AUTOHSCROLL | WS_TABSTOP, id, WS_EX_CLIENTEDGE);
            if (r.spec.kind == ParamKind::InputLayer || r.spec.kind == ParamKind::OutputLayer)
                r.browse = make(L"BUTTON", L"...", BS_PUSHBUTTON | WS_TABSTOP, id + 2);
            break;
        }
        add_tooltip(r.input, r.spec.help);
        if (r.label) add_tooltip(r.label, r.spec.help);
        if (r.browse) add_tooltip(r.browse, "Scegli uno shapefile o una tabella di una file geodatabase");
        g_app.rows.push_back(r);
    }
    // Ordine di tabulazione: subito dopo il menu delle operazioni
    HWND after = g_app.cmd_combo;
    for (auto& r : g_app.rows)
        for (HWND h : { r.input, r.browse })
            if (h) { SetWindowPos(h, after, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE); after = h; }
    layout();
}

// ------------------------------------------------------------ scelta dei file

std::wstring browse_shapefile(const ParamRow& r) {
    wchar_t buf[MAX_PATH * 4] = L"";
    const std::wstring cur = get_text(r.input);
    if (cur.size() < MAX_PATH * 4 && cur.find(L".gdb") == std::wstring::npos) wcscpy_s(buf, cur.c_str());
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = g_app.hwnd;
    ofn.lpstrFilter = L"Shapefile (*.shp)\0*.shp\0Tutti i file (*.*)\0*.*\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = MAX_PATH * 4;
    ofn.lpstrDefExt = L"shp";
    const bool output = r.spec.kind == ParamKind::OutputLayer;
    // La sovrascrittura e' gestita all'esecuzione (opzione "Sovrascrivi"): niente richiesta qui.
    ofn.Flags = OFN_EXPLORER | OFN_HIDEREADONLY | OFN_PATHMUSTEXIST | (output ? 0 : OFN_FILEMUSTEXIST);
    const BOOL ok = output ? GetSaveFileNameW(&ofn) : GetOpenFileNameW(&ofn);
    return ok ? std::wstring(buf) : std::wstring();
}

// Sceglie una cartella .gdb (dialogo cartelle di Windows Vista+).
std::wstring browse_gdb_folder(bool must_exist) {
    std::wstring result;
    IFileDialog* dlg = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) return result;
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | (must_exist ? FOS_PATHMUSTEXIST : 0));
    dlg->SetTitle(must_exist ? L"Scegli la file geodatabase (.gdb)"
                             : L"Scegli la file geodatabase (.gdb) di destinazione (se non esiste, scegli la cartella che la conterra')");
    if (SUCCEEDED(dlg->Show(g_app.hwnd))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dlg->GetResult(&item))) {
            PWSTR path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                result = path;
                CoTaskMemFree(path);
            }
            item->Release();
        }
    }
    dlg->Release();
    return result;
}

bool ends_with_gdb(const std::wstring& p) {
    return p.size() > 4 && _wcsicmp(p.c_str() + p.size() - 4, L".gdb") == 0;
}

void browse_layer(ParamRow& r) {
    if (!io::filegdb_supported()) {             // solo shapefile
        const std::wstring f = browse_shapefile(r);
        if (!f.empty()) SetWindowTextW(r.input, f.c_str());
        return;
    }
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, MENU_SHAPEFILE, L"Shapefile (.shp)...");
    AppendMenuW(menu, MF_STRING, MENU_GDB, L"Tabella di una file geodatabase (.gdb)...");
    RECT br;
    GetWindowRect(r.browse, &br);
    const int choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTALIGN | TPM_TOPALIGN, br.right, br.bottom, 0, g_app.hwnd, nullptr);
    DestroyMenu(menu);

    if (choice == MENU_SHAPEFILE) {
        const std::wstring f = browse_shapefile(r);
        if (!f.empty()) SetWindowTextW(r.input, f.c_str());
    }
    else if (choice == MENU_GDB) {
        const bool output = r.spec.kind == ParamKind::OutputLayer;
        std::wstring gdb = browse_gdb_folder(!output);
        if (gdb.empty()) return;
        if (!ends_with_gdb(gdb)) {
            if (!output) {
                MessageBoxW(g_app.hwnd, L"La cartella scelta non e' una file geodatabase (.gdb).", L"geometron", MB_ICONWARNING);
                return;
            }
            gdb += L"\\nuova.gdb";      // verra' creata
        }
        if (output) {
            // Nome della tabella: l'utente lo completa nella casella (testo selezionato).
            const std::wstring table = L"risultato";
            const std::wstring full = gdb + L"\\" + table;
            SetWindowTextW(r.input, full.c_str());
            SetFocus(r.input);
            SendMessageW(r.input, EM_SETSEL, static_cast<WPARAM>(full.size() - table.size()), static_cast<LPARAM>(full.size()));
            return;
        }
        // Ingresso: elenco delle feature class della geodatabase
        std::vector<std::string> names;
        try {
            names = io::list_filegdb_layers(U(gdb));
        }
        catch (const std::exception& e) {
            MessageBoxW(g_app.hwnd, W(e.what()).c_str(), L"geometron", MB_ICONERROR);
            return;
        }
        if (names.empty()) {
            MessageBoxW(g_app.hwnd, L"La geodatabase non contiene feature class.", L"geometron", MB_ICONWARNING);
            return;
        }
        HMENU tables = CreatePopupMenu();
        for (size_t i = 0; i < names.size() && i < 500; ++i)
            AppendMenuW(tables, MF_STRING, i + 1, W(names[i]).c_str());
        const int t = TrackPopupMenu(tables, TPM_RETURNCMD | TPM_RIGHTALIGN | TPM_TOPALIGN, br.right, br.bottom, 0, g_app.hwnd, nullptr);
        DestroyMenu(tables);
        if (t > 0) {
            std::wstring name = W(names[static_cast<size_t>(t - 1)]);       // "\\fd\\tabella"
            SetWindowTextW(r.input, (gdb + name).c_str());
        }
    }
}

// ------------------------------------------------------------------ registro

void append_log(const std::wstring& text) {
    std::wstring t = text;
    // L'edit multilinea vuole \r\n
    std::wstring out;
    out.reserve(t.size() + 8);
    for (wchar_t c : t) {
        if (c == L'\n') out += L"\r\n";
        else out += c;
    }
    out += L"\r\n";
    const int len = GetWindowTextLengthW(g_app.log);
    SendMessageW(g_app.log, EM_SETSEL, len, len);
    SendMessageW(g_app.log, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(out.c_str()));
}

// -------------------------------------------------------------- esecuzione

void set_running(bool running) {
    g_app.running = running;
    EnableWindow(g_app.run, !running);
    EnableWindow(g_app.stop, running);
    EnableWindow(g_app.cmd_combo, !running);
    EnableWindow(g_app.threads, !running);
    EnableWindow(g_app.verbose, !running);
    EnableWindow(g_app.overwrite, !running);
    for (auto& r : g_app.rows)
        for (HWND h : { r.input, r.browse })
            if (h) EnableWindow(h, !running);
}

void start_run() {
    if (g_app.running || !g_app.current) return;
    Command* cmd = g_app.current;

    // Valori dai controlli (le caselle vuote non vengono passate: valgono i default)
    ParamValues values;
    for (auto& r : g_app.rows) {
        if (r.spec.kind == ParamKind::Flag) {
            if (SendMessageW(r.input, BM_GETCHECK, 0, 0) == BST_CHECKED) values.set(r.spec.name, "1");
        }
        else {
            const std::wstring v = trim(get_text(r.input));
            if (!v.empty()) values.set(r.spec.name, U(v));
        }
    }
    try {
        cmd->validate(values);
    }
    catch (const std::exception& e) {
        MessageBoxW(g_app.hwnd, W(e.what()).c_str(), L"Parametri non validi", MB_ICONWARNING);
        return;
    }

    GlobalOptions opts;
    {
        const std::wstring t = trim(get_text(g_app.threads));
        opts.threads = t.empty() ? 0 : _wtoi(t.c_str());
        if (opts.threads < 0) opts.threads = 0;
    }
    opts.verbose = SendMessageW(g_app.verbose, BM_GETCHECK, 0, 0) == BST_CHECKED;
    opts.overwrite = SendMessageW(g_app.overwrite, BM_GETCHECK, 0, 0) == BST_CHECKED;

    // Output gia' esistente: chiede conferma invece di fallire a fine elaborazione
    if (!opts.overwrite) {
        for (auto& r : g_app.rows) {
            if (r.spec.kind != ParamKind::OutputLayer || !values.has(r.spec.name)) continue;
            bool exists = false;
            try { exists = io::layer_exists(values.get(r.spec.name)); }
            catch (const std::exception& e) {
                MessageBoxW(g_app.hwnd, W(e.what()).c_str(), L"Parametri non validi", MB_ICONWARNING);
                return;
            }
            if (exists) {
                const std::wstring q = L"Il layer di uscita esiste gia':\n" + W(values.get(r.spec.name)) + L"\n\nSovrascriverlo?";
                if (MessageBoxW(g_app.hwnd, q.c_str(), L"geometron", MB_YESNO | MB_ICONQUESTION) != IDYES) return;
                opts.overwrite = true;
            }
        }
    }

    if (g_app.worker.joinable()) g_app.worker.join();
    g_app.cancel = false;
    set_running(true);
    SendMessageW(g_app.progress, PBM_SETPOS, 0, 0);
    SetWindowTextW(g_app.status, L"");
    append_log(L"---- " + W(cmd->title()) + L" ----");
    for (const auto& kv : values.all()) append_log(L"  " + W(kv.first) + L" = " + W(kv.second));
    g_app.run_start = GetTickCount64();

    HWND hwnd = g_app.hwnd;
    std::atomic<bool>* cancel = &g_app.cancel;
    g_app.worker = std::thread([cmd, values, opts, hwnd, cancel]() {
        int code = 1;
        std::wstring* err = nullptr;
        try {
            GuiRunContext rc(opts, hwnd);
            rc.set_cancel_flag(cancel);
            code = cmd->execute(values, rc);
        }
        catch (const std::exception& e) {
            err = new std::wstring(W(e.what()));
        }
        catch (...) {
            err = new std::wstring(L"errore sconosciuto");
        }
        if (!PostMessageW(hwnd, WM_APP_DONE, static_cast<WPARAM>(code), reinterpret_cast<LPARAM>(err))) delete err;
    });
}

void on_done(int code, std::wstring* err) {
    if (g_app.worker.joinable()) g_app.worker.join();
    set_running(false);
    const double secs = double(GetTickCount64() - g_app.run_start) / 1000.0;
    wchar_t t[64];
    swprintf_s(t, L" (%.1f s)", secs);
    if (err) {
        append_log(L"ERRORE: " + *err);
        SetWindowTextW(g_app.status, (L"Terminato con errore" + std::wstring(t)).c_str());
        MessageBoxW(g_app.hwnd, err->c_str(), L"geometron - errore", MB_ICONERROR);
        delete err;
    }
    else {
        SendMessageW(g_app.progress, PBM_SETPOS, 1000, 0);
        const std::wstring s = (code == 0 ? L"Completato" : L"Completato con avvisi") + std::wstring(t);
        append_log(s);
        SetWindowTextW(g_app.status, s.c_str());
    }
}

void on_progress(ProgressMsg* p) {
    if (p->total > 0) {
        const int pos = static_cast<int>(1000.0 * double(p->done) / double(p->total));
        SendMessageW(g_app.progress, PBM_SETPOS, static_cast<WPARAM>(std::min(pos, 1000)), 0);
    }
    wchar_t buf[256];
    if (p->total > 0)
        swprintf_s(buf, L"%ls: %zu / %zu", p->phase.c_str(), p->done, p->total);
    else
        swprintf_s(buf, L"%ls: %zu", p->phase.c_str(), p->done);
    SetWindowTextW(g_app.status, buf);
    delete p;
}

// ------------------------------------------------------------------ finestra

void create_controls() {
    g_app.tooltip = CreateWindowExW(0, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP, CW_USEDEFAULT, CW_USEDEFAULT,
                                    CW_USEDEFAULT, CW_USEDEFAULT, g_app.hwnd, nullptr, g_app.hinst, nullptr);
    if (g_app.tooltip) SendMessageW(g_app.tooltip, TTM_SETMAXTIPWIDTH, 0, g_app.S(400));

    g_app.cmd_label = make(L"STATIC", L"Operazione:", 0, 0);
    g_app.cmd_combo = make(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, IDC_COMMAND);
    for (const auto& c : g_app.registry.commands())
        SendMessageW(g_app.cmd_combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(W(c->title()).c_str()));
    g_app.description = make(L"STATIC", L"", SS_LEFT, IDC_DESCRIPTION);
    g_app.group = make(L"BUTTON", L"Parametri  (* = obbligatorio)", BS_GROUPBOX, 0);

    g_app.threads_label = make(L"STATIC", L"Thread (0 = tutti):", 0, 0);
    g_app.threads = make(L"EDIT", L"0", ES_NUMBER | WS_TABSTOP, IDC_THREADS, WS_EX_CLIENTEDGE);
    g_app.verbose = make(L"BUTTON", L"Messaggi dettagliati", BS_AUTOCHECKBOX | WS_TABSTOP, IDC_VERBOSE);
    g_app.overwrite = make(L"BUTTON", L"Sovrascrivi l'uscita senza chiedere", BS_AUTOCHECKBOX | WS_TABSTOP, IDC_OVERWRITE);

    g_app.run = make(L"BUTTON", L"Esegui", BS_DEFPUSHBUTTON | WS_TABSTOP, IDC_RUN);
    g_app.stop = make(L"BUTTON", L"Interrompi", BS_PUSHBUTTON | WS_TABSTOP, IDC_STOP);
    g_app.clear = make(L"BUTTON", L"Pulisci registro", BS_PUSHBUTTON | WS_TABSTOP, IDC_CLEAR);
    EnableWindow(g_app.stop, FALSE);
    g_app.progress = make(PROGRESS_CLASSW, L"", 0, IDC_PROGRESS);
    SendMessageW(g_app.progress, PBM_SETRANGE32, 0, 1000);
    g_app.status = make(L"STATIC", L"", SS_LEFT | SS_ENDELLIPSIS, IDC_STATUS);
    g_app.log = make(L"EDIT", L"", ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL | WS_HSCROLL | ES_AUTOHSCROLL,
                     IDC_LOG, WS_EX_CLIENTEDGE);
    SendMessageW(g_app.log, EM_SETLIMITTEXT, 0, 0);     // nessun limite pratico

    add_tooltip(g_app.threads, "Numero di thread per le elaborazioni parallele (OpenMP)");
    add_tooltip(g_app.verbose, "Mostra nel registro dettagli e diagnostica");
    add_tooltip(g_app.overwrite, "Se il layer di uscita esiste gia' viene sostituito senza conferma");

    std::wstring hello = L"geometron " + W(GEOMETRON_VERSION) + L" - GEOS " + W(GeosContext::geos_version()) +
                         (io::filegdb_supported() ? L" - FileGDB disponibile" : L" - FileGDB non disponibile (solo shapefile)");
    append_log(hello);

    SendMessageW(g_app.cmd_combo, CB_SETCURSEL, 0, 0);
    select_command(0);
}

LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE:
        g_app.hwnd = hwnd;
        create_controls();
        return 0;
    case WM_SIZE:
        if (g_app.log) layout();
        return 0;
    case WM_GETMINMAXINFO: {
        auto* mm = reinterpret_cast<MINMAXINFO*>(lp);
        mm->ptMinTrackSize.x = g_app.S(640);
        mm->ptMinTrackSize.y = g_app.S(480);
        return 0;
    }
    case WM_CTLCOLORSTATIC:
        // Sfondo delle etichette uguale a quello della finestra
        if (reinterpret_cast<HWND>(lp) == g_app.log) break;
        SetBkMode(reinterpret_cast<HDC>(wp), TRANSPARENT);
        return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
    case WM_COMMAND: {
        const int id = LOWORD(wp), code = HIWORD(wp);
        if (id == IDC_COMMAND && code == CBN_SELCHANGE) {
            select_command(static_cast<int>(SendMessageW(g_app.cmd_combo, CB_GETCURSEL, 0, 0)));
            return 0;
        }
        if (id == IDC_RUN || id == IDOK) { start_run(); return 0; }
        if (id == IDC_STOP) {
            if (g_app.running) {
                g_app.cancel = true;
                SetWindowTextW(g_app.status, L"Interruzione in corso...");
            }
            return 0;
        }
        if (id == IDC_CLEAR) { SetWindowTextW(g_app.log, L""); return 0; }
        if (id >= IDC_PARAM_BASE && (id - IDC_PARAM_BASE) % 10 == 2 && code == BN_CLICKED) {
            const size_t i = static_cast<size_t>((id - IDC_PARAM_BASE) / 10);
            if (i < g_app.rows.size()) browse_layer(g_app.rows[i]);
            return 0;
        }
        break;
    }
    case WM_APP_LOG: {
        auto* s = reinterpret_cast<std::wstring*>(lp);
        append_log(*s);
        delete s;
        return 0;
    }
    case WM_APP_PROGRESS:
        on_progress(reinterpret_cast<ProgressMsg*>(lp));
        return 0;
    case WM_APP_DONE:
        on_done(static_cast<int>(wp), reinterpret_cast<std::wstring*>(lp));
        return 0;
    case WM_CLOSE:
        if (g_app.running) {
            if (MessageBoxW(hwnd, L"Un'elaborazione e' in corso. Interromperla e chiudere?", L"geometron",
                            MB_YESNO | MB_ICONQUESTION) != IDYES)
                return 0;
            g_app.cancel = true;
            if (g_app.worker.joinable()) g_app.worker.join();     // l'interruzione e' cooperativa
        }
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hinst, HINSTANCE, PWSTR, int show) {
    g_app.hinst = hinst;
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    INITCOMMONCONTROLSEX icc = { sizeof icc, ICC_STANDARD_CLASSES | ICC_PROGRESS_CLASS | ICC_BAR_CLASSES };
    InitCommonControlsEx(&icc);

    try {
        register_builtin_commands(g_app.registry);
    }
    catch (const std::exception& e) {
        MessageBoxW(nullptr, W(e.what()).c_str(), L"geometron", MB_ICONERROR);
        return 1;
    }

    // Font di sistema dei dialoghi e scala DPI
    {
        HDC dc = GetDC(nullptr);
        g_app.dpi = GetDeviceCaps(dc, LOGPIXELSY);
        ReleaseDC(nullptr, dc);
        NONCLIENTMETRICSW ncm = {};
        ncm.cbSize = sizeof ncm;
        SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0);
        g_app.font = CreateFontIndirectW(&ncm.lfMessageFont);
    }

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = hinst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
    wc.lpszClassName = L"GeometronMain";
    wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    RegisterClassExW(&wc);

    const std::wstring title = L"geometron " + W(GEOMETRON_VERSION);
    HWND hwnd = CreateWindowExW(WS_EX_CONTROLPARENT, wc.lpszClassName, title.c_str(), WS_OVERLAPPEDWINDOW,
                                CW_USEDEFAULT, CW_USEDEFAULT, g_app.S(820), g_app.S(680), nullptr, nullptr, hinst, nullptr);
    if (!hwnd) return 1;
    ShowWindow(hwnd, show);
    UpdateWindow(hwnd);

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        // Tab / Invio tra i controlli come in un dialogo
        if (IsDialogMessageW(hwnd, &m)) continue;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    if (g_app.font) DeleteObject(g_app.font);
    CoUninitialize();
    return static_cast<int>(m.wParam);
}
