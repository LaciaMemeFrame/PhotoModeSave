// PhotoModeSave.dll - larp-more-better mod for in-game photo mode SAVE PHOTO.
// Loaded by the port's built-in mods\ loader. It patches, in memory only, the
// HLE capture-provider stub (display.rs take_screenshot, which returns
// NOT_SUPPORTED) so SAVE PHOTO saves the game window as a PNG.
// Nothing on disk in the port is modified except the PNGs/log written at runtime.

#include <windows.h>
#include <gdiplus.h>
#include <cstdio>
#include <cstdarg>
#include <string>

#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")

static HMODULE g_mod = nullptr;
static WCHAR g_logPath[MAX_PATH] = {0};
static CRITICAL_SECTION g_logLock;

static void Log(const char* fmt, ...) {
    if (!g_logPath[0]) return;
    EnterCriticalSection(&g_logLock);
    FILE* f = nullptr;
    if (_wfopen_s(&f, g_logPath, L"a") == 0 && f) {
        SYSTEMTIME st;
        GetLocalTime(&st);
        fprintf(f, "[%02d:%02d:%02d] ", st.wHour, st.wMinute, st.wSecond);
        va_list ap;
        va_start(ap, fmt);
        vfprintf(f, fmt, ap);
        va_end(ap);
        fputc('\n', f);
        fclose(f);
    }
    LeaveCriticalSection(&g_logLock);
}

static bool MostlyBlack(const BYTE* bits, int w, int h) {
    if (!bits) return true;
    long long sum = 0;
    const int step = 97; // sample a sparse grid
    long long n = 0;
    for (int y = 0; y < h; y += step) {
        const BYTE* row = bits + (size_t)y * w * 4;
        for (int x = 0; x < w; x += step) {
            const BYTE* p = row + (size_t)x * 4;
            sum += p[0] + p[1] + p[2];
            ++n;
        }
    }
    return n == 0 ? true : (sum / n) < 3;
}

static HWND FindGameWindow() {
    struct Ctx { DWORD pid; HWND best; LONG area; } ctx{ GetCurrentProcessId(), nullptr, 0 };
    EnumWindows([](HWND h, LPARAM lp) -> BOOL {
        Ctx* c = (Ctx*)lp;
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (pid != c->pid || !IsWindowVisible(h)) return TRUE;
        RECT r;
        if (!GetClientRect(h, &r)) return TRUE;
        LONG a = (r.right - r.left) * (r.bottom - r.top);
        if (a > c->area) { c->area = a; c->best = h; }
        return TRUE;
    }, (LPARAM)&ctx);
    return ctx.best;
}

static bool GetPngEncoder(CLSID* clsid) {
    UINT num = 0, size = 0;
    Gdiplus::GetImageEncodersSize(&num, &size);
    if (!size) return false;
    BYTE* buf = (BYTE*)malloc(size);
    if (!buf) return false;
    Gdiplus::ImageCodecInfo* info = (Gdiplus::ImageCodecInfo*)buf;
    bool ok = false;
    if (Gdiplus::GetImageEncoders(num, size, info) == Gdiplus::Ok) {
        for (UINT i = 0; i < num; ++i) {
            if (wcscmp(info[i].MimeType, L"image/png") == 0) {
                *clsid = info[i].Clsid;
                ok = true;
                break;
            }
        }
    }
    free(buf);
    return ok;
}

static std::wstring ScreenshotDir() {
    WCHAR buf[MAX_PATH] = {0};
    DWORD n = GetEnvironmentVariableW(L"LARP_SCREENSHOTS", buf, MAX_PATH);
    if (n > 0 && buf[0]) return std::wstring(buf, n);
    WCHAR exe[MAX_PATH] = {0};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring dir(exe);
    size_t slash = dir.find_last_of(L"\\/");
    if (slash != std::wstring::npos) dir.resize(slash);
    // larp.exe lives in <install>\bin; screenshots go to <install>\screenshots.
    size_t parent = dir.find_last_of(L"\\/");
    if (parent != std::wstring::npos &&
        (dir.substr(parent + 1) == L"bin" || dir.substr(parent + 1) == L"BIN")) {
        dir.resize(parent);
    }
    dir += L"\\screenshots";
    return dir;
}

