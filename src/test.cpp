// SPDX-License-Identifier: GPL-2.0-or-later
#include "engine.hpp"
#include <windows.h>
#include <obs-module.h>
#include <util/platform.h>
#include "quickstart.hpp"
#include "activity_link.hpp"
#include "profile_store.hpp"
#include "timing_option.hpp"
#include "enrollment.hpp"
#include <cassert>
#include <chrono>
#include <vector>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
using namespace typing;
using Samples = std::vector<float>;

static void strike(float *p, int rate, float frequency=3980) {
    for (int i=0; i<rate/100; ++i) {
        float t = float(i)/rate;
        p[i] = .18f * std::sin(6.283185f*frequency*t) * std::exp(-245*t);
    }
}
static timbre::Keyboard fixture(int offset=0) {
    // Each test hit has the same main resonance and a different overtone.
    timbre::Keyboard k{};
    for(unsigned i=0;i<k.size;++i) {
        auto &p=k.hits[i];
        for(unsigned row=0;row<4;++row) {
            p.power[row][offset]=.87f/(1+row);
            p.power[row][1+i]=.13f/(1+row);
        }
    }
    assert(k.valid());
    return k;
}

static void registrationTests() {
    using namespace profiles;
    using timbre::Keyboard;
    presence::Handle file(CreateFileW(L"TypeForge-Keyboard-0140B2.exe",GENERIC_READ,FILE_SHARE_READ,
                                      nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    assert(presence::verified(file.value,keyboardSHA));
    auto k=fixture(15);
    auto bad=k;
    bad.hits[1]=bad.hits[0];
    assert(!bad.valid());
    bad=k;
    bad.hits[1].power[0][1]=NAN;
    assert(!bad.valid());
    auto dir=std::filesystem::absolute("store-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64()));
    assert(std::filesystem::create_directory(dir));
    Store store(dir.wstring());
    Keyboard restored{};
    assert(store.load(restored)==State::Empty && store.firstRun());
    store.seen();
    assert(!store.firstRun());
    assert(!store.save(bad));
    if(!store.save(k)) {
        std::fprintf(stderr,"Profile save Windows error %lu\n",GetLastError());
        std::exit(9);
    }
    assert(store.load(restored)==State::Valid && !std::memcmp(&k,&restored,sizeof(k)));
    // A cancelled or failed re-registration must leave the original intact.
    assert(!store.save(bad) && store.load(restored)==State::Valid && !std::memcmp(&k,&restored,sizeof(k)));
    auto replacement=fixture(17);
    assert(store.save(replacement) && store.load(restored)==State::Valid);
    assert(!std::memcmp(&replacement,&restored,sizeof(restored)));
    auto path=dir/"keyboard-v2.bin";
    {
        std::fstream f(path,std::ios::binary|std::ios::in|std::ios::out);
        char byte=0;
        f.seekg(-4,std::ios::end);
        f.read(&byte,1); byte^=1;
        f.seekp(-4,std::ios::end);
        f.write(&byte,1);
        assert(f.good());
    }
    assert(store.load(restored)==State::Damaged && !restored.valid());
    assert(store.save(k));
    for(int hz:{44100,48000}) {
        Engine e(hz,1,172);
        Source source(store);
        assert(source.state()==State::Valid && source.apply(e) && !source.apply(e));
        float x[480]{}, *p[]={x};
        Settings s;
        e.process(p,21,s);
        assert(e.registered() && Calibration::percent(e.status())==100 && Calibration::size(e.status())==12);
        s.adaptive=false;
        e.process(p,33,s);
        assert(!e.registered() && !e.status());
        s.adaptive=true;
        s.mode=Mode::Silent;
        e.process(p,9,s);
        assert(!e.status());
        s.mode=Mode::Always;
        e.reset();
        bool heard=false;
        for(int i=0;i<100;++i) {
            std::fill_n(x,480,0.f);
            e.process(p,hz/100,s);
            for(float v:x) { assert(std::isfinite(v)); heard|=std::abs(v)>.0001f; }
        }
        assert(e.registered() && heard);
        e.setKeyboard(nullptr);
        e.process(p,50,s);
        assert(!e.registered() && !e.status());
    }
    assert(store.remove() && store.load(restored)==State::Empty);
    std::vector<short> sound(144000);
    preview(k,sound.data(),int(sound.size()),462);
    assert(*std::max_element(sound.begin(),sound.end())>1000);
    float x[480]{};
    auto bank=std::make_unique<Calibration>(797);
    bank->restore(k);
    // Mismatched 5 kHz hits should never move the low-frequency baseline.
    auto cycle=[&](unsigned n) {
        for(unsigned i=0;i<n;++i) {
            std::fill_n(x,480,0.f);
            if(i%10==0)strike(x,48000,5000);
            const float *p[]={x};
            bank->capture(p,1,true);
            bank->finish(1,0);
            assert(bank->useTap());
        }
    };
    cycle(1200);
    assert(Calibration::size(bank->status())==12);
    timbre::Generator gen(992);
    float hit[48*48]{};
    strike(hit+20*48,48000,5000);
    timbre::Profile like{};
    assert(gen.learn(like,[&](int t){return hit+(20+t)*48;}));
    for(unsigned i=0;i<k.size;++i) {
        auto &p=k.hits[i];
        p=like;
        for(float &v:p.power[0]) v*=.9f;
        p.power[0][1+i]+=.1f;
    }
    assert(k.valid());
    bank->restore(k);
    cycle(4500);
    assert(Calibration::size(bank->status())==36);
    bank->restore(k);
    assert(Calibration::size(bank->status())==12 && bank->useTap());
    Enrollment loud(48000,1);
    std::fill_n(x,480,.10f);
    for(int i=0;i<300;++i) loud.feed(x,480);
    assert(loud.stage()==Enrollment::Loud && !loud.keyboard());
    Enrollment quiet(44100,2);
    quiet.feed(nullptr,44100*3);
    assert(quiet.stage()==Enrollment::Type && !quiet.keyboard());
    for(int i=0;i<1500;++i) {
        std::fill_n(x,480,0.f);
        if(i%10==0) strike(x,48000,5000);
        const float *p[]={x};
        if(!i) bank->beginRegistration(0);
        bank->capture(p,1,true);
        bank->finish(1,0);
    }
    assert(Calibration::size(bank->status())==1 && !bank->exportKeyboard(restored));
    std::puts("Wizard hash, preview, encrypted profile, invalid replacement, duplicate rejection, live guard, restore and reload OK");
}

static void integration() {
    assert(obs_startup("ko-KR", nullptr, nullptr));
    obs_audio_info audio{48000, SPEAKERS_STEREO};
    assert(obs_reset_audio(&audio));
    obs_module_t *module = nullptr;
    auto path = std::filesystem::absolute("typing-privacy.dll").generic_u8string();
    assert(obs_open_module(&module, path.c_str(), ".") == MODULE_SUCCESS);
    assert(obs_init_module(module));
    obs_source_info input{};
    input.id = "test_mic";
    input.type = OBS_SOURCE_TYPE_INPUT;
    input.output_flags = OBS_SOURCE_AUDIO;
    input.get_name = [](void *) { return "test"; };
    input.create = [](obs_data_t *, obs_source_t *src) { return (void *)src; };
    input.destroy = [](void *) {};
    obs_register_source(&input);
    auto *mic = obs_source_create_private(input.id, "Test", nullptr);
    assert(!std::strcmp(obs_source_get_display_name("typing_privacy"), "TypeForge (베타)"));
    {
        auto *labelTest = obs_source_create_private(input.id, "Saved scene", nullptr);
        auto *defaults = obs_source_create_private("typing_privacy", "ForgeType", nullptr);
        auto *manual = obs_source_create_private("typing_privacy", "ForgeType (Beta)", nullptr);
        auto *custom = obs_source_create_private("typing_privacy", "My mic / live", nullptr);
        assert(labelTest && defaults && manual && custom);
        obs_source_set_enabled(defaults, false);
        obs_source_filter_add(labelTest, defaults);
        obs_source_filter_add(labelTest, manual);
        obs_source_filter_add(labelTest, custom);
        obs_source_load2(labelTest);
        assert(!std::strcmp(obs_source_get_name(defaults), "TypeForge") && !obs_source_enabled(defaults));
        assert(!std::strcmp(obs_source_get_name(manual), "TypeForge (베타)"));
        assert(!std::strcmp(obs_source_get_name(custom), "My mic / live"));
        obs_source_set_name(manual, "ForgeType");
        obs_source_load2(labelTest);
        obs_source_load2(labelTest);
        assert(!std::strcmp(obs_source_get_name(manual), "TypeForge 2"));
        for (auto *item : {defaults, manual, custom}) {
            obs_source_filter_remove(labelTest, item);
            obs_source_release(item);
        }
        obs_source_release(labelTest);
        std::puts("TypeForge default label migration, custom labels, disabled state and collisions OK");
    }
    auto *filter = obs_source_create_private("typing_privacy", "Test filter", nullptr);
    assert(mic && filter && obs_source_get_type(filter) == OBS_SOURCE_TYPE_FILTER);
    auto *props = obs_source_properties(filter);
    assert(props && !obs_properties_get(props, "error"));
    assert(obs_properties_get(props,"keyboard_setup") && !obs_properties_get(props,"keyboard_restore"));
    assert(obs_properties_get(props,"beta_defaults"));
    auto *list = obs_properties_get(props, "mode");
    assert(list && obs_property_list_item_count(list) == 3);
    auto *d = obs_source_get_settings(filter);
    assert(obs_data_get_int(d, "mode") == int(Mode::Auto));
    assert(obs_data_get_int(d, "sensitivity") == 3);
    assert(obs_data_get_bool(d,"auto_sensitivity"));
    assert(obs_data_get_bool(d,"extra_taps"));
    auto *mix=obs_properties_get(props,"output_mix");
    assert(mix && obs_property_list_item_count(mix)==4);
    assert(obs_data_get_int(d,"output_mix")==int(MixMode::Personal));
    for (int value:{1,2,0,3}) {
        auto *selection=obs_data_create();
        obs_data_set_int(selection,"output_mix",value);
        obs_data_set_int(selection,"mode",int(Mode::Auto));
        assert(obs_property_modified(mix,selection));
        assert(obs_property_visible(obs_properties_get(props,"ai_training"))==(value==3));
        assert(obs_property_visible(obs_properties_get(props,"overlay_trim"))==(value!=0));
        for(auto *key:{"gate","soften","level"})
            assert(obs_property_visible(obs_properties_get(props,key))==(value==0));
        obs_data_release(selection);
    }
    obs_data_release(d);
    for (int i=0; i<3; ++i) {
        assert(obs_property_list_item_int(list, i) == i);
        auto *s = obs_data_create();
        obs_data_set_int(s, "mode", i);
        assert(obs_property_modified(list, s));
        assert(obs_property_visible(obs_properties_get(props,"sensitivity")) == (i == 0));
        assert(obs_property_visible(obs_properties_get(props,"activity")) == (i == 0));
        assert(obs_property_visible(obs_properties_get(props,"activity_info")) == (i == 0));
        assert(obs_property_visible(obs_properties_get(props,"extra_taps")) == (i == 0));
        assert(obs_property_visible(obs_properties_get(props,"auto_sensitivity")) == (i != 2));
        assert(obs_property_visible(obs_properties_get(props,"level")) == (i != 2));
        assert(obs_property_visible(obs_properties_get(props,"pace")) == (i != 2));
        obs_data_release(s);
    }
    obs_properties_destroy(props);
    obs_source_filter_add(mic, filter);
    // Exercise the actual properties action twice with no audio activity.
    // A copied scene cannot serialize consent.
    for (int click=0;click<2;++click) {
        auto *settings=obs_source_properties(filter);
        auto *btn=obs_properties_get(settings,"activity");
        assert(btn && std::strstr(obs_property_description(btn),click ? "끄기" : "켜기"));
        assert(obs_property_button_clicked(btn,filter));
        assert(typing::timing::read(typing::timing::App::Obs)==(click==0));
        obs_properties_destroy(settings);
        auto *saved=obs_source_get_settings(filter);
        assert(!obs_data_has_user_value(saved,"activity"));
        obs_data_release(saved);
    }
    Samples result;
    auto capture = [](void *ctx, obs_source_t *, const audio_data *a, bool) {
        auto *v = static_cast<Samples *>(ctx);
        auto *x = reinterpret_cast<const float *>(a->data[0]);
        v->insert(v->end(), x, x + a->frames);
    };
    obs_source_add_audio_capture_callback(mic, capture, &result);
    float x[480]{}, y[480]{};
    obs_source_audio packet{};
    packet.samples_per_sec = 48000;
    packet.frames = 480;
    packet.format = AUDIO_FORMAT_FLOAT_PLANAR;
    packet.speakers = SPEAKERS_STEREO;
    packet.data[0] = reinterpret_cast<uint8_t *>(x);
    packet.data[1] = reinterpret_cast<uint8_t *>(y);
    packet.timestamp = os_gettime_ns();
    auto send = [&](int n) {
        for (int i = 0; i < n; ++i) {
            obs_source_output_audio(mic, &packet);
            packet.timestamp += 10000000;
        }
        assert(result.size() == n * 480);
    };
    send(45);
    assert(result == Samples(result.size(), 0)); // Auto ignores silence
    result.clear();
    // Right-channel input must trigger both channels.
    for (int i=0; i<4; ++i) {
        strike(y, 48000);
        result.clear();
        send(1);
        std::fill_n(y, 480, 0.f);
        result.clear();
        send(14);
        if (i < 2) assert(result == Samples(result.size(), 0));
        if (i == 2) assert(*std::max_element(result.begin(),result.end()) > .001f);
    }
    result.clear();
    send(120);
    for (size_t i = 48000; i < result.size(); ++i) assert(result[i] == 0);
    d = obs_data_create();
    auto select = [&](Mode m) {
        obs_data_set_int(d, "mode", int(m));
        obs_source_update(filter, d);
        result.clear();
    };
    select(Mode::Always);
    send(45);
    assert(*std::max_element(result.begin(), result.end()) > .001f);
    select(Mode::Silent);
    send(44);
    assert(result == Samples(result.size(), 0));
    select(Mode::Always);
    send(21);
    obs_data_set_bool(d, "mute", true);
    obs_source_update(filter, d);
    std::fill_n(x, 480, .42f);
    result.clear();
    send(10);
    assert(result == Samples(result.size(), 0));
    obs_data_set_bool(d, "mute", false);
    obs_data_set_int(d, "mode", int(Mode::Auto));
    obs_source_update(filter, d);
    std::fill_n(x, 480, 0.f);
    result.clear();
    send(40);
    for (size_t i = 0; i < result.size(); ++i) assert(std::abs(result[i]) < .00001f);
    // OBS mixer mute and short bypass are independent of the filter's mute.
    select(Mode::Always);
    send(42);
    obs_source_set_muted(mic, true);
    result.clear();
    std::fill_n(x,480,.38f);
    send(4);
    assert(result == Samples(result.size(),0));
    std::fill_n(x,480,0.f);
    obs_source_set_muted(mic, false);
    result.clear();
    send(16);
    assert(result == Samples(result.size(),0));
    result.clear();
    send(30);
    obs_source_set_enabled(filter,false);
    result.clear();
    send(1);
    obs_source_set_enabled(filter,true);
    result.clear();
    send(16);
    assert(result == Samples(result.size(),0));
    select(Mode::Auto);
    auto status = [&] {
        auto *p = obs_source_properties(filter);
        assert(!obs_properties_get(p,"calibrate") && obs_properties_get(p,"adaptive"));
        std::string text = obs_property_description(obs_properties_get(p,"tone_status"));
        obs_properties_destroy(p);
        return text;
    };
    auto feedKeys = [&](int count) {
        for (int j=0;j<count;++j) {
            std::fill_n(y,480,0.f);
            if (j%15==4) strike(y,48000,5000);
            result.clear(); send(1);
        }
    };
    feedKeys(650);
    assert(status().find("적용 중")==std::string::npos);
    std::fill_n(y,480,0.f);
    result.clear(); send(230);
    assert(status().find("적용 중")==std::string::npos);
    feedKeys(410);
    std::printf("OBS sample status %s\n",status().c_str());
    assert(status().find("적용 중")!=std::string::npos);
    obs_source_save(filter);
    auto *snapshot = obs_source_get_settings(filter);
    assert(obs_data_get_int(snapshot,"tone")==0);
    assert(obs_data_get_bool(snapshot,"adaptive"));
    auto *restored = obs_source_create_private("typing_privacy", "restored",snapshot);
    auto *rp = obs_source_properties(restored);
    assert(std::strstr(obs_property_description(obs_properties_get(rp,"tone_status")),"0/8"));
    obs_properties_destroy(rp);
    obs_source_release(restored);
    obs_data_release(snapshot);
    auto *p = obs_source_properties(filter);
    assert(obs_property_button_clicked(obs_properties_get(p,"forget"),filter));
    obs_properties_destroy(p);
    result.clear(); send(1);
    assert(status().find("0/8")!=std::string::npos);
    feedKeys(210);
    assert(status().find("0/8")==std::string::npos);
    obs_source_set_muted(mic,true);
    result.clear(); send(2);
    assert(status().find("0/8")!=std::string::npos);
    obs_source_set_muted(mic,false);
    obs_data_set_bool(d, "adaptive",false);
    obs_source_update(filter,d);
    feedKeys(150);
    assert(status().find("꺼짐")!=std::string::npos);
    obs_data_set_int(d, "tone",555555);
    obs_source_update(filter,d);
    p=obs_source_properties(filter);
    assert(!obs_property_enabled(obs_properties_get(p,"profile")));
    assert(std::strstr(obs_property_description(obs_properties_get(p,"legacy")),"555555"));
    assert(obs_property_button_clicked(obs_properties_get(p,"forget"),filter));
    obs_properties_destroy(p);
    auto *cleared=obs_source_get_settings(filter);
    assert(!obs_data_get_int(cleared,"tone"));
    obs_data_release(cleared);
    obs_data_set_bool(d,"adaptive",true);
    obs_data_set_int(d,"tone",0);
    obs_source_update(filter,d);
    // Publish a synthetic registration while this real libobs filter runs.
    // LOCALAPPDATA points to a newly created test-only directory.
    profiles::Store saved;
    assert(!saved.present() && saved.save(fixture(15)));
    auto waitFor=[&](bool registered) {
        for(int i=0;i<80;++i) {
            result.clear(); send(1);
            if((status().find("100%")!=std::string::npos)==registered) return true;
            Sleep(25);
        }
        return false;
    };
    assert(waitFor(true));
    p=obs_source_properties(filter);
    assert(obs_properties_get(p,"keyboard_restore"));
    assert(obs_property_button_clicked(obs_properties_get(p,"keyboard_restore"),filter));
    obs_properties_destroy(p);
    result.clear();send(1);
    assert(status().find("100%")!=std::string::npos);
    obs_source_set_muted(mic,true);
    result.clear();send(2);
    assert(status().find("100%")==std::string::npos);
    obs_source_set_muted(mic,false);
    result.clear();send(1);
    assert(status().find("100%")!=std::string::npos);
    assert(saved.remove() && waitFor(false));
    std::puts("libobs live registration, mute, restore and removal OK");
    std::puts("hands-free calibration, session boundaries, pause, reset and opt-out OK");
    obs_data_release(d);
    obs_source_remove_audio_capture_callback(mic, capture, &result);
    obs_source_filter_remove(mic, filter);
    obs_source_release(filter);
    obs_source_release(mic);
    for (bool enabled : {false, true}) {
        auto *legacy = obs_data_create();
        obs_data_set_bool(legacy, "keys", enabled);
        auto *old = obs_source_create_private("typing_privacy", "old settings", legacy);
        auto *migrated = obs_source_get_settings(old);
        assert(obs_data_get_int(migrated, "mode") == int(enabled ? Mode::Always : Mode::Silent));
        assert(!obs_data_has_user_value(migrated, "keys"));
        assert(obs_data_get_int(migrated,"output_mix")==int(MixMode::Filtered));
        obs_data_release(migrated);
        obs_source_release(old);
        obs_data_release(legacy);
    }
    // Same path as the installation request, using only simulated audio inputs.
    assert(quick::attach() == quick::Result::Ambiguous);
    input.id = "wasapi_input_capture";
    obs_register_source(&input);
    auto *one = obs_source_create(input.id, "Virtual A", nullptr, nullptr);
    auto *two = obs_source_create(input.id, "Virtual B", nullptr, nullptr);
    assert(quick::attach() == quick::Result::Ambiguous);
    assert(quick::attach([](const quick::Devices&){return -1;})==quick::Result::Cancelled);
    assert(quick::attach([](const quick::Devices&){return 0;},[](){return false;})==quick::Result::Busy);
    auto picked=[](const quick::Devices &items) {
        for(unsigned i=0;i<items.size();++i)if(quick::label(items[i])==L"Virtual B")return int(i);
        return -1;
    };
    assert(quick::attach(picked)==quick::Result::Added);
    assert(!obs_source_get_filter_by_name(one,"TypeForge"));
    auto *sel=obs_source_get_filter_by_name(two,"TypeForge");assert(sel);
    auto *older=obs_data_create();obs_data_set_bool(older,"mute",true);
    obs_data_set_int(older,"mode",int(Mode::Silent));obs_data_set_bool(older,"adaptive",false);
    obs_data_set_int(older,"output_mix",1);obs_source_update(sel,older);obs_data_release(older);
    auto *view=obs_source_properties(sel);
    assert(obs_property_button_clicked(obs_properties_get(view,"beta_defaults"),sel));
    obs_properties_destroy(view);
    auto *configured=obs_source_get_settings(sel);
    assert(obs_data_get_bool(configured,"mute") && obs_data_get_bool(configured,"adaptive") &&
        obs_data_get_int(configured,"mode")==int(Mode::Auto) && obs_data_get_int(configured,"output_mix")==3);
    assert(!obs_data_has_user_value(configured,"activity"));
    obs_data_release(configured);obs_source_filter_remove(two,sel);obs_source_release(sel);
    std::puts("Beta picker cancel, busy, selected source and recommended settings preserving mute OK");
    obs_source_remove(two);
    obs_source_release(two);
    assert(quick::attach() == quick::Result::Added);
    assert(quick::attach() == quick::Result::Existing);
    auto *quickFilter = obs_source_get_filter_by_name(one,"TypeForge");
    assert(quickFilter);
    obs_source_set_enabled(quickFilter,false);
    assert(quick::attach() == quick::Result::Disabled);
    assert(!obs_source_enabled(quickFilter));
    obs_source_filter_remove(one,quickFilter);
    obs_source_release(quickFilter);
    input.id = "keyveil_audio_filter";
    input.type = OBS_SOURCE_TYPE_FILTER;
    obs_register_source(&input);
    auto *other = obs_source_create_private(input.id, "Existing masking filter", nullptr);
    assert(other);
    obs_source_filter_add(one,other);
    assert(quick::attach()==quick::Result::Conflict);
    obs_source_filter_remove(one,other);
    obs_source_release(other);
    obs_source_release(one);
    std::ofstream("request-fixture.flag") << "1";
    assert(quick::consume("request-fixture.flag") && !quick::consume("request-fixture.flag"));
    std::puts("single mic attach, multiple inputs skipped, existing/disabled preserved, KeyVeil conflict, one-time request OK");
    obs_shutdown();
    std::puts("libobs load, mode UI, legacy settings, right mic, auto start/stop, live switching, mute OK");
}

static void check(int rate) {
    Engine a(rate, 2, 123), b(rate, 1, 123);
    assert(a.valid() && b.valid());
    Samples x(rate), y(rate), z(rate);
    for (int i = 0; i < rate; i += 2107) y[i] = .5f;
    float *pair[]{x.data(), y.data()};
    Settings always;
    always.mode = Mode::Always;
    a.process(pair, rate, always);
    for (int pos = 0; pos < rate; pos += 257) {
        float *mono[]{z.data()+pos};
        b.process(mono, std::min(257, rate-pos), always);
    }
    assert(x == z);
    assert(*std::max_element(x.begin(), x.end()) > .001f);
    for (auto v : y) assert(std::isfinite(v) && std::abs(v) <= 1.f);
    b.reset();
    float *mono[]{z.data()};
    b.process(mono, rate*3/100, {0, 6, true});
    for (int i=0; i<rate/100; ++i) assert(z[i] == 0);
    // Onset and release must be independent of call size, and no tail after reset.
    Samples test(rate*2), silent, chunks;
    for (int i : {100,250,405,550,710}) strike(test.data() + i*rate/1000, rate);
    silent = chunks = test;
    Engine suppress(rate,1,123);
    float *p[]{silent.data()};
    suppress.process(p, uint32_t(silent.size()), {0,6,true,true,Mode::Silent});
    Engine whole(rate,1,123);
    p[0] = test.data();
    whole.process(p, uint32_t(test.size()), {});
    for (int i = 0; i < rate*2; ++i) {
        assert(std::isfinite(test[i]));
        if (i < rate*4/10 || i >= rate*16/10) assert(silent[i] == test[i]);
    }
    assert(test != silent);
    whole.reset();
    Samples blank(rate);
    p[0] = blank.data();
    whole.process(p, rate, {});
    assert(blank == Samples(rate,0));
    Engine segmented(rate,1,123);
    for (int i=0; i<rate*2; i+=301) {
        p[0] = chunks.data()+i;
        segmented.process(p, std::min(301,rate*2-i), {});
    }
    assert(chunks == test);
    // Once active, extra hits must not schedule additional synthetic key presses.
    // Feed the right channel, measure only the left, and vary the middle of a run.
    auto generated = [&](bool extra) {
        Engine synth(rate,2,532);
        Samples left(rate*2), right(rate*2);
        for (int i : {100,250,400,650,900}) strike(right.data()+i*rate/1000,rate);
        if (extra) strike(right.data()+520*rate/1000, rate);
        float *stereo[]{left.data(),right.data()};
        synth.process(stereo,uint32_t(left.size()),{});
        assert(*std::max_element(left.begin(),left.end()) > .001f);
        return left;
    };
    assert(generated(true) == generated(false));
    std::printf("%d Hz chunking, reset, finite output, shared click clock OK\n", rate);
}

static void acoustics(int rate) {
    constexpr unsigned code=555555; // legacy preset
    keyveil::Acoustics quick(73);
    float input[480]{}, gains[10]{};
    const float *p[]{input};
    strike(input,48000);
    quick.measure(p,1,gains);
    assert(gains[0]==1);
    std::fill_n(input,480,0.f);
    quick.measure(p,1,gains);
    quick.measure(p,1,gains);
    assert(gains[0] < .6f); // first impulse, no AI trigger required
    quick.reset();
    quick.measure(p,1,gains);
    assert(gains[0]==1);
    Engine a(rate,1,7),b(rate,1,7);
    Settings s;
    s.mode=Mode::Always;
    Samples y(rate), z(rate);
    float *pair[]={y.data()};
    a.process(pair,rate,s);
    s.tone=code;
    pair[0]=z.data();
    b.process(pair,rate,s);
    assert(y!=z);
    for(float v:z) assert(std::isfinite(v) && std::abs(v)<=s.volume);
    std::printf("%d Hz early transient, legacy timbre output and bounds OK\n",rate);
}
static float roughness(const float *x, int n) {
    double power=0, difference=0;
    for(int i=1;i<n;++i) {
        assert(std::isfinite(x[i]) && std::abs(x[i])<=1.f);
        power+=x[i]*x[i];
        difference+=(x[i]-x[i-1])*(x[i]-x[i-1]);
    }
    assert(power>1.e-3);
    return float(difference/power);
}

static void timbreTests() {
    using namespace typing::timbre;
    Generator gen(501), repeat(501);
    Profile low{}, inverse{}, high{}, background{};
    float x[48*48]{};
    auto read=[&](int offset){return x+(offset+20)*48;};
    strike(read(0),48000,1500);
    assert(gen.learn(low,read));
    for(float &v:x) v=-v;
    assert(gen.learn(inverse,read));
    strike(read(0),48000,5000);
    assert(gen.learn(high,read));
    // A steady tone, even a loud one, must not become a strike.
    for(int i=0;i<48*48;++i) x[i]=.18f*std::sin(6.283185f*1500*i/48000);
    assert(!gen.learn(background,read));
    Samples a(length), b(length), c(length);
    gen.synthesize(a.data(),low,low,low,false);
    repeat.synthesize(b.data(),inverse,inverse,inverse,false);
    assert(a==b); // polarity is lost before the new excitation is drawn
    gen.synthesize(b.data(),low,low,low,false);
    assert(a!=b && a.front()==0 && a.back()==0);
    gen.synthesize(c.data(),high,high,high,false);
    assert(roughness(c.data(),length)>4*roughness(a.data(),length));
    std::puts("Background rejection, phase independence, fresh waveforms and personalized pitch OK");
}

static void bankTests() {
    auto bank = std::make_unique<Calibration>(41);
    float quiet[480]{}, attack[480]{};
    strike(attack,48000);
    auto push = [&](bool hit, bool typing, float vad) {
        const float *p[]{quiet,hit ? attack : quiet};
        bank->capture(p,2,typing);
        bank->finish(2,vad);
    };
    for (int i=0;i<1000;++i) push(i%10==0,true,1.f);
    assert(bank->status()==0); // sustained speech, even with a typing decision
    bank->clear();
    for (int i=0;i<1000;++i) push(i%10==0,false,0.f);
    assert(bank->status()==0);
    for (int i=0;i<48;++i) push(i%10==0,true,0.f);
    assert(Calibration::size(bank->status())==0);
    bank->clear();
    // A repeated middling model score alone cannot open the bank.
    for (int i=0;i<1000;++i) push(i%10==0,true,0.f);
    assert(!Calibration::size(bank->status()));
    bank->clear();
    strike(attack,48000,5000);
    // Isolated speech near each attack vetoes even a percussive context.
    for (int i=0;i<1000;++i) push(i%10==0,true,i%10==2 ? .5f : 0.f);
    assert(!Calibration::size(bank->status()));
    bank->clear();
    // Reach the timer threshold first. Eight late attacks must all age
    // independently, even when the user has already stopped typing.
    // Five preliminary hits prime the six-vote consistency check.
    for (int i=0;i<900;++i) push(i>=750 && i<880 && i%10==0,true,0.f);
    assert(Calibration::seconds(bank->status())==8 && Calibration::size(bank->status())==8);
    assert(!bank->ready() && bank->next(true)==0);
    for (int i=0;i<282;++i) push(false,false,0.f);
    assert(!bank->ready());
    push(false,false,0.f);
    assert(bank->ready());
    auto draw=[&] {
        bank->stopVoices();
        Samples pcm(timbre::length);
        for (int i=0;i<timbre::length;++i) pcm[i]=bank->next(i==0);
        float ratio=roughness(pcm.data(),timbre::length);
        assert(ratio>.23f && ratio<.65f); // follows the 5 kHz strikes
        return pcm;
    };
    auto first=draw();
    assert(first!=draw());
    for (float &x:attack) x=-x;
    for (int i=0;i<11000;++i) push(i%10==0,true,0.f);
    assert(Calibration::size(bank->status())==100);
    for (int i=0;i<100;++i) assert(first!=draw());
    bank->clear();
    assert(!bank->ready() && !bank->status() && !bank->next(true));
    std::puts("voice veto, detection, 8 taps, 3 s delay, synthesized waveform, 100-slot bank and erase OK");
}

static void stageTests() {
    auto bank=std::make_unique<Calibration>(931);
    float silence[480]{}, tap[480]{};
    strike(tap,48000,5000);
    auto feed=[&](int n,int hits) {
        for (int k=0;k<n;++k) {
            const float *p[]{k>=60 && k%10==0 && (k-60)/10<hits ? tap : silence};
            bank->capture(p,1,true);
            bank->finish(1,0);
        }
    };
    auto check=[&](unsigned count,unsigned percent) {
        if (Calibration::size(bank->status())!=count) std::fprintf(stderr,"expected %u saw %u\n",count,Calibration::size(bank->status()));
        assert(Calibration::size(bank->status())==count);
        assert(Calibration::percent(bank->status())==percent);
        int used=0;
        for (int j=0;j<20000;++j) used+=bank->useTap();
        assert(std::abs(used/200.f-percent)<1.f);
    };
    // Each run starts after the preceding four-second vote window.
    // Five preliminary impacts rebuild confidence before collection.
    feed(900,12); check(7,0);
    feed(600,6); check(8,30);
    feed(600,12); check(15,30);
    feed(600,6); check(16,70);
    feed(700,18); check(29,70);
    feed(130,6); check(30,70); // newest profile still in quarantine
    feed(300,0); check(30,100);
    bank->clear(); check(0,0);
    TypingDetector detector;
    float noise[480]; const float *p[]{silence};
    for(int i=0;i<100;++i) detector.feed(p,1,3,true);
    assert(detector.edgeFloor()<4.e-7f);
    for(int i=0;i<480;++i) noise[i]=(i%2 ? -.004f : .004f);
    p[0]=noise;
    for(int i=0;i<100;++i) detector.feed(p,1,3,true);
    assert(detector.edgeFloor()>4.e-7f);
    detector.feed(p,1,3,false);
    assert(detector.edgeFloor()==4.e-7f);
    std::puts("0/30/70/100 percent boundaries, draw proportions, delay and automatic noise floor OK");
}

static void assistTests() {
    // Repeated synthetic taps exercise the same vote buffer as real capture.
    auto bank = std::make_unique<Calibration>(734);
    float quiet[480]{}, attack[480]{};
    strike(attack,48000,5000);
    auto step = [&](bool hit, float speech, bool enabled=true) {
        bool assist = bank->updateAssist(enabled);
        const float *p[]{hit ? attack : quiet};
        bank->capture(p,1,false);
        bank->finish(1,speech);
        return assist;
    };
    for (int i=0;i<300;++i) assert(!step(i%6==0,0.f));
    bool assisted=false;
    for (int i=0;i<400;++i) assisted|=step(i%6==0,0.f);
    assert(assisted);
    for (int i=0;i<30;++i) step(i%6==0,1.f);
    assert(!step(false,1.f)); // sustained speech does not add a trigger
    for (int i=0;i<150;++i) step(false,0.f);
    assert(!step(false,0.f));
    assisted=false;
    for (int i=0;i<150;++i) assisted|=step(i%6==0,0.f);
    assert(assisted);
    assert(!step(false,0.f,false));
    for (int i=0;i<200;++i) assert(!step(i%6==0,0.f));
    bank->clear();
    for (int i=0;i<290;++i) assert(!step(i%6==0,0.f));
    assert(!bank->status());
    std::puts("Assist requires persistent taps, resets on opt-out/clear and expires between bursts");
}


static void adaptiveStream(int rate) {
    Engine whole(rate,1,123), segmented(rate,1,123);
    Samples x(rate*11);
    for (int i=rate/10;i<int(x.size())-rate/100;i+=rate*15/100) strike(x.data()+i,rate,5000);
    Samples y=x;
    float *p[]={x.data()};
    whole.process(p,unsigned(x.size()),{});
    for (int i=0;i<int(y.size());i+=283) {
        p[0]=y.data()+i;
        segmented.process(p,std::min(283,int(y.size())-i),{});
    }
    assert(x==y && whole.status()==segmented.status() && Calibration::ready(whole.status()));
    p[0]=x.data();
    Settings settings;
    settings.adaptive=false;
    whole.process(p,1,settings);
    settings.mode=Mode::Silent;
    settings.adaptive=true;
    segmented.process(p,1,settings);
    assert(!whole.status() && !segmented.status());
    std::printf("%d Hz auto-match across packet boundaries, silent mode and disable OK\n",rate);
}

// Simulate OS events without registering an input device.
struct StubTiming {
    bool running=false;
    static inline int launches=0;
    bool start(){running=true;++launches;return true;}
    void check(){}
    void stop(){running=false;}
    void pause(){}
    bool live() const{return running;}
    bool requested() const{return running;}
    bool sample(PressBlock &p,uint64_t,unsigned,unsigned){p.size=0;return running;}
};
static void optInTests(){
    using namespace typing::timing;
    assert(!typing::timing::read(App::Obs) && !typing::timing::read(App::Calls));
    Session<StubTiming> session(false);
    PressBlock out{};
    session.sample(out,0,480,48000);
    session.service(GetTickCount64());
    assert(!session.live() && StubTiming::launches==0);
    assert(remember(true) && typing::timing::read(App::Obs));
    assert(!typing::timing::read(App::Calls));
    session.service(GetTickCount64());
    assert(!session.requested()); // no audio
    session.sample(out,0,480,48000);
    session.service(GetTickCount64());
    assert(session.live() && StubTiming::launches==1);
    session.pause();session.service(GetTickCount64());
    assert(!session.live() && obsAllowed);
    obsAllowed=false;
    obsAllowed=typing::timing::read(App::Obs);
    Session<StubTiming> restarted(false);
    assert(!restarted.live() && obsAllowed);
    restarted.sample(out,0,480,48000);
    restarted.service(GetTickCount64());
    assert(restarted.live() && StubTiming::launches==2);
    restarted.service(GetTickCount64()+800);
    assert(!restarted.requested());
    assert(typing::timing::write(App::Calls,true) && remember(false));
    assert(!typing::timing::read(App::Obs) && typing::timing::read(App::Calls));
    restarted.sample(out,0,480,48000);
    restarted.service(GetTickCount64());
    assert(!restarted.live() && !obsAllowed);
    auto file=std::filesystem::path(typing::timing::path(profiles::folder(),App::Obs));
    {std::ofstream bad(file);bad<<"11";}
    assert(!typing::timing::read(App::Obs));
    assert(typing::timing::write(App::Calls,false) && remember(false));
    std::puts("Beta saved opt-in: off by default, resume on audio only, stop, restart, idle, revoke, corrupted flag and separate Calls OK");
}
static void activityTests() {
    using namespace presence;
    Mailbox box{};
    PressBlock out;
    constexpr uint64_t t=4000000000ULL;
    assert(!box.sample(10,out,t,480,48000));
    assert(isPress(RIM_TYPEKEYBOARD,RI_KEY_MAKE));
    assert(isPress(RIM_TYPEKEYBOARD,RI_KEY_E0));
    assert(!isPress(RIM_TYPEKEYBOARD,RI_KEY_E0|RI_KEY_BREAK));
    assert(!isPress(RIM_TYPEMOUSE,0));
    assert(outputStart(t,t+10000000,480,48000)==t-30000000);
    assert(outputStart(0,t+10000000,441,44100)==t-30000000);
    assert(outputStart(t-2000000000,t+10000000,480,48000)==t-30000000);
    box.enabled=1;
    box.running=1;
    box.heartbeat=1;
    auto &q=box.pending;
    for(int j=0;j<100;++j) {
        assert(q.push(t-300000000) && q.push(t-1000000)); // expired and late
        assert(q.push(t+2500000) && q.push(t+2500000) && q.push(t+10000000));
        assert(box.sample(11,out,t,480,48000) && out.size==3);
        assert(out.offset[0]==0 && out.offset[1]==120 && out.offset[2]==120);
        assert(box.sample(21,out,t+10000000,480,48000) && out.size==1 && !out.offset[0]);
        assert(box.sample(31,out,t+20000000,480,48000) && !out.size);
    }
    for(unsigned i=0;i<PressBlock::capacity;++i) assert(q.push(t));
    assert(!q.push(t));
    box.pause();
    assert(box.sample(11,out,t,480,48000) && !out.size);
    assert(q.push(t));
    assert(!box.sample(451,out,t,480,48000) && !out.size);
    box.heartbeat=-8;
    assert(box.sample(20,out,t,480,48000) && !out.size);
    assert(q.push(t));
    box.stop();
    assert(!box.sample(21,out,t,480,48000));
    for(auto &stamp:q.ns) assert(!stamp);
    Link link;
    assert(!link.requested() && !link.live());
    assert(link.start() && link.requested());
    // No audio request. The real helper must acknowledge its inherited
    // mapping without subscribing to keyboard input.
    for (int i=0;i<100 && !link.waiting();++i) Sleep(10);
    assert(link.waiting() && !link.live());
    link.stop();
    assert(!link.requested());
    for (int offset=-7;offset<=12;++offset) {
        Hybrid h;
        bool hit=false;
        for (int b=0;b<40;++b)
            hit |= h.step(b==10,b==12+offset,true);
        assert(hit==(offset>=-5 && offset<=10));
    }
    Hybrid h;
    assert(!h.step(true,false,false,true) && h.matchedNow);
    assert(!h.step(true,true,false));
    assert(!h.step(false,true,false)); // one hint cannot confirm two impacts
    assert(h.step(true,true,false));
    for (int i=0;i<48;++i) h.step(false,false,false);
    assert(!h.step(true,false,true));
    std::puts("Helper handshake, press queue, stale heartbeat, wrap, -50/+100 ms and coincidence OK");
}

static void hybridTests(int rate) {
    const int block=rate/100;
    // A fixed signal with 150 ms gaps. No physical input, microphone or key log.
    const int length=1100;
    enum class Hint { Offline, Quiet, Activity };
    auto render=[&](Hint state, bool audio, bool chunks, bool adaptive, Mode mode, int offset) {
        Settings s;
        s.adaptive=adaptive;
        s.mode=mode;
        Engine e(rate,1,123);
        Samples pcm(length*block);
        float *p[1];
        for (int t=0;t<length;++t) {
            auto *x=pcm.data()+t*block;
            if (audio && t%15==5) strike(x,rate,5000);
            PressBlock hits;
            if (state==Hint::Activity && t%15==5+offset) hits.offset[hits.size++]=0;
            s.presses=state==Hint::Offline ? nullptr : &hits;
            p[0]=x;
            if (chunks) {
                e.process(p,73,s);
                hits.size=0;
                p[0]+=73;
                e.process(p,block-73,s);
            } else e.process(p,block,s);
        }
        if (mode==Mode::Auto && state==Hint::Activity && audio && adaptive) {
            assert(Calibration::ready(e.status()));
            s.presses=nullptr;
            float drop=0;
            p[0]=&drop;
            e.process(p,1,s);
            assert(!e.status());
        } else if (mode==Mode::Auto && (state==Hint::Quiet || !audio || !adaptive)) {
            assert(e.status()==0);
        }
        return pcm;
    };
    auto expected=render(Hint::Offline,true,false,false,Mode::Silent,0);
    assert(render(Hint::Quiet,true,false,true,Mode::Auto,0)==expected);
    assert(render(Hint::Activity,false,false,true,Mode::Auto,0)!=Samples(length*block,0));
    auto active=render(Hint::Activity,true,false,true,Mode::Auto,0);
    assert(active!=expected);
    assert(active==render(Hint::Activity,true,true,true,Mode::Auto,0));
    assert(expected==render(Hint::Activity,true,false,false,Mode::Silent,0));
    assert(render(Hint::Activity,true,false,false,Mode::Always,0)==
           render(Hint::Offline,true,false,false,Mode::Always,0));
    // No key data or microphone input. Packet boundaries must not change
    // timing or stereo phase, even with simultaneous presses and registration.
    auto scheduled=[&](bool registered,bool split,bool chord) {
        Engine engine(rate,2,77);
        auto k=fixture(15);
        if (registered) engine.setKeyboard(&k);
        auto renderFrames=rate/2;
        Samples left(renderFrames),right(renderFrames);
        const int t0=block+77;
        int times[]={t0,t0+5,t0+5,t0+block*3,rate/4};
        int used=0;
        for(int j=0;j<renderFrames;) {
            int n=std::min(split?73:block,renderFrames-j);
            PressBlock hits;
            for(int i=0;i<5;++i)
                if ((chord || i!=2) && times[i]>=j && times[i]<j+n)
                    hits.offset[hits.size++]=times[i]-j;
            Settings s;
            s.presses=&hits;
            s.extraTaps=false; // Regression for the direct-only option.
            s.pace=split?9:3;
            float *p[]={left.data()+j,right.data()+j};
            used+=engine.process(p,n,s);
            j+=n;
        }
        assert(used==(chord?5:4) && left==right && engine.registered()==registered);
        assert(std::all_of(left.begin(),left.begin()+t0,[](float v){return v==0;}));
        assert(std::any_of(left.begin()+t0,left.begin()+t0+rate/200,[](float v){return v!=0;}));
        assert(std::all_of(left.end()-block*5,left.end(),[](float v){return v==0;}));
        return left;
    };
    for(bool reg:{false,true}) {
        auto chord=scheduled(reg,false,true);
        assert(chord==scheduled(reg,true,true));
        assert(chord!=scheduled(reg,false,false));
    }
    auto early=render(Hint::Activity,true,false,false,Mode::Auto,-2);
    assert(early!=expected && early!=render(Hint::Activity,true,false,false,Mode::Auto,1));
    std::printf("%d Hz direct: silence, chord, packet boundaries, stereo and registered tone OK\n",rate);
}

static void extraTapTests(int rate) {
    // Replay identical clocks, replacing the first due tap with a chord.
    GapTaps a(rate,123),b(rate,123);
    for(int i=0;i<rate;++i) assert(!a.step(false) && !b.step(false));
    assert(!a.step(true) && !b.step(true));
    int due=0;
    for(int i=1;i<rate;++i) {
        if(a.step(false)) {
            due=i;
            assert(!b.step(true));
            break;
        }
        assert(!b.step(false));
    }
    assert(due>=rate*62/1000 && due<=rate*245/1000);
    int extra=0;
    for(int i=1;i<=2*rate;++i) {
        if(b.step(false)) {
            ++extra;
            assert(i>=rate*62/1000 && i<rate*11/10);
        }
    }
    assert(extra>0);
    b.step(true);
    b.clear();
    for(int i=0;i<rate;++i) assert(!b.step(false));
    // Real presses at 40 ms intervals always preempt the pending extra.
    for(int i=0;i<rate;++i) assert(!b.step(i%(rate/25)==0));

    // Render a single isolated hit on silence. A separate RNG governs
    // the schedule, leaving the first attack bit-identical to 0.10.0.
    enum Control { Normal, Off, Disable, Reset, Disconnect };
    auto render=[&](Control control, int packet, bool enrolled) {
        Engine e(rate,1,123);
        auto k=fixture(15);
        if (enrolled) e.setKeyboard(&k);
        Settings s;
        assert(s.extraTaps);
        Samples out(rate*2);
        int used=0;
        const int at=rate/4, cancel=at+rate/40;
        for(int j=0;j<int(out.size());) {
            int n=std::min(packet,int(out.size())-j);
            if (j<cancel) n=std::min(n,cancel-j);
            if (j==cancel && control==Reset) e.reset();
            PressBlock hits;
            if (at>=j && at<j+n) hits.offset[hits.size++]=at-j;
            s.presses=(control==Disconnect && j>=cancel) ? nullptr : &hits;
            s.extraTaps=control!=Off && !(control==Disable && j>=cancel);
            float *p[]={out.data()+j};
            used+=e.process(p,n,s);
            j+=n;
        }
        assert(used==1);
        if(!enrolled) assert(!e.status());
        assert(std::all_of(out.begin(),out.begin()+at,[](float v){return !v;}));
        assert(std::all_of(out.begin()+rate,out.end(),[](float v){return !v;}));
        return out;
    };
    for (bool enrolled:{false,true}) {
        auto dry=render(Off,rate/100,enrolled);
        auto wet=render(Normal,rate/100,enrolled);
        assert(std::equal(dry.begin(),dry.begin()+rate/4+due,wet.begin()));
        assert(dry!=wet && wet==render(Normal,73,enrolled));
        assert(dry==render(Disable,73,enrolled));
        for (auto mode:{Reset,Disconnect}) {
            auto out=render(mode,73,enrolled);
            assert(std::all_of(out.begin()+rate/4+rate/40,out.end(),[](float v){return !v;}));
        }
    }
    std::printf("%d Hz extra taps: priority, bounded tail, cancel, no feedback, registration and chunking OK\n",rate);
}

static void overlayTests(int rate) {
    const int delay=3*(rate/100);
    Samples left(rate),right(rate);
    for(int i=0;i<rate;++i) {
        left[i]=float(i%313-156)/1024;
        right[i]=float(i%173-86)/512;
    }
    auto render=[&](MixMode mix,bool strike,int packet) {
        Engine e(rate,2,123);
        Settings s;
        s.output=mix;
        s.adaptive=false;
        Samples l=left,r=right;
        for(int i=0;i<rate;) {
            int n=std::min(packet,rate-i);
            PressBlock hits{};
            if(strike) for(int at:{delay+21,delay*4,delay*7+33})
                if(i<=at && at<i+n) hits.offset[hits.size++]=at-i;
            s.presses=&hits;
            float *p[]={l.data()+i,r.data()+i};
            assert(e.process(p,n,s)==hits.size);
            i+=n;
        }
        for(int i=0;i<rate;++i) {
            float a=i<delay?0.f:left[i-delay], b=i<delay?0.f:right[i-delay];
            if(!strike) assert(l[i]==a && r[i]==b);
            l[i]-=a;
            assert(std::abs(l[i]-(r[i]-b))<2.e-6f);
        }
        e.reset();
        Samples empty(delay),other(delay);
        float *p[]={empty.data(),other.data()};
        PressBlock none{};
        s.presses=&none;
        e.process(p,delay,s);
        for(int i=0;i<delay;++i) assert(!empty[i] && !other[i]);
        return l;
    };
    assert(render(MixMode::Personal,true,67)==render(MixMode::Balanced,true,480));
    assert(render(MixMode::Soft,false,73)==render(MixMode::Balanced,false,441));
    auto c=render(MixMode::Soft,true,73),d=render(MixMode::Balanced,true,480);
    assert(*std::max_element(d.begin(),d.end())>.001f);
    for(int i=0;i<rate;++i) assert(std::abs(c[i]-d[i]*.501187234f)<2.e-6f);
    assert(overlaySum(.99f,.5f)==1.f && overlaySum(-.99f,-.5f)==-1.f);
    assert(overlaySum(1.1f,.5f)==1.1f);
    std::printf("%d Hz overlay: exact dry, trim ratio, peak guard, stereo and reset OK\n",rate);
}

// Synthetic broadband taps exercise the personal mask without private media.
static void learningTests(int rate) {
    const int hop=rate/100;
    auto model=std::make_unique<typing::local::Personal>(hop);
    float dry[2][1440]{};
    const float *planes[]={dry[0],dry[1]};
    uint32_t state=132;
    for(int i=0;i<3*hop;++i) {
        state=1664525*state+1013904223;
        dry[0][i]=(float(state>>8)/16777216.f-.5f)*.048f;
        dry[1][i]=-dry[0][i];
    }
    auto advance=[&](bool press,float vad) {
        for(int i=0;i<hop;++i) model->tick(press && i==0);
        model->advance(planes,0,2,vad,false);
    };
    for(int i=0;i<20;++i) advance(false,0.f);
    assert(!model->count());
    for(int i=0;i<20;++i) advance(true,.9f);
    assert(!model->count());
    for(int i=0;i<4200;++i) advance(true,0.f);
    assert(model->count()==4096 && model->percent()==100);
    {
        using namespace typing::profiles;
        auto trained=std::make_unique<Profile>();
        assert(model->snapshot(trained->model));
        trained->keyboard=fixture();trained->tones=12;
        auto dir=std::filesystem::absolute("saved-"+std::to_string(rate)+"-"+std::to_string(GetTickCount64()));
        assert(std::filesystem::create_directory(dir));
        Store db(dir.wstring());
        Record old; old.keyboard=fixture();
        DATA_BLOB b{sizeof(old),reinterpret_cast<BYTE*>(&old)};
        Bytes sealed;
        assert(CryptProtectData(&b,nullptr,nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&sealed.blob));
        {std::ofstream f(dir/"keyboard-v1.bin",std::ios::binary); f.write((char*)sealed.blob.pbData,sealed.blob.cbData);}
        auto read=std::make_unique<Profile>();
        assert(db.load(*read)==State::Valid && read->tones==12 && read->model.schema==0);
        assert(db.save(*trained));
        assert(db.load(*read)==State::Valid && !memcmp(trained.get(),read.get(),sizeof(Profile)));
        read->model.last[0][4]=NAN; assert(!db.save(*read));
        assert(db.load(*read)==State::Valid && read->model.valid());
        auto restored=std::make_unique<Engine>(rate,2,123);
        Source in(db);
        assert(in.apply(*restored));
        float x[480]{},y[480]{},*p[]={x,y};
        Settings set; set.output=MixMode::Personal;
        restored->process(p,hop,set);
        assert(restored->registered() && restored->restoredAI() && restored->aiFrames()==4096);
        local::Weights copy;
        assert(restored->exportModel(copy) && !memcmp(&copy,&trained->model,sizeof copy));
        restored->reset(); set.adaptive=false; restored->process(p,hop,set);
        assert(!restored->registered() && !restored->restoredAI() && !restored->aiFrames());
        set.adaptive=true; restored->process(p,hop,set); assert(restored->restoredAI());
        auto other=std::make_unique<Engine>(rate==44100 ? 48000:44100,1,98);
        other->setKeyboard(&read->keyboard,&read->model);
        other->process(p,1,set);assert(!other->restoredAI() && other->registered());
        read->tones=4;assert(db.save(*read));
        assert(db.load(*read)==State::Valid && read->tones==4 && !timbre::valid(read->keyboard.hits[4]));
        auto next=std::make_unique<Enrollment>(rate,1);
        next->resume(read->keyboard,read->tones,read->model);
        next->feed(nullptr,3*rate);
        assert(next->aiPercent()==100 && Calibration::size(next->status())==4);
        assert(db.remove() && !db.present());
        std::puts("Legacy migration, sealed AI restart, invalid weights, partial resume and sample-rate mismatch OK");
    }
    float sum=0;
    for(int i=0;i<hop;++i) {
        auto l=model->filter(dry[0][i],0,i);
        auto r=model->filter(dry[1][i],1,i);
        assert(std::isfinite(l) && std::abs(l+r)<1.e-6f);
        sum+=std::abs(l-dry[0][i]);
    }
    assert(sum>.01f);
    for(int i=0;i<17;++i) advance(false,0.f);
    for(int i=0;i<hop;++i) assert(model->filter(dry[0][i],0,i)==dry[0][i]);
    model->reset();
    assert(!model->count() && !model->percent());
    model->advance(planes,0,1,0.f,true);
    assert(model->count()==1);
    std::printf("%d Hz E: learns only near taps, VAD guard, 4096 cap, shared stereo gains, idle bypass, reset, mic fallback OK\n",rate);
}

int main(int argc, char **argv) {
    if (argc == 1) {
        assert(SetDllDirectoryW(L"C:\\Program Files\\obs-studio\\bin\\64bit"));
        auto home=std::filesystem::absolute("profile-tests-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64()));
        assert(std::filesystem::create_directory(home));
        assert(SetEnvironmentVariableW(L"LOCALAPPDATA",home.c_str()));
        registrationTests();
        optInTests();
        activityTests();
        hybridTests(48000);
        hybridTests(44100);
        extraTapTests(48000);
        extraTapTests(44100);
        learningTests(48000);
        learningTests(44100);
        overlayTests(48000);
        overlayTests(44100);
        timbreTests();
        bankTests();
        stageTests();
        assistTests();
        adaptiveStream(48000);
        adaptiveStream(44100);
        integration();
        acoustics(48000);
        acoustics(44100);
        check(48000);
        check(44100);
        return 0;
    }
    // Batch test interface: one normalized, mono, 48 kHz 5 s clip per row.
    if (argc == 3 && std::string(argv[1]) == "--detect") {
        std::ifstream in(argv[2], std::ios::binary);
        if (!in) return 2;
        Samples clip(5*48000);
        while (in.read((char*)clip.data(), clip.size()*sizeof(float))) {
            for (int s=1; s<=5; ++s) {
                TypingDetector detector;
                int active = 0;
                for (size_t i=0; i<clip.size(); i+=480) {
                    const float *block[]{clip.data()+i};
                    if (detector.feed(block,1,s)) ++active;
                }
                std::printf("%d ",active);
            }
            std::puts("");
        }
        return in.eof() && !in.gcount() ? 0 : 2;
    }
    // One independent, 30 s mono stream. Only aggregate milestones
    // leave this process. Test audio is never written by the plug-in.
    if (argc==3 && std::string(argv[1])=="--trial") {
        std::ifstream in(argv[2],std::ios::binary);
        if (!in) return 2;
        Engine engine(48000,1,123);
        if (!engine.valid()) return 3;
        unsigned first=0,seventy=0,full=0;
        float frame[480], *p[]{frame};
        for (unsigned i=1;i<=3000;++i) {
            if (!in.read((char*)frame,sizeof(frame))) return 2;
            engine.process(p,480,{});
            for (float y:frame) if (!std::isfinite(y) || std::abs(y)>1.f) return 4;
            auto share=Calibration::percent(engine.status());
            if (share>=30 && !first) first=i;
            if (share>=70 && !seventy) seventy=i;
            if (share==100 && !full) full=i;
        }
        if (in.peek()!=EOF) return 2;
        std::printf("%u %u %u %u %u\n",first,seventy,full,Calibration::size(engine.status()),
                    Calibration::seconds(engine.status()));
        return 0;
    }
    if (argc == 4 && std::string(argv[1]) == "--samples") {
        std::ifstream in(argv[2],std::ios::binary);
        std::ofstream out(argv[3],std::ios::binary);
        if (!in || !out) return 2;
        Engine engine(48000,1,123);
        assert(engine.valid());
        float frame[480], *p[]{frame};
        int index=0;
        while (in.read((char*)frame,sizeof(frame))) {
            engine.process(p,480,{});
            out.write((char*)frame,sizeof(frame));
            ++index;
            auto s=engine.status();
            std::printf("%d %u %u %d\n",index,Calibration::seconds(s),Calibration::size(s),int(Calibration::ready(s)));
        }
        return out && in.eof() && !in.gcount() ? 0 : 2;
    }
    if (argc != 7) return 2;
    std::ifstream in(argv[1], std::ios::binary | std::ios::ate);
    assert(in && in.tellg() > 0);
    Samples x(size_t(in.tellg()) / sizeof(float));
    in.seekg(0);
    in.read((char *)x.data(), x.size()*sizeof(float));
    Engine engine(48000, 1, 123);
    assert(engine.valid());
    float *mono[]{x.data()};
    auto start = std::chrono::steady_clock::now();
    engine.process(mono, uint32_t(x.size()), {std::stof(argv[3]), 6, std::atoi(argv[4]) != 0, std::atoi(argv[5]) != 0, Mode(std::atoi(argv[6]))});
    double sec = std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count();
    std::printf("mono %.3fs / %.3fs\n",sec,x.size()/48000.);
    std::ofstream out(argv[2], std::ios::binary);
    out.write((char *)x.data(), x.size()*sizeof(float));
    return out ? 0 : 1;
}
