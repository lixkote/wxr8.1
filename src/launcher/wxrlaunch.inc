/* wxrlaunch.inc - starting a packaged app of a WXR root on Windows 8.1 (shared by wxrrun --wxr and the broker wxrsvc --wxr).
   The includer defines WXR_OUT(fmt, ...) for log lines.
   1. Windows 8.1's CreateProcess refuses (error 193) an exe whose subsystem version is above 6.3, and (error 4251) one marked
      AppContainer outside an app container. kernel32/KernelBase check the version
      they get back from NtCreateUserProcess (PS_ATTRIBUTE_IMAGE_INFO -> SECTION_IMAGE_INFORMATION): their imports of NtCreateUserProcess
      are hooked in this process and the reported version lowered to 6.3. The file is not touched. (Second System also handles this
      for processes under it; the hook is then a no-op.)
   2. The app starts suspended; its in-memory import directory is replaced by one import of wxrsys.dll (found through PATH = <root>\Layer).
      wxrsys's DllMain binds the exe's real imports and every WXR module after it (wxrldr.inc).
   3. Second System: this process (the broker, or wxrrun) runs under it, so the app does too, with the profile recorded for the app's
      exe (wxr_ss.h: the WXR profile unless the user chose another one; Passive = without Second System).
   4. Activation by AUMID ("<PackageFamilyName>!<AppId>", as Win10's ApplicationActivationManager): the user's registered packages
      (<root>\Users\<user>\packages.ini) and package records (<root>\ProgramData\Packages\<full>.ini [applications] Id=Executable|EntryPoint). */
#include "../common/wxr_ss.h"
#define WXR_SUBSYS_MAJOR 6 /* Windows 8.1 = 6.3 */
#define WXR_SUBSYS_MINOR 3
typedef LONG(NTAPI *PFN_NCUP_)(PHANDLE, PHANDLE, ACCESS_MASK, ACCESS_MASK, PVOID, PVOID, ULONG, ULONG, PVOID, PVOID,
                               PVOID);
/* one saved original per patched module (kernel32 and KernelBase, plus Second System's kernel32 wrapper when loaded) */
#define WXR_NCUP_MAX 6
static PFN_NCUP_ g_ncup[WXR_NCUP_MAX];
static int g_nncup;
typedef struct {
    ULONG_PTR Attribute;
    SIZE_T Size;
    ULONG_PTR Value;
    PSIZE_T ReturnLength;
} PSATTR_;
static LONG ncup_common(int i, PHANDLE ph, PHANDLE th, ACCESS_MASK pa, ACCESS_MASK ta, PVOID poa, PVOID toa, ULONG pf,
                        ULONG tf, PVOID pp, PVOID ci, PVOID al)
{
    LONG st = g_ncup[i](ph, th, pa, ta, poa, toa, pf, tf, pp, ci, al);
    if (st >= 0 && al) {
        SIZE_T total = *(SIZE_T *)al, n = (total - sizeof(SIZE_T)) / sizeof(PSATTR_), j;
        PSATTR_ *a = (PSATTR_ *)((BYTE *)al + sizeof(SIZE_T));
        for (j = 0; j < n; j++) {
            if ((a[j].Attribute & 0x3FFFF) == 6 /* PsAttributeImageInfo */ && a[j].Value && a[j].Size >= 0x30) {
                USHORT *mi = (USHORT *)((BYTE *)a[j].Value + 0x24), *ma = mi + 1;
                if (*ma > WXR_SUBSYS_MAJOR || (*ma == WXR_SUBSYS_MAJOR && *mi > WXR_SUBSYS_MINOR)) {
                    WXR_OUT("  [wxr]  exe subsystem version %u.%u reported to kernel32 as %d.%d (file unchanged)\n", *ma,
                            *mi, WXR_SUBSYS_MAJOR, WXR_SUBSYS_MINOR);
                    *ma = WXR_SUBSYS_MAJOR;
                    *mi = WXR_SUBSYS_MINOR;
                }
                /* SECTION_IMAGE_INFORMATION.DllCharacteristics (+0x2E): Windows 8+ refuses an exe marked
                   IMAGE_DLLCHARACTERISTICS_APPCONTAINER (0x1000, every UWP app) outside an app container with
                   ERROR_APPCONTAINER_REQUIRED (4251). WXR runs them as ordinary processes: the flag is hidden here. */
                {
                    USHORT *dc = (USHORT *)((BYTE *)a[j].Value + 0x2E);
                    if (*dc & 0x1000) {
                        WXR_OUT("  [wxr]  exe is marked AppContainer: reported to kernel32 without the flag (file unchanged)\n");
                        *dc &= (USHORT)~0x1000;
                    }
                }
            }
        }
    }
    return st;
}
#define WXR_NCUP_HOOK(i)                                                                                             \
    static LONG NTAPI hk_ncup##i(PHANDLE ph, PHANDLE th, ACCESS_MASK pa, ACCESS_MASK ta, PVOID poa, PVOID toa,       \
                                 ULONG pf, ULONG tf, PVOID pp, PVOID ci, PVOID al)                                    \
    {                                                                                                                  \
        return ncup_common(i, ph, th, pa, ta, poa, toa, pf, tf, pp, ci, al);                                           \
    }
