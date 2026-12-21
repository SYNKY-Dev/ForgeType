// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <windows.h>
#include <initguid.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#include <ksmedia.h>
#include <wrl/client.h>
#include <algorithm>
#include <string>
#include <cwctype>
namespace audio_io {
using Microsoft::WRL::ComPtr;
enum State { Off, Connecting, Running, NoCable, BadSource, Lost, FormatError, WrongDefault, Changed };
inline void check(HRESULT hr, State problem=Lost) { if (FAILED(hr)) throw problem; }
inline std::wstring friendly(IMMDevice *d) {
    ComPtr<IPropertyStore> store;
    check(d->OpenPropertyStore(STGM_READ,&store));
    PROPVARIANT text{};
    check(store->GetValue(PKEY_Device_FriendlyName,&text));
    std::wstring name = text.vt==VT_LPWSTR ? text.pwszVal : L"";
    PropVariantClear(&text);
    std::transform(name.begin(),name.end(),name.begin(),[](wchar_t c){return wchar_t(towlower(c));});
    return name;
}
inline std::wstring identifier(IMMDevice *d) {
    LPWSTR p = nullptr;
    check(d->GetId(&p));
    std::wstring id(p);
    CoTaskMemFree(p);
    return id;
}
inline ComPtr<IMMDevice> endpoint(IMMDeviceEnumerator *devices, EDataFlow direction, ERole role) {
    ComPtr<IMMDevice> d;
    check(devices->GetDefaultAudioEndpoint(direction,role,&d),BadSource);
    return d;
}
struct Stream {
    ComPtr<IAudioClient> client;
    unsigned hz=0, channels=0, capacity=0;
    void open(IMMDevice *d, bool mic, REFERENCE_TIME duration=800000) {
        check(d->Activate(__uuidof(IAudioClient),CLSCTX_ALL,nullptr,(void**)client.GetAddressOf()));
        WAVEFORMATEX *f = nullptr;
        check(client->GetMixFormat(&f));
        hz=f->nSamplesPerSec;
        channels=f->nChannels;
        const bool fp=f->wFormatTag==WAVE_FORMAT_IEEE_FLOAT ||
            (f->wFormatTag==WAVE_FORMAT_EXTENSIBLE && f->cbSize>=22 &&
             reinterpret_cast<WAVEFORMATEXTENSIBLE*>(f)->SubFormat==KSDATAFORMAT_SUBTYPE_IEEE_FLOAT);
        HRESULT hr=E_INVALIDARG;
        if (fp && f->wBitsPerSample==32 && f->nBlockAlign==4*channels &&
            channels>=1 && channels<=(mic?2u:8u) && (hz==44100 || hz==48000))
            hr=client->Initialize(AUDCLNT_SHAREMODE_SHARED,0,duration,0,f,nullptr);
        CoTaskMemFree(f);
        check(hr,FormatError);
        check(client->GetBufferSize(&capacity));
    }
    ~Stream(){ if(client) { client->Stop(); client->Reset(); } }
};
} // namespace audio_io
