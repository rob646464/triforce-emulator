// run <fds> <frames> [--press f:hex]... [--shot f:file]... [--sav out] ; logs BIOS errors + writes
#include "../../src/fast/nes.h"
#include "../../src/fast/input.h"
#include "../../src/fast/fds.h"
#include "../../src/fast/cpu2a03.h"
#include "../../src/common/palette.h"
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <cstdlib>
int main(int ac,char**av){ std::string err,sav; std::map<int,int> pr,sd; std::map<int,std::string> sh; int frames=atoi(av[2]); bool v=false;
 for(int i=3;i<ac;i++){ if(!strcmp(av[i],"--press")){int f,b;sscanf(av[++i],"%d:%x",&f,&b);pr[f]=b;pr.emplace(f+5,0);} else if(!strcmp(av[i],"--shot")){std::string s=av[++i];int f=atoi(s.c_str());sh[f]=s.substr(s.find(':')+1);} else if(!strcmp(av[i],"--sav"))sav=av[++i]; else if(!strcmp(av[i],"-v"))v=true; else if(!strcmp(av[i],"--side")){int a,b;sscanf(av[++i],"%d:%d",&a,&b);sd[a]=b;} }
 common::Cart c; if(!c.load(av[1],&err)){puts(err.c_str());return 1;} fast::Nes n; std::ifstream bf("build/ui/bios/disksys.rom",std::ios::binary); std::vector<uint8_t> bios((std::istreambuf_iterator<char>(bf)),{}); n.setFdsBios(bios); if(!n.loadCart(c,&err)){puts(err.c_str());return 1;}
 auto p=std::make_unique<fast::StandardPad>(); auto*pad=p.get(); n.setInput(0,std::move(p)); n.setConsole(fast::Nes::Console::Famicom); auto*f=dynamic_cast<fast::FdsMapper*>(n.mapper()); f->autoInsert=true;
 int fr=0; uint8_t ctl=0; n.onCpuCycle=[&](const common::CpuCycleTrace&t){ if(!t.read&&t.addr==0x4025){ if(v&&((t.data^ctl)&0x57))printf("f%d 4025=%02X pos %d side %d\n",fr,t.data,f->headPosition(),f->currentSide()); ctl=t.data; }
  if(t.read&&t.addr==0xE782) printf("f%d BIOS ERROR exit, X=%02X A=%02X pos %d side %d ret %02X%02X\n",fr,n.cpu().x(),n.cpu().a(),f->headPosition(),f->currentSide(),n.ram()[6],n.ram()[5]);
  static int W=0; if(fr<0&&f->headPosition()>=58518&&f->headPosition()<58526&&W<60&&((t.addr>=0x4020&&t.addr<0x4034)||(t.read&&(t.addr==0xE1CE||t.addr==0xE1C7||t.addr==0xE1D9||t.addr==0xE6C0||t.addr==0xE7A3)))){W++;printf("   c%llu %c %04X %02X pos %d\n",(unsigned long long)n.cpuCycles(),t.read?82:87,t.addr,t.data,f->headPosition());} if(t.read&&t.addr==0xE239)printf("f%d WriteFile\n",fr); if(t.read&&t.addr==0xE290)printf("f%d  verify\n",fr); if(t.read&&t.addr==0xE492)printf("f%d  E492 set/skip\n",fr); };
 n.powerOn(); for(;fr<frames;fr++){ if(pr.count(fr))pad->setButtons(uint8_t(pr[fr])); if(sd.count(fr))f->switchSide(sd[fr]); n.runFrame(); if(sh.count(fr))common::writePpm(sh[fr],n.frame()); }
 if(getenv("RAW")){std::ofstream(getenv("RAW"),std::ios::binary).write((char*)f->rawSide(1).data(),f->rawSide(1).size());} printf("dirty %d\n",f->dirty()); if(!sav.empty()){auto d=f->exportImage(); std::ofstream(sav,std::ios::binary).write((char*)d.data(),d.size());} }
