// Exercise the standalone adapter using a synthetic KH2 field. Optional argument
// loads rig data from a locally prepared OpenKH package through the production reader.
#include "../src/runtime.cpp"
#include <cstdlib>
namespace kh2gore {
int hits=0,deaths=0,resets=0;
bool InitEffects(){return true;}
void GoreFrame(){}
void GoreReset(){++resets;}
void GoreImpact(const float* p,unsigned,bool,unsigned short){if(p[0]!=13) std::abort();++hits;}
bool CorpseSupported(const char* name){return !std::strcmp(name,"M_EX010");}
void CaptureDeathPose(const char*,std::uintptr_t,DeathPose& p){p.mask=1;}
void GoreDeath(const char*,const float*,float,float,const float*,unsigned,unsigned short,const DeathPose& p){
    if(!p.mask) std::abort();++deaths;
}
void test() {
    static unsigned char image[0xb70000]{}, actor[0xb00]{}, row[96]{};
    int hp=100;
    auto put=[](unsigned char* ptr,auto v){std::memcpy(ptr,&v,sizeof(v));};
    base=std::uintptr_t(image);image[0x9ba8d0]=1;put(image+0xb63628,1u);syncRoom();
    put(actor+0x4dc,2u);put(actor+0x5c0,std::uintptr_t(&hp));put(actor+0x918,std::uintptr_t(row));
    std::memcpy(row+8,"M_EX010",8);put(actor+0x34,1.f);put(actor+0x670,13.f);
    auto ptr=std::uintptr_t(actor);
    observe(ptr);hp=75;observe(ptr);observe(ptr);hp=0;observe(ptr);observe(ptr);
    if(hits!=2 || deaths!=1) std::abort();
    hp=100;observe(ptr);image[game::kNow]=7;syncRoom();hp=0;observe(ptr);
    if(hits!=2 || deaths!=1 || resets!=2) std::abort();
    put(actor+0x4dc,1u);hp=10;observe(ptr);hp=0;observe(ptr);
    if(hits!=2) std::abort();
}
}
int main(int argc,char** argv) {
    kh2gore::test();
    if(argc>1 && (!kh2gore::loadRigs(argv[1]) || !kh2gore::corpse::Find("M_EX010"))) return 1;
}
