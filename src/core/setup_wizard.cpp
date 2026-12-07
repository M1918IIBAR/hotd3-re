// hotd3-re — The House of the Dead III: Reverse Engineered
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/setup_wizard.h"
#include "core/asset_installer.h"

#include <atomic>
#include <cstdio>
#include <memory>
#include <string>
#include <thread>
#include <utility>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <CommCtrl.h>
#include <commdlg.h>
#include <ShlObj.h>

#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")
#endif

namespace hotd3 {

namespace fs = std::filesystem;

#ifdef _WIN32
namespace {

constexpr int IDC_EDIT_PATH    = 1001;
constexpr int IDC_BTN_SCAN     = 1002;
constexpr int IDC_BTN_BROWSE   = 1003;
constexpr int IDC_BTN_ISO      = 1004;
constexpr int IDC_LIST_CHECKS  = 1005;
constexpr int IDC_EDIT_LOG     = 1006;
constexpr int IDC_PROGRESS     = 1007;
constexpr int IDC_BTN_EXTRACT  = 1008;
constexpr int IDC_BTN_LAUNCH   = 1009;
constexpr int IDC_BTN_CANCEL   = 1010;

constexpr UINT WM_SETUP_PROGRESS = WM_APP + 1;
constexpr UINT WM_SETUP_DONE     = WM_APP + 2;

struct ProgressMsg {
    std::string text;
    int percent = 0;
};

struct DoneMsg {
    bool success = false;
    fs::path new_path;
    std::string summary;
};

bool pick_iso_dialog(HWND owner, std::string& out_path) {
    char filename[MAX_PATH] = {};
    OPENFILENAMEA ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner   = owner;
    ofn.lpstrFilter = "Disc Images (*.iso)\0*.iso\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile   = filename;
    ofn.nMaxFile    = MAX_PATH;
    ofn.lpstrTitle  = "Select The House of the Dead III PC .ISO";
    ofn.Flags       = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameA(&ofn)) {
        out_path = filename;
        return true;
    }
    return false;
}

bool pick_folder_dialog(HWND owner, std::string& out_path) {
    BROWSEINFOA bi{};
    bi.hwndOwner = owner;
    bi.lpszTitle = "Select your HOTD3 PC folder (containing hod3pc.exe or fs\\*.AFS):";
    bi.ulFlags   = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    PIDLIST_ABSOLUTE pidl = SHBrowseForFolderA(&bi);
    if (!pidl) return false;
    char path[MAX_PATH] = {};
    const bool ok = (SHGetPathFromIDListA(pidl, path) == TRUE);
    CoTaskMemFree(pidl);
    if (ok) out_path = path;
    return ok;
}

struct WizardState {
    HWND hwnd = nullptr;
    HWND edit_path = nullptr;
    HWND btn_scan = nullptr;
    HWND btn_browse = nullptr;
    HWND btn_iso = nullptr;
    HWND list_checks = nullptr;
    HWND edit_log = nullptr;
    HWND progress = nullptr;
    HWND btn_extract = nullptr;
    HWND btn_launch = nullptr;
    HWND btn_cancel = nullptr;

    HFONT font_title = nullptr;
    HFONT font_ui    = nullptr;
    HFONT font_bold  = nullptr;

    fs::path exe_dir;
    fs::path install_root;
    fs::path selected_path;
    AssetCheckReport report;
    bool standalone_mode = false;
    bool accepted = false;
    bool launch_game = false;
    bool running = true;
    std::atomic<bool> busy{ false };
    std::thread worker;

    void append_log(const std::string& line) {
        if (!edit_log) return;
        std::string text = line + "\r\n";
        const int len = GetWindowTextLengthA(edit_log);
        SendMessageA(edit_log, EM_SETSEL, static_cast<WPARAM>(len), static_cast<LPARAM>(len));
        SendMessageA(edit_log, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(text.c_str()));
    }