static bool SaveWindowPng(HWND hwnd, std::wstring& outPath) {
    if (!hwnd || !IsWindow(hwnd)) return false;
    RECT rc;
    if (!GetClientRect(hwnd, &rc)) return false;
    int w = rc.right - rc.left, h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return false;
    POINT tl{ 0, 0 };
    ClientToScreen(hwnd, &tl);

    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP hbmp = CreateDIBSection(mem, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!hbmp || !bits) {
        DeleteDC(mem); ReleaseDC(nullptr, screen);
        return false;
    }
    HGDIOBJ old = SelectObject(mem, hbmp);
    BOOL ok = BitBlt(mem, 0, 0, w, h, screen, tl.x, tl.y, SRCCOPY | CAPTUREBLT);
    const char* how = "BitBlt";
    if (!ok || MostlyBlack((const BYTE*)bits, w, h)) {
        if (PrintWindow(hwnd, mem, 2 /* PW_RENDERFULLCONTENT */)) { how = "PrintWindow"; ok = TRUE; }
    }
    bool saved = false;
    outPath.clear();
    if (ok) {
        BYTE* p = (BYTE*)bits;
        for (int i = 0; i < w * h; ++i) p[i * 4 + 3] = 0xFF;
        std::wstring dir = ScreenshotDir();
        CreateDirectoryW(dir.c_str(), nullptr);
        SYSTEMTIME st;
        GetLocalTime(&st);
        WCHAR name[128];
        swprintf_s(name, L"larp %04d-%02d-%02d %02d-%02d-%02d.png",
                   st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
        std::wstring path = dir + L"\\" + name;
        for (int i = 2; GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES && i < 100; ++i) {
            swprintf_s(name, L"larp %04d-%02d-%02d %02d-%02d-%02d (%d).png",
                       st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, i);
            path = dir + L"\\" + name;
        }
        Gdiplus::Bitmap bmp(w, h, w * 4, PixelFormat32bppRGB, (BYTE*)bits);
        CLSID png{};
        if (GetPngEncoder(&png) && bmp.Save(path.c_str(), &png, nullptr) == Gdiplus::Ok) {
            outPath = path;
            saved = true;
        }
        Log("capture via %s: %dx%d -> %ls", how, w, h, saved ? path.c_str() : L"(save failed)");
    } else {
        Log("capture failed (BitBlt and PrintWindow)");
    }
    SelectObject(mem, old);
    DeleteObject(hbmp);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    return saved;
}

// Hook: HRESULT (*)(void* self, void* user, void* result) -> S_OK
static int HookTakeScreenshot(void* self, void* user, void* result) {
    (void)self; (void)user; (void)result;
    HWND hwnd = FindGameWindow();
    std::wstring outPath;
    bool ok = SaveWindowPng(hwnd, outPath);
    Log("take_screenshot hook called, saved=%d", ok ? 1 : 0);
    return 0; // S_OK
}

// larp-more-better v0.8.x: take_screenshot is the 0x28 slot of CAPTURE_VTABLE.
// In 0.8.x another stub (launch_uri, 0x80070032 with the old 0x90 prologue) also
// exists, so match the 0.8 shape first and only then fall back to 0.6.x.
static const BYTE kTailV08[] = {
    0xB8, 0x32, 0x00, 0x07, 0x80,             // mov eax, 0x80070032 (NOT_SUPPORTED)
    0x48, 0x83, 0xC4, 0x70,                   // add rsp, 0x70
    0x5D, 0xC3                                // pop rbp; ret
};
static const BYTE kPrologueV08[] = {
    0x55,                                     // push rbp
    0x48, 0x83, 0xEC, 0x70,                   // sub rsp, 0x70
    0x48, 0x8D, 0x6C, 0x24, 0x70              // lea rbp, [rsp + 0x70]
};
// Custom release builds (larp.exe rebuilt with target-cpu=x86-64-v3) use a
// wider frame for the same stub: sub rsp, 0x90; lea rbp, [rsp + 0x80].
static const BYTE kTailV08Wide[] = {
    0xB8, 0x32, 0x00, 0x07, 0x80,             // mov eax, 0x80070032 (NOT_SUPPORTED)
    0x48, 0x81, 0xC4, 0x90, 0x00, 0x00, 0x00, // add rsp, 0x90
    0x5D, 0xC3                                // pop rbp; ret
};
static const BYTE kPrologueV08Wide[] = {
    0x55,                                     // push rbp
    0x48, 0x81, 0xEC, 0x90, 0x00, 0x00, 0x00, // sub rsp, 0x90
    0x48, 0x8D, 0xAC, 0x24, 0x80, 0x00, 0x00, 0x00 // lea rbp, [rsp + 0x80]
};
static const BYTE kTailV06[] = {
    0xB8, 0x32, 0x00, 0x07, 0x80,             // mov eax, 0x80070032 (NOT_SUPPORTED)
    0x48, 0x81, 0xC4, 0x90, 0x00, 0x00, 0x00, // add rsp, 0x90
    0x5F, 0x5E, 0x5D, 0xC3                    // pop rdi; pop rsi; pop rbp; ret
};
static const BYTE kPrologueV06[] = {
    0x55, 0x56, 0x57,                         // push rbp; push rsi; push rdi
    0x48, 0x81, 0xEC, 0x90, 0x00, 0x00, 0x00, // sub rsp, 0x90
    0x48, 0x8D, 0xAC, 0x24, 0x80, 0x00, 0x00, 0x00 // lea rbp, [rsp + 0x80]
};
static const size_t kTailToPrologueV06 = 0x12C;
static const size_t kMaxBackV08 = 0x400;

static bool PatchStub(BYTE* base, BYTE* stub, const char* shape) {
    DWORD old = 0;
    if (!VirtualProtect(stub, 16, PAGE_EXECUTE_READWRITE, &old)) {
        Log("VirtualProtect failed: %lu", GetLastError());
        return false;
    }
    BYTE patch[12] = { 0x48, 0xB8 }; // mov rax, imm64
    uintptr_t target = (uintptr_t)&HookTakeScreenshot;
    memcpy(patch + 2, &target, 8);
    patch[10] = 0xFF; patch[11] = 0xE0; // jmp rax
    memcpy(stub, patch, sizeof(patch));
    VirtualProtect(stub, 16, old, &old);
    FlushInstructionCache(GetCurrentProcess(), stub, 16);
    Log("patched take_screenshot stub at %p (exe base %p) -> %p [%s]", stub, base, (void*)&HookTakeScreenshot, shape);
    return true;
}

static bool PatchImage() {
    HMODULE exe = GetModuleHandleW(nullptr);
    if (!exe) return false;
    BYTE* base = (BYTE*)exe;
    auto dos = (IMAGE_DOS_HEADER*)base;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
    auto nt = (IMAGE_NT_HEADERS*)(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return false;
    BYTE* end = base + nt->OptionalHeader.SizeOfImage;

    for (int pass = 0; pass < 3; ++pass) {
        const bool v08 = (pass != 2); // both 0.8 shapes search back for the prologue
        const BYTE* tail = pass == 0 ? kTailV08 : (pass == 1 ? kTailV08Wide : kTailV06);
        const size_t tailLen = pass == 0 ? sizeof(kTailV08) : (pass == 1 ? sizeof(kTailV08Wide) : sizeof(kTailV06));
        const BYTE* prologue = pass == 0 ? kPrologueV08 : (pass == 1 ? kPrologueV08Wide : kPrologueV06);
        const size_t prologueLen = pass == 0 ? sizeof(kPrologueV08) : (pass == 1 ? sizeof(kPrologueV08Wide) : sizeof(kPrologueV06));
        const char* shape = pass == 0 ? "v0.8" : (pass == 1 ? "v0.8-wide" : "v0.6");
        MEMORY_BASIC_INFORMATION mbi{};
        BYTE* p = base;
        while (p < end && VirtualQuery(p, &mbi, sizeof(mbi))) {
            if (mbi.State == MEM_COMMIT && (mbi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))) {
                BYTE* start = (BYTE*)mbi.BaseAddress;
                BYTE* regionEnd = start + mbi.RegionSize;
                if (regionEnd > end) regionEnd = end;
                for (BYTE* q = start; q + tailLen <= regionEnd; ++q) {
                    if (q[0] != tail[0] || memcmp(q, tail, tailLen) != 0) continue;
                    BYTE* stub = nullptr;
                    if (v08) {
                        for (size_t back = 1; back <= kMaxBackV08; ++back) {
                            if ((size_t)(q - start) < back) break;
                            BYTE* cand = q - back;
                            if (cand < base) break;
                            if (memcmp(cand, prologue, prologueLen) == 0) { stub = cand; break; }
                        }
                    } else {
                        if ((size_t)(q - start) >= kTailToPrologueV06) {
                            BYTE* cand = q - kTailToPrologueV06;
                            if (memcmp(cand, prologue, prologueLen) == 0) stub = cand;
                        }
                    }
                    if (stub) return PatchStub(base, stub, shape);
                }
            }
            p = (BYTE*)mbi.BaseAddress + mbi.RegionSize;
        }
    }
    return false;
}

static DWORD WINAPI Worker(LPVOID) {
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token = 0;
    Gdiplus::GdiplusStartup(&token, &input, nullptr);
    // Wait for the title image to be ready (the mod loader loads plugins after that,
    // but a late load from a proxy path can race with the HLE table build).
    bool patched = false;
    for (int i = 0; i < 600; ++i) {
        if (PatchImage()) { patched = true; break; }
        Sleep(100);
    }
    if (!patched) Log("take_screenshot stub signature not found");
    return 0;
}

BOOL APIENTRY DllMain(HMODULE h, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_mod = h;
        DisableThreadLibraryCalls(h);
        InitializeCriticalSection(&g_logLock);
        WCHAR dllPath[MAX_PATH] = {0};
        GetModuleFileNameW(h, dllPath, MAX_PATH);
        std::wstring lp(dllPath);
        size_t slash = lp.find_last_of(L"\\/");
        if (slash != std::wstring::npos) {
            lp.resize(slash + 1);
            lp += L"PhotoModeSave.log";
            wcsncpy_s(g_logPath, lp.c_str(), _TRUNCATE);
        }
        Log("PhotoModeSave loaded");
        HANDLE th = CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr);
        if (th) CloseHandle(th);
    } else if (reason == DLL_PROCESS_DETACH) {
        // leave g_logLock; process is exiting
    }
    return TRUE;
}
