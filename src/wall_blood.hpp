#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace kh2gore::wall_blood {
// Steam's background segment query writes the hit position at +0, a polygon
// id at +0x14 and a native pointer at +0x18. All vectors are 16-byte aligned.
struct alignas(16) Hit {
    float position[4];
    std::uint32_t reserved, polygon;
    std::uintptr_t detail;
};
static_assert(sizeof(Hit)==32);
using Trace = bool (*)(Hit*, const float*, const float*, int);

struct Point { float x,y,z; };
inline Point operator+(Point a,Point b) { return {a.x+b.x,a.y+b.y,a.z+b.z}; }
inline Point operator-(Point a,Point b) { return {a.x-b.x,a.y-b.y,a.z-b.z}; }
inline Point operator*(Point a,float n) { return {a.x*n,a.y*n,a.z*n}; }
inline float Dot(Point a,Point b) { return a.x*b.x+a.y*b.y+a.z*b.z; }
inline Point Cross(Point a,Point b) { return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x}; }
struct Surface { Point center, normal; };

inline bool Cast(Trace trace, Point from, Point direction, float length, Point& point) {
    if (!trace) return false;
    Point end=from+direction*length;
    alignas(16) float a[]{from.x,from.y,from.z,1.f}, b[]{end.x,end.y,end.z,1.f};
    Hit hit{};
    if(!trace(&hit,a,b,6)) return false; // The game's own background line test uses mask 6.
    Point p{hit.position[0],hit.position[1],hit.position[2]};
    Point delta=p-from;
    float t=Dot(delta,direction);
    Point off=delta-direction*t;
    if(!std::isfinite(t) || !std::isfinite(Dot(off,off)) || t<0.f || t>length || Dot(off,off)>1.f) return false;
    point=p;
    return true;
}
inline bool OnPlane(Trace trace,Point p,Point normal) {
    Point hit;
    if(!Cast(trace,p+normal*5.f,normal*(-1.f),10.f,hit)) return false;
    return std::fabs(Dot(hit-p,normal))<1.5f;
}
inline bool Fit(Trace trace, Point center, Point ray, float radius, Surface& surface) {
    // Two short parallel rays determine the plane. The corners of the actual
    // quad must all have support so a mark cannot bridge a doorway or corner.
    Point side{-ray.z,0,ray.x}, down{0,1,0}, sideHit, downHit;
    auto sample=[&](Point offset,Point& result) {
        return Cast(trace,center+offset-ray*radius,ray,2.f*radius,result);
    };
    if(!sample(side*(radius*.5f),sideHit) || !sample(down*(radius*.5f),downHit)) return false;
    Point normal=Cross(sideHit-center,downHit-center);
    float size=std::sqrt(Dot(normal,normal));
    if(size<1.f) return false;
    normal=normal*(1.f/size);
    if(Dot(normal,ray)>0) normal=normal*(-1.f);
    if(std::fabs(normal.y)>.5f || Dot(normal,ray)>-.4f) return false;
    float horizontal=std::hypot(normal.x,normal.z);
    Point right{normal.z/horizontal,0,-normal.x/horizontal};
    Point along=Cross(normal,right);
    for(float x:{-radius,radius})
        for(float y:{-radius,radius})
            if(!OnPlane(trace,center+right*x+along*y,normal)) return false;
    surface={center,normal};
    return true;
}
inline bool Find(Trace trace,Point from,float angle,float radius,Surface& surface) {
    constexpr float Reach=150.f;
    struct Candidate { Point point,ray; float distance; };
    Candidate candidates[6];
    int count=0;
    for(int i=0;i<6;++i) {
        float theta=angle+i*(6.2831853f/6.f);
        Point ray{std::cos(theta),0,std::sin(theta)}, point;
        if(Cast(trace,from,ray,Reach,point))
            candidates[count++]={point,ray,Dot(point-from,ray)};
    }
    std::sort(candidates,candidates+count,[](auto a,auto b){return a.distance<b.distance;});
    for(int i=0;i<count;++i)
        if(Fit(trace,candidates[i].point,candidates[i].ray,radius,surface)) return true;
    return false;
}
} // namespace kh2gore::wall_blood
