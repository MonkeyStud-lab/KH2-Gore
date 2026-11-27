#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iterator>
#include "ground_blood.hpp"

namespace kh2gore::corpse {
struct Vec {
    float x,y,z;
    Vec operator+(Vec b) const { return {x+b.x,y+b.y,z+b.z}; }
    Vec operator-(Vec b) const { return {x-b.x,y-b.y,z-b.z}; }
    Vec operator*(float s) const { return {x*s,y*s,z*s}; }
};
inline float Dot(Vec a, Vec b) { return a.x*b.x+a.y*b.y+a.z*b.z; }
inline Vec Cross(Vec a, Vec b) { return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x}; }
inline float Length(Vec a) { return std::sqrt(Dot(a,a)); }
inline Vec Unit(Vec a, Vec fallback={1,0,0}) { float n=Length(a); return n>.0001f ? a*(1.f/n) : fallback; }
inline Vec Yaw(Vec p,float a) { float c=std::cos(a),s=std::sin(a);return {c*p.x+s*p.z,p.y,-s*p.x+c*p.z}; }
struct Piece { int parent; unsigned effect; Vec a,b,center; float radius; unsigned bones[3]; Vec landmarks[3]; unsigned bytes; };
struct Rig { char name[64]; unsigned begin,count; };
inline Piece pieces[791]{};
inline Rig rigs[105]{};
inline unsigned rigCount{};
constexpr unsigned MaxParts=8;
inline const Rig* Find(const char* model) {
    auto it=std::lower_bound(std::begin(rigs),(rigs+rigCount),model,
        [](const Rig& rig,const char* key){return std::strcmp(rig.name,key)<0;});
    return it!=(rigs+rigCount) && std::strcmp(it->name,model)==0 ? it : nullptr;
}
struct Basis { Vec x,y,z; };
inline Basis Axes(const Vec* p) {
    Vec x=Unit(p[1]-p[0]),z=Unit(Cross(x,p[2]-p[0]),{0,0,1});
    return {x,Cross(z,x),z};
}
inline Vec Rotate(Vec v,const Basis& from,const Basis& to) {
    return to.x*Dot(from.x,v)+to.y*Dot(from.y,v)+to.z*Dot(from.z,v);
}
struct Link { Vec rest[3], pos[3], last[3]; Basis initial; };
struct Body {
    const Rig* rig{};
    Link links[MaxParts]{};
    int severed=-1;
    float scale=1;
    unsigned steps=0;
    unsigned quiet=0;
};
constexpr float Dt=1.f/60.f;
inline unsigned Random(unsigned& seed) { seed=1664525u*seed+1013904223u; return seed; }
inline void Start(Body& body,const Rig& rig,Vec origin,float angle,float scale,Vec kick,unsigned seed,bool sever) {
    body={}; body.rig=&rig; body.scale=scale;
    int leaves[MaxParts]; unsigned count=0;
    const auto* parts=pieces+rig.begin;
    for(unsigned i=1;i<rig.count;++i) {
        bool leaf=true;
        for(unsigned j=1;j<rig.count;++j) if(parts[j].parent==int(i)) leaf=false;
        if(leaf) leaves[count++]=int(i);
    }
    if(sever && count) body.severed=leaves[Random(seed)%count];
    for(unsigned i=0;i<rig.count;++i) {
        auto& l=body.links[i];const auto& p=parts[i];
        Vec axis=Unit(p.b-p.a);
        Vec side=Unit(Cross(axis,std::fabs(axis.y)<.85f?Vec{0,1,0}:Vec{1,0,0}));
        l.rest[0]=p.a; l.rest[1]=p.b;
        l.rest[2]=(p.a+p.b)*.5f+side*std::max(3.f,p.radius*2);
        l.initial=Axes(l.rest);
        for(int j=0;j<3;++j) {
            l.pos[j]=origin+Yaw(l.rest[j]*scale,angle);
            const float twist=(float(Random(seed)>>16)/65535.f-.5f)*50.f;
            Vec vel=kick+Yaw({twist,0,twist*.4f},angle);
            if(int(i)==body.severed) vel=vel+Yaw({p.center.x<0?-150.f:150.f,-110.f,20.f},angle);
            l.last[j]=l.pos[j]-vel*Dt;
        }
    }
}
// Project each rigid piece onto three animated world-space landmarks from
// the host. Degenerate landmarks use the already initialized facing pose.
inline void ApplyPose(Body& body,unsigned mask,const Vec (*pose)[3],Vec origin) {
    for(unsigned i=0;i<body.rig->count;++i) {
        if(!(mask&(1u<<i))) continue;
        const auto& piece=pieces[body.rig->begin+i]; auto& link=body.links[i];
        const Vec* ref=piece.landmarks; const Vec* live=pose[i];
        bool valid=true;
        for(int j=0;j<3;++j) {
            float d=Length(live[j]-origin), rest=Length(ref[j]-ref[(j+1)%3])*body.scale;
            float len=Length(live[j]-live[(j+1)%3]);
            if(!std::isfinite(d) || d>2000*body.scale || rest<.5f ||
               len<rest*.35f || len>rest*2.5f) valid=false;
        }
        auto area=[](const Vec* v){return Length(Cross(Unit(v[1]-v[0]),Unit(v[2]-v[0])));};
        if(!valid || area(ref)<.07f || area(live)<.07f) continue;
        const auto src=Axes(ref),dst=Axes(live);
        for(int j=0;j<3;++j) {
            Vec v=link.pos[j]-link.last[j];
            link.pos[j]=live[0]+Rotate((link.rest[j]-ref[0])*body.scale,src,dst);
            link.last[j]=link.pos[j]-v;
        }
    }
}
inline void Distance(Vec& a,Vec& b,float length) {
    Vec delta=b-a;
    const float n=Length(delta);
    if(n<.0001f) return;
    Vec correction=delta*((n-length)*.5f/n);
    a=a+correction; b=b-correction;
}
inline Vec Map(const Link& l,Vec point,float scale) {
    return l.pos[0]+Rotate((point-l.rest[0])*scale,l.initial,Axes(l.pos));
}
inline void Step(Body& body,ground_blood::Trace floor) {
    if(!body.rig) return;
    ++body.steps;
    // Settled bodies are rechecked periodically in case their support moves.
    if(body.quiet>=45 && body.steps%12) return;
    const auto* parts=pieces+body.rig->begin;
    float support[MaxParts][3];bool supported[MaxParts][3]{};
    for(unsigned i=0;i<body.rig->count;++i) {
        auto& l=body.links[i];
        for(int j=0;j<3;++j) {
            Vec p=l.pos[j], v=(p-l.last[j])*.989f;
            l.last[j]=p;
            l.pos[j]=p+v+Vec{0,980.f*Dt*Dt,0};
            const float r=parts[i].radius*body.scale;
            float y;
            if(ground_blood::Height(floor,l.pos[j].x,std::min(p.y,l.pos[j].y)-r-20.f,l.pos[j].z,120.f+std::fabs(v.y),y)){
                supported[i][j]=true;support[i][j]=y-r;
            }
        }
    }
    float motion=0;
    for(int pass=0;pass<6;++pass) {
        for(unsigned i=0;i<body.rig->count;++i) {
            auto& l=body.links[i];
            for(int j=0;j<3;++j) {
                int k=(j+1)%3;Distance(l.pos[j],l.pos[k],Length(l.rest[j]-l.rest[k])*body.scale);
            }
            int parent=parts[i].parent;
            if(parent>=0 && int(i)!=body.severed) {
                auto& p=body.links[parent];
                Vec correction=(Map(p,l.rest[0],body.scale)-l.pos[0])*.5f;
                for(auto& q:p.pos) q=q-correction*.5f;
                l.pos[0]=l.pos[0]+correction;
                // Keep the limb within a 125-degree cone about its parent's rest orientation.
                Vec restAxis=Unit(Rotate(l.rest[1]-l.rest[0],p.initial,Axes(p.pos)));
                Vec delta=l.pos[1]-l.pos[0];
                float excess=-.574f*Length(delta)-Dot(delta,restAxis);
                if(excess>0) l.pos[1]=l.pos[1]+restAxis*excess;
            }
            for(int j=0;j<3;++j) if(supported[i][j] && l.pos[j].y>=support[i][j]) {
                l.pos[j].y=support[i][j];
                // Contact friction once per integration step.
                if(pass==5) {
                    l.last[j].x+=(l.pos[j].x-l.last[j].x)*.65f;
                    l.last[j].z+=(l.pos[j].z-l.last[j].z)*.65f;
                    l.last[j].y=l.pos[j].y;
                }
            }
        }
    }
    // Resolve each link as a rigid shape after the joint solver. Lift the entire
    // shape on contact so the final floor projection cannot compress a limb.
    for(unsigned i=0;i<body.rig->count;++i) {
        auto& l=body.links[i];
        Vec center=(l.pos[0]+l.pos[1]+l.pos[2])*(1.f/3);
        Vec restCenter=(l.rest[0]+l.rest[1]+l.rest[2])*(1.f/3);
        Basis orientation=Axes(l.pos);
        float lift=0;
        for(int j=0;j<3;++j) {
            l.pos[j]=center+Rotate((l.rest[j]-restCenter)*body.scale,l.initial,orientation);
            if(supported[i][j]) lift=std::max(lift,l.pos[j].y-support[i][j]);
        }
        for(auto& point:l.pos) point.y-=lift;
    }
    for(unsigned i=0;i<body.rig->count;++i) for(int j=0;j<3;++j)
        motion=std::max(motion,Length(body.links[i].pos[j]-body.links[i].last[j]));
    body.quiet=motion<.11f ? body.quiet+1 : 0;
}
inline Vec Euler(const Link& l) {
    const auto dest=Axes(l.pos);
    Vec x=Rotate({1,0,0},l.initial,dest), y=Rotate({0,1,0},l.initial,dest), z=Rotate({0,0,1},l.initial,dest);
    float pitch=std::asin(std::clamp(-x.z,-1.f,1.f));
    if(std::fabs(x.z)>.9999f) return {std::atan2(-z.y,y.y),pitch,0};
    return {std::atan2(y.z,z.z),pitch,std::atan2(x.y,x.x)};
}
}