    void set_busy(bool is_busy) {
        busy.store(is_busy);
        EnableWindow(btn_scan, !is_busy);
        EnableWindow(btn_browse, !is_busy);
        EnableWindow(btn_iso, !is_busy);
        EnableWindow(btn_extract, !is_busy && report.core_ready);
        EnableWindow(btn_launch, !is_busy && report.core_ready);
        EnableWindow(btn_cancel, !is_busy);
    }

    void refresh_verification() {
        report = AssetInstaller::verify_directory(selected_path, exe_dir);
        if (!report.root_path.empty() && report.core_ready) {
            selected_path = report.root_path;
        }
        SetWindowTextA(edit_path, selected_path.string().c_str());

        ListView_DeleteAllItems(list_checks);
        for (int i = 0; i < static_cast<int>(report.items.size()); ++i) {
            const auto& item = report.items[i];
            LVITEMA lvi{};
            lvi.mask    = LVIF_TEXT;
            lvi.iItem   = i;
            lvi.pszText = const_cast<char*>(item.component.c_str());
            ListView_InsertItem(list_checks, &lvi);
            ListView_SetItemText(list_checks, i, 1, const_cast<char*>(item.status.c_str()));
            ListView_SetItemText(list_checks, i, 2, const_cast<char*>(item.details.c_str()));
        }

        if (!busy.load()) {
            EnableWindow(btn_extract, report.core_ready ? TRUE : FALSE);
            EnableWindow(btn_launch, report.core_ready ? TRUE : FALSE);
        }
    }

    void run_auto_scan() {
        append_log("Scanning default folders and Windows SEGA install paths...");
        const fs::path found = AssetInstaller::find_existing_game_data(exe_dir);
        if (!found.empty()) {
            selected_path = found;
            append_log("Detected HOTD3 data at: " + found.string());
        } else {
            append_log("No valid HOTD3 game_data detected automatically.");
        }
        refresh_verification();
    }

    void start_iso_install(const fs::path& iso_path) {
        if (busy.load()) return;
        if (worker.joinable()) worker.join();
        set_busy(true);
        SendMessageA(progress, PBM_SETPOS, 5, 0);
        append_log("Starting .ISO installation from: " + iso_path.string());

        HWND target = hwnd;
        fs::path ed = exe_dir;
        fs::path ir = install_root;

        worker = std::thread([target, iso_path, ed, ir]() {
            fs::path out_dir;
            std::string err;
            auto cb = [target](const std::string& msg, int pct) {
                auto* pm = new ProgressMsg{ msg, pct };
                PostMessageA(target, WM_SETUP_PROGRESS, 0, reinterpret_cast<LPARAM>(pm));
            };
            bool ok = AssetInstaller::install_from_iso_file(iso_path, ed, ir, out_dir, err, cb);
            if (ok) {
                cb("Unpacking AFS archives into extracted cache...", 95);
                AssetInstaller::ensure_afs_extracted(out_dir, cb);
            }
            auto* dm = new DoneMsg{
                ok,
                out_dir,
                ok ? ("Setup ready! Files installed to " + out_dir.string())
                   : (err.empty() ? "ISO installation failed." : err)
            };
            PostMessageA(target, WM_SETUP_DONE, 0, reinterpret_cast<LPARAM>(dm));
        });
    }

    void start_afs_extract() {
        if (busy.load() || selected_path.empty()) return;
        if (worker.joinable()) worker.join();
        set_busy(true);
        SendMessageA(progress, PBM_SETPOS, 5, 0);
        append_log("Verifying & extracting AFS archives...");

        HWND target = hwnd;
        fs::path gd = report.root_path.empty() ? selected_path : report.root_path;

        worker = std::thread([target, gd]() {
            auto cb = [target](const std::string& msg, int pct) {
                auto* pm = new ProgressMsg{ msg, pct };
                PostMessageA(target, WM_SETUP_PROGRESS, 0, reinterpret_cast<LPARAM>(pm));
            };
            const bool ok = AssetInstaller::ensure_afs_extracted(gd, cb);
            auto* dm = new DoneMsg{
                ok,
                gd,
                ok ? "Verification & AFS cache extraction complete." : "Failed to extract AFS archives."
            };
            PostMessageA(target, WM_SETUP_DONE, 0, reinterpret_cast<LPARAM>(dm));
        });
    }
};

LRESULT CALLBACK setup_wnd_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<WizardState*>(GetWindowLongPtrA(hwnd, GWLP_USERDATA));

