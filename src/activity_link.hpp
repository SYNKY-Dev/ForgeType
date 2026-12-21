// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "presence.hpp"
#include <wincrypt.h>
#include <string>
#include <vector>
#include "activity_hash.hpp"

namespace presence {
struct Handle {
    HANDLE value{};
    explicit Handle(HANDLE v=nullptr) : value(v) {}
    Handle(const Handle &)=delete;
    ~Handle() { if (value && value!=INVALID_HANDLE_VALUE) CloseHandle(value); }
};
struct Attributes {
    std::vector<unsigned char> storage;
    LPPROC_THREAD_ATTRIBUTE_LIST list = nullptr;
    bool init(HANDLE *allowed) {
        SIZE_T n=0;
        InitializeProcThreadAttributeList(nullptr,1,0,&n);
        storage.resize(n);
        auto p=reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        if (!InitializeProcThreadAttributeList(p,1,0,&n)) return false;
        list=p;
        return UpdateProcThreadAttribute(list,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                          allowed,sizeof(HANDLE),nullptr,nullptr)!=FALSE;
    }
    ~Attributes() { if (list) DeleteProcThreadAttributeList(list); }
};
// Never search PATH for an executable. Verify the companion against the
// digest compiled into the DLL, keeping the file locked through launch.
inline bool verified(HANDLE file, const char *expected=activitySHA) {
    LARGE_INTEGER n{};
    if (file==INVALID_HANDLE_VALUE || !GetFileSizeEx(file,&n) ||
        n.QuadPart<=0 || n.QuadPart>(expected==keyboardSHA?8:4)*1024*1024) return false;
    std::vector<BYTE> bytes(size_t(n.QuadPart));
    DWORD used=0;
    if (!ReadFile(file,bytes.data(),DWORD(bytes.size()),&used,nullptr) || used!=bytes.size()) return false;
    BYTE digest[32];
    DWORD length=sizeof(digest);
    if (!CryptHashCertificate2(L"SHA256",0,nullptr,bytes.data(),used,digest,&length)
        || length!=sizeof(digest)) return false;
    const char *hex="0123456789ABCDEF";
    std::string actual;
    for (BYTE b:digest) { actual+=hex[b>>4]; actual+=hex[b&15]; }
    return actual==expected;
}

inline bool wizard() {
    try {
        HMODULE module{};
        if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&verified),&module)) return false;
        wchar_t path[32768];
        DWORD n=GetModuleFileNameW(module,path,32768);
        if(!n || n>=32768) return false;
        std::wstring exe(path,n);
        auto end=exe.find_last_of(L"\\/");
        if(end==std::wstring::npos) return false;
        exe.resize(end+1);
        exe+=L"TypeForge-Keyboard-0140B2.exe";
        Handle file(CreateFileW(exe.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
                                FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if(!verified(file.value,keyboardSHA)) return false;
        STARTUPINFOW si{};
        si.cb=sizeof(si);
        PROCESS_INFORMATION process{};
        if(!CreateProcessW(exe.c_str(),nullptr,nullptr,nullptr,FALSE,0,nullptr,nullptr,&si,&process))
            return false;
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        return true;
    } catch (...) { return false; }
}

class Link {
    Handle mapping{CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,sizeof(Mailbox),nullptr)};
    Mailbox *const box=mapping.value ?
        static_cast<Mailbox *>(MapViewOfFile(mapping.value,FILE_MAP_WRITE,0,0,sizeof(Mailbox))) : nullptr;
    Handle process;
    bool launch() {
        HMODULE module{};
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
              GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
              reinterpret_cast<LPCWSTR>(&verified),&module)) return false;
        wchar_t path[32768];
        DWORD n=GetModuleFileNameW(module,path,32768);
        if (!n || n>=32768) return false;
        std::wstring exe(path,n);
        auto last=exe.find_last_of(L"\\/");
        if (last==std::wstring::npos) return false;
        exe.resize(last+1);
        exe+=L"TypeForge-Activity-0140B2.exe";
        Handle file(CreateFileW(exe.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
                                FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if (!verified(file.value)) return false;
        Handle pass;
        if (!DuplicateHandle(GetCurrentProcess(),mapping.value,GetCurrentProcess(),&pass.value,
                             0,TRUE,DUPLICATE_SAME_ACCESS)) return false;
        Attributes attrs;
        if (!attrs.init(&pass.value)) return false;
        STARTUPINFOEXW startup{};
        startup.StartupInfo.cb=sizeof(startup);
        startup.lpAttributeList=attrs.list;
        PROCESS_INFORMATION pi{};
        std::wstring cmd=L"\""+exe+L"\" "+std::to_wstring(reinterpret_cast<ULONG_PTR>(pass.value));
        box->pause();
        InterlockedExchange(&box->heartbeat,0);
        InterlockedExchange(&box->enabled,1);
        if (!CreateProcessW(exe.c_str(),cmd.data(),nullptr,nullptr,TRUE,EXTENDED_STARTUPINFO_PRESENT,
                            nullptr,nullptr,&startup.StartupInfo,&pi)) {
            box->stop();
            return false;
        }
        CloseHandle(pi.hThread);
        process.value=pi.hProcess;
        return true;
    }
public:
    // The control worker checks the stored opt-in and active audio. Callbacks
    // touch just the fixed mapping. They never launch, wait or lock.
    bool start() {
        if (!box || box->enabled) return false;
        if (process.value) {
            if (WaitForSingleObject(process.value,200)!=WAIT_OBJECT_0) return false;
            CloseHandle(process.value);
            process.value=nullptr;
        }
        try { return launch(); } catch (...) { stop(); return false; }
    }
    bool requested() const { return box && box->enabled; }
    bool waiting() const { return requested() && box->heartbeat && !box->running; }
    bool live() const { return requested() && box->live(GetTickCount()); }
    void check() {
        if (requested() && process.value && WaitForSingleObject(process.value,0)==WAIT_OBJECT_0) stop();
    }
    void stop() { if (box) box->stop(); }
    void pause() { if (box) box->pause(); }
    bool sample(typing::PressBlock &out,uint64_t first,unsigned frames,unsigned rate) {
        return requested() && box->sample(GetTickCount(),out,first,frames,rate);
    }
    ~Link() {
        stop();
        if (box) UnmapViewOfFile(box);
    }
};
} // namespace presence