WXR_NCUP_HOOK(0)
WXR_NCUP_HOOK(1)
WXR_NCUP_HOOK(2)
WXR_NCUP_HOOK(3)
WXR_NCUP_HOOK(4)
WXR_NCUP_HOOK(5)
static void *const g_ncup_hooks[WXR_NCUP_MAX] = {(void *)hk_ncup0, (void *)hk_ncup1, (void *)hk_ncup2,
                                                 (void *)hk_ncup3, (void *)hk_ncup4, (void *)hk_ncup5};
static void *iat_patch(HMODULE mod, const char *dll, const char *fn, void *hook)
{
    BYTE *b = (BYTE *)mod;
    IMAGE_NT_HEADERS64 *nt = (IMAGE_NT_HEADERS64 *)(b + ((IMAGE_DOS_HEADER *)b)->e_lfanew);
    IMAGE_IMPORT_DESCRIPTOR *id;
    DWORD old;
    if (!nt->OptionalHeader.DataDirectory[1].VirtualAddress) {
        return NULL;
    }
    for (id = (IMAGE_IMPORT_DESCRIPTOR *)(b + nt->OptionalHeader.DataDirectory[1].VirtualAddress); id->Name; id++) {
        ULONGLONG *ilt, *iat;
        int i;
        const char *in = (const char *)(b + id->Name);
        if (_stricmp(in, dll) &&
            !(!_stricmp(dll, "ntdll.dll") && (!_stricmp(in, "ntdlx.dll") || !_stricmp(in, "p_ntb.dll")))) {
            continue; /* (under Second System the import may already name its ntdll wrapper) */
        }
        ilt = (ULONGLONG *)(b + (id->OriginalFirstThunk ? id->OriginalFirstThunk : id->FirstThunk));
        iat = (ULONGLONG *)(b + id->FirstThunk);
        for (i = 0; ilt[i]; i++) {
            if (!(ilt[i] >> 63) && !strcmp((const char *)(b + (DWORD)ilt[i] + 2), fn)) {
                void *o = (void *)iat[i];
                if (!VirtualProtect(&iat[i], 8, PAGE_READWRITE, &old)) {
                    return NULL;
                }
                iat[i] = (ULONGLONG)hook;
                VirtualProtect(&iat[i], 8, old, &old);
                return o;
            }
        }
    }
    return NULL;
}
typedef LONG(NTAPI *PFN_NtQIP_)(HANDLE, int, PVOID, ULONG, PULONG);
static int wxr_inject(HANDLE proc, const char *dll)
{
    PFN_NtQIP_ q = (PFN_NtQIP_)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQueryInformationProcess");
    struct {
        LONG st;
        PVOID peb;
        ULONG_PTR aff, prio, pid, ppid;
    } pbi;
    ULONG_PTR base = 0;
    SIZE_T n, block_size = 112 + strlen(dll) + 1;
    IMAGE_DOS_HEADER dos;
    IMAGE_NT_HEADERS64 nt;
    BYTE blk[512];
    BYTE *rb = NULL;
    DWORD rva, old;
    if (block_size > sizeof blk) {
        WXR_OUT("  [wxr]  layer DLL name is too long\n");
        return 0;
    }
    memset(&pbi, 0, sizeof pbi);
    if (!q || q(proc, 0, &pbi, sizeof pbi, NULL) < 0 ||
        !ReadProcessMemory(proc, (BYTE *)pbi.peb + 0x10, &base, 8, &n)) {
        WXR_OUT("  [wxr]  cannot read the PEB\n");
        return 0;
    }
    if (!ReadProcessMemory(proc, (void *)base, &dos, sizeof dos, &n) ||
        !ReadProcessMemory(proc, (void *)(base + dos.e_lfanew), &nt, sizeof nt, &n)) {
        WXR_OUT("  [wxr]  cannot read the exe headers\n");
        return 0;
    }
    /* the block goes into the slack at the end of a writable section (loaders that check, as VxKex's did, refuse import tables
       outside the image: STATUS_IMPORT_TABLE_TAMPERING_DETECTED; the loader writes the IAT, so the section must be writable) */
    {
        IMAGE_SECTION_HEADER sh[96];
        int ns = nt.FileHeader.NumberOfSections, s;
        if (ns > 96) {
            ns = 96;
        }
        if (!ReadProcessMemory(proc,
                               (void *)(base + dos.e_lfanew + offsetof(IMAGE_NT_HEADERS64, OptionalHeader) +
                                        nt.FileHeader.SizeOfOptionalHeader),
                               sh, ns * sizeof sh[0], &n)) {
            WXR_OUT("  [wxr]  cannot read the section table\n");
            return 0;
        }
        for (s = 0; s < ns && !rb; s++) {
            DWORD vs = sh[s].Misc.VirtualSize ? sh[s].Misc.VirtualSize : sh[s].SizeOfRawData,
                  start = (sh[s].VirtualAddress + vs + 15) & ~15u, end = (sh[s].VirtualAddress + vs + 0xFFF) & ~0xFFFu;
            if ((sh[s].Characteristics & IMAGE_SCN_MEM_WRITE) && end > start && end - start >= block_size) {
                rb = (BYTE *)(base + start);
            }
        }
    }
    if (!rb) {
        WXR_OUT("  [wxr]  no slack in a writable section of the exe for the import block\n");
        return 0;
    }
    rva = (DWORD)((ULONG_PTR)rb - base);
    memset(blk, 0, sizeof blk);
    /* 0: 2 descriptors (40)  48: ILT  64: IAT  80: hint+name  112: dll name */
    {
        IMAGE_IMPORT_DESCRIPTOR *d = (IMAGE_IMPORT_DESCRIPTOR *)blk;
        d->OriginalFirstThunk = rva + 48;
        d->Name = rva + 112;
        d->FirstThunk = rva + 64;
    }
    *(ULONGLONG *)(blk + 48) = rva + 80;
    *(ULONGLONG *)(blk + 64) = rva + 80;
    memcpy(blk + 82, "WxrUnimpl", sizeof "WxrUnimpl");
    memcpy(blk + 112, dll, block_size - 112);
    if (!VirtualProtectEx(proc, rb, block_size, PAGE_READWRITE, &old) ||
        !WriteProcessMemory(proc, rb, blk, block_size, &n)) {
        WXR_OUT("  [wxr]  cannot write the import block (%lu)\n", GetLastError());
        return 0;
    }
    VirtualProtectEx(proc, rb, block_size, old, &old);
    nt.OptionalHeader.DataDirectory[1].VirtualAddress = rva;
    nt.OptionalHeader.DataDirectory[1].Size = 40;
    nt.OptionalHeader.DataDirectory[11].VirtualAddress = 0;
    nt.OptionalHeader.DataDirectory[11].Size = 0;
    if (!VirtualProtectEx(proc, (void *)(base + dos.e_lfanew), sizeof nt, PAGE_READWRITE, &old) ||
        !WriteProcessMemory(proc, (void *)(base + dos.e_lfanew), &nt, sizeof nt, &n)) {
        WXR_OUT("  [wxr]  cannot patch the exe headers (%lu)\n", GetLastError());
        return 0;
    }
    VirtualProtectEx(proc, (void *)(base + dos.e_lfanew), sizeof nt, old, &old);
    WXR_OUT("  [wxr]  exe at %p: imports replaced in memory by %s (block at %p)\n", (void *)base, dll, rb);
    return 1;
}
/* Second System for an app: 2 = this process runs under Second System and the app will too (profile set),
   1 = the app's exe is set to Passive (runs without Second System), 0 = this process does not run under Second System. */
