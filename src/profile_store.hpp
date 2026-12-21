// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "engine.hpp"
#include <windows.h>
#include <wincrypt.h>
#include <string>
#include <thread>

namespace typing::profiles {
using timbre::Keyboard;
enum class State { Empty, Valid, Damaged, Unavailable };

// Dedicated local file. The serialized object has no name, audio, timestamp,
// keystroke, device identifiers or live adaptation slots.
struct Record {
    uint32_t version=0x31565054; // TPV1
    Keyboard keyboard{};
};
static_assert(sizeof(Record)==4+12*4*51*sizeof(float));
struct Profile {
    uint32_t version=0x32565054, tones=0;
    Keyboard keyboard{};
    local::Weights model{};
    bool valid() const {
        if(version!=0x32565054 || tones>Keyboard::size)return false;
        if(model.schema ? !model.valid() : tones!=Keyboard::size)return false;
        for(unsigned i=0;i<tones;++i) {
            if(!timbre::valid(keyboard.hits[i]))return false;
            for(unsigned j=0;j<i;++j)
                if(timbre::similarity(keyboard.hits[i],keyboard.hits[j])>.998f)return false;
        }
        return true;
    }
};
static_assert(sizeof(Profile)==8+sizeof(Keyboard)+sizeof(local::Weights));
struct Bytes {
    DATA_BLOB blob{};
    ~Bytes() {
        if(blob.pbData) {
            SecureZeroMemory(blob.pbData,blob.cbData);
            LocalFree(blob.pbData);
        }
    }
};
inline std::wstring folder() {
    wchar_t dir[32768];
    auto n=GetEnvironmentVariableW(L"LOCALAPPDATA",dir,32768);
    if(!n || n>=32768 || n<3 || dir[1]!=L':' || dir[2]!=L'\\') return {};
    return std::wstring(dir,n)+L"\\TypingPrivacy";
}

class Store {
    std::wstring root,path,legacy;
    const std::wstring &active() const {
        return GetFileAttributesW(path.c_str())==INVALID_FILE_ATTRIBUTES ? legacy : path;
    }
    bool prepare() const {
        if(root.empty()) return false;
        if(!CreateDirectoryW(root.c_str(),nullptr) && GetLastError()!=ERROR_ALREADY_EXISTS) return false;
        DWORD attr=GetFileAttributesW(root.c_str());
        return (attr&FILE_ATTRIBUTE_DIRECTORY) && !(attr&FILE_ATTRIBUTE_REPARSE_POINT);
    }
public:
    explicit Store(std::wstring dir=folder()) : root(std::move(dir)), path(root+L"\\keyboard-v2.bin"),legacy(root+L"\\keyboard-v1.bin") {}
    bool firstRun() const {
        return !root.empty() && !present() &&
            GetFileAttributesW((root+L"\\wizard-seen.flag").c_str())==INVALID_FILE_ATTRIBUTES;
    }
    void seen() const {
        if(!prepare()) return;
        HANDLE f=CreateFileW((root+L"\\wizard-seen.flag").c_str(),GENERIC_WRITE,0,nullptr,
                             CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
        if(f!=INVALID_HANDLE_VALUE) CloseHandle(f);
    }
    bool present() const {
        return !root.empty() && GetFileAttributesW(active().c_str())!=INVALID_FILE_ATTRIBUTES;
    }
    // Check write time before reading a changed file.
    uint64_t stamp() const {
        WIN32_FILE_ATTRIBUTE_DATA a{};
        if(root.empty() || !GetFileAttributesExW(active().c_str(),GetFileExInfoStandard,&a)) return 0;
        return (uint64_t(a.ftLastWriteTime.dwHighDateTime)<<32) |
                a.ftLastWriteTime.dwLowDateTime;
    }
    State load(Profile &profile) const {
        profile={};
        if(root.empty()) return State::Unavailable;
        if(!present()) return State::Empty;
        HANDLE f=CreateFileW(active().c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_DELETE,
                             nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
        if(f==INVALID_HANDLE_VALUE) return State::Unavailable;
        LARGE_INTEGER n{};
        BYTE data[65536];
        DWORD bytes=0;
        bool ok=GetFileSizeEx(f,&n) && n.QuadPart>0 && n.QuadPart<=sizeof(data) &&
                ReadFile(f,data,DWORD(n.QuadPart),&bytes,nullptr) && bytes==n.QuadPart;
        CloseHandle(f);
        if(!ok) return State::Damaged;
        DATA_BLOB sealed{bytes,data};
        Bytes plain;
        if(!CryptUnprotectData(&sealed,nullptr,nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,
                               &plain.blob)) return State::Damaged;
        if(plain.blob.cbData==sizeof(Record)) {
            Record v1;
            std::memcpy(&v1,plain.blob.pbData,sizeof v1);
            if(v1.version!=Record{}.version || !v1.keyboard.valid()) return State::Damaged;
            profile.keyboard=v1.keyboard;
            profile.tones=Keyboard::size;
        } else if(plain.blob.cbData==sizeof(Profile)) {
            std::memcpy(&profile,plain.blob.pbData,sizeof profile);
            if(!profile.valid()){profile={};return State::Damaged;}
        } else return State::Damaged;
        return State::Valid;
    }
    State load(Keyboard &keyboard) const {
        Profile p;
        State result=load(p);
        keyboard=p.keyboard;
        return result;
    }
    bool save(const Keyboard &k) const {
        Profile p; p.tones=Keyboard::size; p.keyboard=k;
        return save(p);
    }
    bool save(const Profile &p) const {
        if(!p.valid() || !prepare()) return false;
        Profile record;
        record.tones=p.tones;
        std::copy_n(p.keyboard.hits,p.tones,record.keyboard.hits);
        if(p.model.schema)record.model=p.model;
        DATA_BLOB plain{sizeof(record),reinterpret_cast<BYTE*>(&record)};
        Bytes sealed;
        if(!CryptProtectData(&plain,nullptr,nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,
                             &sealed.blob)) return false;
        auto temp=path+L"."+std::to_wstring(GetCurrentProcessId())+L"."+
                  std::to_wstring(GetTickCount64())+L".new";
        HANDLE f=CreateFileW(temp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
        if(f==INVALID_HANDLE_VALUE) return false;
        DWORD n=0;
        bool ok=WriteFile(f,sealed.blob.pbData,sealed.blob.cbData,&n,nullptr) &&
                n==sealed.blob.cbData && FlushFileBuffers(f);
        CloseHandle(f);
        if(ok && MoveFileExW(temp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
            return true;
        DeleteFileW(temp.c_str()); // only our newly-created failed write
        return false;
    }
    bool remove() const {
        if(root.empty()) return false;
        DWORD a=GetFileAttributesW(root.c_str());
        if(a==INVALID_FILE_ATTRIBUTES || (a&FILE_ATTRIBUTE_REPARSE_POINT)) return false;
        for(auto item:{&legacy,&path}){
            if(!DeleteFileW(item->c_str()) && GetLastError()!=ERROR_FILE_NOT_FOUND)return false;
        }
        return true;
    }
};

// One producer reads the user profile outside audio/video callbacks.
// A busy mailbox costs at most one packet of delay. The audio thread
// never waits on the producer or performs file or DPAPI calls.
class Source {
    Store store;
    std::atomic_flag busy=ATOMIC_FLAG_INIT;
    std::atomic<bool> pending{false};
    std::atomic<State> current{State::Empty};
    Profile snapshot{};
    bool loaded=false;
    HANDLE stop=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    std::thread watcher;
    uint64_t stamp=0;
    void refresh() {
        auto next=store.stamp();
        Profile k{};
        State s=store.load(k);
        while(busy.test_and_set(std::memory_order_acquire)) SwitchToThread();
        loaded=s==State::Valid;
        snapshot=k;
        current=s;
        pending=true;
        busy.clear(std::memory_order_release);
        stamp=next;
    }
public:
    explicit Source(Store initial=Store()) : store(std::move(initial)) {
        refresh();
        if(stop) {
            try {
                watcher=std::thread([this] {
                    while(WaitForSingleObject(stop,1000)==WAIT_TIMEOUT)
                        if(stamp!=store.stamp() || (stamp && current==State::Unavailable)) refresh();
                });
            } catch(...) { /* startup snapshot still works */ }
        }
    }
    ~Source() {
        if(stop) SetEvent(stop);
        if(watcher.joinable()) watcher.join();
        if(stop) CloseHandle(stop);
    }
    State state() const { return current.load(); }
    bool apply(Engine &e) {
        if(!pending.load() || busy.test_and_set(std::memory_order_acquire)) return false;
        e.setKeyboard(loaded && snapshot.tones==Keyboard::size ? &snapshot.keyboard : nullptr,
                      loaded && snapshot.model.schema ? &snapshot.model : nullptr);
        pending=false;
        busy.clear(std::memory_order_release);
        return true;
    }
};
} // namespace typing::profiles
