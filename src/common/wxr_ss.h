/* wxr_ss.h - Second System (Legacy Software Corporation) integration for WXR on Windows 8.1 x64. Header-only, ANSI.
   Replaces what VxKex did on Windows 7: WXR's broker (wxrsvc.exe) and the apps it starts run under Second System,
   which reports Windows 10 to them and supplies the newer kernel32/ntdll functions through its wrapper DLLs.

   How Second System works (manual, "Technical Information"):
   - SecondSystem.exe <profile> <exe> [args] creates the process suspended and injects its ntdll wrapper (ntdlx.dll).
   - A process running under Second System hands it on to the processes it creates: the child gets the profile
     recorded for its exact path in HKCU\Software\LSC\SecondSystem (value name = exe path, data = profile name), else
     the DefaultProfile value of that key, else "DefaultConfig". "Passive" = not applied.
   - A profile X is the keys X_Config (version numbers) and X_Modulex64 / X_Modulex86 (module substitutions).
   WXR uses its own profile "WXR" (written by wxrsetup register): Windows 10 22H2 version numbers and only Second
   System's core wrappers (ntdll, kernel32, advapi32, ...). The DirectX / DirectWrite / CoreMessaging / combase / user32
   / shell32 substitutes of DefaultConfig are left out: WXR's loader layer binds the image's own Windows 10 copies of
   those or shims them itself, and two shims on one module would fight. */
#ifndef WXR_SS_H
#define WXR_SS_H
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define WXR_SS_PROFILE "WXR"
#define WXR_SS_KEY     "Software\\LSC\\SecondSystem"
#define WXR_SS_ENV     "WXR_SS_CHILD" /* set before a relaunch through SecondSystem.exe: never relaunch twice */
#define WXR_SS_ARGSENV "WXR_SS_ARGS"  /* the relaunched process's arguments, in case SecondSystem.exe drops them */
#define WXR_SS_HIDEENV "WXR_SS_HIDE"  /* the relaunched console process drops its console (the broker runs unseen) */

/* this process runs under Second System (its ntdll wrapper is loaded) */
static int ss_active(void)
{
    return GetModuleHandleA("ntdlx.dll") || GetModuleHandleA("p_ntb.dll") || GetModuleHandleA("pwrs_k32.dll") ||
           GetModuleHandleA("pwrb_k32.dll");
}
/* the real Windows version from KUSER_SHARED_DATA (Second System spoofs RtlGetVersion / GetVersionEx, not this) */
static void ss_real_version(DWORD *major, DWORD *minor)
{
    const volatile BYTE *ksd = (const volatile BYTE *)(ULONG_PTR)0x7FFE0000;
    *major = *(const volatile DWORD *)(ksd + 0x26C);
    *minor = *(const volatile DWORD *)(ksd + 0x270);
}
static int ss_reg_str(HKEY root, const char *key, const char *name, char *out, DWORD cap)
{
    HKEY k;
    DWORD t = 0, n = cap - 1;
    LONG r;
    out[0] = 0;
    if (RegOpenKeyExA(root, key, 0, KEY_READ, &k)) {
        return 0;
    }
    r = RegQueryValueExA(k, name, NULL, &t, (BYTE *)out, &n);
    RegCloseKey(k);
    if (r || (t != REG_SZ && t != REG_EXPAND_SZ)) {
        out[0] = 0;
        return 0;
    }
    out[n < cap ? n : cap - 1] = 0;
    return out[0] != 0;
}
/* full path of SecondSystem.exe (installed per user: HKCU\Software\LSC\SecondSystem\SecondSystemExec) */
static int ss_exec_path(char *out, DWORD cap)
{
    if (!ss_reg_str(HKEY_CURRENT_USER, WXR_SS_KEY, "SecondSystemExec", out, cap)) {
        char dir[MAX_PATH];
        if (!ss_reg_str(HKEY_CURRENT_USER, WXR_SS_KEY, "SecondSystemPath", dir, sizeof dir)) {
            return 0;
        }
        _snprintf(out, cap, "%s\\SecondSystem.exe", dir);
        out[cap - 1] = 0;
    }
    return GetFileAttributesA(out) != INVALID_FILE_ATTRIBUTES;
}
/* the profile recorded for an exe ("" when none) */
static int ss_profile_of(const char *exe, char *out, DWORD cap)
{
    return ss_reg_str(HKEY_CURRENT_USER, WXR_SS_KEY, exe, out, cap);
}
static int ss_set_profile(const char *exe, const char *profile)
{
    HKEY k;
    LONG r;
    if (RegCreateKeyExA(HKEY_CURRENT_USER, WXR_SS_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL)) {
        return 0;
    }
    r = RegSetValueExA(k, exe, 0, REG_SZ, (const BYTE *)profile, (DWORD)strlen(profile) + 1);
    RegCloseKey(k);
    return r == ERROR_SUCCESS;
}
/* the WXR profile exists (wxrsetup register wrote WXR_Config / WXR_Modulex64) */
static int ss_wxr_profile_exists(void)
{
    HKEY k;
    if (RegOpenKeyExA(HKEY_CURRENT_USER, WXR_SS_KEY "\\" WXR_SS_PROFILE "_Modulex64", 0, KEY_READ, &k)) {
        return 0;
    }
    RegCloseKey(k);
    return 1;
}
/* the profile a WXR process should get: WXR when setup wrote it, else Second System's DefaultConfig */
static const char *ss_wxr_profile(void)
{
    return ss_wxr_profile_exists() ? WXR_SS_PROFILE : "DefaultConfig";
}
/* An exe WXR starts gets the WXR profile unless the user chose one for it (ssutil / "Second System Config"); an exe
   set to Passive keeps running without Second System. Returns the profile it will run with. */
