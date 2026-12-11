/* wxrinet.inc - WinINet: options and header flags Win7 rejects. Included by wxrsys.c. InternetSetOptionW (forced for
   WXR modules): Win7's WinINet (IE11) rejects options added in Win10 with ERROR_INVALID_PARAMETER /
   ERROR_INTERNET_INVALID_OPTION. Windows.Web.Http sets INTERNET_OPTION_ENABLE_HTTP_PROTOCOL (148, HTTP/2) on every
   new session and gave up on the failure - every Store request ended before a connection. Win10-only options are
   accepted and dropped (the request runs over HTTP/1.1); any other failure is logged and returned unchanged. */
__declspec(dllexport) BOOL WINAPI InternetSetOptionW(void *h, DWORD opt, void *buf, DWORD len)
{
    typedef BOOL(WINAPI * F)(void *, DWORD, void *, DWORD);
    static F f;
    BOOL ok;
    DWORD e;
    if (!f) {
        HMODULE m = LoadLibraryW(L"wininet.dll");
        f = m ? (F)GetProcAddress(m, "InternetSetOptionW") : NULL;
    }
    if (!f) {
        SetLastError(ERROR_PROC_NOT_FOUND);
        return FALSE;
    }
    ok = f(h, opt, buf, len);
    if (ok) {
        return TRUE;
    }
    e = GetLastError();
    if ((e == ERROR_INVALID_PARAMETER || e == 12009 /* ERROR_INTERNET_INVALID_OPTION */) &&
        (opt == 148 /* ENABLE_HTTP_PROTOCOL */ || opt == 149 /* HTTP_DECODING? */ || opt >= 150)) {
        static LONG n;
        if (InterlockedIncrement(&n) <= 20) {
            slog("[inet] InternetSetOptionW(option %lu) not on Win7 (error %lu): accepted and ignored", opt, e);
        }
        SetLastError(0);
        return TRUE;
    }
    {
        static LONG n;
        if (InterlockedIncrement(&n) <= 20) {
            slog("[inet] InternetSetOptionW(option %lu, len %lu) failed %lu", opt, len, e);
        }
    }
    SetLastError(e);
    return FALSE;
}
/* HttpAddRequestHeadersA/W (forced for WXR modules): HTTP_ADDREQ_FLAG_ALLOW_EMPTY_VALUES (0x04000000) is Win10's;
   Win7's WinINet refuses the whole call with ERROR_INVALID_PARAMETER (Windows.Web.Http adds every request's headers
   with it). Retried without it. */
#define INET_ADDREQ_W10 0x04000000u
/* Accept-Encoding: Win10's Windows.Web.Http asks for "br" (Brotli), which Windows 7/8.1's WinINet cannot decode: the
   server then answers Brotli, the body reached the Store undecoded and every storeedge page came back as "null data"
   ("Brak szukanego produktu"). The header is rewritten to the encodings this WinINet decodes. */
