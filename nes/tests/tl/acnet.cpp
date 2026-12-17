// Run one AccuracyCoin test on the bare 2A03 netlist with a tiny PPU stand-in.
// acnet "<menu name>" [maxCycles] [--trace from to node..]
#include "../net2a03.h"
#include <cstring>
#include <cstdlib>
#include <memory>
#ifndef GUARD
#define GUARD(n)
#endif
static Net2A03 n;
static uint8_t vram[0x4000], oam[256], oamA=0, io=0, rbuf=0; static uint16_t v=0,t=0; static bool w=false, vbl=false; static int inc=1;
int main(int ac,char**av){
  if(!n.init())return 1;
  FILE*f=fopen("roms/AccuracyCoin.nes","rb"); static uint8_t rom[40976]; fread(rom,1,sizeof rom,f); fclose(f);
  memcpy(n.mem+0x8000,rom+16,32768);
  std::string nm=av[1]; int at=-1; for(int i=16;i<16+32768-40;i++) if(!memcmp(rom+i,nm.data(),nm.size())&&rom[i+nm.size()]==0xFF){at=i+int(nm.size())+1;break;}
  if(at<0){puts("no test");return 1;}
  uint16_t res=rom[at]|rom[at+1]<<8, ent=rom[at+2]|rom[at+3]<<8;
  uint64_t maxc=ac>2?strtoull(av[2],0,0):3000000;
  printf("result %04X entry %04X\n",res,ent);
  for(int i=0x4020;i<0x8000;i++)n.undriven[i]=true;
  std::vector<uint8_t> s={0x78,0xD8,0xA2,0xFF,0x9A,0xA9,0x40,0x8D,0x17,0x40,0xA9,0x40,0x8D,0x00,0x07,0x8D,0x00,0x06,0xA9,0x01,0x85,0x12,0x85,0x10,0x85,0x11,0xA9,0,0xAA,0xA8,0x20,uint8_t(ent),uint8_t(ent>>8),0x8D,0xFF,0x7E,0x4C,0x24,0x7F};
  extern int errAddr; 
  for(size_t i=0;i<s.size();i++){n.mem[0x7F00+i]=s[i];n.undriven[0x7F00+i]=false;}
  n.mem[0xFFFC]=0;n.mem[0xFFFD]=0x7F;
  n.readHook=[&](uint16_t a,uint8_t&x,bool&d){ if(a>=0x2000&&a<0x4000){d=true; switch(a&7){case 2:x=(io&0x1F)|(vbl?0x80:0);break;case 4:x=oam[oamA];break;case 7:x=(v&0x3FFF)>=0x3F00?(vram[v&0x3F1F]&0x3F)|(io&0xC0):rbuf;break;default:x=io;}}};
  long from=-1,to=-1; std::vector<std::pair<std::string,int>> ws; 
  for(int i=3;i<ac;i++){ if(!strcmp(av[i],"--trace")){from=atol(av[i+1]);to=atol(av[i+2]);i+=2;continue;} std::string a=av[i];size_t c=a.find(':'); ws.push_back({a.substr(0,c),c==a.npos?0:atoi(a.c_str()+c+1)});}
  std::vector<long> last(ws.size(),-1); uint64_t cyc=0;
  n.powerOn(); n.setReset(false);
  n.onHalf=[&]{ GUARD(n); if((long)cyc<from||(long)cyc>to)return; std::string o; for(size_t i=0;i<ws.size();i++){long x=ws[i].second?(long)n.bits(ws[i].first.c_str(),ws[i].second):(ws[i].first[0]==64?(long)n.c.isHigh(atoi(ws[i].first.c_str()+1)):(long)n.node(ws[i].first.c_str())); if(x!=last[i]){char b[64];snprintf(b,64," %s=%lX",ws[i].first.c_str(),x);o+=b;last[i]=x;}} if(!o.empty())printf("    [%llu m2=%d]%s\n",(unsigned long long)cyc,n.m2High(),o.c_str()); };
  for(;cyc<maxc;cyc++){
    NetCycle c=n.step(); uint16_t a=c.addr;
    if((long)cyc>=from&&(long)cyc<=to) printf("%llu %c %04X %02X\n",(unsigned long long)cyc,c.read?'R':'W',a,c.data);
    if(a>=0x8000&&!c.read) n.mem[a]=rom[16+a-0x8000];
    if(cyc%29780==0)vbl=true; if(cyc%29780==2273)vbl=false;
    if(a>=0x2000&&a<0x4000){ int r=a&7; if(c.read){ io=c.data; if(r==2){vbl=false;w=false;} if(r==7){rbuf=vram[v&0x2FFF];v+=inc;} }
      else { io=c.data; switch(r){case 0:inc=(io&4)?32:1;break;case 3:oamA=io;break;case 4:oam[oamA]=(oamA&3)==2?io&0xE3:io;oamA++;break;case 5:w=!w;break;case 6:if(!w)t=(t&0xFF)|(io&0x3F)<<8;else{t=(t&0xFF00)|io;v=t;}w=!w;break;case 7:vram[v&0x3FFF]=io;v+=inc;break;} } }
    if(a==0x7EFF&&!c.read){ printf("RESULT %s: %02X %s (err %d) after %llu cycles\n",nm.c_str(),c.data,(c.data&3)==1?"PASS":"FAIL",c.data>>2,(unsigned long long)cyc); break; }
  }
  if(cyc>=maxc)printf("timeout, ErrorCode=%02X\n",n.mem[0x10]);
  printf("$50:");for(int i=0;i<32;i++)printf(" %02X",n.mem[0x50+i]); puts("");
  if(getenv("P5"))for(int i=0;i<256;i++)printf("%02X%c",n.mem[0x500+i],i%16==15?10:32);
}