static const char *ss_prepare_exe(const char *exe, char *prof, DWORD cap)
{
    if (!ss_profile_of(exe, prof, cap)) {
        lstrcpynA(prof, ss_wxr_profile(), cap);
        ss_set_profile(exe, prof);
    }
    return prof;
}
/* Starts exe through SecondSystem.exe with a profile. args: the command-line tail (may be NULL). The child gets
   WXR_SS_CHILD=1 and WXR_SS_ARGS=<args> in its environment. With wait, a job collects SecondSystem.exe and the process
   it starts, the call returns when all of them have ended and *code gets the exit code of the first process
   SecondSystem.exe started (the relaunched exe; its own children end up in the job too). hide: the process starts with its window hidden (SecondSystem.exe passes its STARTUPINFO on) and
   drops its console in ss_child_cleanup. Returns 1 when SecondSystem.exe started. */
static int ss_launch(const char *profile, const char *exe, const char *args, DWORD flags, int wait, int hide,
                     DWORD *code)
{
    char ss[MAX_PATH], *cmd;
    size_t cap;
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    HANDLE job = NULL, port = NULL;
    if (!ss_exec_path(ss, sizeof ss)) {
        return 0;
    }
    cap = strlen(ss) + strlen(profile) + strlen(exe) + (args ? strlen(args) : 0) + 16;
    cmd = (char *)malloc(cap);
    if (!cmd) {
        return 0;
    }
    _snprintf(cmd, cap, "\"%s\" %s \"%s\"%s%s", ss, profile, exe, args && *args ? " " : "", args ? args : "");
    cmd[cap - 1] = 0;
    SetEnvironmentVariableA(WXR_SS_ENV, "1");
    SetEnvironmentVariableA(WXR_SS_ARGSENV, args ? args : "");
    SetEnvironmentVariableA(WXR_SS_HIDEENV, hide ? "1" : NULL);
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    if (hide) {
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
    }
    if (wait) {
        JOBOBJECT_ASSOCIATE_COMPLETION_PORT acp;
        job = CreateJobObjectA(NULL, NULL);
        port = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, 1);
        acp.CompletionKey = job;
        acp.CompletionPort = port;
        if (!job || !port ||
            !SetInformationJobObject(job, JobObjectAssociateCompletionPortInformation, &acp, sizeof acp)) {
            wait = 0;
        }
    }
    if (!CreateProcessA(NULL, cmd, NULL, NULL, FALSE, flags | (wait ? CREATE_SUSPENDED : 0), NULL, NULL, &si, &pi)) {
        free(cmd);
        SetEnvironmentVariableA(WXR_SS_ENV, NULL);
        SetEnvironmentVariableA(WXR_SS_ARGSENV, NULL);
        SetEnvironmentVariableA(WXR_SS_HIDEENV, NULL);
        if (job) {
            CloseHandle(job);
        }
        if (port) {
            CloseHandle(port);
        }
        return 0;
    }
    free(cmd);
    SetEnvironmentVariableA(WXR_SS_ENV, NULL);
    SetEnvironmentVariableA(WXR_SS_ARGSENV, NULL);
    SetEnvironmentVariableA(WXR_SS_HIDEENV, NULL);
    if (wait) {
        DWORD msg, last = 0, ec = 0;
        ULONG_PTR key;
        LPOVERLAPPED ov;
        HANDLE watched = NULL;
        AssignProcessToJobObject(job, pi.hProcess);
        ResumeThread(pi.hThread);
        while (GetQueuedCompletionStatus(port, &msg, &key, &ov, INFINITE)) {
            DWORD pid = (DWORD)(ULONG_PTR)ov;
            if (key != (ULONG_PTR)job) {
                continue;
            }
            if (msg == JOB_OBJECT_MSG_NEW_PROCESS && pid != pi.dwProcessId && !watched) {
                watched = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
                last = pid;
            } else if (msg == JOB_OBJECT_MSG_ACTIVE_PROCESS_ZERO) {
                break;
            }
        }
        if (watched) {
            GetExitCodeProcess(watched, &ec);
            CloseHandle(watched);
        } else {
            GetExitCodeProcess(pi.hProcess, &ec);
        }
        (void)last;
        if (code) {
            *code = ec;
        }
        CloseHandle(job);
        CloseHandle(port);
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 1;
}
/* In a process relaunched by ss_launch whose arguments SecondSystem.exe did not pass on: rebuild argc/argv from
   WXR_SS_ARGS. Call first thing in main. */
