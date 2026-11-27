#include "runtime.hpp"
#include "tracker.hpp"
#include "corpse_physics.hpp"
#include <windows.h>
#include <MinHook.h>
#include <array>
#include <cstdarg>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

namespace kh2gore {
namespace {
std::uintptr_t base{};
std::filesystem::path configPath;
HealthTracker tracker;
unsigned frame{};
unsigned room=~0u;
bool enabled{};
using Update=void(*)(void*);
Update original{};
}
std::uintptr_t ExeBase() {return base;}
void Log(const char* format,...) {
    char buf[512];va_list args;va_start(args,format);
    vsnprintf(buf,sizeof(buf),format,args);va_end(args);
    OutputDebugStringA(buf); OutputDebugStringA("\n");
}
int EnvInt(const char* key,int fallback) {
    std::wstring name(key,key+std::strlen(key));
    return GetPrivateProfileIntW(L"gore",name.c_str(),fallback,configPath.c_str());
}
bool Readable(std::uintptr_t at,std::size_t bytes) {
    MEMORY_BASIC_INFORMATION info{};
    return at && bytes && VirtualQuery(reinterpret_cast<void*>(at),&info,sizeof(info)) &&
        info.State==MEM_COMMIT && !(info.Protect&(PAGE_GUARD|PAGE_NOACCESS)) &&
        at-std::uintptr_t(info.BaseAddress)<=info.RegionSize &&
        bytes<=info.RegionSize-(at-std::uintptr_t(info.BaseAddress));
}
bool ReadBytes(std::uintptr_t at,void* dest,std::size_t bytes) {
    if(!at) return false;
    __try {std::memcpy(dest,reinterpret_cast<void*>(at),bytes);return true;}
    __except(EXCEPTION_EXECUTE_HANDLER) {return false;}
}
std::uintptr_t DecodeHandle(std::uint32_t h) {
    std::uintptr_t slot=0;
    if(!(h&0x80000000u) || !ReadAny(base+0x2b0d720+8*((h>>25)&63),&slot) || !slot || slot==UINTPTR_MAX) return 0;
    return slot|(h&0x1ffffff);
}
bool HookFunction(unsigned rva,const unsigned char* sig,std::size_t size,void* hook,void** trampoline,const char* label) {
    void* target=reinterpret_cast<void*>(base+rva);
    if(!Readable(base+rva,size) || memcmp(target,sig,size) || MH_CreateHook(target,hook,trampoline)!=MH_OK) {
        Log("KH2 Gore: incompatible %s",label);return false;
    }
    return true;
}
namespace {
bool loadRigs(const std::filesystem::path& file) {
    using namespace corpse;
    std::ifstream in(file,std::ios::binary);
    unsigned hdr[4]{};
    static_assert(sizeof(Piece)==100 && sizeof(Rig)==72);
    if(!in.read(reinterpret_cast<char*>(hdr),sizeof(hdr)) || memcmp(hdr,"K2RG",4) ||
       hdr[1]!=1 || hdr[2]!=std::size(pieces) || hdr[3]!=std::size(rigs) ||
       !in.read(reinterpret_cast<char*>(pieces),sizeof(pieces)) ||
       !in.read(reinterpret_cast<char*>(rigs),sizeof(rigs)) || in.peek()!=EOF) return false;
    unsigned next=0;
    for(unsigned i=0;i<std::size(rigs);++i) {
        auto& r=rigs[i];
        if(!r.name[0] || !std::memchr(r.name,0,sizeof(r.name)) || (i && strcmp(rigs[i-1].name,r.name)>=0) ||
           r.begin!=next || r.count<2 || r.count>MaxParts || next+r.count>std::size(pieces)) return false;
        for(unsigned j=0;j<r.count;++j) {
            const auto& p=pieces[next+j];
            if(p.effect!=0x7000+next+j || (j==0 ? p.parent!=-1 : p.parent<0 || p.parent>=int(r.count)) ||
               !(p.radius>0 && p.radius<=24) || p.bytes>32*1024*1024) return false;
            int ancestor=int(j);
            for(unsigned depth=0;ancestor>=0;++depth) {
                if(depth>=r.count || ancestor>=int(r.count)) return false;
                ancestor=pieces[next+ancestor].parent;
            }
        }
        next+=r.count;
    }
    if(next!=std::size(pieces)) return false;
    rigCount=std::size(rigs);return true;
}
bool inRoom() {
    unsigned char field=0;unsigned state=0,transition=0;std::uintptr_t scene=0;
    return ReadAny(base+0x9ba8d0,&field) && field && ReadAny(base+0xb63628,&state) && state==1 &&
        ReadAny(base+0xb65210,&transition) && !transition && ReadAny(base+0x9ba928,&scene) && !scene;
}
void syncRoom() {
    unsigned short key=0;
    const unsigned current=inRoom() && ReadAny(base+game::kNow,&key) ? key : ~0u;
    if(room!=current) {tracker={};GoreReset();room=current;}
}
void observe(std::uintptr_t actor) {
    unsigned team=0;
    Identity key{actor,0,0,0};int hp=-1;char name[48]{};
    if(!ReadAny(actor+0x4dc,&team) || team!=2 || !ReadAny(actor+0x5c0,&key.stats) ||
       !ReadAny(key.stats,&hp) || hp<0 || !ReadAny(actor+0x918,&key.row) || !key.row ||
       !ReadBytes(key.row+8,name,sizeof(name)-1) || (name[0]!='M' && name[0]!='B') || name[1]!='_') return;
    std::uintptr_t record=0;unsigned short serial=0;
    if(ReadAny(actor+0x9f0,&record) && record && ReadAny(record+0x1e,&serial)) key.serial=serial;
    auto change=tracker.observe(key,hp,frame);
    if(!change.hit) return;
    float pos[3]{},yaw=0,scale=1;
    if(!ReadBytes(actor+0x670,pos,sizeof(pos))) return;
    for(float x:pos) if(!std::isfinite(x) || std::fabs(x)>1e6f) return;
    unsigned seed=frame*16777619u ^ change.id;
    GoreImpact(pos,seed,change.death,change.id);
    if(!change.death || !CorpseSupported(name) || !ReadAny(actor+0x68c,&yaw) || !ReadAny(actor+0x34,&scale)) return;
    DeathPose pose{};CaptureDeathPose(name,actor,pose);
    float kick[]{135.f*std::sin(yaw),-145.f,135.f*std::cos(yaw)};
    GoreDeath(name,pos,yaw,scale,kick,seed,change.id,pose);
}
void update(void* actor) {
    syncRoom();
    if(actor && room!=~0u) observe(reinterpret_cast<std::uintptr_t>(actor));
    original(actor);
    if(actor && room!=~0u && inRoom()) observe(reinterpret_cast<std::uintptr_t>(actor));
}
}
extern "C" __declspec(dllexport) void OnInit(const wchar_t*) {
    if(enabled || !(base=reinterpret_cast<std::uintptr_t>(GetModuleHandleW(L"KINGDOM HEARTS II FINAL MIX.exe")))) return;
    HMODULE dll{};wchar_t path[32768];
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(&OnInit),&dll) || !GetModuleFileNameW(dll,path,32768)) return;
    auto folder=std::filesystem::path(path).parent_path();
    configPath=folder/L"kh2gore.ini";
    if(!EnvInt("GORE",1) || !loadRigs(folder/L"kh2gore.rigs") || MH_Initialize()!=MH_OK) return;
    constexpr unsigned char sig[]{0x40,0x53,0x48,0x83,0xec,0x30,0x48,0x8b,0xd9};
    if(!InitEffects() || !HookFunction(0x3bfd30,sig,sizeof(sig),reinterpret_cast<void*>(&update),
        reinterpret_cast<void**>(&original),"enemy update") || MH_EnableHook(MH_ALL_HOOKS)!=MH_OK) {
        MH_Uninitialize();return;
    }
    enabled=true;
}
extern "C" __declspec(dllexport) void OnFrame() {
    if(!enabled) return;
    ++frame;syncRoom();
    if(room!=~0u) GoreFrame();
}
}
