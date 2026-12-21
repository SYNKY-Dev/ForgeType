// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <obs-frontend-api.h>
#include <windows.h>
#include <utility>
#include <vector>
#include <string>
#include <commctrl.h>

namespace quick {
enum class Result { Added, Existing, Disabled, Conflict, Ambiguous, Unsupported, Failed, Busy, Cancelled };
using Devices=std::vector<obs_source_t *>;
using Picker=int(*)(const Devices &);
inline std::wstring label(obs_source_t *s) {
    const char *name=obs_source_get_name(s);
    if(!name || !*name)return L"이름 없는 마이크";
    int sz=MultiByteToWideChar(CP_UTF8,0,name,-1,nullptr,0);
    if(sz<2)return L"마이크";
    std::wstring result(size_t(sz),0);
    MultiByteToWideChar(CP_UTF8,0,name,-1,result.data(),sz);
    result.pop_back();
    for(auto &c:result)if(c<32)c=L' ';
    return result;
}
inline int choose(const Devices &items) {
    auto lib=LoadLibraryExW(L"comctl32.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    auto dialog=lib ? reinterpret_cast<decltype(&TaskDialogIndirect)>(GetProcAddress(lib,"TaskDialogIndirect")) : nullptr;
    HRESULT hr=E_FAIL; int chosen=0;
    if(dialog && items.size()<=7){
        std::vector<std::wstring> txt(items.size());
        std::vector<TASKDIALOG_BUTTON> buttons(items.size());
        for(unsigned i=0;i<items.size();++i){
            txt[i]=label(items[i]);
            buttons[i]={100+int(i),txt[i].c_str()};
        }
        TASKDIALOGCONFIG cfg{}; cfg.cbSize=sizeof cfg;
        cfg.hwndParent=GetActiveWindow();
        cfg.dwFlags=TDF_USE_COMMAND_LINKS|TDF_ALLOW_DIALOG_CANCELLATION;
        cfg.dwCommonButtons=TDCBF_CANCEL_BUTTON;
        cfg.pszWindowTitle=L"ForgeType  ·  OBS 적용";
        cfg.pszMainInstruction=L"방송에 사용하는 마이크를 골라 주세요";
        cfg.pszContent=L"선택한 마이크 한 곳에만 필터를 추가합니다. 나중에 OBS 도구 메뉴에서 다시 열 수 있습니다.";
        cfg.cButtons=UINT(buttons.size());cfg.pButtons=buttons.data();
        hr=dialog(&cfg,&chosen,nullptr,nullptr);
    }
    if(lib)FreeLibrary(lib);
    if(SUCCEEDED(hr))return chosen>=100 ? chosen-100 : -1;
    for(unsigned i=0;i<items.size();++i) {
        std::wstring ask=L"‘"+label(items[i])+L"’에 ForgeType을 적용할까요?\n\n‘아니요’를 누르면 다음 마이크를 확인합니다.";
        int id=MessageBoxW(GetActiveWindow(),ask.c_str(),L"방송용 마이크 선택",MB_YESNOCANCEL|MB_ICONQUESTION);
        if(id==IDYES)return int(i);
        if(id!=IDNO)break;
    }
    return -1;
}
inline Result attach(Picker pick=nullptr, bool(*allowed)()=nullptr) {
    auto *audio = obs_get_audio();
    if (!audio || (audio_output_get_sample_rate(audio) != 44100 && audio_output_get_sample_rate(audio) != 48000)
        || audio_output_get_channels(audio)<1 || audio_output_get_channels(audio)>2) return Result::Unsupported;
    struct Search {
        Devices list;
        bool failed=false;
        ~Search(){for(auto *s:list) obs_source_release(s);}
    } found;
    obs_enum_sources([](void *data,obs_source_t *source) {
        auto &s=*static_cast<Search*>(data);
        if(!obs_source_removed(source) && !obs_obj_invalid(source) &&
           !std::strcmp(obs_source_get_unversioned_id(source),"wasapi_input_capture")) {
            auto *ref=obs_source_get_ref(source);
            if(!ref){s.failed=true;return false;}
            try{s.list.push_back(ref);}catch(...){obs_source_release(ref);s.failed=true;return false;}
        }
        return true;
    },&found);
    if(found.failed)return Result::Failed;
    if(found.list.empty() || (found.list.size()>1 && !pick))return Result::Ambiguous;
    int index=0;
    if(found.list.size()>1)index=pick(found.list);
    if(index<0 || size_t(index)>=found.list.size())return Result::Cancelled;
    auto *mic=found.list[index];
    if(obs_source_removed(mic) || obs_obj_invalid(mic))return Result::Failed;
    if(allowed && !allowed())return Result::Busy;
    Result current = Result::Added;
    obs_source_enum_filters(mic, [](obs_source_t *, obs_source_t *item, void *data) {
        auto &result = *static_cast<Result *>(data);
        const auto *id = obs_source_get_unversioned_id(item);
        if (!std::strcmp(id,"keyveil_audio_filter")) result = Result::Conflict;
        if (!std::strcmp(id,"typing_privacy") && result != Result::Conflict)
            result = obs_source_enabled(item) ? Result::Existing : Result::Disabled;
    }, &current);
    if (current != Result::Added) return current;
    auto *filter = obs_source_create_private("typing_privacy",
        !std::strncmp(obs_get_locale(),"ko",2) ? "ForgeType" : "ForgeType", nullptr);
    if (!filter) return Result::Failed;
    bool ok = !obs_obj_invalid(filter);
    if (ok) {
        obs_source_filter_add(mic, filter);
        ok = obs_filter_get_parent(filter) == mic;
        if (ok) obs_source_filter_set_order(mic, filter, OBS_ORDER_MOVE_TOP);
    }
    obs_source_release(filter);
    return ok ? Result::Added : Result::Failed;
}

// Optional OBS Studio front end. libobs hosts can still load the filter.
template<class T> T api(const char *name) {
    auto h = GetModuleHandleW(L"obs-frontend-api.dll");
    return h ? reinterpret_cast<T>(GetProcAddress(h, name)) : nullptr;
}
inline bool idle(){
    auto streaming = api<decltype(&obs_frontend_streaming_active)>("obs_frontend_streaming_active");
    auto recording = api<decltype(&obs_frontend_recording_active)>("obs_frontend_recording_active");
    auto replay = api<decltype(&obs_frontend_replay_buffer_active)>("obs_frontend_replay_buffer_active");
    return streaming && recording && replay && !streaming() && !recording() && !replay();
}
inline void apply(void *) {
    auto save = api<decltype(&obs_frontend_save)>("obs_frontend_save");
    Result result=Result::Failed;
    try{result=!save || !idle()?Result::Busy:attach(choose,idle);}catch(...){result=Result::Failed;}
    if(result==Result::Cancelled)return;
    if (result == Result::Added) save();
    const wchar_t *message;
    switch (result) {
    case Result::Added: message = L"마이크 한 곳에 ForgeType을 적용했습니다.\n방송 전에 짧게 녹화해 확인하세요.\n\n오디오 믹서 → 마이크 → 필터 → ForgeType에서 학습과 입력 연동 상태를 확인하세요."; break;
    case Result::Existing: message = L"이미 ForgeType이 있습니다. 기존 설정을 유지합니다.\n이전 버전 사용자는 마이크 필터의 ‘권장 설정 적용’으로 개인화 AI를 켤 수 있습니다."; break;
    case Result::Disabled: message = L"기존 ForgeType이 꺼져 있습니다. 마이크 필터에서 켜세요."; break;
    case Result::Conflict: message = L"KeyVeil이 이미 있습니다. 두 필터를 동시에 사용하지 마세요."; break;
    case Result::Ambiguous: message = L"OBS에서 마이크를 찾지 못했습니다.\n설정 → 오디오에서 마이크를 지정한 뒤 도구 메뉴에서 다시 적용하세요."; break;
    case Result::Unsupported: message = L"적용하지 않았습니다. 44.1 또는 48 kHz 모노·스테레오에서 사용할 수 있습니다."; break;
    case Result::Busy: message = L"자동 적용을 건너뛰었습니다. 송출·녹화·다시 보기 버퍼를 끈 다음 도구 메뉴에서 다시 시도하세요."; break;
    default: message = L"필터를 추가할 수 없습니다. 마이크 필터와 OBS 로그를 확인하세요.";
    }
    blog(LOG_INFO, "[typing-privacy] quick setup %d", int(result));
    if (result != Result::Busy)
        MessageBoxW(nullptr, message, L"ForgeType 0.14.0 Beta 1", MB_OK | MB_ICONINFORMATION);
}
inline bool consume(const char *filename) {
    auto *file = os_fopen(filename, "r+b");
    if (!file) return false;
    bool run = fgetc(file)=='1' && !fseek(file,0,SEEK_SET) && fputc('0',file)=='0';
    return fclose(file)==0 && run;
}
inline void event(obs_frontend_event e, void *) {
    if (e!=OBS_FRONTEND_EVENT_FINISHED_LOADING) return;
    char *file = obs_module_config_path("attach-060.flag");
    bool requested = file && consume(file);
    bfree(file);
    if (requested) apply(nullptr);
}
inline void connect() {
    if (auto add=api<decltype(&obs_frontend_add_event_callback)>("obs_frontend_add_event_callback"))
        add(event,nullptr);
    if (auto menu=api<decltype(&obs_frontend_add_tools_menu_item)>("obs_frontend_add_tools_menu_item"))
        menu("ForgeType · 마이크에 적용 / Apply ForgeType", apply, nullptr);
}
inline void disconnect() {
    if (auto remove=api<decltype(&obs_frontend_remove_event_callback)>("obs_frontend_remove_event_callback"))
        remove(event,nullptr);
}
} // namespace quick
