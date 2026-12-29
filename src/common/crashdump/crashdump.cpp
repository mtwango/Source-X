#include "crashdump.h"

#ifdef WINDOWS_CRASH_DUMP

#include "../CLog.h"
#include "../CScript.h"
#include <csignal>
#include <cstdio>
#include <cstdlib>

#pragma warning(push)
#pragma warning(disable:4091)
#include <dbghelp.h>
#pragma warning(pop)

namespace CrashDump
{

// The process is in an unknown state when these are used: no dynamic memory and no locks until the dump is written.

using MiniDumpWriteDump_t = decltype(&::MiniDumpWriteDump);

static constexpr DWORD kdwExceptionAbort = 0xE0000001;          // Our code, for abort().
static constexpr DWORD kdwExceptionInvalidParameter = 0xE0000002;   // Our code, for an invalid argument passed to a CRT function.
static constexpr DWORD kdwExceptionCpp = 0xE06D7363;            // Used by MSVC for the C++ exceptions.
static constexpr DWORD kdwExceptionHeapCorruption = 0xC0000374;  // STATUS_HEAP_CORRUPTION
static constexpr DWORD kdwWaitDumpMs = 60 * 1000;
static constexpr DWORD kdwWaitLogMs = 5 * 1000;
static constexpr ULONG kulReservedStack = 64 * 1024;

static MiniDumpWriteDump_t s_pfnWriteDump = nullptr;
static HANDLE s_hEventCrash = nullptr;
static HANDLE s_hEventDumped = nullptr;
static HANDLE s_hEventLogged = nullptr;
static DWORD s_dwDumpThreadId = 0;

static volatile LONG s_lCrashed = 0;
static DWORD s_dwCrashThreadId = 0;
static EXCEPTION_POINTERS* s_pCrashData = nullptr;

static lpctstr GetExceptionName(DWORD dwCode) noexcept
{
    switch (dwCode)
    {
        case EXCEPTION_ACCESS_VIOLATION:        return "Access Violation";
        case EXCEPTION_STACK_OVERFLOW:          return "Stack Overflow";
        case EXCEPTION_INT_DIVIDE_BY_ZERO:      return "Integer Divide by Zero";
        case EXCEPTION_ILLEGAL_INSTRUCTION:     return "Illegal Instruction";
        case EXCEPTION_IN_PAGE_ERROR:           return "In Page Error";
        case EXCEPTION_BREAKPOINT:              return "Breakpoint";
        case kdwExceptionHeapCorruption:        return "Heap Corruption";
        case kdwExceptionAbort:                 return "Abort";
        case kdwExceptionInvalidParameter:      return "Invalid Parameter";
        case kdwExceptionCpp:                   return "Unhandled C++ Exception";
        default:                                return "Exception";
    }
}

static bool WriteDump(lpctstr ptcPath) noexcept
{
    const HANDLE hFile = CreateFileA(ptcPath, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE)
    {
        return false;
    }

    MINIDUMP_EXCEPTION_INFORMATION info{};
    info.ThreadId = s_dwCrashThreadId;
    info.ExceptionPointers = s_pCrashData;
    info.ClientPointers = FALSE;

    // The global variables, and the memory pointed by the stacks and the registers.
    static constexpr int kiType = MiniDumpWithDataSegs | MiniDumpWithIndirectlyReferencedMemory | MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules;
    BOOL fOk = s_pfnWriteDump(GetCurrentProcess(), GetCurrentProcessId(), hFile, (MINIDUMP_TYPE)kiType, &info, nullptr, nullptr);
    if (!fOk)
    {
        // Some memory may be not readable: try with the minimum.
        SetFilePointer(hFile, 0, nullptr, FILE_BEGIN);
        SetEndOfFile(hFile);
        fOk = s_pfnWriteDump(GetCurrentProcess(), GetCurrentProcessId(), hFile, MiniDumpNormal, &info, nullptr, nullptr);
    }
    CloseHandle(hFile);
    return fOk;
}

// It waits for a crash. The dump is written by another thread than the crashed one, which may have no stack left.
static DWORD WINAPI DumpThread(LPVOID) noexcept
{
    WaitForSingleObject(s_hEventCrash, INFINITE);

    SYSTEMTIME st;
    GetLocalTime(&st);
    char szName[64];
    snprintf(szName, sizeof(szName), "sphereCrash_%04d-%02d-%02d_%02d-%02d-%02d.dmp",
        st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);

    char szPath[MAX_PATH];
    const lpctstr ptcDir = g_Log.GetLogDir();
    const size_t uiDirLen = ptcDir ? strlen(ptcDir) : 0;
    const bool fSeparator = (uiDirLen > 0) && (ptcDir[uiDirLen - 1] != '/') && (ptcDir[uiDirLen - 1] != '\\');
    snprintf(szPath, sizeof(szPath), "%s%s%s", (uiDirLen > 0) ? ptcDir : "", fSeparator ? "/" : "", szName);

    bool fDumped = WriteDump(szPath);
    if (!fDumped && (uiDirLen > 0))
    {
        // The logs folder may be missing: use the current one.
        snprintf(szPath, sizeof(szPath), "%s", szName);
        fDumped = WriteDump(szPath);
    }
    SetEvent(s_hEventDumped);

    // From here on it may crash or wait forever (i.e. the crashed thread owns the lock of the log): the dump is safe and the
    //  crashed thread doesn't wait for long.
    const EXCEPTION_RECORD* pRecord = s_pCrashData->ExceptionRecord;
    HMODULE hModule = nullptr;
    char szModule[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        (LPCSTR)pRecord->ExceptionAddress, &hModule))
    {
        GetModuleFileNameA(hModule, szModule, sizeof(szModule));
        szModule[sizeof(szModule) - 1] = '\0';
    }
    const char* pcModule = strrchr(szModule, '\\');
    pcModule = pcModule ? (pcModule + 1) : szModule;