static int wxr_ss_for_exe(const char *exe, char *prof, DWORD cap)
{
    char e[8];
    prof[0] = 0;
    if (!ss_active()) {
        /* WXR_NO_SS=1: run without Second System on purpose (testing) */
        return GetEnvironmentVariableA("WXR_NO_SS", e, sizeof e) && e[0] == '1' ? 1 : 0;
    }
    ss_prepare_exe(exe, prof, cap);
    return _stricmp(prof, "Passive") ? 2 : 1;
}
/* the environment every app of the root inherits (set once in this process) */
static int wxr_env(const char *root)
{
    static int done;
    char p[MAX_PATH], *path;
    DWORD n;
    if (done) {
        return 1;
    }
    snprintf(p, sizeof p, "%s\\Layer\\wxrsys.dll", root);
    if (GetFileAttributesA(p) == INVALID_FILE_ATTRIBUTES) {
        WXR_OUT("  [wxr]  %s is missing (install the layer)\n", p);
        return 0;
    }
    SetEnvironmentVariableA("WXR_LOADER", "1");
    SetEnvironmentVariableA("WXR_ROOT", root);
    snprintf(p, sizeof p, "%s\\WindowsApps", root);
    SetEnvironmentVariableA("WXR_PACKAGE_STORE", p);
    n = GetEnvironmentVariableA("PATH", NULL, 0);
    path = (char *)malloc(n + 2 * MAX_PATH + 8);
    if (!path) {
        return 0;
    }
    {
        char *old = (char *)malloc(n + 1);
        GetEnvironmentVariableA("PATH", old, n + 1);
        sprintf(path, "%s\\Layer;%s;%s\\Windows\\System32", root, old, root);
        free(old);
    }
    SetEnvironmentVariableA("PATH", path);
    free(path);
    /* CreateProcessInternalW is kernel32's on Windows 8.1 and KernelBase's on later builds; under Second System kernel32 is
       also wrapped (pwrs_k32.dll / pwrb_k32.dll). Every one of them that imports NtCreateUserProcess is hooked. */
    {
        /* (under Second System "kernel32.dll" may name its wrapper; kernel33.dll / kernelbas0.dll are its aliases
           for the real ones, unknown names outside it) */
        static const char *mods[] = {"kernel32.dll", "kernelbase.dll", "kernel33.dll", "kernelbas0.dll",
                                     "pwrs_k32.dll", "pwrb_k32.dll"};
        HMODULE seen[WXR_NCUP_MAX];
        int m, j, dup;
        for (m = 0; m < (int)(sizeof mods / sizeof mods[0]) && g_nncup < WXR_NCUP_MAX; m++) {
            HMODULE h = GetModuleHandleA(mods[m]);
            void *o;
            if (!h) {
                continue;
            }
            for (j = 0, dup = 0; j < g_nncup; j++) {
                dup |= seen[j] == h;
            }
            if (dup) {
                continue;
            }
            o = iat_patch(h, "ntdll.dll", "NtCreateUserProcess", g_ncup_hooks[g_nncup]);
            if (o) {
                seen[g_nncup] = h;
                g_ncup[g_nncup++] = (PFN_NCUP_)o;
                WXR_OUT("  [wxr]  NtCreateUserProcess hooked in %s\n", mods[m]);
            }
        }
        if (!g_nncup) {
            WXR_OUT("  [wxr]  cannot hook NtCreateUserProcess in kernel32/KernelBase: exes with a Win10 subsystem version "
                    "will fail with error 193 unless Second System handles them\n");
        }
    }
    done = 1;
    return 1;
}
/* Windows 8.1's kernel refuses to create a process from an exe marked IMAGE_DLLCHARACTERISTICS_APPCONTAINER (0x1000,
   every UWP app) unless the token is an app container's: NtCreateUserProcess fails with PsCreateFailExeFormat and
   KernelBase reports ERROR_APPCONTAINER_REQUIRED (4251). WXR runs apps as ordinary processes, so the flag is cleared in
   the exe's PE header on disk (2 bytes, once; nothing at run time checks the package signature). Returns 0 when the
   flag is set and could not be cleared. */