static char *inet_fix_ae(const char *hd, DWORD len)
{
    DWORD L = (len == (DWORD)-1) ? (DWORD)lstrlenA(hd) : len, i = 0, o = 0;
    char *c;
    int hit = 0;
    for (i = 0; i + 16 <= L; i++) {
        if (!_strnicmp(hd + i, "accept-encoding:", 16)) {
            DWORD j;
            /* only a header asking for br (the rewritten one does not, so this cannot recurse) */
            for (j = i + 16; j + 1 < L && hd[j] != '\n'; j++) {
                if ((hd[j] == 'b' || hd[j] == 'B') && (hd[j + 1] == 'r' || hd[j + 1] == 'R')) {
                    hit = 1;
                }
            }
            break;
        }
    }
    if (!hit || !(c = (char *)malloc(L + 64))) {
        return NULL;
    }
    i = 0;
    while (i < L) {
        DWORD s = i;
        while (i < L && hd[i] != '\n') {
            i++;
        }
        if (i < L) {
            i++;
        }
        if (i - s >= 16 && !_strnicmp(hd + s, "accept-encoding:", 16)) {
            static LONG n;
            const char *nl = "Accept-Encoding: gzip, deflate\r\n";
            if (InterlockedIncrement(&n) <= 3) {
                char b[160];
                DWORD k, m = i - s < 159 ? i - s : 159;
                for (k = 0; k < m; k++) {
                    b[k] = (hd[s + k] == '\r' || hd[s + k] == '\n') ? ' ' : hd[s + k];
                }
                b[k] = 0;
                slog("[inet] request header '%s' -> 'Accept-Encoding: gzip, deflate'", b);
            }
            memcpy(c + o, nl, strlen(nl));
            o += (DWORD)strlen(nl);
            continue;
        }
        memcpy(c + o, hd + s, i - s);
        o += i - s;
    }
    c[o] = 0;
    return c;
}
__declspec(dllexport) BOOL WINAPI HttpAddRequestHeadersA(void *h, const char *hd, DWORD len, DWORD mods)
{
    typedef BOOL(WINAPI * F)(void *, const char *, DWORD, DWORD);
    static F f;
    BOOL ok;
    if (!f) {
        HMODULE m = LoadLibraryW(L"wininet.dll");
        f = m ? (F)GetProcAddress(m, "HttpAddRequestHeadersA") : NULL;
    }
    if (!f) {
        SetLastError(ERROR_PROC_NOT_FOUND);
        return FALSE;
    }
    if (hd) {
        static volatile LONG nh;
        if (InterlockedIncrement(&nh) <= 60) {
            char b[2400];
            DWORD L = (len == (DWORD)-1) ? (DWORD)lstrlenA(hd) : len, k, o = 0, ls = 0;
            int cut = 0;
            for (k = 0; k < L && o < 2380; k++) {
                char ch = hd[k];
                if (ch == '\n') {
                    ls = o + 1;
                    cut = 0;
                }
                /* token values (Authorization, tickets) and the long flight lists: start only */
                if (!cut && o - ls == 0 && (!_strnicmp(hd + k, "authorization:", 14) || !_strnicmp(hd + k, "x-ms-", 5) ||
                                            !_strnicmp(hd + k, "ms-", 3) || !_strnicmp(hd + k, "usersegments:", 13) ||
                                            !_strnicmp(hd + k, "x-segment", 9))) {
                    cut = 1;
                }
                if (cut && o - ls > 40 && ch != '\n' && ch != '\r') {
                    if (o - ls == 41) {
                        b[o++] = '.';
                        b[o++] = '.';
                    }
                    continue;
                }
                b[o++] = (ch == '\r') ? ' ' : (ch == '\n') ? '|' : ch;
            }
            b[o] = 0;
            slog("[hdr] %s", b);
        }
    }
    {
        char *fx = hd ? inet_fix_ae(hd, len) : NULL;
        if (fx) {
            BOOL r2 = HttpAddRequestHeadersA(h, fx, (DWORD)-1, mods);
            DWORD e2 = GetLastError();
            free(fx);
            SetLastError(e2);
            return r2;
        }
    }
    ok = f(h, hd, len, mods);
    if (!ok && (mods & INET_ADDREQ_W10) && GetLastError() == ERROR_INVALID_PARAMETER) {
        /* without the flag Win7 still refuses a block holding an empty-valued header ("OSContentId:"): those lines
           are dropped */
        DWORD L = (len == (DWORD)-1) ? (DWORD)lstrlenA(hd) : len, i = 0, o = 0, dropped = 0;
        char *c = (char *)malloc(L + 1);
        /* line [s, e2) without its \n */
        if (c) {
            while (i < L) {
                DWORD s = i, e2, k;
                while (i < L && hd[i] != '\n') {
                    i++;
                }
                e2 = i;
                if (i < L) {
                    i++;
                }
                {
                    DWORD ve = e2;
                    const char *colon;
                    while (ve > s && (hd[ve - 1] == '\r' || hd[ve - 1] == ' ' || hd[ve - 1] == '\t')) {
                        ve--;
                    }
                    colon = (const char *)memchr(hd + s, ':', ve - s);
                    if (ve > s && colon && colon == hd + ve - 1) {
                        dropped++;
                        continue;
                    }
                }
                for (k = s; k < i; k++) {
                    c[o++] = hd[k];
                }
            }
            c[o] = 0;
            ok = f(h, c, o, mods & ~INET_ADDREQ_W10);
            {
                DWORD e3 = GetLastError();
                static LONG nd;
                if (dropped && InterlockedIncrement(&nd) <= 5) {
                    slog("[inet] HttpAddRequestHeadersA: %lu empty-valued header(s) dropped -> %d", dropped, ok);
                }
                free(c);
                SetLastError(e3);
            }
        }
    }
    if (!ok) {
        DWORD e = GetLastError();
        static LONG n;
        if (InterlockedIncrement(&n) <= 20) {
            char b[600];
            DWORD k, L = len == (DWORD)-1 ? (DWORD)lstrlenA(hd) : len;
            for (k = 0; k < L && k < 599; k++) {
                b[k] = (hd[k] == '\r') ? '|' : (hd[k] == '\n') ? '~' : hd[k];
            }
            b[k] = 0;
            slog("[inet] HttpAddRequestHeadersA(mods 0x%lx, len %lu) failed %lu: %s", mods, len, e, b);
        }
        SetLastError(e);
    }
    return ok;
}
__declspec(dllexport) BOOL WINAPI HttpAddRequestHeadersW(void *h, const WCHAR *hd, DWORD len, DWORD mods)
{
    typedef BOOL(WINAPI * F)(void *, const WCHAR *, DWORD, DWORD);
    static F f;
    BOOL ok;
    if (!f) {
        HMODULE m = LoadLibraryW(L"wininet.dll");
        f = m ? (F)GetProcAddress(m, "HttpAddRequestHeadersW") : NULL;
    }
    if (!f) {
        SetLastError(ERROR_PROC_NOT_FOUND);
        return FALSE;
    }
    if (hd) {
        /* same Accept-Encoding rewrite as the A version */
        DWORD L = (len == (DWORD)-1) ? (DWORD)lstrlenW(hd) : len;
        char *a = (char *)malloc(L * 3 + 1), *fx;
        if (a) {
            int n = WideCharToMultiByte(CP_UTF8, 0, hd, (int)L, a, (int)(L * 3), NULL, NULL);
            a[n > 0 ? n : 0] = 0;
            fx = inet_fix_ae(a, (DWORD)-1);
            free(a);
            if (fx) {
                BOOL r2 = HttpAddRequestHeadersA(h, fx, (DWORD)-1, mods);
                DWORD e2 = GetLastError();
                free(fx);
                SetLastError(e2);
                return r2;
            }
        }
    }
    ok = f(h, hd, len, mods);
    if (!ok && (mods & INET_ADDREQ_W10) && GetLastError() == ERROR_INVALID_PARAMETER) {
        ok = f(h, hd, len, mods & ~INET_ADDREQ_W10);
    }
    if (!ok) {
        DWORD e = GetLastError();
        static LONG n;
        if (InterlockedIncrement(&n) <= 20) {
            slog("[inet] HttpAddRequestHeadersW(mods 0x%lx) failed %lu", mods, e);
        }
        SetLastError(e);
    }
    return ok;
}

