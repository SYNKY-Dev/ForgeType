// SPDX-License-Identifier: GPL-2.0-or-later
#include "engine.hpp"
#include <cstdio>
#include <atomic>
#include <new>
#include <obs-module.h>
#include <util/platform.h>
#include "quickstart.hpp"
#include "activity_link.hpp"
#include "profile_store.hpp"
#include "timing_option.hpp"

OBS_DECLARE_MODULE()
const char *obs_module_name(void) { return "TypeForge 0.14.0 Beta 2"; }
const char *obs_module_description(void) {
    return "On-device personalized click suppression and synthesized typing overlays.";
}
namespace {
using typing::Mode;
Mode selected(obs_data_t *d) {
    auto n = obs_data_get_int(d, "mode");
    if (n == int(Mode::Always)) return Mode::Always;
    if (n == int(Mode::Auto)) return Mode::Auto;
    return Mode::Silent;
}
bool ko() { return std::strncmp(obs_get_locale(), "ko", 2) == 0; }
const char *name(void *) { return ko() ? "TypeForge (베타)" : "TypeForge (Beta)"; }
struct Filter {
    typing::Engine engine;
    typing::timing::Session<presence::Link> link;
    typing::profiles::Source reference;
    std::atomic<bool> registered{false};

    unsigned linkState = 0;
    obs_source_t *source;
    std::atomic<unsigned> profile{0}, tone{0};
    std::atomic<unsigned> progress{0}, trained{0};
    std::atomic<bool> restored{false};
    std::atomic<bool> extraTaps{true};
    std::atomic<bool> adaptive{true}, erase{false}, autoSensitivity{true};
    float elapsed = 0;
    std::atomic<bool> reset{false}, refresh{false};
    unsigned shown = 0, flush = 0;
    const int rate, channels;
    std::atomic<float> level{0};
    std::atomic<typing::MixMode> output{typing::MixMode::Personal};
    std::atomic<float> overlayTrim{1.f};
    std::atomic<int> pace{6}, sensitivity{3};
    std::atomic<Mode> mode{Mode::Auto};
    std::atomic<bool> gate{true}, soften{true}, mute{false};
    uint64_t expected = 0;
    bool dirty = false;
    Filter(int hz, int n, obs_source_t *src) : engine(hz, n, uint32_t(os_gettime_ns())),
        source(src), rate(hz), channels(n) {}
};
void defaults(obs_data_t *d) {
    obs_data_set_default_int(d,"output_mix",int(typing::MixMode::Personal));
    obs_data_set_default_int(d,"overlay_trim",0);
    obs_data_set_default_bool(d, "extra_taps", true);
    obs_data_set_default_bool(d, "adaptive", true);
    obs_data_set_default_bool(d, "auto_sensitivity", true);
    obs_data_set_default_bool(d, "soften", true);
    obs_data_set_default_int(d, "mode", int(Mode::Auto));
    obs_data_set_default_int(d, "sensitivity", 3);
    obs_data_set_default_bool(d, "gate", true);
    obs_data_set_default_int(d, "level", -30);
    obs_data_set_default_int(d, "pace", 6);
}
void update(void *data, obs_data_t *d) {
    auto &f = *static_cast<Filter *>(data);
    bool mute = obs_data_get_bool(d, "mute");
    if (f.mute.exchange(mute) != mute) f.refresh = true;
    f.soften = obs_data_get_bool(d, "soften");
    f.gate = obs_data_get_bool(d, "gate");
    f.pace = int(std::clamp<long long>(obs_data_get_int(d, "pace"), 3, 9));
    float db = float(std::clamp<long long>(obs_data_get_int(d, "level"), -54, -12));
    f.level = std::pow(10.f, db / 20.f);
    f.output=typing::mixMode(obs_data_get_int(d,"output_mix"));
    auto trim=std::clamp<long long>(obs_data_get_int(d,"overlay_trim"),-18,6);
    f.overlayTrim=std::pow(10.f,float(trim)/20.f);
    f.sensitivity = int(std::clamp<long long>(obs_data_get_int(d, "sensitivity"), 1, 5));
    f.extraTaps = obs_data_get_bool(d, "extra_taps");
    f.autoSensitivity = obs_data_get_bool(d, "auto_sensitivity");
    bool oldAdaptive = f.adaptive.load();
    Mode oldMode = f.mode.load();
    f.adaptive = obs_data_get_bool(d, "adaptive");
    f.mode = selected(d);
    if (f.mute || f.mode.load()!=Mode::Auto) f.link.stop();
    if (!f.adaptive || f.mode.load()==Mode::Silent || f.mute) f.erase = true;
    if (oldAdaptive!=f.adaptive.load() || oldMode!=f.mode.load()) f.refresh = true;
    auto code = obs_data_get_int(d, "tone");
    f.tone = (code >= 100000 && code <= 999999 && keyveil::validTone(unsigned(code))) ? unsigned(code) : 0;
    f.profile = unsigned(std::clamp<long long>(obs_data_get_int(d, "profile"), 0, 2));
}
void setTone(Filter &f, unsigned value) {
    obs_data_t *d = obs_data_create();
    obs_data_set_int(d, "tone", value);
    obs_source_update(f.source, d);
    obs_data_release(d);
    if (auto save = quick::api<decltype(&obs_frontend_save)>("obs_frontend_save")) save();
}
void onEnable(void *data, calldata_t *cd) {
    if (!calldata_bool(cd, "enabled")) {
        auto &f = *static_cast<Filter *>(data);
        f.link.stop();
        f.reset = true;
        f.trained = 0;
        f.progress = 0;
    }
}
bool forget(obs_properties_t *, obs_property_t *, void *data) {
    if (!data) return false;
    auto &f = *static_cast<Filter *>(data);
    f.erase = true;
    f.trained = 0;
    f.progress = 0;
    setTone(f, 0);
    f.refresh = true;
    return true;
}
bool recommended(obs_properties_t *,obs_property_t *,void *data) {
    if(!data)return false;
    auto &f=*static_cast<Filter*>(data);
    auto *d=obs_data_create();
    obs_data_set_int(d,"mode",int(Mode::Auto));
    obs_data_set_int(d,"output_mix",int(typing::MixMode::Personal));
    obs_data_set_bool(d,"adaptive",true);
    obs_data_set_bool(d,"extra_taps",true);
    obs_source_update(f.source,d);obs_data_release(d);
    f.refresh=true;
    if(auto save=quick::api<decltype(&obs_frontend_save)>("obs_frontend_save"))save();
    return true;
}
bool openWizard(obs_properties_t *, obs_property_t *, void *) {
    if (!presence::wizard())
        MessageBoxW(nullptr,L"키보드 등록 도구를 열 수 없습니다. 설치 파일을 확인하세요.",L"TypeForge",MB_ICONWARNING);
    return true;
}
bool restoreKeyboard(obs_properties_t *, obs_property_t *, void *data) {
    if (!data) return false;
    auto &f=*static_cast<Filter *>(data);
    f.erase=true;
    f.refresh=true;
    return true;
}
bool toggleActivity(obs_properties_t *, obs_property_t *, void *data) {
    if (!data) return false;
    auto &f = *static_cast<Filter *>(data);
    bool on=!typing::timing::obsAllowed.load();
    if(!on) f.link.stop();
    if(!typing::timing::remember(on)) {
        MessageBoxW(nullptr,on ? L"설정을 저장할 수 없어 연동을 켜지 않았습니다. Windows 계정의 저장 공간을 확인하세요." :
            L"지금은 연동을 껐습니다. 저장에 실패해 다시 실행하면 켜질 수 있습니다. 저장 공간을 확인하세요.",
            L"TypeForge",MB_OK|MB_ICONWARNING);
    }
    f.refresh = true;
    return true;
}
void calibrationUI(void *param) {
    auto *weak = static_cast<obs_weak_source_t *>(param);
    auto *src = obs_weak_source_get_source(weak);
    obs_weak_source_release(weak);
    if (!src) return;
    if (!obs_source_removed(src)) obs_source_update_properties(src);
    obs_source_release(src);
}
// Limit property refreshes to once per second during warm-up, then
// once per five new profiles. Every refresh rebuilds the OBS controls.
void tick(void *data, float seconds) {
    auto &f = *static_cast<Filter *>(data);
    f.elapsed += seconds;
    if (f.elapsed < 1.f) return;
    f.elapsed = 0;
    unsigned current = f.progress.load();
    if (typing::Calibration::ready(current)) current -= current%50;
    current+=100000u*f.trained.load();
    unsigned state = !typing::timing::obsAllowed ? 0 : f.link.error() ? 4 : f.link.live() ? 3 : f.link.requested() ? 2 : 1;
    if (!f.refresh.exchange(false) && f.shown == current && f.linkState == state) return;
    f.linkState = state;
    f.shown = current;
    obs_queue_task(OBS_TASK_UI, calibrationUI, obs_source_get_weak_source(f.source), false);
}
void addCalibration(obs_properties_t *p, Filter *f) {
    auto *styles = obs_properties_add_list(p, "profile", ko() ? "보정 전 기본음" : "Fallback sound",
                                           OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
    obs_property_list_add_int(styles, ko() ? "균형" : "Balanced", 0);
    obs_property_list_add_int(styles, ko() ? "기계식" : "Mechanical", 1);
    obs_property_list_add_int(styles, ko() ? "저소음" : "Soft", 2);
    unsigned status = f ? f->progress.load() : 0;
    unsigned code = f ? f->tone.load() : 0;
    bool ready = typing::Calibration::ready(status);
    auto saved=f ? f->reference.state() : typing::profiles::State::Empty;
    obs_properties_add_button2(p,"keyboard_setup",ko() ? "내 키보드 등록 · 변경 · 삭제" :
        "Register, change or remove my keyboard",openWizard,f);
    if(saved==typing::profiles::State::Valid)
        obs_properties_add_button2(p,"keyboard_restore",ko() ? "기준 음색으로 복구" :
            "Discard live changes and restore registered sound",restoreKeyboard,f);
    else if(saved!=typing::profiles::State::Empty)
        obs_properties_add_text(p,"keyboard_error",ko() ? "등록 음색을 읽지 못해 자동 보정을 사용합니다. 다시 등록해 주세요." :
            "Saved keyboard unavailable. Using auto-match. Please register again.",OBS_TEXT_INFO);
    obs_property_set_enabled(styles, !code && typing::Calibration::percent(status)<100);
    obs_properties_add_bool(p,"adaptive",ko() ? "내 타건음 자동 보정 · 음색 특징을 모아 새 위장음 합성"
                                               : "Auto-match · synthesize new taps from timbre features in memory");
    char text[384]{};
    unsigned seconds = typing::Calibration::seconds(status);
    unsigned count = typing::Calibration::size(status);
    if (f && (!f->adaptive || f->mode.load()==Mode::Silent || f->mute))
        snprintf(text, sizeof text, "%s", ko() ? "자동 보정 꺼짐" : "Auto-match off");
    else if(f && f->registered && ready && count>=12)
        snprintf(text, sizeof text, ko() ? "등록 음색 100%% 적용 중 · 기준 12개 · 실시간 보정 %u개" :
            "Registered sound 100%% · 12 originals · %u live updates",count-12);
    else if (ready)
        snprintf(text, sizeof text, ko() ? "개인화 합성 %u%% 적용 중 · 음색 %u개 · 자동 갱신"
                                         : "Personal synthesis · %u%% mix · %u profiles · updating automatically",
                                         typing::Calibration::percent(status),count);
    else if (seconds == 8)
        snprintf(text, sizeof text, ko() ? "8/8초 · %u개 · 합성에 쓸 음색 8개를 기다리는 중"
                                         : "8/8 s · %u profiles · waiting for 8 eligible profiles",count);
    else
        snprintf(text, sizeof text, ko() ? "자동 보정 %u/8초 · %u개 · 자연스럽게 타이핑하세요. 말소리가 감지되면 잠시 쉽니다."
                                         : "Auto-match %u/8 s · %u profiles · Type normally. Pauses on detected speech.", seconds,count);
    obs_properties_add_text(p, "tone_status", text, OBS_TEXT_INFO);
    if (f && (!f->adaptive || f->mute || f->mode.load()==Mode::Silent))
        snprintf(text,sizeof text,"%s",ko() ? "AI 억제 중지 · 자동 보정을 켜세요" : "AI off · enable auto-match");
    else if(f && f->restored && f->trained==100)
        snprintf(text,sizeof text,"%s",ko() ? "저장한 개인화 AI 적용 중 · 학습 완료" : "Saved personal AI active");
    else
        snprintf(text,sizeof text,ko() ? "로컬 AI 학습 %u%% · 말없이 타이핑하세요. 다음 실행에도 사용하려면 내 키보드 등록을 완료하세요." :
                 "Local AI training %u%% · type without speaking. Register the keyboard to save a model.",f ? f->trained.load() : 0);
    obs_properties_add_text(p,"ai_training",text,OBS_TEXT_INFO);
    if (code) {
        snprintf(text, sizeof text, ko() ? "이전 기본 음색 · %06u" : "Legacy fallback tone · %06u", code);
        obs_properties_add_text(p, "legacy", text, OBS_TEXT_INFO);
    }
    obs_properties_add_button2(p, "forget", ko() ? "실시간 보정과 이전 설정 음색 초기화 · 등록 음색 유지" : "Clear live profiles and legacy tone, keep registration", forget, f);
}
// OBS stores filter labels in the scene collection separately from the type name.
// Only migrate previous default labels. Leave each user's own labels untouched.
void loadLabel(void *data, obs_data_t *) {
    auto *source = static_cast<Filter *>(data)->source;
    const char *label = obs_source_get_name(source);
    if (!label) return;
    const char *replacement = nullptr;
    if (!std::strcmp(label, "ForgeType") || !std::strcmp(label, "타건음 보호") ||
        !std::strcmp(label, "Typing Privacy")) {
        replacement = "TypeForge";
    } else if (!std::strcmp(label, "ForgeType (베타)") || !std::strcmp(label, "ForgeType (Beta)") ||
               !std::strcmp(label, "타건음 보호 (베타)") || !std::strcmp(label, "Typing Privacy (Beta)")) {
        replacement = name(nullptr);
    } else {
        return;
    }
    auto *parent = obs_filter_get_parent(source);
    std::string next = replacement;
    if (parent) {
        unsigned suffix = 2;
        while (auto *used = obs_source_get_filter_by_name(parent, next.c_str())) {
            obs_source_release(used);
            next = std::string(replacement) + " " + std::to_string(suffix++);
        }
    }
    obs_source_set_name(source, next.c_str());
}
void *create(obs_data_t *d, obs_source_t *source) {
    auto *a = obs_get_audio();
    Filter *f;
    try {
        f = new Filter(a ? audio_output_get_sample_rate(a) : 0,
                       a ? int(audio_output_get_channels(a)) : 0, source);
    } catch (...) { return nullptr; }
    signal_handler_connect(obs_source_get_signal_handler(source), "enable", onEnable, f);
    if (!f->engine.valid()) blog(LOG_ERROR, "[typing-privacy] Unsupported audio format or model error. Muting.");
    // Preserve explicit v0.1 choices on existing sources. Unset keys use Auto.
    if (!obs_data_has_user_value(d,"output_mix")) {
        for (const char *key : {"keys","mode","soften","gate","sensitivity","adaptive",
                                "profile","tone","extra_taps","auto_sensitivity","level","pace","mute"}) {
            if (obs_data_has_user_value(d,key)) {
                obs_data_set_int(d,"output_mix",int(typing::MixMode::Filtered));
                break;
            }
        }
    }
    if (!obs_data_has_user_value(d, "mode") && obs_data_has_user_value(d, "keys")) {
        obs_data_set_int(d, "mode", int(obs_data_get_bool(d, "keys") ? Mode::Always : Mode::Silent));
        obs_data_unset_user_value(d, "keys");
    }
    update(f, d);
    return f;
}
bool modeChanged(obs_properties_t *p, obs_property_t *, obs_data_t *d) {
    Mode mode = selected(d);
    bool overlay=mode!=Mode::Silent &&
        typing::mixMode(obs_data_get_int(d,"output_mix"))!=typing::MixMode::Filtered;
    obs_property_set_visible(obs_properties_get(p,"output_mix"),mode!=Mode::Silent);
    obs_property_set_visible(obs_properties_get(p,"overlay_trim"),overlay);
    obs_property_set_visible(obs_properties_get(p,"ai_training"),overlay &&
        typing::mixMode(obs_data_get_int(d,"output_mix"))==typing::MixMode::Personal);
    for (auto *key:{"gate","soften"}) obs_property_set_visible(obs_properties_get(p,key),!overlay);
    for (const char *key : {"sensitivity", "activity", "activity_info", "extra_taps"})
        obs_property_set_visible(obs_properties_get(p, key), mode == Mode::Auto);
    obs_property_set_visible(obs_properties_get(p, "level"), !overlay && mode != Mode::Silent);
    obs_property_set_visible(obs_properties_get(p, "pace"), mode != Mode::Silent);
    obs_property_set_visible(obs_properties_get(p, "adaptive"), mode != Mode::Silent);
    obs_property_set_visible(obs_properties_get(p, "auto_sensitivity"), mode != Mode::Silent);
    obs_property_set_visible(obs_properties_get(p, "profile"), mode != Mode::Silent);
    return true;
}
obs_properties_t *properties(void *data) {
    auto *p = obs_properties_create();
    auto *f = static_cast<Filter *>(data);
    if (f && !f->engine.valid())
        obs_properties_add_text(p, "error", ko() ? "음소거 중 · 48 또는 44.1 kHz 모노/스테레오 설정과 모델을 확인하세요."
                    : "Muted. Check model and 48 or 44.1 kHz mono/stereo settings.", OBS_TEXT_INFO);
    obs_properties_add_bool(p, "mute", ko() ? "전체 음소거 (위장음 포함)" : "Mute all (including taps)");
    obs_properties_add_button2(p,"beta_defaults",ko() ? "권장 설정 적용 · 자동 + 개인화 AI + 추가 위장음" :
        "Use recommended settings · Auto + personal AI + extra taps",recommended,f);
    auto *m = obs_properties_add_list(p, "mode", ko() ? "타건음 모드" : "Typing mode",
                                      OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
    obs_property_list_add_int(m, ko() ? "자동 · 입력 연동 또는 마이크 감지" : "Auto · direct timing or mic detection", int(Mode::Auto));
    obs_property_list_add_int(m, ko() ? "상시 위장 · 입력과 무관하게 재생" : "Always · independent bursts", int(Mode::Always));
    obs_property_list_add_int(m, ko() ? "무소음 · 위장음 없이 억제만" : "Silent · suppress only", int(Mode::Silent));
    obs_property_set_modified_callback(m, modeChanged);
    auto *output=obs_properties_add_list(p,"output_mix",ko() ? "마이크 처리 방식" : "Microphone mix",
                                         OBS_COMBO_TYPE_LIST,OBS_COMBO_FORMAT_INT);
    obs_property_list_add_int(output,ko() ? "E · 개인화 로컬 AI 억제 + 균형 위장음" : "E · Local AI + balanced taps",3);
    obs_property_list_add_int(output,ko() ? "C · 원음 유지 + 약한 위장음" : "C · Dry mic + soft taps",1);
    obs_property_list_add_int(output,ko() ? "D · 원음 유지 + 균형 위장음" : "D · Dry mic + balanced taps",2);
    obs_property_list_add_int(output,ko() ? "기존 억제 방식 · 0.11.0" : "Filtered · 0.11.0",0);
    obs_property_set_modified_callback(output,modeChanged);
    auto *trim=obs_properties_add_int_slider(p,"overlay_trim",ko() ? "위장음만 조절 (dB)" :
                                              "Overlay trim (dB)",-18,6,1);
    obs_property_set_long_description(trim,ko() ?
        "기본값 0 dB에서 C는 D보다 6 dB 작습니다. E는 D와 같은 위장음을 쓰고 실제 타건음을 줄입니다." :
        "C is 6 dB softer than D at the same trim. E adds D taps after personal suppression.");
    obs_properties_add_bool(p, "auto_sensitivity", ko() ? "주변 소음에 맞춰 감지 민감도 자동 조절"
                                                        : "Adapt sensitivity to background noise");
    auto *sens = obs_properties_add_int_slider(p, "sensitivity", ko() ? "기준 민감도" : "Base sensitivity", 1,5,1);
    obs_property_set_long_description(sens, ko() ?
        "기본값은 3입니다. 말이나 마우스에 반응하면 낮추고, 연속 타자를 놓치면 높이세요." :
        "Default 3. Lower for false positives, raise if typing is missed.");
    bool requested = typing::timing::obsAllowed.load();
    obs_properties_add_button2(p, "activity", requested ?
        (ko() ? "입력 시각 직접 연동 끄기 · 선택 기억" : "Stop direct press timing") :
        (ko() ? "입력 시각 직접 연동 켜기 · 선택 기억" : "Enable and remember direct press timing"),
        toggleActivity, f);
    auto *extra = obs_properties_add_bool(p, "extra_taps", ko() ?
        "직접 연동 중 타자 사이에 위장음 추가" : "Add taps between presses while connected");
    obs_property_set_long_description(extra, ko() ?
        "누를 때마다 합성하고 빈 간격에도 무작위로 재생합니다. 마지막 입력 후 최대 1.1초까지 추가됩니다. 끄면 0.10.0처럼 입력에만 맞춥니다." :
        "Keep each press and add random taps for up to 1.1 s after the last press. Turn off for 0.10.0 timing.");
    const char *state = !requested ? (ko() ? "꺼짐 · 마이크 감지만 사용" : "Off · microphone only") :
        f && f->link.error() ? (ko() ? "연동 실패 · 마이크 감지로 계속합니다" : "Connection failed · microphone only") :
        f && f->link.live() ? (ko() ? "연결됨 · 누를 때마다 합성" : "Connected") :
                              (ko() ? "켜짐 · 마이크 신호 대기 중" : "Enabled · waiting for audio");
    char info[850]{};
    snprintf(info, sizeof info, ko() ?
        "%s. 이 PC의 모든 OBS 자동 모드 필터에 적용됩니다. 다른 앱의 키 누름과 자동 반복에도 반응합니다. 글자와 시각은 저장하지 않습니다. 입력 간격이 들릴 수 있습니다." :
        "%s. Remembered for this user's OBS auto-mode filters. Responds to presses and repeats across apps. No text or timing history is saved. Rhythm may be audible.", state);
    obs_properties_add_text(p,"activity_info",info,OBS_TEXT_INFO);
    addCalibration(p, f);
    obs_properties_add_bool(p, "gate", ko() ? "말이 없을 때 추가 억제" : "Extra suppression between phrases");
    obs_properties_add_bool(p, "soften", ko() ? "짧고 날카로운 타격음 완화" : "Soften short, sharp impacts");
    obs_properties_add_int_slider(p, "level", ko() ? "타건음 최대 레벨 (dBFS)" : "Keystroke peak (dBFS)", -54,-12,1);
    obs_properties_add_int_slider(p, "pace", ko() ? "연타 속도 (직접 연동 시 제외)" : "Burst speed (keys/s, except direct)", 3,9,1);
    obs_properties_add_text(p, "note", ko() ?
        "0.14.0 Beta 2 · E는 자동 보정을 켜고 학습해야 타건음을 줄입니다. C와 D는 원음을 유지합니다. 직접 연동을 권장합니다. 비밀 입력 전 전체 음소거를 켜세요."
        : "0.14.0 Beta 2 · E requires auto-match and training. Direct timing recommended. C/D retain mic audio. Use Mute all before typing secrets.", OBS_TEXT_INFO);
    return p;
}
obs_audio_data *process(void *data, obs_audio_data *audio) {
    auto &f = *static_cast<Filter *>(data);
    auto *a = obs_get_audio();
    int n = a ? int(audio_output_get_channels(a)) : 0;
    float *planes[2]{};
    bool ok = f.engine.valid() && n == f.channels && a && audio_output_get_sample_rate(a) == f.rate;
    if (ok) {
        for (int i = 0; i < n; ++i) {
            planes[i] = reinterpret_cast<float *>(audio->data[i]);
            if (!planes[i]) ok = false;
        }
    }
    // 10 ms adapter + 20 ms analysis/synthesis delay in RNNoise v0.2.
    uint64_t t = audio->timestamp;
    audio->timestamp = t >= 30000000 ? t - 30000000 : 0;
    auto *parent = obs_filter_get_parent(f.source);
    if (!ok || f.mute.load() || (parent && obs_source_muted(parent))) {
        f.link.pause();
        if (!f.dirty) f.engine.forget();
        f.trained = 0;
        f.progress = 0;
        f.dirty = true;
        for (int i = 0; i < n; ++i)
            if (audio->data[i]) std::memset(audio->data[i], 0, audio->frames * sizeof(float));
        return n ? audio : nullptr;
    }
    bool gap = f.expected && (t > f.expected + 50000000 || f.expected > t + 50000000);
    bool reset = f.reset.exchange(false);
    if (f.reference.apply(f.engine)) f.refresh=true;
    if (f.erase.exchange(false)) f.engine.forget();
    if (f.dirty || gap || reset) {
        f.link.pause();
        f.flush = (f.rate+499)/500;
        f.engine.reset();
        f.dirty = false;
        if (!f.engine.valid()) return nullptr;
    }
    auto output=f.output.load();
    Mode mode=f.mode.load();
    if (output!=typing::MixMode::Filtered && mode!=Mode::Silent) f.flush=0;
    if (f.flush) {
        unsigned nclear = std::min(f.flush, audio->frames);
        for (int c=0; c<n; ++c) std::fill_n(planes[c], nclear, 0.f);
        f.flush -= nclear;
    }
    f.expected = t + (1000000000ULL * audio->frames) / f.rate;
    typing::PressBlock presses;
    uint64_t first=presence::outputStart(t,os_gettime_ns(),audio->frames,f.rate);
    bool direct=false;
    if(mode==Mode::Auto && parent && obs_source_enabled(f.source))
        direct=f.link.sample(presses,first,audio->frames,f.rate);
    else f.link.pause();
    f.engine.process(planes, audio->frames, {f.level.load(), f.pace.load(), f.gate.load(),
                                            f.soften.load(), mode, f.sensitivity.load(),
                                            f.profile.load(), f.tone.load(), f.adaptive.load(), f.autoSensitivity.load(),
                                            direct ? &presses : nullptr, f.extraTaps.load(),
                                            output, f.overlayTrim.load()});
    f.registered = f.engine.registered();
    f.progress = f.engine.status();
    f.restored=f.engine.restoredAI();
    f.trained = f.engine.aiPercent();
    return audio;
}
}
bool obs_module_load(void) {
    typing::timing::obsAllowed=typing::timing::read(typing::timing::App::Obs);
    obs_source_info info{};
    info.id = "typing_privacy";
    info.type = OBS_SOURCE_TYPE_FILTER;
    info.output_flags = OBS_SOURCE_AUDIO;
    info.get_name = name;
    info.create = create;
    info.load = loadLabel;
    info.destroy = [](void *data) {
        auto *f = static_cast<Filter *>(data);
        signal_handler_disconnect(obs_source_get_signal_handler(f->source), "enable", onEnable, f);
        delete f;
    };
    info.video_tick = tick;
    info.filter_remove = [](void *data, obs_source_t *) {
        auto &f = *static_cast<Filter *>(data);
        f.link.stop();
        f.reset = true;
        f.trained = 0;
        f.progress = 0;
    };
    info.get_defaults = defaults;
    info.get_properties = properties;
    info.update = update;
    info.filter_audio = process;
    obs_register_source(&info);
    quick::connect();
    return true;
}
void obs_module_unload() { quick::disconnect(); }
