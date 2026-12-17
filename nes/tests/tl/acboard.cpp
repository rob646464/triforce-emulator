// One AccuracyCoin test on the full transistor board, booted directly.
// acboard "<menu name>" [maxFrames] [align] ; P5=1 dumps $500-$5FF
#include "../../src/tlnes/board.h"
#include <cstdio>
#include <cstring>
#include <cstdlib>
int main(int ac,char**av){
  common::Cart cart; std::string err; if(!cart.load("roms/AccuracyCoin.nes",&err)){puts(err.c_str());return 1;}
  auto&p=cart.prg; std::string nm=av[1]; int at=-1; for(size_t i=0;i+40<p.size();i++) if(!memcmp(&p[i],nm.data(),nm.size())&&p[i+nm.size()]==0xFF){at=int(i+nm.size())+1;break;}
  if(at<0){puts("no test");return 1;}
  uint8_t lo=p[at+2],hi=p[at+3]; int R=(p[0x7FFC]|p[0x7FFD]<<8)-0x8000;
  std::vector<uint8_t> s={0x78,0xD8,0xA2,0xFF,0x9A,0xA9,0x40,0x8D,0x17,0x40,0x2C,0x02,0x20,0x2C,0x02,0x20,0x10,0xFB,0x2C,0x02,0x20,0x10,0xFB,0xA9,0x40,0x8D,0,7,0x8D,0,6,0xA9,0,0x8D,0x00,0x20,0x8D,0x01,0x20,0xA9,1,0x85,0x12,0x85,0x10,0x85,0x11,0xA9,0,0xAA,0xA8,0x20,lo,hi,0x8D,0xFF,0x03,0x4C,0,0};
  int self=R+0x8000+int(s.size())-3; s[s.size()-2]=self&255; s[s.size()-1]=self>>8;
  for(size_t i=0;i<s.size();i++)p[R+i]=s[i];
  tl::Board b; if(!b.init("data",&err)){puts(err.c_str());return 1;} b.insert(&cart); b.powerOn(ac>3?atoi(av[3]):0);
  bool done=false; uint8_t res=0; b.onCpuCycle=[&](const common::CpuCycleTrace&t){ if(!t.read&&t.addr==0x03FF){done=true;res=t.data;} };
  uint64_t maxf=ac>2?atoi(av[2]):60; while(!done&&b.frames()<maxf) b.masterHalfStep();
  if(done)printf("RESULT %s: %02X %s (err %d) after %llu cycles\n",av[1],res,(res&3)==1?"PASS":"FAIL",res>>2,(unsigned long long)b.cpuCycles()); else printf("timeout %s ErrorCode=%02X\n",av[1],b.ram()[0x10]);
  printf("fixes load %llu abort %llu bus %llu pcma %llu irq %llu\n",(unsigned long long)b.dmcLoadFixes,(unsigned long long)b.dmcAbortFixes,(unsigned long long)b.dmcBusFixes,(unsigned long long)b.pcmAddrFixes,(unsigned long long)b.frameIrqFixes);
  if(getenv("P5"))for(int i=0;i<256;i++)printf("%02X%c",b.ram()[0x500+i],i%16==15?10:32);
}
