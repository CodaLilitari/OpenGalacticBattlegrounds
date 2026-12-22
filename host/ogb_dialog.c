/*
 * ogb_dialog.c - Portable native OS folder and file picker dialogs.
 */
#define _GNU_SOURCE
#include "ogb_dialog.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define COBJMACROS
#include <windows.h>
#include <commdlg.h>
#include <shlobj.h>
#include <shobjidl.h>

static int pick_folder_com(const char *title, char *out, size_t out_sz) {
    HRESULT hr_init = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    int did_init = SUCCEEDED(hr_init);
    IFileOpenDialog *dlg = NULL;
    HRESULT hr = CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_ALL,
                                  &IID_IFileOpenDialog, (void **)&dlg);
    if (FAILED(hr) || !dlg) {
        if (did_init) CoUninitialize();
        return -1;
    }
    DWORD opts = 0;
    IFileOpenDialog_GetOptions(dlg, &opts);
    IFileOpenDialog_SetOptions(dlg, opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    if (title && *title) {
        WCHAR wtitle[256];
        MultiByteToWideChar(CP_UTF8, 0, title, -1, wtitle, 256);
        IFileOpenDialog_SetTitle(dlg, wtitle);
    }
    int res = 0;
    if (SUCCEEDED(IFileOpenDialog_Show(dlg, NULL))) {
        IShellItem *item = NULL;
        if (SUCCEEDED(IFileOpenDialog_GetResult(dlg, &item)) && item) {
            PWSTR wpath = NULL;
            if (SUCCEEDED(IShellItem_GetDisplayName(item, SIGDN_FILESYSPATH, &wpath)) && wpath) {
                WideCharToMultiByte(CP_ACP, 0, wpath, -1, out, (int)out_sz, NULL, NULL); /* as fopen reads it: UTF-8, see ogb.rc */
                CoTaskMemFree(wpath);
                res = 1;
            }
            IShellItem_Release(item);
        }
    }
    IFileOpenDialog_Release(dlg);
    if (did_init) CoUninitialize();
    return res;
}

ogb_pick_result_t ogb_pick_folder(const char *title, const char *initial_dir,
                                  char *out, size_t out_sz) {
    (void)initial_dir;
    if (!out || out_sz < 4) return OGB_PICK_CANCELLED;
    int r = pick_folder_com(title, out, out_sz);
    if (r >= 0) return r ? OGB_PICK_OK : OGB_PICK_CANCELLED;

    /* Fallback: classic SHBrowseForFolderA */
    BROWSEINFOA bi;
    memset(&bi, 0, sizeof bi);
    bi.lpszTitle = title ? title : "Select Star Wars: Galactic Battlegrounds Folder";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    PIDLIST_ABSOLUTE pidl = SHBrowseForFolderA(&bi);
    if (!pidl) return OGB_PICK_CANCELLED;
    char buf[MAX_PATH];
    BOOL ok = SHGetPathFromIDListA(pidl, buf);
    CoTaskMemFree(pidl);
    if (!ok) return OGB_PICK_CANCELLED;
    snprintf(out, out_sz, "%s", buf);
    return OGB_PICK_OK;
}

static ogb_pick_result_t pick_file_win(const char *title, const char *initial_dir,
                                       const char *filter, char *out, size_t out_sz) {
    if (!out || out_sz < 4) return OGB_PICK_CANCELLED;
    char buf[1024] = "";
    OPENFILENAMEA ofn;
    memset(&ofn, 0, sizeof ofn);
    ofn.lStructSize = sizeof ofn;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = buf;
    ofn.nMaxFile = (DWORD)sizeof buf;
    ofn.lpstrInitialDir = (initial_dir && *initial_dir) ? initial_dir : NULL;
    ofn.lpstrTitle = title;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameA(&ofn)) return OGB_PICK_CANCELLED;
    snprintf(out, out_sz, "%s", buf);
    return OGB_PICK_OK;
}

