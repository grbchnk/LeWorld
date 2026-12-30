#pragma once
#include "edit.hpp"

namespace lw {
// A part may supply separate, disconnected visual spans and *certified* inner
// occluders. Local units: quarter studs and quarter plates, origin at bottom.
// These are render assets. They never alter IDs, selection or the save format.
inline FormSpan transformSpan(const Brick& b,const Part& p,FormSpan r) {
    if(b.rotated&1) {
        const int length=p.d*4;
        r={length-r.Z,r.y,r.x,length-r.z,r.Y,r.X};
    }
    int x=b.x*4,y=b.bottom()*4,z=b.z*4;
    return {x+r.x,y+r.y,z+r.z,x+r.X,y+r.Y,z+r.Z};
}
// Profile instances use negative depth codes only in the GPU vertex stream.
// A slope has a one-stud landing and a continuous inclined face.
template<class F> void profileInstances(const Brick& b,float weight,F emit) {
    auto kind=parts[b.type].profile;
    float w=float(b.width()),d=float(b.length());
    float x=b.x+w*.5f,z=b.z+d*.5f,y=b.top*plate;
    if(cylinder(kind)) {
        emit(Instance{{x,y,z},b.rgba,w,d,kind==Disc?-12.f:b.type==roundBrick?-11.f:-10.f,weight});
        return;
    }
    if(kind==Tile) {emit(Instance{{x,y,z},b.rgba,w,d,-9,weight});return;}
    if(kind==Classic) {emit(Instance{{x,y,z},b.rgba,w,d,parts[b.type].height(),weight});return;}
    float dx=float((b.rotated==0)-(b.rotated==2)),dz=float((b.rotated==1)-(b.rotated==3));
    if(kind==Ridge || kind==Wedge) {
        // Two opposing halves of the ridge share an exact crest.
        for(int k=0;k<(kind==Ridge?2:1);++k) {
            float offset=kind==Wedge?0.f:k?-.25f:.25f;
            int turn=(b.rotated+2*k)&3;
            emit(Instance{{x+dx*offset,y,z+dz*offset},b.rgba,
                dx && offset?.5f:w,dz && offset?.5f:d,-float((kind==Wedge?13:17)+turn),weight});
        }
        return;
    }
    emit(Instance{{x-dx*(w-1)*.5f,y,z-dz*(d-1)*.5f},b.rgba,dx?1.f:w,dz?1.f:d,3*plate,weight});
    emit(Instance{{x+dx*.5f,y,z+dz*.5f},b.rgba,w-fabsf(dx),d-fabsf(dz),
                   -float(1+b.rotated+4*(kind==Inverted)),weight});
}
template<class F> void drawForm(const Brick& b,F emit,const Part& p) {
    const auto* form=p.form;
    if(!form || form->visual.empty()) {
        emit(Instance{{b.x+b.width()*.5f,b.top*plate,b.z+b.length()*.5f},
            b.rgba,float(b.width()),float(b.length()),parts[b.type].height(),1});
        return;
    }
    for(auto spanLocal:form->visual) {
        auto r=transformSpan(b,p,spanLocal);
        emit(Instance{{(r.x+r.X)*.125f,r.Y*(plate*.25f),(r.z+r.Z)*.125f},b.rgba,
            (r.X-r.x)*.25f,(r.Z-r.z)*.25f,(r.Y-r.y)*(plate*.25f),form->porous?3.f:2.f});
    }
}
template<class F> void occludingForm(const Brick& b,F emit,const Part& p) {
    if(p.form) {
        for(auto spanLocal:p.form->opaque) {
            auto r=transformSpan(b,p,spanLocal);
            // Only completely occupied cells in the local visibility grid.
            BoxI inner{int(ceilf(r.x*.25f)),int(ceilf(r.y*.25f)),int(ceilf(r.z*.25f)),
                       int(floorf(r.X*.25f)),int(floorf(r.Y*.25f)),int(floorf(r.Z*.25f))};
            if(inner.x<inner.X && inner.y<inner.Y && inner.z<inner.Z) emit(inner);
        }
    } else if(p.solidBox) emit(box(b));
}
template<class F> void drawForm(const Brick& b,F emit) {drawForm(b,emit,parts[b.type]);}
template<class F> void occludingForm(const Brick& b,F emit) {occludingForm(b,emit,parts[b.type]);}
}
