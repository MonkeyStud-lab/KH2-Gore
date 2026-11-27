#pragma once
#include <cstddef>
#include <cstdint>
namespace kh2gore {
namespace game { constexpr unsigned kListHead=0x2a171c8,kOpenMenu=0x7435d0,kNow=0x717008; }
std::uintptr_t ExeBase();
int EnvInt(const char*,int);
void Log(const char*,...);
bool Readable(std::uintptr_t,std::size_t);
bool ReadBytes(std::uintptr_t,void*,std::size_t);
template<class T> bool ReadAny(std::uintptr_t at,T* result) {return ReadBytes(at,result,sizeof(T));}
std::uintptr_t DecodeHandle(std::uint32_t);
bool HookFunction(unsigned,const unsigned char*,std::size_t,void*,void**,const char*);
struct DeathPose {unsigned mask{};float points[8][3][3]{};};
bool InitEffects();
void GoreFrame();
void GoreReset();
void GoreImpact(const float*,unsigned,bool,std::uint16_t);
bool CorpseSupported(const char*);
void CaptureDeathPose(const char*,std::uintptr_t,DeathPose&);
void GoreDeath(const char*,const float*,float,float,const float*,unsigned,std::uint16_t,const DeathPose&);
}