/* ---- diagnostics: what the server answered. HttpQueryInfoA/W (forced): the HTTP status of each answered request,
   with its URL (non-200 always, the first 40 200s). InternetSetStatusCallback(A/W) (forced): the app's callback is
   wrapped so that an asynchronous request that ends in an error (INTERNET_STATUS_REQUEST_COMPLETE with dwError) is
   logged with its WinINet error (12029 cannot connect, 12157/12175 TLS, 12002 timeout, 12007 name not resolved...). */
static void inet_url(void *h, char *buf, DWORD cap)
{
    typedef BOOL(WINAPI * Q)(void *, DWORD, void *, DWORD *);
    static Q q;
    WCHAR w[300];
    DWORD n = sizeof w - 2;
    buf[0] = 0;
    if (!q) {
        HMODULE m = LoadLibraryW(L"wininet.dll");
        q = m ? (Q)GetProcAddress(m, "InternetQueryOptionW") : NULL;
    }
    if (q && q(h, 34 /* INTERNET_OPTION_URL */, w, &n)) {
        w[299] = 0;
        WideCharToMultiByte(CP_UTF8, 0, w, -1, buf, cap, NULL, NULL);
        buf[cap - 1] = 0;
    }
}
static void inet_status(void *h, DWORD level, void *buf, DWORD *len, int wide)
{
    DWORD code = 0;
    static LONG n200, nother;
    char url[400];
    if ((level & 0xFFFF) != 19 /* HTTP_QUERY_STATUS_CODE */ || !buf) {
        return;
    }
    if (level & 0x20000000 /* HTTP_QUERY_FLAG_NUMBER */) {
        code = *(DWORD *)buf;
    } else if (wide) {
        code = (DWORD)wcstoul((const WCHAR *)buf, NULL, 10);
    } else {
        code = (DWORD)strtoul((const char *)buf, NULL, 10);
    }
    (void)len;
    if (code == 200 ? InterlockedIncrement(&n200) > 40 : InterlockedIncrement(&nother) > 300) {
        return;
    }
    inet_url(h, url, sizeof url);
    {
        typedef BOOL(WINAPI * Q)(void *, DWORD, void *, DWORD *, DWORD *);
        static Q q;
        char ce[64] = "", cl[32] = "";
        DWORD n1 = sizeof ce - 1, n2 = sizeof cl - 1;
        if (!q) {
            q = (Q)GetProcAddress(LoadLibraryW(L"wininet.dll"), "HttpQueryInfoA");
        }
        if (q) {
            q(h, 29 /* CONTENT_ENCODING */, ce, &n1, NULL);
            q(h, 5 /* CONTENT_LENGTH */, cl, &n2, NULL);
        }
        slog("[http] %lu %s%s%s%s%s", code, url, ce[0] ? " enc=" : "", ce, cl[0] ? " len=" : "", cl);
    }
}
__declspec(dllexport) BOOL WINAPI HttpQueryInfoW(void *h, DWORD level, void *buf, DWORD *len, DWORD *idx)
{
    typedef BOOL(WINAPI * F)(void *, DWORD, void *, DWORD *, DWORD *);
    static F f;
    BOOL ok;
    if (!f) {
        HMODULE m = LoadLibraryW(L"wininet.dll");
        f = m ? (F)GetProcAddress(m, "HttpQueryInfoW") : NULL;
    }
    if (!f) {
        SetLastError(ERROR_PROC_NOT_FOUND);
        return FALSE;
    }
    ok = f(h, level, buf, len, idx);
    if (ok) {
        DWORD e = GetLastError();
        inet_status(h, level, buf, len, 1);
        SetLastError(e);
    }
    return ok;
}
__declspec(dllexport) BOOL WINAPI HttpQueryInfoA(void *h, DWORD level, void *buf, DWORD *len, DWORD *idx)
{
    typedef BOOL(WINAPI * F)(void *, DWORD, void *, DWORD *, DWORD *);
    static F f;
    BOOL ok;
    if (!f) {
        HMODULE m = LoadLibraryW(L"wininet.dll");
        f = m ? (F)GetProcAddress(m, "HttpQueryInfoA") : NULL;
    }
    if (!f) {
        SetLastError(ERROR_PROC_NOT_FOUND);
        return FALSE;
    }
    ok = f(h, level, buf, len, idx);
    if (ok) {
        DWORD e = GetLastError();
        inet_status(h, level, buf, len, 0);
        SetLastError(e);
    }
    return ok;
}