    switch (msg) {
        case WM_NCCREATE: {
            auto* cs = reinterpret_cast<CREATESTRUCTA*>(lParam);
            SetWindowLongPtrA(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return TRUE;
        }

        case WM_CREATE: {
            if (!st) return 0;
            st->hwnd = hwnd;

            st->font_title = CreateFontA(22, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                DEFAULT_PITCH | FF_SWISS, "Segoe UI");
            st->font_bold = CreateFontA(15, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                DEFAULT_PITCH | FF_SWISS, "Segoe UI");
            st->font_ui = CreateFontA(15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                DEFAULT_PITCH | FF_SWISS, "Segoe UI");

            auto set_font = [](HWND c, HFONT f) {
                SendMessageA(c, WM_SETFONT, reinterpret_cast<WPARAM>(f), TRUE);
            };

            HWND lbl_title = CreateWindowExA(0, "STATIC",
                "The House of the Dead III  —  Setup & Asset Verification",
                WS_CHILD | WS_VISIBLE, 18, 14, 680, 28, hwnd, nullptr, nullptr, nullptr);
            set_font(lbl_title, st->font_title);

            HWND lbl_instr = CreateWindowExA(0, "STATIC",
                "Provide your legally owned copy of The House of the Dead III (PC):\r\n"
                "  1. Click \"Install from .ISO...\" to mount & extract a HOTD3 PC disc image automatically, OR\r\n"
                "  2. Click \"Browse Folder...\" to point to an installed folder containing hod3pc.exe and fs\\*.AFS.\r\n"
                "No copyrighted Sega binaries or assets are included with hotd3-re.",
                WS_CHILD | WS_VISIBLE, 18, 46, 680, 68, hwnd, nullptr, nullptr, nullptr);
            set_font(lbl_instr, st->font_ui);

            HWND lbl_path = CreateWindowExA(0, "STATIC", "Game Data Folder:",
                WS_CHILD | WS_VISIBLE, 18, 124, 130, 22, hwnd, nullptr, nullptr, nullptr);
            set_font(lbl_path, st->font_bold);

            st->edit_path = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "",
                WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | ES_READONLY,
                148, 121, 548, 24, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_EDIT_PATH)), nullptr, nullptr);
            set_font(st->edit_path, st->font_ui);

