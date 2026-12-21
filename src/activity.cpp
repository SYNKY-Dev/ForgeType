// SPDX-License-Identifier: GPL-2.0-or-later
#include "presence.hpp"
#include <cstdlib>
#include <cwchar>

namespace {
presence::Mailbox *box = nullptr;
bool registered = false;
LRESULT CALLBACK dispatch(HWND win, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_INPUT && registered && box->enabled && GetTickCount()-DWORD(box->audio)<250) {
        presence::onInput(lp,box->pending);
    } else if (msg == WM_TIMER) {
        DWORD audio = DWORD(box->audio);
        DWORD now = GetTickCount();
        if (!box->enabled || now-audio > 3000) {
            PostQuitMessage(0);
        } else {
            bool wanted = now-audio < 250;
            if (wanted != registered) {
                if (!presence::subscribe(win,wanted)) {
                    PostQuitMessage(1);
                    return 0;
                }
                box->pending.discard();
                registered = wanted;
            }
            InterlockedExchange(&box->heartbeat,LONG(now));
            InterlockedExchange(&box->running,registered ? 1 : 0);
        }
    }
    return DefWindowProcW(win,msg,wp,lp);
}
}
int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,LPWSTR args,int) {
    wchar_t *end=nullptr;
    auto handle=reinterpret_cast<HANDLE>(std::wcstoull(args,&end,10));
    if (!handle || !end || *end) return 2;
    box=static_cast<presence::Mailbox *>(MapViewOfFile(handle,FILE_MAP_WRITE,0,0,sizeof(*box)));
    CloseHandle(handle);
    if (!box) return 3;
    WNDCLASSW wc{};
    wc.hInstance=instance;
    wc.lpfnWndProc=dispatch;
    wc.lpszClassName=L"TypingPrivacyActivity0140B2";
    if (!RegisterClassW(&wc)) return 4;
    HWND win=CreateWindowW(wc.lpszClassName,L"TypeForge",0,0,0,0,0,HWND_MESSAGE,
                           nullptr,instance,nullptr);
    if (!win || !SetTimer(win,1,50,nullptr)) return 5;
    MSG msg{};
    while (GetMessageW(&msg,nullptr,0,0)>0) DispatchMessageW(&msg);
    if (registered) presence::subscribe(win,false);
    box->stop();
    DestroyWindow(win);
    UnmapViewOfFile(box);
    return int(msg.wParam);
}