typedef void(CALLBACK *INET_CB)(void *, DWORD_PTR, DWORD, void *, DWORD);
#define INET_SLOTS 8
static INET_CB g_inet_cb[INET_SLOTS];
static void inet_cb_note(void *h, DWORD st, void *info)
{
    static LONG n;
    char url[400];
    if (st == 100 /* REQUEST_COMPLETE */ && info) {
        struct {
            DWORD_PTR result;
            DWORD error;
        } *ar = info;
        if (ar->error && InterlockedIncrement(&n) <= 300) {
            inet_url(h, url, sizeof url);
            slog("[http] request failed: WinINet error %lu %s", ar->error, url);
        }
    }
}
#define INET_SLOT(i)                                                                                                   \
    static void CALLBACK inet_cb##i(void *h, DWORD_PTR ctx, DWORD st, void *info, DWORD len)                           \
    {                                                                                                                  \
        inet_cb_note(h, st, info);                                                                                     \
        g_inet_cb[i](h, ctx, st, info, len);                                                                           \
    }
INET_SLOT(0)
INET_SLOT(1)
INET_SLOT(2)
INET_SLOT(3)
INET_SLOT(4)
INET_SLOT(5)
INET_SLOT(6)
INET_SLOT(7)
static const INET_CB g_inet_wrap[INET_SLOTS] = {inet_cb0, inet_cb1, inet_cb2, inet_cb3,
                                               inet_cb4, inet_cb5, inet_cb6, inet_cb7};