            st->btn_scan = CreateWindowExA(0, "BUTTON", "Auto-Scan",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                148, 152, 130, 28, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BTN_SCAN)), nullptr, nullptr);
            set_font(st->btn_scan, st->font_ui);

            st->btn_browse = CreateWindowExA(0, "BUTTON", "Browse Folder...",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                286, 152, 150, 28, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BTN_BROWSE)), nullptr, nullptr);
            set_font(st->btn_browse, st->font_ui);

            st->btn_iso = CreateWindowExA(0, "BUTTON", "Install from .ISO...",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                444, 152, 160, 28, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BTN_ISO)), nullptr, nullptr);
            set_font(st->btn_iso, st->font_ui);

            st->list_checks = CreateWindowExA(WS_EX_CLIENTEDGE, WC_LISTVIEWA, "",
                WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SINGLESEL,
                18, 192, 678, 180, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_LIST_CHECKS)), nullptr, nullptr);
            set_font(st->list_checks, st->font_ui);
            ListView_SetExtendedListViewStyle(st->list_checks, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES);

            LVCOLUMNA col{};
            col.mask = LVCF_TEXT | LVCF_WIDTH;
            col.cx = 175; col.pszText = const_cast<char*>("Component");
            ListView_InsertColumn(st->list_checks, 0, &col);
            col.cx = 98;  col.pszText = const_cast<char*>("Status");
            ListView_InsertColumn(st->list_checks, 1, &col);
            col.cx = 398; col.pszText = const_cast<char*>("Verification Details");
            ListView_InsertColumn(st->list_checks, 2, &col);

            st->edit_log = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "",
                WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY | WS_VSCROLL,
                18, 382, 678, 102, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_EDIT_LOG)), nullptr, nullptr);
            set_font(st->edit_log, st->font_ui);

            st->progress = CreateWindowExA(0, PROGRESS_CLASSA, "",
                WS_CHILD | WS_VISIBLE | PBS_SMOOTH,
                18, 492, 678, 18, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_PROGRESS)), nullptr, nullptr);
            SendMessageA(st->progress, PBM_SETRANGE, 0, MAKELPARAM(0, 100));

            st->btn_extract = CreateWindowExA(0, "BUTTON", "Extract / Verify Cache",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                18, 520, 175, 32, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BTN_EXTRACT)), nullptr, nullptr);
            set_font(st->btn_extract, st->font_ui);

            st->btn_launch = CreateWindowExA(0, "BUTTON",
                st->standalone_mode ? "Save & Launch HOTD3-RE" : "Continue to Game",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                396, 520, 190, 32, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BTN_LAUNCH)), nullptr, nullptr);
            set_font(st->btn_launch, st->font_bold);

            st->btn_cancel = CreateWindowExA(0, "BUTTON", "Exit",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                596, 520, 100, 32, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BTN_CANCEL)), nullptr, nullptr);
            set_font(st->btn_cancel, st->font_ui);

            if (st->selected_path.empty()) {
                st->run_auto_scan();
            } else {
                st->append_log("Checking configured folder: " + st->selected_path.string());
                st->refresh_verification();
            }
            return 0;
        }

        case WM_CTLCOLORSTATIC: {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            SetBkMode(hdc, TRANSPARENT);
            return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
        }

        case WM_SETUP_PROGRESS: {
            std::unique_ptr<ProgressMsg> pm(reinterpret_cast<ProgressMsg*>(lParam));
            if (st && pm) {
                SendMessageA(st->progress, PBM_SETPOS, static_cast<WPARAM>(pm->percent), 0);
                st->append_log(pm->text);
            }
            return 0;
        }

        case WM_SETUP_DONE: {
            std::unique_ptr<DoneMsg> dm(reinterpret_cast<DoneMsg*>(lParam));
            if (st && dm) {
                if (st->worker.joinable()) st->worker.join();
                if (dm->success && !dm->new_path.empty()) {
                    st->selected_path = dm->new_path;
                }
                SendMessageA(st->progress, PBM_SETPOS, dm->success ? 100 : 0, 0);
                st->append_log(dm->summary);
                st->set_busy(false);
                st->refresh_verification();
            }
            return 0;
        }

        case WM_COMMAND: {
            if (!st || st->busy.load()) return 0;
            const int id = LOWORD(wParam);
            if (id == IDC_BTN_SCAN) {
                st->run_auto_scan();
            } else if (id == IDC_BTN_BROWSE) {
                std::string dir_str;
                if (pick_folder_dialog(hwnd, dir_str)) {
                    st->selected_path = dir_str;
                    st->append_log("Selected folder: " + dir_str);
                    st->refresh_verification();
                    if (!st->report.core_ready) {
                        MessageBoxA(hwnd,
                            "Could not find fs\\*.AFS inside the selected folder (or its game_data subfolder).\n"
                            "Please select your HOTD3 PC directory containing fs\\.",
                            "HOTD3-RE Setup", MB_ICONWARNING | MB_OK);
                    }
                }
            } else if (id == IDC_BTN_ISO) {
                std::string iso_str;
                if (pick_iso_dialog(hwnd, iso_str)) {
                    st->start_iso_install(fs::path(iso_str));
                }
            } else if (id == IDC_BTN_EXTRACT) {
                st->start_afs_extract();
            } else if (id == IDC_BTN_LAUNCH) {
                if (!st->report.core_ready) {
                    MessageBoxA(hwnd,
                        "Core fs/*.AFS files are still missing. Please install from .ISO or browse to a valid HOTD3 folder.",
                        "HOTD3-RE Setup", MB_ICONWARNING | MB_OK);
                    return 0;
                }
                if (!st->report.has_extracted) {
                    st->append_log("Unpacking AFS cache before launch...");
                    AssetInstaller::ensure_afs_extracted(st->report.root_path);
                    st->refresh_verification();
                }
                st->accepted = true;
                st->launch_game = true;
                st->running = false;
                DestroyWindow(hwnd);
            } else if (id == IDC_BTN_CANCEL) {
                st->accepted = false;
                st->launch_game = false;
                st->running = false;
                DestroyWindow(hwnd);
            }
            return 0;
        }

        case WM_CLOSE:
            if (st && st->busy.load()) {
                MessageBoxA(hwnd, "Please wait for the current extraction task to finish.",
                            "HOTD3-RE Setup", MB_ICONINFORMATION | MB_OK);
                return 0;
            }
            if (st) st->running = false;
            DestroyWindow(hwnd);
            return 0;

        case WM_DESTROY:
            if (st) {
                if (st->worker.joinable()) st->worker.join();
                if (st->font_title) DeleteObject(st->font_title);
                if (st->font_bold)  DeleteObject(st->font_bold);
                if (st->font_ui)    DeleteObject(st->font_ui);
            }
            PostQuitMessage(0);
            return 0;
    }

    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

} // namespace
#endif // _WIN32