    g_Log.Event(LOGL_FATAL | LOGM_NOCONTEXT, "The server crashed: %s (code 0x%08lx) at %s+0x%llx, thread %lu. %s%s\n",
        GetExceptionName(pRecord->ExceptionCode), pRecord->ExceptionCode, pcModule,
        (ullong)((size_t)pRecord->ExceptionAddress - (size_t)hModule), s_dwCrashThreadId,
        fDumped ? "Crash dump: " : "The crash dump can't be written.", fDumped ? szPath : "");
    g_Log.Flush();

    // The innermost script which was being run (or loaded), by any thread. Its data may be corrupted, so it's logged on its own.
    if (const CScript* pScript = g_Log.GetScriptContext())
    {
        const int iLine = pScript->GetContext().m_iLineNum;
        g_Log.Event(LOGL_FATAL | LOGM_NOCONTEXT, "Script being run: %s, line %d.\n", pScript->GetFilePath(), iLine);
        g_Log.Flush();
    }
    SetEvent(s_hEventLogged);
    return 0;
}

static void OnCrash(EXCEPTION_POINTERS* pData) noexcept
{
    if (GetCurrentThreadId() == s_dwDumpThreadId)
    {
        return; // Crashed while handling the crash: nothing more to do.
    }
    if (InterlockedCompareExchange(&s_lCrashed, 1, 0) != 0)
    {
        Sleep(INFINITE); // Another thread crashed first, it will close the process.
    }

    s_dwCrashThreadId = GetCurrentThreadId();
    s_pCrashData = pData;
    SetEvent(s_hEventCrash);
    if (WaitForSingleObject(s_hEventDumped, kdwWaitDumpMs) == WAIT_OBJECT_0)
    {
        WaitForSingleObject(s_hEventLogged, kdwWaitLogMs);
    }
}

static LONG WINAPI OnUnhandledException(EXCEPTION_POINTERS* pData) noexcept
{
    OnCrash(pData);
    return EXCEPTION_EXECUTE_HANDLER;   // Close the process, without the error window of the system.
}

// For the crashes which don't raise a system exception.
[[noreturn]]
static void OnCrashNoException(DWORD dwCode, void* pAddress) noexcept
{
    CONTEXT context{};
    RtlCaptureContext(&context);
    EXCEPTION_RECORD record{};
    record.ExceptionCode = dwCode;
    record.ExceptionFlags = EXCEPTION_NONCONTINUABLE;
    record.ExceptionAddress = pAddress;
    EXCEPTION_POINTERS data{ &record, &context };

    OnCrash(&data);
    TerminateProcess(GetCurrentProcess(), dwCode);
    for (;;)
    {
        Sleep(INFINITE);
    }
}

// The system closes the process for a corrupted heap without calling the unhandled exception filter, but it calls this one first.
//  It's called for all the exceptions, before their handlers: it must ignore the other ones.
static LONG CALLBACK OnHeapCorruption(EXCEPTION_POINTERS* pData) noexcept
{
    if (pData->ExceptionRecord->ExceptionCode == kdwExceptionHeapCorruption)
    {
        OnCrash(pData);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

static void __cdecl OnAbort(int) noexcept
{
    OnCrashNoException(kdwExceptionAbort, _ReturnAddress());
}

static void __cdecl OnInvalidParameter(const wchar_t*, const wchar_t*, const wchar_t*, unsigned int, uintptr_t) noexcept
{
    OnCrashNoException(kdwExceptionInvalidParameter, _ReturnAddress());
}

void ReserveThreadStack() noexcept
{
    ULONG ulSize = kulReservedStack;
    SetThreadStackGuarantee(&ulSize);
}

void Install() noexcept
{
    // Everything is prepared now, since it may be not possible after a crash.
    const HMODULE hDll = LoadLibraryA("dbghelp.dll");
    if (hDll)
    {
        s_pfnWriteDump = (MiniDumpWriteDump_t)(void*)GetProcAddress(hDll, "MiniDumpWriteDump");
    }
    s_hEventCrash = CreateEventA(nullptr, TRUE, FALSE, nullptr);
    s_hEventDumped = CreateEventA(nullptr, TRUE, FALSE, nullptr);
    s_hEventLogged = CreateEventA(nullptr, TRUE, FALSE, nullptr);
    if (!s_pfnWriteDump || !s_hEventCrash || !s_hEventDumped || !s_hEventLogged)
    {
        return;
    }
    const HANDLE hThread = CreateThread(nullptr, 0, DumpThread, nullptr, 0, &s_dwDumpThreadId);
    if (!hThread)
    {
        return;
    }
    CloseHandle(hThread);

    ReserveThreadStack();
    SetUnhandledExceptionFilter(OnUnhandledException);
    AddVectoredExceptionHandler(1, OnHeapCorruption);
    signal(SIGABRT, OnAbort);
    _set_invalid_parameter_handler(OnInvalidParameter);
}

}

#endif // WINDOWS_CRASH_DUMP
