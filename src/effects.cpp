#include "runtime.hpp"
#include "ground_blood.hpp"
#include "wall_blood.hpp"
#include "corpse_physics.hpp"
#include <cmath>
#include <cstddef>
#include <cstring>
#include <windows.h>

namespace kh2gore
{
namespace
{
using Ptr = std::uintptr_t;
using Release = void (*)(Ptr);
using MakeParticle = Ptr (*)(Ptr, int, unsigned, unsigned, unsigned, float);

Release destroyOriginal, unloadOriginal;
Release killParticle;
MakeParticle makeParticle;
bool ready;
template <class T> T Read(Ptr p)
{
    return *reinterpret_cast<const T *>(p);
}
template <class T> T Fn(unsigned rva)
{
    return reinterpret_cast<T>(ExeBase() + rva);
}
bool Field()
{
    return Read<unsigned char>(ExeBase() + 0x9ba8d0) && Read<unsigned>(ExeBase() + 0xb63628) == 1 &&
           !Read<int>(ExeBase() + 0xb65210) && !Read<Ptr>(ExeBase() + 0x9ba928);
}
// The game registers every live PAX holder at 2C6320. Fingerprint its authored
// recipes. The low-level directory contains relocated handles, which stay local.
struct Pack
{
    Ptr holder, pax, directory;
    unsigned hash, particles;
};
Pack cache[64]{};
unsigned cacheNext;
Pack Describe(Ptr h)
{
    if (!h)
        return {};
    const Ptr pax = Read<Ptr>(h), dir = Read<Ptr>(h + 0x10);
    if (!pax || !dir || Read<unsigned>(pax) != 0x5f584150 || Read<Ptr>(h + 8) != pax + 16)
        return {};
    for (const auto &p : cache)
        if (p.holder == h && p.pax == pax && p.directory == dir)
            return p;
    const unsigned recipes = Read<unsigned>(pax + 8), particles = Read<unsigned>(dir + 12);
    if (!recipes || recipes > 2048 || !particles || particles > 4096 || !Readable(pax + 16, recipes * 80) ||
        !Readable(dir + 16, particles * 32))
        return {};
    unsigned hash = 2166136261u;
    auto mix = [&](unsigned x) { hash = (hash ^ x) * 16777619u; };
    mix(recipes);
    mix(particles);
    for (unsigned i = 0; i < recipes * 80; ++i)
        mix(Read<unsigned char>(pax + 16 + i));
    for (unsigned i = 0; i < particles; ++i)
    {
        const Ptr entry = dir + 16 + i * 32;
        mix(Read<unsigned>(entry + 4));
        mix(Read<unsigned>(entry + 8));
    }
    Pack p{h, pax, dir, hash ? hash : 1, particles};
    cache[cacheNext++ % 64] = p;
    return p;
}
bool ContainsParticle(const Pack &pack, unsigned id)
{
    for (unsigned i = 0; i < pack.particles; ++i)
    {
        const Ptr e = pack.directory + 16 + i * 32;
        if (Read<unsigned>(e + 8) == id)
            return DecodeHandle(Read<unsigned>(e)) != 0;
    }
    return false;
}
struct Impact {
    float pos[3];
    unsigned seed;
    bool lethal;
    std::uint16_t target;
};
struct Drop {
    Ptr fx, part, holder;
    ULONGLONG born;
    float origin[3], velocity[3], size;
};
constexpr unsigned kDropLifeMs = 260;
Impact impacts[4]{};
unsigned impactCount;
Drop drops[20]{};
bool goreEnabled;

struct BloodMark {
    ground_blood::Surface surface;
    float radius;
    ULONGLONG born, nextCheck;
    Ptr fx, part, holder;
    bool active;
    unsigned effect;
    wall_blood::Point wallNormal{};
    bool onWall{};
};
constexpr unsigned kMaxMarks = 36;
BloodMark marks[kMaxMarks]{};
unsigned nextMark, renderCursor;
ground_blood::Trace traceFloor;
wall_blood::Trace traceWall;
struct CorpseFx {
    corpse::Body body;
    struct Visual { Ptr fx, part; } visuals[corpse::MaxParts];
    ULONGLONG born, tick;
    double remaining;
};
constexpr unsigned MaxCorpses=4;
CorpseFx bodies[MaxCorpses]{};
bool ragdolls, severLimbs, decalsEnabled;
unsigned nextBody;
std::uint16_t corpseHistory[128]{};
unsigned historyCursor;
void ClearBody(CorpseFx& c) {
    for(auto& v:c.visuals) {
        const Ptr fx=v.fx;
        v={};
        if(fx) killParticle(fx);
    }
    c={};
}
struct RecentHit { std::uint16_t target; ULONGLONG at; };
RecentHit recent[6]{};
unsigned recentCursor;

void ReleaseMark(BloodMark& mark) {
    const Ptr fx = mark.fx;
    mark.fx = mark.part = mark.holder = 0;
    if (fx) killParticle(fx);
}

void StopDrop(Drop& drop) {
    auto fx = drop.fx;
    drop = {};
    if (fx) killParticle(fx);
}
void HookDestroy(Ptr fx)
{
    for (auto& drop : drops)
        if (drop.fx == fx) drop = {};
    for (auto& m : marks)
        if (m.fx == fx) m.fx = m.part = m.holder = 0;
    for(auto& c:bodies) for(auto& v:c.visuals) if(v.fx==fx) v={};
    destroyOriginal(fx);
}
void HookUnload(Ptr h)
{
    for (auto &p : cache)
        if (p.holder == h)
            p = {};
    for (auto& drop : drops)
        if (drop.holder == h) StopDrop(drop);
    for (auto& m : marks)
        if (m.holder == h) ReleaseMark(m);
    if(h==ExeBase()+0x2ae7508) for(auto& c:bodies) ClearBody(c);
    unloadOriginal(h);
}
bool RoomInPool(unsigned required=0)
{
    const Ptr pool = ExeBase() + 0xb60808, start = Read<Ptr>(pool + 8), end = Read<Ptr>(pool + 16);
    const unsigned used = Read<unsigned>(pool + 24);
    return start && end > start && end - start > used + static_cast<Ptr>(256 * 1024) + required;
}
// Only the particle constructor runs on the receiver. Its global effect-list
// registration and destructor are native; it has no attack, script or bound actor.
Ptr Make(const Pack &pack, unsigned particle)
{
    const Ptr fx = makeParticle(pack.holder + 0x10, static_cast<int>(particle), 0, 1, 0, 0.0f);
    if (fx)
        *reinterpret_cast<Ptr *>(fx + 0x10) = pack.holder;
    return fx;
}
// Use the equipped weapon's native landed-hit particle, identified by its
// authored mask. Generic holders (spells, summons and unarmed forms) opt out.
Pack EquippedImpactPack(unsigned& particle) {
    Ptr actor = 0, weapon = 0;
    if (!ReadAny(ExeBase() + game::kListHead, &actor) || !actor ||
        !ReadAny(actor + 0xd60, &weapon) || !weapon || !Readable(weapon + 0x80, 32)) return {};
    Ptr pax = 0, directory = 0;
    if (!ReadAny(weapon + 0x80, &pax) || !pax || !Readable(pax, 16) ||
        !ReadAny(weapon + 0x90, &directory) || !directory || !Readable(directory, 16)) return {};
    const Pack pack = Describe(weapon + 0x80);
    if (!pack.hash) return {};
    for (unsigned i = 0; i < Read<unsigned>(pack.pax + 8); ++i) {
        const Ptr recipe = pack.pax + 16 + i * 80;
        if (Read<std::uint64_t>(recipe + 8) != 0x100000001ull) continue;
        particle = Read<std::uint16_t>(recipe);
        if (ContainsParticle(pack, particle)) return pack;
    }
    return {};
}

void DrawDrop(const Drop& d, float t) {
    float* position = reinterpret_cast<float*>(d.part);
    for (int i = 0; i < 3; ++i) position[i] = d.origin[i] + t * d.velocity[i];
    position[1] += 520.f * t * t; // KH2's vertical axis points down
    float* scale = position + 8;
    scale[0] = d.size;
    scale[1] = d.size * 1.9f;
    scale[2] = d.size;
    float* tint = position + 12;
    tint[0] = .88f;
    tint[1] = .018f;
    tint[2] = .035f;
    tint[3] = 1.f - t * (1000.f / kDropLifeMs);
}

constexpr unsigned kFirstDecal = 0x6b10;

void PlaceMarks(const Impact& hit, ULONGLONG now) {
    if ((!traceFloor || !decalsEnabled) && !traceWall) return;
    // Six admitted hits per rolling second; kills bypass the per-enemy cooldown.
    const auto& oldest = recent[recentCursor];
    if (oldest.target && now - oldest.at < 1000) return;
    for (const auto& last : recent)
        if (!hit.lethal && last.target == hit.target && now - last.at < 1000) return;
    recent[recentCursor] = {hit.target, now};
    recentCursor = (recentCursor + 1) % 6;
    unsigned rng = hit.seed;
    auto sample = [&]() {
        rng = rng * 1664525u + 1013904223u;
        return static_cast<float>(rng >> 8) / 16777216.f;
    };
    const float direction = sample() * 6.2831853f;
    auto addMark = [&](ground_blood::Surface surface,float radius) -> BloodMark& {
        auto& m = marks[nextMark];
        nextMark = (nextMark + 1) % kMaxMarks;
        ReleaseMark(m);
        m = {surface, radius, now, now + 1600 + nextMark * 19, 0, 0, 0, true,
             kFirstDecal + static_cast<unsigned>(sample() * 4.f)};
        return m;
    };
    const int floorCount = traceFloor && decalsEnabled ? (hit.lethal ? 3 : 2) : 0;
    for (int i = 0; i < floorCount; ++i) {
        const bool pool = i == 2;
        const float angle = direction + (sample() - .5f) * 1.6f;
        const float distance = pool ? 0.f : 16.f + sample() * 66.f;
        const float radius = pool ? 40.f : 9.f + sample() * 12.f;
        ground_blood::Surface surface;
        if (!ground_blood::FindSurface(traceFloor, hit.pos[0] + std::cos(angle) * distance,
                                      hit.pos[1], hit.pos[2] + std::sin(angle) * distance, radius, surface)) continue;
        addMark(surface,radius);
    }
    if (traceWall) {
        // Use a separate draw from the shared impact seed so wall placement
        // is independent of the local floor setting or a failed floor trace.
        rng=hit.seed^0xa4cea317u;
        float height=30.f+sample()*32.f;
        float radius=(hit.lethal ? 17.f : 10.f)+sample()*6.f;
        wall_blood::Surface wall;
        if(wall_blood::Find(traceWall,{hit.pos[0],hit.pos[1]-height,hit.pos[2]},direction,radius,wall)) {
            auto& m=addMark({wall.center.x,wall.center.y,wall.center.z,0,0},radius);
            m.wallNormal=wall.normal;
            m.onWall=true;
        }
    }
}

// 00effect.bar's syst holder, registered by the Steam game's 3F65A0 loader.
constexpr unsigned kSystemHolder = 0x2ae7508;
Pack GroundDecalPack() {
    const Ptr holder = ExeBase() + kSystemHolder;
    Ptr pax = 0, directory = 0;
    unsigned magic = 0, count = 0;
    if (!ReadAny(holder, &pax) || !pax || !ReadAny(pax, &magic) || magic != 0x5f584150 ||
        !ReadAny(holder + 16, &directory) || !directory || !ReadAny(directory + 12, &count) ||
        count < 4 || count > 4096 || !Readable(directory + 16, count * 32)) return {};
    const Pack pack{holder, pax, directory, 1, count};
    for (unsigned i = 0; i < 4; ++i)
        if (!ContainsParticle(pack, kFirstDecal + i)) return {};
    return pack;
}

void DrawMarks(ULONGLONG now) {
    unsigned made = 0;
    Pack pack{};
    bool lookedUp = false;
    for (unsigned i = 0; i < kMaxMarks; ++i) {
        auto& m = marks[(renderCursor + i) % kMaxMarks];
        if (!m.active) continue;
        const float alpha = ground_blood::Opacity(now - m.born);
        auto& f = m.surface;
        if (!alpha || now >= m.nextCheck) {
            float y;
            const bool supported = alpha && (m.onWall
                ? wall_blood::OnPlane(traceWall,{f.x,f.y,f.z},m.wallNormal)
                : ground_blood::Height(traceFloor,f.x,f.y-6.f,f.z,12.f,y) && std::fabs(y-f.y)<=2.f);
            if (!supported) {
                m.active = false;
                ReleaseMark(m);
                continue;
            }
            m.nextCheck = now + 1800;
        }
        if (m.fx) {
            Ptr part = 0;
            if (!ReadAny(m.fx + 0x30, &part) || m.part != part) {
                // The native renderer retired this one-shot. Recreate the
                // visual from the logical mark under the per-frame budget.
                m.fx = m.part = m.holder = 0;
            }
        }
        if (!m.fx) {
            if (made >= 2 || !RoomInPool()) continue;
            if (!lookedUp) { pack = GroundDecalPack(); lookedUp = true; }
            if (!pack.hash) continue;
            ++made;
            m.fx = Make(pack, m.effect);
            if (!m.fx) continue;
            m.holder = pack.holder;
            m.part = Read<Ptr>(m.fx + 0x30);
            if (!m.part || !Readable(m.part, 64)) { ReleaseMark(m); continue; }
        }
        float* v = reinterpret_cast<float*>(m.part);
        if (m.onWall) {
            const auto n=m.wallNormal;
            v[0]=f.x+.65f*n.x; v[1]=f.y+.65f*n.y; v[2]=f.z+.65f*n.z;
            v[4]=-std::asin(n.y); v[5]=std::atan2(n.x,n.z); v[6]=0.f;
        } else {
            v[0] = f.x; v[1] = f.y - .65f; v[2] = f.z;
            // Rotate the 64-unit XY decal onto the ground and follow the slope.
            v[4] = 1.57079633f - std::atan(f.dz); v[5] = 0.f;
            v[6] = std::atan2(f.dx, std::sqrt(1.f + f.dz * f.dz));
        }
        v[8] = v[9] = m.radius / 32.f; v[10] = 1.f;
        v[12] = .46f; v[13] = .008f; v[14] = .018f; v[15] = alpha;
    }
    renderCursor = (renderCursor + 2) % kMaxMarks;
}

void DrawBodies(ULONGLONG now) {
    Pack pack{};
    unsigned made=0;
    bool lookedUp=false;
    for(auto& c:bodies) {
        const auto* rig=c.body.rig;
        if(!rig) continue;
        const auto age=now-c.born;
        if(age>=10000) { ClearBody(c); continue; }
        c.remaining+=std::min<ULONGLONG>(now-c.tick,100)*.001;
        c.tick=now;
        while(c.remaining>=corpse::Dt) {
            corpse::Step(c.body,traceFloor);
            c.remaining-=corpse::Dt;
        }
        for(unsigned i=0;i<rig->count;++i) {
            auto& v=c.visuals[i];
            const auto& piece=corpse::pieces[rig->begin+i];
            Ptr current=0;
            if(v.fx && (!ReadAny(v.fx+0x30,&current) || current!=v.part)) v={};
            if(!v.fx) {
                if(made>=4 || !RoomInPool(piece.bytes)) continue;
                if(!lookedUp) {pack=GroundDecalPack();lookedUp=true;}
                if(!pack.hash || !ContainsParticle(pack,piece.effect)) continue;
                ++made;
                v.fx=Make(pack,piece.effect);
                if(!v.fx) continue;
                if(!ReadAny(v.fx+0x30,&v.part) || !v.part || !Readable(v.part,64)) {
                    const Ptr fx=v.fx; v={}; killParticle(fx); continue;
                }
            }
            auto* dst=reinterpret_cast<float*>(v.part);
            const auto& link=c.body.links[i];
            const auto center=corpse::Map(link,piece.center,c.body.scale);
            const auto angle=corpse::Euler(link);
            dst[0]=center.x; dst[1]=center.y; dst[2]=center.z;
            dst[4]=angle.x; dst[5]=angle.y; dst[6]=angle.z;
            dst[8]=dst[9]=dst[10]=c.body.scale;
            dst[12]=dst[13]=dst[14]=1.f;
            dst[15]=age<=8500 ? 1.f : (10000-age)/1500.f;
        }
    }
}
void ClearSpray() {
    impactCount = 0;
    for (auto& d : drops) if (d.fx) StopDrop(d);
}
} // namespace

using WorldBoneMatrix=float(*)(Ptr,int,float*);
namespace { WorldBoneMatrix worldBone; }
void CaptureDeathPose(const char* model,Ptr actor,DeathPose& pose) {
    const auto* rig=corpse::Find(model);
    Ptr instance=0,mdl=0,header=0,palette=0; std::uint16_t count=0;
    if(!worldBone || !rig || !ReadAny(actor+0x7b0,&instance) || !instance ||
       !ReadAny(instance+0x20,&mdl) || !mdl || !ReadAny(mdl+8,&header) || !header ||
       !ReadAny(header+0x10,&count) || !count || count>512 ||
       !ReadAny(instance+0x50,&palette) || !palette || !Readable(palette,count*64)) return;
    for(unsigned i=0;i<rig->count;++i) {
        const auto& piece=corpse::pieces[rig->begin+i]; bool valid=true;
        for(int j=0;j<3;++j) {
            if(piece.bones[j]>=count) {valid=false;break;}
            alignas(16) float matrix[16]{};
            worldBone(actor,piece.bones[j],matrix);
            std::memcpy(pose.points[i][j],matrix+12,3*sizeof(float));
            for(float x:pose.points[i][j]) if(!std::isfinite(x)) valid=false;
        }
        if(valid) pose.mask|=1u<<i;
    }
}
bool CorpseSupported(const char* model) { return corpse::Find(model)!=nullptr; }

void GoreDeath(const char* model,const float* pos,float yaw,float scale,const float* kick,
               unsigned seed,std::uint16_t target,const DeathPose& pose) {
    if(!ready || !goreEnabled || !ragdolls || !traceFloor || !target || !Field()) return;
    const auto* rig=corpse::Find(model);
    if(!rig || !std::isfinite(yaw) || !std::isfinite(scale) || scale<=0 || scale>12) return;
    for(int i=0;i<3;++i)
        if(!std::isfinite(pos[i]) || std::fabs(pos[i])>1e6f ||
           !std::isfinite(kick[i]) || std::fabs(kick[i])>1000) return;
    for(auto id:corpseHistory) if(id==target) return;
    corpseHistory[historyCursor++%128]=target;
    auto& c=bodies[nextBody++%MaxCorpses]; ClearBody(c);
    c.born=c.tick=GetTickCount64();
    corpse::Start(c.body,*rig,{pos[0],pos[1],pos[2]},yaw,scale,{kick[0],kick[1],kick[2]},seed,severLimbs);
    corpse::Vec points[corpse::MaxParts][3];
    static_assert(sizeof(points)==sizeof(pose.points));
    std::memcpy(points,pose.points,sizeof(points));
    corpse::ApplyPose(c.body,pose.mask,points,{pos[0],pos[1],pos[2]});
}
void GoreImpact(const float* pos, unsigned seed, bool lethal, std::uint16_t target) {
    if (!goreEnabled || !ready || impactCount == 4 || !Field()) return;
    for (int i = 0; i < 3; ++i)
        if (!std::isfinite(pos[i]) || std::fabs(pos[i]) > 1000000.f) return;
    auto& hit = impacts[impactCount++];
    std::memcpy(hit.pos, pos, sizeof(hit.pos));
    hit.seed = seed;
    hit.lethal = lethal;
    hit.target = target;
}

void GoreReset() {
    for(auto& c:bodies) if(c.body.rig) ClearBody(c);
    std::memset(corpseHistory,0,sizeof(corpseHistory));
    historyCursor=nextBody=0;
    ClearSpray();
    for (auto& m : marks) { m.active = false; ReleaseMark(m); }
    for (auto& r : recent) r = {};
    recentCursor = nextMark = renderCursor = 0;
}

void GoreFrame() {
    if (!ready || !goreEnabled) return;
    if (!Field()) { GoreReset(); return; }
    if (Read<unsigned char>(ExeBase() + game::kOpenMenu) != 0xff) {
        ClearSpray();
        for(auto& c:bodies) if(c.body.rig) {
            auto now=GetTickCount64();
            c.born+=now-c.tick; c.tick=now;
            for(auto& v:c.visuals) if(v.fx) {auto fx=v.fx; v={}; killParticle(fx);}
        }
        for (auto& m : marks) if (m.fx) ReleaseMark(m);
        return;
    }
    const auto now = GetTickCount64();
    for (auto& d : drops) {
        if (!d.fx) continue;
        Ptr part = 0;
        if (!ReadAny(d.fx + 0x30, &part) || part != d.part) { d = {}; continue; }
        if (now - d.born >= kDropLifeMs) StopDrop(d);
        else DrawDrop(d, static_cast<float>(now - d.born) * .001f);
    }
    const auto count = impactCount;
    impactCount = 0;
    for (unsigned i = 0; i < count; ++i) PlaceMarks(impacts[i], now);
    DrawMarks(now);
    DrawBodies(now);
    if (!count || !RoomInPool()) return;
    unsigned particle = 0;
    const Pack pack = EquippedImpactPack(particle);
    if (!pack.hash) return;
    unsigned made = 0;
    for (unsigned i = 0; i < count; ++i) {
        const auto& hit = impacts[i];
        unsigned index = 0;
        for (auto& d : drops) {
            if (d.fx) continue;
            if (made >= 6 || !RoomInPool()) return;
            const Ptr fx = Make(pack, particle);
            if (!fx) return;
            ++made;
            const Ptr part = Read<Ptr>(fx + 0x30);
            if (!part || !Readable(part, 64)) { killParticle(fx); return; }
            d = {};
            d.fx = fx;
            d.part = part;
            d.holder = pack.holder;
            d.born = now;
            std::memcpy(d.origin, hit.pos, sizeof(d.origin));
            d.origin[1] -= 32.f;
            float angle = (hit.seed & 255) * .024544f + index * 2.4f;
            float speed = 90.f + 17.f * index;
            d.velocity[0] = std::cos(angle) * speed;
            d.velocity[1] = -125.f - 28.f * index;
            d.velocity[2] = std::sin(angle) * speed;
            d.size = .14f + .025f * index;
            DrawDrop(d, 0.f);
            if (++index == (hit.lethal ? 5u : 3u)) break;
        }
    }
}
bool InitEffects()
{
    goreEnabled = EnvInt("GORE", 1) == 1;
    ragdolls=EnvInt("GORE_RAGDOLL",1)==1;
    severLimbs=EnvInt("GORE_DISMEMBER",1)==1;
    decalsEnabled=EnvInt("GORE_GROUND",1)==1;
    // Native trap 1/141 calls this routine with (origin, result, depth, 0, 4).
    // Match both the routine and its verified call site on this Steam build.
    constexpr unsigned char floorHead[]{0x48,0x8b,0xc4,0x48,0x89,0x58,0x08,0x48,0x89,0x70,0x10,0x57};
    constexpr unsigned char floorCall[]{0xe8,0x79,0x54,0xfc,0xff};
    if (goreEnabled && (decalsEnabled || ragdolls) &&
        !std::memcmp(reinterpret_cast<const void*>(ExeBase()+0x3f3dd0), floorHead, sizeof(floorHead)) &&
        !std::memcmp(reinterpret_cast<const void*>(ExeBase()+0x42e952), floorCall, sizeof(floorCall)))
        traceFloor = Fn<ground_blood::Trace>(0x3f3dd0);
    // Background segment query (result, from, to, mask). Check its entry
    // and the native call from the ground probe before enabling wall marks.
    constexpr unsigned char lineHead[]{0x48,0x8b,0xc4,0x48,0x89,0x58,0x08,0x48,0x89,0x70,0x10,0x57,0x48,0x83,0xec,0x50};
    constexpr unsigned char lineCall[]{0xe8,0x1e,0x84,0x01,0x00};
    if (goreEnabled && EnvInt("GORE_WALL",1)==1 &&
        !std::memcmp(reinterpret_cast<const void*>(ExeBase()+0x40c2b0),lineHead,sizeof(lineHead)) &&
        !std::memcmp(reinterpret_cast<const void*>(ExeBase()+0x3f3e8d),lineCall,sizeof(lineCall)))
        traceWall=Fn<wall_blood::Trace>(0x40c2b0);
    // trap_obj_apply_bone_matrix (1/83) calls the actor's world bone query.
    constexpr unsigned char boneHead[]{0x48,0x8b,0xc4,0x48,0x89,0x58,0x08,0x48,0x89,0x70,0x10};
    constexpr unsigned char boneCall[]{0xe8,0xbb,0x59,0xf8,0xff};
    if(!std::memcmp(reinterpret_cast<void*>(ExeBase()+0x3b50f0),boneHead,sizeof(boneHead)) &&
       !std::memcmp(reinterpret_cast<void*>(ExeBase()+0x42f730),boneCall,sizeof(boneCall)))
        worldBone=Fn<WorldBoneMatrix>(0x3b50f0);
    makeParticle = Fn<MakeParticle>(0x2bd510);
    killParticle = Fn<Release>(0x2be8a0);
    constexpr unsigned char d[] = {0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x20};
    constexpr unsigned char u[] = {0x48, 0x89, 0x74, 0x24, 0x18, 0x57, 0x48, 0x83, 0xec, 0x20};
    const bool destroyed =
        HookFunction(0x2bcf90, d, sizeof(d), (void *)HookDestroy, (void **)&destroyOriginal, "party particle release");
    const bool unloaded = HookFunction(0x2c5730, u, sizeof(u), (void *)HookUnload, (void **)&unloadOriginal,
                                       "party particle asset release");
    ready = destroyed && unloaded;
    Log("gore: enemy impact spray %s, ground splatter %s, wall splatter %s", goreEnabled && ready ? "enabled" : "off",
        decalsEnabled && traceFloor && ready ? "enabled" : "off", traceWall && ready ? "enabled" : "off");
    return ready;
}
}