static int wxr_clear_appcontainer(const char *exe)
{
    HANDLE f;
    IMAGE_DOS_HEADER dos;
    WORD dc;
    DWORD n, off;
    f = CreateFileA(exe, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) {
        f = CreateFileA(exe, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (f == INVALID_HANDLE_VALUE) {
            return 1; /* cannot even read it: CreateProcess will tell */
        }
        if (ReadFile(f, &dos, sizeof dos, &n, NULL) && n == sizeof dos && dos.e_magic == IMAGE_DOS_SIGNATURE &&
            SetFilePointer(f, dos.e_lfanew + 4 + 20 + 70, NULL, FILE_BEGIN) != INVALID_SET_FILE_POINTER &&
            ReadFile(f, &dc, 2, &n, NULL) && n == 2 && (dc & 0x1000)) {
            CloseHandle(f);
            WXR_OUT("  [wxr]  %s is marked AppContainer and cannot be opened for writing (error %lu)\n", exe,
                    GetLastError());
            return 0;
        }
        CloseHandle(f);
        return 1;
    }
    /* DllCharacteristics: e_lfanew + signature (4) + IMAGE_FILE_HEADER (20) + 70 (same offset in PE32 and PE32+) */
    if (!ReadFile(f, &dos, sizeof dos, &n, NULL) || n != sizeof dos || dos.e_magic != IMAGE_DOS_SIGNATURE ||
        (off = dos.e_lfanew + 4 + 20 + 70, SetFilePointer(f, off, NULL, FILE_BEGIN) == INVALID_SET_FILE_POINTER) ||
        !ReadFile(f, &dc, 2, &n, NULL) || n != 2) {
        CloseHandle(f);
        return 1;
    }
    if (dc & 0x1000) {
        WORD nd = (WORD)(dc & ~0x1000);
        if (SetFilePointer(f, off, NULL, FILE_BEGIN) == INVALID_SET_FILE_POINTER || !WriteFile(f, &nd, 2, &n, NULL) ||
            n != 2) {
            WXR_OUT("  [wxr]  could not clear the AppContainer flag of %s (error %lu)\n", exe, GetLastError());
            CloseHandle(f);
            return 0;
        }
        WXR_OUT("  [wxr]  AppContainer flag cleared in %s (DllCharacteristics 0x%04X -> 0x%04X)\n", exe, dc, nd);
    }
    CloseHandle(f);
    return 1;
}
/* Windows 8.1 also refuses to load a DLL marked AppContainer into a process that is not in one (LoadLibrary fails
   with ERROR_NOT_APPCONTAINER, 4250: WinUI 2's Microsoft.UI.Xaml.dll under the Store). Every .exe/.dll of every
   package in <root>\WindowsApps gets the flag cleared once; a marker file (.wxr-noac) in the package folder records
   that the package is done. A file in use is left for the next start (no marker). */
static int wxr_noac_dir(const char *dir, int *nclr)
{
    char pat[MAX_PATH], p[MAX_PATH];
    WIN32_FIND_DATAA fd;
    HANDLE h;
    int ok = 1;
    _snprintf(pat, MAX_PATH, "%s\\*", dir);
    pat[MAX_PATH - 1] = 0;
    if ((h = FindFirstFileA(pat, &fd)) == INVALID_HANDLE_VALUE) {
        return 1;
    }
    do {
        size_t n = strlen(fd.cFileName);
        if (!strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, "..")) {
            continue;
        }
        _snprintf(p, MAX_PATH, "%s\\%s", dir, fd.cFileName);
        p[MAX_PATH - 1] = 0;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
                ok &= wxr_noac_dir(p, nclr);
            }
        } else if (n > 4 && (!_stricmp(fd.cFileName + n - 4, ".dll") || !_stricmp(fd.cFileName + n - 4, ".exe"))) {
            HANDLE f = CreateFileA(p, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
            IMAGE_DOS_HEADER dos;
            WORD dc = 0;
            DWORD rd;
            int flagged = 0;
            if (f != INVALID_HANDLE_VALUE) {
                flagged = ReadFile(f, &dos, sizeof dos, &rd, NULL) && rd == sizeof dos && dos.e_magic == IMAGE_DOS_SIGNATURE &&
                          SetFilePointer(f, dos.e_lfanew + 4 + 20 + 70, NULL, FILE_BEGIN) != INVALID_SET_FILE_POINTER &&
                          ReadFile(f, &dc, 2, &rd, NULL) && rd == 2 && (dc & 0x1000);
                CloseHandle(f);
            }
            if (flagged) {
                if (wxr_clear_appcontainer(p)) {
                    ++*nclr;
                } else {
                    ok = 0;
                }
            }
        }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    return ok;
}
static void wxr_noac_packages(const char *root)
{
    char pat[MAX_PATH], dir[MAX_PATH], mk[MAX_PATH];
    WIN32_FIND_DATAA fd;
    HANDLE h;
    _snprintf(pat, MAX_PATH, "%s\\WindowsApps\\*", root);
    pat[MAX_PATH - 1] = 0;
    if ((h = FindFirstFileA(pat, &fd)) == INVALID_HANDLE_VALUE) {
        return;
    }
    do {
        int n = 0;
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == '.') {
            continue;
        }
        _snprintf(dir, MAX_PATH, "%s\\WindowsApps\\%s", root, fd.cFileName);
        dir[MAX_PATH - 1] = 0;
        _snprintf(mk, MAX_PATH, "%s\\.wxr-noac", dir);
        mk[MAX_PATH - 1] = 0;
        if (GetFileAttributesA(mk) != INVALID_FILE_ATTRIBUTES) {
            continue;
        }
        if (wxr_noac_dir(dir, &n)) {
            HANDLE f = CreateFileA(mk, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_HIDDEN, NULL);
            if (f != INVALID_HANDLE_VALUE) {
                CloseHandle(f);
            }
        }
        if (n) {
            WXR_OUT("  [wxr]  %s: AppContainer flag cleared in %d file(s)\n", fd.cFileName, n);
        }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}
