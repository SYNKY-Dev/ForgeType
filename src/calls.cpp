// SPDX-License-Identifier: GPL-2.0-or-later
// Optional Windows companion. An explicit Start is required. Never select a
// default playback device, install a driver, or change system/app preferences.
#include "engine.hpp"
#include <atomic>
#include <windows.h>
#include <shellapi.h>
#include "presence.hpp"
#include "wasapi.hpp"
#include "profile_store.hpp"
#include "activity_link.hpp"
#include "timing_option.hpp"
#include <thread>
#include <string>
#include <vector>
#include <cassert>
#include <cwctype>
#include <memory>
using Microsoft::WRL::ComPtr;
using namespace typing;
namespace {
constexpr unsigned Update = WM_APP+7;
using namespace audio_io;
std::thread worker;
std::atomic<bool> stop{false}, adaptive{true}, erase{false};
std::atomic<unsigned> sampleStatus{0},trained{0};
std::atomic<bool> registered{false},restoredModel{false};
HWND mainWindow, label, button, match, progress, assist, extra;
std::atomic<bool> extraTaps{true};
std::atomic<MixMode> outputMix{MixMode::Personal};
std::atomic<bool> linked{false};
presence::Pending pending{};
HFONT font;
bool started = false;
bool cable(const std::wstring &name) {
    return name.find(L"cable input (")==0 && name.find(L"vb-audio virtual cable")!=std::wstring::npos;
}
ComPtr<IMMDevice> target(IMMDeviceEnumerator *devices) {
    ComPtr<IMMDeviceCollection> render;
    check(devices->EnumAudioEndpoints(eRender,DEVICE_STATE_ACTIVE,&render));
    UINT n=0; check(render->GetCount(&n));
    ComPtr<IMMDevice> selected;
    for (UINT i=0; i<n; i++) {
        ComPtr<IMMDevice> d;
        check(render->Item(i,&d));
        if (!cable(friendly(d.Get()))) continue;
        if (selected) throw NoCable;
        selected=d;
    }
    if (!selected) throw NoCable;
    return selected;
}
// Bound latency under clock drift. Only processed samples enter this queue.
struct Queue {
    float data[8192]{};
    unsigned head=0,count=0;
    double phase=0;
    bool ready=false;
    void put(float x) {
        if (count==8192) { head=(head+1)%8192; --count; }
        data[(head+count++)%8192]=x;
    }
    void write(float *dst,unsigned frames,unsigned channels,unsigned input,unsigned output) {
        if (!ready && count>=input/40) ready=true;
        double speed = double(input)/output *
            (1.+std::clamp((double(count)-input*.025)*.000003,-.003,.003));
        for (unsigned i=0;i<frames;++i) {
            float x=0;
            if (ready && count>=2) {
                x=data[head]+float(phase)*(data[(head+1)%8192]-data[head]);
                phase+=speed;
                unsigned step=unsigned(phase);
                phase-=step;
                head=(head+step)%8192;
                count-=step;
            } else if (ready) { ready=false; count=0; phase=0; }
            for(unsigned c=0;c<channels;++c) *dst++=c<2 ? x : 0.f;
        }
    }
};
void route() {
    ComPtr<IMMDeviceEnumerator> devices;
    check(CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_ALL,IID_PPV_ARGS(&devices)));
    auto dst=target(devices.Get());
    auto src=endpoint(devices.Get(),eCapture,eConsole);
    ComPtr<IPropertyStore> props;
    check(src->OpenPropertyStore(STGM_READ,&props),BadSource);
    PROPVARIANT form{};
    check(props->GetValue(PKEY_AudioEndpoint_FormFactor,&form),BadSource);
    bool mic = form.vt==VT_UI4 && (form.ulVal==Microphone || form.ulVal==Headset);
    PropVariantClear(&form);
    if (!mic) throw BadSource;
    auto name=friendly(src.Get());
    if (name.empty() || name.find(L"cable")!=std::wstring::npos || name.find(L"voicemeeter")!=std::wstring::npos)
        throw BadSource;
    auto sourceId=identifier(src.Get()), destId=identifier(dst.Get());
    auto validate = [&] {
        for (auto role:{eConsole,eMultimedia,eCommunications})
            if (identifier(endpoint(devices.Get(),eRender,role).Get())==destId) throw WrongDefault;
        if (identifier(endpoint(devices.Get(),eCapture,eConsole).Get())!=sourceId) throw Changed;
    };
    validate();
    Stream in,out;
    out.open(dst.Get(),false);
    in.open(src.Get(),true);
    ComPtr<IAudioCaptureClient> reader;
    ComPtr<IAudioRenderClient> writer;
    check(in.client->GetService(IID_PPV_ARGS(&reader)));
    check(out.client->GetService(IID_PPV_ARGS(&writer)));
    profiles::Source source;
    Engine filter(in.hz,int(in.channels),GetTickCount());
    if (!filter.valid()) throw Lost;
    Settings settings;
    std::vector<float> buffer(in.capacity*in.channels);
    float *p[]={buffer.data(),in.channels==2 ? buffer.data()+in.capacity : nullptr};
    Queue q;
    check(out.client->Start());
    check(in.client->Start());
    PostMessageW(mainWindow,Update,Running,0);
    auto last=GetTickCount64(), checked=last;
    while (!stop) {
        auto now=GetTickCount64();
        if (now-checked>500) { validate(); checked=now; }
        if (now-last>500) throw Lost;
        for (;;) {
            UINT n=0;
            check(reader->GetNextPacketSize(&n));
            if (!n || stop) break;
            BYTE *packet=nullptr;
            DWORD flags=0;
            UINT64 qpc=0;
            check(reader->GetBuffer(&packet,&n,&flags,nullptr,&qpc));
            uint64_t nowNs=presence::nowNs();
            if (!n || n>in.capacity) throw Lost;
            if (flags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY) {
                filter.reset(); q={}; pending.discard();
                if (!filter.valid()) throw Lost;
                trained=0; sampleStatus=0;
            }
            for (UINT i=0;i<n;++i)
                for (unsigned c=0;c<in.channels;++c)
                    p[c][i]=(flags&AUDCLNT_BUFFERFLAGS_SILENT) ? 0.f :
                         reinterpret_cast<const float*>(packet)[i*in.channels+c];
            check(reader->ReleaseBuffer(n));
            last=GetTickCount64();
            if (erase.exchange(false)) { filter.forget(); q={}; }
            if(source.apply(filter)) q={};
            settings.adaptive=adaptive.load();
            settings.extraTaps=extraTaps.load();
            settings.output=outputMix.load();
            PressBlock presses;
            settings.presses=nullptr;
            if (linked) {
                uint64_t t=(flags&AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR) ? 0 : qpc*100;
                pending.take(presses,presence::outputStart(t,nowNs,n,in.hz),n,in.hz);
                settings.presses=&presses;
            }
            filter.process(p,n,settings);
            sampleStatus=filter.status();
            restoredModel=filter.restoredAI();
            trained=filter.aiPercent();
            registered=filter.registered();
            for(unsigned i=0;i<n;++i) q.put(in.channels==2 ? .5f*(p[0][i]+p[1][i]) : p[0][i]);
        }
        UINT padding=0;
        check(out.client->GetCurrentPadding(&padding));
        unsigned targetFrames=std::min(out.capacity,out.hz/50);
        if (!stop && padding<targetFrames && (q.ready || q.count>=in.hz/40)) {
            UINT n=targetFrames-padding;
            BYTE *packet=nullptr;
            check(writer->GetBuffer(n,&packet));
            q.write(reinterpret_cast<float*>(packet),n,out.channels,in.hz,out.hz);
            check(writer->ReleaseBuffer(n,0));
        }
        Sleep(3);
    }
}
void run() {
    auto hr=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    State result=Off;
    try { check(hr); route(); }
    catch (State e) {result=e;}
    catch (...) {result=Lost;}
    if (SUCCEEDED(hr)) CoUninitialize();
    PostMessageW(mainWindow,Update,result,0);
}
const wchar_t *status(State s) {
    switch(s) {
    case Connecting: return L"연결을 확인하고 있습니다…";
    case Running: return L"연결됨  ·  기본 마이크 → TypeForge → CABLE Input";
    case BadSource: return L"Windows 기본 입력을 실제 마이크로 설정하세요.";
    case NoCable: return L"기본 VB-CABLE을 찾지 못했습니다. 아래 설치 안내를 확인하세요.";
    case FormatError: return L"마이크와 케이블 형식을 44.1 또는 48 kHz로 확인하세요.";
    case WrongDefault: return L"Windows 기본 출력과 통신 출력을 헤드폰이나 스피커로 바꾸세요.";
    case Changed: return L"기본 마이크가 바뀌어 중지했습니다. 확인 후 다시 시작하세요.";
    case Lost: return L"연결 중단  ·  장치 연결과 Windows 마이크 권한을 확인하세요.";
    default: return L"대기 중  ·  시작을 누르면 Windows 기본 마이크를 사용합니다.";
    }
}
HWND control(const wchar_t *kind, const wchar_t *title,int x,int y,int w,int h,int id=0,DWORD style=0) {
    HWND item=CreateWindowW(kind,title,WS_VISIBLE|WS_CHILD|style|(id?WS_TABSTOP:0),
        x,y,w,h,mainWindow,(HMENU)(INT_PTR)id,GetModuleHandleW(nullptr),nullptr);
    SendMessageW(item,WM_SETFONT,(WPARAM)font,TRUE);
    return item;
}
bool rememberCalls=false;
void setAssistance(bool on) {
    if (!on) linked=false;
    pending.discard();
    bool ok=presence::subscribe(mainWindow,on);
    linked=on && ok;
    SetWindowTextW(assist,linked ? L"입력 시각 직접 연동 끄기" :
        on ? L"연동 실패 · 기억한 설정 끄기" : rememberCalls ? L"입력 시각 직접 연동 끄기" : L"입력 시각 직접 연동 켜기");
}
LRESULT CALLBACK window(HWND win,UINT msg,WPARAM wp,LPARAM lp) {
    switch(msg) {
    case WM_INPUT:
        if (linked) presence::onInput(lp,pending);
        break;
    case WM_CREATE:
        mainWindow=win;
        font=CreateFontW(-16,0,0,0,FW_NORMAL,0,0,0,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,L"Malgun Gothic");
        label=control(L"STATIC",status(Off),22,20,565,36);
        button=control(L"BUTTON",L"통화용 마이크 시작",22,61,210,43,1);
        match=control(L"BUTTON",L"내 타건음 자동 보정 끄기",244,61,285,43,2);
        progress=control(L"STATIC",L"시작하면 등록한 음색을 불러옵니다. 미등록 시 자동 보정합니다.",22,119,565,36);
        control(L"STATIC",L"처음 한 번  ·  VB-CABLE을 설치하고 디스코드의 음성 및 비디오에서\r\n입력 장치를 CABLE Output으로 선택하세요.\r\n\r\n이 연결은 OBS와 별개입니다. OBS 음소거로 통화가 차단되지 않습니다.\r\n비밀 입력 전 이 창에서 통화 연결을 중지하세요.",22,162,560,129);
        control(L"BUTTON",L"VB-CABLE 공식 설치 안내 열기",22,298,291,36,3);
        assist=control(L"BUTTON",L"입력 시각 직접 연동 켜기",22,347,290,36,4);
        extra=control(L"BUTTON",L"연동 중 위장음 추가",330,347,245,36,7,BS_AUTOCHECKBOX);
        SendMessageW(extra,BM_SETCHECK,BST_CHECKED,0);
        rememberCalls=timing::read(timing::App::Calls);
        if(rememberCalls)SetWindowTextW(assist,L"입력 시각 직접 연동 끄기");
        control(L"STATIC",L"통화 연결 중 다른 앱의 키 누름에도 반응합니다. 켜거나 끈 선택을 기억합니다.\r\n추가음은 마지막 입력 뒤 최대 1.1초까지 나며 간격이 드러날 수 있습니다.",22,395,570,59);
        control(L"BUTTON",L"내 키보드 등록 · 변경",22,453,262,38,5);
        control(L"BUTTON",L"기준 음색으로 복구",296,453,262,38,6);
        control(L"STATIC",L"마이크 처리 방식",22,514,159,28);
        {
            HWND output=control(L"COMBOBOX",L"",184,510,374,146,8,CBS_DROPDOWNLIST|WS_VSCROLL);
            for (auto text:{L"E · 개인화 로컬 AI + 균형 위장음",L"C · 원음 유지 + 약한 위장음",L"D · 원음 유지 + 균형 위장음",L"기존 억제 방식 · 0.11.0"})
                SendMessageW(output,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(text));
            SendMessageW(output,CB_SETCURSEL,0,0);
        }
        control(L"STATIC",L"E는 자동 보정을 켜고 말없이 타이핑해 학습하세요. C와 D는 원음을 유지합니다.",22,554,570,40);
        SetTimer(win,1,300,nullptr);
        return 0;
    case WM_COMMAND:
        if (LOWORD(wp)==8 && HIWORD(wp)==CBN_SELCHANGE) {
            auto choice=SendDlgItemMessageW(win,8,CB_GETCURSEL,0,0);
            outputMix=choice==0 ? MixMode::Personal : choice==1 ? MixMode::Soft : choice==2 ? MixMode::Balanced : MixMode::Filtered;
        }
        if (LOWORD(wp)==1) {
            if (started) {
                if (linked) setAssistance(false);
                EnableWindow(assist,FALSE);
                stop=true;
                EnableWindow(button,FALSE);
                EnableWindow(match,FALSE);
            } else {
                registered=false;
                stop=false;
                trained=0; sampleStatus=0;
                SetWindowTextW(label,status(Connecting));
                EnableWindow(button,FALSE);
                try { worker=std::thread(run); }
                catch (...) {PostMessageW(win,Update,Lost,0);}
            }
        }
        if (LOWORD(wp)==2) {
            adaptive=!adaptive.load();
            if (!adaptive) { erase=true; trained=0; sampleStatus=0; }
            SetWindowTextW(match,adaptive ? L"내 타건음 자동 보정 끄기" : L"내 타건음 자동 보정 켜기");
            SetWindowTextW(progress,adaptive ? L"타건음의 음색 특징을 메모리에 모아 새 위장음을 합성합니다." : L"자동 보정 꺼짐 · 기본음 사용");
        }
        if (LOWORD(wp)==7 && HIWORD(wp)==BN_CLICKED)
            extraTaps=SendMessageW(extra,BM_GETCHECK,0,0)==BST_CHECKED;
        if (LOWORD(wp)==4) {
            bool next=!rememberCalls;
            bool saved=timing::write(timing::App::Calls,next);
            rememberCalls=next && saved;
            if(started && !stop)setAssistance(rememberCalls);
            else SetWindowTextW(assist,rememberCalls ? L"입력 시각 직접 연동 끄기" : L"입력 시각 직접 연동 켜기");
            if(!saved)MessageBoxW(win,L"설정을 저장하지 못했습니다. 지금은 연동을 껐습니다. 다시 시작할 때 설정을 확인하세요.",L"TypeForge",MB_ICONWARNING);
        }
        if (LOWORD(wp)==5 && !presence::wizard()) MessageBoxW(win,L"등록 프로그램을 확인하세요. ZIP을 모두 풀고 다시 시도하세요.",L"TypeForge",MB_ICONWARNING);
        if (LOWORD(wp)==6) {
            if(started && registered) erase=true;
            else MessageBoxW(win,L"등록을 완료한 후 자동 보정을 켜고 통화 연결을 시작하세요.",L"TypeForge",MB_OK);
        }
        if (LOWORD(wp)==3) ShellExecuteW(win,L"open",L"https://vb-audio.com/Cable/",nullptr,nullptr,SW_SHOWNORMAL);
        return 0;
    case Update:
        started=wp==Running;
        if (!started && linked) setAssistance(false);
        if(started && !stop && rememberCalls && !linked)setAssistance(true);
        EnableWindow(assist,TRUE);
        if (!started && worker.joinable()) worker.join();
        SetWindowTextW(button,started?L"통화 연결 중지":L"통화용 마이크 시작");
        SetWindowTextW(label,status(State(wp)));
        EnableWindow(button,TRUE);
        EnableWindow(match,TRUE);
        if(!started) SetWindowTextW(progress,adaptive ? L"시작하면 등록한 음색을 불러옵니다. 미등록 시 자동 보정합니다." : L"자동 보정 꺼짐 · 기본음 사용");
        return 0;
    case WM_TIMER:
        if(started) {
            unsigned s=sampleStatus.load();
            auto count=std::to_wstring(Calibration::size(s))+L"개";
            std::wstring text;
            if (!adaptive) text=L"자동 보정 꺼짐 · 기본음 사용";
            else if (registered && Calibration::ready(s) && Calibration::size(s)>=12) text=L"등록 음색 100% 적용 중 · 기준 12개 · 실시간 보정 "+std::to_wstring(Calibration::size(s)-12)+L"개";
            else if (Calibration::ready(s)) text=L"개인화 합성 "+std::to_wstring(Calibration::percent(s))+L"% 적용 중 · 음색 "+count+L" · 자동 교체 중";
            else if (Calibration::seconds(s)==8) text=L"8/8초 · "+count+L" · 합성에 쓸 음색 8개를 기다리는 중";
            else text=L"자동 보정 "+std::to_wstring(Calibration::seconds(s))+L"/8초 · "+count+L" · 자연스럽게 타이핑하세요.";
            if (adaptive && outputMix==MixMode::Personal)
                text=(restoredModel && trained==100 ? std::wstring(L"저장한 개인화 AI 적용 중") : L"로컬 AI 학습 "+std::to_wstring(trained.load())+L"%")+L" · 합성 "+std::to_wstring(Calibration::percent(s))+L"%";
            SetWindowTextW(progress,text.c_str());
        }
        return 0;
    case WM_DESTROY:
        if (linked) setAssistance(false);
        stop=true;
        if(worker.joinable())worker.join();
        DeleteObject(font);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(win,msg,wp,lp);
}
int selfTest(){
    if (!cable(L"cable input (vb-audio virtual cable)") || cable(L"speakers") ||
        cable(L"cable output (vb-audio virtual cable)") || cable(L"cable input (unrelated)")) return 1;
    for (unsigned input:{44100u,48000u}) for (unsigned output:{44100u,48000u}) {
        Queue q;
        float frames[480*2]{};
        for (int block=0;block<2000;++block) {
            for (unsigned j=0;j<input/100;++j) q.put(.25f);
            q.write(frames,output/100,2,input,output);
            if (block<2 && frames[17]!=0) return 4;
            if (block>5 && (!q.ready || q.count>input/12 || frames[17]!=.25f)) return 2;
        }
        q={};
        q.write(frames,480,2,input,output);
        for(float v:frames) if(v!=0) return 3;
    }
    return 0;
}
}
int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,LPWSTR args,int) {
    if (*args) return wcsncmp(args,L"--self-test",11)==0 ? selfTest() : 4;
    HANDLE instanceLock=CreateMutexW(nullptr,FALSE,L"Local\\TypingPrivacyCalls060");
    if (!instanceLock || GetLastError()==ERROR_ALREADY_EXISTS) {
        MessageBoxW(nullptr,L"이미 실행 중인 통화용 창을 확인하세요.",L"TypeForge",MB_OK);
        return 1;
    }
    WNDCLASSW wc{};
    wc.hInstance=instance;
    wc.lpszClassName=L"TypingPrivacyCalls";
    wc.hCursor=LoadCursorW(nullptr,MAKEINTRESOURCEW(32512));
    wc.hbrBackground=(HBRUSH)(COLOR_BTNFACE+1);
    wc.lpfnWndProc=window;
    if(!RegisterClassW(&wc)) return 1;
    auto win=CreateWindowW(wc.lpszClassName,L"TypeForge 0.14.0 Beta 2   |   디스코드 · 통화용",
        WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX|WS_VISIBLE,CW_USEDEFAULT,CW_USEDEFAULT,
        615,635,nullptr,nullptr,instance,nullptr);
    if(!win)return 1;
    if(profiles::Store().firstRun()) presence::wizard();
    MSG m;
    while (GetMessageW(&m,nullptr,0,0)>0)
        if (!IsDialogMessageW(win,&m)) { TranslateMessage(&m); DispatchMessageW(&m); }
    CloseHandle(instanceLock);
    return 0;
}
