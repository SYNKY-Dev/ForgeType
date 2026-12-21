// SPDX-License-Identifier: GPL-2.0-or-later
// Standalone registration and local preview. No keyboard subscription,
// text input field, audio file, network or OBS audio routing.
#include "enrollment.hpp"
#include "profile_store.hpp"
#include "wasapi.hpp"
#include <commctrl.h>
#pragma comment(linker,"/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")
#include <mmsystem.h>
#include <vector>
#include <cstdio>
#include <memory>
#include <cstring>
using namespace typing;
using namespace audio_io;
namespace {
constexpr wchar_t title[]=L"ForgeType 0.14.0 Beta 1  |  방송 전 개인화";
constexpr wchar_t prompt[]=L"오늘 방송은 평소보다 조금 일찍 시작하려고 해요. 다들 저녁은 드셨나요?\r\n"
    L"친구들과 재미있는 게임을 한 뒤에 채팅을 읽어 볼게요. 내일은 7시 30분에 만나요!";
struct Capture {
    Stream in;
    ComPtr<IAudioCaptureClient> reader;
    std::unique_ptr<Enrollment> scan;
    ULONGLONG last=0;
    bool received=false;
    void begin(IMMDevice *device) {
        in.open(device,true,2500000);
        check(in.client->GetService(IID_PPV_ARGS(&reader)));
        scan=std::make_unique<Enrollment>(in.hz,in.channels);
        if(!scan->running()) throw FormatError;
        check(in.client->Start());
        last=GetTickCount64();
    }
    void read() {
        if(GetTickCount64()-last>2000) throw Lost;
        while(scan->running()) {
            UINT n=0;
            check(reader->GetNextPacketSize(&n));
            if(!n) break;
            BYTE *packet=nullptr;
            DWORD flags=0;
            check(reader->GetBuffer(&packet,&n,&flags,nullptr,nullptr));
            bool gap=received && (flags&AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY);
            if(!gap) scan->feed((flags&AUDCLNT_BUFFERFLAGS_SILENT) ? nullptr :
                                reinterpret_cast<const float*>(packet),n);
            check(reader->ReleaseBuffer(n));
            if(gap) throw Lost;
            received=true;
            last=GetTickCount64();
        }
    }
};
struct Wave {
    char riff[4]={'R','I','F','F'};
    DWORD size=36+3*48000*2;
    char fmt[8]={'W','A','V','E','f','m','t',' '};
    DWORD length=16;
    WORD format=1, channels=1;
    DWORD rate=48000, bytes=96000;
    WORD align=2,bits=16;
    char chunk[4]={'d','a','t','a'};
    DWORD count=3*48000*2;
    short pcm[3*48000]{};
};
static_assert(offsetof(Wave,pcm)==44);
bool guided=false;
int outcome=0;
struct Window {
    HWND win{},device{},meter{},step{},bar{},sentence{},message{},start{},listen{},save{},clear{},skip{},header{},second{},third{};
    HBRUSH paper=CreateSolidBrush(RGB(248,250,253));
    HFONT normal{},bold{},heading{};
    profiles::Store store;
    profiles::Profile original{},candidate{};
    HWND again{},tones{},notice{};
    bool saved=false,ready=false,typingNow=false;
    std::vector<ComPtr<IMMDevice>> devices;
    std::unique_ptr<Capture> mic;
    std::unique_ptr<Wave> wave;
    HWND add(const wchar_t *kind,const wchar_t *text,int x,int y,int w,int h,
             int id=0,DWORD extra=0,HFONT font=nullptr) {
        auto obj=CreateWindowW(kind,text,WS_CHILD|WS_VISIBLE|extra|(id?WS_TABSTOP:0),
            x,y,w,h,win,(HMENU)(INT_PTR)id,GetModuleHandleW(nullptr),nullptr);
        SendMessageW(obj,WM_SETFONT,(WPARAM)(font?font:normal),TRUE);
        return obj;
    }
    static HFONT makeFont(int px,int weight) {
        return CreateFontW(-px,0,0,0,weight,0,0,0,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,L"Malgun Gothic");
    }
    void listInputs() {
        SendMessageW(device,CB_RESETCONTENT,0,0);
        devices.clear();
        ComPtr<IMMDeviceEnumerator> sys;
        check(CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_ALL,IID_PPV_ARGS(&sys)));
        ComPtr<IMMDeviceCollection> items;
        check(sys->EnumAudioEndpoints(eCapture,DEVICE_STATE_ACTIVE,&items));
        UINT count=0;
        check(items->GetCount(&count));
        std::wstring preferred;
        try {preferred=identifier(endpoint(sys.Get(),eCapture,eConsole).Get());} catch(State) {}
        int selected=0;
        for(UINT i=0;i<count;++i) {
            ComPtr<IMMDevice> item;
            check(items->Item(i,&item));
            auto text=friendly(item.Get());
            if(text.empty() || text.find(L"cable output")!=std::wstring::npos) continue;
            if(identifier(item.Get())==preferred) {
                selected=int(devices.size());
                text=L"[기본] "+text;
            }
            devices.push_back(item);
            SendMessageW(device,CB_ADDSTRING,0,(LPARAM)text.c_str());
        }
        if(!devices.empty()) SendMessageW(device,CB_SETCURSEL,selected,0);
    }
    void controls() {
        EnableWindow(device,!mic);
        EnableWindow(listen,!mic && (ready ? candidate.tones==12 : saved && original.tones==12));
        EnableWindow(again,!mic);
        EnableWindow(save,!mic && ready);
        EnableWindow(clear,!mic && store.present());
        SetWindowTextW(start,mic ? L"측정 중지" : ready ? L"다시 측정" : L"등록 시작");
        if(!mic && !ready && saved && original.tones==12)SetWindowTextW(start,L"다시 학습");
        SendMessageW(start,BM_SETSTYLE,!mic && !ready ? BS_DEFPUSHBUTTON : BS_PUSHBUTTON,TRUE);
        SendMessageW(save,BM_SETSTYLE,ready ? BS_DEFPUSHBUTTON : BS_PUSHBUTTON,TRUE);
        SetWindowTextW(skip,ready ? L"저장 없이 닫기" : saved ? L"기존 설정 사용" : L"나중에 하기");
        EnableWindow(skip,!mic);
    }
    void init(HWND parent) {
        win=parent;
        normal=makeFont(16,FW_NORMAL); bold=makeFont(17,FW_BOLD); heading=makeFont(25,FW_BOLD);
        header=add(L"STATIC",L"내 키보드에 맞게 학습하기",24,19,580,38,0,0,heading);
        add(L"STATIC",L"방송 때 쓰는 마이크를 고른 뒤 음악을 끄고 말소리가 없는 곳에서 시작하세요.\r\n"
            L"약 2분 걸립니다. 입력한 글자와 녹음은 저장하지 않습니다.",25,65,655,54);
        device=add(L"COMBOBOX",L"",25,126,470,260,10,CBS_DROPDOWNLIST|WS_VSCROLL);
        add(L"STATIC",L"입력",513,129,50,28);
        meter=add(PROGRESS_CLASSW,L"",572,132,99,17);
        step=add(L"STATIC",L"등록 시작을 누르고 3초간 손을 떼세요.",25,176,645,30,0,0,bold);
        bar=add(PROGRESS_CLASSW,L"",25,211,444,17);
        tones=add(PROGRESS_CLASSW,L"",482,211,189,17);
        SendMessageW(tones,PBM_SETRANGE32,0,12);
        second=add(L"STATIC",L"‘지금 입력하세요’가 뜨면 아래 문장을 반복해서 쳐 주세요.",25,248,650,31,0,0,bold);
        sentence=add(L"STATIC",prompt,25,290,650,66,0,SS_NOPREFIX);
        notice=add(L"STATIC",L"오타도 괜찮습니다. 글자는 화면에 표시되지 않습니다.",25,358,650,30);
        message=add(L"STATIC",L"",25,400,650,60);
        third=add(L"STATIC",L"학습이 끝나면 미리 듣고 ‘저장 및 완료’를 누르세요.",25,465,645,30,0,0,bold);
        start=add(L"BUTTON",L"등록 시작",25,505,143,44,1);
        listen=add(L"BUTTON",L"미리 듣기",178,505,135,44,2);
        save=add(L"BUTTON",L"저장 및 완료",323,505,161,44,3);
        skip=add(L"BUTTON",L"건너뛰기",494,505,177,44,4);
        clear=add(L"BUTTON",L"등록 지우기",25,569,142,34,5);
        again=add(L"BUTTON",L"기존 음색에 이어서 등록",184,570,452,32,6,BS_AUTOCHECKBOX);
        ShowWindow(again,SW_HIDE);
        auto state=store.load(original);
        saved=state==profiles::State::Valid;
        if(saved && original.tones<12){
            ShowWindow(again,SW_SHOW); SendMessageW(again,BM_SETCHECK,BST_CHECKED,0);
        }
        SetWindowTextW(message,saved ? (original.model.schema ?
            (original.tones==12 ? L"저장된 AI와 음색이 있습니다. 다시 저장하기 전까지 유지됩니다." :
             L"저장된 AI가 있습니다. 같은 장비는 이어서 등록하고 장비를 바꿨다면 체크를 해제하세요.") :
             L"이전 버전 음색을 사용 중입니다. AI도 저장하려면 다시 등록하세요.") :
            state==profiles::State::Empty ? L"음색 12개와 AI 100%를 각각 확인합니다. 예문이 끝나면 반복해 주세요." :
            L"저장 자료를 읽지 못했습니다. 새로 등록하거나 건너뛰세요.");
        try { listInputs(); } catch(...) {devices.clear();}
        if(devices.empty()) SetWindowTextW(message,L"사용 가능한 마이크가 없습니다. 연결 후 등록 시작으로 다시 확인하세요.");
        controls();
    }
    void stop() {
        KillTimer(win,1);
        mic.reset();
        SendMessageW(meter,PBM_SETPOS,0,0);
        controls();
    }
    void fail(const wchar_t *why) {
        stop();
        SetWindowTextW(step,L"측정을 멈췄습니다.");
        SetWindowTextW(notice,L"다시 시작하면 처음부터 측정합니다.");
        SetWindowTextW(message,why);
    }
    void begin() {
        PlaySoundW(nullptr,nullptr,0);
        if(devices.empty()) listInputs();
        int index=int(SendMessageW(device,CB_GETCURSEL,0,0));
        if(index<0 || size_t(index)>=devices.size()) throw BadSource;
        mic=std::make_unique<Capture>();
        mic->begin(devices[index].Get());
        if(saved && original.tones<12 && SendMessageW(again,BM_GETCHECK,0,0)==BST_CHECKED)
            mic->scan->resume(original.keyboard,original.tones,original.model);
        typingNow=false;
        ready=false;
        candidate={};
        controls();
        SetFocus(win);
        SetWindowTextW(message,L"주변 소음을 측정하고 있습니다. 잠시 손을 떼고 기다리세요.");
        SetWindowTextW(step,L"1   주변 소음 측정 중  ·  3초");
        SendMessageW(bar,PBM_SETPOS,0,0);
        SendMessageW(tones,PBM_SETPOS,0,0);
        SetWindowTextW(notice,L"조용히 기다려 주세요. 입력할 때 알려 드립니다.");
        if(!SetTimer(win,1,15,nullptr)) throw Lost;
    }
    void tick() {
        if(!mic) return;
        mic->read();
        auto &s=*mic->scan;
        SendMessageW(meter,PBM_SETPOS,int(std::min(100.f,1000*s.inputLevel())),0);
        if(s.stage()==Enrollment::Quiet) {
            wchar_t wait[80];swprintf_s(wait,L"주변 소리 확인 중   ·   %u초 뒤에 시작합니다",(399-s.elapsed())/100);
            SetWindowTextW(step,wait);
            SendMessageW(bar,PBM_SETPOS,s.elapsed()/3,0);
            return;
        }
        if(s.stage()==Enrollment::Loud) {
            fail(L"주변 소리가 너무 큽니다. 음악이나 말소리를 멈추고 다시 시작하세요.");
            return;
        }
        if(s.stage()==Enrollment::Timeout) {
            fail(s.voiced() ? L"말소리나 배경음이 많아 저장하지 않았습니다. 조용할 때 다시 시도하세요." :
                s.signals()<80 ? L"입력 시점이 부족합니다. 이 창을 선택하고 예문을 입력하세요." :
                L"AI 학습에 사용할 깨끗한 소리가 부족합니다. 마이크 위치와 입력 음량을 확인하세요.");
            return;
        }
        if(!typingNow) {
            typingNow=true;
            SetWindowTextW(step,L"지금 입력하세요   ·   아래 문장을 반복해 주세요.");
        }
        auto count=Calibration::size(s.status());
        SendMessageW(bar,PBM_SETPOS,s.aiPercent(),0);
        SendMessageW(tones,PBM_SETPOS,count,0);
        wchar_t received[160];
        if(GetFocus()!=win)SetWindowTextW(notice,L"이 창의 빈 곳을 클릭하고 입력을 계속하세요.");
        else {
            swprintf_s(received,L"입력 확인  %u회    ·    글자는 표시되지 않습니다. 오타도 괜찮습니다.",s.signals());
            SetWindowTextW(notice,received);
        }
        if(s.model()){
            candidate.model=*s.model();
            candidate.keyboard=s.tones();
            candidate.tones=s.accepted();
            ready=candidate.valid();
            stop();
            SetWindowTextW(step,L"학습이 끝났습니다   ·   마이크를 껐습니다.");
            SetWindowTextW(notice,L"아래의 ‘저장 및 완료’를 눌러 이번에 학습한 내용을 저장하세요.");
            SetFocus(win);
            SetWindowTextW(message,candidate.tones==12 ?
                L"음색 12개와 개인화 AI가 준비됐습니다. 헤드폰으로 위장음을 확인한 뒤 저장하세요." :
                L"AI가 준비됐습니다. 음색은 다음 등록 때 이어서 모을 수 있습니다.\r\n12개를 채우기 전에는 자동 보정을 사용합니다.");
            return;
        }
        if(s.elapsed()%5<2) {
            wchar_t text[256];
            swprintf_s(text,L"개인화 AI %u%%    ·    음색 %u / 12개    ·    남은 시간 최대 %u초\r\n%s",
                s.aiPercent(),count,(12399-s.elapsed())/100,
                s.elapsed()>800 && !s.signals() ? L"이 창을 클릭하고 예문을 입력하세요." :
                s.voiced() ? L"말소리 또는 음악이 들립니다. 주변을 조용하게 해 주세요." :
                s.elapsed()>1100 && s.inputLevel()<.0001f ? L"입력이 약합니다. 마이크와 음소거 상태를 확인하세요." :
                L"말없이 계속 타이핑하세요. 문장을 다 쓰면 처음부터 반복하세요.");
            SetWindowTextW(message,text);
        }
    }
    void action(int cmd) {
        if(cmd==4) { if(!mic) SendMessageW(win,WM_CLOSE,0,0); return; }
        if(cmd==1) {
            if(mic) fail(L"다시 시작하거나 저장 없이 닫을 수 있습니다.");
            else begin();
            return;
        }
        if(mic) return;
        if(cmd==2 && (ready || saved)) {
            PlaySoundW(nullptr,nullptr,0);
            wave=std::make_unique<Wave>();
            preview((ready?candidate:original).keyboard,wave->pcm,3*48000,GetTickCount());
            if(!PlaySoundW(reinterpret_cast<LPCWSTR>(wave.get()),nullptr,SND_ASYNC|SND_MEMORY|SND_NODEFAULT))
                MessageBoxW(win,L"기본 출력 장치와 볼륨을 확인하세요.",title,MB_ICONWARNING);
        }
        if(cmd==3 && ready) {
            if(saved && (original.tones>candidate.tones || original.model.rate!=candidate.model.rate) &&
                MessageBoxW(win,L"기존 프로필을 새 학습 결과로 교체할까요? 저장한 음색 수나 마이크 형식이 달라집니다.",title,
                    MB_YESNO|MB_DEFBUTTON2|MB_ICONQUESTION)!=IDYES)return;
            if(!store.save(candidate)) {
                MessageBoxW(win,L"프로필을 저장할 수 없습니다. Windows 계정과 저장 공간을 확인하세요.",title,MB_ICONWARNING);
                return;
            }
            PlaySoundW(nullptr,nullptr,0);
            outcome=candidate.tones==12?10:11;
            if(!guided)MessageBoxW(win,L"이 PC에 저장했습니다. OBS의 ForgeType 필터에서 ‘저장한 개인화 AI 적용 중’을 확인하세요.",title,MB_OK);
            DestroyWindow(win);
            return;
        }
        if(cmd==5 && store.present() && MessageBoxW(win,L"이 계정에서 OBS와 통화 앱이 함께 쓰는 개인화 AI와 기준 음색을 지울까요?\n이후에는 자동 보정으로 돌아갑니다.",title,
                                                  MB_YESNO|MB_DEFBUTTON2|MB_ICONQUESTION)==IDYES) {
            if(!store.remove()) {MessageBoxW(win,L"등록을 지우지 못했습니다.",title,MB_ICONWARNING);return;}
            PlaySoundW(nullptr,nullptr,0);
            saved=false;
            original={};
            ShowWindow(again,SW_HIDE);
            SetWindowTextW(message,L"기존 등록을 지웠습니다. 다시 등록하거나 창을 닫으세요.");
            controls();
        }
    }
    void close() {
        PlaySoundW(nullptr,nullptr,0);
        mic.reset();
        DeleteObject(normal);DeleteObject(bold);DeleteObject(heading);
    }
} ui;