bool SetupWizard::run_modal(
    const fs::path& exe_dir,
    const fs::path& default_install_root,
    ConfigManager& config_mgr,
    fs::path& out_game_data_path,
    bool& out_launch_game,
    bool standalone_mode) {
    out_launch_game = false;
#ifdef _WIN32
    INITCOMMONCONTROLSEX icex{};
    icex.dwSize = sizeof(icex);
    icex.dwICC  = ICC_LISTVIEW_CLASSES | ICC_PROGRESS_CLASS;
    InitCommonControlsEx(&icex);

    WizardState state{};
    state.exe_dir = exe_dir;
    state.install_root = default_install_root;
    state.selected_path = !out_game_data_path.empty()
        ? out_game_data_path
        : config_mgr.config().game_data_path;
    state.standalone_mode = standalone_mode;

    const HINSTANCE hInst = GetModuleHandleA(nullptr);
    const char* kClassName = "HOTD3SetupWizardWnd";

    WNDCLASSEXA wc{};
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = setup_wnd_proc;
    wc.hInstance     = hInst;
    wc.hCursor       = LoadCursorA(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = kClassName;
    RegisterClassExA(&wc);

    RECT wr{ 0, 0, 716, 570 };
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    AdjustWindowRect(&wr, style, FALSE);
    const int win_w = wr.right - wr.left;
    const int win_h = wr.bottom - wr.top;
    const int sx = (GetSystemMetrics(SM_CXSCREEN) - win_w) / 2;
    const int sy = (GetSystemMetrics(SM_CYSCREEN) - win_h) / 2;

    HWND hwnd = CreateWindowExA(
        0, kClassName, "HOTD3-RE Setup & Asset Verification",
        style | WS_VISIBLE, sx, sy, win_w, win_h,
        nullptr, nullptr, hInst, &state);
    if (!hwnd) {
        return false;
    }

    MSG msg{};
    while (state.running && GetMessageA(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageA(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
    }

    if (state.accepted && state.report.core_ready) {
        out_game_data_path = state.report.root_path.empty()
            ? state.selected_path
            : state.report.root_path;
        config_mgr.config().game_data_path = out_game_data_path;
        config_mgr.save();
        out_launch_game = state.launch_game;
        return true;
    }
    return false;
#else
    (void)exe_dir;
    (void)default_install_root;
    (void)config_mgr;
    (void)out_game_data_path;
    (void)standalone_mode;
    return false;
#endif
}

} // namespace hotd3