static INET_CB inet_set_cb(const char *fn, void *h, INET_CB cb)
{
    typedef INET_CB(WINAPI * F)(void *, INET_CB);
    HMODULE m = LoadLibraryW(L"wininet.dll");
    F f = m ? (F)GetProcAddress(m, fn) : NULL;
    INET_CB use = cb, prev;
    int i;
    if (!f) {
        SetLastError(ERROR_PROC_NOT_FOUND);
        return (INET_CB)(LONG_PTR)-1;
    }
    if (cb && cb != (INET_CB)(LONG_PTR)-1) {
        for (i = 0; i < INET_SLOTS; i++) {
            if (g_inet_cb[i] == cb ||
                (!g_inet_cb[i] && !InterlockedCompareExchangePointer((void **)&g_inet_cb[i], (void *)cb, NULL)) ||
                g_inet_cb[i] == cb) {
                use = g_inet_wrap[i];
                break;
            }
        }
    }
    prev = f(h, use);
    for (i = 0; i < INET_SLOTS; i++) {
        if (prev == g_inet_wrap[i]) {
            prev = g_inet_cb[i];
        }
    }
    return prev;
}
__declspec(dllexport) INET_CB WINAPI InternetSetStatusCallback(void *h, INET_CB cb)
{
    return inet_set_cb("InternetSetStatusCallback", h, cb);
}
__declspec(dllexport) INET_CB WINAPI InternetSetStatusCallbackW(void *h, INET_CB cb)
{
    return inet_set_cb("InternetSetStatusCallbackW", h, cb);
}
__declspec(dllexport) INET_CB WINAPI InternetSetStatusCallbackA(void *h, INET_CB cb)
{
    return inet_set_cb("InternetSetStatusCallbackA", h, cb);
}

/* ---- diagnostics: response bodies. storeedge answers 200 and the Store still reported "null data", with no
   Content-Encoding: so how Windows.Web.Http reads the body is logged - every read call that fails, reads that return
   data (first 48 bytes of a handle's first read) and end of body (total per handle). */
