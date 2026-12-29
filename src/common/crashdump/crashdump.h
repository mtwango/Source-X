/**
* @file crashdump.h
* @brief Windows (MSVC): writes a crash dump when the server is about to be closed by the system for a crash.
*/

#ifndef _INC_CRASHDUMP_H
#define _INC_CRASHDUMP_H

#if defined(_WIN32) && defined(_MSC_VER)
#   define WINDOWS_CRASH_DUMP 1
#endif

/*
* The crashes which aren't C++ exceptions (access violation, stack overflow, heap corruption...) and the calls to abort()
* (i.e. an exception thrown by a noexcept function) close the process. Before that, a dump (sphereCrash_date_time.dmp) is
* written in the logs folder and the crash is logged. The dump is read by a debugger, with the .pdb file of the same build.
* It doesn't slow down the server: nothing is executed until there's a crash (only a comparison for each exception).
*
* Not caught, since the system closes the process at once: buffer overrun on the stack detected by the compiler checks (/GS).
*/
namespace CrashDump
{
#ifdef WINDOWS_CRASH_DUMP
    // Process-wide, to be called once, as soon as possible.
    void Install() noexcept;

    // To be called by each thread at its start: keeps some stack free, to be able to handle a stack overflow.
    void ReserveThreadStack() noexcept;
#else
    inline void Install() noexcept {}
    inline void ReserveThreadStack() noexcept {}
#endif
}

#endif // _INC_CRASHDUMP_H
