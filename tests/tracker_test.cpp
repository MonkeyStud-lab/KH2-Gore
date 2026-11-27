#include "../src/tracker.hpp"
#include <cstdlib>
using namespace kh2gore;
void check(bool ok) {if(!ok) std::abort();}
int main() {
    HealthTracker t;
    Identity a{1,2,3,17},b{4,5,6,13};
    auto initial=t.observe(a,20,1);check(!initial.hit);
    auto hit=t.observe(a,12,2);check(hit.hit && !hit.death && hit.id==initial.id);
    check(!t.observe(b,8,2).hit);
    check(t.observe(a,0,2).death && !t.observe(a,0,2).hit);
    check(t.observe(a,20,3).id!=initial.id);
    a.serial++;check(!t.observe(a,1,3).hit);
    check(!t.observe(b,0,12).death);
    for(unsigned i=0;i<150;++i) check(!t.observe({i+100,2,3,1},10,20).hit);
    check(t.observe({249,2,3,1},0,21).death);
}