LRESULT CALLBACK window(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
    try {
        switch(msg) {
        case WM_CREATE: ui.init(w); return 0;
        case WM_CTLCOLORSTATIC: {
            auto item=reinterpret_cast<HWND>(lp);
            auto dc=reinterpret_cast<HDC>(wp);
            bool accent=(item==ui.step || item==ui.second || item==ui.third);
            SetTextColor(dc,accent ? RGB(24,86,168) :
                item==ui.header || item==ui.sentence ? RGB(22,38,63) : RGB(60,79,109));
            SetBkMode(dc,TRANSPARENT);
            return reinterpret_cast<LRESULT>(ui.paper);
        }
        case WM_COMMAND: if(HIWORD(wp)==BN_CLICKED) ui.action(LOWORD(wp)); return 0;
        case WM_TIMER: ui.tick(); return 0;
        case WM_CLOSE:
            if((ui.mic || ui.ready) && MessageBoxW(w,L"현재 학습을 저장하지 않고 닫을까요?",title,MB_YESNO|MB_DEFBUTTON2|MB_ICONQUESTION)!=IDYES)return 0;
            if(ui.saved) outcome=12;
            DestroyWindow(w);return 0;
        case WM_LBUTTONDOWN: if(ui.mic)SetFocus(w);return 0;
        case WM_KEYDOWN:
            if(ui.mic && GetFocus()==w && !(lp & (1L<<30)))ui.mic->scan->signal();
            return 0;
        case WM_CHAR: return 0;
        case WM_DESTROY: ui.close(); PostQuitMessage(0); return 0;
        }
    } catch(State s) {
        ui.fail(s==FormatError ? L"마이크를 44.1 또는 48 kHz 모노나 스테레오로 설정하세요." :
            L"마이크에 연결하지 못했거나 입력이 끊겼습니다. 장치와 Windows 권한을 확인하세요.");
    } catch(...) {
        if(msg==WM_CREATE) return -1;
        ui.fail(L"등록을 중지했습니다. 창을 닫고 다시 시도하세요.");
    }
    return DefWindowProcW(w,msg,wp,lp);
}
int show(HINSTANCE instance, bool test) {
    INITCOMMONCONTROLSEX controls{sizeof(controls),ICC_PROGRESS_CLASS};
    InitCommonControlsEx(&controls);
    WNDCLASSW wc{};
    wc.hInstance=instance;
    wc.lpszClassName=L"TypingPrivacyKeyboard0140B1";
    wc.hCursor=LoadCursorW(nullptr,MAKEINTRESOURCEW(32512));
    wc.hbrBackground=ui.paper;
    wc.lpfnWndProc=window;
    if(!RegisterClassW(&wc)) return 1;
    DWORD style=WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX;
    RECT rect{0,0,698,624};
    AdjustWindowRect(&rect,style,FALSE);
    auto win=CreateWindowW(wc.lpszClassName,title,style,CW_USEDEFAULT,CW_USEDEFAULT,
        rect.right-rect.left,rect.bottom-rect.top,nullptr,nullptr,instance,nullptr);
    if(!win)return 2;
    if(test) {
        if(ui.mic || !ui.start || !ui.device || !ui.save || !ui.bar || IsWindowEnabled(ui.save)) return 3;
        ui.action(4);
        return 0;
    }
    ui.store.seen();
    ShowWindow(win,SW_SHOWNORMAL);
    MSG m;
    while(GetMessageW(&m,nullptr,0,0)>0) {
        if((ui.mic || ui.ready) && m.hwnd==win && m.message==WM_KEYDOWN && m.wParam!=VK_TAB) {DispatchMessageW(&m);continue;}
        if(ui.mic || !IsDialogMessageW(win,&m)) {TranslateMessage(&m);DispatchMessageW(&m);}
    }
    return 0;
}
}
int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,LPWSTR args,int) {
    bool test=wcscmp(args,L"--self-test")==0;
    guided=wcscmp(args,L"--guided")==0;
    if(*args && !test && !guided) return 4;
    HANDLE mutex=test?nullptr:CreateMutexW(nullptr,FALSE,L"Local\\TypingPrivacyKeyboard0140B1");
    if(!test && (!mutex || GetLastError()==ERROR_ALREADY_EXISTS)) {
        if(auto w=FindWindowW(L"TypingPrivacyKeyboard0140B1",nullptr)) {
            ShowWindow(w,SW_RESTORE);
            SetForegroundWindow(w);
        }
        return 0;
    }
    HRESULT hr=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    int code=show(instance,test);
    ui.devices.clear();
    DeleteObject(ui.paper);
    if(SUCCEEDED(hr)) CoUninitialize();
    if(mutex) CloseHandle(mutex);
    return code ? code : guided ? outcome : 0;
}