ogb_pick_result_t ogb_pick_disc_image(const char *title, const char *initial_dir,
                                      char *out, size_t out_sz) {
    return pick_file_win(
        title ? title : "Select Retail ISO / BIN / CUE Disc Image",
        initial_dir,
        "Disc Images (*.iso;*.cue;*.bin)\0*.iso;*.cue;*.bin\0All Files (*.*)\0*.*\0",
        out, out_sz);
}

ogb_pick_result_t ogb_pick_exe(const char *title, const char *initial_dir,
                               char *out, size_t out_sz) {
    return pick_file_win(
        title ? title : "Select Executable (*.exe)",
        initial_dir,
        "Windows Executables (*.exe)\0*.exe\0All Files (*.*)\0*.*\0",
        out, out_sz);
}

#else /* POSIX (Linux / macOS) */
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

static int has_tool(const char *name) {
    const char *path = getenv("PATH");
    if (!path) return 0;
    char copy[4096];
    snprintf(copy, sizeof copy, "%s", path);
    char *save = NULL;
    for (char *tok = strtok_r(copy, ":", &save); tok; tok = strtok_r(NULL, ":", &save)) {
        char cand[1024];
        snprintf(cand, sizeof cand, "%s/%s", tok, name);
        if (access(cand, X_OK) == 0) return 1;
    }
    return 0;
}

static ogb_pick_result_t run_dialog_cmd(char *const argv[], char *out, size_t out_sz) {
    int pipefd[2];
    if (pipe(pipefd) != 0) return OGB_PICK_UNAVAILABLE;
    pid_t pid = fork();
    if (pid < 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        return OGB_PICK_UNAVAILABLE;
    }
    if (pid == 0) {
        close(pipefd[0]);
        dup2(pipefd[1], STDOUT_FILENO);
        close(pipefd[1]);
        FILE *devnull = fopen("/dev/null", "w");
        if (devnull) {
            dup2(fileno(devnull), STDERR_FILENO);
            fclose(devnull);
        }
        execvp(argv[0], argv);
        _exit(127);
    }
    close(pipefd[1]);
    size_t pos = 0;
    while (pos + 1 < out_sz) {
        ssize_t n = read(pipefd[0], out + pos, out_sz - 1 - pos);
        if (n <= 0) break;
        pos += (size_t)n;
    }
    out[pos] = '\0';
    close(pipefd[0]);

    int status = 0;
    waitpid(pid, &status, 0);
    while (pos > 0 && (out[pos - 1] == '\n' || out[pos - 1] == '\r')) out[--pos] = '\0';
    if (!WIFEXITED(status)) return OGB_PICK_CANCELLED;
    int code = WEXITSTATUS(status);
    if (code == 127) return OGB_PICK_UNAVAILABLE;
    if (code != 0 || pos == 0) return OGB_PICK_CANCELLED;
    return OGB_PICK_OK;
}

static int has_gui_display(void) {
#ifdef __APPLE__
    return 1;
#else
    const char *d = getenv("DISPLAY");
    const char *w = getenv("WAYLAND_DISPLAY");
    return (d && *d) || (w && *w);
#endif
}

ogb_pick_result_t ogb_pick_folder(const char *title, const char *initial_dir,
                                  char *out, size_t out_sz) {
    if (!out || out_sz < 4 || !has_gui_display()) return OGB_PICK_UNAVAILABLE;
    const char *t = title ? title : "Select Galactic Battlegrounds Folder";
#ifdef __APPLE__
    char script[512];
    snprintf(script, sizeof script, "POSIX path of (choose folder with prompt \"%s\")", t);
    char *argv[] = { "osascript", "-e", script, NULL };
    return run_dialog_cmd(argv, out, out_sz);
#else
    if (has_tool("zenity")) {
        char fn_arg[1100];
        if (initial_dir && *initial_dir) snprintf(fn_arg, sizeof fn_arg, "--filename=%s/", initial_dir);
        else fn_arg[0] = '\0';
        char *argv[] = {
            "zenity", "--file-selection", "--directory",
            "--title", (char *)t,
            fn_arg[0] ? fn_arg : NULL, NULL
        };
        return run_dialog_cmd(argv, out, out_sz);
    }
    if (has_tool("kdialog")) {
        char *argv[] = {
            "kdialog", "--getexistingdirectory",
            (char *)(initial_dir && *initial_dir ? initial_dir : "."),
            "--title", (char *)t, NULL
        };
        return run_dialog_cmd(argv, out, out_sz);
    }
    return OGB_PICK_UNAVAILABLE;
#endif
}

