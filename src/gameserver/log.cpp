#include "log.h"
#include <windows.h>
#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <cstring>

namespace logx {

static FILE* g_file = nullptr;
static std::mutex g_write;  // keeps lines whole when several threads log

void Open(const std::wstring& path) {
    g_file = _wfopen(path.c_str(), L"w");
    if(g_file)std::setvbuf(g_file,nullptr,_IOFBF,64*1024);
}

void Write(const char* fmt, ...) {
    if (!g_file) return;
    std::lock_guard<std::mutex> guard(g_write);
    SYSTEMTIME t;
    GetLocalTime(&t);
    fprintf(g_file, "[%02d:%02d:%02d.%03d] ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    va_list args;
    va_start(args, fmt);
    vfprintf(g_file, fmt, args);
    va_end(args);
    fputc('\n', g_file);
    static ULONGLONG nextFlush=0;const auto now=GetTickCount64();
    if(now>=nextFlush||std::strstr(fmt,"CRASH:")||std::strstr(fmt,"return41:")||std::strstr(fmt,"hero47:")||std::strstr(fmt,"hero48:")||std::strstr(fmt,"hero49:")||std::strstr(fmt,"endzone: returning")||std::strstr(fmt,"world is now")||std::strstr(fmt,"slow tick")||std::strstr(fmt,"slow AI slice")){nextFlush=now+1000;fflush(g_file);}
}

}  // namespace logx