static void ss_args_fallback(int *argc, char ***argv)
{
    static char buf[4096], *av[64];
    char *p, *q;
    int n = 0;
    if (*argc > 1 || !GetEnvironmentVariableA(WXR_SS_ENV, buf, 4) ||
        !GetEnvironmentVariableA(WXR_SS_ARGSENV, buf, sizeof buf) || !buf[0]) {
        return;
    }
    av[n++] = (*argv)[0];
    for (p = buf; *p && n < 63;) {
        while (*p == ' ' || *p == '\t') {
            p++;
        }
        if (!*p) {
            break;
        }
        if (*p == '"') {
            q = ++p;
            while (*q && *q != '"') {
                q++;
            }
        } else {
            q = p;
            while (*q && *q != ' ' && *q != '\t') {
                q++;
            }
        }
        av[n++] = p;
        p = *q ? q + 1 : q;
        *q = 0;
    }
    av[n] = NULL;
    *argc = n;
    *argv = av;
}
/* the command-line tail of this process (everything after argv[0]) */
static const char *ss_cmdline_tail(void)
{
    const char *c = GetCommandLineA();
    if (*c == '"') {
        c = strchr(c + 1, '"');
        c = c ? c + 1 : "";
    } else {
        while (*c && *c != ' ' && *c != '\t') {
            c++;
        }
    }
    while (*c == ' ' || *c == '\t') {
        c++;
    }
    return c;
}
/* When this process is not under Second System but it is installed: start this exe again through it (once) with the
   WXR profile. Returns -1 when nothing was done (go on here), else the relaunch happened and the caller exits with
   the returned code (with wait: the relaunched process's exit code). */
static int ss_relaunch_self(int wait, int hide)
{
    char self[MAX_PATH], ss[MAX_PATH], prof[64];
    DWORD code = 0;
    if (ss_active() || GetEnvironmentVariableA(WXR_SS_ENV, prof, sizeof prof)) {
        return -1;
    }
    if (!GetModuleFileNameA(NULL, self, MAX_PATH) || !ss_exec_path(ss, sizeof ss)) {
        return -1; /* Second System is not installed: run as we are */
    }
    ss_prepare_exe(self, prof, sizeof prof);
    if (!_stricmp(prof, "Passive")) {
        return -1; /* the user turned Second System off for this exe */
    }
    if (!ss_launch(prof, self, ss_cmdline_tail(), 0, wait, hide, &code)) {
        return -1;
    }
    return wait ? (int)code : 0;
}
/* after ss_args_fallback and ss_relaunch_self: the relaunch markers are not passed on to the processes this one
   starts (an app started by the broker must not take the broker's arguments) */
static void ss_child_cleanup(void)
{
    char h[4];
    if (GetEnvironmentVariableA(WXR_SS_HIDEENV, h, sizeof h) && h[0] == '1') {
        FreeConsole(); /* started by SecondSystem.exe (a GUI program): it got a console of its own, hidden */
    }
    SetEnvironmentVariableA(WXR_SS_ENV, NULL);
    SetEnvironmentVariableA(WXR_SS_ARGSENV, NULL);
    SetEnvironmentVariableA(WXR_SS_HIDEENV, NULL);
}
#endif