ogb_pick_result_t ogb_pick_disc_image(const char *title, const char *initial_dir,
                                      char *out, size_t out_sz) {
    if (!out || out_sz < 4 || !has_gui_display()) return OGB_PICK_UNAVAILABLE;
    const char *t = title ? title : "Select Retail ISO / BIN / CUE Disc Image";
#ifdef __APPLE__
    char script[512];
    snprintf(script, sizeof script,
             "POSIX path of (choose file with prompt \"%s\" of type {\"iso\",\"cue\",\"bin\"})", t);
    char *argv[] = { "osascript", "-e", script, NULL };
    return run_dialog_cmd(argv, out, out_sz);
#else
    if (has_tool("zenity")) {
        char fn_arg[1100];
        if (initial_dir && *initial_dir) snprintf(fn_arg, sizeof fn_arg, "--filename=%s/", initial_dir);
        else fn_arg[0] = '\0';
        char *argv[] = {
            "zenity", "--file-selection",
            "--title", (char *)t,
            "--file-filter=Disc Images (*.iso *.cue *.bin) | *.iso *.ISO *.cue *.CUE *.bin *.BIN",
            "--file-filter=All Files | *",
            fn_arg[0] ? fn_arg : NULL, NULL
        };
        return run_dialog_cmd(argv, out, out_sz);
    }
    if (has_tool("kdialog")) {
        char *argv[] = {
            "kdialog", "--getopenfilename",
            (char *)(initial_dir && *initial_dir ? initial_dir : "."),
            "*.iso *.cue *.bin | Disc Images (*.iso, *.cue, *.bin)",
            "--title", (char *)t, NULL
        };
        return run_dialog_cmd(argv, out, out_sz);
    }
    return OGB_PICK_UNAVAILABLE;
#endif
}

ogb_pick_result_t ogb_pick_exe(const char *title, const char *initial_dir,
                               char *out, size_t out_sz) {
    if (!out || out_sz < 4 || !has_gui_display()) return OGB_PICK_UNAVAILABLE;
    const char *t = title ? title : "Select Unwrapped PC Executable";
#ifdef __APPLE__
    char script[512];
    snprintf(script, sizeof script,
             "POSIX path of (choose file with prompt \"%s\" of type {\"exe\"})", t);
    char *argv[] = { "osascript", "-e", script, NULL };
    return run_dialog_cmd(argv, out, out_sz);
#else
    if (has_tool("zenity")) {
        char fn_arg[1100];
        if (initial_dir && *initial_dir) snprintf(fn_arg, sizeof fn_arg, "--filename=%s/", initial_dir);
        else fn_arg[0] = '\0';
        char *argv[] = {
            "zenity", "--file-selection",
            "--title", (char *)t,
            "--file-filter=Windows Executables (*.exe) | *.exe *.EXE",
            "--file-filter=All Files | *",
            fn_arg[0] ? fn_arg : NULL, NULL
        };
        return run_dialog_cmd(argv, out, out_sz);
    }
    if (has_tool("kdialog")) {
        char *argv[] = {
            "kdialog", "--getopenfilename",
            (char *)(initial_dir && *initial_dir ? initial_dir : "."),
            "*.exe | Windows Executables (*.exe)",
            "--title", (char *)t, NULL
        };
        return run_dialog_cmd(argv, out, out_sz);
    }
    return OGB_PICK_UNAVAILABLE;
#endif
}
#endif