typedef struct {
    void *h;
    DWORD total, reads;
} InetRd;
static InetRd g_inrd[64];
static void inet_rd_note(const char *fn, void *h, BOOL ok, DWORD got, const void *buf, DWORD flags)
{
    static volatile LONG nlog;
    DWORD e = GetLastError();
    int i, slot = -1;
    if (!ok) {
        if (e != ERROR_IO_PENDING && InterlockedIncrement(&nlog) <= 200) {
            char url[300];
            inet_url(h, url, sizeof url);
            slog("[body] %s(flags 0x%lx) failed %lu %s", fn, flags, e, url);
        } else if (e == ERROR_IO_PENDING) {
            static volatile LONG np;
            if (InterlockedIncrement(&np) <= 10) {
                slog("[body] %s(flags 0x%lx) pending (async)", fn, flags);
            }
        }
        SetLastError(e);
        return;
    }
    for (i = 0; i < 64; i++) {
        if (g_inrd[i].h == h) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        for (i = 0; i < 64; i++) {
            if (!g_inrd[i].h) {
                slot = i;
                g_inrd[i].h = h;
                g_inrd[i].total = g_inrd[i].reads = 0;
                break;
            }
        }
    }
    if (slot >= 0) {
        if (got) {
            if (!g_inrd[slot].reads && buf && InterlockedIncrement(&nlog) <= 200) {
                char hx[2100];
                DWORD k, m = got < 2048 ? got : 2048;
                for (k = 0; k < m; k++) {
                    unsigned char ch = ((const unsigned char *)buf)[k];
                    hx[k] = (ch >= 32 && ch < 127) ? (char)ch : '.';
                }
                hx[k] = 0;
                slog("[body] %s first %lu bytes: %s", fn, got, hx);
            }
            g_inrd[slot].total += got;
            g_inrd[slot].reads++;
        } else {
            if (InterlockedIncrement(&nlog) <= 200) {
                char url[300];
                inet_url(h, url, sizeof url);
                slog("[body] %s end: %lu bytes in %lu reads %s", fn, g_inrd[slot].total, g_inrd[slot].reads, url);
            }
            g_inrd[slot].h = NULL;
        }
    }
    SetLastError(e);
}
__declspec(dllexport) BOOL WINAPI InternetReadFile(void *h, void *buf, DWORD n, DWORD *got)
{
    typedef BOOL(WINAPI * F)(void *, void *, DWORD, DWORD *);
    static F f;
    BOOL ok;
    if (!f) {
        f = (F)GetProcAddress(LoadLibraryW(L"wininet.dll"), "InternetReadFile");
    }
    if (!f) {
        SetLastError(ERROR_PROC_NOT_FOUND);
        return FALSE;
    }
    ok = f(h, buf, n, got);
    inet_rd_note("InternetReadFile", h, ok, ok && got ? *got : 0, buf, 0);
    return ok;
}
typedef struct {
    DWORD dwStructSize;
    void *Next;
    const void *lpcszHeader;
    DWORD dwHeadersLength, dwHeadersTotal;
    void *lpvBuffer;
    DWORD dwBufferLength, dwBufferTotal, dwOffsetLow, dwOffsetHigh;
} WXR_INET_BUF;
__declspec(dllexport) BOOL WINAPI InternetReadFileExA(void *h, WXR_INET_BUF *b, DWORD fl, DWORD_PTR ctx)
{
    typedef BOOL(WINAPI * F)(void *, WXR_INET_BUF *, DWORD, DWORD_PTR);
    static F f;
    BOOL ok;
    if (!f) {
        f = (F)GetProcAddress(LoadLibraryW(L"wininet.dll"), "InternetReadFileExA");
    }
    if (!f) {
        SetLastError(ERROR_PROC_NOT_FOUND);
        return FALSE;
    }
    ok = f(h, b, fl, ctx);
    inet_rd_note("InternetReadFileExA", h, ok, ok && b ? b->dwBufferLength : 0, b ? b->lpvBuffer : NULL, fl);
    return ok;
}
__declspec(dllexport) BOOL WINAPI InternetReadFileExW(void *h, WXR_INET_BUF *b, DWORD fl, DWORD_PTR ctx)
{
    typedef BOOL(WINAPI * F)(void *, WXR_INET_BUF *, DWORD, DWORD_PTR);
    static F f, fa;
    BOOL ok;
    if (!f) {
        HMODULE m = LoadLibraryW(L"wininet.dll");
        f = (F)GetProcAddress(m, "InternetReadFileExW");
        fa = (F)GetProcAddress(m, "InternetReadFileExA");
    }
    if (!f) {
        SetLastError(ERROR_PROC_NOT_FOUND);
        return FALSE;
    }
    ok = f(h, b, fl, ctx);
    /* WinINet before Windows 10 never implemented the W version (ERROR_CALL_NOT_IMPLEMENTED); the buffer layout is
       the same and the body bytes are not text, so the A version does the read */
    if (!ok && GetLastError() == ERROR_CALL_NOT_IMPLEMENTED && fa) {
        static volatile LONG n;
        if (InterlockedIncrement(&n) <= 3) {
            slog("[body] InternetReadFileExW not implemented here: read with InternetReadFileExA");
        }
        ok = fa(h, b, fl, ctx);
    }
    inet_rd_note("InternetReadFileExW", h, ok, ok && b ? b->dwBufferLength : 0, b ? b->lpvBuffer : NULL, fl);
    return ok;
}
__declspec(dllexport) BOOL WINAPI InternetQueryDataAvailable(void *h, DWORD *n, DWORD fl, DWORD_PTR ctx)
{
    typedef BOOL(WINAPI * F)(void *, DWORD *, DWORD, DWORD_PTR);
    static F f;
    BOOL ok;
    if (!f) {
        f = (F)GetProcAddress(LoadLibraryW(L"wininet.dll"), "InternetQueryDataAvailable");
    }
    if (!f) {
        SetLastError(ERROR_PROC_NOT_FOUND);
        return FALSE;
    }
    ok = f(h, n, fl, ctx);
    if (!ok && GetLastError() != ERROR_IO_PENDING) {
        DWORD e = GetLastError();
        static volatile LONG nl;
        if (InterlockedIncrement(&nl) <= 50) {
            slog("[body] InternetQueryDataAvailable failed %lu", e);
        }
        SetLastError(e);
    }
    return ok;
}
/* diagnostics: headers passed straight to HttpSendRequestW (not through HttpAddRequestHeaders) */
__declspec(dllexport) BOOL WINAPI HttpSendRequestW(void *h, const WCHAR *hd, DWORD hl, void *opt, DWORD ol)
{
    typedef BOOL(WINAPI * F)(void *, const WCHAR *, DWORD, void *, DWORD);
    static F f;
    if (!f) {
        f = (F)GetProcAddress(LoadLibraryW(L"wininet.dll"), "HttpSendRequestW");
    }
    if (!f) {
        SetLastError(ERROR_PROC_NOT_FOUND);
        return FALSE;
    }
    {
        static volatile LONG n;
        if (InterlockedIncrement(&n) <= 40) {
            char url[300], hb[600] = "";
            inet_url(h, url, sizeof url);
            if (hd) {
                int m = WideCharToMultiByte(CP_UTF8, 0, hd, hl == (DWORD)-1 ? -1 : (int)hl, hb, 590, NULL, NULL);
                hb[m > 0 && m < 590 ? m : 590] = 0;
            }
            slog("[send] %s headers '%s' body %lu", url, hb, ol);
        }
    }
    return f(h, hd, hl, opt, ol);
}
