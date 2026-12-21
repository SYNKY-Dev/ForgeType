// SPDX-License-Identifier: GPL-2.0-or-later
#include "engine.hpp"
#include "profile_store.hpp"
#include <cstdio>
#include <io.h>
#include <fcntl.h>
#include <vector>
int main(int argc, char **argv) {
    const bool profile=argc==4 && std::strcmp(argv[3],"--profile-e")==0;
    const bool personal=profile || (argc==4 && std::strcmp(argv[3],"--overlay-e")==0);
    const bool soft=argc==4 && std::strcmp(argv[3],"--overlay-c")==0;
    const bool balanced=argc==4 && std::strcmp(argv[3],"--overlay-d")==0;
    const bool extra=personal || soft || balanced || (argc==4 && std::strcmp(argv[3],"--extra")==0);
    const bool direct=extra || (argc==4 && std::strcmp(argv[3],"--direct")==0);
    if ((!direct && argc!=3) || _setmode(_fileno(stdin),_O_BINARY)==-1 || _setmode(_fileno(stdout),_O_BINARY)==-1) return 1;
    typing::Engine engine(48000,1,static_cast<uint32_t>(std::strtoul(argv[1],nullptr,10)));
    if (!engine.valid()) return 2;
    if(profile) {
        typing::profiles::Profile p;
        if(typing::profiles::Store().load(p)!=typing::profiles::State::Valid ||
           p.tones!=12 || p.model.rate!=48000 || !p.model.valid())return 10;
        engine.setKeyboard(&p.keyboard,&p.model);
    }
    typing::Settings settings{};
    settings.extraTaps=extra;
    if (personal) settings.output=typing::MixMode::Personal;
    if (soft) settings.output=typing::MixMode::Soft;
    if (balanced) settings.output=typing::MixMode::Balanced;
    settings.sensitivity = std::atoi(argv[2]);
    if (settings.sensitivity < 1 || settings.sensitivity > 5) return 6;
    std::vector<uint32_t> stamps;
    typing::PressBlock presses;
    size_t used=0;
    if (direct) {
        uint32_t count=0;
        if (std::fread(&count,4,1,stdin)!=1 || !count || count>100000) return 7;
        stamps.resize(count);
        if (std::fread(stamps.data(),4,count,stdin)!=count ||
            !std::is_sorted(stamps.begin(),stamps.end())) return 7;
        settings.presses=&presses;
    }
    int frames=0;
    float block[480], *p[]={block};
    for (;;) {
        size_t n = std::fread(block,sizeof(float),480,stdin);
        if (n==0 && std::feof(stdin) && !std::ferror(stdin))break;
        if (n!=480)return 3;
        presses.size=0;
        const int64_t start=int64_t(frames)*480-1440;
        while (used<stamps.size() && stamps[used]<start+480) {
            if (presses.size==presses.capacity) return 8;
            presses.offset[presses.size++]=unsigned(stamps[used++]-start);
        }
        if (engine.process(p,480,settings)!=presses.size) return 8;
        if (profile && (!engine.restoredAI() || !engine.registered() || engine.aiFrames()!=4096))return 11;
        if (std::fwrite(block,sizeof(float),480,stdout)!=480) return 4;
        if (++frames%100==0) {
            unsigned s=engine.status();
            if(personal)
                std::fprintf(stderr,"%d %u %u %u\n",frames/100,typing::Calibration::size(s),typing::Calibration::percent(s),engine.aiFrames());
            else std::fprintf(stderr,"%d %u %u\n",frames/100,typing::Calibration::size(s),typing::Calibration::percent(s));
        }
    }
    if (used!=stamps.size()) return 8;
    return std::fflush(stdout) ? 5 : 0;
}
