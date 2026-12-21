// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "profile_store.hpp"
#include <atomic>
#include <string>
namespace typing::timing {
// One byte per Windows user and host. No OBS scene or preset grants permission.
// Missing, malformed, inaccessible and redirected preferences are off.
enum class App { Obs, Calls };
inline std::wstring path(const std::wstring &root,App app) {
    return root+(app==App::Obs ? L"\\obs-timing-v1.dat" : L"\\calls-timing-v1.dat");
}
inline bool normalFolder(const std::wstring &root) {
    if(root.empty())return false;
    DWORD a=GetFileAttributesW(root.c_str());
    return a!=INVALID_FILE_ATTRIBUTES && (a&FILE_ATTRIBUTE_DIRECTORY) && !(a&FILE_ATTRIBUTE_REPARSE_POINT);
}
inline bool read(App app) noexcept {
    try {
        auto root=profiles::folder();
        if(!normalFolder(root))return false;
        HANDLE f=CreateFileW(path(root,app).c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_DELETE,
                             nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
        if(f==INVALID_HANDLE_VALUE)return false;
        char b[2]{};DWORD n=0;
        bool on=ReadFile(f,b,sizeof b,&n,nullptr) && n==1 && b[0]=='1';
        CloseHandle(f);
        return on;
    } catch(...){return false;}
}
inline bool write(App app,bool enabled) noexcept {
    try {
        auto root=profiles::folder();
        if(root.empty())return false;
        if(!CreateDirectoryW(root.c_str(),nullptr) && GetLastError()!=ERROR_ALREADY_EXISTS)return false;
        if(!normalFolder(root))return false;
        auto dest=path(root,app);
        DWORD attr=GetFileAttributesW(dest.c_str());
        if(attr!=INVALID_FILE_ATTRIBUTES && (attr&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)))return false;
        const auto tmp=dest+L"."+std::to_wstring(GetCurrentProcessId())+L"."+std::to_wstring(GetTickCount64())+L".new";
        HANDLE file=CreateFileW(tmp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
        if(file==INVALID_HANDLE_VALUE)return false;
        DWORD n=0;
        bool ok=WriteFile(file,enabled?"1":"0",1,&n,nullptr) && n==1 && FlushFileBuffers(file);
        CloseHandle(file);
        if(ok && MoveFileExW(tmp.c_str(),dest.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))return true;
        DeleteFileW(tmp.c_str());
        return false;
    } catch(...){return false;}
}
// Shared by the OBS filters in this process only. A failed save never starts
// a new connection. A revoke is always effective in the current session.
inline std::atomic<bool> obsAllowed{false};
inline bool remember(bool on) {
    if(!on)obsAllowed=false;
    if(!write(App::Obs,on))return false;
    obsAllowed=on;
    return true;
}
// The worker controls the existing opt-in link. No file or process operations
// in render/audio callbacks. Pause clears the in-memory queue immediately.
template<class Connection> class Session {
    Connection transport;
    std::atomic<ULONGLONG> packet{0};
    std::atomic<bool> fault{false}, closing{false};
    ULONGLONG retryAfter=0;
    std::thread worker;
    bool usable=false;
public:
    explicit Session(bool threaded=true) {
        if(!threaded){usable=true;return;}
        try {
            worker=std::thread([this] {
                while(!closing) {
                    service(GetTickCount64());
                    Sleep(100);
                }
                transport.stop();
            });
            usable=true;
        }catch(...) {fault=true;}
    }
    ~Session() {
        closing=true;
        if(worker.joinable())worker.join();
        else transport.stop();
    }
    void service(ULONGLONG now) {
        transport.check();
        auto last=packet.load();
        if(!obsAllowed || !last || (now>last && now-last>600)){
            if(transport.requested())transport.stop();
            retryAfter=0; fault=false;
            return;
        }
        if(!transport.requested() && now>=retryAfter) {
            bool ok=transport.start();
            fault=!ok;
            retryAfter=now+(ok ? 1000 : 10000);
            if(!obsAllowed || !packet.load())transport.stop();
        }
    }
    bool requested()const{return obsAllowed && transport.requested();}
    bool live()const{return requested() && transport.live();}
    bool error()const{return obsAllowed && (!usable || fault);}
    void pause(){packet=0;transport.pause();}
    void stop(){pause();}
    bool sample(PressBlock &out,uint64_t first,unsigned frames,unsigned rate) {
        if(!obsAllowed || !usable) {out.size=0; if(packet.load())pause(); return false;}
        packet=GetTickCount64();
        return transport.sample(out,first,frames,rate);
    }
};
} // namespace typing::timing