/* starts exe (suspended, layer injected, resumed). Returns the process id or 0; err gets a message. */
static DWORD wxr_start_exe(const char *root, const char *exe, const char *args, int debug, PROCESS_INFORMATION *pio,
                           char *err, int ecap)
{
    char cmd[4096], dir[MAX_PATH], *s;
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    char prof[64];
    int ssm = wxr_ss_for_exe(exe, prof, sizeof prof);
    if (!ssm) {
        _snprintf(err, ecap,
                  "the launcher does not run under Second System, so %s would not either (start it through wxr.exe, "
                  "or set WXR_NO_SS=1 to run without Second System)",
                  exe);
        return 0;
    }
    if (ssm == 2) {
        WXR_OUT("  [wxr]  Second System profile for the app: %s\n", prof);
    } else {
        WXR_OUT("  [wxr]  the app runs without Second System (%s)\n", prof[0] ? "its profile is Passive" : "WXR_NO_SS=1");
    }
    if (!wxr_env(root)) {
        _snprintf(err, ecap, "the WXR layer is not installed in %s\\Layer", root);
        return 0;
    }
    wxr_noac_packages(root);
    if (!wxr_clear_appcontainer(exe)) {
        _snprintf(err, ecap,
                  "%s is marked AppContainer, which Windows 8.1 only starts inside an app container, and WXR could not "
                  "clear the flag (is the file in use or read-only?)",
                  exe);
        return 0;
    }
    _snprintf(cmd, sizeof cmd, "\"%s\"%s%s", exe, args && *args ? " " : "", args ? args : "");
    cmd[sizeof cmd - 1] = 0;
    lstrcpynA(dir, exe, MAX_PATH);
    if ((s = strrchr(dir, '\\'))) {
        *s = 0;
    }
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    /* debug: not created as a debuggee (DEBUG_ONLY_THIS_PROCESS): Second System's ntdll wrapper finishes setting up
       the new process inside CreateProcess, and the debuggee's first event waited for a debugger loop that had not
       started (wxrrun hung). The debugger attaches after the process runs (below). */
    if (!CreateProcessA(NULL, cmd, NULL, NULL, FALSE, CREATE_SUSPENDED,
                        NULL,
                        dir, &si, &pi)) {
        _snprintf(err, ecap, "CreateProcess(%s) failed, error %lu", exe, GetLastError());
        return 0;
    }
    if (!wxr_inject(pi.hProcess, "wxrsys.dll")) {
        TerminateProcess(pi.hProcess, 1);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        _snprintf(err, ecap, "could not attach the layer to %s", exe);
        return 0;
    }
    ResumeThread(pi.hThread);
    if (debug) {
        if (DebugActiveProcess(pi.dwProcessId)) {
            DebugSetProcessKillOnExit(TRUE);
            WXR_OUT("  [wxr]  debugger attached to pid %lu\n", pi.dwProcessId);
        } else {
            WXR_OUT("  [wxr]  could not attach the debugger (error %lu): the app runs undebugged\n", GetLastError());
        }
    }
    if (pio) {
        *pio = pi;
    } else {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    return pi.dwProcessId;
}
/* AUMID -> exe path and the -ServerName argument. Highest registered version of the family wins. */
static int wxr_resolve_aumid(const char *root, const char *aumid, char *exe, char *server, char *err, int ecap)
{
    char fam[200], app[100], user[128] = "", regf[MAX_PATH], keys[32768], *k, best[300] = "", bestv[64] = "";
    DWORD un = sizeof user;
    const char *bang = strchr(aumid, '!');
    if (!bang || bang - aumid >= (int)sizeof fam) {
        _snprintf(err, ecap, "'%s' is not an AUMID (PackageFamilyName!AppId)", aumid);
        return 0;
    }
    memcpy(fam, aumid, bang - aumid);
    fam[bang - aumid] = 0;
    lstrcpynA(app, bang + 1, sizeof app);
    GetUserNameA(user, &un);
    _snprintf(regf, MAX_PATH, "%s\\Users\\%s\\packages.ini", root, user);
    if (!GetPrivateProfileStringA("registered", NULL, "", keys, sizeof keys, regf)) {
        _snprintf(err, ecap, "no packages registered for %s (%s)", user, regf);
        return 0;
    }
    /* Name_Version_Arch_ResourceId_PublisherId; family = Name_PublisherId */
    for (k = keys; *k; k += strlen(k) + 1) {
        char nm[200], ver[64], arch[32], rid[64], pid[32], f2[300], rec[MAX_PATH], is[16];
        if (sscanf(k, "%199[^_]_%63[^_]_%31[^_]_%63[^_]_%31s", nm, ver, arch, rid, pid) < 4) {
            if (sscanf(k, "%199[^_]_%63[^_]_%31[^_]__%31s", nm, ver, arch, pid) != 4) {
                continue;
            }
            rid[0] = 0;
        }
        _snprintf(f2, sizeof f2, "%s_%s", nm, pid);
        if (_stricmp(f2, fam)) {
            continue;
        }
        _snprintf(rec, MAX_PATH, "%s\\ProgramData\\Packages\\%s.ini", root, k);
        GetPrivateProfileStringA("package", "IsResourcePackage", "", is, sizeof is, rec);
        if (!_stricmp(is, "True")) {
            continue;
        }
        GetPrivateProfileStringA("package", "IsFramework", "", is, sizeof is, rec);
        if (!_stricmp(is, "True")) {
            continue;
        }
        {
            int a[4] = {0}, b[4] = {0}, j, newer = !best[0];
            sscanf(ver, "%d.%d.%d.%d", &a[0], &a[1], &a[2], &a[3]);
            sscanf(bestv, "%d.%d.%d.%d", &b[0], &b[1], &b[2], &b[3]);
            for (j = 0; j < 4 && !newer; j++) {
                if (a[j] != b[j]) {
                    newer = a[j] > b[j];
                    break;
                }
            }
            if (newer) {
                lstrcpynA(best, k, sizeof best);
                lstrcpynA(bestv, ver, sizeof bestv);
            }
        }
    }
    if (!best[0]) {
        _snprintf(err, ecap, "package family %s is not registered for %s", fam, user);
        return 0;
    }
    {
        char rec[MAX_PATH], loc[MAX_PATH], ent[400], *bar;
        int fulltrust = 0;
        _snprintf(rec, MAX_PATH, "%s\\ProgramData\\Packages\\%s.ini", root, best);
        GetPrivateProfileStringA("package", "InstallLocation", "", loc, sizeof loc, rec);
        if (!GetPrivateProfileStringA("applications", app, "", ent, sizeof ent, rec)) {
            _snprintf(err, ecap, "%s has no application '%s'", best, app);
            return 0;
        }
        if ((bar = strchr(ent, '|'))) {
            fulltrust = !_stricmp(bar + 1, "Windows.FullTrustApplication");
            *bar = 0;
        }
        if (!ent[0]) {
            _snprintf(err, ecap, "%s!%s has no executable (not supported yet)", best, app);
            return 0;
        }
        _snprintf(exe, MAX_PATH, "%s\\%s", loc, ent);
        /* GDK titles: the Application is GameLaunchHelper.exe, which needs the Win10 game-filter driver (gameflt) and exits with
         ERROR_NOT_SUPPORTED. Their content is already loose on disk, so start the game's own executable instead: the first
         <Executable Name="..."> of MicrosoftGame.config (Minecraft for Windows: Minecraft.Windows.exe). */
        if (!_stricmp(ent, "GameLaunchHelper.exe")) {
            char cfg[MAX_PATH], buf[16384], *p, *q;
            DWORD got = 0;
            HANDLE f;
            _snprintf(cfg, MAX_PATH, "%s\\MicrosoftGame.config", loc);
            f = CreateFileA(cfg, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
            if (f != INVALID_HANDLE_VALUE) {
                ReadFile(f, buf, sizeof buf - 1, &got, NULL);
                CloseHandle(f);
                buf[got] = 0;
                if ((p = strstr(buf, "<Executable ")) && (p = strstr(p, "Name=\"")) && (q = strchr(p += 6, '"')) &&
                    q - p > 0 && q - p < 200) {
                    *q = 0;
                    _snprintf(exe, MAX_PATH, "%s\\%s", loc, p);
                }
            }
        }
        /* Win10 passes the app's registered WinRT server name; ours is made up the same shape (wxrshell accepts
           any). Only to UWP (CoreApplication) entry points: a full-trust desktop app gets its plain command line -
           Notepad 11 took the switch for a file to open ("The system cannot find the path specified" on every
           start). */
        if (fulltrust) {
            server[0] = 0;
        } else {
            _snprintf(server, 200, "-ServerName:%s.AppXwxr%.24s.mca", app, fam);
        }
    }
    return 1;
}
